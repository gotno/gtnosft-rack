#include "app/ModuleWidget.hpp"
#include "color.hpp"
#include "rack.hpp"
#include "patch.hpp"

#include "OscReceiver.hpp"

#include "../Ctrl.hpp"
#include "OscSender.hpp"
#include "ChunkedManager.hpp"
#include "SubscriptionManager.hpp"
#include "ParamWrite.hpp"
#include "ParamInteraction.hpp"
#include "TextureRequest.hpp"

#include "ChunkedSend/ChunkedImage.hpp"

#include "../bench/Bench.hpp"
#include "Bundler/SettingsBundler.hpp"
#include "Bundler/PatchInfoBundler.hpp"
#include "Bundler/ModuleStubsBundler.hpp"
#include "Bundler/ModuleStructureBundler.hpp"
#include "Bundler/ModuleStateBundler.hpp"
#include "Bundler/ModuleParamsBundler.hpp"
#include "Bundler/CablesBundler.hpp"

#include "Bundler/CableAckBundler.hpp"
#include "Bundler/ModuleAckBundler.hpp"
#include "Bundler/ParamValueAckBundler.hpp"
#include "Bundler/ParamActionAckBundler.hpp"
#include "Bundler/LightSubscriptionAckBundler.hpp"
#include "Bundler/BenchReportBundler.hpp"

#include "../texture/Catalog.hpp"
#include "../texture/ConnectedWidgetCache.hpp"
#include "../texture/Renderer.hpp"
#include "../Tx.hpp"
#include "../util/Util.hpp"
#include "Bundler/AudioBundlers.hpp"

namespace {

// for messages where this is the only argument. -1 if it wasn't sent
int64_t readOptionalRequestId(osc::ReceivedMessage::const_iterator& args) {
  try {
    return (args++)->AsInt64();
  } catch (const osc::MissingArgumentException&) {
    return -1;
  }
}

} // namespace

OscReceiver::OscReceiver(
  CtrlWidget* _ctrl,
  OscSender* oscSender,
  ChunkedManager* chunkedManager,
  SubscriptionManager* subscriptionManager
): ctrl(_ctrl),
  osctx(oscSender),
  chunkman(chunkedManager),
  subman(subscriptionManager),
  endpoint(IpEndpointName(IpEndpointName::ANY_ADDRESS, RX_PORT)) {
    generateRoutes();
    startListener();
    startHeartbeat();
  }

OscReceiver::~OscReceiver() {
  heartbeatInterval.clear();
  endListener();
  {
    std::scoped_lock lock(heartbeatMutex);
    ++clientSession;
  }
  gtnosft::param_interaction::clear();
}

void OscReceiver::startListener() {
  try {
    rxSocket = new UdpListeningReceiveSocket(endpoint, this);
    listenerThread = std::thread(&UdpListeningReceiveSocket::Run, rxSocket);
  } catch (const std::runtime_error& e) {
    if (activePort >= RX_PORT + maxBindRetries) {
      WARN("failed to start OSC receiver after %d attempts", maxBindRetries);
      return;
    }

    WARN("error starting OSC receiver: %s", e.what());

    ++activePort;
    endpoint = IpEndpointName(IpEndpointName::ANY_ADDRESS, activePort);

    startListener();
    return;
  }

  INFO("ctrl started OSC receiver on port %d", activePort);
}

void OscReceiver::endListener() {
  if (rxSocket == NULL) return;

  rxSocket->AsynchronousBreak();
  listenerThread.join();
  delete rxSocket;
  rxSocket = NULL;
}

void OscReceiver::startHeartbeat() {
  rackContext = rack::contextGet();

  heartbeatInterval = Timer::setInterval(HEARTBEAT_INTERVAL_MS, [this] {
    rack::contextSet(rackContext);

    // sent from this thread so it doesn't get stuck in the action queue
    BENCH(bench::time_point firedAt = bench::clock::now();)
    auto send = [this BENCH(, firedAt)]() {
      osctx->sendHeartbeat(BENCH(firedAt));
    };
    bool viaUi = false;
    BENCH(viaUi = !heartbeatSkipsUi.load();)
    if (viaUi) {
      ctrl->enqueueAction(send, "heartbeat");
    } else {
      send();
    }

    // re-announce the managed audio stream to the connected client to facilitate
    // recovering a reconnecting client, a lost offer, or a lost enable ack.
    if (!osctx->isBroadcasting()) {
      if (++heartbeatsSinceReannounce >= AUDIO_REANNOUNCE_HEARTBEATS) {
        heartbeatsSinceReannounce = 0;
        ctrl->enqueueAction([this]() { ctrl->announceAudioStream(); }, "audio");
      }
    } else {
      heartbeatsSinceReannounce = 0;
    }

    {
      std::scoped_lock<std::mutex> lock(heartbeatMutex);

      // client isn't sending heartbeats or hasn't started yet
      if (lastHeartbeatRxTime == std::chrono::steady_clock::time_point::min())
        return;

      auto now = std::chrono::steady_clock::now();
      auto delayMs = std::chrono::milliseconds(HEARTBEAT_INTERVAL_MS);

      if (lastHeartbeatRxTime < (now - delayMs)) {
        ++missedHeartbeats;
        BENCH(bench::count("heartbeat.client_missed");)
      }

      if (missedHeartbeats < maxMissedHeartbeats) return;
    }

    BENCH(
      bench::count("heartbeat.client_gone");
      bench::logReport();
    )
    dropClient("client is gone");
  });

  heartbeatInterval.start();
}

// overloaded to prevent throws from escaping the listener thread, killing Rack
void OscReceiver::ProcessPacket(
  const char* data,
  int size,
  const IpEndpointName& remoteEndpoint
) {
  BENCH(
    static bench::Tally& rxPackets = bench::tally("rx.packets");
    bench::ScopedTally rxTimer(rxPackets);
  )
  try {
    osc::OscPacketListener::ProcessPacket(data, size, remoteEndpoint);
  } catch (const osc::Exception& e) {
    WARN("dropping malformed OSC packet (%d bytes): %s", size, e.what());
  } catch (const std::exception& e) {
    WARN("error processing OSC packet: %s", e.what());
  } catch (...) {
    WARN("unknown error processing OSC packet");
  }
}

void OscReceiver::ProcessMessage(
  const osc::ReceivedMessage& message,
  const IpEndpointName& remoteEndpoint
) {
  // DEBUG("oscrx received message on path %s", message.AddressPattern());

  // TODO: bail early if we're still broadcasting
  try {
    std::string address = message.AddressPattern();
    if (!routes.count(address)) throw osc::Exception("no route for address");

    osc::ReceivedMessage::const_iterator argsIterator = message.ArgumentsBegin();
    routes.at(address)(argsIterator, remoteEndpoint);

    if (argsIterator != message.ArgumentsEnd())
      throw osc::ExcessArgumentException();
  } catch(osc::Exception& e) {
    WARN("error parsing OSC message %s: %s", message.AddressPattern(), e.what());
  }
}

void OscReceiver::dropClient(const char* reason) {
  std::scoped_lock<std::mutex> lock(heartbeatMutex);
  // already dropped, e.g. by a /reset racing a timeout
  if (osctx->isBroadcasting()) return;

  WARN("%s, switching back to broadcasting", reason);
  lastHeartbeatRxTime = std::chrono::steady_clock::time_point::min();
  missedHeartbeats = 0;
  ++clientSession;
  osctx->setBroadcasting();

  subman->stop();
  // before clearQueues, so tick() can't queue a resend after the clear
  chunkman->reset();
  osctx->clearQueues();

  ctrl->enqueueAction([this]() {
    gtnosft::param_interaction::clear();
    gtnosft::param_write::forgetDrags();
    ctrl->onClientGone();
  }, "client_gone");
}

void OscReceiver::enqueueClientAction(
  std::function<void()> action,
  const char* tag
) {
  // we don't have a client, ignore
  if (osctx->isBroadcasting()) return;

  uint64_t session = clientSession.load();
  ctrl->enqueueAction([this, session, action = std::move(action)]() {
    if (session != clientSession.load()) return;
    action();
  }, tag);
}

void OscReceiver::renderPendingTexture(
  PendingTextureKey key,
  std::shared_ptr<PendingTexture> pending,
  uint64_t session
) {
  if (session != clientSession.load()) {
    // drop it so a later request for the same key isn't coalesced into it
    std::lock_guard<std::mutex> lock(pendingTexturesMutex);
    auto it = pendingTextures.find(key);
    if (it != pendingTextures.end() && it->second == pending)
      pendingTextures.erase(it);
    return;
  }

  if (chunkman->backedUp()) {
    BENCH(bench::count("texture_requests.deferred");)
    ctrl->enqueueAction([this, key, pending, session]() {
      renderPendingTexture(key, pending, session);
    }, "texture.deferred");
    return;
  }

  int64_t textureId = std::get<0>(key);
  float scale = std::get<1>(key);
  int32_t height = std::get<2>(key), width = std::get<3>(key);

  int32_t sequenceId;
  BENCH(bench::TracePtr trace;)
  {
    std::lock_guard<std::mutex> lock(pendingTexturesMutex);
    pendingTextures.erase(key);
    sequenceId = pending->sequenceId;
    BENCH(trace = pending->trace;)
  }

  BENCH(
    trace->stamp(bench::Stage::Dequeued);
    bench::setCurrent(trace);
    DEFER({ bench::setCurrent(nullptr); });
  )

  Recipe recipe;
  if (scale > 0.f) {
    recipe = Recipe(scale);
  } else if (width > 0) {
    recipe = Recipe(height, width);
  } else {
    recipe = Recipe(height);
  }

  RenderResult render = Catalog::pullTexture(textureId, recipe);

  if (!render.success()) {
    if (render.empty()) {
      // unknown texture id, or nothing to draw for this texture type
      INFO("/get/texture %ld rendered nothing", textureId);
    } else {
      INFO("/get/texture %ld failed to render", textureId);
      INFO("  %s", render.statusMessage.c_str());
    }
    BENCH(trace->failed = true; bench::submit(*trace);)
    return;
  }

  ChunkedImage* chunkedImage = new ChunkedImage(render);
  chunkedImage->id = textureId;
  chunkedImage->sequenceId = sequenceId;
  BENCH(chunkedImage->trace = trace;)
  chunkman->add(chunkedImage);
}

void OscReceiver::generateRoutes() {
  BENCH(
    routes.emplace(
      "/bench/reset",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        (void)args;
        ctrl->enqueueAction([this]() {
          osctx->enqueueBundler(new BenchResetAckBundler(bench::reset()));
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/report",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        (void)args;
        ctrl->enqueueAction([this]() {
          osctx->enqueueBundler(new BenchReportBundler());
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/detached_renders",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        (void)args;
        ctrl->enqueueAction([this]() {
          std::vector<rack::plugin::Model*> models;
          for (int64_t moduleId : APP->engine->getModuleIds()) {
            rack::engine::Module* module = APP->engine->getModule(moduleId);
            if (!module || !module->getModel()) continue;
            rack::plugin::Model* model = module->getModel();
            if (std::find(models.begin(), models.end(), model) == models.end())
              models.push_back(model);
          }

          int32_t numModels = (int32_t)models.size();
          osctx->enqueueBundler(
            new BenchDetachedRendersMarkBundler("begin", numModels)
          );

          // one action per model, so the action budget spreads them over frames
          for (rack::plugin::Model* model : models) {
            ctrl->enqueueAction([this, model]() {
              // logged first so a crash names the model
              INFO(
                "bench: detached renders %s:%s",
                model->plugin->slug.c_str(),
                model->slug.c_str()
              );
              bench::DetachedRenderCheck check =
                bench::checkDetachedRenders(model);
              INFO(
                "bench:   built %d, %d textures, %d differ",
                (int)check.built,
                check.textures,
                (int)check.diffs.size()
              );
              for (const bench::DetachedRenderDiff& diff : check.diffs)
                INFO(
                  "bench:   param %d %s frame %d: reuse %d, handoff %d, miss %d",
                  diff.paramId,
                  diff.kind.c_str(),
                  diff.frameIdx,
                  diff.reuse,
                  diff.handoff,
                  diff.miss
                );
              osctx->enqueueBundler(new BenchDetachedRendersModelBundler(check));
            }, "bench.detached_renders");
          }

          ctrl->enqueueAction([this, numModels]() {
            osctx->enqueueBundler(
              new BenchDetachedRendersMarkBundler("end", numModels)
            );
          }, "bench.detached_renders");
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/overlay_cache",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          Renderer::overlayCacheEnabled = enabled;
          if (!enabled) Renderer::clearOverlayCache();
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/overlay_cache", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/connected_widget_cache",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          gtnosft::connected_widgets::enabled = enabled;
          if (!enabled) gtnosft::connected_widgets::clear();
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/connected_widget_cache", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/prep_worker",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          chunkman->prepOnWorker = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/prep_worker", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/adaptive_retry",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          chunkman->adaptiveRetry = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/adaptive_retry", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/back_pressure",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          chunkman->backPressure = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/back_pressure", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/heartbeat_direct",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          heartbeatSkipsUi = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/heartbeat_direct", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/action_budget",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          ctrl->actionBudgetEnabled = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/action_budget", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/supersede",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          chunkman->supersede = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/supersede", enabled)
          );
        }, "bench");
      }
    );

    routes.emplace(
      "/bench/chunk_pacing",
      [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
        bool enabled = (args++)->AsInt32() != 0;
        ctrl->enqueueAction([this, enabled]() {
          osctx->pacer.enabled = enabled;
          osctx->enqueueBundler(
            new BenchToggleAckBundler("/bench/chunk_pacing", enabled)
          );
        }, "bench");
      }
    );
  )

  routes.emplace(
    "/register",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName& remoteEndpoint) {
      std::scoped_lock lock(heartbeatMutex);
      if (!osctx->isBroadcasting()) return;

      ++clientSession;

      char* ip = (char*)malloc(IpEndpointName::ADDRESS_STRING_LENGTH + 1);
      remoteEndpoint.AddressAsString(ip);
      osctx->setDirect(ip);
      free(ip);

      chunkman->resetRtt();
      subman->start();

      // the receive thread has no Rack context, which the heartbeat needs
      ctrl->enqueueAction([this]() {
        osctx->sendHeartbeat();
      }, "heartbeat");

      ctrl->enqueueAction([this]() { ctrl->onClientRegistered(); }, "audio");
    }
  );

  routes.emplace(
    "/reset",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      (void)args;
      dropClient("client requested reset");
    }
  );

  routes.emplace(
    "/keepalive",
    [&, this](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      Ctrl* module = dynamic_cast<Ctrl*>(ctrl->module);
      module->hbInPulse.trigger();

      std::scoped_lock<std::mutex> lock(heartbeatMutex);
      missedHeartbeats = 0;
      lastHeartbeatRxTime = std::chrono::steady_clock::now();
    }
  );

  routes.emplace(
    "/get/settings",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      (void)args;

      enqueueClientAction([this]() {
        osctx->enqueueBundler(new SettingsBundler());
      }, "settings");
    }
  );

  routes.emplace(
    "/get/patch_info",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      (void)args;

      int64_t ctrlId = ctrl->module->id;
      enqueueClientAction([=]() {
        osctx->enqueueBundler(new PatchInfoBundler(ctrlId));
      }, "patch_info");
    }
  );

  routes.emplace(
    "/get/modules",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t requestId = readOptionalRequestId(args);

      enqueueClientAction([=, this]() {
        ModuleStubsBundler* bundler = new ModuleStubsBundler(requestId);
        osctx->modulesMarker = bundler->marker;
        osctx->enqueueBundler(bundler);
      }, "module_stubs");
    }
  );

  routes.emplace(
    "/get/cables",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t requestId = readOptionalRequestId(args);

      enqueueClientAction([=, this]() {
        CablesBundler* bundler = new CablesBundler(requestId);
        osctx->cablesMarker = bundler->marker;
        osctx->enqueueBundler(bundler);
      }, "cables");
    }
  );

  routes.emplace(
    "/get/module/structure",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      std::string pluginSlug = (args++)->AsString();
      std::string moduleSlug = (args++)->AsString();

      enqueueClientAction([this, pluginSlug, moduleSlug]() {
        ModuleStructureBundler* bundler =
          new ModuleStructureBundler(pluginSlug, moduleSlug);
        osctx->enqueueBundler(bundler);
      }, "module_structure");
    }
  );

  routes.emplace(
    "/get/texture",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t textureId = (args++)->AsInt64();

      if (textureId <= 0) {
        INFO("/get/texture received invalid texture id %ld", textureId);
        return;
      }

      int32_t sequenceId = (args++)->AsInt32();

      // three possible argument combinations:
      // 1. float scale
      // 2. int32 height
      // 3. int32 height, int32 width
      float scale{-1.f};
      int32_t height{-1}, width{-1};

      // float (scale) or int32 (height)
      if (args->IsFloat()) {
        scale = args->AsFloat();
        if (!gtnosft::texture_request::validScale(scale)) {
          INFO("/get/texture %ld invalid scale %f", textureId, scale);
          return;
        }
      } else if (args->IsInt32()) {
        height = args->AsInt32();
        if (!gtnosft::texture_request::validDimension(height)) {
          INFO("/get/texture %ld invalid height %d", textureId, height);
          return;
        }
      } else {
        INFO(
          "/get/texture %ld scale (float) or height (int32) param was neither",
          textureId
        );
        return;
      }
      ++args;

      // optional int32 (width)
      std::optional<int32_t> requestedWidth;
      if (args->IsInt32()) requestedWidth = (args++)->AsInt32();
      if (!gtnosft::texture_request::validOptionalDimension(requestedWidth)) {
        INFO("/get/texture %ld invalid width %d", textureId, *requestedWidth);
        return;
      }
      width = requestedWidth.value_or(-1);

      // we don't have a client, ignore
      if (osctx->isBroadcasting()) return;

      PendingTextureKey key{textureId, scale, height, width};
      std::shared_ptr<PendingTexture> pending;
      {
        std::lock_guard<std::mutex> lock(pendingTexturesMutex);
        auto it = pendingTextures.find(key);
        if (it != pendingTextures.end()) {
          it->second->sequenceId = sequenceId;
          BENCH(
            it->second->trace = bench::begin(textureId, sequenceId);
            bench::count("texture_requests.coalesced");
          )
          return;
        }
        pending = std::make_shared<PendingTexture>();
        pending->sequenceId = sequenceId;
        pendingTextures.emplace(key, pending);
        BENCH(pending->trace = bench::begin(textureId, sequenceId);)
      }

      uint64_t session = clientSession.load();
      ctrl->enqueueAction([this, key, pending, session]() {
        renderPendingTexture(key, pending, session);
      }, "texture");
    }
  );

  routes.emplace(
    "/ack/chunk",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t chunkedId = (args++)->AsInt64();
      int32_t sequenceId = (args++)->AsInt32();
      int32_t chunkNum = (args++)->AsInt32();
      BENCH(
        static bench::Tally& rxAcks = bench::tally("rx.acks");
        bench::ScopedTally ackTimer(rxAcks);
      )
      chunkman->ack(chunkedId, sequenceId, chunkNum);
    }
  );

  // state
  routes.emplace(
    "/get/module/state",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();

      enqueueClientAction([this, moduleId]() {
        osctx->enqueueBundler(
          new ModuleStateBundler(moduleId, ctrl->box)
        );
      }, "module_state");
    }
  );

  routes.emplace(
    "/get/module/params/state",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();

      enqueueClientAction([this, moduleId]() {
        osctx->enqueueBundler(
          new ModuleParamsBundler({moduleId})
        );
      }, "params_state");
    }
  );

  // subscriptions
  routes.emplace(
    "/subscribe/module/lights",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();

      enqueueClientAction([this, moduleId]() {
        bool success = subman->subscribeModuleLights(moduleId);
        LightSubscriptionAckBundler* bundler =
          new LightSubscriptionAckBundler(moduleId, success);
        osctx->enqueueBundler(bundler);
      }, "subscribe_lights");
    }
  );

  routes.emplace(
    "/set/param/value",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();
      int32_t paramId = (args++)->AsInt32();
      float value = (args++)->AsFloat();
      bool needsAck = (args++)->AsBool();

      enqueueClientAction([=, this]() {
        ParamValueAckBundler* bundler = [=]() -> ParamValueAckBundler* {
          ParamValueAckBundler* ack =
            new ParamValueAckBundler(moduleId, paramId);

          rack::app::ModuleWidget* module =
            APP->scene->rack->getModule(moduleId);
          if (!module) return ack->fail();

          rack::app::ParamWidget* param = module->getParam(paramId);
          if (!param) return ack->fail();

          // clients ask for an ack on the last write of a drag
          bool isFinal = needsAck;
          if (!gtnosft::param_write::write(param, value, isFinal))
            return ack->fail();

          return ack->success(gtnosft::param_write::getValue(param));
        }();

        if (needsAck) {
          osctx->enqueueBundler(bundler);
        } else {
          delete bundler;
        }
      }, "param");
    }
  );

  for (auto [actionName, action] : {
    // /act/click/param
    std::pair{"click", gtnosft::param_interaction::Action::Click},
    // /act/press/param
    std::pair{"press", gtnosft::param_interaction::Action::Press},
    // /act/release/param
    std::pair{"release", gtnosft::param_interaction::Action::Release}
  }) {
    routes.emplace(
      std::string("/act/") + actionName + std::string("/param"),
      [this, action, actionName](
        osc::ReceivedMessage::const_iterator& args, const IpEndpointName&
      ) {
        int64_t moduleId = (args++)->AsInt64();
        int32_t paramId = (args++)->AsInt32();
        uint64_t session = clientSession.load();

        enqueueClientAction([this, actionName, action, moduleId, paramId, session]() {
          if (session != clientSession.load()) return;
          auto* module = APP->scene->rack->getModule(moduleId);
          auto* param = module ? module->getParam(paramId) : nullptr;

          auto complete = [this, actionName, moduleId, paramId, session](bool success) {
            std::scoped_lock lock(heartbeatMutex);

            if (osctx->isBroadcasting()) return;
            if (session != clientSession.load()) return;

            auto* module =
              success
                ? APP->scene->rack->getModule(moduleId)
                : nullptr;
            auto* param =
              module
                ? module->getParam(paramId)
                : nullptr;

            auto* ack = new ParamActionAckBundler(moduleId, paramId, actionName);
            if (success && param && param->getParamQuantity()) {
              WARN("ctrl %ld:%d %s success", moduleId, paramId, actionName);
              ack->success();
            } else {
              WARN("ctrl %ld:%d %s fail", moduleId, paramId, actionName);
              ack->fail();
            }

            osctx->enqueueBundler(ack);
          };

          if (param) {
            gtnosft::param_interaction::apply(
              action,
              param,
              std::move(complete)
            );
          } else {
            complete(false);
          }
        }, "param_action");
      }
    );
  }

  routes.emplace(
    "/set/audio/enabled",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();
      bool enabled = (args++)->AsInt32() != 0;
      int32_t port = (args++)->AsInt32();

      enqueueClientAction([=, this]() {
        Tx* audio = ctrl->getManagedAudio();
        bool ok = audio && audio->id == moduleId && !osctx->isBroadcasting()
          && (!enabled || (port > 0 && port < 65536));
        if (ok) {
          audio->setManagedStreamEnabled(enabled, osctx->getDirectHostIp(), port);
          osctx->pacer.setActive(enabled, std::chrono::steady_clock::now());
        }
        osctx->enqueueBundler(
          new AudioAckBundler("/ack/audio/enabled", moduleId, enabled, ok)
        );
        if (ok) ctrl->announceAudioStream();
      }, "audio");
    }
  );

  routes.emplace(
    "/set/audio/preset",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();
      int32_t preset = (args++)->AsInt32();

      enqueueClientAction([=, this]() {
        Tx* audio = ctrl->getManagedAudio();
        bool ok = audio && audio->id == moduleId && !osctx->isBroadcasting()
          && tx_af::isValidPreset(preset);
        if (ok) audio->setPreset(preset);
        osctx->enqueueBundler(
          new AudioAckBundler("/ack/audio/preset", moduleId, preset, ok)
        );
        if (ok) ctrl->announceAudioStream();
      }, "audio");
    }
  );

  routes.emplace(
    "/set/audio/stats",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();
      ChunkPacer::AudioStats stats;
      stats.underruns = (args++)->AsInt32();
      stats.lost = (args++)->AsInt32();
      stats.recovered = (args++)->AsInt32();
      stats.jitterMs = (args++)->AsFloat();
      stats.bufferMs = (args++)->AsFloat();

      enqueueClientAction([=, this]() {
        Tx* audio = ctrl->getManagedAudio();
        if (!audio || audio->id != moduleId || osctx->isBroadcasting()) return;

        TxClientStats clientStats;
        clientStats.underruns = stats.underruns;
        clientStats.lost = stats.lost;
        clientStats.recovered = stats.recovered;
        clientStats.jitterMs = stats.jitterMs;
        clientStats.bufferMs = stats.bufferMs;
        audio->setClientStats(clientStats);

        auto now = std::chrono::steady_clock::now();
        osctx->pacer.onStats(stats, now);
        BENCH(
          bench::gauge("audio.client.underruns", stats.underruns);
          bench::gauge("audio.client.lost", stats.lost);
          bench::sample("audio.client.jitter_ms", stats.jitterMs);
          bench::gauge("tx.pacing.rate_mbps", (int64_t)osctx->pacer.rateMbps(now));
        )
      }, "audio");
    }
  );

  routes.emplace(
    "/add/cable",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t inputModuleId = (args++)->AsInt64();
      int64_t outputModuleId = (args++)->AsInt64();
      int32_t inputPortId = (args++)->AsInt32();
      int32_t outputPortId = (args++)->AsInt32();

      std::string color = (args++)->AsString();

      int64_t returnId = -1;
      try {
        returnId = (args++)->AsInt64();
      } catch (const osc::WrongArgumentTypeException& e) {}

      enqueueClientAction([=, this]() {
        CableAckBundler* bundler = [&]() -> CableAckBundler* {
          CableAckBundler* ack =
            new CableAckBundler(CableAckType::Add, returnId);

          // ack success if cable already exists
          std::vector<int64_t> cableIds = APP->engine->getCableIds();
          for (int64_t cableId : cableIds) {
            rack::engine::Cable* cable = APP->engine->getCable(cableId);
            if (cable->inputModule->getId() != inputModuleId) continue;
            if (cable->outputModule->getId() != outputModuleId) continue;
            if (cable->inputId != inputPortId) continue;
            if (cable->outputId != outputPortId) continue;
            return ack->success(cableId);
          }

          rack::app::ModuleWidget* inputModule =
            APP->scene->rack->getModule(inputModuleId);
          if (!inputModule) return ack->fail();
          rack::app::ModuleWidget* outputModule =
            APP->scene->rack->getModule(outputModuleId);
          if (!outputModule) return ack->fail();

          rack::app::PortWidget* inputPort = inputModule->getInput(inputPortId);
          if (!inputPort) return ack->fail();
          rack::app::PortWidget* outputPort = outputModule->getOutput(outputPortId);
          if (!outputPort) return ack->fail();

          rack::app::CableWidget* cableWidget = new rack::app::CableWidget;
          cableWidget->inputPort = inputPort;
          cableWidget->outputPort = outputPort;
          cableWidget->color = rack::color::fromHexString(color);

          // updateCable handles creating and adding the engine::Cable
          cableWidget->updateCable();
          APP->scene->rack->addCable(cableWidget);

          rack::history::CableAdd* action = new rack::history::CableAdd;
          action->setCable(cableWidget);
          APP->history->push(action);

          return ack->success(cableWidget->getCable()->id);
        }();

        osctx->enqueueBundler(bundler);
      }, "cable");
    }
  );

  routes.emplace(
    "/remove/cable",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t cableId = (args++)->AsInt64();

      enqueueClientAction([=, this]() {
        CableAckBundler* bundler = [&]() -> CableAckBundler* {
          CableAckBundler* ack =
            new CableAckBundler(CableAckType::Remove);

          rack::app::CableWidget* cw =
            APP->scene->rack->getCable(cableId);
          if (!cw) return ack->fail(cableId);

          rack::history::CableRemove* action = new rack::history::CableRemove;
          action->setCable(cw);
          APP->history->push(action);

          APP->scene->rack->removeCable(cw);
          delete cw;
          return ack->success(cableId);
        }();

        osctx->enqueueBundler(bundler);
      }, "cable");
    }
  );

  routes.emplace(
    "/add/module",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      std::string pluginSlug = (args++)->AsString();
      std::string moduleSlug = (args++)->AsString();

      int64_t returnId = -1;
      try {
        returnId = (args++)->AsInt64();
      } catch (const osc::WrongArgumentTypeException& e) {}

      enqueueClientAction([=, this]() {
        rack::plugin::Model* model =
          gtnosft::util::findModel(pluginSlug, moduleSlug);

        // a second ctrl would be inert
        rack::app::ModuleWidget* mw = model && model != ctrl->getModel()
          ? gtnosft::util::addModuleToRow(APP->scene->rack, ctrl, model)
          : NULL;

        osctx->enqueueBundler(
          new ModuleAckBundler(
            ModuleAckType::Add,
            mw ? mw->module->id : -1,
            mw != NULL,
            returnId
          )
        );
      }, "module");
    }
  );

  routes.emplace(
    "/remove/module",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      int64_t moduleId = (args++)->AsInt64();

      enqueueClientAction([=, this]() {
        rack::app::ModuleWidget* mw = APP->scene->rack->getModule(moduleId);

        // this runs inside ctrl's step(), so ctrl can't delete itself
        bool ok = mw && mw != ctrl;
        if (ok) mw->removeAction();

        osctx->enqueueBundler(
          new ModuleAckBundler(ModuleAckType::Remove, moduleId, ok)
        );
      }, "module");
    }
  );

  routes.emplace(
    "/patch/open",
    [&](osc::ReceivedMessage::const_iterator& args, const IpEndpointName&) {
      std::string path = (args++)->AsString();
      enqueueClientAction([&, path]() {
        SceneAction::Create([&, path]() {
          APP->patch->load(path);
          APP->patch->path = path;
          APP->history->setSaved();
        });
      }, "patch_open");
    }
  );
};

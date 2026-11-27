#include <engine/Engine.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "test.hpp"
#include "Tx.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

namespace {

// one light-divider period: the engine-thread control sync runs once per 512 process() calls
void runControlTick(Tx& tx) {
  rack::engine::Module::ProcessArgs args;
  args.sampleRate = 48000.f;
  args.sampleTime = 1.f / 48000.f;
  args.frame = 0;
  for (int i = 0; i < 512; ++i) tx.process(args);
}

void runBypassTick(Tx& tx) {
  rack::engine::Module::ProcessArgs args;
  args.sampleRate = 48000.f;
  args.sampleTime = 1.f / 48000.f;
  args.frame = 0;
  for (int i = 0; i < 512; ++i) tx.processBypass(args);
}

int knob(Tx& tx) {
  return (int)tx.params[Tx::PRESET_PARAM].getValue();
}

struct EngineFixture {
  rack::Context context;
  EngineFixture() {
    rack::contextSet(&context);
    context.engine = new rack::engine::Engine;
  }
  ~EngineFixture() { rack::contextSet(nullptr); }
};

bool waitForStreaming(Tx& tx, bool want) {
  using namespace std::chrono_literals;
  auto deadline = std::chrono::steady_clock::now() + 3s;
  while (tx.streaming.load() != want) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

}

TEST(tx_module_defaults) {
  Tx tx;
  TxSnapshot snap = tx.getSnapshot();
  CHECK(!snap.managed);
  CHECK(!snap.config.enabled);
  CHECK(snap.config.host == "127.0.0.1");
  CHECK_EQ(snap.config.port, tx_af::DEFAULT_PORT);
  CHECK_EQ(snap.config.preset, tx_af::DEFAULT_PRESET);
  CHECK_EQ(snap.version, (uint64_t)0);
  CHECK_EQ(tx.getPreset(), tx_af::DEFAULT_PRESET);
  CHECK(!tx.getClientStats().valid);
}

TEST(tx_module_standalone_edit_bumps_version_once) {
  Tx tx;
  tx.setStandalone([](TxConfig& c) {
    c.enabled = true;
    c.host = "10.0.0.5";
    c.port = 9000;
  });
  TxSnapshot snap = tx.getSnapshot();
  CHECK_EQ(snap.version, (uint64_t)1);
  CHECK(snap.config.enabled);
  CHECK(snap.config.host == "10.0.0.5");
  CHECK_EQ(snap.config.port, 9000);

  tx.setStandalone([](TxConfig&) {});
  CHECK_EQ(tx.getSnapshot().version, (uint64_t)1);
}

TEST(tx_module_set_preset_validates) {
  Tx tx;
  tx.setPreset(2);
  CHECK_EQ(tx.getPreset(), 2);
  CHECK_EQ(tx.getStandaloneConfig().preset, 2);
  CHECK_EQ(tx.getSnapshot().version, (uint64_t)1);

  tx.setPreset(-1);
  tx.setPreset(tx_af::PRESET_COUNT);
  CHECK_EQ(tx.getPreset(), 2);
  CHECK_EQ(tx.getSnapshot().version, (uint64_t)1);

  tx.setPreset(2);
  CHECK_EQ(tx.getSnapshot().version, (uint64_t)1);
}

TEST(tx_module_attach_starts_disabled) {
  Tx tx;
  tx.setStandalone([](TxConfig& c) {
    c.enabled = true;
    c.host = "10.0.0.5";
  });
  uint64_t before = tx.getSnapshot().version;

  tx.attachToCtrl();
  TxSnapshot snap = tx.getSnapshot();
  CHECK(tx.isManaged());
  CHECK(snap.managed);
  CHECK(!snap.config.enabled);
  CHECK_EQ(snap.version, before + 1);
  CHECK(tx.getStandaloneConfig().enabled);
}

TEST(tx_module_attach_carries_preset_and_clears_stats) {
  Tx tx;
  tx.setPreset(3);
  TxClientStats stats;
  stats.underruns = 5;
  tx.setClientStats(stats);

  tx.attachToCtrl();
  CHECK_EQ(tx.getSnapshot().config.preset, 3);
  CHECK(!tx.getClientStats().valid);
  CHECK_EQ(tx.getClientStats().underruns, 0);
}

TEST(tx_module_managed_enable_uses_client_address) {
  Tx tx;
  tx.attachToCtrl();
  tx.setManagedStreamEnabled(true, "192.168.1.9", 9001);
  TxSnapshot snap = tx.getSnapshot();
  CHECK(snap.config.enabled);
  CHECK(snap.config.host == "192.168.1.9");
  CHECK_EQ(snap.config.port, 9001);
  CHECK(tx.getStandaloneConfig().host == "127.0.0.1");
}

TEST(tx_module_managed_disable_keeps_address) {
  Tx tx;
  tx.attachToCtrl();
  tx.setManagedStreamEnabled(true, "192.168.1.9", 9001);
  tx.setManagedStreamEnabled(false, "", 0);
  TxSnapshot snap = tx.getSnapshot();
  CHECK(!snap.config.enabled);
  CHECK(snap.config.host == "192.168.1.9");
  CHECK_EQ(snap.config.port, 9001);
}

TEST(tx_module_managed_enable_ignored_when_standalone) {
  Tx tx;
  uint64_t before = tx.getSnapshot().version;
  tx.setManagedStreamEnabled(true, "192.168.1.9", 7747);
  TxSnapshot snap = tx.getSnapshot();
  CHECK(!snap.config.enabled);
  CHECK(snap.config.host == "127.0.0.1");
  CHECK_EQ(snap.version, before);
}

TEST(tx_module_reattach_is_a_noop) {
  Tx tx;
  tx.attachToCtrl();
  tx.setManagedStreamEnabled(true, "192.168.1.9", 7747);
  uint64_t before = tx.getSnapshot().version;

  tx.attachToCtrl();
  CHECK(tx.getSnapshot().config.enabled);
  CHECK_EQ(tx.getSnapshot().version, before);
}

TEST(tx_module_detach_restores_standalone) {
  Tx tx;
  tx.setStandalone([](TxConfig& c) {
    c.enabled = true;
    c.host = "10.0.0.5";
    c.port = 9000;
  });
  tx.attachToCtrl();
  tx.setManagedStreamEnabled(true, "192.168.1.9", 7747);

  tx.detachFromCtrl();
  TxSnapshot snap = tx.getSnapshot();
  CHECK(!tx.isManaged());
  CHECK(snap.config.host == "10.0.0.5");
  CHECK_EQ(snap.config.port, 9000);
  CHECK(snap.config.enabled);
}

TEST(tx_module_preset_is_shared_across_modes) {
  Tx tx;
  tx.attachToCtrl();
  tx.setPreset(0);
  tx.detachFromCtrl();
  CHECK_EQ(tx.getStandaloneConfig().preset, 0);
  CHECK_EQ(tx.getPreset(), 0);
}

TEST(tx_module_client_stats_round_trip) {
  Tx tx;
  TxClientStats stats;
  stats.underruns = 1;
  stats.lost = 2;
  stats.recovered = 3;
  stats.jitterMs = 4.5f;
  stats.bufferMs = 6.5f;
  tx.setClientStats(stats);

  TxClientStats read = tx.getClientStats();
  CHECK_EQ(read.underruns, 1);
  CHECK_EQ(read.lost, 2);
  CHECK_EQ(read.recovered, 3);
  CHECK_EQ(read.jitterMs, 4.5f);
  CHECK_EQ(read.bufferMs, 6.5f);
  CHECK(read.valid);
}

TEST(tx_module_json_round_trip) {
  Tx a;
  a.dcFilterEnabled = false;
  a.setStandalone([](TxConfig& c) {
    c.enabled = true;
    c.host = "10.0.0.5";
    c.port = 9000;
  });
  a.setPreset(2);

  json_t* j = a.dataToJson();
  Tx b;
  b.dataFromJson(j);
  json_decref(j);

  CHECK(!b.dcFilterEnabled);
  CHECK(b.getStandaloneConfig() == a.getStandaloneConfig());
  CHECK_EQ(b.getPreset(), 2);
}

TEST(tx_module_json_saves_standalone_while_managed) {
  Tx tx;
  tx.setStandalone([](TxConfig& c) { c.host = "10.0.0.5"; });
  tx.attachToCtrl();
  tx.setManagedStreamEnabled(true, "192.168.1.9", 7747);

  json_t* j = tx.dataToJson();
  const char* host = json_string_value(json_object_get(j, "host"));
  CHECK(host && std::string(host) == "10.0.0.5");
  json_t* enabled = json_object_get(j, "enabled");
  CHECK(json_is_boolean(enabled));
  CHECK(!json_boolean_value(enabled));
  json_decref(j);
}

TEST(tx_module_json_rejects_invalid_values) {
  for (int port : {70000, 0}) {
    Tx tx;
    json_t* j = json_object();
    json_object_set_new(j, "preset", json_integer(99));
    json_object_set_new(j, "host", json_string(""));
    json_object_set_new(j, "port", json_integer(port));
    tx.dataFromJson(j);
    json_decref(j);

    CHECK(tx.getStandaloneConfig() == TxConfig{});
    CHECK_EQ(tx.getSnapshot().version, (uint64_t)0);
  }
}

TEST(tx_module_knob_follows_loaded_preset) {
  Tx tx;
  tx.setPreset(3);
  runControlTick(tx);
  CHECK_EQ(knob(tx), 3);
  CHECK_EQ(tx.getPreset(), 3);
}

TEST(tx_module_knob_follows_external_preset_change) {
  Tx tx;
  runControlTick(tx);
  tx.setPreset(0);
  runControlTick(tx);
  CHECK_EQ(knob(tx), 0);
}

TEST(tx_module_knob_turn_sets_preset) {
  Tx tx;
  runControlTick(tx);
  tx.params[Tx::PRESET_PARAM].setValue(2.f);
  runControlTick(tx);
  CHECK_EQ(tx.getPreset(), 2);
  CHECK_EQ(tx.getStandaloneConfig().preset, 2);
  CHECK_EQ(knob(tx), 2);
}

TEST(tx_module_knob_turn_sets_preset_while_managed) {
  Tx tx;
  tx.attachToCtrl();
  runControlTick(tx);
  tx.params[Tx::PRESET_PARAM].setValue(0.f);
  runControlTick(tx);
  tx.detachFromCtrl();
  CHECK_EQ(tx.getPreset(), 0);
  CHECK_EQ(tx.getStandaloneConfig().preset, 0);
}

TEST(tx_module_knob_turn_never_blocks_on_config_lock) {
  using namespace std::chrono_literals;
  Tx tx;
  runControlTick(tx);

  // setStandalone runs its callback under the config lock: hold it there
  std::atomic<bool> held{false}, release{false};
  std::thread holder([&]() {
    tx.setStandalone([&](TxConfig&) {
      held = true;
      while (!release) std::this_thread::sleep_for(1ms);
    });
  });
  while (!held) std::this_thread::sleep_for(1ms);

  tx.params[Tx::PRESET_PARAM].setValue(0.f);
  auto start = std::chrono::steady_clock::now();
  runControlTick(tx);
  auto blocked = std::chrono::steady_clock::now() - start;

  CHECK(blocked < 500ms);
  CHECK_EQ(tx.getPreset(), tx_af::DEFAULT_PRESET);  // not applied yet

  release = true;
  holder.join();

  runControlTick(tx);
  CHECK_EQ(tx.getPreset(), 0);  // retried once the lock was free
}

TEST(tx_module_bypass_flag_follows_dispatch) {
  Tx tx;
  runBypassTick(tx);
  CHECK(tx.bypassed.load());
  runControlTick(tx);
  CHECK(!tx.bypassed.load());
}

TEST(tx_module_knob_syncs_while_bypassed) {
  Tx tx;
  runBypassTick(tx);
  tx.setPreset(3);
  runBypassTick(tx);
  CHECK_EQ(knob(tx), 3);

  tx.params[Tx::PRESET_PARAM].setValue(0.f);
  runBypassTick(tx);
  CHECK_EQ(tx.getPreset(), 0);
}

TEST(tx_module_bypass_stops_and_unbypass_restarts_stream) {
  EngineFixture fixture;
  rack::engine::Engine* engine = fixture.context.engine;

  Tx* tx = new Tx;
  tx->id = 4242;
  engine->addModule(tx);         // starts the streamer thread
  engine->setMasterModule(tx);   // Tx's own clock now steps the engine
  // UDP needs no listener; nothing has to receive these packets
  tx->setStandalone([](TxConfig& c) { c.enabled = true; c.host = "127.0.0.1"; c.port = 47747; });

  CHECK(waitForStreaming(*tx, true));
  uint16_t epochBefore = tx->epoch.load();

  engine->bypassModule(tx, true);
  CHECK(waitForStreaming(*tx, false));
  CHECK(tx->getSnapshot().config.enabled);   // announcement state is untouched

  engine->bypassModule(tx, false);
  CHECK(waitForStreaming(*tx, true));
  CHECK(tx->epoch.load() != epochBefore);    // restart is a new epoch

  engine->removeModule(tx);
  delete tx;
}

#include "Tx.hpp"
#include "audio/AudioStreamer.hpp"
#include "audio/EngineClock.hpp"

#include <cmath>
#include <cstdlib>

Tx::Tx() {
  config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

  configParam(LEVEL_PARAM, 0.f, 2.f, 1.f, "Level", " dB", -10, 40);

  std::vector<std::string> presetNames;
  for (const tx_af::Preset& preset : tx_af::PRESETS)
    presetNames.push_back(preset.name);
  configSwitch(
    PRESET_PARAM,
    0.f, tx_af::PRESET_COUNT - 1, tx_af::DEFAULT_PRESET,
    "Preset", presetNames
  );
  paramQuantities[PRESET_PARAM]->randomizeEnabled = false;

  configInput(LEFT_INPUT, "Left");
  configInput(RIGHT_INPUT, "Right");

  configLight(QUALITY_LIGHT, "Quality Preset");
  configLight(STATUS_LIGHT, "Status");
  lightDivider.setDivision(512);

  for (auto& filter : dcFilters) filter.setCutoffFreq(10.f / 48000.f);

  // randomizing the epoch per instance helps prevent an edge case
  // where packets are improperly judged as stragglers and dropped
  epoch = (uint16_t)rack::random::u64();

  engineClock = std::make_unique<tx_af::EngineClock>(this);
}

Tx::~Tx() {
  engineClock.reset();
  stopStreamer();
}

bool Tx::isMaster() {
  return APP->engine->getMasterModule() == this;
}

void Tx::setMaster(bool master) {
  if (master) {
    APP->engine->setMasterModule(this);
  } else if (isMaster()) {
    APP->engine->setMasterModule(NULL);
  }
}

void Tx::stopStreamer() {
  if (!streamer) return;
  streamer->stop();
  streamer.reset();
}

void Tx::onAdd(const AddEvent& e) {
  if (!streamer) streamer = std::make_unique<tx_af::AudioStreamer>(this);
  streamer->start();
}

void Tx::onRemove(const RemoveEvent& e) {
  stopStreamer();
}

void Tx::onSampleRateChange(const SampleRateChangeEvent& e) {
  for (auto& filter : dcFilters) filter.setCutoffFreq(10.f * e.sampleTime);
  engineSampleRate = e.sampleRate;
}

void Tx::process(const ProcessArgs& args) {
  if (bypassed.load(std::memory_order_relaxed))
    bypassed.store(false, std::memory_order_relaxed);

  const float gain = std::pow(params[LEVEL_PARAM].getValue(), 2.f);
  const bool rightConnected = inputs[RIGHT_INPUT].isConnected();

  dsp::Frame<2> frame;
  for (int c = 0; c < 2; ++c) {
    int input = (c == 1 && rightConnected) ? RIGHT_INPUT : LEFT_INPUT;

    float v = inputs[input].getVoltageSum() / 10.f;
    if (!std::isfinite(v)) v = 0.f;

    if (dcFilterEnabled) {
      dcFilters[c].process(v);
      v = dcFilters[c].highpass();
    }

    v *= gain;
    frame.samples[c] = v;
    vuMeters[c].process(args.sampleTime, v);
  }

  if (streaming.load(std::memory_order_relaxed)) {
    if (ring.full()) ringOverflows.fetch_add(1, std::memory_order_relaxed);
    else ring.push(frame);
  }

  if (lightDivider.process()) stepControls();
}

void Tx::processBypass(const ProcessArgs& args) {
  if (!bypassed.load(std::memory_order_relaxed)) {
    bypassed.store(true, std::memory_order_relaxed);
    for (auto& meter : vuMeters) meter.reset();
  }
  if (lightDivider.process()) stepControls();
}

void Tx::stepControls() {
  syncPresetKnob();

  {
    float r = 0.f, g = 0.f, b = 0.f;
    bool streamingEnabled = streaming.load(std::memory_order_relaxed);
    if (sendFailing.load(std::memory_order_relaxed)) {
      r = 1.f;
    } else if (streamingEnabled) {
      r = 1.f;
      g = 1.f;
      b = 1.f;
    } else if (managed.load(std::memory_order_relaxed)) {
      r = 0.25f;
      g = 0.25f;
      b = 0.25f;
    }
    lights[STATUS_LIGHT + 0].setBrightness(r);
    lights[STATUS_LIGHT + 1].setBrightness(g);
    lights[STATUS_LIGHT + 2].setBrightness(b);
  }

  {
    float r = 0.f, g = 0.f, b = 0.f;
    int currentPreset = getPreset();
    if (currentPreset == 0) {
      r = 1.f;
    } else if (currentPreset == 1) {
      r = 1.f;
      g = 1.f;
    } else if (currentPreset == 2) {
      g = 1.f;
    } else if (currentPreset == 3) {
      r = 1.f;
      g = 1.f;
      b = 1.f;
    }
    lights[QUALITY_LIGHT + 0].setBrightness(r);
    lights[QUALITY_LIGHT + 1].setBrightness(g);
    lights[QUALITY_LIGHT + 2].setBrightness(b);
  }

  for (int c = 0; c < 2; ++c) {
    int base = VU_LIGHTS + c * 6;
    lights[base + 0].setBrightness(vuMeters[c].getBrightness(0, 0));
    lights[base + 1].setBrightness(vuMeters[c].getBrightness(-6, -3));
    lights[base + 2].setBrightness(vuMeters[c].getBrightness(-12, -6));
    lights[base + 3].setBrightness(vuMeters[c].getBrightness(-24, -12));
    lights[base + 4].setBrightness(vuMeters[c].getBrightness(-36, -24));
    lights[base + 5].setBrightness(vuMeters[c].getBrightness(-48, -36));
  }
}

void Tx::syncPresetKnob() {
  int currentKnobValue = (int)std::round(params[PRESET_PARAM].getValue());
  int currentPreset = getPreset();

  if (lastPresetKnobValue >= 0 && currentKnobValue != lastPresetKnobValue) {
    if (trySetPreset(currentKnobValue)) lastPresetKnobValue = currentKnobValue;
    return;
  }

  if (currentKnobValue != currentPreset)
    params[PRESET_PARAM].setValue((float)currentPreset);
  lastPresetKnobValue = currentPreset;
}

void Tx::updateConfig(const std::function<void()>& update) {
  std::lock_guard<std::mutex> lock(configMutex);
  TxConfig priorConfig = getEffectiveConfig();
  update();
  presetCache = getEffectiveConfig().preset;
  if (!(getEffectiveConfig() == priorConfig)) ++version;
}

void Tx::setPreset(int preset) {
  updateConfig([&]() {
    if (!tx_af::isValidPreset(preset)) return;
    standaloneConfig.preset = preset;
    managedConfig.preset = preset;
  });
}

bool Tx::trySetPreset(int preset) {
  std::unique_lock<std::mutex> lock(configMutex, std::try_to_lock);
  if (!lock.owns_lock()) return false;
  if (!tx_af::isValidPreset(preset)) return true;

  bool changed = getEffectiveConfig().preset != preset;
  standaloneConfig.preset = preset;
  managedConfig.preset = preset;
  presetCache = preset;
  if (changed) ++version;
  return true;
}

TxSnapshot Tx::getSnapshot() {
  std::lock_guard<std::mutex> lock(configMutex);
  return {getEffectiveConfig(), managed.load(), version};
}

TxConfig Tx::getStandaloneConfig() {
  std::lock_guard<std::mutex> lock(configMutex);
  return standaloneConfig;
}

void Tx::setStandalone(const std::function<void(TxConfig&)>& editConfig) {
  updateConfig([&]() { editConfig(standaloneConfig); });
}

void Tx::attachToCtrl() {
  updateConfig([&]() {
    if (managed) return;
    managedConfig.enabled = false;
    managedConfig.preset = standaloneConfig.preset;
    stats = {};
    managed = true;
  });
}

void Tx::detachFromCtrl() {
  updateConfig([&]() { managed = false; });
}

void Tx::setManagedStreamEnabled(bool enabled, const std::string& host, int port) {
  updateConfig([&]() {
    if (!managed) return;
    managedConfig.enabled = enabled;
    if (enabled) {
      managedConfig.host = host;
      managedConfig.port = port;
    }
  });
}

void Tx::setClientStats(const TxClientStats& newStats) {
  std::lock_guard<std::mutex> lock(configMutex);
  stats = newStats;
  stats.valid = true;
}

TxClientStats Tx::getClientStats() {
  std::lock_guard<std::mutex> lock(configMutex);
  return stats;
}

json_t* Tx::dataToJson() {
  TxConfig c = getStandaloneConfig();
  json_t* rootJ = json_object();
  json_object_set_new(rootJ, "dcFilter", json_boolean(dcFilterEnabled));
  json_object_set_new(rootJ, "enabled", json_boolean(c.enabled));
  json_object_set_new(rootJ, "preset", json_integer(c.preset));
  json_object_set_new(rootJ, "host", json_string(c.host.c_str()));
  json_object_set_new(rootJ, "port", json_integer(c.port));
  return rootJ;
}

void Tx::dataFromJson(json_t* rootJ) {
  if (json_t* j = json_object_get(rootJ, "dcFilter"))
    dcFilterEnabled = json_boolean_value(j);

  setStandalone([&](TxConfig& cfg) {
    if (json_t* j = json_object_get(rootJ, "enabled"))
      cfg.enabled = json_boolean_value(j);
    if (json_t* j = json_object_get(rootJ, "preset")) {
      int preset = (int)json_integer_value(j);
      if (tx_af::isValidPreset(preset)) cfg.preset = preset;
    }
    if (json_t* j = json_object_get(rootJ, "host")) {
      const char* host = json_string_value(j);
      if (host && *host) cfg.host = host;
    }
    if (json_t* j = json_object_get(rootJ, "port")) {
      int port = (int)json_integer_value(j);
      if (port > 0 && port < 65536) cfg.port = port;
    }
  });
}

namespace {

struct ConfigField : ui::TextField {
  std::function<void(const std::string&)> commit;

  ConfigField() { box.size.x = 140; }

  void onAction(const ActionEvent& e) override {
    if (commit) commit(text);
    if (ui::MenuOverlay* overlay = getAncestorOfType<ui::MenuOverlay>())
      overlay->requestDelete();
    e.consume(this);
  }
};

}

TxWidget::TxWidget(Tx* module) {
  setModule(module);
  setPanel(createPanel(asset::plugin(pluginInstance, "res/Tx.svg")));

  RectangleLight<RedGreenBlueLight>* statusLight =
    createLight<RectangleLight<RedGreenBlueLight>>(
      mm2px(Vec(10.68, 20.369)),
      module,
      Tx::STATUS_LIGHT
    );
  statusLight->box.size = mm2px(Vec(4.f, 1.f));
  statusLight->bgColor = rack::color::fromHexString("#00b16a");
  addChild(statusLight);

  for (int c = 0; c < 2; ++c) {
    float x = c == 0 ? 9.691f : 15.709f;
    int base = Tx::VU_LIGHTS + c * 6;

    float y = 25.899f;
    float rowStep = 5.297f;

    addChild(createLightCentered<SmallLight<RedLight>>(
      mm2px(Vec(x, y)), module, base)
    );

    for (int row = 1; row <= 2; ++row)
      addChild(createLightCentered<SmallLight<YellowLight>>(
        mm2px(Vec(x, y + rowStep * row)), module, base + row)
      );

    for (int row = 3; row < 6; ++row)
      addChild(createLightCentered<SmallLight<GreenLight>>(
        mm2px(Vec(x, y + rowStep * row)), module, base + row)
      );
  }

  addParam(createParamCentered<Davies1900hLargeWhiteKnob>(mm2px(Vec(12.7, 71.862)), module, Tx::LEVEL_PARAM));

  addChild(createLight<TinyLight<RedGreenBlueLight>>(
    mm2px(Vec(17.091, 86.928)), module, Tx::QUALITY_LIGHT
  ));
  BefacoTinyKnob* presetKnob =
    createParamCentered<BefacoTinyKnob>(mm2px(Vec(12.7, 90.1)), module, Tx::PRESET_PARAM);
  presetKnob->minAngle = -0.333 * M_PI;
  presetKnob->maxAngle = 0.333 * M_PI;
  addParam(presetKnob);

  addInput(createInputCentered<PJ301MPort>(mm2px(Vec(7.285, 101.859)), module, Tx::LEFT_INPUT));
  addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.122, 101.859)), module, Tx::RIGHT_INPUT));
}

void TxWidget::step() {
  ModuleWidget::step();

  Tx* module = getModule<Tx>();
  if (!module) return;

  engine::Engine* engine = APP->engine;

  if (!engine->getMasterModule() && module->streaming.load())
    module->setMaster(true);

  if (module->isMaster())
    engine->setSuggestedSampleRate(tx_af::SAMPLE_RATE);
}

void TxWidget::appendContextMenu(Menu* menu) {
  Tx* module = getModule<Tx>();
  if (!module) return;

  menu->addChild(new MenuSeparator);
  menu->addChild(createBoolMenuItem("Master audio module", "",
    [=]() { return module->isMaster(); },
    [=](bool on) { module->setMaster(on); }
  ));
  menu->addChild(createBoolPtrMenuItem("DC blocker", "", &module->dcFilterEnabled));

  std::vector<std::string> labels;
  for (const tx_af::Preset& p : tx_af::PRESETS) labels.push_back(p.name);
  menu->addChild(createIndexSubmenuItem("Preset", labels,
    [=]() { return (size_t)module->getPreset(); },
    [=](size_t i) { module->setPreset((int)i); }
  ));
  menu->addChild(new MenuSeparator);

  if (module->isManaged()) {
    TxSnapshot snap = module->getSnapshot();
    menu->addChild(createMenuLabel("Managed mode"));
    menu->addChild(createMenuLabel(
      snap.config.enabled
        ? string::f("Streaming to %s:%d", snap.config.host.c_str(), snap.config.port)
        : "Not streaming"
    ));
    TxClientStats s = module->getClientStats();
    if (s.valid) {
      menu->addChild(createMenuLabel(string::f(
        "Client: %d underruns, %d lost, %d recovered", s.underruns, s.lost, s.recovered
      )));
      menu->addChild(createMenuLabel(string::f(
        "Jitter %.1f ms, buffer %.1f ms", s.jitterMs, s.bufferMs
      )));
    } else {
      menu->addChild(createMenuLabel("No client stats yet"));
    }
  } else {
    TxConfig config = module->getStandaloneConfig();

    menu->addChild(createBoolMenuItem("Stream enabled", "",
      [=]() { return module->getStandaloneConfig().enabled; },
      [=](bool on) { module->setStandalone([&](TxConfig& c) { c.enabled = on; }); }
    ));

    menu->addChild(createMenuLabel("Destination host (Enter to apply)"));
    ConfigField* hostField = new ConfigField;
    hostField->setText(config.host);
    hostField->commit = [=](const std::string& text) {
      std::string host = string::trim(text);
      if (host.empty()) return;
      module->setStandalone([&](TxConfig& c) { c.host = host; });
    };
    menu->addChild(hostField);

    menu->addChild(createMenuLabel("Destination port (Enter to apply)"));
    ConfigField* portField = new ConfigField;
    portField->setText(std::to_string(config.port));
    portField->commit = [=](const std::string& text) {
      char* end = nullptr;
      long port = std::strtol(text.c_str(), &end, 10);
      if (end == text.c_str() || port <= 0 || port > 65535) return;
      module->setStandalone([&](TxConfig& c) { c.port = (int)port; });
    };
    menu->addChild(portField);
  }

  if (uint32_t dropped = module->ringOverflows.load())
    menu->addChild(createMenuLabel(string::f("Dropped %u frames (ring full)", dropped)));
}

Model* modelTx = createModel<Tx, TxWidget>("Tx");

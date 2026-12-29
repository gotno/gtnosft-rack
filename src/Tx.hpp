#pragma once
#include "plugin.hpp"
#include "audio/Packet.hpp"
#include "audio/Presets.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace tx_af { class AudioStreamer; class EngineClock; }

struct TxConfig {
  bool enabled = false;
  std::string host = "127.0.0.1";
  int port = tx_af::DEFAULT_PORT;
  int preset = tx_af::DEFAULT_PRESET;

  bool operator==(const TxConfig&) const = default;
};

// the client's latest /audio/stats, cumulative counts
struct TxClientStats {
  int underruns = 0;
  int lost = 0;
  int recovered = 0;
  float jitterMs = 0.f;
  float bufferMs = 0.f;
  bool valid = false;
};

struct TxSnapshot {
  TxConfig config;
  bool managed = false;
  uint64_t version = 0;
};

struct Tx : Module {
  enum ParamId { LEVEL_PARAM, PRESET_PARAM, PARAMS_LEN };
  enum InputId { LEFT_INPUT, RIGHT_INPUT, INPUTS_LEN };
  enum OutputId { OUTPUTS_LEN };
  enum LightId { ENUMS(QUALITY_LIGHT, 3), ENUMS(STATUS_LIGHT, 3), ENUMS(VU_LIGHTS, 12), LIGHTS_LEN };

  // engine thread -> streamer thread (single producer, single consumer).
  // 16384 frames is 340 ms at 48 kHz, 85 ms at 192 kHz.
  dsp::RingBuffer<dsp::Frame<2>, 16384> ring;
  // set by the streamer; process() only pushes while it's true
  std::atomic<bool> streaming{false};
  std::atomic<float> engineSampleRate{0.f};
  std::atomic<uint32_t> ringOverflows{0};
  std::atomic<uint16_t> epoch{0};
  std::atomic<bool> sendFailing{false};
  // engine thread -> streamer: true while Rack is calling processBypass()
  std::atomic<bool> bypassed{false};
  bool dcFilterEnabled = true;

  Tx();
  ~Tx() override;

  void process(const ProcessArgs& args) override;
  void processBypass(const ProcessArgs& args) override;
  void onAdd(const AddEvent& e) override;
  void onRemove(const RemoveEvent& e) override;
  void onSampleRateChange(const SampleRateChangeEvent& e) override;
  json_t* dataToJson() override;
  void dataFromJson(json_t* rootJ) override;

  uint32_t streamId() const { return (uint32_t)id; }

  TxSnapshot getSnapshot();

  bool isManaged() const { return managed.load(); }
  TxConfig getStandaloneConfig();
  void setStandalone(const std::function<void(TxConfig&)>& editConfig);

  void attachToCtrl();
  void detachFromCtrl();

  void setManagedStreamEnabled(bool enabled, const std::string& host, int port);

  // the preset is shared by both modes; the knob, menu and client all set it
  int getPreset() const { return presetCache.load(); }
  void setPreset(int preset);

  void setClientStats(const TxClientStats& newStats);
  TxClientStats getClientStats();

  bool isMaster();
  void setMaster(bool master);

private:
  dsp::RCFilter dcFilters[2];
  dsp::VuMeter2 vuMeters[2];
  dsp::ClockDivider lightDivider;

  std::mutex configMutex;
  TxConfig standaloneConfig;
  TxConfig managedConfig;
  std::atomic<bool> managed{false};  // written under configMutex
  uint64_t version = 0;
  TxClientStats stats;
  std::atomic<int> presetCache{tx_af::DEFAULT_PRESET};
  int lastPresetKnobValue = -1;  // engine thread

  std::unique_ptr<tx_af::AudioStreamer> streamer;
  std::unique_ptr<tx_af::EngineClock> engineClock;

  const TxConfig& getEffectiveConfig() const {
    return managed ? managedConfig : standaloneConfig;
  }
  // runs change under the lock and bumps version if the effective config moved
  void updateConfig(const std::function<void()>& change);
  void stopStreamer();
  void stepControls();
  void syncPresetKnob();
  // engine thread: never blocks; false means the config lock was busy
  bool trySetPreset(int preset);
};

struct TxWidget : ModuleWidget {
  TxWidget(Tx* module);
  void step() override;
  void appendContextMenu(Menu* menu) override;
};

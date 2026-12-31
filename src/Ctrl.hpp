#include "plugin.hpp"
#include "bench/Bench.hpp"

#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <utility>

struct Ctrl;
struct OscSender;
struct OscReceiver;
struct ChunkedManager;
struct SubscriptionManager;
struct Tx;

typedef std::function<void(void)> Action;

struct SceneAction : rack::widget::Widget {
  static void Create(Action action) {
    SceneAction* sceneAction = new SceneAction(action);
    APP->scene->addChild(sceneAction);
  }

  Action action;

  SceneAction(Action a) : action(a) {}

  void step() override {
    action();
    requestDelete();
  }
};

struct Ctrl : Module {
  enum ParamId {
    PARAMS_LEN
  };
  enum InputId {
    INPUTS_LEN
  };
  enum OutputId {
    OUTPUTS_LEN
  };
  enum LightId {
    TX_LIGHT,
    HEARTBEAT_IN_LIGHT,
    HEARTBEAT_OUT_LIGHT,
    LIGHTS_LEN
  };

  bool broadcasting{true};

  rack::dsp::PulseGenerator txPulse;
  rack::dsp::PulseGenerator hbInPulse;
  rack::dsp::PulseGenerator hbOutPulse;

  rack::dsp::ClockDivider lightDivider;

  rack::dsp::SchmittTrigger broadcastEchoThreshold;

  Ctrl();
  void process(const ProcessArgs &args) override;
};

struct CtrlWidget : ModuleWidget {
  OscSender* osctx = NULL;
  OscReceiver* oscrx = NULL;
  ChunkedManager* chunkman = NULL;
  SubscriptionManager* subman = NULL;

  CtrlWidget(Ctrl* module);
  ~CtrlWidget();

  virtual void step() override;
  void appendContextMenu(Menu* menu) override;

  int64_t managedAudioId = -1;
  int announcedAudioPreset = -1;
  Tx* getManagedAudio();
  void stepAudioExpander();
  void announceAudioStream();

  // what the heartbeat reports about the module and cable lists
  void stepListMarkers();
  static constexpr std::chrono::milliseconds LIST_MARKER_INTERVAL{500};
  std::chrono::steady_clock::time_point nextListMarkerUpdate{};

  void onClientRegistered();
  void onClientGone();

  // enqueue actions that need to run on the render thread.
  // tag must be a string literal; it names the action in bench reports
  struct QueuedAction {
    Action action;
    const char* tag;
    BENCH(bench::time_point enqueuedAt;)
  };
  std::queue<QueuedAction> actionQueue;
  std::mutex actionMutex;
  void enqueueAction(Action action, const char* tag = "other");
  void processActionQueue();

  // actions run in order until this much of a frame is used; the rest
  // carry over to the next frame (at least one action runs per frame)
  static constexpr std::chrono::milliseconds ACTION_BUDGET{8};
  std::deque<QueuedAction> pendingActions;
  BENCH(std::atomic<bool> actionBudgetEnabled{true};)
};

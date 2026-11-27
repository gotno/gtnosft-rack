#include <engine/Engine.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "test.hpp"
#include "audio/EngineClock.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>

namespace {

using namespace std::chrono_literals;

struct ClockedModule : rack::engine::Module {
  std::atomic<int> processed{0};
  std::unique_ptr<tx_af::EngineClock> clock;

  ClockedModule() {
    id = 42;
    config(0, 0, 0, 0);
  }

  void process(const ProcessArgs&) override {
    ++processed;
  }
};

struct Fixture {
  rack::Context context;

  Fixture() {
    rack::contextSet(&context);
    context.engine = new rack::engine::Engine;
  }

  ~Fixture() {
    rack::contextSet(nullptr);
  }

  ClockedModule* startClock() {
    auto* module = new ClockedModule;
    context.engine->addModule(module);
    context.engine->setMasterModule(module);
    module->clock = std::make_unique<tx_af::EngineClock>(module);
    return module;
  }
};

bool waitForSteps(const ClockedModule& module) {
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (module.processed.load() <= 100) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

}

TEST(engine_clock_steps_the_engine_while_master) {
  Fixture fixture;
  auto* module = fixture.startClock();
  CHECK(waitForSteps(*module));
  fixture.context.engine->removeModule(module);
  delete module;
}

// used for testing
// TEST(engine_clock_joins_quickly_on_widget_style_removal) {
//   Fixture fixture;
//   auto* module = fixture.startClock();
//   CHECK(waitForSteps(*module));
//   const auto start = std::chrono::steady_clock::now();
//   fixture.context.engine->removeModule(module);
//   delete module;
//   CHECK(std::chrono::steady_clock::now() - start < 500ms);
// }
//
// TEST(engine_clock_teardown_under_engine_clear) {
//   Fixture fixture;
//   int slowClears = 0;
//   for (int i = 0; i < 20; ++i) {
//     auto* module = fixture.startClock();
//     const bool stepped = waitForSteps(*module);
//     CHECK(stepped);
//     const auto start = std::chrono::steady_clock::now();
//     fixture.context.engine->clear();
//     if (std::chrono::steady_clock::now() - start >= 1s) ++slowClears;
//     std::this_thread::sleep_for(50ms);
//     if (!stepped) break;
//   }
//   std::printf("  engine clear >= 1s: %d/20\n", slowClears);
// }

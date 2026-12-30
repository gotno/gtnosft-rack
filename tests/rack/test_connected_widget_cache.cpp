// The standalone harness owns an Engine; plugin code only uses Rack's public API.
#include <engine/Engine.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "test.hpp"
#include "texture/ConnectedWidgetCache.hpp"

namespace {

namespace cache = gtnosft::connected_widgets;
using namespace std::chrono_literals;

struct FakeModule : rack::engine::Module {
  static inline int alive = 0;
  FakeModule() {
    ++alive;
    config(1, 0, 0, 0);
  }
  ~FakeModule() { --alive; }
};

struct FakeModel : rack::plugin::Model {
  int built = 0;

  rack::engine::Module* createModule() override {
    ++built;
    auto* module = new FakeModule;
    module->model = this;
    return module;
  }

  rack::app::ModuleWidget* createModuleWidget(rack::engine::Module* m) override {
    auto* widget = new rack::app::ModuleWidget;
    widget->model = this;
    widget->setModule(m);
    return widget;
  }
};

struct Fixture {
  rack::Context context;
  FakeModel model;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    context.engine = new rack::engine::Engine;
    cache::enabled = true;
  }

  ~Fixture() {
    cache::clear();
    cache::enabled = true;
    rack::contextSet(nullptr);
  }

  // as ModuleStructureBundler builds one: its module is in the engine
  rack::app::ModuleWidget* makeInEngine() {
    rack::engine::Module* module = model.createModule();
    rack::app::ModuleWidget* widget = model.createModuleWidget(module);
    context.engine->addModule(module);
    return widget;
  }
};

} // namespace

TEST(connected_widget_cache_builds_once_per_model_outside_the_engine) {
  Fixture f;
  rack::app::ModuleWidget* first = cache::get(&f.model, f.start);
  CHECK(first != nullptr);
  CHECK(first->module != nullptr);
  CHECK(cache::get(&f.model, f.start) == first);
  CHECK(f.model.built == 1);
  CHECK(f.context.engine->getModuleIds().empty());

  FakeModel other;
  CHECK(cache::get(&other, f.start) != first);
  CHECK(cache::size() == 2);
}

TEST(connected_widget_cache_adopts_a_widget_and_takes_its_module_out_of_the_engine) {
  Fixture f;
  rack::app::ModuleWidget* widget = f.makeInEngine();
  CHECK(f.context.engine->getModuleIds().size() == 1);

  cache::adopt(widget, f.start);
  CHECK(f.context.engine->getModuleIds().empty());
  CHECK(cache::get(&f.model, f.start) == widget);
  CHECK(f.model.built == 1);
}

TEST(connected_widget_cache_adopting_replaces_the_models_previous_widget) {
  Fixture f;
  cache::get(&f.model, f.start);
  rack::app::ModuleWidget* widget = f.makeInEngine();
  cache::adopt(widget, f.start);

  CHECK(cache::size() == 1);
  CHECK(cache::get(&f.model, f.start) == widget);
  CHECK(FakeModule::alive == 1);
}

TEST(connected_widget_cache_evicts_entries_idle_past_the_timeout) {
  Fixture f;
  cache::get(&f.model, f.start);

  cache::evictIdle(f.start + cache::IDLE_TIMEOUT - 1s);
  CHECK(cache::size() == 1);

  // a use restarts the idle clock
  cache::get(&f.model, f.start + 3s);
  cache::evictIdle(f.start + cache::IDLE_TIMEOUT + 1s);
  CHECK(cache::size() == 1);

  cache::evictIdle(f.start + 3s + cache::IDLE_TIMEOUT);
  CHECK(cache::size() == 0);
  CHECK(FakeModule::alive == 0);
}

TEST(connected_widget_cache_clear_destroys_widgets_and_their_modules) {
  Fixture f;
  cache::get(&f.model, f.start);
  cache::adopt(f.makeInEngine(), f.start);
  FakeModel other;
  cache::get(&other, f.start);

  cache::clear();
  CHECK(cache::size() == 0);
  CHECK(FakeModule::alive == 0);
}

TEST(connected_widget_cache_disabled_destroys_an_adopted_widget) {
  Fixture f;
  cache::enabled = false;
  cache::adopt(f.makeInEngine(), f.start);

  CHECK(cache::size() == 0);
  CHECK(FakeModule::alive == 0);
  CHECK(f.context.engine->getModuleIds().empty());
}

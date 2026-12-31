// The standalone harness owns Rack internals; plugin code only uses the public API.
#include <engine/Engine.hpp>
#include <history.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "test.hpp"
#include "osc/ParamWrite.hpp"

#include <memory>

namespace writes = gtnosft::param_write;

namespace {

struct ParamModule : rack::engine::Module {
  ParamModule() {
    config(1, 0, 0, 0);
    configParam(0, 0.f, 1.f, 0.f, "Level");
  }
};

struct Fixture {
  rack::Context context;
  rack::plugin::Plugin plugin;
  rack::plugin::Model model;
  ParamModule engineModule;
  std::unique_ptr<rack::app::ModuleWidget> module;
  rack::app::ParamWidget* param;

  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    context.engine = new rack::engine::Engine;
    context.history = new rack::history::State;
    plugin.slug = "gtnosft-test";
    model.plugin = &plugin;
    model.slug = "Param";
    engineModule.model = &model;
    engineModule.id = 1;
    context.engine->addModule(&engineModule);
    makeWidget();
  }

  void makeWidget() {
    module = std::make_unique<rack::app::ModuleWidget>();
    param = new rack::app::ParamWidget;
    param->module = &engineModule;
    param->paramId = 0;
    module->addParam(param);
  }

  ~Fixture() {
    writes::clear();
    module.reset();
    context.engine->removeModule(&engineModule);
    rack::contextSet(nullptr);
  }

  size_t steps() { return context.history->actions.size(); }
  float value() { return param->getParamQuantity()->getValue(); }
};

} // namespace

TEST(param_history_records_a_drag_as_one_step_from_its_first_value) {
  Fixture f;
  f.param->getParamQuantity()->setValue(0.1f);
  CHECK(writes::write(f.param, 0.3f, false));
  CHECK(writes::write(f.param, 0.5f, false));
  CHECK_EQ(f.steps(), size_t(0));
  CHECK(writes::write(f.param, 0.5f, true));
  CHECK_EQ(f.steps(), size_t(1));

  f.context.history->undo();
  CHECK_EQ(f.value(), 0.1f);
  f.context.history->redo();
  CHECK_EQ(f.value(), 0.5f);
}

TEST(param_history_starts_each_drag_fresh_and_ignores_a_resent_final_write) {
  Fixture f;
  CHECK(writes::write(f.param, 0.5f, true));
  CHECK(writes::write(f.param, 0.5f, true));
  CHECK_EQ(f.steps(), size_t(1));
  CHECK(writes::write(f.param, 0.7f, false));
  CHECK(writes::write(f.param, 0.8f, true));
  CHECK_EQ(f.steps(), size_t(2));

  f.context.history->undo();
  CHECK_EQ(f.value(), 0.5f);
}

TEST(param_history_skips_a_drag_that_returns_to_its_first_value) {
  Fixture f;
  CHECK(writes::write(f.param, 1.f, false));
  CHECK(writes::write(f.param, 0.f, true));
  CHECK_EQ(f.steps(), size_t(0));
}

TEST(param_history_forgets_an_unfinished_drag_when_the_client_goes) {
  Fixture f;
  CHECK(writes::write(f.param, 0.3f, false));
  writes::forgetDrags();
  CHECK(writes::write(f.param, 0.5f, true));
  f.context.history->undo();
  CHECK_EQ(f.value(), 0.3f);
}

TEST(param_history_forgets_an_unfinished_drag_when_the_widget_is_destroyed) {
  Fixture f;
  CHECK(writes::write(f.param, 0.3f, false));
  f.module.reset();
  f.makeWidget();
  CHECK(writes::write(f.param, 0.5f, true));
  f.context.history->undo();
  CHECK_EQ(f.value(), 0.3f);
}

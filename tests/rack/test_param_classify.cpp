#include <rack.hpp>

#include "test.hpp"
#include "osc/Bundler/ModuleStructureBundler.hpp"

namespace {

struct Fixture {
  rack::Context context;
  rack::engine::Module module;

  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    module.config(1, 0, 0, 0);
  }

  ~Fixture() { rack::contextSet(nullptr); }

  template <class TWidget>
  ParamType classify(float min, float max, TWidget&& widget = TWidget()) {
    module.configParam(0, min, max, min);
    widget.module = &module;
    widget.paramId = 0;
    return ModuleStructureBundler::classifyParam(&widget);
  }
};

struct MomentarySwitch : rack::app::Switch {
  MomentarySwitch() { momentary = true; }
};

} // namespace

TEST(param_classify_bare_param_widget_with_integer_bounds_is_a_switch) {
  Fixture f;
  CHECK(f.classify<rack::app::ParamWidget>(0.f, 1.f) == ParamType::Switch);
  CHECK(f.classify<rack::app::ParamWidget>(-1.f, 1.f) == ParamType::Switch);
  CHECK(f.classify<rack::app::ParamWidget>(0.f, 3.f) == ParamType::Switch);
}

TEST(param_classify_bare_param_widget_with_fractional_bounds_is_unknown) {
  Fixture f;
  CHECK(f.classify<rack::app::ParamWidget>(0.f, 0.5f) == ParamType::Unknown);
  CHECK(f.classify<rack::app::ParamWidget>(-0.5f, 1.f) == ParamType::Unknown);
  CHECK(f.classify<rack::app::ParamWidget>(0.f, INFINITY) == ParamType::Unknown);
}

TEST(param_classify_bare_param_widget_without_a_quantity_is_unknown) {
  Fixture f;
  rack::app::ParamWidget widget;
  CHECK(ModuleStructureBundler::classifyParam(&widget) == ParamType::Unknown);
}

TEST(param_classify_stock_widgets_keep_their_types) {
  Fixture f;
  CHECK(f.classify<rack::app::Knob>(0.f, 3.f) == ParamType::Knob);
  CHECK(f.classify<rack::app::SliderKnob>(0.f, 1.f) == ParamType::Knob);
  CHECK(f.classify<rack::app::Switch>(0.f, 2.f) == ParamType::Switch);
  CHECK(f.classify<MomentarySwitch>(0.f, 1.f) == ParamType::Button);
}

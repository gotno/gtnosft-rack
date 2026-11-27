#include <rack.hpp>

#include "test.hpp"
#include "osc/Bundler/ModuleStructureBundler.hpp"
#include "util/SliderOverrides.hpp"

// stand-ins: the registry matches on class name
namespace bogaudio {
struct VUSlider : rack::app::SliderKnob {
  VUSlider(float height = 183.f) { box.size = rack::math::Vec(18.f, height); }
};
struct VUSlider151 : VUSlider {
  VUSlider151() : VUSlider(151.f) {}
};
}

namespace {

namespace sliders = gtnosft::slider_overrides;

struct Fixture {
  rack::Context context;
  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
  }
  ~Fixture() { rack::contextSet(nullptr); }
};

} // namespace

TEST(slider_overrides_derive_geometry_from_the_widget_size) {
  Fixture f;
  bogaudio::VUSlider151 slider;
  auto geometry = sliders::find(&slider);
  CHECK(geometry.has_value());
  if (!geometry) return;
  CHECK(geometry->handleSize.equals(rack::math::Vec(18.f, 13.f)));
  CHECK(geometry->minHandlePos.equals(rack::math::Vec(0.f, 138.f)));
  CHECK(geometry->maxHandlePos.equals(rack::math::Vec(0.f, 0.f)));
  CHECK(!geometry->horizontal);

  bogaudio::VUSlider tall;
  auto tallGeometry = sliders::find(&tall);
  CHECK(tallGeometry.has_value());
  if (tallGeometry)
    CHECK(tallGeometry->minHandlePos.equals(rack::math::Vec(0.f, 170.f)));
}

TEST(slider_overrides_ignore_unregistered_and_too_short_widgets) {
  Fixture f;
  rack::app::SliderKnob plain;
  plain.box.size = rack::math::Vec(18.f, 151.f);
  CHECK(!sliders::find(&plain).has_value());

  // the handle positions at min and max must not overlap
  bogaudio::VUSlider stubby(20.f);
  CHECK(!sliders::find(&stubby).has_value());
}

TEST(slider_overrides_classify_registered_widgets_as_sliders) {
  Fixture f;
  bogaudio::VUSlider151 slider;
  CHECK(ModuleStructureBundler::classifyParam(&slider) == ParamType::Slider);
}

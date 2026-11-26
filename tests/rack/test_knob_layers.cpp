#include <rack.hpp>

#include "test.hpp"
#include "texture/Renderer.hpp"

namespace {

using rack::widget::FramebufferWidget;
using rack::widget::TransformWidget;
using rack::widget::Widget;

// Widget teardown reports removed children to the event state.
struct Fixture {
  rack::Context context;
  FramebufferWidget fb;

  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
  }

  ~Fixture() {
    fb.clearChildren();
    rack::contextSet(nullptr);
  }
};

Widget* add(Widget* parent, Widget* child, bool visible = true) {
  child->visible = visible;
  parent->addChild(child);
  return child;
}

} // namespace

TEST(knob_layers_surround_the_transform_widget) {
  Fixture f;
  Widget* bg = add(&f.fb, new Widget);
  Widget* tw = add(&f.fb, new TransformWidget);
  Widget* mg = add(tw, new Widget);
  Widget* fg = add(&f.fb, new Widget);

  KnobLayers layers = Renderer::findKnobLayers(&f.fb);
  CHECK(layers.bg == bg);
  CHECK(layers.mg == mg);
  CHECK(layers.fg == fg);
}

TEST(knob_without_transform_widget_is_all_midground) {
  Fixture f;
  add(&f.fb, new Widget, false); // hidden shadow
  add(&f.fb, new Widget); // custom-drawn knob

  KnobLayers layers = Renderer::findKnobLayers(&f.fb);
  CHECK(layers.bg == nullptr);
  CHECK(layers.mg == &f.fb);
  CHECK(layers.fg == nullptr);
}

TEST(knob_with_nothing_visible_has_no_layers) {
  Fixture f;
  add(&f.fb, new Widget, false);

  KnobLayers layers = Renderer::findKnobLayers(&f.fb);
  CHECK(layers.bg == nullptr);
  CHECK(layers.mg == nullptr);
  CHECK(layers.fg == nullptr);
}

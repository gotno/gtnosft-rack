#include <rack.hpp>

#include "test.hpp"
#include "texture/Renderer.hpp"

namespace {

// a NanoVG context with no backend; enough for the save/translate/restore that
// Widget::drawChild does around each child
struct NullVg {
  NVGcontext* vg;

  NullVg() {
    NVGparams params = {};
    params.renderCreate = [](void*, void*) { return 1; };
    params.renderCreateTexture =
      [](void*, int, int, int, int, const unsigned char*) { return 1; };
    params.renderDeleteTexture = [](void*, int) { return 1; };
    vg = nvgCreateInternal(&params, nullptr);
  }
  ~NullVg() { nvgDeleteInternal(vg); }
};

struct Recorder : rack::widget::Widget {
  int base = 0;
  int layerOne = 0;

  void draw(const DrawArgs&) override { ++base; }
  void drawLayer(const DrawArgs&, int layer) override {
    if (layer == 1) ++layerOne;
  }
};

struct Fixture {
  rack::Context context;
  NullVg nullVg;
  WidgetContainer container;
  Recorder* recorder = new Recorder;
  rack::widget::Widget::DrawArgs args;

  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    container.box.size = rack::math::Vec(10.f, 10.f);
    recorder->box.size = container.box.size;
    container.addChild(recorder);
    args.vg = nullVg.vg;
    args.clipBox = container.box;
  }

  ~Fixture() {
    container.clearChildren();
    rack::contextSet(nullptr);
  }
};

} // namespace

TEST(widget_container_draws_both_layers_by_default) {
  Fixture f;
  f.container.draw(f.args);
  CHECK(f.recorder->base == 1);
  CHECK(f.recorder->layerOne == 1);
}

TEST(widget_container_can_draw_only_the_base_layer) {
  Fixture f;
  f.container.layers = DrawLayers::Base;
  f.container.draw(f.args);
  CHECK(f.recorder->base == 1);
  CHECK(f.recorder->layerOne == 0);
}

TEST(widget_container_can_draw_only_layer_one) {
  Fixture f;
  f.container.layers = DrawLayers::LayerOne;
  f.container.draw(f.args);
  CHECK(f.recorder->base == 0);
  CHECK(f.recorder->layerOne == 1);
}

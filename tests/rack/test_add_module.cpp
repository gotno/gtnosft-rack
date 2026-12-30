// The standalone harness owns Rack internals; plugin code only uses the public API.
#include <app/RackWidget.hpp>
#include <engine/Engine.hpp>
#include <history.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "oscpack/osc/OscReceivedElements.h"

#include "test.hpp"
#include "osc/Bundler/ModuleAckBundler.hpp"
#include "util/Util.hpp"

namespace {

struct FakeModule : rack::engine::Module {
  static inline int alive = 0;
  FakeModule() {
    ++alive;
    config(0, 0, 0, 0);
  }
  ~FakeModule() { --alive; }
};

struct FakeModel : rack::plugin::Model {
  rack::plugin::Plugin fakePlugin;
  rack::math::Vec size{rack::app::RACK_GRID_WIDTH * 4, rack::app::RACK_GRID_HEIGHT};
  bool widgetThrows = false;

  FakeModel() {
    fakePlugin.slug = "gtnosft-test";
    plugin = &fakePlugin;
    slug = "Fake";
  }

  rack::engine::Module* createModule() override {
    auto* module = new FakeModule;
    module->model = this;
    return module;
  }

  rack::app::ModuleWidget* createModuleWidget(rack::engine::Module* m) override {
    if (widgetThrows) throw rack::Exception("no widget");
    auto* widget = new rack::app::ModuleWidget;
    widget->model = this;
    widget->setModule(m);
    widget->box.size = size;
    return widget;
  }
};

struct Fixture {
  rack::Context context;
  FakeModel model;
  rack::app::RackWidget* rackWidget;

  Fixture() {
    // unseeded, it only returns 0 and the engine never finds a unique module id
    rack::random::init();
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    context.engine = new rack::engine::Engine;
    context.history = new rack::history::State;
    rackWidget = new rack::app::RackWidget;
  }

  ~Fixture() {
    delete rackWidget;
    rack::contextSet(nullptr);
  }

  rack::app::ModuleWidget* place(float gridX, float gridY) {
    rack::engine::Module* module = model.createModule();
    context.engine->addModule(module);
    rack::app::ModuleWidget* widget = model.createModuleWidget(module);
    widget->setGridPosition(rack::math::Vec(gridX, gridY));
    rackWidget->addModule(widget);
    return widget;
  }
};

} // namespace

TEST(add_module_places_it_after_the_last_module_in_the_anchors_row) {
  Fixture f;
  rack::app::ModuleWidget* last = f.place(20, 0);
  rack::app::ModuleWidget* anchor = f.place(0, 0);
  f.place(50, 1);

  rack::app::ModuleWidget* added =
    gtnosft::util::addModuleToRow(f.rackWidget, anchor, &f.model);

  CHECK(added != nullptr);
  CHECK(added->getGridPosition().equals(rack::math::Vec(24, 0)));
  CHECK(anchor->getGridPosition().equals(rack::math::Vec(0, 0)));
  CHECK(last->getGridPosition().equals(rack::math::Vec(20, 0)));
  CHECK(f.rackWidget->getModule(added->module->id) == added);
  CHECK(f.context.engine->getModule(added->module->id) == added->module);
  CHECK(f.context.history->canUndo());
}

TEST(add_module_leaves_nothing_behind_when_rack_rejects_the_widget) {
  Fixture f;
  rack::app::ModuleWidget* anchor = f.place(0, 0);
  f.model.size.y = 100.f;

  CHECK(gtnosft::util::addModuleToRow(f.rackWidget, anchor, &f.model) == nullptr);
  CHECK(FakeModule::alive == 1);
  CHECK(f.context.engine->getModuleIds().size() == 1);
  CHECK(f.rackWidget->getModules().size() == 1);
  CHECK(!f.context.history->canUndo());
}

TEST(add_module_leaves_nothing_behind_when_widget_creation_throws) {
  Fixture f;
  rack::app::ModuleWidget* anchor = f.place(0, 0);
  f.model.widgetThrows = true;

  CHECK(gtnosft::util::addModuleToRow(f.rackWidget, anchor, &f.model) == nullptr);
  CHECK(FakeModule::alive == 1);
  CHECK(f.context.engine->getModuleIds().size() == 1);
}

TEST(add_module_ack_carries_return_id_module_id_and_success) {
  ModuleAckBundler bundler(ModuleAckType::Add, 42, true, 7);
  char buffer[256];
  osc::OutboundPacketStream stream(buffer, sizeof(buffer));
  bundler.bundle(stream);

  osc::ReceivedMessage message(osc::ReceivedPacket(stream.Data(), stream.Size()));
  CHECK(std::string(message.AddressPattern()) == "/ack/add/module");
  auto arg = message.ArgumentsBegin();
  CHECK((arg++)->AsInt64() == 7);
  CHECK((arg++)->AsInt64() == 42);
  CHECK((arg++)->AsBool());
  CHECK(arg == message.ArgumentsEnd());
}

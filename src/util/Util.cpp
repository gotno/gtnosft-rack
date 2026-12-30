#include "Util.hpp"
#include "../bench/Bench.hpp"

namespace gtnosft {
namespace util {

float px2cm(const float& px) {
  return px / (rack::window::SVG_DPI / rack::window::MM_PER_IN) / 10.f;
}

rack::math::Vec vec2cm(const rack::math::Vec& pxVec) {
  return rack::math::Vec(
    px2cm(pxVec.x),
    px2cm(pxVec.y)
  );
}

int64_t makeRackId() {
  return rack::random::u64() % (1ull << 53);
}

rack::plugin::Model* findModel(std::string pluginSlug, std::string moduleSlug) {
  for (rack::plugin::Plugin* plugin : rack::plugin::plugins) {
    if (plugin->slug == pluginSlug) {
      for (rack::plugin::Model* model : plugin->models) {
        if (model->slug == moduleSlug) return model;
      }
    }
  }

  WARN("unable to find Model for %s:%s", pluginSlug.c_str(), moduleSlug.c_str());
  return NULL;
}

rack::app::ModuleWidget* makeModuleWidget(rack::plugin::Model* model) {
  if (!model) return NULL;
  return model->createModuleWidget(NULL);
}

rack::app::ModuleWidget* makeConnectedModuleWidget(rack::plugin::Model* model) {
  if (!model) return NULL;

  BENCH(
    static bench::Tally& createModule = bench::tally("connected_widget.create_module");
    static bench::Tally& createWidget = bench::tally("connected_widget.create_widget");
    static bench::Tally& addModule = bench::tally("connected_widget.add_module");
  )

  rack::engine::Module* module;
  rack::app::ModuleWidget* moduleWidget;
  {
    BENCH(bench::ScopedTally timer(createModule);)
    module = model->createModule();
  }
  {
    BENCH(bench::ScopedTally timer(createWidget);)
    moduleWidget = model->createModuleWidget(module);
  }
  {
    BENCH(bench::ScopedTally timer(addModule);)
    APP->engine->addModule(module);
  }
  return moduleWidget;
}

// see chooseModel in Rack's src/app/Browser.cpp
rack::app::ModuleWidget* addModuleToRow(
  rack::app::RackWidget* rackWidget,
  rack::app::ModuleWidget* anchor,
  rack::plugin::Model* model
) {
  int64_t moduleId = -1;
  rack::app::ModuleWidget* moduleWidget = NULL;

  try {
    rack::engine::Module* module = model->createModule();
    APP->engine->addModule(module);
    moduleId = module->id;
    moduleWidget = model->createModuleWidget(module);

    float rowY = anchor->box.pos.y;
    float rowEnd = anchor->box.getRight();
    for (rack::app::ModuleWidget* mw : rackWidget->getModules()) {
      if (mw->box.pos.y == rowY) rowEnd = std::max(rowEnd, mw->box.getRight());
    }
    rackWidget->setModulePosNearest(moduleWidget, rack::math::Vec(rowEnd, rowY));
    rackWidget->addModule(moduleWidget);
  } catch (const std::exception& e) {
    WARN(
      "unable to add %s:%s: %s",
      model->plugin->slug.c_str(),
      model->slug.c_str(),
      e.what()
    );

    if (moduleWidget) {
      // also removes and deletes its module
      delete moduleWidget;
    } else if (rack::engine::Module* module = APP->engine->getModule(moduleId)) {
      // still in the engine, so no partly built widget took it down
      APP->engine->removeModule(module);
      delete module;
    }
    return NULL;
  }

  moduleWidget->loadTemplate();

  rack::settings::ModuleInfo& info =
    rack::settings::moduleInfos[model->plugin->slug][model->slug];
  info.added++;
  info.lastAdded = rack::system::getUnixTime();

  rack::history::ModuleAdd* action = new rack::history::ModuleAdd;
  action->setModule(moduleWidget);
  APP->history->push(action);

  return moduleWidget;
}

} // namespace util
} // namespace gtnosft

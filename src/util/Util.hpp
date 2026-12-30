#pragma once

#include "rack.hpp"

namespace gtnosft {
namespace util {

int64_t makeRackId();

float px2cm(const float& px);
rack::math::Vec vec2cm(const rack::math::Vec& pxVec);

rack::plugin::Model* findModel(std::string pluginSlug, std::string moduleSlug);
rack::app::ModuleWidget* makeModuleWidget(rack::plugin::Model* model);
rack::app::ModuleWidget* makeConnectedModuleWidget(rack::plugin::Model* model);

// adds a new module to the patch, after the last module in anchor's row.
// undoable. returns NULL if the module can't be created or added.
rack::app::ModuleWidget* addModuleToRow(
  rack::app::RackWidget* rackWidget,
  rack::app::ModuleWidget* anchor,
  rack::plugin::Model* model
);

} // namespace util
} // namespace gtnosft

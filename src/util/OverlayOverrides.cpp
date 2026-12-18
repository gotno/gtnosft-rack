#include "OverlayOverrides.hpp"

#include <set>
#include <utility>

namespace gtnosft::overlay_overrides {

static const std::set<std::pair<std::string, std::string>> layerOneOnly = {
  {"Valley", "Amalgam"},
  {"Valley", "Terrorform"},
};

bool isLayerOneOnly(const std::string& plugin, const std::string& model) {
  return layerOneOnly.contains({plugin, model});
}

} // namespace gtnosft::overlay_overrides

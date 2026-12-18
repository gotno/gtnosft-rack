#pragma once

#include <string>

namespace gtnosft::overlay_overrides {

// These modules draw labels and other unlit graphics outside the panel, which
// would otherwise land in the overlay. Their overlay holds only what they draw
// on layer 1, and the rest is baked into the panel texture.
bool isLayerOneOnly(const std::string& plugin, const std::string& model);

} // namespace gtnosft::overlay_overrides

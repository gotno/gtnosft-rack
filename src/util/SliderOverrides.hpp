#pragma once

#include <rack.hpp>

#include <optional>

namespace gtnosft::slider_overrides {

// in px, positions relative to the widget
struct Geometry {
  rack::math::Vec handleSize, minHandlePos, maxHandlePos;
  bool horizontal;
};

// geometry for sliders that draw themselves, so have no track or handle
// widget to measure. matched on the widget's exact class name.
std::optional<Geometry> find(rack::app::ParamWidget* widget);

} // namespace gtnosft::slider_overrides

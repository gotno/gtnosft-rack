#include "SliderOverrides.hpp"

#include <cstdlib>
#include <cxxabi.h>
#include <map>
#include <string>
#include <typeinfo>

namespace gtnosft::slider_overrides {
namespace {

// a vertical slider whose handle spans the widget's width and travels its
// full height, with the maximum at the top.
struct Entry {
  float handleLength;
};

const std::map<std::string, Entry> entries = {
  {"bogaudio::VUSlider", {13.f}},
  {"bogaudio::VUSlider151", {13.f}},
};

std::string className(rack::app::ParamWidget* widget) {
  const char* mangled = typeid(*widget).name();
  int status = 0;
  char* demangled = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
  std::string name = status == 0 && demangled ? demangled : mangled;
  std::free(demangled);
  return name;
}

} // namespace

std::optional<Geometry> find(rack::app::ParamWidget* widget) {
  auto entry = entries.find(className(widget));
  if (entry == entries.end()) return std::nullopt;

  float handleLength = entry->second.handleLength;
  float travel = widget->box.size.y - handleLength;
  // the track is rendered around the handle at each end of its travel
  if (travel < handleLength) return std::nullopt;

  return Geometry{
    rack::math::Vec(widget->box.size.x, handleLength),
    rack::math::Vec(0.f, travel),
    rack::math::Vec(0.f, 0.f),
    false
  };
}

} // namespace gtnosft::slider_overrides

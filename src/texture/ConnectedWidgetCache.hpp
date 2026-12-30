#pragma once

#include <chrono>
#include <cstddef>

namespace rack::app {
struct ModuleWidget;
}
namespace rack::plugin {
struct Model;
}

// Module widgets that have a Module, so their ParamQuantities work, kept per
// model so slider and switch renders don't build a module per texture. The
// cached modules are not in the engine: they never run, and they stay out of
// the patch and the module list. UI thread only.
namespace gtnosft::connected_widgets {

using Clock = std::chrono::steady_clock;

inline constexpr std::chrono::seconds IDLE_TIMEOUT{5};

// when false, nothing is cached and callers build and destroy their own
// widgets (pre-cache behavior; used for baseline benchmarks)
extern bool enabled;

// The model's cached widget, built if there isn't one. NULL if it can't be
// built. The cache owns it; it stays valid until the next evictIdle or clear.
rack::app::ModuleWidget* get(
  rack::plugin::Model* model,
  Clock::time_point now = Clock::now()
);

// Takes ownership of a widget whose module is in the engine, removes the
// module from the engine, and caches the widget in place of the model's
// previous one.
void adopt(
  rack::app::ModuleWidget* moduleWidget,
  Clock::time_point now = Clock::now()
);

void evictIdle(Clock::time_point now = Clock::now());
void clear();
size_t size();

} // namespace gtnosft::connected_widgets

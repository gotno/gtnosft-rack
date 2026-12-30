#include "ConnectedWidgetCache.hpp"

#include <unordered_map>

#include "rack.hpp"

#include "../bench/Bench.hpp"

namespace gtnosft::connected_widgets {

bool enabled = true;

struct Entry {
  rack::app::ModuleWidget* moduleWidget;
  Clock::time_point lastUsed;
};

static std::unordered_map<rack::plugin::Model*, Entry> entries;

// the module isn't in the engine, so the widget's destructor must not try to
// remove it
static void destroy(rack::app::ModuleWidget* moduleWidget) {
  rack::engine::Module* module = moduleWidget->module;
  moduleWidget->module = NULL;
  delete moduleWidget;
  delete module;
}

rack::app::ModuleWidget* get(rack::plugin::Model* model, Clock::time_point now) {
  auto cached = entries.find(model);
  if (cached != entries.end()) {
    BENCH(bench::count("connected_widget_cache.hit");)
    cached->second.lastUsed = now;
    return cached->second.moduleWidget;
  }
  BENCH(bench::count("connected_widget_cache.miss");)

  rack::engine::Module* module = model->createModule();
  if (!module) return NULL;
  rack::app::ModuleWidget* moduleWidget = model->createModuleWidget(module);
  if (!moduleWidget) {
    delete module;
    return NULL;
  }

  entries.emplace(model, Entry{moduleWidget, now});
  return moduleWidget;
}

void adopt(rack::app::ModuleWidget* moduleWidget, Clock::time_point now) {
  if (!enabled) {
    // includes removing the module from the engine
    delete moduleWidget;
    return;
  }

  APP->engine->removeModule(moduleWidget->module);

  auto [entry, inserted] =
    entries.try_emplace(moduleWidget->model, Entry{moduleWidget, now});
  if (!inserted) {
    destroy(entry->second.moduleWidget);
    entry->second = Entry{moduleWidget, now};
  }
}

void evictIdle(Clock::time_point now) {
  for (auto it = entries.begin(); it != entries.end();) {
    if (now - it->second.lastUsed < IDLE_TIMEOUT) {
      ++it;
      continue;
    }
    BENCH(bench::count("connected_widget_cache.evict_idle");)
    destroy(it->second.moduleWidget);
    it = entries.erase(it);
  }
}

void clear() {
  for (auto& [model, entry] : entries) destroy(entry.moduleWidget);
  entries.clear();
}

size_t size() {
  return entries.size();
}

} // namespace gtnosft::connected_widgets

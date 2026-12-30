#pragma once

#include "Bench.hpp"

#ifdef GTNOSFT_BENCH

#include <cstdint>
#include <string>
#include <vector>

namespace rack::plugin {
struct Model;
}

namespace bench {

// Differing pixel counts for one slider/switch texture; -1 means the two
// renders differ in status or size.
struct DetachedRenderDiff {
  int32_t paramId;
  std::string kind;
  int32_t frameIdx;
  // a second render from the same in-engine widget
  int32_t reuse;
  // the same widget after its module is removed from the engine
  int32_t handoff;
  // a fresh widget whose module was never added to the engine
  int32_t miss;
};

struct DetachedRenderCheck {
  std::string pluginSlug;
  std::string moduleSlug;
  bool built{false};
  int32_t textures{0};
  // only the textures where some render differed
  std::vector<DetachedRenderDiff> diffs;
};

// Renders every slider and switch texture of a model from a widget whose
// module is in the engine, then from widgets whose module is not, and
// compares the pixels. UI thread only.
DetachedRenderCheck checkDetachedRenders(rack::plugin::Model* model);

} // namespace bench

#endif

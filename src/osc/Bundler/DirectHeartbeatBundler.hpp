#pragma once

#include "Bundler.hpp"

struct DirectHeartbeatBundler : Bundler {
  DirectHeartbeatBundler(int64_t modulesMarker, int64_t cablesMarker);
};

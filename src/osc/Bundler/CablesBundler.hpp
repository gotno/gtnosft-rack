#pragma once

#include "Bundler.hpp"
#include "../../util/ListMarker.hpp"

struct CablesBundler : Bundler {
  CablesBundler(int64_t requestId);

  // describes the cables listed
  int64_t marker;

  // UI thread only
  static std::vector<gtnosft::list_marker::Cable> readCables();
};

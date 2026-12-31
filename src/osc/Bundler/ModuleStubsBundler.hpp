#pragma once

#include "Bundler.hpp"

struct ModuleStubsBundler : Bundler {
  ModuleStubsBundler(int64_t requestId);

  // describes the modules listed
  int64_t marker;
};

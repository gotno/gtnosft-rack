#pragma once

#include "Bundler.hpp"

struct ModuleAckBundler : Bundler {
  ModuleAckBundler(int64_t moduleId, bool success);
};

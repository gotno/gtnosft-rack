#pragma once

#include "Bundler.hpp"

enum class ModuleAckType {
  Add,
  Remove
};

struct ModuleAckBundler : Bundler {
  // returnId is only sent for Add
  ModuleAckBundler(
    ModuleAckType type,
    int64_t moduleId,
    bool success,
    int64_t returnId = -1
  );
};

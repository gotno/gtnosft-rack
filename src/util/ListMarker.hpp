#pragma once

#include <cstdint>
#include <string>
#include <vector>

// a marker is a hash of a list's contents, whatever their order
namespace gtnosft::list_marker {

struct Cable {
  int64_t id;
  int64_t inputModuleId;
  int64_t outputModuleId;
  int32_t inputId;
  int32_t outputId;
  std::string color;
};

// splitmix64
inline uint64_t mix(uint64_t hash, uint64_t value) {
  hash = (hash ^ value) + 0x9e3779b97f4a7c15ull;
  hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ull;
  hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebull;
  return hash ^ (hash >> 31);
}

inline int64_t forModules(const std::vector<int64_t>& moduleIds) {
  uint64_t marker = 0;
  for (int64_t id : moduleIds) marker += mix(0, id);
  return (int64_t)marker;
}

inline int64_t forCables(const std::vector<Cable>& cables) {
  uint64_t marker = 0;
  for (const Cable& cable : cables) {
    uint64_t hash = mix(0, cable.id);
    hash = mix(hash, cable.inputModuleId);
    hash = mix(hash, cable.outputModuleId);
    hash = mix(hash, cable.inputId);
    hash = mix(hash, cable.outputId);
    for (unsigned char c : cable.color) hash = mix(hash, c);
    marker += hash;
  }
  return (int64_t)marker;
}

} // namespace gtnosft::list_marker

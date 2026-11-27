#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace gtnosft::texture_request {

inline constexpr float MAX_SCALE = 16.f;
inline constexpr int32_t MAX_DIMENSION = 8192;

inline bool validScale(float scale) {
  return std::isfinite(scale) && scale > 0.f && scale <= MAX_SCALE;
}

inline bool validDimension(int32_t pixels) {
  return pixels > 0 && pixels <= MAX_DIMENSION;
}

inline bool validOptionalDimension(std::optional<int32_t> pixels) {
  return !pixels || validDimension(*pixels);
}

} // namespace gtnosft::texture_request

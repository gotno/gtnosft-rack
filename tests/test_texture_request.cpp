#include "test.hpp"
#include "osc/TextureRequest.hpp"

#include <limits>
#include <optional>

namespace tr = gtnosft::texture_request;

TEST(texture_request_accepts_positive_finite_scales_up_to_the_cap) {
  CHECK(tr::validScale(0.5f));
  CHECK(tr::validScale(1.f));
  CHECK(tr::validScale(16.f));
}

TEST(texture_request_rejects_bad_scales) {
  CHECK(!tr::validScale(0.f));
  CHECK(!tr::validScale(-1.f));
  CHECK(!tr::validScale(16.1f));
  CHECK(!tr::validScale(std::numeric_limits<float>::quiet_NaN()));
  CHECK(!tr::validScale(std::numeric_limits<float>::infinity()));
  CHECK(!tr::validScale(-std::numeric_limits<float>::infinity()));
}

TEST(texture_request_accepts_dimensions_in_range) {
  CHECK(tr::validDimension(1));
  CHECK(tr::validDimension(1024));
  CHECK(tr::validDimension(8192));
}

TEST(texture_request_rejects_dimensions_out_of_range) {
  CHECK(!tr::validDimension(0));
  CHECK(!tr::validDimension(-1));
  CHECK(!tr::validDimension(8193));
}

TEST(texture_request_allows_omitted_width_but_rejects_explicit_minus_one) {
  CHECK(tr::validOptionalDimension(std::nullopt));
  CHECK(tr::validOptionalDimension(512));
  CHECK(!tr::validOptionalDimension(0));
  CHECK(!tr::validOptionalDimension(-1));
  CHECK(!tr::validOptionalDimension(8193));
}

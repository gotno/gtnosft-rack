#include "test.hpp"
#include "util/ListMarker.hpp"

#include <vector>

namespace markers = gtnosft::list_marker;

TEST(list_marker_ignores_module_order) {
  CHECK_EQ(markers::forModules({1, 2, 3}), markers::forModules({3, 1, 2}));
}

TEST(list_marker_changes_with_modules) {
  const int64_t original = markers::forModules({1, 2});
  CHECK(markers::forModules({1, 2, 3}) != original);
  CHECK(markers::forModules({1}) != original);
  CHECK(markers::forModules({1, 3}) != original);
  // same count and sum
  CHECK(markers::forModules({0, 3}) != original);
}

TEST(list_marker_ignores_cable_order) {
  const markers::Cable a{10, 1, 2, 0, 1, "#ff0000"};
  const markers::Cable b{11, 3, 4, 0, 1, "#00ff00"};
  CHECK_EQ(markers::forCables({a, b}), markers::forCables({b, a}));
}

TEST(list_marker_changes_with_cables) {
  const markers::Cable cable{10, 1, 2, 0, 1, "#ff0000"};
  const int64_t original = markers::forCables({cable});

  const std::vector<markers::Cable> changed = {
    {11, 1, 2, 0, 1, "#ff0000"},
    {10, 3, 2, 0, 1, "#ff0000"},
    {10, 1, 3, 0, 1, "#ff0000"},
    {10, 1, 2, 2, 1, "#ff0000"},
    {10, 1, 2, 0, 2, "#ff0000"},
    {10, 1, 2, 0, 1, "#ff0001"},
    // ends swapped
    {10, 2, 1, 1, 0, "#ff0000"},
  };
  for (const markers::Cable& other : changed)
    CHECK(markers::forCables({other}) != original);

  CHECK(markers::forCables({}) != original);
  CHECK(markers::forCables({cable, changed[0]}) != original);
}

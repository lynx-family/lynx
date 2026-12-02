// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/devtool/harmony_emulated_touch_coordinates.h"

#include <limits>

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace harmony {
namespace {

TEST(HarmonyEmulatedTouchCoordinatesTest,
     ConvertsLogicalWindowCoordinatesToPhysicalPixels) {
  const auto point = ResolveHarmonyEmulatedTouchCoordinates(40, 50, true, 3.f,
                                                            60, 120, 0.f, 0.f);
  EXPECT_EQ(point.window_x, 120);
  EXPECT_EQ(point.window_y, 150);
  EXPECT_EQ(point.display_x, 180);
  EXPECT_EQ(point.display_y, 270);
}

TEST(HarmonyEmulatedTouchCoordinatesTest,
     ConvertsLogicalLynxViewCoordinatesToPhysicalPixels) {
  const auto point = ResolveHarmonyEmulatedTouchCoordinates(
      40, 50, false, 3.f, 60, 120, 30.f, 80.f);
  EXPECT_EQ(point.display_x, 210);
  EXPECT_EQ(point.display_y, 390);
  EXPECT_EQ(point.window_x, 150);
  EXPECT_EQ(point.window_y, 270);
}

TEST(HarmonyEmulatedTouchCoordinatesTest, FallsBackToUnitDensityWhenInvalid) {
  const auto zero_density = ResolveHarmonyEmulatedTouchCoordinates(
      15, 25, false, 0.f, 5, 8, 10.f, 20.f);
  EXPECT_EQ(zero_density.display_x, 25);
  EXPECT_EQ(zero_density.display_y, 45);
  EXPECT_EQ(zero_density.window_x, 20);
  EXPECT_EQ(zero_density.window_y, 37);

  const auto nan_density = ResolveHarmonyEmulatedTouchCoordinates(
      15, 25, true, std::numeric_limits<float>::quiet_NaN(), 5, 8, 0.f, 0.f);
  EXPECT_EQ(nan_density.window_x, 15);
  EXPECT_EQ(nan_density.window_y, 25);
  EXPECT_EQ(nan_density.display_x, 20);
  EXPECT_EQ(nan_density.display_y, 33);
}

}  // namespace
}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

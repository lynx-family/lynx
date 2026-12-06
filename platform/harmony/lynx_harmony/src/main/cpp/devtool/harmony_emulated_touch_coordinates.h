// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_DEVTOOL_HARMONY_EMULATED_TOUCH_COORDINATES_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_DEVTOOL_HARMONY_EMULATED_TOUCH_COORDINATES_H_

#include <cstdint>

namespace lynx {
namespace tasm {
namespace harmony {

struct HarmonyEmulatedTouchPoint {
  int32_t display_x = 0;
  int32_t display_y = 0;
  int32_t window_x = 0;
  int32_t window_y = 0;
};

HarmonyEmulatedTouchPoint ResolveHarmonyEmulatedTouchCoordinates(
    int x, int y, bool use_window_coordinates, float scaled_density,
    int32_t window_left_px, int32_t window_top_px, float root_offset_screen_x,
    float root_offset_screen_y);

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_DEVTOOL_HARMONY_EMULATED_TOUCH_COORDINATES_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/devtool/harmony_emulated_touch_coordinates.h"

#include <cmath>

namespace lynx {
namespace tasm {
namespace harmony {

HarmonyEmulatedTouchPoint ResolveHarmonyEmulatedTouchCoordinates(
    int x, int y, bool use_window_coordinates, float scaled_density,
    int32_t window_left_px, int32_t window_top_px, float root_offset_screen_x,
    float root_offset_screen_y) {
  if (!std::isfinite(scaled_density) || scaled_density <= 0.f) {
    scaled_density = 1.f;
  }
  HarmonyEmulatedTouchPoint point;
  if (use_window_coordinates) {
    point.window_x = static_cast<int32_t>(
        std::llround(static_cast<double>(x) * scaled_density));
    point.window_y = static_cast<int32_t>(
        std::llround(static_cast<double>(y) * scaled_density));
    point.display_x = window_left_px + point.window_x;
    point.display_y = window_top_px + point.window_y;
    return point;
  }
  point.display_x = static_cast<int32_t>(std::llround(
      (static_cast<double>(root_offset_screen_x) + x) * scaled_density));
  point.display_y = static_cast<int32_t>(std::llround(
      (static_cast<double>(root_offset_screen_y) + y) * scaled_density));
  point.window_x = point.display_x - window_left_px;
  point.window_y = point.display_y - window_top_px;
  return point;
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

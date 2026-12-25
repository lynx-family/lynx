// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef GFX_GEOMETRY_ROUNDED_CLIP_H_
#define GFX_GEOMETRY_ROUNDED_CLIP_H_

#include <algorithm>
#include <array>

namespace lynx::gfx {

// The shape is independent of the coordinate space in which it is applied.
// Radii are (x,y) pairs in clockwise order starting at the top left.
struct RoundedClip {
  float width, height;
  std::array<float, 8> radii;

  // The same scale applies to all four radii when two adjacent corners
  // would overlap. Keep the original radii for testing the clipping edges.
  float RadiusScale() const {
    const float x = std::max(radii[0] + radii[2], radii[6] + radii[4]);
    const float y = std::max(radii[1] + radii[7], radii[3] + radii[5]);
    float scale = 1.f;
    if (x > width) scale = std::min(width / x, scale);
    if (y > height) scale = std::min(height / y, scale);
    return scale;
  }

  // Check each corner: an asymmetric radius can extend past the midpoint.
  bool Contains(float x, float y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    for (int i = 0; i < 4; ++i) {
      const float rx = radii[2 * i], ry = radii[2 * i + 1];
      const float dx = i == 0 || i == 3 ? x : width - x;
      const float dy = i < 2 ? y : height - y;
      if (dx >= rx || dy >= ry || rx <= 0 || ry <= 0) continue;
      const float u = 1 - dx / rx, v = 1 - dy / ry;
      if (u * u + v * v > 1) return false;
    }
    return true;
  }
};

}  // namespace lynx::gfx

#endif  // GFX_GEOMETRY_ROUNDED_CLIP_H_

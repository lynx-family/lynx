// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/renderer/ui_wrapper/painting/platform_renderer_scroll.h"

namespace lynx::tasm {

namespace {

// CALayer and ArkUI require a single contour. Keep the scratch buffers
// with the binding so repeated masks reuse their storage.
class ScrollClipPath {
  using Point = ScrollProjection::Point;
  using Outline = ScrollProjection::Outline;
  using Rect = std::array<float, 4>;

 public:
  ScrollClipPath(Outline& points, Outline& scratch)
      : points_(points), scratch_(scratch) {}

  void Intersect(const Rect& rect, const Rect& rx, const Rect& ry) {
    if (!started_) {
      started_ = true;
      bounds_ = rect;
      points_.clear();
      Trace(rect, rx, ry, [&](Point p) { points_.push_back(p); });
      return;
    }
    Point first{}, previous{};
    bool empty = true;
    Trace(rect, rx, ry, [&](Point current) {
      if (empty) {
        first = current;
        empty = false;
      } else {
        Cut(previous, current);
      }
      previous = current;
    });
    Cut(previous, first);
  }

  bool Finish(Rect& clip) {
    const auto [left, top, right, bottom] = clip;
    if (left > bounds_[0]) Cut({left, bottom}, {left, top});
    if (top > bounds_[1]) Cut({left, top}, {right, top});
    if (right < bounds_[2]) Cut({right, top}, {right, bottom});
    if (bottom < bounds_[3]) Cut({right, bottom}, {left, bottom});
    if (points_.size() < 3) {
      clip = {};
      return false;
    }
    return true;
  }

 private:
  // Reuse unit-circle samples. Quarter-ellipse chords deviate by less than
  // a quarter of a layout pixel up to a radius of 768 pixels.
  static constexpr size_t kSteps = 32;
  static const std::array<float, kSteps + 1>& SineTable() {
    static const auto sine = [] {
      std::array<float, kSteps + 1> samples{};
      for (size_t i = 0; i <= kSteps; ++i) {
        samples[i] = std::sin(i * (1.5707963267948966 / kSteps));
      }
      return samples;
    }();
    return sine;
  }

  template <typename Emit>
  static void Trace(const Rect& rect, const Rect& rx, const Rect& ry,
                    const Emit& emit) {
    const auto& sine = SineTable();
    for (int i = 0; i < 4; ++i) {
      const bool left = i == 0 || i == 3, top = i < 2;
      const float x = rect[left ? 0 : 2], y = rect[top ? 1 : 3];
      if (rx[i] <= 0 || ry[i] <= 0) {
        emit({x, y});
        continue;
      }
      const float radius = std::max(rx[i], ry[i]);
      const int step = radius <= 12    ? 8
                       : radius <= 48  ? 4
                       : radius <= 192 ? 2
                                       : 1;
      const float dx = left ? rx[i] : -rx[i], dy = top ? ry[i] : -ry[i];
      for (size_t j = 0; j <= kSteps; j += step) {
        const size_t t = i % 2 == 0 ? j : kSteps - j;
        emit({x + dx * (1 - sine[kSteps - t]), y + dy * (1 - sine[t])});
      }
    }
  }

  // Clip the convex polygon to the interior of a clockwise edge.
  void Cut(Point a, Point b) {
    if (points_.empty() || a == b) return;
    auto distance = [&](Point p) {
      return (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
    };
    scratch_.clear();
    Point prev = points_.back();
    float d = distance(prev);
    for (const auto& pt : points_) {
      float next = distance(pt);
      if ((d < 0 && next > 0) || (d > 0 && next < 0)) {
        const float t = d / (d - next);
        scratch_.push_back(
            {prev[0] + (pt[0] - prev[0]) * t, prev[1] + (pt[1] - prev[1]) * t});
      }
      if (next >= 0) scratch_.push_back(pt);
      prev = pt;
      d = next;
    }
    points_.swap(scratch_);
  }

  Outline &points_, &scratch_;
  Rect bounds_{};
  bool started_{false};
};

}  // namespace

bool PlatformRendererImpl::ScrollBindings::Mask::Translate(
    const ScrollProjection& projection) {
  const auto& clip = *projection.clip;
  const auto& current = projection.rounded->origins;
  if (origins.size() != current.size()) return false;
  const float dx = clip[0] - bounds[0], dy = clip[1] - bounds[1];
  if (bounds[2] + dx != clip[2] || bounds[3] + dy != clip[3]) return false;
  for (size_t i = 0; i < current.size(); ++i) {
    if (origins[i][0] + dx != current[i][0] ||
        origins[i][1] + dy != current[i][1])
      return false;
  }
  // Always start from the saved contour to avoid accumulating roundoff.
  for (size_t i = 0; i < points.size(); ++i) {
    points[i] = {scratch[i][0] + dx, scratch[i][1] + dy};
  }
  return true;
}

void PlatformRendererImpl::FlattenScrollClip() {
  if (!scroll_bindings_) return;
  auto& projection = scroll_bindings_->projection;
  if (!projection.rounded || !projection.clip) return;
  const auto& clip = *projection.clip;
  if (clip[0] >= clip[2] || clip[1] >= clip[3]) return;
  auto& chain = *scroll_bindings_->rounded;
  if (!chain.mask) chain.mask = std::make_unique<ScrollBindings::Mask>();
  auto& mask = *chain.mask;
  if (mask.Translate(projection)) {
    chain.outline = &mask.points;
    return;
  }
  ScrollClipPath path(mask.points, mask.scratch);
  for (size_t i = 0; i < chain.shapes.size(); ++i) {
    const auto [x, y] = chain.origins[i];
    const auto& shape = chain.shapes[i];
    // Match Android's round-rect path even if an asymmetric border leaves
    // a narrower padding box than a corner on the opposite side.
    auto r = shape.radii;
    const float scale = shape.RadiusScale();
    if (scale < 1.f) {
      for (auto& radius : r) radius *= scale;
    }
    path.Intersect({x, y, x + shape.width, y + shape.height},
                   {r[0], r[2], r[4], r[6]}, {r[1], r[3], r[5], r[7]});
  }
  if (path.Finish(*projection.clip)) {
    chain.outline = &mask.points;
    mask.bounds = clip;
    mask.origins = chain.origins;
    mask.scratch = mask.points;
  } else {
    mask.origins.clear();
  }
}

}  // namespace lynx::tasm

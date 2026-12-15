// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <arkui/native_node.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>

#include "base/include/vector.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/renderer/lynx_renderer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"

namespace lynx::tasm::harmony {

namespace {
using ClipPoint = std::array<float, 2>;
using ClipPolygon = base::InlineVector<ClipPoint, 40>;

// Clip the projected viewport against one edge of the local scrollport.
void ClipToEdge(ClipPolygon& corners, int axis, float boundary,
                float direction) {
  if (std::none_of(corners.begin(), corners.end(), [&](const ClipPoint& p) {
        return direction * (p[axis] - boundary) < 0;
      }))
    return;
  ClipPolygon result;
  ClipPoint prev = corners.back();
  float d = direction * (prev[axis] - boundary);
  for (const auto& pt : corners) {
    float next = direction * (pt[axis] - boundary);
    if ((d < 0 && next > 0) || (d > 0 && next < 0)) {
      ClipPoint cross;
      cross[axis] = boundary;
      cross[1 - axis] =
          prev[1 - axis] + (pt[1 - axis] - prev[1 - axis]) * (d / (d - next));
      result.push_back(cross);
    }
    if (next >= 0) result.push_back(pt);
    prev = pt;
    d = next;
  }
  corners = std::move(result);
}

}  // namespace

void UIBase::ApplyFragmentLayerScrollClip(const ScrollProjection& projection) {
  const float density = context_->ScaledDensity();
  const auto& clip = *projection.clip;
  bool axis_aligned = true;
  ClipPolygon corners;
  const auto* outline = projection.GetOutline();
  if (outline) {
    corners.reserve(outline->size());
    for (const auto& point : *outline) corners.push_back(point);
  } else {
    const float right = std::max(clip[0], clip[2]);
    const float bottom = std::max(clip[1], clip[3]);
    corners.push_back(ClipPoint{clip[0], clip[1]});
    corners.push_back(ClipPoint{right, clip[1]});
    corners.push_back(ClipPoint{right, bottom});
    corners.push_back(ClipPoint{clip[0], bottom});
  }
  if (fragment_transform_) {
    // Invert the projected plane, including the CSS transform origin.
    const auto& m = *fragment_transform_;
    axis_aligned = m[1] == 0 && m[4] == 0 && m[3] == 0 && m[7] == 0;
    gfx::Matrix44 forward(m[0], m[4], 0, m[12], m[1], m[5], 0, m[13], 0, 0, 1,
                          0, m[3], m[7], 0, m[15]);
    gfx::Matrix44 inverse;
    if (!forward.invert(&inverse)) {
      ApplyOverflowClipRectangle(0, 0, 0, 0);
      return;
    }
    for (auto& corner : corners) inverse.mapPoint(corner.data(), corner.data());
  }

  // NODE_CLIP_SHAPE replaces the implicit bounds clip. Preserve the local
  // viewport when a nested scroll-view is projected into an outer one.
  // The inverse transform can turn the outer rectangle into a quadrilateral.
  const auto* port = renderer_->ScrollContainer();
  // A split scrollport clips its moving content independently. Its local
  // bounds must not mask a child positioned against an outer scrollport.
  if (fragment_clip_bounds_.value_or(false) ||
      (port && !port->payload.begin.split_scroll_clip)) {
    if (axis_aligned && !outline) {
      for (auto& corner : corners) {
        corner[0] = std::clamp(corner[0], 0.f, width_);
        corner[1] = std::clamp(corner[1], 0.f, height_);
      }
    } else {
      ClipToEdge(corners, 0, 0, 1);
      ClipToEdge(corners, 0, width_, -1);
      ClipToEdge(corners, 1, 0, 1);
      ClipToEdge(corners, 1, height_, -1);
    }
    if (corners.size() < 3) {
      ApplyOverflowClipRectangle(0, 0, 0, 0);
      return;
    }
  }

  // ArkUI rectangle clips cannot specify an origin. Keep rectangular
  // and common rounded paths on the stack, including the closing command.
  char buffer[40 * 36 + 2];
  const size_t capacity = corners.size() * 36 + 2;
  std::unique_ptr<char[]> storage;
  if (capacity > sizeof(buffer)) storage.reset(new char[capacity]);
  char* path = storage ? storage.get() : buffer;
  size_t used = 0;
  for (const auto& pt : corners) {
    const int n =
        std::snprintf(path + used, capacity - used, "%c%.9g %.9g",
                      used ? 'L' : 'M', pt[0] * density, pt[1] * density);
    if (n <= 0 || static_cast<size_t>(n) + 2 > capacity - used) {
      ApplyOverflowClipRectangle(0, 0, 0, 0);
      return;
    }
    used += n;
  }
  path[used++] = 'Z';
  path[used] = '\0';
  ArkUI_NumberValue values[] = {{.i32 = ARKUI_CLIP_TYPE_PATH},
                                {.f32 = width_ * density},
                                {.f32 = height_ * density}};
  ArkUI_AttributeItem item{.value = values, .size = 3, .string = path};
  NodeManager::Instance().SetAttribute(Node(), NODE_CLIP_SHAPE, &item);
}

void UIBase::ApplyFragmentLayerScrollProjection(
    const ScrollProjection* projection) {
  if (!renderer_) return;
  renderer_->SetScrollProjection(projection);
  // Leave layout coordinates untouched. They are also used by hit testing.
  if (!parent_ || !parent_->HasCustomizedLayout()) {
    float x = left_, y = top_;
    if (draw_node_ && ShouldDrawOverlayShadowWithDrawNode()) {
      const auto outset = GetOverlayShadowOutset();
      x -= outset[0];
      y -= outset[1];
    }
    if (projection) {
      x += projection->offset[0];
      y += projection->offset[1];
    }
    NodeManager::Instance().SetAttributeWithNumberValue(DrawNode(),
                                                        NODE_POSITION, x, y);
  }
  if (projection && projection->clip && !projection->clip_self_only) {
    ApplyFragmentLayerScrollClip(*projection);
    fragment_scroll_clip_ = true;
  } else if (fragment_scroll_clip_) {
    fragment_scroll_clip_ = false;
    NodeManager::Instance().ResetAttribute(Node(), NODE_CLIP_SHAPE);
    if (fragment_clip_rect_) {
      const auto& rect = *fragment_clip_rect_;
      ApplyOverflowClipRectangle(rect[0], rect[1], rect[2], rect[3]);
    }
    ApplyFragmentLayerContentClip();
  }
  if (projection && projection->clip_self_only) Invalidate();
}

}  // namespace lynx::tasm::harmony

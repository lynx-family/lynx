// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/platform_renderer_scroll.h"

#include <algorithm>
#include <utility>

namespace lynx::tasm {

namespace {
bool SameClipShape(const ScrollParent& a, const ScrollParent& b) {
  if (a.id != b.id || a.mode != b.mode) return false;
  if (a.IsRadii()) return a.radii == b.radii;
  return !a.HasClip() || (a.viewport.width == b.viewport.width &&
                          a.viewport.height == b.viewport.height);
}
}  // namespace

bool ScrollProjection::Contains(float x, float y) const {
  if (!clip) return true;
  if (x < (*clip)[0] || y < (*clip)[1] || x >= (*clip)[2] || y >= (*clip)[3])
    return false;
  if (!rounded) return true;
  if (const auto* outline = rounded->outline) {
    // Match the actual mask on backends that use a single convex contour.
    Point prev = outline->back();
    for (const auto& pt : *outline) {
      if ((pt[0] - prev[0]) * (y - prev[1]) < (pt[1] - prev[1]) * (x - prev[0]))
        return false;
      prev = pt;
    }
  }
  // A thick border can leave less padding space than an opposing radius.
  // Drawing fits the path to the box, but input must still respect the
  // original curved edge, including when a backend has a single mask.
  for (size_t i = 0; i < rounded->shapes.size(); ++i) {
    const auto& origin = rounded->origins[i];
    if (!rounded->shapes[i].Contains(x - origin[0], y - origin[1]))
      return false;
  }
  return true;
}

PlatformRendererImpl::ScrollBindings::ScrollBindings() = default;
PlatformRendererImpl::ScrollBindings::~ScrollBindings() = default;

bool PlatformRendererImpl::HasScrollParents() const {
  return scroll_bindings_ && !scroll_bindings_->parents.empty();
}

const ScrollProjection* PlatformRendererImpl::GetScrollProjection() const {
  return HasScrollParents() ? &scroll_bindings_->projection : nullptr;
}

PlatformRendererImpl* PlatformRendererImpl::GetProjectedScrollParent() const {
  if (!scroll_bindings_) return nullptr;
  for (const auto& link : scroll_bindings_->parents) {
    if (link.geometry.mode == ScrollParent::Mode::kFollow) {
      if (auto* source = link.source.get())
        return static_cast<PlatformRendererImpl*>(source);
    }
  }
  return nullptr;
}

void PlatformRendererImpl::SetScrollParents(
    const ScrollParent* parents, PlatformRendererImpl* const* sources,
    size_t count, bool clip_self_only) {
  // Repainting or resizing a layer usually changes only the clip geometry.
  // Check identity as well as order: a recycled sign may name a new scroller.
  if (scroll_bindings_ && scroll_bindings_->parents.size() == count) {
    size_t i = 0;
    for (; i < count; ++i) {
      auto& link = scroll_bindings_->parents[i];
      if (link.source.get() != sources[i] ||
          (!sources[i] && parents[i].NeedsSource()))
        break;
      auto& rounded = scroll_bindings_->rounded;
      if (rounded && !rounded->geometry_dirty &&
          !SameClipShape(link.geometry, parents[i]))
        rounded->geometry_dirty = true;
      link.geometry = parents[i];
    }
    if (i == count) {
      scroll_bindings_->clip_self_only = clip_self_only;
      return;
    }
  }
  ClearScrollParents();
  for (size_t i = 0; i < count; ++i) {
    if (sources[i]) {
      AddScrollParent(parents[i], *sources[i], clip_self_only);
    } else if (!parents[i].NeedsSource()) {
      if (!scroll_bindings_)
        scroll_bindings_ = std::make_unique<ScrollBindings>();
      scroll_bindings_->clip_self_only = clip_self_only;
      scroll_bindings_->parents.push_back(ScrollBindings::Link{parents[i], {}});
    }
  }
}

void PlatformRendererImpl::ClearScrollParents() {
  if (!scroll_bindings_) return;
  for (const auto& link : scroll_bindings_->parents) {
    if (auto* source = static_cast<PlatformRendererImpl*>(link.source.get())) {
      source->scroll_bindings_->dependents.erase(this);
    }
  }
  scroll_bindings_->parents.clear();
  if (scroll_bindings_->rounded)
    scroll_bindings_->rounded->geometry_dirty = true;
}

void PlatformRendererImpl::AddScrollParent(const ScrollParent& parent,
                                           PlatformRendererImpl& source,
                                           bool clip_self_only) {
  if (&source == this) return;
  if (!scroll_bindings_) scroll_bindings_ = std::make_unique<ScrollBindings>();
  if (!source.scroll_bindings_)
    source.scroll_bindings_ = std::make_unique<ScrollBindings>();
  scroll_bindings_->clip_self_only = clip_self_only;
  source.scroll_bindings_->dependents.insert_or_assign(this, WeakFromThis());
  scroll_bindings_->parents.push_back(
      ScrollBindings::Link{parent, source.WeakFromThis()});
}

void PlatformRendererImpl::OnScrollOffsetChanged() {
  if (!scroll_bindings_) return;
  const auto& scroll = GetPlatformState()->scroll_offset;
  if (scroll_bindings_->scroll_offset) {
    scroll_bindings_->scroll_offset->store(
        scroll.value_or(std::array<float, 2>{}), std::memory_order_relaxed);
  }
  // Clearing a host also resets the displacement of any surviving layers.
  // Only visit layers bound to this source. No layout or display-list walk.
  for (const auto& entry : scroll_bindings_->dependents) {
    if (auto* layer = static_cast<PlatformRendererImpl*>(entry.second.get())) {
      layer->ApplyScrollProjection();
    }
  }
}

void PlatformRendererImpl::ApplyScrollProjection() {
  if (!scroll_bindings_) return;
  auto& projection = scroll_bindings_->projection;
  projection = {};
  auto& offset = projection.offset;
  projection.clip_self_only =
      HasScrollParents() && scroll_bindings_->clip_self_only;
  float clip_x = 0.f, clip_y = 0.f;
  using Mode = ScrollParent::Mode;
  auto& rounded = scroll_bindings_->rounded;
  size_t count = 0;
  const auto& links = scroll_bindings_->parents;
  int32_t sticky_port = 0;
  float inherited_shift[2] = {};
  for (size_t i = 0; i < links.size(); ++i) {
    const auto& link = links[i];
    const auto& parent = link.geometry;
    if (parent.IsRadii()) continue;
    const auto* source = link.source.get();
    if (!source && parent.NeedsSource()) {
      // A dead link can shift the index of every subsequent clip.
      if (rounded) rounded->geometry_dirty = true;
      continue;
    }
    if (parent.IsSticky()) {
      if (sticky_port != parent.id) {
        sticky_port = parent.id;
        inherited_shift[0] = inherited_shift[1] = 0.f;
      }
      const int axis = parent.StickyAxis();
      float position = -inherited_shift[axis];
      if (source) {
        const auto& scroll = source->GetPlatformState()->scroll_offset;
        if (scroll) position += (*scroll)[axis];
      }
      const float shift = parent.sticky.Shift(position);
      inherited_shift[axis] += shift;
      if (parent.mode == Mode::kCancelStickyX ||
          parent.mode == Mode::kCancelStickyY) {
        // A fixed descendant escapes the sticky translation entirely.
        offset[axis] -= shift;
      } else {
        if (parent.mode == Mode::kStickyX || parent.mode == Mode::kStickyY)
          offset[axis] += shift;
        // An inherited shift moves the shared clip in local coordinates too.
        (axis == 0 ? clip_x : clip_y) -= shift;
      }
      continue;
    }
    if (source) {
      const auto& scroll = source->GetPlatformState()->scroll_offset;
      if (parent.mode == Mode::kCompensate) {
        if (scroll) {
          offset[0] += (*scroll)[0];
          offset[1] += (*scroll)[1];
        }
        continue;
      }
      // Walk from inner to outer. A viewport moves in layer coordinates
      // even if the native scroll view already applies its translation.
      if (scroll) {
        clip_x += (*scroll)[0];
        clip_y += (*scroll)[1];
        if (parent.mode == Mode::kFollow) {
          offset[0] -= (*scroll)[0];
          offset[1] -= (*scroll)[1];
        }
      }
    }
    const auto& viewport = parent.viewport;
    const float x = viewport.x + clip_x, y = viewport.y + clip_y;
    // Consume radii only with their live viewport. A detached source can
    // leave the adjacent records behind until the next display list.
    if (i + 2 < links.size()) {
      const auto& rx = links[i + 1].geometry;
      const auto& ry = links[i + 2].geometry;
      if (rx.mode == Mode::kRadiiX && ry.mode == Mode::kRadiiY &&
          rx.id == parent.id && ry.id == parent.id) {
        if (!rounded) rounded = std::make_unique<ScrollBindings::ClipChain>();
        if (count == rounded->origins.size()) {
          rounded->origins.emplace_back();
          rounded->shapes.emplace_back();
          rounded->geometry_dirty = true;
        }
        rounded->origins[count] = {x, y};
        if (rounded->geometry_dirty) {
          auto& shape = rounded->shapes[count];
          shape.width = viewport.width;
          shape.height = viewport.height;
          for (size_t corner = 0; corner < 4; ++corner) {
            shape.radii[2 * corner] = rx.radii[corner];
            shape.radii[2 * corner + 1] = ry.radii[corner];
          }
        }
        ++count;
        i += 2;
      }
    }
    if (!projection.clip) {
      projection.clip = {x, y, x + viewport.width, y + viewport.height};
    } else {
      auto& clip = *projection.clip;
      clip[0] = std::max(clip[0], x);
      clip[1] = std::max(clip[1], y);
      clip[2] = std::min(clip[2], x + viewport.width);
      clip[3] = std::min(clip[3], y + viewport.height);
    }
  }
  if (rounded && count == 0) rounded.reset();
  if (rounded) {
    if (rounded->shapes.size() != count) {
      rounded->shapes.resize(count);
      rounded->origins.resize(count);
    }
    projection.rounded = rounded.get();
    if (rounded->geometry_dirty) rounded->mask.reset();
    rounded->outline = nullptr;
    projection.shapes_changed = rounded->geometry_dirty;
    rounded->geometry_dirty = false;
  }
  OnApplyScrollProjection(projection);
}

}  // namespace lynx::tasm

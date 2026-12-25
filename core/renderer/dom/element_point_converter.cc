// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/element_point_converter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

#include "base/include/vector.h"
#include "core/public/common_constants.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/transforms/transform_operations_helper.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "gfx/geometry/matrix44.h"

namespace lynx {
namespace tasm {
namespace {

Element* FindLayoutParent(Element* element, Element* root) {
  auto* layout_node = element->slnode();
  if (layout_node == nullptr) {
    return nullptr;
  }
  if (element->IsOverlay() || layout_node->IsViewportFixed()) {
    return root;
  }
  // Out-of-flow offsets are already relative to the containing block.
  // Walking skipped static ancestors would double their offsets and apply
  // scroll or clipping that the positioned box does not inherit.
  const auto* parent_layout_node =
      layout_node->GetLayoutConfigs().UsesWebPositioning()
          ? layout_node->LayoutOffsetParent()
          : layout_node->ParentLayoutObject();
  if (parent_layout_node == nullptr) {
    return nullptr;
  }
  if (root->slnode() == parent_layout_node) {
    return root;
  }
  for (auto* candidate = element->render_parent(); candidate != nullptr;
       candidate = candidate->render_parent()) {
    if (candidate->slnode() == parent_layout_node) {
      return candidate;
    }
  }
  return nullptr;
}

bool BuildPathToRoot(Element* element, Element* root,
                     base::InlineVector<Element*, 8>& path) {
  while (element != nullptr) {
    if (element->will_destroy() || !element->IsAttached() ||
        element->slnode() == nullptr ||
        std::find(path.begin(), path.end(), element) != path.end()) {
      return false;
    }
    path.push_back(element);
    if (element == root) {
      return true;
    }
    if (!element->attached_to_layout_parent() &&
        !element->slnode()->IsViewportFixed() && !element->IsOverlay()) {
      return false;
    }
    element = FindLayoutParent(element, root);
  }
  return false;
}

gfx::Matrix44 LocalTransform(Element* element) {
  if (const auto* transform = element->CustomLayerTransform()) {
    return *transform;
  }
  gfx::Matrix44 result;
  auto* style = element->computed_css_style();
  if (style == nullptr || !style->HasTransform()) {
    return result;
  }

  const auto layout_result = element->layout_result();
  const auto transform_operations = transforms::ConvertToGfxTransformOperations(
      *style->GetTransformData(), layout_result.size_.width_,
      layout_result.size_.height_);
  const auto transform = transform_operations.ApplyRemaining(
      0, layout_result.size_.width_, layout_result.size_.height_);
  float origin_x = 0.5f * layout_result.size_.width_;
  float origin_y = 0.5f * layout_result.size_.height_;
  if (style->HasTransformOrigin()) {
    const auto& origin = *style->GetTransformOriginData();
    origin_x = starlight::NLengthToLayoutUnit(
                   origin.x, starlight::LayoutUnit(layout_result.size_.width_))
                   .ToFloat();
    origin_y = starlight::NLengthToLayoutUnit(
                   origin.y, starlight::LayoutUnit(layout_result.size_.height_))
                   .ToFloat();
  }
  result.preTranslate(origin_x, origin_y, 0.f);
  result.preConcat(transform);
  result.preTranslate(-origin_x, -origin_y, 0.f);
  return result;
}

// Take one snapshot per scrollport so all points, including nested sticky
// offsets and their parent scroll, use the same position during conversion.
class CoordinateConverter {
 public:
  bool ConvertPoints(base::geometry::FloatPoint* points, size_t count,
                     Element* from, Element* to);
  base::flex_optional<base::geometry::FloatRect> ConvertBounds(
      const base::geometry::FloatRect& rect, Element* from, Element* to);

 private:
  std::array<float, 2> Between(Element* child, Element* parent) {
    std::array<float, 2> sticky{child->sticky_translation_x(),
                                child->sticky_translation_y()};
    if (kSupportsWebPositioning && web_fragments_ && child->is_sticky() &&
        !child->IsComposeLayout() && child->fragment_impl()) {
      std::array<float, 2> scroll{};
      const auto id = child->slnode()->ScrollClipParentId();
      if (id >= 0) {
        auto* port = child->element_manager()->node_manager()->Get(id);
        if (port && port->is_scroll_view()) scroll = Scroll(port);
      }
      sticky = child->fragment_impl()->StickyTranslation(scroll);
    }
    std::array<float, 2> offset{child->left() + sticky[0],
                                child->top() + sticky[1]};
    const auto scroll = parent->slnode()->attr_map().getScroll();
    if (!child->slnode()->IsViewportFixed() &&
        (parent->is_list() || (scroll.has_value() && *scroll) ||
         (web_fragments_ && parent->is_scroll_view()))) {
      const auto position = Scroll(parent);
      offset[0] -= position[0];
      offset[1] -= position[1];
    }
    return offset;
  }

  std::array<float, 2> Scroll(Element* port) {
    if (!kSupportsWebPositioning || !web_fragments_ ||
        !port->is_scroll_view() || !port->fragment_impl()) {
      return {port->scroll_offset_x(), port->scroll_offset_y()};
    }
    for (const auto& entry : snapshots_) {
      if (entry.port == port) return entry.offset;
    }
    auto offset = port->fragment_impl()->ScrollOffset();
    snapshots_.push_back(Snapshot{port, offset});
    return offset;
  }

  struct Snapshot {
    Element* port;
    std::array<float, 2> offset;
  };
  bool web_fragments_{false};
  base::InlineVector<Snapshot, 2> snapshots_;
};

bool OffsetOverlayPoints(base::geometry::FloatPoint* points, size_t count,
                         Element* overlay, bool to_page) {
  const auto* offset = overlay->platform_root_offset();
  if (!offset) {
    return false;
  }
  // Bridge the independent native window directly to Page. Its platform
  // origin replaces the placeholder's layout position and parent transforms.
  const float x = to_page ? (*offset)[0] : -(*offset)[0];
  const float y = to_page ? (*offset)[1] : -(*offset)[1];
  for (size_t i = 0; i < count; ++i) {
    points[i] = {points[i].X() + x, points[i].Y() + y};
  }
  return true;
}

base::geometry::FloatRect BoundsOfConvertedCorners(
    const base::geometry::FloatPoint (&corners)[4]) {
  float left = corners[0].X();
  float top = corners[0].Y();
  float right = corners[0].X();
  float bottom = corners[0].Y();
  for (size_t index = 1; index < std::size(corners); ++index) {
    left = std::min(left, corners[index].X());
    top = std::min(top, corners[index].Y());
    right = std::max(right, corners[index].X());
    bottom = std::max(bottom, corners[index].Y());
  }
  return {{left, top}, {right - left, bottom - top}};
}

void IntersectAxisAlignedBounds(base::geometry::FloatRect& rect,
                                const base::geometry::FloatRect& clip,
                                bool clip_x, bool clip_y) {
  float left = rect.X();
  float top = rect.Y();
  float right = rect.MaxX();
  float bottom = rect.MaxY();
  if (clip_x) {
    left = std::max(left, clip.X());
    right = std::min(right, clip.MaxX());
    if (right < left) {
      right = left;
    }
  }
  if (clip_y) {
    top = std::max(top, clip.Y());
    bottom = std::min(bottom, clip.MaxY());
    if (bottom < top) {
      bottom = top;
    }
  }
  rect = {{left, top}, {right - left, bottom - top}};
}

bool CoordinateConverter::ConvertPoints(base::geometry::FloatPoint* points,
                                        size_t count, Element* from,
                                        Element* to) {
  if (from == nullptr || to == nullptr || from->element_manager() == nullptr ||
      from->element_manager() != to->element_manager()) {
    return false;
  }

  for (size_t i = 0; i < count; ++i) {
    if (!std::isfinite(points[i].X()) || !std::isfinite(points[i].Y())) {
      return false;
    }
  }

  auto* manager = from->element_manager();
  if (!manager->IsLayoutInElementModeOn()) {
    return false;
  }

  auto* root = manager->root();
  if (root == nullptr || root->slnode() == nullptr) {
    return false;
  }

  base::InlineVector<Element*, 8> source_path;
  base::InlineVector<Element*, 8> target_path;
  if (!BuildPathToRoot(from, root, source_path) ||
      !BuildPathToRoot(to, root, target_path)) {
    return false;
  }
  if (from == to) {
    return true;
  }

  size_t source_common_ancestor_index = source_path.size() - 1;
  size_t target_common_ancestor_index = target_path.size() - 1;
  while (source_common_ancestor_index > 0 && target_common_ancestor_index > 0 &&
         source_path[source_common_ancestor_index - 1] ==
             target_path[target_common_ancestor_index - 1]) {
    --source_common_ancestor_index;
    --target_common_ancestor_index;
  }

  web_fragments_ = manager->IsFragmentLayerRenderModeOn() &&
                   manager->GetLayoutConfigs().UsesWebPositioning();
  for (size_t index = 0; index < source_common_ancestor_index; ++index) {
    auto* child = source_path[index];
    auto* parent = source_path[index + 1];
    if (child->IsOverlay()) {
      if (!OffsetOverlayPoints(points, count, child, true)) {
        return false;
      }
      continue;
    }
    const auto transform = LocalTransform(child);
    const auto offset = Between(child, parent);
    for (size_t i = 0; i < count; ++i) {
      float converted[2] = {points[i].X(), points[i].Y()};
      transform.mapPoint(converted, converted);
      converted[0] += offset[0];
      converted[1] += offset[1];
      points[i] = {converted[0], converted[1]};
    }
  }

  for (size_t index = target_common_ancestor_index; index > 0; --index) {
    auto* child = target_path[index - 1];
    auto* parent = target_path[index];
    if (child->IsOverlay()) {
      if (!OffsetOverlayPoints(points, count, child, false)) {
        return false;
      }
      continue;
    }
    gfx::Matrix44 inverse;
    if (!LocalTransform(child).invert(&inverse)) {
      return false;
    }
    const auto offset = Between(child, parent);
    for (size_t i = 0; i < count; ++i) {
      float converted[2] = {points[i].X(), points[i].Y()};
      converted[0] -= offset[0];
      converted[1] -= offset[1];
      inverse.mapPoint(converted, converted);
      points[i] = {converted[0], converted[1]};
    }
  }

  for (size_t i = 0; i < count; ++i) {
    if (!std::isfinite(points[i].X()) || !std::isfinite(points[i].Y())) {
      return false;
    }
  }
  return true;
}

base::flex_optional<base::geometry::FloatRect>
CoordinateConverter::ConvertBounds(const base::geometry::FloatRect& rect,
                                   Element* from, Element* to) {
  base::geometry::FloatPoint converted_corners[] = {
      {rect.X(), rect.Y()},
      {rect.MaxX(), rect.Y()},
      {rect.X(), rect.MaxY()},
      {rect.MaxX(), rect.MaxY()},
  };
  if (!ConvertPoints(converted_corners, std::size(converted_corners), from,
                     to)) {
    return {};
  }
  return BoundsOfConvertedCorners(converted_corners);
}

}  // namespace

base::flex_optional<base::geometry::FloatPoint> ConvertPointBetweenElements(
    const base::geometry::FloatPoint& point, Element* from, Element* to) {
  auto converted = point;
  if (!ConvertPointsBetweenElements(&converted, 1, from, to)) {
    return {};
  }
  return converted;
}

bool ConvertPointsBetweenElements(base::geometry::FloatPoint* points,
                                  size_t count, Element* from, Element* to) {
  return CoordinateConverter().ConvertPoints(points, count, from, to);
}

base::flex_optional<base::geometry::FloatRect> ConvertRectBetweenElements(
    const base::geometry::FloatRect& rect, Element* from, Element* to,
    bool clip_bounds) {
  if (!std::isfinite(rect.X()) || !std::isfinite(rect.Y()) ||
      !std::isfinite(rect.MaxX()) || !std::isfinite(rect.MaxY()) ||
      rect.Width() < 0.f || rect.Height() < 0.f) {
    return {};
  }

  CoordinateConverter converter;
  auto result = converter.ConvertBounds(rect, from, to);
  if (!result || !clip_bounds) return result;

  auto* root = from->element_manager()->root();
  base::InlineVector<Element*, 8> source_path;
  if (root == nullptr || !BuildPathToRoot(from, root, source_path)) {
    return {};
  }

  // A transformed clipping box is represented by its axis-aligned bounding
  // box here, matching the rect result contract above. Point conversion remains
  // exact for invertible transforms.
  for (auto* clipper : source_path) {
    // Overlay has a zero-sized layout box and starts an independent viewport.
    // Page clipping ancestors do not clip content in its native window.
    if (clipper->IsOverlay()) {
      break;
    }
    auto* style = clipper->computed_css_style();
    if (style == nullptr) {
      continue;
    }
    const bool web_clip =
        clipper != from &&
        clipper->slnode()->GetLayoutConfigs().UsesWebPositioning() &&
        clipper->slnode()->IsScrollClip();
    const bool clip_x = web_clip || !style->IsOverflowX();
    const bool clip_y = web_clip || !style->IsOverflowY();
    if (!clip_x && !clip_y) {
      continue;
    }
    base::geometry::FloatRect bounds{{0.f, 0.f},
                                     {clipper->width(), clipper->height()}};
    if (web_clip) {
      using starlight::Direction;
      const auto& border = clipper->slnode()->GetLayoutResult().border_;
      const float x = border[Direction::kLeft], y = border[Direction::kTop];
      bounds = {
          {x, y},
          {std::max(0.f, bounds.Width() - x - border[Direction::kRight]),
           std::max(0.f, bounds.Height() - y - border[Direction::kBottom])}};
    }
    auto clip = converter.ConvertBounds(bounds, clipper, to);
    if (!clip.has_value()) {
      return {};
    }
    IntersectAxisAlignedBounds(*result, *clip, clip_x, clip_y);
  }
  return result;
}

}  // namespace tasm
}  // namespace lynx

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/starlight/layout/web_position_layout.h"

#include <algorithm>

#include "core/renderer/starlight/layout/layout_algorithm.h"
#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/layout/position_layout_utils.h"
#include "core/renderer/starlight/layout/property_resolving_utils.h"

namespace lynx::starlight {

LayoutObject* LayoutObject::ResolveFixedContainingBlock(
    LayoutObject* viewport) {
  // Mark only paths to registered fixed boxes. A positioned ancestor alone
  // does not capture a fixed descendant. A transform or filter does.
  const bool needs_static = position_utils::NeedsStaticPosition(this);
  for (auto* parent = ParentLayoutObject(); parent && parent != viewport;
       parent = parent->ParentLayoutObject()) {
    parent->has_fixed_descendants_ = true;
    if (parent->EstablishesFixedContainingBlock()) {
      return parent;
    }
    parent->needs_fixed_static_position_ |= needs_static;
  }
  return viewport;
}

void LayoutAlgorithm::CollectLocalFixedDescendants(LayoutObject* parent) {
  for (auto* node = parent->FirstChild(); node; node = node->Next()) {
    auto* item = static_cast<LayoutObject*>(node);
    if (item->IsNewFixed() &&
        item->GetLayoutDisplay() != DisplayType::kContents &&
        item->ContainingBlockEstablisher() == container_ &&
        !item->GetShouldDisplayNone()) {
      AddFixedItem(item);
    }
    if (item->HasFixedDescendants() &&
        !item->EstablishesFixedContainingBlock()) {
      CollectLocalFixedDescendants(item);
    }
  }
}

namespace position_utils {

// Both insets are definite. Resolve used margins only after measuring the
// border box, including any min/max constraints. The remaining alignment is
// relative to the inset-modified area, independent of flex direction.
float AlignBetweenInsets(LayoutObject* item, const LayoutObject& container,
                         Dimension axis, float area_start, float size,
                         float start_inset, float end_inset) {
  const auto* style = item->GetCSSStyle();
  const bool horizontal = axis == kHorizontal;
  const bool rtl = horizontal && container.GetCSSStyle()->IsAnyRtl();
  const auto first = horizontal ? kLeft : kTop;
  const auto last = horizontal ? kRight : kBottom;
  const bool auto_first =
      logic_direction_utils::GetMargin(style, first).IsAuto();
  const bool auto_last = logic_direction_utils::GetMargin(style, last).IsAuto();
  auto& margins = item->GetBoxInfo()->margin_;
  const float free =
      size - start_inset - end_inset -
      logic_direction_utils::GetBorderBoundDimensionSize(item, axis) -
      (auto_first ? 0.f : margins[first]) - (auto_last ? 0.f : margins[last]);
  if (auto_first || auto_last) {
    if (auto_first && auto_last) {
      // Negative inline space goes to the logical end margin. Negative
      // block space, like positive space, is shared equally.
      margins[first] = horizontal && free < 0 ? (rtl ? free : 0.f) : free / 2;
      margins[last] = free - margins[first];
    } else {
      margins[auto_first ? first : last] = free;
    }
    return 0.f;
  }
  const auto justify = style->GetJustifySelfType();
  const auto align = style->GetAlignSelf();
  if (horizontal ? justify == JustifyType::kAuto
                 : align == FlexAlignType::kAuto) {
    return rtl ? free : 0.f;
  }
  const bool center = horizontal ? justify == JustifyType::kCenter
                                 : align == FlexAlignType::kCenter;
  const bool end = horizontal ? (justify == JustifyType::kEnd) != rtl
                              : align == FlexAlignType::kEnd ||
                                    align == FlexAlignType::kFlexEnd;
  const float offset = center ? free / 2 : (end ? free : 0.f);
  if (free >= 0) return offset;

  // CSS Align 4.4.1.2. When the margin box exceeds the inset rectangle,
  // it may still fit inside the original padding box. Grid lines constrain
  // the alignment area, but do not form new overflow boundaries.
  const float padding_size =
      container.GetLayoutDisplay() == DisplayType::kGrid
          ? logic_direction_utils::GetPaddingBoundDimensionSize(&container,
                                                                axis)
          : size;
  const float low = -std::max(0.f, area_start + start_inset);
  const float high =
      free + std::max(0.f, padding_size - area_start - size + end_inset);
  // A scroller can also expose overflow in the logical end direction.
  if (container.IsScrollClip() && !item->IsFixed()) {
    return rtl ? std::min(high, offset) : std::max(low, offset);
  }
  if (low > high) return rtl ? high : low;
  return std::clamp(offset, low, high);
}
// With neither a preferred size nor a stretched axis, the intrinsic inline
// size supplies the ratio. Keep the content's block-size floor unless it can
// overflow into a scroller.
void ResolveIntrinsicRatio(LayoutObject* item, Constraints& constraints) {
  const auto* style = item->GetCSSStyle();
  if (style->GetAspectRatio() > 0.f && style->GetWidth().IsAuto() &&
      style->GetHeight().IsAuto() &&
      constraints[kHorizontal].Mode() != SLMeasureModeDefinite &&
      constraints[kVertical].Mode() != SLMeasureModeDefinite) {
    const auto intrinsic = item->UpdateMeasure(constraints, false);
    const bool border_box = style->IsBorderBox(item->GetLayoutConfigs());
    const float dx = border_box ? 0.f : item->GetPaddingAndBorderHorizontal();
    const float dy = border_box ? 0.f : item->GetPaddingAndBorderVertical();
    const float ratio = style->GetAspectRatio();
    float height = item->ClampExactHeight((intrinsic.width_ - dx) / ratio + dy);
    constraints[kHorizontal] =
        OneSideConstraint::Definite((height - dy) * ratio + dx);
    if (style->GetMinHeight().IsAuto() && !item->IsScrollClip()) {
      height = std::max(height, intrinsic.height_);
    }
    constraints[kVertical] = OneSideConstraint::Definite(height);
  }
}

Constraints ApplyPositionedAspectRatio(LayoutObject* absolute_or_fixed_item,
                                       Constraints ret, bool stretch_width,
                                       bool stretch_height) {
  const auto* item_style = absolute_or_fixed_item->GetCSSStyle();
  const bool auto_width = item_style->GetWidth().IsAuto();
  const bool auto_height = item_style->GetHeight().IsAuto();
  const bool explicit_y =
      stretch_height && item_style->GetAlignSelf() == FlexAlignType::kStretch;
  // GenerateDefaultConstraints can derive a size from an unclamped preferred
  // size. Recompute that axis after resolving the other axis's min/max.
  const bool width_drives =
      stretch_width ||
      (!auto_width && ret[kHorizontal].Mode() == SLMeasureModeDefinite);
  const bool height_drives =
      stretch_height ||
      (!auto_height && ret[kVertical].Mode() == SLMeasureModeDefinite);
  const bool stretch_both = stretch_width && stretch_height;
  if (width_drives != height_drives || stretch_both) {
    const auto stretched_height = ret[kVertical];
    const auto dependent = width_drives ? kVertical : kHorizontal;
    ret[dependent] = OneSideConstraint::Indefinite();
    property_utils::ApplyMinMaxToConstraints(ret, *absolute_or_fixed_item);
    property_utils::ApplyAspectRatio(absolute_or_fixed_item, ret);
    if (auto_width && auto_height && (width_drives || !explicit_y)) {
      // Transfer constraints back through the ratio only when neither
      // preferred size is definite (CSS Sizing 4, section 4.4).
      const auto primary = width_drives ? kHorizontal : kVertical;
      ret[primary] = OneSideConstraint::Indefinite();
      property_utils::ApplyMinMaxToConstraints(ret, *absolute_or_fixed_item);
      property_utils::ApplyAspectRatio(absolute_or_fixed_item, ret);
    }
    if (stretch_both) {
      // Explicit block stretch is independent of the resulting inline size.
      // Its min/max still transfer to the automatic inline size.
      ret[kVertical] = stretched_height;
      return ret;
    }
    // A preferred ratio supplies an automatic minimum on its dependent
    // axis. Only measure content when it can actually raise that minimum.
    const auto& minimum =
        width_drives ? item_style->GetMinHeight() : item_style->GetMinWidth();
    if (minimum.IsAuto() && !absolute_or_fixed_item->IsScrollClip() &&
        (absolute_or_fixed_item->GetChildCount() ||
         absolute_or_fixed_item->GetSLMeasureFunc())) {
      auto probe = ret;
      probe[dependent] = width_drives
                             ? OneSideConstraint::Indefinite()
                             : OneSideConstraint::AtMost(ret[dependent].Size());
      const auto content = absolute_or_fixed_item->UpdateMeasure(probe, false);
      ret[dependent] = OneSideConstraint::Definite(
          std::max(ret[dependent].Size(),
                   width_drives ? content.height_ : content.width_));
    }
  }
  return ret;
}

}  // namespace position_utils

}  // namespace lynx::starlight

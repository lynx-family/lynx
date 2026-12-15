// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/starlight/layout/position_layout_utils.h"

#include <algorithm>

#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/layout/logic_direction_utils.h"
#include "core/renderer/starlight/layout/property_resolving_utils.h"
#include "core/renderer/starlight/layout/web_position_layout.h"

namespace lynx {
namespace starlight {
namespace {

float CalcInitialOffset(float container_size, float absolute_item_size,
                        Position position) {
  float offset = 0;
  if (Position::kStart == position) {
    offset = 0;
  } else if (Position::kCenter == position) {
    offset = (container_size - absolute_item_size) / 2;
  } else {
    offset = container_size - absolute_item_size;
  }

  return offset;
}

float CalcLengthValue(const NLength& length, const Constraints& constraints,
                      Dimension dimension) {
  const auto offset =
      NLengthToLayoutUnit(length, constraints[dimension].ToPercentBase());
  return offset.IsIndefinite() ? kInvalidPosValue : offset.ToFloat();
}

}  // namespace
namespace position_utils {

float ResolveRelativeHorizontalOffset(const LayoutObject& item,
                                      const Constraints& content_constraints) {
  const auto* style = item.GetCSSStyle();
  const auto percent_base = content_constraints[kHorizontal].ToPercentBase();
  const auto left = NLengthToLayoutUnit(style->GetLeft(), percent_base);
  const auto* parent = item.LayoutOffsetParent();
  if (left.IsDefinite() && (style->GetRight().IsAuto() ||
                            !item.GetLayoutConfigs().UsesWebPositioning() ||
                            !parent || !parent->GetCSSStyle()->IsAnyRtl())) {
    return left.ToFloat();
  }
  const auto right = NLengthToLayoutUnit(style->GetRight(), percent_base);
  return right.IsDefinite() ? -right.ToFloat() : 0.f;
}

float ResolveRelativeVerticalOffset(const LayoutObject& item,
                                    const Constraints& content_constraints) {
  const auto percent_base = content_constraints[kVertical].ToPercentBase();
  const auto top =
      NLengthToLayoutUnit(item.GetCSSStyle()->GetTop(), percent_base);
  if (top.IsDefinite()) return top.ToFloat();
  const auto bottom =
      NLengthToLayoutUnit(item.GetCSSStyle()->GetBottom(), percent_base);
  return bottom.IsDefinite() ? -bottom.ToFloat() : 0.f;
}

bool NeedsStaticPosition(const LayoutObject* item) {
  const auto* style = item->GetCSSStyle();
  return (style->GetLeft().IsAuto() && style->GetRight().IsAuto()) ||
         (style->GetTop().IsAuto() && style->GetBottom().IsAuto());
}

bool NeedsStaticPositionForAutoWidth(const LayoutObject* item) {
  const auto* style = item->GetCSSStyle();
  return style->GetWidth().IsAuto() && style->GetLeft().IsAuto() &&
         style->GetRight().IsAuto();
}

LayoutObject* GetContainingBlockEstablisherForAbsolute(
    LayoutObject* item, LayoutObject* container) {
  if (item->GetCSSStyle()->GetPosition() != PositionType::kAbsolute) {
    return container;
  }
  while (container && !container->EstablishesAbsoluteContainingBlock()) {
    container = container->ContainingBlockEstablisher();
  }
  return container;
}

Constraints GetAbsolutePositionContainingBlockConstraints(
    LayoutObject* containing_block) {
  Constraints content;
  content[kHorizontal] =
      OneSideConstraint::Definite(containing_block->GetContentBoundWidth());
  content[kVertical] =
      OneSideConstraint::Definite(containing_block->GetContentBoundHeight());
  return GetContainingBlockForAbsoluteAndFixed(containing_block, content);
}

FloatPoint TranslateLayoutPositionToContainingBlock(
    const LayoutObject* item, const LayoutObject* container,
    FloatPoint position) {
  auto* containing_block = item->ContainingBlockEstablisher();
  if (!containing_block || containing_block == container) {
    return position;
  }

  // The initial static position is in the layout parent's padding coordinates.
  // Translate it to the actual containing block's padding coordinates.
  float static_left = container->GetLayoutBorderLeftWidth() -
                      containing_block->GetLayoutBorderLeftWidth();
  float static_top = container->GetLayoutBorderTopWidth() -
                     containing_block->GetLayoutBorderTopWidth();
  for (auto* node = container; node != containing_block;
       node = node->ContainingBlockEstablisher()) {
    auto* parent = node->ContainingBlockEstablisher();
    static_left +=
        node->GetBoundLeftFrom(parent, BoundType::kBorder, BoundType::kBorder);
    static_top +=
        node->GetBoundTopFrom(parent, BoundType::kBorder, BoundType::kBorder);
  }
  return FloatPoint(position.X() + static_left, position.Y() + static_top);
}

void ResolveAbsoluteInsetsForContainingBlock(LayoutObject* item) {
  auto* containing_block = item->ContainingBlockEstablisher();
  if (!containing_block) {
    // A measure callback at the root can leave no CSS containing block.
    // Keep both coordinates supplied by the platform alignment callback.
    return;
  }
  const auto bound = containing_block->IsAbsoluteInContentBound()
                         ? BoundType::kContent
                         : BoundType::kPadding;
  const auto constraints =
      GetAbsolutePositionContainingBlockConstraints(containing_block);
  const auto* style = item->GetCSSStyle();
  const BoxPositions position{Position::kStart, Position::kStart};
  // Leave static axes supplied by the layout parent or callback untouched.
  if (!style->GetLeft().IsAuto() || !style->GetRight().IsAuto()) {
    ResolveAndSetStartOffsetForAbsoluteAndFixed(item, containing_block, bound,
                                                position, constraints,
                                                kHorizontal, kLeft);
  }
  if (!style->GetTop().IsAuto() || !style->GetBottom().IsAuto()) {
    ResolveAndSetStartOffsetForAbsoluteAndFixed(
        item, containing_block, bound, position, constraints, kVertical, kTop);
  }
}

void CalcRelativePosition(LayoutObject* item,
                          const Constraints& content_constraints) {
  const float x = ResolveRelativeHorizontalOffset(*item, content_constraints);
  const float y = ResolveRelativeVerticalOffset(*item, content_constraints);
  if (x != 0.f) {
    item->SetBorderBoundLeftFromParentPaddingBound(
        item->GetBorderBoundLeftFromParentPaddingBound() + x);
  }
  if (y != 0.f) {
    item->SetBorderBoundTopFromParentPaddingBound(
        item->GetBorderBoundTopFromParentPaddingBound() + y);
  }
}

Constraints GetContainingBlockForAbsoluteAndFixed(
    LayoutObject* container, const Constraints& base_containing_block) {
  Constraints constraints = base_containing_block;
  if (base_containing_block[kHorizontal].Mode() == SLMeasureModeIndefinite ||
      base_containing_block[kVertical].Mode() == SLMeasureModeIndefinite) {
    return constraints;
  }
  if (!container->IsAbsoluteInContentBound()) {
    constraints[kHorizontal] =
        OneSideConstraint(base_containing_block[kHorizontal].Size() +
                              container->GetLayoutPaddingLeft() +
                              container->GetLayoutPaddingRight(),
                          base_containing_block[kHorizontal].Mode());

    constraints[kVertical] =
        OneSideConstraint(base_containing_block[kVertical].Size() +
                              container->GetLayoutPaddingTop() +
                              container->GetLayoutPaddingBottom(),
                          base_containing_block[kVertical].Mode());
  }

  return constraints;
}

Constraints GetAbsoluteOrFixedItemSizeAndMode(
    LayoutObject* absolute_or_fixed_item, LayoutObject* container,
    const Constraints& absolute_box) {
  Constraints ret = property_utils::GenerateDefaultConstraints(
      *absolute_or_fixed_item, absolute_box);

  if (container->GetLayoutConfigs().IsPositioningQuirksMode()) {
    if (ret[kHorizontal].Mode() != SLMeasureModeDefinite) {
      ret[kHorizontal] = OneSideConstraint::Indefinite();
    }
    if (ret[kVertical].Mode() != SLMeasureModeDefinite) {
      ret[kVertical] = OneSideConstraint::Indefinite();
    }
  }

  const LayoutComputedStyle* item_style = absolute_or_fixed_item->GetCSSStyle();

  LayoutUnit left = NLengthToLayoutUnit(
      item_style->GetLeft(), absolute_box[kHorizontal].ToPercentBase());
  LayoutUnit right = NLengthToLayoutUnit(
      item_style->GetRight(), absolute_box[kHorizontal].ToPercentBase());
  LayoutUnit top = NLengthToLayoutUnit(item_style->GetTop(),
                                       absolute_box[kVertical].ToPercentBase());
  LayoutUnit bottom = NLengthToLayoutUnit(
      item_style->GetBottom(), absolute_box[kVertical].ToPercentBase());

  const FourValue& margin = absolute_or_fixed_item->GetBoxInfo()->margin_;

  // Opposing definite insets stretch an auto size with normal alignment.
  // An explicit non-stretch alignment uses fit-content instead. With a
  // preferred aspect ratio, only one axis stretches implicitly.
  const bool web = container->GetLayoutConfigs().UsesWebPositioning();
  const auto justify = item_style->GetJustifySelfType();
  const auto align = item_style->GetAlignSelf();
  const bool ratio = web && item_style->GetAspectRatio() > 0.f;
  const bool auto_width = item_style->GetWidth().IsAuto();
  const bool auto_height = item_style->GetHeight().IsAuto();
  const bool fill_x = auto_width && left.IsDefinite() && right.IsDefinite();
  const bool fill_y = auto_height && top.IsDefinite() && bottom.IsDefinite();
  const bool explicit_y = fill_y && align == FlexAlignType::kStretch;
  const bool normal_x = !ratio || (auto_height && !explicit_y);
  const bool stretch_width =
      fill_x && (!web || justify == JustifyType::kStretch ||
                 (justify == JustifyType::kAuto && normal_x));
  const bool normal_y = !ratio || (auto_width && !stretch_width);
  const bool stretch_height =
      fill_y && (!web || align == FlexAlignType::kStretch ||
                 (align == FlexAlignType::kAuto && normal_y));
  if (stretch_width) {
    float width = absolute_box[kHorizontal].Size() - left.ToFloat() -
                  right.ToFloat() - margin[kLeft] - margin[kRight];
    ret[kHorizontal] = OneSideConstraint::Definite(width);
  }
  if (stretch_height) {
    float height = absolute_box[kVertical].Size() - top.ToFloat() -
                   bottom.ToFloat() - margin[kTop] - margin[kBottom];
    ret[kVertical] = OneSideConstraint::Definite(height);
  }

  if (!container->GetLayoutConfigs().IsPositioningQuirksMode()) {
    // Width not defined here
    const auto StripOffsetFromConstraints = [&ret](const LayoutUnit& side,
                                                   Dimension axis) {
      if (ret[axis].Mode() == SLMeasureModeAtMost && side.IsDefinite()) {
        ret[axis] =
            OneSideConstraint::AtMost(ret[axis].Size() - side.ToFloat());
      }
    };
    StripOffsetFromConstraints(left, kHorizontal);
    StripOffsetFromConstraints(right, kHorizontal);
    StripOffsetFromConstraints(top, kVertical);
    StripOffsetFromConstraints(bottom, kVertical);
  }

  if (kSupportsWebPositioning && ratio) {
    return ApplyPositionedAspectRatio(absolute_or_fixed_item, ret,
                                      stretch_width, stretch_height);
  }
  property_utils::ApplyAspectRatio(absolute_or_fixed_item, ret);
  return ret;
}

void CalcAbsoluteOrFixedPosition(
    LayoutObject* absolute_or_fixed_item, LayoutObject* container,
    const Constraints& container_constraints,
    BoxPositions absolute_or_fixed_item_initial_position,
    std::array<Direction, 2> directions, bool static_position_only) {
  const auto containing_block =
      GetContainingBlockForAbsoluteAndFixed(container, container_constraints);
  const auto container_bound_type = container->IsAbsoluteInContentBound()
                                        ? BoundType::kContent
                                        : BoundType::kPadding;

  const auto* style = absolute_or_fixed_item->GetCSSStyle();
  const bool web = container->GetLayoutConfigs().UsesWebPositioning();
  auto resolve = [&](Dimension axis, bool use_static_position) {
    if (static_position_only && !use_static_position) return;
    // The static position is supplied by the formatting context, even
    // when the flex container also establishes the containing block.
    const bool use_content = web && use_static_position;
    ResolveAndSetStartOffsetForAbsoluteAndFixed(
        absolute_or_fixed_item, container,
        use_content ? BoundType::kContent : container_bound_type,
        absolute_or_fixed_item_initial_position,
        use_content ? container_constraints : containing_block, axis,
        directions[axis]);
  };
  resolve(kHorizontal, style->GetLeft().IsAuto() && style->GetRight().IsAuto());
  resolve(kVertical, style->GetTop().IsAuto() && style->GetBottom().IsAuto());
  auto* containing_block_establisher =
      absolute_or_fixed_item->ContainingBlockEstablisher();
  if (!static_position_only && containing_block_establisher &&
      containing_block_establisher != container) {
    ResolveAbsoluteInsetsForContainingBlock(absolute_or_fixed_item);
  }
}

// Start always means left or top for now.
void ResolveAndSetStartOffsetForAbsoluteAndFixed(
    LayoutObject* absolute_or_fixed_item, LayoutObject* container,
    BoundType container_bound_type, DimensionValue<Position> positions,
    const Constraints& containing_block, Dimension dimension,
    Direction direction, float offset) {
  const float margin_bound_size =
      logic_direction_utils::GetMarginBoundDimensionSize(absolute_or_fixed_item,
                                                         dimension);

  const float init_start =
      CalcInitialOffset(containing_block[dimension].Size(), margin_bound_size,
                        positions[dimension]);

  const LayoutComputedStyle* item_style = absolute_or_fixed_item->GetCSSStyle();
  const auto start_offset = NLengthToLayoutUnit(
      dimension == Dimension::kHorizontal ? item_style->GetLeft()
                                          : item_style->GetTop(),
      containing_block[dimension].ToPercentBase());
  const auto end_offset = NLengthToLayoutUnit(
      dimension == Dimension::kHorizontal ? item_style->GetRight()
                                          : item_style->GetBottom(),
      containing_block[dimension].ToPercentBase());
  float value = init_start + offset;
  if (start_offset.IsDefinite()) {
    direction = dimension == kHorizontal ? kLeft : kTop;
    value = start_offset.ToFloat() + offset;
    if (kSupportsWebPositioning && end_offset.IsDefinite() &&
        container->GetLayoutConfigs().UsesWebPositioning()) {
      value += AlignBetweenInsets(absolute_or_fixed_item, *container, dimension,
                                  offset, containing_block[dimension].Size(),
                                  start_offset.ToFloat(), end_offset.ToFloat());
    }
  } else if (end_offset.IsDefinite()) {
    direction = dimension == kHorizontal ? kRight : kBottom;
    value = end_offset.ToFloat() + offset;
  }
  // Compute locally without temporarily changing the item's coordinate frame.
  if (direction == kRight || direction == kBottom) {
    const float container_size =
        dimension == kHorizontal
            ? container->GetBoundTypeWidth(container_bound_type)
            : container->GetBoundTypeHeight(container_bound_type);
    value = container_size - margin_bound_size - value;
  }
  const float local_offset = absolute_or_fixed_item->CalcBorderBoundOffsetFrom(
      container, value, BoundType::kMargin, container_bound_type, dimension);
  const FloatPoint local_position = dimension == kHorizontal
                                        ? FloatPoint(local_offset, 0)
                                        : FloatPoint(0, local_offset);
  const auto position = TranslateLayoutPositionToContainingBlock(
      absolute_or_fixed_item, container, local_position);
  // Write only the resolved axis; the other axis may already be positioned
  // against the containing block by an explicit inset.
  if (dimension == kHorizontal) {
    absolute_or_fixed_item->SetBorderBoundLeftFromParentPaddingBound(
        position.X());
  } else {
    absolute_or_fixed_item->SetBorderBoundTopFromParentPaddingBound(
        position.Y());
  }
}

void UpdateStickyItemPosition(LayoutObject* sticky_item,
                              const Constraints& constraints) {
  auto item_style = sticky_item->GetCSSStyle();

  const float left =
      CalcLengthValue(item_style->GetLeft(), constraints, kHorizontal);
  const float right =
      CalcLengthValue(item_style->GetRight(), constraints, kHorizontal);
  const float top =
      CalcLengthValue(item_style->GetTop(), constraints, kVertical);
  const float bottom =
      CalcLengthValue(item_style->GetBottom(), constraints, kVertical);

  sticky_item->UpdatePositions(left, top, right, bottom);
}

Position ReversePosition(Position pos) {
  if (Position::kStart == pos) {
    return Position::kEnd;
  } else if (Position::kEnd == pos) {
    return Position::kStart;
  }

  return Position::kCenter;
}

}  // namespace position_utils
}  // namespace starlight
}  // namespace lynx

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/starlight/layout/position_layout_utils.h"

#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/layout/logic_direction_utils.h"
#include "core/renderer/starlight/layout/property_resolving_utils.h"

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
  float left = 0.f;
  float top = 0.f;
  if (containing_block->IsAbsoluteInContentBound()) {
    left += containing_block->GetLayoutPaddingLeft();
    top += containing_block->GetLayoutPaddingTop();
  }

  const auto constraints =
      GetAbsolutePositionContainingBlockConstraints(containing_block);
  const auto* style = item->GetCSSStyle();
  const auto start_x = NLengthToLayoutUnit(
      style->GetLeft(), constraints[kHorizontal].ToPercentBase());
  const auto end_x = NLengthToLayoutUnit(
      style->GetRight(), constraints[kHorizontal].ToPercentBase());
  const auto start_y = NLengthToLayoutUnit(
      style->GetTop(), constraints[kVertical].ToPercentBase());
  const auto end_y = NLengthToLayoutUnit(
      style->GetBottom(), constraints[kVertical].ToPercentBase());

  // Explicit insets resolve directly against the actual containing block.
  if (start_x.IsDefinite()) {
    item->SetBorderBoundLeftFromParentPaddingBound(left + start_x.ToFloat() +
                                                   item->GetLayoutMarginLeft());
  } else if (end_x.IsDefinite()) {
    item->SetBorderBoundLeftFromParentPaddingBound(
        left + constraints[kHorizontal].Size() - end_x.ToFloat() -
        item->GetLayoutMarginRight() - item->GetBorderBoundWidth());
  }
  if (start_y.IsDefinite()) {
    item->SetBorderBoundTopFromParentPaddingBound(top + start_y.ToFloat() +
                                                  item->GetLayoutMarginTop());
  } else if (end_y.IsDefinite()) {
    item->SetBorderBoundTopFromParentPaddingBound(
        top + constraints[kVertical].Size() - end_y.ToFloat() -
        item->GetLayoutMarginBottom() - item->GetBorderBoundHeight());
  }
}

void CalcRelativePosition(LayoutObject* item,
                          const Constraints& content_constraints) {
  const LayoutComputedStyle* item_style = item->GetCSSStyle();

  const auto left = NLengthToLayoutUnit(
      item_style->GetLeft(), content_constraints[kHorizontal].ToPercentBase());
  if (left.IsDefinite()) {
    item->SetBorderBoundLeftFromParentPaddingBound(
        item->GetBorderBoundLeftFromParentPaddingBound() + left.ToFloat());
  } else {
    const auto right =
        NLengthToLayoutUnit(item_style->GetRight(),
                            content_constraints[kHorizontal].ToPercentBase());
    if (right.IsDefinite()) {
      item->SetBorderBoundLeftFromParentPaddingBound(
          item->GetBorderBoundLeftFromParentPaddingBound() - right.ToFloat());
    }
  }

  const auto top = NLengthToLayoutUnit(
      item_style->GetTop(), content_constraints[kVertical].ToPercentBase());
  if (top.IsDefinite()) {
    item->SetBorderBoundTopFromParentPaddingBound(
        item->GetBorderBoundTopFromParentPaddingBound() + top.ToFloat());
  } else {
    const auto bottom =
        NLengthToLayoutUnit(item_style->GetBottom(),
                            content_constraints[kVertical].ToPercentBase());
    if (bottom.IsDefinite()) {
      item->SetBorderBoundTopFromParentPaddingBound(
          item->GetBorderBoundTopFromParentPaddingBound() - bottom.ToFloat());
    }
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

  if (container->GetLayoutConfigs().IsFullQuirksMode()) {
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

  // absolutely positioned elements can be made to fill the available vertical
  // space by specifying both top and bottom and leaving height unspecified
  // (that is, auto). They can likewise be made to fill the available horizontal
  // space by specifying both left and right and leaving width as auto.
  if (item_style->GetWidth().IsAuto()) {
    if (left.IsDefinite() && right.IsDefinite()) {
      ret[kHorizontal] = OneSideConstraint::Definite(
          absolute_box[kHorizontal].Size() -
          (left.ToFloat() + right.ToFloat() + margin[kLeft] + margin[kRight]));
    }
  }

  if (item_style->GetHeight().IsAuto()) {
    if (top.IsDefinite() && bottom.IsDefinite()) {
      ret[kVertical] = OneSideConstraint::Definite(
          absolute_box[kVertical].Size() -
          (top.ToFloat() + bottom.ToFloat() + margin[kTop] + margin[kBottom]));
    }
  }

  if (!container->GetLayoutConfigs().IsFullQuirksMode()) {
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
  if (!static_position_only ||
      (style->GetLeft().IsAuto() && style->GetRight().IsAuto())) {
    ResolveAndSetStartOffsetForAbsoluteAndFixed(
        absolute_or_fixed_item, container, container_bound_type,
        absolute_or_fixed_item_initial_position, containing_block, kHorizontal,
        directions[kHorizontal]);
  }
  if (!static_position_only ||
      (style->GetTop().IsAuto() && style->GetBottom().IsAuto())) {
    ResolveAndSetStartOffsetForAbsoluteAndFixed(
        absolute_or_fixed_item, container, container_bound_type,
        absolute_or_fixed_item_initial_position, containing_block, kVertical,
        directions[kVertical]);
  }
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

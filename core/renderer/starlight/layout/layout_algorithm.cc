// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/starlight/layout/layout_algorithm.h"

#include <algorithm>
#include <cmath>

#include "core/renderer/starlight/layout/box_info.h"
#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/layout/position_layout_utils.h"
#include "core/renderer/starlight/layout/property_resolving_utils.h"
#include "core/renderer/starlight/layout/relative_layout_algorithm.h"

namespace lynx {
namespace starlight {

LayoutAlgorithm::LayoutAlgorithm(LayoutObject* container)
    : DirectionSelector(
          container->GetCSSStyle()->IsRow(container->GetLayoutConfigs(),
                                          container->attr_map()),
          container->GetCSSStyle()->DirectionIsReverse(
              container->GetLayoutConfigs(), container->attr_map()),
          container->GetCSSStyle()->IsAnyRtl()),
      container_(container),
      container_style_(container->GetCSSStyle()) {}

LayoutAlgorithm::~LayoutAlgorithm() {
  container_ = nullptr;
  container_style_ = nullptr;
}

void LayoutAlgorithm::Update(const Constraints& constraints) {
  UpdateAvailableSizeAndMode(constraints);
  Reset();
}

void LayoutAlgorithm::Initialize(const Constraints& constraints,
                                 const SLNodeSet* fixed_node_set) {
  UpdateAvailableSizeAndMode(constraints);
  InitializeChildren(fixed_node_set);
  InitializeAlgorithmEnv();
}

void LayoutAlgorithm::InitializeWithCompose(
    const ComposeConstraints& constraints) {
  compose_constraints_ =
      constraints.Inset(container_->GetPaddingAndBorderHorizontal(),
                        container_->GetPaddingAndBorderVertical());
  inflow_items_.clear();
  inflow_items_.reserve(container_->GetChildCount());
  // Compose consumes direct children in source order. Visibility follows tree
  // membership rather than CSS display or positioning.
  for (auto* node = container_->FirstChild(); node; node = node->Next()) {
    auto* child = static_cast<LayoutObject*>(node);
    // Native children use this coordinate parent to include container padding.
    child->SetContainingBlockEstablisher(container_);
    inflow_items_.push_back(child);
  }
  InitializeAlgorithmEnv();
}

void LayoutAlgorithm::UpdateWithCompose(const ComposeConstraints& constraints) {
  InitializeWithCompose(constraints);
}

void LayoutAlgorithm::InitializeChildren(const SLNodeSet* fixed_node_set) {
  bool need_order = false;
  if (container_->GetEnableFixedNew()) {
    InitializeFixedNode(fixed_node_set);
  }
  const int child_count = container_->GetChildCount();
  if (child_count > 0) {
    inflow_items_.reserve(child_count);
    absolute_or_fixed_items_.reserve(child_count);
    sticky_items.reserve(child_count);
  }
  const bool collect_absolute = container_->ShouldCollectAbsoluteDescendants();
  for (Node* node = container_->FirstChild(); node != nullptr;
       node = node->Next()) {
    LayoutObject* const child = static_cast<LayoutObject*>(node);
    CollectLayoutableChildren(child, need_order);
    if (collect_absolute) {
      CollectAbsoluteDescendants(child, container_);
    }
  }

  if (need_order) {
    std::stable_sort(inflow_items_.begin(), inflow_items_.end(),
                     [](LayoutObject* obj1, LayoutObject* obj2) -> bool {
                       return obj1->GetCSSStyle()->GetOrder() <
                              obj2->GetCSSStyle()->GetOrder();
                     });
  }
}

bool LayoutAlgorithm::CollectAbsoluteDescendants(LayoutObject* item,
                                                 LayoutObject* layout_parent) {
  const auto display = item->GetCSSStyle()->GetDisplay(item->GetLayoutConfigs(),
                                                       item->attr_map());
  if (display == DisplayType::kNone ||
      (display != DisplayType::kContents && item->IsNewFixed())) {
    return false;
  }
  bool needs_static_position = false;
  if (display != DisplayType::kContents) {
    // A measure callback controls measurement and alignment of its direct
    // children, including absolute children. Such a child is not collected
    // here, but can itself establish a containing block for its descendants.
    const bool platform_child = layout_parent->GetSLMeasureFunc();
    if (!platform_child &&
        item->GetCSSStyle()->GetPosition() == PositionType::kAbsolute) {
      item->SetContainingBlockEstablisher(container_);
      // Direct children are already queued by CollectLayoutableChildren().
      if (layout_parent != container_) {
        absolute_or_fixed_items_.push_back(item);
      }
      needs_static_position = layout_parent != container_ &&
                              position_utils::NeedsStaticPosition(item);
    } else {
      // This relationship also records the coordinate parent of platform
      // children; it does not make the callback an absolute containing block.
      item->SetContainingBlockEstablisher(layout_parent);
    }
    // Stop at the next containing block, including static boxes with effects.
    if (item->EstablishesAbsoluteContainingBlock()) {
      return needs_static_position;
    }
    layout_parent = item;
  }
  for (auto* node = item->FirstChild(); node; node = node->Next()) {
    // Do not short-circuit: every owned descendant needs its relationship.
    needs_static_position |= CollectAbsoluteDescendants(
        static_cast<LayoutObject*>(node), layout_parent);
  }
  if (display != DisplayType::kContents) {
    item->SetNeedsStaticPositionLayout(needs_static_position);
  }
  return needs_static_position;
}

void LayoutAlgorithm::InitializeFixedNode(const SLNodeSet* fixed_node_set) {
  // Only called by root's LayoutAlgorithm.
  if (fixed_node_set != nullptr) {
    const auto container_display = container_->GetCSSStyle()->GetDisplay(
        container_->GetLayoutConfigs(), container_->attr_map());
    if (!container_->GetLayoutConfigs().IsFullQuirksMode() ||
        container_display == DisplayType::kFlex) {
      for (auto& item : *fixed_node_set) {
        const auto display = item->GetCSSStyle()->GetDisplay(
            item->GetLayoutConfigs(), item->attr_map());
        // An ancestor may reuse its measurement or be another fixed node that
        // has not been measured yet. Read its display value directly instead
        // of relying on hidden flags propagated during layout.
        const bool hidden_by_ancestor =
            !item->GetLayoutConfigs().IsFixedNodeWithDisplayNoneQuirksMode() &&
            item->HasDisplayNoneAncestor();
        if (display == DisplayType::kNone || hidden_by_ancestor) {
          item->LayoutDisplayNone();
          continue;
        }
        // Contents has no fixed box. Its children are collected at its
        // structural location, not as children of the layout root.
        if (display == DisplayType::kContents) {
          continue;
        }

        Constraints containing_block = container_constraints_;
        if (!container_->GetLayoutConfigs()
                 .IsAbsoluteAndFixedBoxInfoQuirksMode()) {
          containing_block =
              position_utils::GetContainingBlockForAbsoluteAndFixed(
                  container_, container_constraints_);
        }
        item->GetBoxInfo()->InitializeBoxInfo(containing_block, *item,
                                              item->GetLayoutConfigs());
        if (!container_->GetSLAlignmentFunc()) {
          absolute_or_fixed_items_.push_back(item);
        }
        item->SetContainingBlockEstablisher(container_);
      }
    }
  }
}

void LayoutAlgorithm::HandleDisplayContents(LayoutObject* const item,
                                            bool& need_order) {
  item->HideLayoutObject();
  for (auto* node = item->FirstChild(); node; node = node->Next()) {
    CollectLayoutableChildren(static_cast<LayoutObject*>(node), need_order);
  }
}

void LayoutAlgorithm::CollectLayoutableChildren(LayoutObject* const item,
                                                bool& need_order) {
  const DisplayType display_type = item->GetCSSStyle()->GetDisplay(
      item->GetLayoutConfigs(), item->attr_map());
  // New fixed boxes are collected by the root layout algorithm.
  // Do not skip display:contents nodes: they have no box of their own,
  // and their children must still be collected by the current container.
  if (display_type != DisplayType::kContents && item->IsNewFixed()) {
    return;
  }
  if (display_type == DisplayType::kNone) {
    item->LayoutDisplayNone();
    return;
  } else if (display_type == DisplayType::kContents) {
    HandleDisplayContents(item, need_order);
    return;
  }

  if (item->GetCSSStyle()->GetPosition() == PositionType::kAbsolute &&
      container_->DelegatesAbsoluteLayoutToAncestor() &&
      item->ContainingBlockEstablisher() &&
      item->ContainingBlockEstablisher() != container_) {
    if (position_utils::NeedsStaticPosition(item) &&
        !position_utils::NeedsStaticPositionForAutoWidth(item)) {
      absolute_items_for_static_position_.push_back(
          StaticPositionItem{item, std::nullopt});
    }
    // The ancestor establishing the containing block initializes box info and
    // measures the item once its final size is known. This container supplies
    // only the static position when needed.
    return;
  }

  Constraints containing_block = container_constraints_;
  if (item->IsFixedOrAbsolute() &&
      !container_->GetLayoutConfigs().IsAbsoluteAndFixedBoxInfoQuirksMode()) {
    containing_block = position_utils::GetContainingBlockForAbsoluteAndFixed(
        container_, container_constraints_);
  }

  item->GetBoxInfo()->InitializeBoxInfo(containing_block, *item,
                                        item->GetLayoutConfigs());

  if (!(container_->GetLayoutConfigs().IsFullQuirksMode() &&
        container_->GetCSSStyle()->GetDisplay(container_->GetLayoutConfigs(),
                                              container_->attr_map()) !=
            DisplayType::kFlex) &&
      item->IsFixedOrAbsolute()) {
    auto* owner = position_utils::GetContainingBlockEstablisherForAbsolute(
        item, container_);
    item->SetContainingBlockEstablisher(owner);
    // A callback owns direct children. Below a platform root there may be
    // no CSS containing block, so a static parent must still measure locally.
    if (!container_->GetSLAlignmentFunc() || !owner) {
      absolute_or_fixed_items_.push_back(item);
    }
    return;
  } else if (item->GetCSSStyle()->GetPosition() == PositionType::kSticky) {
    sticky_items.push_back(item);
  }

  inflow_items_.push_back(item);
  item->SetContainingBlockEstablisher(container_);

  if (item->GetCSSStyle()->GetOrder()) {
    need_order = true;
  }
}

bool LayoutAlgorithm::IsInflowSubTreeInSync() const {
  for (const auto* item : inflow_items_) {
    if (!item->IsInflowSubTreeInSyncWithLastMeasurement()) {
      return false;
    }
  }
  return true;
}

void LayoutAlgorithm::UpdateAvailableSizeAndMode(
    const Constraints& constraints) {
  container_constraints_ = Constraints();
  if (constraints[kHorizontal].Mode() != SLMeasureModeIndefinite) {
    container_constraints_[kHorizontal] =
        OneSideConstraint(constraints[kHorizontal].Size() -
                              container_->GetPaddingAndBorderHorizontal(),
                          constraints[kHorizontal].Mode());
  }
  if (constraints[kVertical].Mode() != SLMeasureModeIndefinite) {
    container_constraints_[kVertical] =
        OneSideConstraint(constraints[kVertical].Size() -
                              container_->GetPaddingAndBorderVertical(),
                          constraints[kVertical].Mode());
  }
}

FloatSize LayoutAlgorithm::PostLayoutProcessingAndResultBorderBoxSize() {
  FloatSize result;
  DCHECK(container_constraints_[kHorizontal].Mode() == SLMeasureModeDefinite);
  DCHECK(container_constraints_[kVertical].Mode() == SLMeasureModeDefinite);
  result.width_ = container_->GetBorderBoxWidthFromInnerWidth(
      container_constraints_[kHorizontal].Size());
  result.height_ = container_->GetBorderBoxHeightFromInnerHeight(
      container_constraints_[kVertical].Size());
  result.width_ = container_->ClampExactWidth(result.width_);
  result.height_ = container_->ClampExactHeight(result.height_);
  container_constraints_[kHorizontal] = OneSideConstraint::Definite(
      container_->GetInnerWidthFromBorderBoxWidth(result.width_));
  container_constraints_[kVertical] = OneSideConstraint::Definite(
      container_->GetInnerHeightFromBorderBoxHeight(result.height_));

  AfterResultBorderBoxSize();
  return result;
}

void LayoutAlgorithm::AfterResultBorderBoxSize() {}

void LayoutAlgorithm::AlignAbsoluteAndFixedItems() {
  for (LayoutObject* item : absolute_or_fixed_items_) {
    if (item->GetShouldDisplayNone()) {
      continue;
    }
    if (container_->IsNonDirectAbsoluteDescendant(item)) {
      // The layout parent supplies both-auto axes independently.
      position_utils::ResolveAbsoluteInsetsForContainingBlock(item);
      continue;
    }
    auto item_initial_position = GetAbsoluteOrFixedItemInitialPosition(item);

    std::array<Direction, 2> directions;
    directions[kHorizontal] = HorizontalFront();
    directions[kVertical] = VerticalFront();
    position_utils::CalcAbsoluteOrFixedPosition(
        item, container_, container_constraints_, item_initial_position,
        directions);
  }
}

void LayoutAlgorithm::MeasureAtStaticPosition(const StaticPositionItem& entry,
                                              BoundType parent_bound,
                                              Position position) {
  if (!entry.measure_constraints) {
    return;
  }
  auto constraints = *entry.measure_constraints;
  auto& width = constraints[kHorizontal];
  if (width.Mode() == SLMeasureModeAtMost) {
    // CSS Position §3.5.1. Resolve the static rectangle in physical
    // coordinates so RTL and reversed flex axes use the same area edges.
    if (HorizontalFront() == kRight) {
      position = position_utils::ReversePosition(position);
    }
    const float local_left = parent_bound == BoundType::kContent
                                 ? container_->GetLayoutPaddingLeft()
                                 : 0.f;
    const auto point = position_utils::TranslateLayoutPositionToContainingBlock(
        entry.item, container_, FloatPoint(local_left, 0));
    const float left = point.X() - entry.area_left;
    const float parent_width = container_->GetBoundTypeWidth(parent_bound);
    // The deferred constraint already excludes margins. Recover the full
    // positioning area before computing distances to its edges.
    const float area_width =
        entry.item->GetOuterWidthFromBorderBoxWidth(width.Size());
    float available = area_width - left;
    if (position == Position::kEnd) {
      available = left + parent_width;
    } else if (position == Position::kCenter) {
      // Centered items have equal space on both sides up to the nearer edge.
      const float center = left + parent_width / 2;
      available = 2 * std::min(std::abs(center), std::abs(area_width - center));
    }
    width = OneSideConstraint::AtMost(std::max(
        0.f,
        property_utils::StripMargins(available, *entry.item, kHorizontal)));
  }
  entry.item->UpdateMeasure(constraints, true);
}

void LayoutAlgorithm::AlignAbsoluteItemsForStaticPosition() {
  for (const auto& entry : absolute_items_for_static_position_) {
    auto* item = entry.item;
    const auto position = GetAbsoluteOrFixedItemInitialPosition(item);
    const auto bound = container_->IsAbsoluteInContentBound()
                           ? BoundType::kContent
                           : BoundType::kPadding;
    MeasureAtStaticPosition(entry, bound, position[kHorizontal]);
    position_utils::CalcAbsoluteOrFixedPosition(
        item, container_, container_constraints_, position,
        {HorizontalFront(), VerticalFront()}, true);
  }
}

// Absolute | Fixed
void LayoutAlgorithm::MeasureAbsoluteAndFixed() {
  for (LayoutObject* item : absolute_or_fixed_items_) {
    // Prevent some unexpected behaviors, such as prevent fixed node's
    // UpdateMeasure from being called by the root node's algorithm during the
    // Alignment stage.
    if (item->GetShouldDisplayNone()) {
      continue;
    }
    auto* deferred = MeasureAbsoluteOrFixedItem(
        item, position_utils::GetContainingBlockForAbsoluteAndFixed(
                  container_, container_constraints_));
    if (deferred && container_->IsAbsoluteInContentBound()) {
      deferred->area_left = container_->GetLayoutPaddingLeft();
    }
  }
}

LayoutAlgorithm::StaticPositionItem*
LayoutAlgorithm::MeasureAbsoluteOrFixedItem(
    LayoutObject* item, const Constraints& containing_block) {
  // Descendants skipped local initialization. Direct children only need
  // percentages resolved against the final positioning area.
  const bool descendant = container_->IsNonDirectAbsoluteDescendant(item);
  if (descendant) {
    item->GetBoxInfo()->InitializeBoxInfo(containing_block, *item,
                                          item->GetLayoutConfigs());
  } else {
    item->GetBoxInfo()->ResolveBoxInfoForAbsoluteAndFixed(
        containing_block, *item, item->GetLayoutConfigs());
  }
  Constraints item_size_mode =
      position_utils::GetAbsoluteOrFixedItemSizeAndMode(item, container_,
                                                        containing_block);
  if (descendant && position_utils::NeedsStaticPositionForAutoWidth(item)) {
    if (auto* provider = item->StaticPositionProvider()) {
      // Keep percentage bases (including a selected grid area) with the
      // owner. Only the available width depends on the layout parent's offset.
      auto& pending = provider->absolute_items_for_static_position_;
      pending.push_back(StaticPositionItem{item, item_size_mode});
      return &pending.back();
    }
  }
  item->UpdateMeasure(item_size_mode, true);
  return nullptr;
}

void LayoutAlgorithm::HandleRelativePosition() {
  if (container_->GetLayoutConfigs().IsFullQuirksMode() &&
      container_->GetCSSStyle()->GetDisplay(container_->GetLayoutConfigs(),
                                            container_->attr_map()) !=
          DisplayType::kFlex) {
    return;
  }

  for (LayoutObject* item : inflow_items_) {
    if (item->GetCSSStyle()->GetPosition() == PositionType::kRelative) {
      position_utils::CalcRelativePosition(item, container_constraints_);
    }
  }
}

void LayoutAlgorithm::ItemsUpdateAlignment() {
  // An alignment callback has already aligned its flow children.
  if (!container_->GetSLAlignmentFunc()) {
    for (LayoutObject* item : inflow_items_) {
      item->UpdateAlignment();
    }
  }
  // A static descendant can supply the available width during its alignment.
  // Resolve trailing insets only once the final wrapped height is known.
  AlignAbsoluteAndFixedItems();
  for (LayoutObject* item : absolute_or_fixed_items_) {
    if (item->GetShouldDisplayNone()) {
      continue;
    }
    item->UpdateAlignment();
  }

  for (LayoutObject* item : sticky_items) {
    position_utils::UpdateStickyItemPosition(item, container_constraints_);
  }
}

void LayoutAlgorithm::Alignment() {
  // The measure of absolute and fixed object is on align stage to avoid
  // unnecessary measurement
  MeasureAbsoluteAndFixed();

  if (auto alignment_func = container_->GetSLAlignmentFunc()) {
    alignment_func(container_->GetContext());
    // Without a CSS containing block the callback also owns both axes.
    if (!container_->EstablishesAbsoluteContainingBlock()) {
      return;
    }
  } else {
    AlignInFlowItems();
    AlignAbsoluteItemsForStaticPosition();
    HandleRelativePosition();
  }

  ItemsUpdateAlignment();
}

FloatSize LayoutAlgorithm::SizeDetermination() {
  SizeDeterminationByAlgorithm();

  return PostLayoutProcessingAndResultBorderBoxSize();
}

Constraints LayoutAlgorithm::GenerateDefaultConstraint(
    const LayoutObject& child) const {
  return property_utils::GenerateDefaultConstraints(child,
                                                    container_constraints_);
}

float LayoutAlgorithm::CalculateFloatSizeFromLength(
    const NLength& length, const LayoutUnit& percent_base) {
  return NLengthToLayoutUnit(length, percent_base)
      .ClampIndefiniteToZero()
      .ToFloat();
}

const NLength& LayoutAlgorithm::GapStyle(Dimension dimension) const {
  return dimension == kHorizontal ? container_style_->GetGridColumnGap()
                                  : container_style_->GetGridRowGap();
}

void LayoutAlgorithm::SetContainerBaseline() {}

}  // namespace starlight
}  // namespace lynx

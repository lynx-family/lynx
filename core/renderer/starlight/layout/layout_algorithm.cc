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
#include "core/renderer/starlight/layout/web_position_layout.h"

namespace lynx {
namespace starlight {

namespace {

void MeasurePositionedBox(LayoutObject* item, Constraints constraints) {
  if (kSupportsWebPositioning &&
      item->GetLayoutConfigs().UsesWebPositioning()) {
    position_utils::ResolveIntrinsicRatio(item, constraints);
  }
  item->UpdateMeasure(constraints, true);
}

}  // namespace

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
  if (fixed_node_set && container_->GetEnableFixedNew()) {
    InitializeFixedNode(fixed_node_set);
  }
  const int child_count = container_->GetChildCount();
  if (child_count > 0) {
    inflow_items_.reserve(child_count);
    // Out-of-flow and sticky lists have inline storage. Reserving two
    // more full sibling lists penalizes ordinary in-flow containers.
  }
  for (Node* node = container_->FirstChild(); node != nullptr;
       node = node->Next()) {
    LayoutObject* const child = static_cast<LayoutObject*>(node);
    CollectLayoutableChildren(child, need_order);
  }

  // A fixed descendant can use the static position of an absolute or
  // another fixed ancestor. Measure those ancestors first, in tree order,
  // regardless of the iteration order of the fixed node set.
  if (kSupportsWebPositioning &&
      container_->GetLayoutConfigs().UsesWebPositioning() &&
      ((fixed_node_set && !fixed_node_set->empty()) ||
       (container_->HasFixedDescendants() &&
        container_->EstablishesFixedContainingBlock()))) {
    CollectLocalFixedDescendants(container_);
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
  const auto display = item->GetLayoutDisplay();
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
      absolute_or_fixed_items_.push_back(item);
      needs_static_position = position_utils::NeedsStaticPosition(item);
    } else {
      // This relationship also records the coordinate parent of platform
      // children; it does not make the callback an absolute containing block.
      item->SetContainingBlockEstablisher(layout_parent);
    }
    // Stop at the next containing block, including static boxes with effects.
    if (item->EstablishesAbsoluteContainingBlockForBox()) {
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
  if (container_->GetLayoutConfigs().IsPositioningQuirksMode() &&
      container_->GetLayoutDisplay() != DisplayType::kFlex) {
    return;
  }
  for (auto* item : *fixed_node_set) {
    const auto display = item->GetLayoutDisplay();
    // Read actual display values before deciding ownership. A hidden ancestor
    // can still have cached measurements from an earlier layout.
    if (display == DisplayType::kNone ||
        (!item->GetLayoutConfigs().IsFixedNodeWithDisplayNoneQuirksMode() &&
         item->HasDisplayNoneAncestor())) {
      item->LayoutDisplayNone();
      continue;
    }
    if (display == DisplayType::kContents) {
      continue;
    }
    if (kSupportsWebPositioning &&
        container_->GetLayoutConfigs().UsesWebPositioning()) {
      item->SetContainingBlockEstablisher(
          item->ResolveFixedContainingBlock(container_));
    } else {
      item->SetContainingBlockEstablisher(container_);
      AddFixedItem(item);
    }
  }
}

void LayoutAlgorithm::AddFixedItem(LayoutObject* item) {
  Constraints containing_block = container_constraints_;
  if (!container_->GetLayoutConfigs().IsAbsoluteAndFixedBoxInfoQuirksMode()) {
    containing_block = position_utils::GetContainingBlockForAbsoluteAndFixed(
        container_, container_constraints_);
  }
  item->GetBoxInfo()->InitializeBoxInfo(containing_block, *item,
                                        item->GetLayoutConfigs());
  absolute_or_fixed_items_.push_back(item);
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
  const DisplayType display_type = item->GetLayoutDisplay();
  // Fixed boxes are measured by their fixed containing block.
  // Do not skip display:contents nodes: they have no box of their own,
  // and their children must still be collected by the current container.
  if (display_type != DisplayType::kContents && item->IsNewFixed()) {
    if (item->GetLayoutConfigs().UsesWebPositioning() &&
        item->ContainingBlockEstablisher() &&
        item->ContainingBlockEstablisher() != container_ &&
        position_utils::NeedsStaticPosition(item) &&
        !position_utils::NeedsStaticPositionForAutoWidth(item)) {
      absolute_items_for_static_position_.push_back(
          StaticPositionItem{item, std::nullopt});
    }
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

  if (item->IsFixedOrAbsolute() &&
      !(container_->GetLayoutConfigs().IsPositioningQuirksMode() &&
        container_->GetLayoutDisplay() != DisplayType::kFlex)) {
    absolute_or_fixed_items_.push_back(item);
    item->SetContainingBlockEstablisher(
        position_utils::GetContainingBlockEstablisherForAbsolute(item,
                                                                 container_));
  } else {
    if (item->GetCSSStyle()->GetPosition() == PositionType::kSticky) {
      sticky_items.push_back(item);
    }
    inflow_items_.push_back(item);
    item->SetContainingBlockEstablisher(container_);
    if (item->GetCSSStyle()->GetOrder()) {
      need_order = true;
    }
  }

  // The direct box already has a coordinate parent and, when absolute, a
  // queue entry. Only search below boxes which delegate absolute layout.
  // Default relative trees never need a second traversal.
  if (!item->EstablishesAbsoluteContainingBlockForBox() &&
      container_->ShouldCollectAbsoluteDescendants()) {
    bool needs_static_position = false;
    for (auto* node = item->FirstChild(); node; node = node->Next()) {
      needs_static_position |=
          CollectAbsoluteDescendants(static_cast<LayoutObject*>(node), item);
    }
    item->SetNeedsStaticPositionLayout(needs_static_position);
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

bool LayoutAlgorithm::DeferFixedMeasurement(const LayoutObject* item) const {
  return item->IsFixed() &&
         container_->GetLayoutConfigs().UsesWebPositioning() &&
         position_utils::NeedsStaticPositionForAutoWidth(item) &&
         container_->IsAbsoluteDescendant(item);
}

void LayoutAlgorithm::AlignAbsoluteAndFixedItem(size_t index) {
  auto* item = absolute_or_fixed_items_[index];
  if (DeferFixedMeasurement(item)) {
    MeasureAbsoluteOrFixedItem(
        item,
        position_utils::GetContainingBlockForAbsoluteAndFixed(
            container_, container_constraints_),
        0.f);
  }
  if (container_->GetSLAlignmentFunc() ||
      container_->IsAbsoluteDescendant(item)) {
    // The layout parent supplies both-auto axes. Resolve explicit insets
    // after any deferred measurement, including a final wrapped height.
    if (item->GetCSSStyle()->GetPosition() == PositionType::kAbsolute ||
        item->GetLayoutConfigs().UsesWebPositioning()) {
      position_utils::ResolveAbsoluteInsetsForContainingBlock(item);
    }
    return;
  }
  position_utils::CalcAbsoluteOrFixedPosition(
      item, container_, container_constraints_,
      GetAbsoluteOrFixedItemInitialPosition(item),
      {HorizontalFront(), VerticalFront()});
}

void LayoutAlgorithm::MeasureAtStaticPosition(const StaticPositionItem& entry,
                                              BoundType parent_bound,
                                              Position position) {
  if (!entry.measure_constraints) {
    return;
  }
  auto constraints = *entry.measure_constraints;
  auto& width = constraints[kHorizontal];
  // The anchor is a physical edge or center of the static-position
  // rectangle. The margin box must fit between it and the opposite edge
  // of the actual positioning area (both edges for center alignment).
  if (HorizontalFront() == kRight) {
    position = position_utils::ReversePosition(position);
  }
  const bool inline_start =
      position ==
      (container_style_->IsAnyRtl() ? Position::kEnd : Position::kStart);
  if (width.Mode() == SLMeasureModeAtMost &&
      (inline_start || container_->GetLayoutConfigs().UsesWebPositioning())) {
    float anchor = parent_bound == BoundType::kContent
                       ? container_->GetLayoutPaddingLeft()
                       : 0.f;
    const float extent = container_->GetBoundTypeWidth(parent_bound);
    if (position == Position::kEnd) anchor += extent;
    if (position == Position::kCenter) anchor += extent / 2;
    const auto point = position_utils::TranslateLayoutPositionToContainingBlock(
        entry.item, container_, FloatPoint(anchor, 0));
    const float left = point.X() - entry.area_left;
    const float right = width.Size() + entry.item->GetLayoutMarginLeft() +
                        entry.item->GetLayoutMarginRight() - left;
    const float inset = position == Position::kStart ? left
                        : position == Position::kEnd ? right
                                                     : std::abs(left - right);
    width = OneSideConstraint::AtMost(std::max(0.f, width.Size() - inset));
  }
  MeasurePositionedBox(entry.item, constraints);
}

void LayoutAlgorithm::AlignStaticPositionItem(const StaticPositionItem& entry) {
  auto* item = entry.item;
  const auto position = GetAbsoluteOrFixedItemInitialPosition(item);
  const auto bound = container_->IsAbsoluteInContentBound() ||
                             container_->GetLayoutConfigs().UsesWebPositioning()
                         ? BoundType::kContent
                         : BoundType::kPadding;
  MeasureAtStaticPosition(entry, bound, position[kHorizontal]);
  position_utils::CalcAbsoluteOrFixedPosition(
      item, container_, container_constraints_, position,
      {HorizontalFront(), VerticalFront()}, true);
}

// Absolute | Fixed
void LayoutAlgorithm::MeasureAbsoluteAndFixed() {
  for (LayoutObject* item : absolute_or_fixed_items_) {
    // Prevent some unexpected behaviors, such as prevent fixed node's
    // UpdateMeasure from being called by the root node's algorithm during the
    // Alignment stage.
    if (item->GetShouldDisplayNone() || DeferFixedMeasurement(item)) {
      continue;
    }
    MeasureAbsoluteOrFixedItem(
        item,
        position_utils::GetContainingBlockForAbsoluteAndFixed(
            container_, container_constraints_),
        container_->IsAbsoluteInContentBound()
            ? container_->GetLayoutPaddingLeft()
            : 0.f);
  }
}

void LayoutAlgorithm::MeasureAbsoluteOrFixedItem(
    LayoutObject* item, const Constraints& containing_block, float area_left) {
  // Descendants skipped local initialization. Direct children only need
  // percentages resolved against the final positioning area.
  const bool descendant = container_->IsAbsoluteDescendant(item);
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
  if (position_utils::NeedsStaticPositionForAutoWidth(item)) {
    StaticPositionItem entry{item, item_size_mode, area_left};
    if (descendant) {
      if (auto* provider = item->StaticPositionProvider()) {
        // Percentages use the owner's area, even for a selected grid track.
        if (item->IsFixed()) {
          // The provider may itself be out of flow. It has completed
          // alignment by the time its fixed descendant is visited.
          provider->AlignStaticPositionItem(entry);
        } else {
          provider->absolute_items_for_static_position_.push_back(entry);
        }
        return;
      }
    } else if (container_->GetLayoutConfigs().UsesWebPositioning() &&
               container_->GetLayoutDisplay() != DisplayType::kGrid &&
               !container_->GetSLAlignmentFunc()) {
      const auto position = GetAbsoluteOrFixedItemInitialPosition(item);
      MeasureAtStaticPosition(entry, BoundType::kContent,
                              position[kHorizontal]);
      return;
    }
  }
  MeasurePositionedBox(item, item_size_mode);
}

void LayoutAlgorithm::HandleRelativePosition() {
  if (container_->GetLayoutConfigs().IsPositioningQuirksMode() &&
      container_->GetLayoutDisplay() != DisplayType::kFlex) {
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
  const bool web = container_->GetLayoutConfigs().UsesWebPositioning();
  for (size_t i = 0; i < absolute_or_fixed_items_.size(); ++i) {
    auto* item = absolute_or_fixed_items_[i];
    if (item->GetShouldDisplayNone()) continue;
    AlignAbsoluteAndFixedItem(i);
    if (web) item->UpdateAlignment();
  }
  if (!web) {
    // Preserve the platform callback order for legacy positioning.
    for (auto* item : absolute_or_fixed_items_) {
      if (!item->GetShouldDisplayNone()) item->UpdateAlignment();
    }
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
  } else {
    AlignInFlowItems();
    for (const auto& entry : absolute_items_for_static_position_) {
      AlignStaticPositionItem(entry);
    }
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

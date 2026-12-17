// Copyright 2017 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/starlight/layout/layout_object.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/include/auto_reset.h"
#include "core/renderer/starlight/layout/box_layout_algorithm.h"
#include "core/renderer/starlight/layout/compose_row_column_layout_algorithm.h"
#include "core/renderer/starlight/layout/flex_layout_algorithm.h"
#include "core/renderer/starlight/layout/grid_layout_algorithm.h"
#include "core/renderer/starlight/layout/layout_algorithm.h"
#include "core/renderer/starlight/layout/linear_layout_algorithm.h"
#include "core/renderer/starlight/layout/position_layout_utils.h"
#include "core/renderer/starlight/layout/property_resolving_utils.h"
#include "core/renderer/starlight/layout/relative_layout_algorithm.h"
#include "core/renderer/starlight/layout/staggered_grid_layout_algorithm.h"
#include "core/renderer/starlight/style/default_layout_style.h"
#include "core/renderer/starlight/style/layout_style_utils.h"
#include "core/renderer/starlight/types/layout_constraints.h"

namespace lynx {
namespace starlight {

namespace {
ComposeConstraints ComposeRangeFromCss(const LayoutObject& node,
                                       const Constraints& constraints) {
  const auto& box = *node.GetBoxInfo();
  auto axis = [&](Dimension dim) {
    const auto& value = constraints[dim];
    float minimum = std::max(0.f, box.min_size_[dim]);
    float maximum = box.max_size_[dim] == DefaultLayoutStyle::kDefaultMaxSize
                        ? ComposeConstraints::kInfinity
                        : std::max(minimum, box.max_size_[dim]);
    if (value.Mode() == SLMeasureModeDefinite) {
      minimum = maximum = std::max(0.f, value.Size());
    } else if (value.Mode() == SLMeasureModeAtMost) {
      maximum = std::max(0.f, std::min(maximum, value.Size()));
      minimum = std::min(minimum, maximum);
    }
    return std::pair<float, float>{minimum, maximum};
  };
  const auto width = axis(kHorizontal);
  const auto height = axis(kVertical);
  return {width.first, width.second, height.first, height.second};
}

inline float GetBoundLeftOffsetFromPaddingBound(const LayoutObject& target,
                                                BoundType bound_type) {
  float result = 0.f;
  switch (bound_type) {
    case BoundType::kMargin:
      result -= target.GetLayoutMarginLeft();
    case BoundType::kBorder:
      result -= target.GetLayoutBorderLeftWidth();
      break;
    case BoundType::kContent:
      result = target.GetLayoutPaddingLeft();
      break;
    case BoundType::kPadding:
    default:
      break;
  }
  return result;
}

float GetBoundTopOffsetFromPaddingBound(const LayoutObject& target,
                                        BoundType bound_type) {
  float result = 0.f;
  switch (bound_type) {
    case BoundType::kMargin:
      result -= target.GetLayoutMarginTop();
    case BoundType::kBorder:
      result -= target.GetLayoutBorderTopWidth();
      break;
    case BoundType::kContent:
      result = target.GetLayoutPaddingTop();
      break;
    case BoundType::kPadding:
    default:
      break;
  }
  return result;
}
inline float GetBoundLeftOffsetFromBorderBound(const LayoutObject& target,
                                               BoundType bound_type) {
  return GetBoundLeftOffsetFromPaddingBound(target, bound_type) +
         target.GetLayoutBorderLeftWidth();
}

inline float GetBoundTopOffsetFromBorderBound(const LayoutObject& target,
                                              BoundType bound_type) {
  return GetBoundTopOffsetFromPaddingBound(target, bound_type) +
         target.GetLayoutBorderTopWidth();
}

// Offsets use the coordinate parent's padding edge. Root-fixed boxes use
// the root's border widths but do not inherit its position.
struct CoordinateParent {
  const LayoutObject* container;
  bool use_root_origin;
};

CoordinateParent GetCoordinateParent(const LayoutObject& node) {
  if (node.GetCSSStyle() && node.IsViewportFixed() &&
      node.GetLayoutDisplay() != DisplayType::kContents) {
    return {node.GetRoot(), true};
  }
  const auto* container = node.ContainingBlockEstablisher();
  if (node.IsComposeLayout() || !container) {
    container = node.ParentLayoutObject();
  }
  return {container, false};
}

bool GeneratesLayoutBox(const LayoutObject& node) {
  if (node.GetShouldDisplayNone()) return false;

  // MarkUpdated clears the transient hidden flag. A structural ancestor can
  // still suppress the subtree even when the coordinate chain skips it.
  for (auto* current = &node; current;
       current = current->ParentLayoutObject()) {
    if (!current->GetCSSStyle()) return false;
    const auto display = current->GetLayoutDisplay();
    if (display == DisplayType::kNone ||
        (current == &node && display == DisplayType::kContents)) {
      return false;
    }
    // As in RoundToPixelGrid, legacy root-fixed boxes start a visible subtree.
    if (current->GetLayoutConfigs().IsFixedNodeWithDisplayNoneQuirksMode() &&
        GetCoordinateParent(*current).use_root_origin) {
      break;
    }
  }
  return true;
}

const LayoutObject* BoxParent(const LayoutObject& item) {
  auto* parent = item.ParentLayoutObject();
  while (parent && parent->GetLayoutDisplay() == DisplayType::kContents) {
    parent = parent->ParentLayoutObject();
  }
  return parent;
}

// A platform callback can address a structural contents child directly.
// Its new fixed descendants are still measured and placed by the root.
template <typename Visitor>
void ForEachPlatformContentsChild(LayoutObject& wrapper, Visitor visit) {
  for (auto* node = wrapper.FirstChild(); node; node = node->Next()) {
    auto* child = static_cast<LayoutObject*>(node);
    if (!child->IsNewFixed() ||
        child->GetLayoutDisplay() == DisplayType::kContents) {
      visit(child);
    }
  }
}
}  // namespace

LayoutObject::LayoutObject(const LayoutConfigs& config,
                           const starlight::LayoutComputedStyle* init_style)
    : configs_(config),
      needs_static_position_layout_(false),
      uses_positioned_fit_content_width_(false),
      has_crossing_containing_block_links_(false),
      has_fixed_descendants_(false),
      needs_fixed_static_position_(false),
      css_style_(const_cast<starlight::LayoutComputedStyle*>(init_style)) {}

const LayoutObject* LayoutObject::LayoutOffsetParent() const {
  return GetCoordinateParent(*this).container;
}

LayoutObject::~LayoutObject() {
  if (algorithm_) delete algorithm_;
}

void LayoutObject::SetContainingBlockEstablisher(LayoutObject* establisher) {
  if (containing_block_establisher_ == establisher) return;
  containing_block_establisher_ = establisher;
  if (!establisher) return;

  // Record which subtrees this link exits. Their styles can change before
  // removal, so consulting display or position at detach time is too late.
  for (auto* node = ParentLayoutObject(); node && node != establisher;
       node = node->ParentLayoutObject()) {
    node->has_crossing_containing_block_links_ = true;
  }
}

void LayoutObject::InvalidateAncestorLinks() {
  containing_block_establisher_ = nullptr;
  needs_static_position_layout_ = false;
  uses_positioned_fit_content_width_ = false;
  ClearCache();

  if (!has_crossing_containing_block_links_) return;
  // Clearing the measure cache alone is insufficient. A move can preserve
  // the local frame, but out-of-flow descendants are measured during
  // alignment and must rebuild the links invalidated below.
  is_dirty_ = true;
  has_crossing_containing_block_links_ = false;
  for (auto* node = FirstChild(); node; node = node->Next()) {
    auto* child = static_cast<LayoutObject*>(node);
    if (child->containing_block_establisher_ != this ||
        child->has_crossing_containing_block_links_) {
      child->InvalidateAncestorLinks();
    }
  }
}

void LayoutObject::SetContext(void* context) { context_ = context; }
void* LayoutObject::GetContext() const { return context_; }

void LayoutObject::SetSLMeasureFunc(SLMeasureFunc measure_func) {
  if (!measure_func) {
    measure_func_ = nullptr;
    return;
  }
  measure_func_ = measure_func;
}

SLMeasureFunc LayoutObject::GetSLMeasureFunc() const { return measure_func_; }

bool LayoutObject::SetComposeLayoutModifiers(
    std::shared_ptr<const ComposeLayoutModifiers> modifiers) {
  if (layout_modifiers_ == modifiers) return false;
  layout_modifiers_ = std::move(modifiers);
  // Modifier replacement invalidates even an ancestor awaiting layout
  // acknowledgement, which may still have usable measurement entries.
  MarkDirtyInternal(false, true);
  return true;
}

void LayoutObject::SetSLRequestLayoutFunc(
    SLRequestLayoutFunc request_layout_func) {
  request_layout_func_ = request_layout_func;
}

void LayoutObject::SetSLAlignmentFunc(SLAlignmentFunc alignment_func) {
  if (!alignment_func) {
    alignment_func_ = nullptr;
    return;
  }
  alignment_func_ = alignment_func;
}

SLAlignmentFunc LayoutObject::GetSLAlignmentFunc() const {
  return alignment_func_;
}

void LayoutObject::RemoveAlgorithm() {
  if (algorithm_) {
    if (IsComposeLayout()) {
      cache_manager_.ResetComposeCache();
      inflow_sub_tree_in_sync_with_last_measurement_ = false;
    }
    delete algorithm_;
    algorithm_ = nullptr;
  }
}

void LayoutObject::RemoveAlgorithmRecursive() {
  has_fixed_descendants_ = false;
  needs_fixed_static_position_ = false;
  RemoveAlgorithm();
  LayoutObject* child = static_cast<LayoutObject*>(FirstChild());
  while (child) {
    child->RemoveAlgorithmRecursive();
    if (IsComposeLayout()) {
      inflow_sub_tree_in_sync_with_last_measurement_ &=
          child->IsInflowSubTreeInSyncWithLastMeasurement();
    }
    child = static_cast<LayoutObject*>(child->Next());
  }
}

void LayoutObject::RoundToPixelGrid(const float container_absolute_left,
                                    const float container_absolute_top,
                                    const float container_rounded_left,
                                    const float container_rounded_top,
                                    bool ancestors_have_new_layout,
                                    bool ancestors_display_none) {
  const auto [container, use_root_origin] = GetCoordinateParent(*this);
  if (configs_.UsesWebPositioning()) {
    const auto scroll_parent = container && !use_root_origin
                                   ? container->ChildScrollClipParentId()
                                   : -1;
    // A reparent can preserve a box's pixel frame but change the entire
    // subtree's scrolling ancestry.
    ancestors_have_new_layout |= scroll_clip_parent_id_ != scroll_parent;
    scroll_clip_parent_id_ = scroll_parent;
  }
  float absolute_left =
      container_absolute_left +
      GetBoundLeftFrom(container, BoundType::kBorder, BoundType::kBorder);
  float absolute_top =
      container_absolute_top +
      GetBoundTopFrom(container, BoundType::kBorder, BoundType::kBorder);
  bool layout_changed_since_root = ancestors_have_new_layout ||
                                   (!is_layout_occurred_) ||
                                   current_node_has_new_layout_;
  const bool had_new_layout = current_node_has_new_layout_;
  current_node_has_new_layout_ = false;

  // The top / left of list item is decided by platform layout, the top / left
  // here will never be used.
  // Reset top to 0 when scroll orientation is vertical and left to 0 when
  // horizontal, to achieve unified layout result.
  if (!use_root_origin) {
    if (container && container->IsList()) {
      const LinearOrientationType scroll_orientation =
          container->GetCSSStyle()->linear_data_->linear_orientation_;
      if (scroll_orientation == LinearOrientationType::kVertical ||
          scroll_orientation == LinearOrientationType::kVerticalReverse) {
        absolute_top = 0.f;
      } else {
        absolute_left = 0.f;
      }
    }
  } else if (GetRoot() && GetRoot()->IsList()) {
    // When in a fixed new process, the parent layout object of the fixed
    // node is not the root, the position should be relative to the root.
    const LinearOrientationType scroll_orientation =
        GetRoot()->GetCSSStyle()->linear_data_->linear_orientation_;
    if (scroll_orientation == LinearOrientationType::kVertical ||
        scroll_orientation == LinearOrientationType::kVerticalReverse) {
      absolute_top = 0.f;
    } else {
      absolute_left = 0.f;
    }
  }

  float physical_pixels_per_layout_unit =
      css_style_->PhysicalPixelsPerLayoutUnit();
  float rounded_absolute_top = LayoutStyleUtils::RoundValueToPixelGrid(
      absolute_top, physical_pixels_per_layout_unit);
  float rounded_absolute_left = LayoutStyleUtils::RoundValueToPixelGrid(
      absolute_left, physical_pixels_per_layout_unit);

  const auto display = GetLayoutDisplay();
  const bool display_none =
      ancestors_display_none || display == DisplayType::kNone;
  if (display_none || display == DisplayType::kContents) {
    if (SetNewLayoutResult(LayoutResultForRendering()) ||
        !is_layout_occurred_ || had_new_layout) {
      MarkHasNewLayout();
    }
    // Boxless nodes pass through the container's coordinate system. Hidden
    // descendants still need the traversal below to clear their final results.
    absolute_left = container_absolute_left;
    absolute_top = container_absolute_top;
    rounded_absolute_left = container_rounded_left;
    rounded_absolute_top = container_rounded_top;
  } else if (layout_changed_since_root) {
    const float absolute_right = absolute_left + offset_width_;
    const float absolute_bottom = absolute_top + offset_height_;

    float rounded_absolute_right = LayoutStyleUtils::RoundValueToPixelGrid(
        absolute_right, physical_pixels_per_layout_unit);
    float rounded_absolute_bottom = LayoutStyleUtils::RoundValueToPixelGrid(
        absolute_bottom, physical_pixels_per_layout_unit);

    LayoutResultForRendering new_layout_result;
    new_layout_result.offset_.SetX(rounded_absolute_left -
                                   container_rounded_left);
    new_layout_result.offset_.SetY(rounded_absolute_top -
                                   container_rounded_top);

    float rounded_width = LayoutStyleUtils::RoundValueToPixelGrid(
                              absolute_right, physical_pixels_per_layout_unit) -
                          rounded_absolute_left;
    float rounded_height =
        LayoutStyleUtils::RoundValueToPixelGrid(
            absolute_bottom, physical_pixels_per_layout_unit) -
        rounded_absolute_top;
    new_layout_result.size_.width_ = rounded_width;
    new_layout_result.size_.height_ = rounded_height;

    new_layout_result.border_[kLeft] = LayoutStyleUtils::RoundValueToPixelGrid(
        GetLayoutBorderLeftWidth(), physical_pixels_per_layout_unit);
    new_layout_result.border_[kRight] = LayoutStyleUtils::RoundValueToPixelGrid(
        GetLayoutBorderRightWidth(), physical_pixels_per_layout_unit);
    new_layout_result.border_[kTop] = LayoutStyleUtils::RoundValueToPixelGrid(
        GetLayoutBorderTopWidth(), physical_pixels_per_layout_unit);
    new_layout_result.border_[kBottom] =
        LayoutStyleUtils::RoundValueToPixelGrid(
            GetLayoutBorderBottomWidth(), physical_pixels_per_layout_unit);

    const float content_left = LayoutStyleUtils::RoundValueToPixelGrid(
        (absolute_left + GetLayoutPaddingLeft() + GetLayoutBorderLeftWidth()),
        physical_pixels_per_layout_unit);
    const float content_top = LayoutStyleUtils::RoundValueToPixelGrid(
        (absolute_top + GetLayoutPaddingTop() + GetLayoutBorderTopWidth()),
        physical_pixels_per_layout_unit);
    const float content_right = LayoutStyleUtils::RoundValueToPixelGrid(
        (absolute_right - GetLayoutPaddingRight() -
         GetLayoutBorderRightWidth()),
        physical_pixels_per_layout_unit);
    const float content_bottom = LayoutStyleUtils::RoundValueToPixelGrid(
        (absolute_bottom - GetLayoutPaddingBottom() -
         GetLayoutBorderBottomWidth()),
        physical_pixels_per_layout_unit);

    new_layout_result.padding_[kLeft] =
        content_left - rounded_absolute_left - new_layout_result.border_[kLeft];
    new_layout_result.padding_[kTop] =
        content_top - rounded_absolute_top - new_layout_result.border_[kTop];
    new_layout_result.padding_[kRight] = rounded_absolute_right -
                                         content_right -
                                         new_layout_result.border_[kRight];
    new_layout_result.padding_[kBottom] = rounded_absolute_bottom -
                                          content_bottom -
                                          new_layout_result.border_[kBottom];

    new_layout_result.margin_[kLeft] = GetLayoutMarginLeft();
    new_layout_result.margin_[kTop] = GetLayoutMarginTop();
    new_layout_result.margin_[kRight] = GetLayoutMarginRight();
    new_layout_result.margin_[kBottom] = GetLayoutMarginBottom();

    if (IsSticky()) {
      new_layout_result.sticky_pos_[kLeft] =
          LayoutStyleUtils::RoundValueToPixelGrid(
              pos_left() + container_absolute_left,
              physical_pixels_per_layout_unit) -
          container_rounded_left;
      new_layout_result.sticky_pos_[kRight] =
          rounded_absolute_right -
          LayoutStyleUtils::RoundValueToPixelGrid(
              absolute_right - pos_right(), physical_pixels_per_layout_unit);
      new_layout_result.sticky_pos_[kTop] =
          LayoutStyleUtils::RoundValueToPixelGrid(
              pos_top() + container_absolute_top,
              physical_pixels_per_layout_unit) -
          container_rounded_top;
      new_layout_result.sticky_pos_[kBottom] =
          rounded_absolute_bottom -
          LayoutStyleUtils::RoundValueToPixelGrid(
              absolute_bottom - pos_bottom(), physical_pixels_per_layout_unit);
    }

    if (SetNewLayoutResult(new_layout_result) || !is_layout_occurred_ ||
        (need_custom_layout() && IsDirty())) {
      MarkHasNewLayout();
    }
  }

  absolute_position_.SetX(absolute_left);
  absolute_position_.SetY(absolute_top);
  rounded_absolute_position_.SetX(rounded_absolute_left);
  rounded_absolute_position_.SetY(rounded_absolute_top);

  if (is_dirty_ || layout_changed_since_root) {
    LayoutObject* child = static_cast<LayoutObject*>(FirstChild());
    while (child) {
      const auto [child_container, use_root_origin] =
          GetCoordinateParent(*child);
      if (use_root_origin) {
        const bool hidden =
            display_none &&
            !child->GetLayoutConfigs().IsFixedNodeWithDisplayNoneQuirksMode();
        child->RoundToPixelGrid(0.f, 0.f, 0.f, 0.f, true, hidden);
        child = static_cast<LayoutObject*>(child->Next());
        continue;
      }
      // Traverse the structural tree for hidden and measured descendants, but
      // use the actual containing block's coordinate system for their results.
      child->RoundToPixelGrid(child_container->absolute_position_.X(),
                              child_container->absolute_position_.Y(),
                              child_container->rounded_absolute_position_.X(),
                              child_container->rounded_absolute_position_.Y(),
                              layout_changed_since_root, display_none);
      child = static_cast<LayoutObject*>(child->Next());
    }
  }
}

bool LayoutObject::SetNewLayoutResult(LayoutResultForRendering new_result) {
  auto IsLayoutResultDiff = [](DirectionValue<float>& old_direction_values,
                               DirectionValue<float>& new_direction_values) {
    for (int i = 0; i < kDirectionCount; i++) {
      if (!base::FloatsEqual(old_direction_values[i],
                             new_direction_values[i])) {
        return true;
      }
    }

    return false;
  };
  if (!base::FloatsEqual(layout_result_.size_.width_,
                         new_result.size_.width_) ||
      !base::FloatsEqual(layout_result_.size_.height_,
                         new_result.size_.height_) ||
      !base::FloatsEqual(layout_result_.offset_.X(), new_result.offset_.X()) ||
      !base::FloatsEqual(layout_result_.offset_.Y(), new_result.offset_.Y()) ||
      IsLayoutResultDiff(layout_result_.padding_, new_result.padding_) ||
      IsLayoutResultDiff(layout_result_.border_, new_result.border_) ||
      IsLayoutResultDiff(layout_result_.margin_, new_result.margin_) ||
      IsLayoutResultDiff(layout_result_.sticky_pos_, new_result.sticky_pos_)) {
    layout_result_ = new_result;
    return true;
  }

  return false;
}

BoxInfo* LayoutObject::GetBoxInfo() { return &box_info_; }
const BoxInfo* LayoutObject::GetBoxInfo() const { return &box_info_; }

void LayoutObject::ReLayout(const SLNodeSet* fixed_node_set) {
  Constraints constraints;
  UpdateConstraintsForViewport(constraints);
  MarkDirty();
  box_info_.InitializeBoxInfo(constraints, *this, GetLayoutConfigs());
  ReLayoutWithConstraints(constraints, fixed_node_set);
}

void LayoutObject::ReLayoutWithConstraints(Constraints& constraints,
                                           const SLNodeSet* fixed_node_set) {
  MarkHasNewLayout();
  SendLayoutEvent(LayoutEventType::UpdateMeasureBegin);
  UpdateMeasure(constraints, true, fixed_node_set);
  SendLayoutEvent(LayoutEventType::UpdateMeasureEnd);
  SendLayoutEvent(LayoutEventType::UpdateAlignmentBegin);
  UpdateAlignment();
  SendLayoutEvent(LayoutEventType::UpdateAlignmentEnd);
  SendLayoutEvent(LayoutEventType::RemoveAlgorithmRecursiveBegin);
  RemoveAlgorithmRecursive();
  SendLayoutEvent(LayoutEventType::RemoveAlgorithmRecursiveEnd);
  SendLayoutEvent(LayoutEventType::RoundToPixelGridBegin);
  RoundToPixelGrid(offset_left_, offset_top_, 0.f, 0.f, false);
  SendLayoutEvent(LayoutEventType::RoundToPixelGridEnd);
}

void LayoutObject::SendLayoutEvent(LayoutEventType type,
                                   const LayoutEventData& data) {
  if (event_handler_) {
    event_handler_->OnLayoutEvent(this, type, data);
  }
}

void LayoutObject::UpdateConstraintsForViewport(Constraints& constraints) {
  // By default, measure mode is Indefinite
  SLMeasureMode width_mode = SLMeasureModeIndefinite,
                height_mode = SLMeasureModeIndefinite;
  offset_width_ = 0;
  offset_height_ = 0;

  LayoutUnit indefinite_unit;

  // if max-width/max-height is set, measure mode is AtMost
  auto max_width =
      NLengthToLayoutUnit(css_style_->GetMaxWidth(), indefinite_unit);
  auto max_height =
      NLengthToLayoutUnit(css_style_->GetMaxHeight(), indefinite_unit);
  if (max_width.IsDefinite() &&
      css_style_->GetMaxWidth() != DefaultLayoutStyle::SL_DEFAULT_MAX_WIDTH()) {
    offset_width_ = max_width.ToFloat();
    width_mode = SLMeasureModeAtMost;
  }
  if (max_height.IsDefinite() &&
      css_style_->GetMaxHeight() !=
          DefaultLayoutStyle::SL_DEFAULT_MAX_HEIGHT()) {
    offset_height_ = max_height.ToFloat();
    height_mode = SLMeasureModeAtMost;
  }

  // if width/height is set, measure mode is Definite
  auto width = NLengthToLayoutUnit(css_style_->GetWidth(), indefinite_unit);
  auto height = NLengthToLayoutUnit(css_style_->GetHeight(), indefinite_unit);
  if (width.IsDefinite()) {
    offset_width_ = width.ToFloat();
    width_mode = SLMeasureModeDefinite;
  }
  if (height.IsDefinite()) {
    offset_height_ = height.ToFloat();
    height_mode = SLMeasureModeDefinite;
  }

  // TODO(zhixuan): refactor it later....
  constraints[kHorizontal] = OneSideConstraint(offset_width_, width_mode);
  constraints[kVertical] = OneSideConstraint(offset_height_, height_mode);
}

void LayoutObject::MarkDirtyAndRequestLayout(bool force) {
  MarkDirtyInternal(true, force || IsComposeLayout());
}

void LayoutObject::MarkDirty() { MarkDirtyInternal(false, IsComposeLayout()); }

void LayoutObject::ClearCache() {
  cache_manager_.ResetCache();
  cached_can_reuse_layout_result_[kVertical].reset();
  cached_can_reuse_layout_result_[kHorizontal].reset();
  inflow_sub_tree_in_sync_with_last_measurement_ = false;
}

void LayoutObject::MarkDirtyInternal(bool request_layout, bool force) {
  if (force || !IsDirty()) {
    is_dirty_ = true;
    if (request_layout && request_layout_func_) {
      request_layout_func_(context_);
    }
    ClearCache();
    LayoutObject* parent = static_cast<LayoutObject*>(parent_);
    if (parent != nullptr && (force || !parent->IsDirty())) {
      parent->MarkDirtyInternal(request_layout, force);
    }
  }
}

void LayoutObject::MarkChildrenDirtyWithoutTriggerLayout() {
  int child_size = GetChildCount();
  for (int i = 0; i < child_size; ++i) {
    auto* child = static_cast<LayoutObject*>(Find(i));
    child->MarkDirty();
  }
}

void LayoutObject::MarkDirtyWithoutResetCache() {
  if (!IsDirty()) {
    // This function is used within layout stage.
    // dirty function should not be triggered here
    is_dirty_ = true;
    LayoutObject* parent = static_cast<LayoutObject*>(parent_);
    if (parent != nullptr && !parent->IsDirty()) {
      parent->MarkDirtyWithoutResetCache();
    }
  }
}

bool LayoutObject::IsDirty() { return is_dirty_; }

void LayoutObject::MarkUpdated() {
  current_node_has_new_layout_ = false;
  is_dirty_ = false;
  is_layout_occurred_ = true;
  current_node_should_display_none_ = false;
}

// different from MarkUpdated, this function will not reset
// current_node_has_new_layout_
void LayoutObject::MarkNotDirty() {
  is_dirty_ = false;
  is_layout_occurred_ = true;
}

void LayoutObject::MarkHasNewLayout() {
  current_node_has_new_layout_ = true;
  MarkDirtyWithoutResetCache();
}

bool LayoutObject::GetHasNewLayout() const {
  return current_node_has_new_layout_;
}

void LayoutObject::SetBorderBoundTopFromParentPaddingBound(float offset_top) {
  if (!base::FloatsEqual(offset_top_, offset_top)) {
    MarkHasNewLayout();
    offset_top_ = offset_top;
  }
}
void LayoutObject::SetBorderBoundLeftFromParentPaddingBound(float offset_left) {
  if (!base::FloatsEqual(offset_left_, offset_left)) {
    MarkHasNewLayout();
    offset_left_ = offset_left;
  }
}
void LayoutObject::SetBorderBoundWidth(float offset_width) {
  if (!base::FloatsEqual(offset_width_, offset_width)) {
    MarkHasNewLayout();
    offset_width_ = offset_width;
  }
}
void LayoutObject::SetBorderBoundHeight(float offset_height) {
  if (!base::FloatsEqual(offset_height_, offset_height)) {
    MarkHasNewLayout();
    offset_height_ = offset_height;
  }
}

void LayoutObject::SetBaseline(float offset_baseline) {
  if (!base::FloatsEqual(offset_baseline_, offset_baseline)) {
    MarkHasNewLayout();
    offset_baseline_ = offset_baseline;
  }
}

float LayoutObject::ClampExactHeight(float height) const {
  height = std::max(height, box_info_.min_size_[kVertical]);
  height = std::min(height, box_info_.max_size_[kVertical]);
  return std::max(GetPaddingAndBorderVertical(), height);
}

float LayoutObject::ClampExactWidth(float width) const {
  width = std::max(width, box_info_.min_size_[kHorizontal]);
  width = std::min(width, box_info_.max_size_[kHorizontal]);
  return std::max(GetPaddingAndBorderHorizontal(), width);
}

bool LayoutObject::FetchEarlyReturnResultForMeasure(
    const Constraints& constraints, bool is_trying, FloatSize& result) {
  // Paths supplying static positions still need their local algorithms
  // during final layout, even when their measured sizes can be reused.
  if (!is_trying && NeedsStaticPositionLayout()) {
    return false;
  }
  if (!measure_func_ && !GetChildCount()) {
    // No need to early return for trivial leaf node
    return false;
  }

  const auto cache = cache_manager_.FindAvailableCacheEntry(constraints, *this);

  if (cache.cache_) {
    // Matching cache is found

    if (!is_trying &&
        ((!IsInflowSubTreeInSyncWithLastMeasurement() && GetChildCount()) ||
         !cache.is_cache_in_sync_with_current_state)) {
      // When not trying and current subtree is not in sync with the result
      // of given constraints, the subtree have to be re-layout
      // to make sure the whole subtree is in sync
      return false;
    } else {
      result.width_ = cache.cache_->border_bound_width_;
      result.height_ = cache.cache_->border_bound_height_;
      if (!GetChildCount()) {
        inflow_sub_tree_in_sync_with_last_measurement_ =
            cache.is_cache_in_sync_with_current_state;
      } else {
        inflow_sub_tree_in_sync_with_last_measurement_ =
            cache.is_cache_in_sync_with_current_state &&
            IsInflowSubTreeInSyncWithLastMeasurement();
      }
      DCHECK(is_trying || inflow_sub_tree_in_sync_with_last_measurement_);
      return true;
    }
  }

  if (constraints[kHorizontal].Mode() == SLMeasureModeDefinite &&
      constraints[kVertical].Mode() == SLMeasureModeDefinite && is_trying) {
    result.height_ = constraints[kVertical].Size();
    result.width_ = constraints[kHorizontal].Size();
    inflow_sub_tree_in_sync_with_last_measurement_ = false;
    return true;
  }
  return false;
}

bool LayoutObject::CanReuseLayoutWithSameSizeAsGivenConstraint(
    bool is_horizontal) const {
  if (BoxInfo().IsDependentOnPercentBase(is_horizontal)) {
    return false;
  }

  if (measure_func_) {
    if (!is_horizontal || GetLayoutConfigs().IsFullQuirksMode()) {
      const auto& min_size = is_horizontal ? css_style_->GetMinWidth()
                                           : css_style_->GetMinHeight();
      const auto& max_size = is_horizontal ? css_style_->GetMaxWidth()
                                           : css_style_->GetMaxHeight();
      if (min_size != css_style_->InitialMinSize()) {
        return false;
      }
      if (max_size != DefaultLayoutStyle::SL_DEFAULT_MAX_WIDTH()) {
        return false;
      }
    }
    if (!CanReuseLayoutResultForCustomMeasureNode(is_horizontal)) {
      return false;
    }
  } else {
    // TODO(wangzhixuan.0821):review the following checks.
    const auto display = GetLayoutDisplay();
    if (display == DisplayType::kLinear || display == DisplayType::kFlex) {
      if (is_horizontal != css_style_->IsRow(configs_, attr_map())) {
        return false;
      }
    } else if (display == DisplayType::kRelative) {
      return false;
    }
  }
  constexpr std::array kHorizontalRelated = {
      &LayoutComputedStyle::GetWidth,
      &LayoutComputedStyle::GetMinWidth,
      &LayoutComputedStyle::GetMaxWidth,
      &LayoutComputedStyle::GetPaddingTop,
      &LayoutComputedStyle::GetPaddingLeft,
      &LayoutComputedStyle::GetPaddingBottom,
      &LayoutComputedStyle::GetPaddingRight,
      &LayoutComputedStyle::GetMarginTop,
      &LayoutComputedStyle::GetMarginLeft,
      &LayoutComputedStyle::GetMarginBottom,
      &LayoutComputedStyle::GetMarginRight,
  };
  constexpr std::array kVerticalRelated = {
      &LayoutComputedStyle::GetHeight,
      &LayoutComputedStyle::GetMinHeight,
      &LayoutComputedStyle::GetMaxHeight,
  };
  // TODO(wangzhixuan.0821):review the following checks.
  for (Node* node = FirstChild(); node != nullptr; node = node->Next()) {
    const auto* css = static_cast<LayoutObject*>(node)->GetCSSStyle();

    if (is_horizontal) {
      for (const auto& entry : kHorizontalRelated) {
        if ((css->*entry)().ContainsPercentage()) {
          return false;
        }
      }
    } else {
      for (const auto& entry : kVerticalRelated) {
        if ((css->*entry)().ContainsPercentage()) {
          return false;
        }
      }
    }
  }
  return true;
}

FloatSize LayoutObject::UpdateMeasureByPlatform(const Constraints& constraints,
                                                bool final_measure) {
  const auto display = GetLayoutDisplay();
  if (display == DisplayType::kNone) {
    LayoutDisplayNone();
    return FloatSize();
  }
  if (display == DisplayType::kContents) {
    HideLayoutObject();
    // A single platform measurement has one origin. Forward the constraints
    // unchanged and report the extent of the children's margin boxes there.
    FloatSize bounds;
    ForEachPlatformContentsChild(*this, [&](LayoutObject* child) {
      const auto size =
          child->UpdateMeasureByPlatform(constraints, final_measure);
      bounds.width_ = std::max(bounds.width_, size.width_);
      bounds.height_ = std::max(bounds.height_, size.height_);
      bounds.baseline_ = std::max(bounds.baseline_, size.baseline_);
    });
    return bounds;
  }
  UpdateContainingBlockForPlatform();
  // The measure callback owns its direct children's sizes, including children
  // declaring position:absolute. Return their actual margin boxes, not flow
  // placeholders, and let an ordinary child lay out its own descendants.
  Constraints item_constraints =
      property_utils::GenerateDefaultConstraints(*this, constraints);
  box_info_.InitializeBoxInfo(item_constraints, *this, GetLayoutConfigs());
  FloatSize size = UpdateMeasure(item_constraints, final_measure);
  size.width_ += GetLayoutMarginLeft() + GetLayoutMarginRight();
  size.height_ += GetLayoutMarginTop() + GetLayoutMarginBottom();
  size.baseline_ = GetOffsetFromTopMarginEdgeToBaseline();
  return size;
}

// Compose owns the bounds of its children. Resolve CSS hints once at this
// boundary; never round-trip a Compose child through OneSideConstraint.
FloatSize LayoutObject::UpdateMeasureWithComposeConstraints(
    const ComposeConstraints& constraints, bool final_measure) {
  const auto border =
      ApplyComposeLayoutModifiers(constraints, BoundType::kMargin);
  const float margin_width = GetLayoutMarginLeft() + GetLayoutMarginRight();
  const float margin_height = GetLayoutMarginTop() + GetLayoutMarginBottom();
  MeasureComposeBorderBox(border, final_measure);
  return FloatSize(GetBorderBoundWidth() + margin_width,
                   GetBorderBoundHeight() + margin_height,
                   GetOffsetFromTopMarginEdgeToBaseline());
}

ComposeConstraints LayoutObject::ApplyComposeLayoutModifiers(
    ComposeConstraints bounds, BoundType bound_type) {
  DCHECK(bound_type == BoundType::kMargin || bound_type == BoundType::kBorder);
  Constraints available;
  if (bound_type == BoundType::kMargin) {
    available = bounds.ToCssConstraints();
    // Use the available maximum as the percentage base for style resolution.
    if (std::isfinite(bounds.max_width)) {
      available[kHorizontal] = OneSideConstraint::Definite(bounds.max_width);
    }
    if (std::isfinite(bounds.max_height)) {
      available[kVertical] = OneSideConstraint::Definite(bounds.max_height);
    }
    box_info_.InitializeBoxInfo(available, *this, GetLayoutConfigs());
    bounds = bounds.Inset(GetLayoutMarginLeft() + GetLayoutMarginRight(),
                          GetLayoutMarginTop() + GetLayoutMarginBottom());
    const auto resolve_bounds = [](float& min, float& max, float css_min,
                                   float css_max) {
      const float lower = min;
      auto clamp = [lower, max](float size) {
        return std::max(lower, std::min(size, max));
      };
      min = clamp(css_min);
      if (css_max != DefaultLayoutStyle::kDefaultMaxSize) max = clamp(css_max);
      max = std::max(min, max);
    };
    resolve_bounds(bounds.min_width, bounds.max_width,
                   box_info_.min_size_[kHorizontal],
                   box_info_.max_size_[kHorizontal]);
    resolve_bounds(bounds.min_height, bounds.max_height,
                   box_info_.min_size_[kVertical],
                   box_info_.max_size_[kVertical]);
  }

  if (layout_modifiers_) {
    const auto fix_width = [&bounds](double width) {
      const float constrained = bounds.ConstrainWidth(width);
      if (std::isfinite(constrained)) {
        bounds.min_width = constrained;
        bounds.max_width = constrained;
      }
    };
    const auto fix_height = [&bounds](double height) {
      const float constrained = bounds.ConstrainHeight(height);
      if (std::isfinite(constrained)) {
        bounds.min_height = constrained;
        bounds.max_height = constrained;
      }
    };
    // Each modifier narrows the border-box range for the next modifier.
    for (const auto& modifier : *layout_modifiers_) {
      const bool width = modifier.axes & ComposeLayoutModifier::kWidth;
      const bool height = modifier.axes & ComposeLayoutModifier::kHeight;
      switch (modifier.type) {
        case ComposeLayoutModifier::Type::kSize:
          if (width) fix_width(modifier.value);
          if (height) fix_height(modifier.height);
          break;
        case ComposeLayoutModifier::Type::kFill:
          // Fill has no effect in unbounded space.
          if (width && std::isfinite(bounds.max_width)) {
            fix_width(bounds.max_width * modifier.value);
          }
          if (height && std::isfinite(bounds.max_height)) {
            fix_height(bounds.max_height * modifier.value);
          }
          break;
        case ComposeLayoutModifier::Type::kAspectRatio: {
          const double ratio = modifier.value;
          if (bounds.min_width == bounds.max_width) {
            fix_height(bounds.max_width / ratio);
          } else if (bounds.min_height == bounds.max_height) {
            fix_width(bounds.max_height * ratio);
          } else {
            const double min_width =
                std::max<double>(bounds.min_width, bounds.min_height * ratio);
            const double max_width =
                std::min<double>(bounds.max_width, bounds.max_height * ratio);
            const double resolved =
                std::isfinite(max_width) ? max_width : min_width;
            constexpr double kMaxLayoutSize = std::numeric_limits<float>::max();
            if (resolved > 0 && resolved >= min_width &&
                resolved <= kMaxLayoutSize &&
                resolved / ratio <= kMaxLayoutSize) {
              fix_width(resolved);
              fix_height(resolved / ratio);
            }
          }
          break;
        }
      }
    }
  }

  // Border-box inputs already carry their resolved style sizes.
  if (bound_type == BoundType::kBorder ||
      (bounds.min_width == bounds.max_width &&
       bounds.min_height == bounds.max_height)) {
    return bounds;
  }

  // Explicit native sizes remain valid on Compose children. Intrinsic sizes
  // keep a range for content measurement; fit-content(length) can cap it.
  const auto preferred = property_utils::ComputePreferredSize(*this, available);
  const auto resolve_size = [&](Dimension axis, const NLength& style_size,
                                float& min, float& max) {
    if (min == max) return;
    if (style_size.IsFitContent() && style_size.NumericLength().HasValue()) {
      const auto cap =
          NLengthToLayoutUnit(style_size, available[axis].ToPercentBase());
      if (cap.IsDefinite()) max = std::clamp(cap.ToFloat(), min, max);
    } else if (!style_size.IsIntrinsic() && preferred[axis].IsDefinite()) {
      min = max = std::clamp(preferred[axis].ToFloat(), min, max);
    }
  };
  resolve_size(kHorizontal, css_style_->GetWidth(), bounds.min_width,
               bounds.max_width);
  resolve_size(kVertical, css_style_->GetHeight(), bounds.min_height,
               bounds.max_height);
  return bounds;
}

void LayoutObject::MeasureComposeBorderBox(const ComposeConstraints& border,
                                           bool final_measure) {
  const float inset_width = GetPaddingAndBorderHorizontal();
  const float inset_height = GetPaddingAndBorderVertical();
  final_measure_ = final_measure;
  if (cache_manager_.CanReuseComposeMeasure(border, final_measure, *this)) {
    return;
  }
  cache_manager_.BeginComposeMeasure(border, final_measure, *this);
  base::AutoReset<DimensionValue<float>> minimum(
      &box_info_.min_size_,
      DimensionValue<float>{border.min_width, border.min_height});
  base::AutoReset<DimensionValue<float>> maximum(
      &box_info_.max_size_,
      DimensionValue<float>{
          std::isinf(border.max_width) ? DefaultLayoutStyle::kDefaultMaxSize
                                       : border.max_width,
          std::isinf(border.max_height) ? DefaultLayoutStyle::kDefaultMaxSize
                                        : border.max_height});
  const auto inner = border.Inset(inset_width, inset_height);
  if (compose_measure_func_) {
    auto range = inner;
    auto size = compose_measure_func_(context_, range, final_measure);
    // Keep unconstrained axes flexible during correction: narrowing width can
    // legitimately change a text or nested layout's height.
    for (int pass = 0; pass < 2; ++pass) {
      const float width = inner.ConstrainWidth(size.width_);
      const float height = inner.ConstrainHeight(size.height_);
      bool retry = false;
      if (width != size.width_ &&
          (range.min_width != width || range.max_width != width)) {
        range.min_width = range.max_width = width;
        retry = true;
      }
      if (height != size.height_ &&
          (range.min_height != height || range.max_height != height)) {
        range.min_height = range.max_height = height;
        retry = true;
      }
      if (!retry) break;
      size = compose_measure_func_(context_, range, final_measure);
    }
    const float width = inner.ConstrainWidth(size.width_);
    const float height = inner.ConstrainHeight(size.height_);
    SetBorderBoundWidth(border.ConstrainWidth(width + inset_width));
    SetBorderBoundHeight(border.ConstrainHeight(height + inset_height));
    SetBaseline(size.baseline_);
    inflow_sub_tree_in_sync_with_last_measurement_ = true;
    for (Node* node = FirstChild(); node; node = node->Next()) {
      inflow_sub_tree_in_sync_with_last_measurement_ &=
          static_cast<LayoutObject*>(node)
              ->IsInflowSubTreeInSyncWithLastMeasurement();
    }
  } else {
    // The shared measurement core also handles leaf and legacy measure paths.
    auto constraints = border.ToCssConstraints();
    property_utils::ApplyMinMaxToConstraints(constraints, *this);
    UpdateMeasureInternal(constraints, final_measure, nullptr, &border);
    // The measured border box must fit the Compose range even when padding
    // and border exceed the available space.
    SetBorderBoundWidth(border.ConstrainWidth(GetBorderBoundWidth()));
    SetBorderBoundHeight(border.ConstrainHeight(GetBorderBoundHeight()));
  }
  cache_manager_.InsertComposeCacheEntry(*this);
}

void LayoutObject::AlignmentByPlatform(float offset_top, float offset_left) {
  const auto display = GetLayoutDisplay();
  if (display == DisplayType::kNone) {
    return;
  }
  if (display == DisplayType::kContents) {
    ForEachPlatformContentsChild(*this, [&](LayoutObject* child) {
      child->AlignmentByPlatform(offset_top, offset_left);
    });
    return;
  }
  auto* container = UpdateContainingBlockForPlatform();
  const FloatPoint local_position(
      CalcBorderBoundOffsetFrom(container, offset_left, BoundType::kMargin,
                                BoundType::kContent, kHorizontal),
      CalcBorderBoundOffsetFrom(container, offset_top, BoundType::kMargin,
                                BoundType::kContent, kVertical));
  const auto position =
      position_utils::TranslateLayoutPositionToContainingBlock(this, container,
                                                               local_position);
  const bool managed_by_containing_block =
      IsAbsoluteLayoutManagedByContainingBlock();
  // Alignment-only callbacks may supply static positions for ordinary layout.
  // Children of a measure callback instead use both platform-provided axes,
  // regardless of their declared position or insets.
  if (!managed_by_containing_block ||
      (css_style_->GetLeft().IsAuto() && css_style_->GetRight().IsAuto())) {
    SetBorderBoundLeftFromParentPaddingBound(position.X());
  }
  if (!managed_by_containing_block ||
      (css_style_->GetTop().IsAuto() && css_style_->GetBottom().IsAuto())) {
    SetBorderBoundTopFromParentPaddingBound(position.Y());
  }
  if (!managed_by_containing_block) {
    UpdateAlignment();
  }
}

LayoutObject* LayoutObject::UpdateContainingBlockForPlatform() {
  auto* container =
      IsNewFixed()
          ? (IsViewportFixed() ? root_node_ : ContainingBlockEstablisher())
          : ParentLayoutObject();
  while (container && container->GetLayoutDisplay() == DisplayType::kContents) {
    container = container->ParentLayoutObject();
  }
  if (container && container->GetSLMeasureFunc()) {
    // This is the platform coordinate parent, not an absolute containing block.
    SetContainingBlockEstablisher(container);
  } else if (!IsAbsoluteLayoutManagedByContainingBlock()) {
    SetContainingBlockEstablisher(
        position_utils::GetContainingBlockEstablisherForAbsolute(this,
                                                                 container));
  }
  return container;
}

FloatSize LayoutObject::UpdateMeasure(const Constraints& given_constraints,
                                      bool final_measure,
                                      const SLNodeSet* fixed_node_set) {
  Constraints constraints = given_constraints;
  property_utils::ApplyMinMaxToConstraints(constraints, *this);

  // A CSS parent has already resolved the child's percentage bases.
  if (IsComposeLayout()) {
    const auto border = ApplyComposeLayoutModifiers(
        ComposeRangeFromCss(*this, constraints), BoundType::kBorder);
    MeasureComposeBorderBox(border, final_measure);
    return FloatSize(GetBorderBoundWidth(), GetBorderBoundHeight(),
                     GetBaseline());
  }

  final_measure_ = final_measure;

  // At-most width constraints on positioned boxes are fit-content. The
  // legacy path applies that floor only to static-position descendants.
  const bool positioned_fit_content_width =
      containing_block_establisher_ &&
      (configs_.UsesWebPositioning()
           ? IsFixedOrAbsolute() && css_style_->GetWidth().IsAuto()
           : css_style_->GetPosition() == PositionType::kAbsolute &&
                 position_utils::NeedsStaticPositionForAutoWidth(this) &&
                 containing_block_establisher_->IsAbsoluteDescendant(this));
  if (positioned_fit_content_width != uses_positioned_fit_content_width_) {
    ClearCache();
    uses_positioned_fit_content_width_ = positioned_fit_content_width;
  }

  FloatSize result;
  if (FetchEarlyReturnResultForMeasure(constraints, !final_measure, result)) {
    result.baseline_ = GetBaseline();
    return result;
  }

  UpdateMeasureInternal(constraints, final_measure, fixed_node_set);
  cache_manager_.InsertCacheEntry(constraints, GetBorderBoundWidth(),
                                  GetBorderBoundHeight());
  return FloatSize(GetBorderBoundWidth(), GetBorderBoundHeight(),
                   GetBaseline());
}

void LayoutObject::UpdateMeasureInternal(
    const Constraints& constraints, bool final_measure,
    const SLNodeSet* fixed_node_set,
    const ComposeConstraints* compose_constraints) {
  if (measure_func_) {
    UpdateMeasureWithMeasureFunc(constraints, final_measure);
    inflow_sub_tree_in_sync_with_last_measurement_ = true;
    for (Node* node = FirstChild(); node != nullptr; node = node->Next()) {
      const auto* child = static_cast<LayoutObject*>(node);
      if (!child->IsAbsoluteLayoutManagedByContainingBlock() &&
          !child->IsInflowSubTreeInSyncWithLastMeasurement()) {
        inflow_sub_tree_in_sync_with_last_measurement_ = false;
        break;
      }
    }

    return;
  }

  /* IF THE NODE HAS NO CHILD, WE DO NOT NEED TO CREATE THE LAYOUT ALGORITHM*/
  if (!GetChildCount()) {
    UpdateMeasureWithLeafNode(constraints);
    inflow_sub_tree_in_sync_with_last_measurement_ = true;
    return;
  }

  const auto type = !algorithm_ || IsComposeLayout() ? GetLayoutDisplay()
                                                     : DisplayType::kNone;

  // Older Compose templates express Row and Column with CSS Flex properties.
  // Use CSS child initialization and space allocation for these containers.
  // TODO: Design Compose-aware Flex layout, including constraint handling and
  // child initialization, to replace the CSS fallback.
  // Native List keeps its scroll container's CSS layout.
  const bool use_compose_algorithm =
      IsComposeLayout() && !IsList() && type != DisplayType::kFlex;
  if (!algorithm_) {
    if (type == DisplayType::kNone) return;
    if (type == DisplayType::kContents) {
      // Only box-generating nodes can own a layout algorithm.
      HideLayoutObject();
      return;
    }

    if (type == DisplayType::kFlex) {
      algorithm_ = new FlexLayoutAlgorithm(this);
    } else if (type == DisplayType::kLinear) {
      if (use_compose_algorithm) {
        algorithm_ = new ComposeRowColumnLayoutAlgorithm(this);
      } else if (attr_map_.getColumnCount().has_value()) {
        algorithm_ = new StaggeredGridLayoutAlgorithm(this);
      } else {
        algorithm_ = new LinearLayoutAlgorithm(this);
      }
    } else if (type == DisplayType::kRelative) {
      // Because of starlight standalone, we can't use FeatureCounter's instance
      // directly, and sent event to layoutcontext instead.
      SendLayoutEvent(LayoutEventType::FeatureCountOnRelativeDisplay);
      algorithm_ = new RelativeLayoutAlgorithm(this);
    } else if (type == DisplayType::kGrid) {
      SendLayoutEvent(LayoutEventType::FeatureCountOnGridDisplay);
      algorithm_ = new GridLayoutAlgorithm(this);
    } else if (type == DisplayType::kXBox) {
      algorithm_ = new BoxLayoutAlgorithm(this);
    }

    DCHECK(algorithm_);
    if (use_compose_algorithm) {
      algorithm_->InitializeWithCompose(*compose_constraints);
    } else {
      algorithm_->Initialize(constraints, fixed_node_set);
    }
  } else {
    if (use_compose_algorithm) {
      algorithm_->UpdateWithCompose(*compose_constraints);
    } else {
      algorithm_->Update(constraints);
      // TODO: Handling boxdata and flexinfo when using cache.
    }
  }
  inflow_sub_tree_in_sync_with_last_measurement_ = true;

  FloatSize size = algorithm_->SizeDetermination();
  inflow_sub_tree_in_sync_with_last_measurement_ =
      algorithm_->IsInflowSubTreeInSync();

  SetBorderBoundWidth(size.width_);
  SetBorderBoundHeight(size.height_);

  algorithm_->SetContainerBaseline();
}

void LayoutObject::UpdateMeasureWithMeasureFunc(const Constraints& constraints,
                                                bool final_measure) {
  // Adapter code will be a little bit dirty but fine. It is unavoidable
  // anyways.
  float width = 0.f, height = 0.f;
  if (!IsSLIndefiniteMode(constraints[kHorizontal].Mode())) {
    width = ClampExactWidth(constraints[kHorizontal].Size());
  }
  if (!IsSLIndefiniteMode(constraints[kVertical].Mode())) {
    height = ClampExactHeight(constraints[kVertical].Size());
  }

  SLMeasureMode width_mode = constraints[kHorizontal].Mode();
  SLMeasureMode height_mode = constraints[kVertical].Mode();

  float inner_width = std::max(GetInnerWidthFromBorderBoxWidth(width), 0.0f);
  float inner_height =
      std::max(GetInnerHeightFromBorderBoxHeight(height), 0.0f);

  // prevent width from being affected by float.
  if (base::FloatsEqual(std::ceil(inner_width), inner_width)) {
    inner_width = std::ceil(inner_width);
  }

  if (base::FloatsEqual(std::floor(inner_width), inner_width)) {
    inner_width = std::floor(inner_width);
  }

  Constraints inner_constraints;
  inner_constraints[kHorizontal] = OneSideConstraint(inner_width, width_mode);
  inner_constraints[kVertical] = OneSideConstraint(inner_height, height_mode);

  FloatSize size = measure_func_(context_, inner_constraints, final_measure);

  SetBaseline(size.baseline_);

  float physical_pixels_per_layout_unit =
      css_style_->PhysicalPixelsPerLayoutUnit();
  // To avoid unexpected line break
  if (width_mode == SLMeasureModeDefinite) {
    size.width_ = inner_width;
  } else {
    size.width_ = std::ceil(size.width_ * physical_pixels_per_layout_unit) /
                  physical_pixels_per_layout_unit;
  }
  if (height_mode == SLMeasureModeDefinite) {
    size.height_ = inner_height;
  } else {
    size.height_ = std::ceil(size.height_ * physical_pixels_per_layout_unit) /
                   physical_pixels_per_layout_unit;
  }

  float layout_width =
      ClampExactWidth(size.width_ + GetPaddingAndBorderHorizontal());
  float layout_height =
      ClampExactHeight(size.height_ + GetPaddingAndBorderVertical());
  inner_width = std::max(GetInnerWidthFromBorderBoxWidth(layout_width), 0.0f);
  inner_height =
      std::max(GetInnerHeightFromBorderBoxHeight(layout_height), 0.0f);

  // Fix like 'text-align: right' display when measure_func_ is affected by
  // min/max size
  if (!GetLayoutConfigs().IsFullQuirksMode() &&
      (base::FloatsLarger(inner_width, size.width_) ||
       base::FloatsLarger(inner_height, size.height_))) {
    inner_constraints[kHorizontal] = OneSideConstraint::Definite(inner_width);
    inner_constraints[kVertical] = OneSideConstraint::Definite(inner_height);
    measure_func_(context_, inner_constraints, final_measure);
  }

  SetBorderBoundWidth(layout_width);
  SetBorderBoundHeight(layout_height);

  /* NO LAYOUT ALGORITHM AND NO ALIGNMENT TO CALL, SO UP TO DATE HERE*/
  //  UpToDate();
}

void LayoutObject::UpdateMeasureWithLeafNode(const Constraints& constraints) {
  // A Compose node can become a leaf between measurements in the same pass.
  if (IsComposeLayout()) {
    RemoveAlgorithm();
    SetBaseline(0.f);
  }
  /*LAYOUT OBJECT WITH ZERO CHILD DOES NOT CALL FOR A LAYOUT ALGORITHM
   * IT CAN DETERMINE ITS SIZE IMMEDIATELY*/
  float width_to_set = IsSLDefiniteMode(constraints[kHorizontal].Mode())
                           ? constraints[kHorizontal].Size()
                           : 0;
  float height_to_set = IsSLDefiniteMode(constraints[kVertical].Mode())
                            ? constraints[kVertical].Size()
                            : 0;
  SetBorderBoundWidth(ClampExactWidth(width_to_set));
  SetBorderBoundHeight(ClampExactHeight(height_to_set));
}

void LayoutObject::UpdateAlignment() {
  double border_box_offset_left = GetBorderBoundLeftFromParentPaddingBound();
  double border_box_offset_top = GetBorderBoundTopFromParentPaddingBound();

  if (!measured_position_.Reset(border_box_offset_left, border_box_offset_top,
                                border_box_offset_left + offset_width_,
                                border_box_offset_top + offset_height_) &&
      !IsDirty() && !IsComposeLayout() && !NeedsStaticPositionLayout()) {
    return;
  }
  if (algorithm_ && !measure_func_ && !(IsComposeLayout() && alignment_func_)) {
    algorithm_->Alignment();
  } else if (alignment_func_) {
    alignment_func_(context_);
  }
}

bool LayoutObject::HasDisplayNoneAncestor() const {
  for (auto* ancestor = ParentLayoutObject(); ancestor;
       ancestor = ancestor->ParentLayoutObject()) {
    if (ancestor->GetLayoutDisplay() == DisplayType::kNone) {
      return true;
    }
  }
  return false;
}

bool LayoutObject::SetHasAbsoluteContainingBlockEffect(bool value) {
  if (has_absolute_containing_block_effect_ == value) {
    return false;
  }
  const bool established = EstablishesAbsoluteContainingBlock();
  const bool captured_fixed = EstablishesFixedContainingBlock();
  has_absolute_containing_block_effect_ = value;
  // A positioned box can gain or lose its fixed descendants without
  // changing its role for absolutely positioned descendants.
  return established != EstablishesAbsoluteContainingBlock() ||
         captured_fixed != EstablishesFixedContainingBlock();
}

bool LayoutObject::EstablishesAbsoluteContainingBlock() const {
  if (!EstablishesAbsoluteContainingBlockForBox()) {
    return false;
  }
  const auto display = GetLayoutDisplay();
  return display != DisplayType::kNone && display != DisplayType::kContents;
}

bool LayoutObject::ShouldCollectAbsoluteDescendants() const {
  return !configs_.IsPositioningQuirksMode() &&
         EstablishesAbsoluteContainingBlock();
}

bool LayoutObject::DelegatesAbsoluteLayoutToAncestor() const {
  return !configs_.IsPositioningQuirksMode() && ParentLayoutObject() &&
         ContainingBlockEstablisher() && !EstablishesAbsoluteContainingBlock();
}

bool LayoutObject::NeedsStaticPositionLayout() const {
  return needs_fixed_static_position_ ||
         (needs_static_position_layout_ && DelegatesAbsoluteLayoutToAncestor());
}

bool LayoutObject::IsAbsoluteLayoutManagedByContainingBlock() const {
  if (configs_.IsPositioningQuirksMode() ||
      (css_style_->GetPosition() != PositionType::kAbsolute &&
       !(configs_.UsesWebPositioning() && IsFixed())) ||
      !ContainingBlockEstablisher()) {
    return false;
  }
  const auto* parent = BoxParent(*this);
  return !parent || !parent->GetSLMeasureFunc();
}

LayoutAlgorithm* LayoutObject::StaticPositionProvider() const {
  const auto* parent = BoxParent(*this);
  return parent && !parent->GetSLAlignmentFunc() ? parent->algorithm_ : nullptr;
}

bool LayoutObject::IsAbsoluteDescendant(const LayoutObject* item) const {
  if (!ShouldCollectAbsoluteDescendants() ||
      (item->GetCSSStyle()->GetPosition() != PositionType::kAbsolute &&
       !(configs_.UsesWebPositioning() && item->IsFixed()))) {
    return false;
  }
  return BoxParent(*item) != this;
}

void LayoutObject::UpdateSize(float width, float height) {
  if (base::FloatsEqual(width, offset_width_) &&
      base::FloatsEqual(height, offset_height_))
    return;
  offset_width_ = width;
  offset_height_ = height;
  MarkHasNewLayout();
}

void LayoutObject::HideLayoutObject() {
  SetContainingBlockEstablisher(nullptr);
  SetBorderBoundTopFromParentPaddingBound(0);
  SetBorderBoundWidth(0);
  SetBorderBoundHeight(0);
  SetBorderBoundLeftFromParentPaddingBound(0);
  measured_position_.Reset(0, 0, 0, 0);
  MarkHasNewLayout();
  current_node_should_display_none_ =
      !GetLayoutConfigs().IsFixedNodeWithDisplayNoneQuirksMode();
  // When hiding layout, insert an empty cache with negative constraints
  // area, to mark the last cached measurement is not in sync with the current
  // state of the layout object.
  Constraints constraints;
  constraints[kHorizontal] = constraints[kVertical] =
      OneSideConstraint::Definite(-1.f);
  cache_manager_.InsertCacheEntry(constraints, 0.f, 0.f);
}

void LayoutObject::LayoutDisplayNone() {
  HideLayoutObject();
  for (int i = 0; i < GetChildCount(); ++i) {
    LayoutObject* child = static_cast<LayoutObject*>(Find(i));
    child->LayoutDisplayNone();
  }
}

std::vector<double> LayoutObject::GetBoxModel() {
  // Content size and four box quads.
  constexpr size_t kBoxModelSize = 2 + 4 * 8;
  if (!GeneratesLayoutBox(*this)) {
    return std::vector<double>(kBoxModelSize, 0.0);
  }
  std::vector<double> res;
  res.reserve(kBoxModelSize);
  res.push_back(offset_width_ - GetLayoutPaddingLeft() -
                GetLayoutPaddingRight() - GetLayoutBorderLeftWidth() -
                GetLayoutBorderRightWidth());
  res.push_back(offset_height_ - GetLayoutPaddingTop() -
                GetLayoutPaddingBottom() - GetLayoutBorderTopWidth() -
                GetLayoutBorderBottomWidth());

  // Preserve fractional coordinates for replay. Each offset starts at the
  // container's padding edge, so include its border once per step.
  float x = 0.f;
  float y = 0.f;
  for (const LayoutObject* node = this; node;) {
    const auto [container, use_root_origin] = GetCoordinateParent(*node);
    x += node->GetBoundLeftFrom(container, BoundType::kBorder,
                                BoundType::kBorder);
    y += node->GetBoundTopFrom(container, BoundType::kBorder,
                               BoundType::kBorder);
    if (use_root_origin) break;
    node = container;
  }

  // content
  const float left = x + GetLayoutPaddingLeft() + GetLayoutBorderLeftWidth();
  const float top = y + GetLayoutPaddingTop() + GetLayoutBorderTopWidth();
  const float right =
      x + offset_width_ - GetLayoutPaddingRight() - GetLayoutBorderRightWidth();
  const float bottom = y + offset_height_ - GetLayoutPaddingBottom() -
                       GetLayoutBorderBottomWidth();
  res.insert(res.end(), {left, top, right, top, right, bottom, left, bottom});

  // padding
  res.push_back(res[2] - GetLayoutPaddingLeft());
  res.push_back(res[3] - GetLayoutPaddingTop());
  res.push_back(res[4] + GetLayoutPaddingRight());
  res.push_back(res[5] - GetLayoutPaddingTop());
  res.push_back(res[6] + GetLayoutPaddingRight());
  res.push_back(res[7] + GetLayoutPaddingBottom());
  res.push_back(res[8] - GetLayoutPaddingLeft());
  res.push_back(res[9] + GetLayoutPaddingBottom());

  // border
  res.push_back(res[10] - GetLayoutBorderLeftWidth());
  res.push_back(res[11] - GetLayoutBorderTopWidth());
  res.push_back(res[12] + GetLayoutBorderRightWidth());
  res.push_back(res[13] - GetLayoutBorderTopWidth());
  res.push_back(res[14] + GetLayoutBorderRightWidth());
  res.push_back(res[15] + GetLayoutBorderBottomWidth());
  res.push_back(res[16] - GetLayoutBorderLeftWidth());
  res.push_back(res[17] + GetLayoutBorderBottomWidth());

  // margin
  res.push_back(res[18] - GetLayoutMarginLeft());
  res.push_back(res[19] - GetLayoutMarginTop());
  res.push_back(res[20] + GetLayoutMarginRight());
  res.push_back(res[21] - GetLayoutMarginTop());
  res.push_back(res[22] + GetLayoutMarginRight());
  res.push_back(res[23] + GetLayoutMarginBottom());
  res.push_back(res[24] - GetLayoutMarginLeft());
  res.push_back(res[25] + GetLayoutMarginBottom());

  return res;
}

float LayoutObject::GetInnerWidthFromBorderBoxWidth(float width) const {
  return width - GetPaddingAndBorderHorizontal();
}
float LayoutObject::GetInnerHeightFromBorderBoxHeight(float height) const {
  return height - GetPaddingAndBorderVertical();
}

float LayoutObject::GetOuterWidthFromBorderBoxWidth(float width) const {
  return width + GetLayoutMarginLeft() + GetLayoutMarginRight();
}

float LayoutObject::GetOuterHeightFromBorderBoxHeight(float height) const {
  return height + GetLayoutMarginTop() + GetLayoutMarginBottom();
}

float LayoutObject::GetPaddingAndBorderHorizontal() const {
  return GetLayoutPaddingLeft() + GetLayoutPaddingRight() +
         css_style_->GetBorderFinalWidthHorizontal();
}

float LayoutObject::GetPaddingAndBorderVertical() const {
  return GetLayoutPaddingTop() + GetLayoutPaddingBottom() +
         css_style_->GetBorderFinalWidthVertical();
}

float LayoutObject::GetBorderBoxWidthFromInnerWidth(float inner_width) const {
  return inner_width + GetPaddingAndBorderHorizontal();
}
float LayoutObject::GetBorderBoxHeightFromInnerHeight(
    float inner_height) const {
  return inner_height + GetPaddingAndBorderVertical();
}

void LayoutObject::Reset(LayoutObject* node) {
  // Remove all children. Need to set child's prev & next to nullptr
  while (FirstChild()) {
    RemoveChild(static_cast<ContainerNode*>(FirstChild()));
  }
  measured_position_.Reset(0, 0, 0, 0);
  SetSLMeasureFunc(nullptr);
  SetSLComposeMeasureFunc(nullptr);
  InvalidateAncestorLinks();
  SetContext(nullptr);
  SetBorderBoundWidth(node->GetBorderBoundWidth());
  SetBorderBoundHeight(node->GetBorderBoundHeight());
  SetBorderBoundLeftFromParentPaddingBound(
      node->GetBorderBoundLeftFromParentPaddingBound());
  SetBorderBoundTopFromParentPaddingBound(
      node->GetBorderBoundTopFromParentPaddingBound());

  RemoveAlgorithm();
  css_style_->Reset();
  has_absolute_containing_block_effect_ = false;
  SetComposeLayoutModifiers(nullptr);
  is_dirty_ = false;
}

bool LayoutObject::HasValidStickyPosInfo() const {
  return base::FloatsNotEqual(pos_left_, kInvalidPosValue) ||
         base::FloatsNotEqual(pos_top_, kInvalidPosValue) ||
         base::FloatsNotEqual(pos_right_, kInvalidPosValue) ||
         base::FloatsNotEqual(pos_bottom_, kInvalidPosValue);
}

float LayoutObject::GetLayoutPaddingLeft() const {
  return box_info_.padding_[kLeft];
}
float LayoutObject::GetLayoutPaddingTop() const {
  return box_info_.padding_[kTop];
}
float LayoutObject::GetLayoutPaddingRight() const {
  return box_info_.padding_[kRight];
}
float LayoutObject::GetLayoutPaddingBottom() const {
  return box_info_.padding_[kBottom];
}
float LayoutObject::GetLayoutMarginLeft() const {
  return box_info_.margin_[kLeft];
}
float LayoutObject::GetLayoutMarginTop() const {
  return box_info_.margin_[kTop];
}
float LayoutObject::GetLayoutMarginRight() const {
  return box_info_.margin_[kRight];
}
float LayoutObject::GetLayoutMarginBottom() const {
  return box_info_.margin_[kBottom];
}
float LayoutObject::GetLayoutBorderLeftWidth() const {
  return css_style_->GetBorderFinalLeftWidth();
}
float LayoutObject::GetLayoutBorderTopWidth() const {
  return css_style_->GetBorderFinalTopWidth();
}
float LayoutObject::GetLayoutBorderRightWidth() const {
  return css_style_->GetBorderFinalRightWidth();
}
float LayoutObject::GetLayoutBorderBottomWidth() const {
  return css_style_->GetBorderFinalBottomWidth();
}

float LayoutObject::GetContentBoundWidth() const {
  return GetBorderBoundWidth() - GetPaddingAndBorderHorizontal();
}
float LayoutObject::GetContentBoundHeight() const {
  return GetBorderBoundHeight() - GetPaddingAndBorderVertical();
}

float LayoutObject::GetMarginBoundWidth() const {
  return GetBorderBoundWidth() + GetLayoutMarginLeft() + GetLayoutMarginRight();
}
float LayoutObject::GetMarginBoundHeight() const {
  return GetBorderBoundHeight() + GetLayoutMarginTop() +
         GetLayoutMarginBottom();
}

float LayoutObject::GetPaddingBoundWidth() const {
  return GetBorderBoundWidth() - GetLayoutBorderLeftWidth() -
         GetLayoutBorderRightWidth();
}
float LayoutObject::GetPaddingBoundHeight() const {
  return GetBorderBoundHeight() - GetLayoutBorderTopWidth() -
         GetLayoutBorderBottomWidth();
}

float LayoutObject::GetBoundTypeWidth(BoundType type) const {
  switch (type) {
    case BoundType::kBorder:
      return GetBorderBoundWidth();
    case BoundType::kMargin:
      return GetMarginBoundWidth();
    case BoundType::kContent:
      return GetContentBoundWidth();
    case BoundType::kPadding:
      return GetPaddingBoundWidth();
  }

  return 0.f;
}

float LayoutObject::GetBoundTypeHeight(BoundType type) const {
  switch (type) {
    case BoundType::kBorder:
      return GetBorderBoundHeight();
    case BoundType::kMargin:
      return GetMarginBoundHeight();
    case BoundType::kContent:
      return GetContentBoundHeight();
    case BoundType::kPadding:
      return GetPaddingBoundHeight();
  }

  return 0.f;
}

float LayoutObject::GetOffsetFromTopMarginEdgeToBaseline() const {
  return GetLayoutMarginTop() +
         (base::IsZero(offset_baseline_)
              ? offset_height_
              : offset_baseline_ + GetLayoutBorderTopWidth() +
                    GetLayoutPaddingTop());
}

void LayoutObject::UpdatePositions(float left, float top, float right,
                                   float bottom) {
  pos_left_ = left;
  pos_top_ = top;
  pos_right_ = right;
  pos_bottom_ = bottom;
}

float LayoutObject::GetBoundLeftFrom(const LayoutObject* container,
                                     BoundType bound_type,
                                     BoundType container_bound_type) const {
  return offset_left_ + GetBoundLeftOffsetFromBorderBound(*this, bound_type) -
         (container ? GetBoundLeftOffsetFromPaddingBound(*container,
                                                         container_bound_type)
                    : 0);
}

float LayoutObject::GetBoundTopFrom(const LayoutObject* container,
                                    BoundType bound_type,
                                    BoundType container_bound_type) const {
  return offset_top_ + GetBoundTopOffsetFromBorderBound(*this, bound_type) -
         (container ? GetBoundTopOffsetFromPaddingBound(*container,
                                                        container_bound_type)
                    : 0);
}

float LayoutObject::CalcBorderBoundOffsetFrom(const LayoutObject* container,
                                              float value, BoundType bound_type,
                                              BoundType container_bound_type,
                                              Dimension dimension) const {
  if (dimension == kHorizontal) {
    return value - GetBoundLeftOffsetFromBorderBound(*this, bound_type) +
           (container ? GetBoundLeftOffsetFromPaddingBound(*container,
                                                           container_bound_type)
                      : 0);
  }
  return value - GetBoundTopOffsetFromBorderBound(*this, bound_type) +
         (container ? GetBoundTopOffsetFromPaddingBound(*container,
                                                        container_bound_type)
                    : 0);
}

void LayoutObject::SetBoundLeftFrom(const LayoutObject* container, float value,
                                    BoundType bound_type,
                                    BoundType container_bound_type) {
  SetBorderBoundLeftFromParentPaddingBound(CalcBorderBoundOffsetFrom(
      container, value, bound_type, container_bound_type, kHorizontal));
}

void LayoutObject::SetBoundTopFrom(const LayoutObject* container, float value,
                                   BoundType bound_type,
                                   BoundType container_bound_type) {
  SetBorderBoundTopFromParentPaddingBound(CalcBorderBoundOffsetFrom(
      container, value, bound_type, container_bound_type, kVertical));
}

void LayoutObject::SetBoundRightFrom(const LayoutObject* container, float value,
                                     BoundType bound_type,
                                     BoundType container_bound_type) {
  float left_offset =
      container ? (container->GetBoundTypeWidth(container_bound_type) -
                   GetBoundTypeWidth(bound_type) - value)
                : 0;
  SetBoundLeftFrom(container, left_offset, bound_type, container_bound_type);
}

void LayoutObject::SetBoundBottomFrom(const LayoutObject* container,
                                      float value, BoundType bound_type,
                                      BoundType container_bound_type) {
  float top_offset =
      container ? (container->GetBoundTypeHeight(container_bound_type) -
                   GetBoundTypeHeight(bound_type) - value)
                : 0;
  SetBoundTopFrom(container, top_offset, bound_type, container_bound_type);
}

void LayoutObject::SetCanReuseLayoutWithSameSizeAsGivenConstraintFunc(
    SLCanReuseLayoutWithSameSizeAsGivenConstraintFunc func) {
  can_reuse_layout_func_ = func;
  ClearCache();
}

bool LayoutObject::CanReuseLayoutResultForCustomMeasureNode(
    bool is_horizontal) const {
  if (!can_reuse_layout_func_) {
    return true;
  }
  Dimension dim = is_horizontal ? kHorizontal : kVertical;
  if (cached_can_reuse_layout_result_[dim].has_value()) {
    return *(cached_can_reuse_layout_result_[dim]);
  }
  cached_can_reuse_layout_result_[dim] =
      can_reuse_layout_func_(GetContext(), is_horizontal);
  return *(cached_can_reuse_layout_result_[dim]);
}
}  // namespace starlight
}  // namespace lynx

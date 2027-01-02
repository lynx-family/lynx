// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/fragment.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>

#include "base/include/closure.h"
#include "base/include/debug/lynx_assert.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/css_utils.h"
#include "core/renderer/css/transforms/transform_operations_helper.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/fragment_behavior.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "gfx/geometry/matrix44.h"
#include "gfx/public/path_impl_factory.h"
#include "gfx/public/rounded_rectangle.h"

namespace lynx {
namespace tasm {

namespace {
bool IsVisible(Element* element) {
  auto* style = element->computed_css_style();
  return style == nullptr ||
         style->GetVisibilityData() == starlight::VisibilityType::kVisible;
}
}  // namespace

// Init value for the draw node capacity.
const int32_t Fragment::kDefaultDrawNodeCapacity = 1;

Fragment::Fragment(Element* element) : BaseElementContainer(element) {}

Fragment::~Fragment() {
  ClearNeedRestacking();
  if (!element()->will_destroy()) {
    element_manager()->RemoveDirtyContext(this);
  }
}

Fragment* Fragment::fragment_parent() const {
  return static_cast<Fragment*>(parent());
}

bool Fragment::ShouldSyncLayoutOnlyToEventTarget() const {
  return element()->element_manager()->GetEnableLayoutOnlyEventThrough() &&
         element()->IsLayoutOnly();
}

bool Fragment::CreateLayerIfNeeded(const fml::RefPtr<PropBundle>& init_data) {
  if (element()->is_wrapper() || has_platform_renderer_) {
    // If the fragment has a platform renderer, it means that the fragment
    // is already layerized.
    return false;
  }

  // Layer properties and scoped clips need their own platform layer.
  // Other content callbacks can draw into the ancestor's display list.
  const bool custom_draw_requires_layer =
      custom_draw_handler_ && custom_draw_handler_->RequiresLayer();
  const bool can_flatten_without_platform_renderer =
      (!element()->is_page() &&
       !element()->is_direct_child_of_compatible_component() &&
       (element()->is_text() || element()->is_image() || element()->is_view() ||
        element()->is_component())) &&
      element()->TendToFlatten() && !custom_draw_requires_layer &&
      !element()->computed_css_style()->GetClipPath() &&
      !element()->computed_css_style()->HasMaskImage();
  if (can_flatten_without_platform_renderer &&
      !element_manager()->GetPageOptions().IsAccessibilityEnabled()) {
    // If the fragment is a view, text, image, or component, and it tends to
    // flatten, then it does not need to be layerized. The page must keep its
    // platform renderer because it is the root of the PlatformRenderer tree.
    return false;
  }

  if (element()->IsShadowNodeVirtual()) {
    // If the fragment is a virtual shadow node, then it does not need to be
    // layerized.
    return false;
  }

  if (behavior_ == nullptr) {
    // If the fragment does not have a behavior, then it does not need to be
    // layerized.
    LOGE("Fragment " << element()->GetTag().str()
                     << " does not have a behavior.");
    return false;
  }

  // TODO(zhongyr): abstract one behavior for layerize.
  Element* element_parent = element()->parent();
  PlatformRendererInitConfig init_config;
  init_config.fragment_parent_id =
      element_parent != nullptr ? element_parent->impl_id() : -1;
  init_config.is_direct_child_of_compatible_component =
      element()->is_direct_child_of_compatible_component();
  // Standard Android renderers use the page's accessibility state at layer
  // creation to filter both initial attributes and subsequent updates.
  init_config.accessibility_enabled =
      element_manager()->GetPageOptions().IsAccessibilityEnabled();
  behavior_->CreatePlatformRenderer(init_data, init_config);
  has_platform_renderer_ = true;
  InvalidateClipPath();
  if (element()->computed_css_style()->HasMaskImage()) {
    InvalidateMask();
  }
  auto* root = element_manager()->root();
  if (root != nullptr && root->fragment_impl() != nullptr) {
    root->fragment_impl()->platform_layer_count_++;
  }
  return true;
}

void Fragment::UpdatePlatformExtraBundle(PlatformExtraBundle* bundle) {
  if (!has_platform_renderer_) {
    return;
  }

  painting_context()->UpdatePlatformExtraBundle(id(), bundle);
}

void Fragment::CaptureClipPathStyleChange() {
  auto* style = element()->computed_css_style();
  if (style->HasChangedProperty(kPropertyIDClipPath) ||
      style->HasResetProperty(kPropertyIDClipPath)) {
    InvalidateClipPath();
  }
  InvalidateClipPathIfSourceScaleChanged();
}

void Fragment::InvalidateClipPathIfSourceScaleChanged() {
  auto& cache = cached_clip_path_;
  if (!cache.resolved.depends_on_source_scale) return;
  const auto* style = element()->computed_css_style();
  if (cache.source_to_layout_scale ==
      style->GetMeasureContext().layouts_unit_per_px_)
    return;
  InvalidateClipPath();
}

void Fragment::InvalidateClipPath() {
  cached_clip_path_.dirty = true;
  if (has_platform_renderer_) {
    InvalidateForSubtreeProperty();
  } else {
    InvalidateForRedraw();
  }
}

void Fragment::UpdateCachedClipPath() {
  InvalidateClipPathIfSourceScaleChanged();
  auto& cache = cached_clip_path_;
  if (!cache.dirty) return;
  auto* style = element()->computed_css_style();
  cache.source_to_layout_scale =
      style->GetMeasureContext().layouts_unit_per_px_;
  if (const auto* shape = style->GetClipPath()) {
    auto* context = painting_context()->impl()->CastToNativeCtx();
    DCHECK(context != nullptr);
    cache.resolved = ResolveClipPath(shape, layout_info_.GetBorderBoxWidth(),
                                     layout_info_.GetBorderBoxHeight(),
                                     cache.source_to_layout_scale,
                                     context->GetPathImplFactory());
  } else {
    cache.resolved = {};
  }
  // The legacy FLR pipeline retains CSS dirty bits after style handoff.
  // Consume this property after the cached Path captures its latest value.
  style->ClearDirtyBits(kPropertyIDClipPath);
  cache.dirty = false;
}

void Fragment::DrawCSSClipPath(DisplayListBuilder& builder) {
  UpdateCachedClipPath();
  const auto& clip = cached_clip_path_.resolved;
  if (clip.path) {
    builder.ClipPath(clip.path, clip.fill_rule, clip.x, clip.y);
  }
}

void Fragment::DrawClipPathProperty(DisplayListBuilder& builder) {
  auto& cache = cached_clip_path_;
  const bool force_baseline =
      HasCustomLayerProperties() || cache.restore_css_clip;
  if (!has_platform_renderer_ || (!cache.dirty && !force_baseline)) return;
  const bool had_path = static_cast<bool>(cache.resolved.path);
  UpdateCachedClipPath();
  const auto& clip = cache.resolved;
  if (had_path || clip.path || force_baseline) {
    builder.ClipPathProperty(clip.path, clip.fill_rule, clip.x, clip.y);
  }
  cache.restore_css_clip = false;
}

void Fragment::StyleChanged() {
  if (element() == nullptr) {
    return;
  }

  CaptureClipPathStyleChange();
  CaptureMaskStyleChange();

  if (placement_z_index_pending_ && IsStackingPositionFlushed() &&
      element()->is_fixed() == was_position_fixed()) {
    ApplyPlacementZIndex();
  }

  MarkNeedRestackingIfNeeded();
}

void Fragment::MarkNeedRestacking() {
  if (need_restacking_) {
    return;
  }
  need_restacking_ = true;
  if (element_manager() != nullptr) {
    element_manager()->InsertDirtyRestackingFragment(this);
  }
}

void Fragment::ClearNeedRestacking() {
  if (!need_restacking_) {
    return;
  }
  need_restacking_ = false;
  if (element() != nullptr && !element()->will_destroy() &&
      element_manager() != nullptr) {
    element_manager()->RemoveDirtyRestackingFragment(this);
  }
}

void Fragment::MarkNeedRestackingIfNeeded() {
  if (element() == nullptr) {
    return;
  }
  if (element()->is_fixed() != was_position_fixed() ||
      element()->ZIndex() != old_z_index() ||
      element()->IsStackingContextNode() != was_stacking_context()) {
    MarkNeedRestacking();
  } else {
    ClearNeedRestacking();
  }
}

bool Fragment::IsAttachedToPage() const {
  auto* node = element();
  if (node == nullptr || !node->IsAttached() || node->will_destroy()) {
    return false;
  }

  auto* manager = element_manager();
  const auto* page = manager != nullptr ? manager->root() : nullptr;
  if (page == nullptr || (node != page && node->parent() == nullptr)) {
    return false;
  }

  for (const Fragment* current = this; current != nullptr;
       current = current->fragment_parent()) {
    if (current->element() == page) {
      return true;
    }
  }
  return false;
}

void Fragment::FlushPendingRestacking() {
  need_restacking_ = false;
  ReconcileStackingState(/*handle_fixed=*/true,
                         /*use_committed_ancestors=*/false);
}

void Fragment::ApplyPlacementZIndex() {
  ReconcileStackingState(/*handle_fixed=*/false,
                         /*use_committed_ancestors=*/true);
}

Fragment::StackingPlacement Fragment::ComputeStackingPlacement(
    bool fixed, int32_t z_index) {
  if (fixed) {
    return StackingPlacement::kFixedHoisted;
  }
  return z_index != 0 ? StackingPlacement::kZHoisted
                      : StackingPlacement::kNormalFlow;
}

Fragment::StackingState Fragment::CaptureCommittedStackingState() const {
  const bool fixed = was_position_fixed();
  const int32_t z_index = old_z_index();
  return {ComputeStackingPlacement(fixed, z_index), z_index, fixed,
          was_stacking_context()};
}

Fragment::StackingState Fragment::CaptureDesiredStackingState(
    bool handle_fixed) const {
  const bool fixed =
      handle_fixed ? element()->is_fixed() : was_position_fixed();
  const int32_t z_index = element()->ZIndex();
  return {ComputeStackingPlacement(fixed, z_index), z_index, fixed,
          element()->IsStackingContextNode()};
}

Fragment* Fragment::ResolveTargetParent(StackingPlacement placement,
                                        bool use_committed_ancestors) const {
  switch (placement) {
    case StackingPlacement::kFixedHoisted:
      return element_manager()->root()->fragment_impl();
    case StackingPlacement::kZHoisted:
      // Start from the Element parent: the current element becomes a stacking
      // context as soon as z-index changes and must never select itself.
      return ResolveEnclosingStackingContextParent(use_committed_ancestors);
    case StackingPlacement::kNormalFlow:
      return element()->parent() != nullptr
                 ? element()->parent()->fragment_impl()
                 : nullptr;
  }
}

Fragment* Fragment::FindNormalFlowAnchor(Fragment* target_parent) const {
  Element* ref = element()->next_render_sibling();
  while (ref != nullptr &&
         (ref->fragment_impl() == nullptr ||
          !ref->fragment_impl()->IsReliableSibling() ||
          ref->fragment_impl()->fragment_parent() != target_parent)) {
    ref = ref->next_render_sibling();
  }
  return ref != nullptr ? ref->fragment_impl() : nullptr;
}

void Fragment::SyncLogicalParentHoistSets(const StackingState& next) {
  Fragment* fragment_from_element_parent =
      element()->parent() != nullptr ? element()->parent()->fragment_impl()
                                     : nullptr;
  if (fragment_from_element_parent != nullptr) {
    if (next.placement == StackingPlacement::kZHoisted) {
      fragment_from_element_parent->z_children_.insert(this);
    } else {
      fragment_from_element_parent->z_children_.erase(this);
    }
    if (!next.fixed) {
      fragment_from_element_parent->fixed_children_.erase(this);
    } else {
      fragment_from_element_parent->fixed_children_.insert(this);
    }
  }
  set_fragment_from_element_parent(next.placement !=
                                           StackingPlacement::kNormalFlow
                                       ? fragment_from_element_parent
                                       : nullptr);
}

bool Fragment::ReconcileSelfPlacement(const StackingState& prev,
                                      const StackingState& next,
                                      bool use_committed_ancestors) {
  Fragment* target_parent =
      ResolveTargetParent(next.placement, use_committed_ancestors);
  if (target_parent == nullptr) {
    LOGE("Fragment style change has no valid stacking parent: " << id());
    return false;
  }

  set_was_position_fixed(next.fixed);
  set_old_z_index(next.z_index);

  // Only a node returning to normal flow needs a render sibling. Hoisted
  // z/fixed nodes are appended to their stacking parent and sorted there.
  const bool returning_to_normal_flow =
      next.placement == StackingPlacement::kNormalFlow;
  Fragment* ref_fragment =
      returning_to_normal_flow ? FindNormalFlowAnchor(target_parent) : nullptr;
  if (target_parent != fragment_parent()) {
    ReparentStackingNode(target_parent, ref_fragment);
  } else {
    // Returning to normal flow within the same stacking parent (e.g. a
    // stacking-context Element parent) must restore normal-flow sibling order
    // before sorting runs, because Group 1 preserves vector order.
    if (returning_to_normal_flow && fragment_parent() != nullptr) {
      fragment_parent()->RemoveChild(this);
      target_parent->AddChildBefore(this, ref_fragment);
    }
    // A z-index/fixed value can change its sort group without changing its
    // stacking parent.
    if (prev.z_index != next.z_index) {
      target_parent->MarkDirtyState(kNeedSortZChild);
    }
    if (prev.fixed != next.fixed) {
      target_parent->MarkDirtyState(kNeedSortFixedChild);
    }
  }

  SyncLogicalParentHoistSets(next);
  return true;
}

Fragment* Fragment::ReconcileStackingDescendants(bool current_stacking_context,
                                                 bool use_committed_ancestors) {
  set_was_stacking_context(current_stacking_context);
  Fragment* descendants_target =
      current_stacking_context
          ? this
          : ResolveEnclosingStackingContextParent(use_committed_ancestors);
  MoveDirectStackingChildren(descendants_target, this);
  return descendants_target;
}

void Fragment::MarkDrawingOffsetsDirtyIfNeeded(Fragment* previous_parent,
                                               const StackingState& prev,
                                               const StackingState& next,
                                               Fragment* descendants_target) {
  // Defer legacy coordinate refreshes to dirty stacking context flush so
  // multiple sibling updates share one walk. Other style updates and
  // z-index-only sorting do not mark a refresh.
  if (fragment_parent() != nullptr &&
      (previous_parent != fragment_parent() || prev.fixed != next.fixed ||
       prev.is_stacking_context != next.is_stacking_context)) {
    fragment_parent()->MarkDirtyState(kNeedRefreshDrawingOffsets);
  }
  if (descendants_target != nullptr &&
      descendants_target != fragment_parent()) {
    descendants_target->MarkDirtyState(kNeedRefreshDrawingOffsets);
  }
}

void Fragment::ReconcileStackingState(bool handle_fixed,
                                      bool use_committed_ancestors) {
  if (!IsAttachedToPage()) {
    return;
  }

  auto* previous_parent = fragment_parent();
  const StackingState prev = CaptureCommittedStackingState();
  const StackingState next = CaptureDesiredStackingState(handle_fixed);

  if (prev.fixed != next.fixed || prev.z_index != next.z_index) {
    if (!ReconcileSelfPlacement(prev, next, use_committed_ancestors)) {
      return;
    }
  }

  placement_z_index_pending_ = false;

  Fragment* descendants_target = nullptr;
  if (prev.is_stacking_context != next.is_stacking_context) {
    descendants_target = ReconcileStackingDescendants(next.is_stacking_context,
                                                      use_committed_ancestors);
  }

  MarkDrawingOffsetsDirtyIfNeeded(previous_parent, prev, next,
                                  descendants_target);
}

void Fragment::UpdateZIndexList() {
  const bool need_sort = NeedSortZChild() || NeedSortFixedChild();
  const bool need_refresh_offsets = NeedRefreshDrawingOffsets();
  if (!need_sort && !need_refresh_offsets) {
    return;
  }

  if (need_sort) {
    // Sorts the children based on their stacking context.
    // The sorting order is as follows:
    // 1. Nodes with a negative z-index, sorted by z-index.
    // 2. Nodes with a z-index of 0 that are not fixed, maintaining their
    //    relative order.
    // 3. Nodes with a z-index of 0 that are fixed, sorted by
    //    CompareElementOrder.
    // 4. Nodes with a positive z-index, sorted by z-index.
    // If the order of children changes after sorting, NeedRedraw is marked.
    auto get_group = [](const Fragment* fragment) {
      int z_index = fragment->old_z_index();
      if (z_index < 0) {
        return 0;  // Group 0: negative z-index
      }
      if (z_index > 0) {
        return 3;  // Group 3: positive z-index
      }
      // z-index is 0
      if (fragment->was_position_fixed()) {
        return 2;  // Group 2: fixed
      }
      return 1;  // Group 1: not fixed
    };

    auto comparator = [&](const Fragment* a, const Fragment* b) {
      int group_a = get_group(a);
      int group_b = get_group(b);

      if (group_a != group_b) {
        return group_a < group_b;
      }

      // Same group, sort within the group
      switch (group_a) {
        case 0:  // negative z-index
        case 3:  // positive z-index
          if (a->old_z_index() != b->old_z_index()) {
            return a->old_z_index() < b->old_z_index();
          }
          return BaseElementContainer::CompareElementOrder(a->element(),
                                                           b->element()) < 0;
        case 2:  // fixed, z-index 0
          return BaseElementContainer::CompareElementOrder(a->element(),
                                                           b->element()) < 0;
        case 1:  // not fixed, z-index 0
        default:
          return false;
      }
    };

    std::stable_sort(children_.begin(), children_.end(), comparator);
    InvalidateForRedraw();

    ResetDirtyState(kNeedSortZChild);
    ResetDirtyState(kNeedSortFixedChild);
  }

  RefreshDrawingOffsetsRecursively();
  ResetDirtyState(kNeedRefreshDrawingOffsets);
}

void Fragment::CreatePaintingNode(
    bool is_flatten, const fml::RefPtr<PropBundle>& painting_data) {
  set_old_z_index(element()->ZIndex());
  set_was_stacking_context(element()->IsStackingContextNode());
  set_was_position_fixed(element()->is_fixed());
  InvalidateForRedraw();
  element()->SetupFragmentBehavior(this);
  CreateLayerIfNeeded(painting_data);
}

void Fragment::UpdatePaintingNode(
    bool tend_to_flatten, const fml::RefPtr<PropBundle>& painting_data) {
  if (behavior_) {
    behavior_->OnAttributeUpdate(painting_data);
  }
  if (has_platform_renderer_) {
    painting_context()->UpdatePaintingNode(id(), tend_to_flatten,
                                           painting_data);
  }
  if (CreateLayerIfNeeded(painting_data)) {
    if (parent()) {
      parent()->InvalidateForRedraw();
    }
    InvalidateForRedraw();
  }
  MarkNodeReadyIfNeeded();
}

void Fragment::OnNodeReady() {
  if (!ShouldSyncNativePlatformRenderer()) {
    pending_node_ready_ = false;
    return;
  }
  pending_node_ready_ = false;
  painting_context()->OnNodeReady(id());
}

void Fragment::InvalidateLayerPropertiesIfSizeChanged(
    const LayoutResultForRendering& layout_result_for_rendering) {
  if (!HasCustomLayerProperties()) {
    return;
  }

  const auto& old_size = layout_info_.layout_result.size_;
  const auto& new_size = layout_result_for_rendering.size_;
  if (old_size.width_ != new_size.width_ ||
      old_size.height_ != new_size.height_) {
    // Layer hooks receive the actual size and may use it for their matrix.
    InvalidateForSubtreeProperty();
  }
}

void Fragment::UpdateLayout(
    LayoutResultForRendering layout_result_for_rendering) {
  if ((cached_clip_path_.resolved.depends_on_width &&
       layout_info_.GetBorderBoxWidth() !=
           layout_result_for_rendering.size_.width_) ||
      (cached_clip_path_.resolved.depends_on_height &&
       layout_info_.GetBorderBoxHeight() !=
           layout_result_for_rendering.size_.height_)) {
    cached_clip_path_.dirty = true;
  }
  InvalidateClipPathIfSourceScaleChanged();
  if (element()->computed_css_style()->HasMaskImage() || mask_state_.has_mask) {
    mask_state_.dirty = true;
  }
  InvalidateLayerPropertiesIfSizeChanged(layout_result_for_rendering);
  InvalidateForRedraw();
  layout_info_.layout_result = std::move(layout_result_for_rendering);
  UpdateBorderRadiusAccordingToLayoutInfo();
  MarkNodeReadyIfNeeded();
}

void Fragment::SetBehavior(std::unique_ptr<FragmentBehavior> behavior) {
  behavior_ = std::move(behavior);
}

bool Fragment::ShouldSyncNativePlatformRenderer() const {
  return element() != nullptr && has_platform_renderer_ &&
         behavior_ != nullptr &&
         (element()->is_page() ||
          behavior_->GetType() == PlatformRendererType::kExtended ||
          // The list applies contentSize and contentOffset in NodeReady.
          behavior_->GetType() == PlatformRendererType::kList ||
          behavior_->GetType() == PlatformRendererType::kListItem ||
          element()->is_direct_child_of_compatible_component());
}

void Fragment::OnElementDestroying() {
  if (behavior_) {
    behavior_->OnElementDestroying();
  }
}

int32_t Fragment::DefineBorderBox(DisplayListBuilder& display_list_builder) {
  return box_recorder_.GetIndexOfBoxModel(BoxModelType::kBoxModelTypeBorder,
                                          LayoutResult(), display_list_builder);
}

int32_t Fragment::DefinePaddingBox(DisplayListBuilder& display_list_builder) {
  return box_recorder_.GetIndexOfBoxModel(BoxModelType::kBoxModelTypePadding,
                                          LayoutResult(), display_list_builder);
}

int32_t Fragment::DefineContentBox(DisplayListBuilder& display_list_builder) {
  return box_recorder_.GetIndexOfBoxModel(BoxModelType::kBoxModelTypeContent,
                                          LayoutResult(), display_list_builder);
}

void Fragment::SetTextBundle(intptr_t bundle) {
  if (behavior_ == nullptr) {
    LOGE("Fragment::SetTextBundle failed since behavior_ is null.");
    return;
  }
  behavior_->SetTextBundle(bundle);
}

void Fragment::DrawBorder(DisplayListBuilder& display_list_builder) {
  if (!element()->computed_css_style()->HasBorder()) {
    return;
  }

  const auto& border = element()
                           ->computed_css_style()
                           ->GetLayoutComputedStyle()
                           ->surround_data_.border_data_;
  display_list_builder.Border(DefineBorderBox(display_list_builder),
                              DefinePaddingBox(display_list_builder), *border);
}

namespace {

// Background size keyword constants (matching BackgroundSizeType enum)
constexpr int BACKGROUND_SIZE_AUTO =
    -1 * static_cast<int>(starlight::BackgroundSizeType::kAuto);  // -32
constexpr int BACKGROUND_SIZE_COVER =
    -1 * static_cast<int>(starlight::BackgroundSizeType::kCover);  // -33
constexpr int BACKGROUND_SIZE_CONTAIN =
    -1 * static_cast<int>(starlight::BackgroundSizeType::kContain);  // -34

// Calculate background size dimensions and the deferred sizing mode.
BackgroundSizeMode CalculateBackgroundSize(
    const starlight::BackgroundData::BackgroundImageData& image_data,
    size_t image_index, float origin_width, float origin_height,
    float& out_width, float& out_height) {
  // Default to auto (use origin box dimensions for gradients)
  out_width = origin_width;
  out_height = origin_height;

  if (image_data.size.empty()) {
    return BackgroundSizeMode::kAutoBoth;
  }

  // Get size values for this image (cycle if needed)
  size_t size_index = (image_index * 2) % image_data.size.size();
  const starlight::NLength& size_x = image_data.size[size_index];
  const starlight::NLength& size_y =
      image_data.size[(size_index + 1) % image_data.size.size()];

  // Handle keywords: cover, contain, auto
  // These are encoded as NLength with specific raw values (negated
  // BackgroundSizeType)
  bool is_cover =
      !size_x.IsPercent() && size_x.GetRawValue() == BACKGROUND_SIZE_COVER;
  bool is_contain =
      !size_x.IsPercent() && size_x.GetRawValue() == BACKGROUND_SIZE_CONTAIN;

  if (is_cover || is_contain) {
    // For gradients, cover just fills the origin box
    out_width = origin_width;
    out_height = origin_height;
    return is_cover ? BackgroundSizeMode::kCover : BackgroundSizeMode::kContain;
  }

  const bool auto_width =
      !size_x.IsPercent() && size_x.GetRawValue() == BACKGROUND_SIZE_AUTO;
  const bool auto_height =
      !size_y.IsPercent() && size_y.GetRawValue() == BACKGROUND_SIZE_AUTO;

  // Handle auto for width
  if (auto_width) {
    // auto - use origin width for gradients
    out_width = origin_width;
  } else {
    out_width = size_x.IsPercent() ? size_x.GetRawValue() * origin_width / 100
                                   : size_x.GetRawValue();
  }

  // Handle auto for height
  if (auto_height) {
    // auto - use origin height for gradients
    out_height = origin_height;
  } else {
    out_height = size_y.IsPercent() ? size_y.GetRawValue() * origin_height / 100
                                    : size_y.GetRawValue();
  }

  if (auto_width) {
    return auto_height ? BackgroundSizeMode::kAutoBoth
                       : BackgroundSizeMode::kAutoWidth;
  }
  return auto_height ? BackgroundSizeMode::kAutoHeight
                     : BackgroundSizeMode::kResolved;
}

// Calculate background position offsets
void CalculateBackgroundPosition(
    const starlight::BackgroundData::BackgroundImageData& image_data,
    size_t image_index, float origin_width, float origin_height,
    float image_width, float image_height, float& out_offset_x,
    float& out_offset_y) {
  // Default to top-left (0, 0)
  out_offset_x = 0;
  out_offset_y = 0;

  if (image_data.position.empty()) {
    return;
  }

  // Get position values for this image (cycle if needed)
  size_t pos_index = (image_index * 2) % image_data.position.size();
  const starlight::NLength& pos_x = image_data.position[pos_index];
  const starlight::NLength& pos_y =
      image_data.position[(pos_index + 1) % image_data.position.size()];

  float delta_width = origin_width - image_width;
  float delta_height = origin_height - image_height;

  // Handle position keywords encoded as percentages
  // Left/Top = 0%, Center = 50%, Right/Bottom = 100%
  if (!pos_x.IsPercent()) {
    out_offset_x = pos_x.GetRawValue();
  } else {
    out_offset_x = pos_x.GetRawValue() * delta_width / 100;
  }

  if (!pos_y.IsPercent()) {
    out_offset_y = pos_y.GetRawValue();
  } else {
    out_offset_y = pos_y.GetRawValue() * delta_height / 100;
  }
}

float ResolveLinearGradientAngle(float angle,
                                 starlight::LinearGradientDirection direction,
                                 float tiling_width, float tiling_height) {
  constexpr float kPi = 3.14159265358979323846f;
  switch (direction) {
    case starlight::LinearGradientDirection::kTop:
      return 0.f;
    case starlight::LinearGradientDirection::kNone:
    case starlight::LinearGradientDirection::kBottom:
      return 180.f;
    case starlight::LinearGradientDirection::kLeft:
      return 270.f;
    case starlight::LinearGradientDirection::kRight:
      return 90.f;
    case starlight::LinearGradientDirection::kTopRight:
    case starlight::LinearGradientDirection::kTopLeft:
    case starlight::LinearGradientDirection::kBottomRight:
    case starlight::LinearGradientDirection::kBottomLeft: {
      // A corner keyword uses the gradient-box diagonal perpendicular to the
      // gradient line, so its angle depends on the tiling box's aspect ratio.
      const float corner_angle =
          std::atan2(tiling_height, tiling_width) * 180.f / kPi;
      switch (direction) {
        case starlight::LinearGradientDirection::kTopRight:
          return corner_angle;
        case starlight::LinearGradientDirection::kTopLeft:
          return 360.f - corner_angle;
        case starlight::LinearGradientDirection::kBottomRight:
          return 180.f - corner_angle;
        case starlight::LinearGradientDirection::kBottomLeft:
          return 180.f + corner_angle;
        default:
          break;
      }
      break;
    }
    case starlight::LinearGradientDirection::kAngle:
      return angle;
  }
  return angle;
}

float ResolveRadialGradientPosition(int32_t type, float value, float size) {
  switch (type) {
    case static_cast<int32_t>(starlight::BackgroundPositionType::kCenter):
      return size * 0.5f;
    case static_cast<int32_t>(starlight::BackgroundPositionType::kRight):
    case static_cast<int32_t>(starlight::BackgroundPositionType::kBottom):
      return size;
    case static_cast<int32_t>(starlight::BackgroundPositionType::kLeft):
    case static_cast<int32_t>(starlight::BackgroundPositionType::kTop):
      return 0.f;
    case static_cast<int32_t>(CSSValuePattern::PERCENT):
      return size * value / 100.f;
    default:
      return value;
  }
}

bool ResolveGradientLength(const lepus::Value& pattern,
                           const lepus::Value& value, float size,
                           starlight::ComputedCSSStyle* style, float& result) {
  if (!pattern.IsNumber() || style == nullptr) {
    return false;
  }
  const auto resolved = starlight::CSSStyleUtils::ToLength(
      CSSValue(value, static_cast<CSSValuePattern>(pattern.Number())),
      style->GetMeasureContext(), style->GetCSSParserConfigs());
  if (!resolved.second) {
    return false;
  }
  const auto length = starlight::NLengthToLayoutUnit(
      resolved.first, starlight::LayoutUnit(size));
  if (!length.IsDefinite()) {
    return false;
  }
  result = length.ToFloat();
  return true;
}

// BackgroundOrMaskImageToLepus converts CSS center lengths into platform
// lengths when exporting native properties. Resolve either representation
// against the authored tile, not the element's border box.
bool ResolveConicCenter(const lepus::Value& value, const lepus::Value& unit,
                        bool converted, float extent,
                        starlight::ComputedCSSStyle* style, float& result) {
  if (!converted) {
    return ResolveGradientLength(unit, value, extent, style, result);
  }
  if (!unit.IsNumber()) return false;
  switch (static_cast<starlight::PlatformLengthUnit>(unit.Number())) {
    case starlight::PlatformLengthUnit::NUMBER:
    case starlight::PlatformLengthUnit::PERCENTAGE:
      if (!value.IsNumber()) return false;
      result = value.Number();
      if (unit.Number() ==
          static_cast<int>(starlight::PlatformLengthUnit::PERCENTAGE))
        result *= extent;
      return true;
    case starlight::PlatformLengthUnit::CALC: {
      if (!value.IsArray()) return false;
      const auto terms = value.Array();
      // AddLengthToArray emits [fraction, PERCENTAGE, fixed, NUMBER].
      if (terms->size() != 4 || !terms->get(0).IsNumber() ||
          !terms->get(2).IsNumber())
        return false;
      result = terms->get(0).Number() * extent + terms->get(2).Number();
      return true;
    }
    default:
      return false;
  }
}

constexpr CSSPropertyID kMaskProperties[] = {
    kPropertyIDMaskImage,    kPropertyIDMaskPosition, kPropertyIDMaskSize,
    kPropertyIDMaskRepeat,   kPropertyIDMaskOrigin,   kPropertyIDMaskClip,
    kPropertyIDMaskComposite};

}  // namespace

fml::RefPtr<PaintImage> Fragment::GetOrCreateLayerImage(
    LayerImageResource& resource, const base::String& url, float image_width,
    float image_height) {
  if (resource.image && resource.url == url) {
    return resource.image;
  }

  if (image_width <= 0.f || image_height <= 0.f) {
    resource = LayerImageResource{};
    return nullptr;
  }

  auto* platform_impl = painting_context()->impl();
  if (!platform_impl) {
    resource = LayerImageResource{};
    return nullptr;
  }

  auto* native_context = platform_impl->CastToNativeCtx();
  if (!native_context) {
    resource = LayerImageResource{};
    return nullptr;
  }

  // TODO: Apply the page's redirection default to background
  // images and honor the host element's explicit skip-redirection override.
  ImagePaintInfo paint_info;
  paint_info.is_background = true;
  auto image = native_context->CreateImage(id(), url, paint_info, image_width,
                                           image_height, 0, true);
  if (!image) {
    resource = LayerImageResource{};
    return nullptr;
  }

  resource.url = url;
  resource.image = image;
  return resource.image;
}

void Fragment::CaptureMaskStyleChange() {
  auto* style = element()->computed_css_style();
  for (const auto prop : kMaskProperties) {
    if (style->HasChangedProperty(prop) || style->HasResetProperty(prop)) {
      InvalidateMask();
      return;
    }
  }
}

void Fragment::InvalidateMask() {
  mask_state_.dirty = true;
  if (has_platform_renderer_) {
    InvalidateForSubtreeProperty();
  }
}

int32_t Fragment::DefineImageClipBox(DisplayListBuilder& builder,
                                     const starlight::BackgroundData& data,
                                     size_t layer_index,
                                     BoxModelRecorder& box_recorder) {
  BoxModelType box_type = BoxModelType::kBoxModelTypeBorder;
  if (data.image_data && !data.image_data->clip.empty()) {
    const auto& clip = data.image_data->clip;
    switch (clip[layer_index % clip.size()]) {
      case starlight::BackgroundClipType::kPaddingBox:
        box_type = BoxModelType::kBoxModelTypePadding;
        break;
      case starlight::BackgroundClipType::kContentBox:
        box_type = BoxModelType::kBoxModelTypeContent;
        break;
      default:
        break;
    }
  }
  return box_recorder.GetIndexOfBoxModel(box_type, LayoutResult(), builder);
}

void Fragment::DrawBackground(DisplayListBuilder& builder) {
  const auto& data = element()->computed_css_style()->GetBackgroundData();
  if (!data) {
    background_image_resources_.clear();
    return;
  }
  // The color uses the bottom layer's clip, including an implicit none.
  const size_t count = data->image_data ? data->image_data->image_count : 0;
  builder.Fill(
      data->color,
      DefineImageClipBox(builder, *data, count ? count - 1 : 0, box_recorder_));
  DrawImageLayers(builder, *data, background_image_resources_, box_recorder_,
                  ImageLayerTarget::kBackground);
}

void Fragment::DrawMaskProperty(DisplayListBuilder& builder) {
  if (!has_platform_renderer_ || !mask_state_.dirty) {
    return;
  }
  auto* style = element()->computed_css_style();
  const bool had_mask = mask_state_.has_mask;
  const bool has_mask = style->HasMaskImage();
  if (has_mask) {
    UpdateBorderRadiusAccordingToLayoutInfo();
    DisplayListBuilder mask_builder;
    BoxModelRecorder mask_box_recorder;
    DrawImageLayers(mask_builder, *style->GetMaskData(), *mask_image_resources_,
                    mask_box_recorder, ImageLayerTarget::kMask);
    builder.MaskProperty(mask_builder.Build());
    mask_state_.has_mask = true;
  } else {
    mask_image_resources_.reset();
    if (had_mask) {
      builder.MaskProperty(nullptr);
    }
    mask_state_.has_mask = false;
  }
  for (const auto prop : kMaskProperties) {
    style->ClearDirtyBits(prop);
  }
  mask_state_.dirty = false;
}

void Fragment::DrawImageLayers(DisplayListBuilder& display_list_builder,
                               const starlight::BackgroundData& data,
                               base::Vector<LayerImageResource>& resources,
                               BoxModelRecorder& box_recorder,
                               ImageLayerTarget target) {
  const bool is_mask = target == ImageLayerTarget::kMask;
  const auto& image_data = data.image_data;
  if (!image_data || !image_data->image.IsArray()) {
    resources.clear();
    return;
  }

  struct MaskLayerScope {
    DisplayListBuilder* builder;
    ~MaskLayerScope() {
      if (builder) {
        builder->EndMaskLayer();
      }
    }
  };

  auto array = image_data->image.Array();
  resources.resize(image_data->image_count);
  // Paint back to front. Each layer has a numeric type followed by its
  // string or array payload, except none, which occupies only a type slot.
  size_t cursor = array->size();
  for (size_t remaining = resources.size(); remaining && cursor; --remaining) {
    const size_t i_image = remaining - 1;
    const size_t end = cursor;
    --cursor;
    if (!array->get(cursor).IsNumber() && cursor > 0) {
      --cursor;
    }
    const auto& composites = image_data->composite;
    const bool is_bottom_layer = (i_image == resources.size() - 1);
    const auto composite = (is_mask && !is_bottom_layer && !composites.empty())
                               ? static_cast<MaskComposite>(
                                     composites[i_image % composites.size()])
                               : MaskComposite::kAdd;
    if (is_mask) {
      display_list_builder.BeginMaskLayer(composite);
    }
    MaskLayerScope mask_scope{is_mask ? &display_list_builder : nullptr};
    auto& resource = resources[i_image];
    if (end - cursor != 2 || !array->get(cursor).IsNumber()) {
      resource = {};
      continue;
    }
    const auto type = static_cast<starlight::BackgroundImageType>(
        array->get(cursor).Number());
    const auto& source = array->get(cursor + 1);
    if (type != starlight::BackgroundImageType::kUrl) {
      resource = {};
    }
    auto origin_type = is_mask ? starlight::BackgroundOriginType::kBorderBox
                               : starlight::BackgroundOriginType::kPaddingBox;

    if (!image_data->origin.empty()) {
      size_t i_origin = i_image % image_data->origin.size();
      origin_type = image_data->origin[i_origin];
    }

    // Get origin box dimensions
    float origin_x, origin_y, origin_width, origin_height;

    switch (origin_type) {
      case starlight::BackgroundOriginType::kBorderBox:
        origin_x = layout_info_.GetBorderBoxX();
        origin_y = layout_info_.GetBorderBoxY();
        origin_width = layout_info_.GetBorderBoxWidth();
        origin_height = layout_info_.GetBorderBoxHeight();
        break;
      case starlight::BackgroundOriginType::kContentBox:
        origin_x = layout_info_.GetContentBoxX();
        origin_y = layout_info_.GetContentBoxY();
        origin_width = layout_info_.GetContentBoxWidth();
        origin_height = layout_info_.GetContentBoxHeight();
        break;
      default:
        origin_x = layout_info_.GetPaddingBoxX();
        origin_y = layout_info_.GetPaddingBoxY();
        origin_width = layout_info_.GetPaddingBoxWidth();
        origin_height = layout_info_.GetPaddingBoxHeight();
        break;
    }

    starlight::BackgroundRepeatType repeat_x =
        starlight::BackgroundRepeatType::kRepeat;
    starlight::BackgroundRepeatType repeat_y =
        starlight::BackgroundRepeatType::kRepeat;

    if (!image_data->repeat.empty()) {
      size_t i_repeat = i_image % (image_data->repeat.size() / 2);
      repeat_x = image_data->repeat[2 * i_repeat];
      repeat_y = image_data->repeat[2 * i_repeat + 1];
    }

    // Calculate tiling box based on size and position
    float tiling_width, tiling_height;
    const auto size_mode =
        CalculateBackgroundSize(*image_data, i_image, origin_width,
                                origin_height, tiling_width, tiling_height);

    float offset_x = .0f, offset_y = .0f;
    CalculateBackgroundPosition(*image_data, i_image, origin_width,
                                origin_height, tiling_width, tiling_height,
                                offset_x, offset_y);

    // Create tiling box rectangle
    RoundedRectangle tiling_rect;
    tiling_rect.SetX(origin_x + offset_x);
    tiling_rect.SetY(origin_y + offset_y);
    tiling_rect.SetWidth(std::max(0.f, tiling_width));
    tiling_rect.SetHeight(std::max(0.f, tiling_height));

    // Record tiling box and get its index
    int32_t tiling_index = -1;
    display_list_builder.RecordBoxModel(tiling_rect, tiling_index);

    switch (type) {
      case starlight::BackgroundImageType::kUrl: {
        if (!source.IsString()) {
          resource = {};
          break;
        }
        auto image = GetOrCreateLayerImage(resource, source.String(),
                                           tiling_rect.GetWidth(),
                                           tiling_rect.GetHeight());
        if (!image) {
          break;
        }
        // URL images acquire their intrinsic size asynchronously on the
        // platform. Keep the fallback box and defer auto axes, cover/contain,
        // and percentage-position adjustment to the image consumer.
        float position_x = 0.f;
        float position_y = 0.f;
        if (!image_data->position.empty()) {
          const size_t pos_index = (i_image * 2) % image_data->position.size();
          const auto& pos_x = image_data->position[pos_index];
          const auto& pos_y =
              image_data
                  ->position[(pos_index + 1) % image_data->position.size()];
          position_x = pos_x.IsPercent() ? pos_x.GetRawValue() / 100.f : 0.f;
          position_y = pos_y.IsPercent() ? pos_y.GetRawValue() / 100.f : 0.f;
        }
        display_list_builder.BackgroundImage(
            std::move(image), tiling_index,
            DefineImageClipBox(display_list_builder, data, i_image,
                               box_recorder),
            static_cast<int32_t>(repeat_x), static_cast<int32_t>(repeat_y),
            size_mode, position_x, position_y);
        break;
      }
      case starlight::BackgroundImageType::kLinearGradient: {
        if (!source.IsArray()) break;
        auto gradient_arr = source.Array();
        if (gradient_arr->size() < 3 || !gradient_arr->get(0).IsNumber() ||
            !gradient_arr->get(1).IsArray() ||
            !gradient_arr->get(2).IsArray()) {
          break;
        }
        // gradient_arr: [angle, colors, stops, side_or_corner]
        float angle = static_cast<float>(gradient_arr->get(0).Number());
        if (gradient_arr->size() > 3) {
          const auto direction =
              static_cast<starlight::LinearGradientDirection>(
                  gradient_arr->get(3).Number());
          angle = ResolveLinearGradientAngle(angle, direction,
                                             tiling_rect.GetWidth(),
                                             tiling_rect.GetHeight());
        }
        auto colors_arr = gradient_arr->get(1).Array();
        auto stops_arr = gradient_arr->get(2).Array();

        base::Vector<uint32_t> colors;
        colors.reserve(colors_arr->size());
        for (size_t j = 0; j < colors_arr->size(); ++j) {
          colors.push_back(static_cast<uint32_t>(colors_arr->get(j).UInt32()));
        }

        base::Vector<float> stops;
        stops.reserve(stops_arr->size());
        for (size_t j = 0; j < stops_arr->size(); ++j) {
          stops.push_back(static_cast<float>(stops_arr->get(j).Number()) /
                          100.0f);
        }

        display_list_builder.LinearGradient(
            angle, colors, stops, tiling_index,
            DefineImageClipBox(display_list_builder, data, i_image,
                               box_recorder),
            static_cast<int32_t>(repeat_x), static_cast<int32_t>(repeat_y));
        break;
      }
      case starlight::BackgroundImageType::kConicGradient: {
        if (!source.IsArray()) break;
        const auto gradient = source.Array();
        if (gradient->size() != 4 || !gradient->get(0).IsNumber() ||
            !gradient->get(1).IsArray() || !gradient->get(2).IsArray() ||
            !gradient->get(3).IsArray())
          break;
        const auto center = gradient->get(1).Array();
        float x, y;
        if (center->size() != 4 ||
            !ResolveConicCenter(center->get(0), center->get(1),
                                image_data->clone_image, tiling_width,
                                element()->computed_css_style(), x) ||
            !ResolveConicCenter(center->get(2), center->get(3),
                                image_data->clone_image, tiling_height,
                                element()->computed_css_style(), y))
          break;
        const auto color_array = gradient->get(2).Array();
        const auto stop_array = gradient->get(3).Array();
        if (color_array->size() < 2 ||
            (stop_array->size() != 0 &&
             stop_array->size() != color_array->size()))
          break;
        base::Vector<uint32_t> colors;
        base::Vector<float> stops;
        for (size_t j = 0; j < color_array->size(); ++j)
          colors.push_back(color_array->get(j).UInt32());
        for (size_t j = 0; j < stop_array->size(); ++j)
          stops.push_back(stop_array->get(j).Number() / 100.f);
        display_list_builder.ConicGradient(
            x, y, gradient->get(0).Number(), colors, stops, tiling_index,
            DefineImageClipBox(display_list_builder, data, i_image,
                               box_recorder),
            static_cast<int32_t>(repeat_x), static_cast<int32_t>(repeat_y));
        break;
      }
      case starlight::BackgroundImageType::kRadialGradient: {
        if (!source.IsArray()) {
          break;
        }
        auto gradient_arr = source.Array();
        if (gradient_arr->size() < 3 || !gradient_arr->get(0).IsArray() ||
            !gradient_arr->get(1).IsArray() ||
            !gradient_arr->get(2).IsArray()) {
          break;
        }
        auto shape_arr = gradient_arr->get(0).Array();
        if (shape_arr->size() < 6) {
          break;
        }

        const auto shape = static_cast<starlight::RadialGradientShapeType>(
            shape_arr->get(0).Number());
        const auto shape_size = static_cast<starlight::RadialGradientSizeType>(
            shape_arr->get(1).Number());
        const float center_x = ResolveRadialGradientPosition(
            static_cast<int32_t>(shape_arr->get(2).Number()),
            static_cast<float>(shape_arr->get(3).Number()), tiling_width);
        const float center_y = ResolveRadialGradientPosition(
            static_cast<int32_t>(shape_arr->get(4).Number()),
            static_cast<float>(shape_arr->get(5).Number()), tiling_height);

        std::pair<float, float> radius;
        if (shape_size == starlight::RadialGradientSizeType::kLength) {
          if (shape_arr->size() < 10) {
            break;
          }
          auto* style = element()->computed_css_style();
          if (!ResolveGradientLength(shape_arr->get(6), shape_arr->get(7),
                                     tiling_width, style, radius.first) ||
              !ResolveGradientLength(shape_arr->get(8), shape_arr->get(9),
                                     tiling_height, style, radius.second)) {
            break;
          }
        } else {
          radius =
              GetRadialGradientRadius(shape, shape_size, center_x, center_y,
                                      tiling_width, tiling_height);
        }

        auto colors_arr = gradient_arr->get(1).Array();
        base::Vector<uint32_t> colors;
        colors.reserve(colors_arr->size());
        for (size_t j = 0; j < colors_arr->size(); ++j) {
          colors.push_back(static_cast<uint32_t>(colors_arr->get(j).UInt32()));
        }
        auto stops_arr = gradient_arr->get(2).Array();
        base::Vector<float> stops;
        stops.reserve(stops_arr->size());
        for (size_t j = 0; j < stops_arr->size(); ++j) {
          stops.push_back(static_cast<float>(stops_arr->get(j).Number()) /
                          100.f);
        }
        display_list_builder.RadialGradient(
            center_x, center_y, radius.first, radius.second, colors, stops,
            tiling_index,
            DefineImageClipBox(display_list_builder, data, i_image,
                               box_recorder),
            static_cast<int32_t>(repeat_x), static_cast<int32_t>(repeat_y));
        break;
      }
      default:
        break;
    }
  }
}

// W3C CSS Backgrounds and Borders Module Level 3
// https://drafts.csswg.org/css-backgrounds/#shadow-shape
// Computes the outset-adjusted border radius dimension:
//   radius + spread * (1 - (1 - ratio)^3 * (1 - coverage^3))
// This reduces the effect of spread on corner shape when border-radius is
// small, ensuring continuity between round and sharp corners.
//
// When border-radius < spread (ratio<1), the term (1 - ratio)^3 interpolates
// between full spread adjustment (ratio=0) and no adjustment (ratio=1).
// When the corner occupies a small fraction of the element (coverage<1),
// the term (1 - coverage^3) reduces the spread effect proportionally.
// When ratio >= 1 (radius exceeds spread) or coverage > 1, the result is
// simply radius + spread (full adjustment).
float ComputeOutsetAdjustedRadius(float radius, float spread, float coverage) {
  if (spread == 0.f) {
    return radius;
  }
  if (spread < 0.f) {
    return std::max(radius + spread, 0.f);
  }
  if (radius > spread || coverage > 1.f) {
    return radius + spread;
  }
  float ratio = radius / spread;
  float one_minus_ratio = 1.f - ratio;
  float coverage_cubed = coverage * coverage * coverage;
  float one_minus_coverage_cubed = 1.f - coverage_cubed;
  return radius +
         spread * (1.f - one_minus_ratio * one_minus_ratio * one_minus_ratio *
                             one_minus_coverage_cubed);
}

namespace {

// Computes shadow radii per W3C CSS spec:
// - Inset: radii decrease by spread (floored at zero)
// - Outset: radii increase by spread, with adjusted-radius formula when
//   border-radius < spread to preserve corner sharpness.
RoundedRectangle ComputeShadowBox(const RoundedRectangle& base_box,
                                  float spread, float offset_x, float offset_y,
                                  bool is_inset) {
  RoundedRectangle shadow_box;
  const auto& rect = base_box.GetRect();

  float left, top, right, bottom;
  if (is_inset) {
    // Inset: contract inward by spread
    left = rect.X() + offset_x + spread;
    top = rect.Y() + offset_y + spread;
    right = rect.X() + rect.Width() + offset_x - spread;
    bottom = rect.Y() + rect.Height() + offset_y - spread;
  } else {
    // Outset: expand outward by spread
    left = rect.X() + offset_x - spread;
    top = rect.Y() + offset_y - spread;
    right = rect.X() + rect.Width() + offset_x + spread;
    bottom = rect.Y() + rect.Height() + offset_y + spread;
  }

  shadow_box.SetX(left);
  shadow_box.SetY(top);
  shadow_box.SetWidth(std::max(right - left, 0.f));
  shadow_box.SetHeight(std::max(bottom - top, 0.f));

  if (!base_box.HasRadius()) {
    return shadow_box;
  }

  float width = rect.Width();
  float height = rect.Height();

  // Per W3C CSS spec: inset shadows shrink with positive spread and grow with
  // negative spread; the latter uses the same outset-adjusted formula.
  auto apply_spread_radius = [&](float rx, float ry) {
    if (is_inset && spread > 0.f) {
      return std::make_pair(std::max(rx - spread, 0.f),
                            std::max(ry - spread, 0.f));
    }
    float outset_spread = (is_inset && spread < 0.f) ? -spread : spread;
    if (width <= 0.f || height <= 0.f) {
      return std::make_pair(std::max(rx + outset_spread, 0.f),
                            std::max(ry + outset_spread, 0.f));
    }
    float coverage = 2.f * std::min(rx / width, ry / height);
    if (!std::isfinite(coverage)) {
      coverage = 2.f;  // force fast-path in ComputeOutsetAdjustedRadius
    }
    float adjusted_x = ComputeOutsetAdjustedRadius(rx, outset_spread, coverage);
    float adjusted_y = ComputeOutsetAdjustedRadius(ry, outset_spread, coverage);
    return std::make_pair(adjusted_x, adjusted_y);
  };

  auto [tl_x, tl_y] = apply_spread_radius(base_box.GetRadiusXTopLeft(),
                                          base_box.GetRadiusYTopLeft());
  shadow_box.SetRadiusXTopLeft(tl_x);
  shadow_box.SetRadiusYTopLeft(tl_y);

  auto [tr_x, tr_y] = apply_spread_radius(base_box.GetRadiusXTopRight(),
                                          base_box.GetRadiusYTopRight());
  shadow_box.SetRadiusXTopRight(tr_x);
  shadow_box.SetRadiusYTopRight(tr_y);

  auto [br_x, br_y] = apply_spread_radius(base_box.GetRadiusXBottomRight(),
                                          base_box.GetRadiusYBottomRight());
  shadow_box.SetRadiusXBottomRight(br_x);
  shadow_box.SetRadiusYBottomRight(br_y);

  auto [bl_x, bl_y] = apply_spread_radius(base_box.GetRadiusXBottomLeft(),
                                          base_box.GetRadiusYBottomLeft());
  shadow_box.SetRadiusXBottomLeft(bl_x);
  shadow_box.SetRadiusYBottomLeft(bl_y);

  return shadow_box;
}

}  // namespace

void Fragment::DrawBoxShadow(DisplayListBuilder& display_list_builder) {
  const auto& box_shadow_data =
      element()->computed_css_style()->GetBoxShadowData();
  if (!box_shadow_data.has_value()) {
    return;
  }

  // CSS box-shadow list is specified front-to-back: the first shadow is on
  // top. To achieve this with painter's algorithm, draw the shadows in reverse
  // order so the first declared shadow is emitted last.
  for (auto it = box_shadow_data->rbegin(); it != box_shadow_data->rend();
       ++it) {
    const auto& shadow = *it;
    bool is_inset = shadow.option == starlight::ShadowOption::kInset;
    DisplayListBuilder::BoxShadowClipMode clip_mode =
        is_inset ? DisplayListBuilder::BoxShadowClipMode::kInset
                 : DisplayListBuilder::BoxShadowClipMode::kOutset;

    // Per W3C spec:
    // - Outset shadows use border-box as base shape
    // - Inset shadows use padding-box as base shape
    RoundedRectangle base_box;
    int32_t clip_box_index;
    if (is_inset) {
      base_box = layout_info_.GeneratePaddingRectangle();
      clip_box_index = DefinePaddingBox(display_list_builder);
    } else {
      base_box = layout_info_.GenerateBorderRectangle();
      clip_box_index = DefineBorderBox(display_list_builder);
    }

    // Compute shadow geometry (rect + radii) per W3C CSS spec
    RoundedRectangle shadow_box = ComputeShadowBox(
        base_box, shadow.spread, shadow.h_offset, shadow.v_offset, is_inset);

    // A collapsed inset hole still casts a shadow over the entire padding box.
    // Preserve the operation so platform renderers can handle this case.

    // Record shadow box to display list
    int32_t shadow_box_index = -1;
    display_list_builder.RecordBoxModel(shadow_box, shadow_box_index);

    // Emit BoxShadow operation with pre-computed shadow box
    display_list_builder.BoxShadow(shadow_box_index, clip_box_index,
                                   shadow.color, shadow.blur, clip_mode);
  }
}

void Fragment::DrawTransform(DisplayListBuilder& display_list_builder) {
  if (!element()->computed_css_style()->TransformChanged() &&
      !HasCustomLayerProperties()) {
    return;
  }

  gfx::Matrix44 final_matrix;
  if (!element()->computed_css_style()->HasTransform()) {
    display_list_builder.Transform(final_matrix);
    // Transform is reset to identity matrix.
    return;
  }

  gfx::TransformOperations transform_ops =
      transforms::ConvertToGfxTransformOperations(
          *element()->computed_css_style()->GetTransformData(),
          layout_info_.layout_result.size_.width_,
          layout_info_.layout_result.size_.height_);
  gfx::Matrix44 matrix =
      transform_ops.ApplyRemaining(0, layout_info_.layout_result.size_.width_,
                                   layout_info_.layout_result.size_.height_);

  float origin_x = 0.5f * layout_info_.layout_result.size_.width_;
  float origin_y = 0.5f * layout_info_.layout_result.size_.height_;
  if (element()->computed_css_style()->HasTransformOrigin()) {
    const auto& origin_data =
        *element()->computed_css_style()->GetTransformOriginData();
    origin_x =
        starlight::NLengthToLayoutUnit(
            origin_data.x,
            starlight::LayoutUnit(layout_info_.layout_result.size_.width_))
            .ToFloat();
    origin_y =
        starlight::NLengthToLayoutUnit(
            origin_data.y,
            starlight::LayoutUnit(layout_info_.layout_result.size_.height_))
            .ToFloat();
  }

  final_matrix.preTranslate(origin_x, origin_y, 0.0f);
  final_matrix.preConcat(matrix);
  final_matrix.preTranslate(-origin_x, -origin_y, 0.0f);
  display_list_builder.Transform(final_matrix);
}

void Fragment::SetListItemAnimationOpacity(float factor) {
  if (list_item_animation_opacity_ == factor) {
    return;
  }
  list_item_animation_opacity_ = factor;
  list_item_animation_opacity_changed_ = true;
  InvalidateForSubtreeProperty();
}

void Fragment::DrawOpacity(DisplayListBuilder& display_list_builder) {
  const auto* style = element()->computed_css_style();
  if (!style->OpacityChanged() && !list_item_animation_opacity_changed_ &&
      !HasCustomLayerProperties()) {
    return;
  }

  display_list_builder.Opacity(style->GetOpacity() *
                               list_item_animation_opacity_);
  list_item_animation_opacity_changed_ = false;
}

void Fragment::DrawFilter(DisplayListBuilder& display_list_builder) {
  auto* style = element()->computed_css_style();
  if (!style->FilterChanged() && !HasCustomLayerProperties()) {
    return;
  }

  const auto& filter = style->GetFilterData();
  display_list_builder.Filter(filter ? *filter : starlight::FilterData());
}

void Fragment::DrawClip(DisplayListBuilder& display_list_builder) {
  if (element()->IsOverlay()) {
    // Overlay keeps a zero-sized layout box while its content is measured
    // against the screen, so clipping by the overlay box hides the content.
    return;
  }

  // If the element is overflowed, do not need draw clip.
  if (element()->computed_css_style()->IsOverflowXY()) {
    return;
  }

  // Text and custom foreground drawing need content clipping even without
  // children.
  if (children_.empty() && !element()->is_text() &&
      !(custom_draw_handler_ && custom_draw_handler_->HasDrawForeground())) {
    return;
  }

  RoundedRectangle rect;
  auto border_left_width =
      layout_info_.layout_result.border_[starlight::Direction::kLeft];
  auto border_top_width =
      layout_info_.layout_result.border_[starlight::Direction::kTop];
  auto border_right_width =
      layout_info_.layout_result.border_[starlight::Direction::kRight];
  auto border_bottom_width =
      layout_info_.layout_result.border_[starlight::Direction::kBottom];

  rect.SetX(border_left_width);
  rect.SetY(border_top_width);
  rect.SetWidth(std::max(layout_info_.layout_result.size_.width_ -
                             border_left_width - border_right_width,
                         0.f));
  rect.SetHeight(std::max(layout_info_.layout_result.size_.height_ -
                              border_top_width - border_bottom_width,
                          0.f));

  // If `overflow: hidden` is set, choose clip path or clip rect based on
  // border radius. Use clip path when a border radius exists; otherwise
  // use clip rect. If the element overflows on X or Y, clip a rect using
  // bounds and border.
  if (element()->computed_css_style()->IsOverflowHidden() &&
      element()->computed_css_style()->HasBorderRadius()) {
    // Reuse the normalized outer radii with border widths subtracted, as in
    // background and border painting.
    rect = layout_info_.GeneratePaddingRectangle();
  } else if (element()->computed_css_style()->IsOverflowX()) {
    // x -= screen width
    // width += 2 * screen width
    rect.SetX(rect.GetX() -
              element_manager()->GetLynxEnvConfig().ScreenWidth());
    rect.SetWidth(rect.GetWidth() +
                  2 * element_manager()->GetLynxEnvConfig().ScreenWidth());
  } else if (element()->computed_css_style()->IsOverflowY()) {
    // y -= screen height
    // height += 2 * screen height
    rect.SetY(rect.GetY() -
              element_manager()->GetLynxEnvConfig().ScreenHeight());
    rect.SetHeight(rect.GetHeight() +
                   2 * element_manager()->GetLynxEnvConfig().ScreenHeight());
  }

  display_list_builder.ClipRect(rect);
}

// A non-null fragment_parent() indicates that the fragment has been added to
// the fragment tree. A null fragment_from_element_parent() suggests that the
// fragment is neither fixed nor has a z-index other than 0. Together, these
// conditions imply that the fragment is a reliable sibling.
bool Fragment::IsReliableSibling() const {
  return fragment_parent() != nullptr &&
         fragment_from_element_parent() == nullptr;
}

namespace {

bool IsValidExposurePropValue(PlatformEventPropName name,
                              const lepus::Value& value) {
  if (name == PlatformEventPropName::kExposureId) {
    return value.IsString() || value.IsNumber();
  }
  if (name == PlatformEventPropName::kExposureScene) {
    return value.IsString();
  }
  return false;
}

}  // namespace

void Fragment::SetEventProp(PlatformEventPropName name,
                            const lepus::Value& value) {
  if (name == PlatformEventPropName::kUnknown) {
    return;
  }
  auto it = event_props_.find(name);
  if (!IsValidExposurePropValue(name, value) && it != event_props_.end() &&
      it->second.IsEqual(value)) {
    return;
  }
  event_props_.insert_or_assign(name, value);
  event_bundle_dirty_ = true;
  element_manager()->SetNeedsRepaint();
}

void Fragment::ClearEventProps() {
  if (event_props_.empty()) {
    return;
  }
  event_props_.clear();
  event_bundle_dirty_ = true;
  element_manager()->SetNeedsRepaint();
}

void Fragment::AddEventName(PlatformEventName name) {
  if (name == PlatformEventName::kUnknown) {
    return;
  }
  for (const auto& item : event_names_) {
    if (item == name) {
      return;
    }
  }
  event_names_.push_back(name);
  event_bundle_dirty_ = true;
  element_manager()->SetNeedsRepaint();
}

void Fragment::ClearEventNames() {
  if (event_names_.empty()) {
    return;
  }
  event_names_.clear();
  event_bundle_dirty_ = true;
  element_manager()->SetNeedsRepaint();
}

void Fragment::MarkHasExposureEventIfNeeded() const {
  auto* manager = element_manager();
  if (manager->NeedReconstructEventTargetTreeForExposure()) {
    return;
  }
  bool need_mark = false;
  for (const auto& name : event_names_) {
    if (name == PlatformEventName::kUIAppear ||
        name == PlatformEventName::kUIDisappear) {
      need_mark = true;
      break;
    }
  }
  if (!need_mark) {
    for (const auto& it : event_props_) {
      const auto prop_name = it.first;
      const auto& prop_value = it.second;
      if (prop_name == PlatformEventPropName::kExposureId) {
        if (prop_value.IsString() && !prop_value.StdString().empty()) {
          need_mark = true;
          break;
        }
        continue;
      }
    }
  }
  if (need_mark) {
    manager->MarkNeedReconstructEventTargetTreeForExposure();
  }
}

void Fragment::SetCustomDrawHandler(fml::RefPtr<CustomDrawHandler> handler) {
  const bool had_layer_hook = HasCustomLayerProperties();
  custom_draw_handler_ = std::move(handler);
  if (HasCustomLayerProperties()) {
    // Evaluate the new hook even when no CSS property changed. Element Flush
    // schedules content redraw separately through its usual safe path.
    InvalidateForSubtreeProperty();
  } else if (had_layer_hook) {
    // The removed hook may have left properties on the retained renderer.
    ResetLayerProperties();
  }
}

void Fragment::ResetLayerProperties() {
  // Reuse CSS dirty tracking so the next property update replaces the removed
  // hook's retained output with the current CSS/default values.
  auto* style = element()->computed_css_style();
  style->MarkChanged(kPropertyIDTransform);
  style->MarkChanged(kPropertyIDOpacity);
  style->MarkChanged(kPropertyIDFilter);
  cached_clip_path_.restore_css_clip = true;
  InvalidateForSubtreeProperty();
}

void Fragment::InvokeCustomDraw(DisplayListBuilder& builder,
                                CustomDrawHandler::Phase phase) {
  auto* handler = custom_draw_handler_.get();
  if (!handler || !handler->HasPhase(phase)) {
    return;
  }
  if (handler->MayReenter()) {
    const fml::RefPtr<CustomDrawHandler> keep_alive = custom_draw_handler_;
    keep_alive->Draw(*this, builder, phase);
  } else {
    handler->Draw(*this, builder, phase);
  }
}

void Fragment::DrawBehind(DisplayListBuilder& builder) {
  InvokeCustomDraw(builder, CustomDrawHandler::Phase::kBehind);
}

bool Fragment::PrepareCustomOutsetShadow(const RoundedRectangle& shape,
                                         float offset_x, float offset_y,
                                         float spread,
                                         RoundedRectangle* output) {
  // Match ComputeShadowBox's float arithmetic order, including intermediates.
  const float x = shape.GetX(), y = shape.GetY();
  const float w = shape.GetWidth(), h = shape.GetHeight();
  const float values[] = {x + offset_x,
                          y + offset_y,
                          x + w,
                          y + h,
                          x + w + offset_x,
                          y + h + offset_y,
                          x + offset_x - spread,
                          y + offset_y - spread,
                          x + w + offset_x + spread,
                          y + h + offset_y + spread};
  for (float value : values)
    if (!std::isfinite(value)) return false;
  const float radii[] = {
      shape.GetRadiusXTopLeft(),     shape.GetRadiusYTopLeft(),
      shape.GetRadiusXTopRight(),    shape.GetRadiusYTopRight(),
      shape.GetRadiusXBottomRight(), shape.GetRadiusYBottomRight(),
      shape.GetRadiusXBottomLeft(),  shape.GetRadiusYBottomLeft()};
  for (float radius : radii)
    if (!std::isfinite(radius + spread)) return false;
  // Check the divisions and doubled minimum ComputeShadowBox actually executes.
  // Its CSS fallback can hide overflow; custom batch preparation must reject
  // it.
  if (shape.HasRadius() && w > 0.f && h > 0.f) {
    for (size_t i = 0; i < 8; i += 2) {
      const float horizontal = radii[i] / w;
      const float vertical = radii[i + 1] / h;
      const float minimum = std::min(horizontal, vertical);
      const float coverage = 2.f * minimum;
      if (!std::isfinite(horizontal) || !std::isfinite(vertical) ||
          !std::isfinite(minimum) || !std::isfinite(coverage))
        return false;
    }
  }
  if (!std::isfinite(values[8] - values[6]) ||
      !std::isfinite(values[9] - values[7]))
    return false;
  auto shadow = ComputeShadowBox(shape, spread, offset_x, offset_y, false);
  const float derived[] = {shadow.GetX(),
                           shadow.GetY(),
                           shadow.GetWidth(),
                           shadow.GetHeight(),
                           shadow.GetRadiusXTopLeft(),
                           shadow.GetRadiusYTopLeft(),
                           shadow.GetRadiusXTopRight(),
                           shadow.GetRadiusYTopRight(),
                           shadow.GetRadiusXBottomRight(),
                           shadow.GetRadiusYBottomRight(),
                           shadow.GetRadiusXBottomLeft(),
                           shadow.GetRadiusYBottomLeft()};
  for (float value : derived)
    if (!std::isfinite(value)) return false;
  *output = std::move(shadow);
  return true;
}

void Fragment::DrawForeground(DisplayListBuilder& builder) {
  InvokeCustomDraw(builder, CustomDrawHandler::Phase::kForeground);
}

void Fragment::DrawLayerProperties(DisplayListBuilder& builder) {
  // Ordinary elements publish only changed CSS properties. An active hook
  // needs a complete baseline before its overrides. Hook removal explicitly
  // resets properties through the same CSS dirty tracking.
  element()->BeginCustomLayerTransformUpdate();
  DrawTransform(builder);
  DrawOpacity(builder);
  DrawFilter(builder);
  DrawClipPathProperty(builder);
  DrawMaskProperty(builder);
  InvokeCustomDraw(builder, CustomDrawHandler::Phase::kLayerProperties);
  element()->EndCustomLayerTransformUpdate();
}

void Fragment::OnDraw(DisplayListBuilder& display_list_builder) {
  SyncEventBundle();
  MarkHasExposureEventIfNeeded();

  if (!IsVisible(element())) {
    ResetDirtyState(kNeedRedraw);
    ResetFlattenedDescendantRedrawState();
    return;
  }

  // Only a fragment backed by a platform layer can skip full draw when its
  // contents haven't changed and only update subtree properties (transform,
  // opacity, filter, clip-path) instead. Fragments without a platform renderer
  // have no display list of their own and must always contribute to the parent
  // layer's display list via DrawFull.
  InvalidateClipPathIfSourceScaleChanged();
  if (NeedRedraw() || !has_platform_renderer_) {
    DrawFull(display_list_builder);
  } else {
    DispatchUpdateDisplayList();
  }

  if (NeedUpdateSubtreeProperty() ||
      (has_platform_renderer_ &&
       (cached_clip_path_.dirty || mask_state_.dirty))) {
    DrawLayerProperties(display_list_builder);
  }

  ClearPaintDirtyState();
}

void Fragment::DrawFull(DisplayListBuilder& display_list_builder) {
  if (element()->IsShadowNodeVirtual()) {
    // No contents to be rendered for virtual shadow nodes.
    // Their event targets are synthesized from text ranges, so make sure the
    // bundles for the whole virtual subtree are still available.
    for (auto* child : children_) {
      child->SyncEventBundlesRecursively();
    }
    return;
  }

  if (element()->display_none()) {
    return;
  }

  if (element()->is_wrapper()) {
    DrawChildren(display_list_builder);
    return;
  }

  // Radius-only style changes can redraw without a layout update. Refresh the
  // shared geometry before recording backgrounds, borders, and content clips.
  UpdateBorderRadiusAccordingToLayoutInfo();
  box_recorder_.Reset();
  custom_outset_shadow_drawn_ = false;
  const auto* computed_style = element()->computed_css_style();
  display_list_builder.Begin(
      id(),
      behavior_ == nullptr ? PlatformRendererType::kUnknown
                           : behavior_->GetType(),
      drawing_offset_[0], drawing_offset_[1],
      layout_info_.layout_result.size_.width_,
      layout_info_.layout_result.size_.height_, computed_style->IsOverflowX(),
      computed_style->IsOverflowY(), ShouldSyncLayoutOnlyToEventTarget());

  if (!has_platform_renderer_) {
    DrawCSSClipPath(display_list_builder);
  }
  DrawBehind(display_list_builder);
  DrawBackground(display_list_builder);
  DrawBoxShadow(display_list_builder);
  DrawBorder(display_list_builder);
  DrawClip(display_list_builder);
  if (behavior_) {
    behavior_->OnDraw(display_list_builder);
  }
  DrawChildren(display_list_builder);
  DrawForeground(display_list_builder);
  display_list_builder.End();
}

void Fragment::SyncEventBundle() {
  if (!event_bundle_dirty_) {
    return;
  }
  auto* context = painting_context()->impl()->CastToNativeCtx();
  if (context == nullptr) {
    return;
  }
  context->UpdatePlatformEventBundle(
      id(), PlatformEventBundle(event_props_, event_names_));
  event_bundle_dirty_ = false;
}

void Fragment::SyncEventBundlesRecursively() {
  SyncEventBundle();
  for (auto* child : children_) {
    child->SyncEventBundlesRecursively();
  }
}

void Fragment::MarkNodeReadyIfNeeded() {
  if (!ShouldSyncNativePlatformRenderer() || pending_node_ready_) {
    return;
  }
  pending_node_ready_ = true;
  element_manager()->SetNeedsRepaint();
}

void Fragment::FlushPendingNodeReadyIfNeeded() {
  if (!pending_node_ready_) {
    return;
  }
  OnNodeReady();
}

void Fragment::DrawChildren(DisplayListBuilder& display_list_builder) {
  for (const auto& child : children_) {
    child->Draw(display_list_builder);
  }
}

void Fragment::ReconstructEventTargetTreeForExposure() const {
  if (id() != kRootId) {
    return;
  }
  auto* manager = element_manager();
  if (!manager->NeedReconstructEventTargetTreeForExposure()) {
    return;
  }

  painting_context()
      ->impl()
      ->CastToNativeCtx()
      ->ReconstructEventTargetTreeRecursively();
  manager->ResetNeedReconstructEventTargetTreeForExposure();
}

void Fragment::Draw() {
  // XXX: Maybe this part could run parallely with parent displayList
  // generation. The shared totally different context.

  //  Collect own displayList.
  DisplayListBuilder builder{render_offset_[0], render_offset_[1]};

  if (draw_node_capacity_ > 0 && (NeedRedraw() || !has_platform_renderer_)) {
    builder.Reserve(draw_node_capacity_);
  }

  if (!element()->display_none() && IsVisible(element())) {
    OnDraw(builder);

    CheckRootIfNeedClipBounds(builder);
  } else {
    // Hidden subtrees still emit a display list containing only this node's
    // Begin/End so the platform layer receives an update and clears any stale
    // content / sublayers / event-target state instead of keeping the previous
    // frame.
    SyncEventBundle();
    builder.MarkRootHidden();
    const auto* computed_style = element()->computed_css_style();
    builder.Begin(id(),
                  behavior_ == nullptr ? PlatformRendererType::kUnknown
                                       : behavior_->GetType(),
                  drawing_offset_[0], drawing_offset_[1],
                  layout_info_.layout_result.size_.width_,
                  layout_info_.layout_result.size_.height_,
                  computed_style->IsOverflowX(), computed_style->IsOverflowY(),
                  ShouldSyncLayoutOnlyToEventTarget());
    builder.End();
    // Rebuild this fragment and its paint subtree when it becomes visible.
    MarkDirtyState(kNeedRedraw);
  }

  auto display_list = builder.Build();
  if (display_list.GetContentItemsSize() != 0 ||
      display_list.GetSubtreePropertiesSize() != 0) {
    painting_context()->impl()->CastToNativeCtx()->UpdateDisplayList(
        id(), std::move(display_list));
  }

  ReconstructEventTargetTreeForExposure();
}

void Fragment::Draw(DisplayListBuilder& display_list_builder) {
  if (has_platform_renderer_) {
    // A platform child is not drawn through the parent's nested Begin stack.
    // Pass its final local offset so DrawView can update the native child
    // position without changing the size owned by the child's display list.
    display_list_builder.DrawView(id(), drawing_offset_[0] + render_offset_[0],
                                  drawing_offset_[1] + render_offset_[1]);
    // The view got its own display list.
    Draw();
    return;
  }

  OnDraw(display_list_builder);
}

bool Fragment::HasUIPrimitive() const { return has_platform_renderer_; }

void Fragment::InsertElementContainerAccordingToElement(Element* child,
                                                        Element* ref) {
  if (child == nullptr || child->fragment_impl() == nullptr) {
    return;
  }

  auto* child_fragment = child->fragment_impl();
  if (child_fragment->was_position_fixed()) {
    // If the child is fixed, insert it to the root fragment.
    fixed_children_.insert(child_fragment);
    child_fragment->set_fragment_from_element_parent(this);

    element_manager()->root()->fragment_impl()->AddChildBefore(child_fragment,
                                                               nullptr);
  } else if (child_fragment->old_z_index() != 0) {
    // If the child is not fixed, insert it to the enclosing stacking context
    // node.
    z_children_.insert(child_fragment);
    child_fragment->set_fragment_from_element_parent(this);

    auto* parent_stacking_context = ResolveEnclosingStackingContext(
        element(), /*use_committed_state=*/true);
    if (parent_stacking_context == nullptr) {
      parent_stacking_context = this;
    }
    parent_stacking_context->AddChildBefore(child_fragment, nullptr);
  } else {
    // If the child is not fixed and z-index is 0, insert it to the first
    // reliable sibling.
    while (ref != nullptr && !ref->fragment_impl()->IsReliableSibling()) {
      ref = ref->next_render_sibling();
    }
    AddChildBefore(child_fragment, ref ? ref->fragment_impl() : nullptr);
  }

  // Reinsert the child's descendants with fixed or z-index != 0 to the correct
  // parent and restore any pending restacking cleared while detached.
  child_fragment->ReinsertDescendantsToCorrectParent();
  if (child_fragment->placement_z_index_pending_ &&
      child->is_fixed() == child_fragment->was_position_fixed()) {
    child_fragment->ApplyPlacementZIndex();
  }
  child_fragment->MarkNeedRestackingIfNeeded();
}

void Fragment::RemoveElementContainerAccordingToElement(Element* child,
                                                        bool destroy) {
  if (child == nullptr || child->fragment_impl() == nullptr) {
    return;
  }

  child->fragment_impl()->RemoveSelf();

  // Remove the child's descendants with fixed or z-index !=0 from current
  // parent.
  child->fragment_impl()->RemoveDescendantsFromCurrentParent();
}

void Fragment::AddChildBefore(Fragment* child, Fragment* sibling) {
  if (child == nullptr) {
    return;
  }

  if (child->fragment_parent()) {
    child->fragment_parent()->RemoveChild(child);
  }

  InvalidateForRedraw();

  if (child->was_position_fixed()) {
    // Mark need resort children.
    MarkDirtyState(kNeedSortFixedChild);
  }

  if (child->old_z_index() != 0) {
    // Mark need resort children.
    MarkDirtyState(kNeedSortZChild);
  }

  if (sibling == nullptr) {
    children_.emplace_back(child);
  } else {
    if (auto it = std::find(children_.begin(), children_.end(), sibling);
        it != children_.end()) {
      children_.insert(it, child);
    } else {
      // Keep the tree internally consistent even if a stale caller supplied a
      // sibling from another stacking parent. Sorting restores z/fixed order.
      children_.emplace_back(child);
    }
  }

  child->set_parent(this);
}

void Fragment::RemoveSelf() {
  // If the fragment_from_element_parent_ is not null, it means the
  // fragment is fixed or z-index != 0. Remove it from
  // fragment_from_element_parent_'s corresponding set.
  if (fragment_from_element_parent() != nullptr) {
    fragment_from_element_parent()->z_children_.erase(this);
    fragment_from_element_parent()->fixed_children_.erase(this);
    set_fragment_from_element_parent(nullptr);
  }

  if (fragment_parent() == nullptr) {
    LOGI("Skip Fragment RemoveSelf: parent is nullptr");
    return;
  }

  fragment_parent()->RemoveChild(this);
}

void Fragment::RemoveChild(Fragment* child) {
  if (child->parent() != this) {
    LOGE("Fragment RemoveChild Error: child's parent is not this fragment");
  }

  child->set_parent(nullptr);

  auto it = std::find(children_.begin(), children_.end(), child);
  if (it != children_.end()) {
    children_.erase(it);

    // Mark self need redraw when remove child.
    InvalidateForRedraw();
  }
}

void Fragment::ReparentStackingNode(Fragment* target_parent,
                                    Fragment* sibling) {
  if (target_parent == nullptr) {
    LOGE("Fragment reparent rejected because target parent is null: " << id());
    return;
  }
  DCHECK(target_parent != this);
  if (target_parent == fragment_parent()) {
    // Reparenting does not reorder siblings. Style changes are handled by the
    // caller even when the stacking parent remains unchanged.
    return;
  }

  if (fragment_parent() != nullptr) {
    fragment_parent()->RemoveChild(this);
  }
  target_parent->AddChildBefore(this, sibling);
}

void Fragment::SetPageTreeAttachment(bool attached) {
  in_page_tree_ = attached;
  if (last_overlay_attachment_ != attached && !overlay_attachment_pending_ &&
      element()->IsOverlay()) {
    overlay_attachment_pending_ = true;
    element_manager()->QueueOverlayAttachmentUpdate(id());
  }
}

void Fragment::FlushOverlayAttachment(NativePaintingContext& context) {
  overlay_attachment_pending_ = false;
  // A move can remove and reinsert the same subtree within one flush.
  auto* node = element();
  const bool attached = in_page_tree_ && node->IsAttached() && node->parent() &&
                        !node->will_destroy();
  if (last_overlay_attachment_ == attached) {
    return;
  }
  last_overlay_attachment_ = attached;
  context.UpdateOverlayAttachment(id(), attached);
}

void Fragment::ReinsertDescendantsToCorrectParent() {
  base::MoveOnlyClosure<void, Fragment*, bool> f =
      [&f, this, manager = element_manager()](Fragment* current,
                                              bool need_handle_z) {
        if (manager->NeedsOverlayAttachmentUpdates()) {
          // Visit parents first. Hoisted children inherit from their actual
          // fragment parent, which can already be attached to the page.
          auto* parent = current->fragment_parent();
          current->SetPageTreeAttachment(
              parent &&
              (parent->in_page_tree_ || parent->element() == manager->root()));
        }
        // Reparenting detached descendants can append children to this
        // fragment. The hoist loops visit those descendants separately.
        const size_t child_count = current->children_.size();
        if (!current->fixed_children_.empty()) {
          for (auto* fixed_child : current->fixed_children_) {
            if (fixed_child->fragment_parent() == nullptr) {
              fixed_child->ReparentStackingNode(
                  manager->root()->fragment_impl(), nullptr);
              // Recursively reinsert the fixed child's descendants. but do not
              // handle z-index since fixed child must be stacking context node.
              f(fixed_child, false);
            }
          }
        }

        // If this is not stacking context node and root is not stacking context
        // node,
        // then we need insert z-children.
        bool need_handle_z_children =
            !current->was_stacking_context() && need_handle_z;
        if (need_handle_z_children) {
          for (auto* z_child : current->z_children_) {
            if (z_child->fragment_parent() == nullptr) {
              z_child->ReparentStackingNode(
                  z_child->ResolveEnclosingStackingContextParent(
                      /*use_committed_state=*/true),
                  nullptr);
              // Recursively reinsert the z-child's descendants. but do not
              // handle z-index since z-child must be stacking context node.
              f(z_child, false);
            }
          }
        }

        for (size_t i = 0; i < child_count; ++i) {
          f(current->children_[i], need_handle_z_children);
        }

        if (current != this) {
          current->MarkNeedRestackingIfNeeded();
        }
      };

  f(this, !was_stacking_context());
}

void Fragment::RemoveDescendantsFromCurrentParent() {
  const bool track_overlays =
      element_manager()->NeedsOverlayAttachmentUpdates();
  base::MoveOnlyClosure<void, Fragment*, bool> f = [&](Fragment* current,
                                                       bool handle_z_child) {
    if (track_overlays) {
      current->SetPageTreeAttachment(false);
    }
    if (!current->fixed_children_.empty()) {
      for (auto* fixed_child : current->fixed_children_) {
        if (fixed_child->fragment_parent() != nullptr) {
          fixed_child->fragment_parent()->RemoveChild(fixed_child);
          // Recursively remove the fixed child's descendants. but do not
          // handle z-index since fixed child must be stacking context node.
          f(fixed_child, false);
        }
      }
    }

    // If this is not stacking context node and root is not stacking context
    // node,
    // then we need remove z-children.
    bool need_handle_z_children =
        !current->was_stacking_context() && handle_z_child;
    if (need_handle_z_children) {
      for (auto* z_child : current->z_children_) {
        if (z_child->fragment_parent() != nullptr) {
          z_child->fragment_parent()->RemoveChild(z_child);
          // Recursively remove the z-child's descendants. but do not
          // handle z-index since z-child must be stacking context node.
          f(z_child, false);
        }
      }
    }

    for (auto* child : current->children_) {
      f(child, need_handle_z_children);
    }
  };

  f(this, !was_stacking_context());
}

void Fragment::MoveDirectStackingChildren(Fragment* parent, Fragment* root) {
  if (parent == nullptr || root == nullptr) {
    return;
  }

  // Reparenting a nested z child can erase it from an ancestor's children_.
  // Traverse snapshots so mutations never invalidate the active iteration.
  const auto children_snapshot = root->children_;
  // Reparenting does not change the logical parent's z_children_ set, so it is
  // safe and cheaper to iterate that set directly.
  for (auto* z_child : root->z_children_) {
    z_child->ReparentStackingNode(parent, nullptr);
  }

  for (auto* child : children_snapshot) {
    // Hoisted nodes are already represented by a z/fixed set, and an existing
    // stacking context owns its descendants independently.
    if (child->fragment_from_element_parent() != nullptr ||
        child->was_stacking_context()) {
      continue;
    }
    MoveDirectStackingChildren(parent, child);
  }
}

void Fragment::InvalidateForRedraw() {
  // A platform-backed fragment owns an independent display list. Rebuilding
  // ancestors above that paint root cannot change its contents and only causes
  // redundant display-list generation and platform invalidation.
  Fragment* current = this;
  while (current != nullptr) {
    if (current->NeedRedraw()) {
      return;
    }
    current->MarkDirtyState(kNeedRedraw);
    if (current->has_platform_renderer_) {
      return;
    }
    current = current->fragment_parent();
  }
}

Fragment* Fragment::ResolveEnclosingStackingContext(
    Element* start, bool use_committed_state) const {
  auto* manager = element_manager();
  const Element* root = manager != nullptr ? manager->root() : nullptr;
  for (Element* ancestor = start; ancestor != nullptr;
       ancestor = ancestor->parent()) {
    auto* ancestor_fragment = ancestor->fragment_impl();
    if (ancestor_fragment == nullptr) {
      continue;
    }
    const bool is_stacking_context =
        use_committed_state
            ? (ancestor == root || ancestor_fragment->was_stacking_context())
            : ancestor->IsStackingContextNode();
    if (is_stacking_context) {
      return ancestor_fragment;
    }
  }
  LOGE("No stacking context ancestor found for fragment " << id());
  return nullptr;
}

Fragment* Fragment::ResolveEnclosingStackingContextParent(
    bool use_committed_state) const {
  return ResolveEnclosingStackingContext(
      element() != nullptr ? element()->parent() : nullptr,
      use_committed_state);
}

void Fragment::UpdateLayout(float left, float top, bool transition_view) {
  const bool position_changed =
      layout_info_.layout_result.offset_.X() != left ||
      layout_info_.layout_result.offset_.Y() != top;
  layout_info_.layout_result.offset_.SetX(left);
  layout_info_.layout_result.offset_.SetY(top);
  if (position_changed && behavior_ != nullptr &&
      behavior_->GetType() == PlatformRendererType::kListItem) {
    MarkNodeReadyIfNeeded();
  }
  platform_layer_count_ = UpdateRenderOffsetRecursively(0, 0, this);
}

void Fragment::UpdateLayoutWithoutChange() {
  FlushPendingNodeReadyIfNeeded();
  for (auto* child : children_) {
    child->UpdateLayoutWithoutChange();
  }
}

void Fragment::CheckRootIfNeedClipBounds(
    DisplayListBuilder& display_list_builder) {
  auto* style = element()->computed_css_style();
  if (!style->IsOverflowHidden()) {
    return;
  }
  if (custom_outset_shadow_drawn_) {
    // Custom outset shadows extend beyond the layer like CSS ones below.
    return;
  }
  const auto& shadows = style->GetBoxShadowData();
  if (shadows.has_value() &&
      std::any_of(shadows->begin(), shadows->end(), [](const auto& shadow) {
        return shadow.option != starlight::ShadowOption::kInset;
      })) {
    // Clipping the entire platform layer would also clip its own outset
    // shadows. DrawClip still clips contents and children after the shadows.
    return;
  }
  display_list_builder.MarkRootNeedClipBounds();
}

void Fragment::UpdateBorderRadiusAccordingToLayoutInfo() {
  const auto previous_radii = layout_info_.border_radius_info;
  if (element()->computed_css_style()->HasBorderRadius()) {
    const auto& border = element()
                             ->computed_css_style()
                             ->GetLayoutComputedStyle()
                             ->surround_data_.border_data_;
    starlight::LayoutUnit width(layout_info_.layout_result.size_.width_);
    starlight::LayoutUnit height(layout_info_.layout_result.size_.height_);

    BorderRadiusInfo border_radius_info{
        .x_top_left =
            starlight::NLengthToLayoutUnit(border->radius_x_top_left, width)
                .ToFloat(),
        .y_top_left =
            starlight::NLengthToLayoutUnit(border->radius_y_top_left, height)
                .ToFloat(),
        .x_top_right =
            starlight::NLengthToLayoutUnit(border->radius_x_top_right, width)
                .ToFloat(),
        .y_top_right =
            starlight::NLengthToLayoutUnit(border->radius_y_top_right, height)
                .ToFloat(),
        .x_bottom_right =
            starlight::NLengthToLayoutUnit(border->radius_x_bottom_right, width)
                .ToFloat(),
        .y_bottom_right = starlight::NLengthToLayoutUnit(
                              border->radius_y_bottom_right, height)
                              .ToFloat(),
        .x_bottom_left =
            starlight::NLengthToLayoutUnit(border->radius_x_bottom_left, width)
                .ToFloat(),
        .y_bottom_left =
            starlight::NLengthToLayoutUnit(border->radius_y_bottom_left, height)
                .ToFloat(),
    };
    layout_info_.SetBorderRadiusInfo(std::move(border_radius_info));
  } else {
    layout_info_.border_radius_info = std::nullopt;
  }
  const bool radii_changed =
      previous_radii.has_value() !=
          layout_info_.border_radius_info.has_value() ||
      (previous_radii.has_value() &&
       *previous_radii != *layout_info_.border_radius_info);
  if (radii_changed && (mask_state_.has_mask ||
                        element()->computed_css_style()->HasMaskImage())) {
    mask_state_.dirty = true;
  }
}

size_t Fragment::UpdateRenderOffsetRecursively(float left, float top,
                                               Fragment* root) {
  size_t platform_layer_count = has_platform_renderer_ ? 1 : 0;
  UpdateDrawingOffset();
  float child_offset_x = left + drawing_offset_[0];
  float child_offset_y = top + drawing_offset_[1];
  if (has_platform_renderer_) {
    if (render_offset_[0] != left || render_offset_[1] != top) {
      MarkNodeReadyIfNeeded();
    }
    render_offset_[0] = left;
    render_offset_[1] = top;

    child_offset_x = 0;
    child_offset_y = 0;

    draw_node_capacity_ = kDefaultDrawNodeCapacity;

    if (ShouldSyncNativePlatformRenderer()) {
      painting_context()->UpdateLayout(
          id(), layout_info_.layout_result.offset_.X(),
          layout_info_.layout_result.offset_.Y(),
          layout_info_.layout_result.size_.width_,
          layout_info_.layout_result.size_.height_,
          layout_info_.layout_result.padding_.data(),
          layout_info_.layout_result.margin_.data(),
          layout_info_.layout_result.border_.data(), nullptr, nullptr, 0.f,
          element()->NodeIndex(), element()->display_none());
    }
  } else if (root != nullptr) {
    root->draw_node_capacity_++;
  }

  if (behavior_) {
    behavior_->OnUpdateLayout(layout_info_);
  }
  FlushPendingNodeReadyIfNeeded();

  for (auto* child : children_) {
    platform_layer_count += child->UpdateRenderOffsetRecursively(
        child_offset_x, child_offset_y, has_platform_renderer_ ? this : root);
  }
  return platform_layer_count;
}

void Fragment::UpdateDrawingOffset() {
  float offset_x = layout_info_.layout_result.offset_.X();
  float offset_y = layout_info_.layout_result.offset_.Y();
  auto* target_parent = fragment_parent();
  if (!was_position_fixed() && fragment_from_element_parent() != nullptr &&
      target_parent != nullptr &&
      fragment_from_element_parent() != target_parent) {
    auto* parent = element()->render_parent();
    while (parent != nullptr && parent != target_parent->element()) {
      offset_x += parent->left();
      offset_y += parent->top();
      parent = parent->parent();
    }
  }
  if (drawing_offset_[0] != offset_x || drawing_offset_[1] != offset_y) {
    drawing_offset_[0] = offset_x;
    drawing_offset_[1] = offset_y;
    InvalidateForRedraw();
  }
}

void Fragment::RefreshDrawingOffsetsRecursively() {
  float left = 0.f;
  float top = 0.f;
  for (auto* parent = fragment_parent();
       parent != nullptr && !parent->has_platform_renderer_;
       parent = parent->fragment_parent()) {
    parent->UpdateDrawingOffset();
    left += parent->drawing_offset_[0];
    top += parent->drawing_offset_[1];
  }
  RefreshDrawingOffsetsRecursively(left, top);
}

void Fragment::RefreshDrawingOffsetsRecursively(float left, float top) {
  UpdateDrawingOffset();
  float child_offset_x = left + drawing_offset_[0];
  float child_offset_y = top + drawing_offset_[1];
  if (has_platform_renderer_) {
    if (render_offset_[0] != left || render_offset_[1] != top) {
      MarkNodeReadyIfNeeded();
      InvalidateForRedraw();
    }
    render_offset_[0] = left;
    render_offset_[1] = top;
    child_offset_x = 0.f;
    child_offset_y = 0.f;
  }

  for (auto* child : children_) {
    child->RefreshDrawingOffsetsRecursively(child_offset_x, child_offset_y);
  }
}

void Fragment::ResetFlattenedDescendantRedrawState() {
  // These contents are rebuilt with their owning paint root when shown.
  // Clear stale redraw flags so future invalidation can reach that root.
  // Retain pending properties and independent platform display-list state.
  for (auto* child : children_) {
    if (!child->has_platform_renderer_) {
      child->ResetDirtyState(kNeedRedraw);
      child->ResetFlattenedDescendantRedrawState();
    }
  }
}

void Fragment::DispatchUpdateDisplayList() {
  // Flattened descendants can change input properties without invalidating
  // retained drawing content. Publish their bundles on the cached draw path.
  SyncEventBundle();
  if (!IsVisible(element())) {
    if (!has_platform_renderer_) {
      ResetDirtyState(kNeedRedraw);
    }
    ResetFlattenedDescendantRedrawState();
    return;
  }
  for (auto* child : children_) {
    if (child->has_platform_renderer_) {
      child->Draw();
    } else {
      child->DispatchUpdateDisplayList();
    }
  }
}

}  // namespace tasm
}  // namespace lynx

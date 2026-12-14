// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_LIST_DECOUPLED_LIST_LAYOUT_MANAGER_H_
#define CORE_LIST_DECOUPLED_LIST_LAYOUT_MANAGER_H_

#include <algorithm>
#include <memory>
#include <optional>

#include "base/include/float_comparison.h"
#include "core/list/decoupled_list_anchor_manager.h"
#include "core/list/decoupled_list_children_helper.h"
#include "core/list/decoupled_list_orientation_helper.h"

namespace lynx {
namespace list {

class ListContainerImpl;

// Basic list layout manager, inherited by LinearLayoutManager /
// StaggeredGridLayoutManager.
class ListLayoutManager {
 public:
  ListLayoutManager(ListContainerImpl* list_container_impl);
  virtual ~ListLayoutManager() = default;

  // Init layout state.
  virtual void InitLayoutState() {}
  // Called after the adapter updates holder indices and rebuilds the set of
  // children so the layout manager can discard stale layout information
  // before the next layout pass.
  virtual void OnItemHoldersUpdated() {}
  // Render and layout child nodes. This function will be invoked within
  // OnListElementUpdated() if list has new diff result or list self-updated. In
  // PART_ON_LAYOUT or MULTI_THREAD, this function will also be invoked within
  // OnComponentFinished().
  virtual void OnLayoutChildren(bool is_component_finished = false,
                                int component_index = -1) = 0;
  virtual void OnBatchLayoutChildren() {}
  virtual void PreloadSection() {}

  void InitLayoutManager(ListChildrenHelper* list_children_helper,
                         Orientation list_orientation);
  void SetOrientation(Orientation orientation);
  void CreateOrUpdateListAnchorManager();
  void ScrollByPlatformContainer(float content_offset_x, float content_offset_y,
                                 float original_x, float original_y);
  void ScrollToPosition(int index, float offset, int align, bool smooth);
  // Reuse each layout's scrolling algorithm; unsupported layouts fail
  // explicitly.
  virtual std::optional<float> ScrollByDelta(float delta) {
    return std::nullopt;
  }

  void ScrollStopped();
  // CMP permits pending item bindings and reports progress through its state
  // protocol; the synchronous ScrollByDelta contract above requires ready
  // items.
  float ScrollByComposeDelta(float delta);
  void SetContentOffsetFromAnchor(float offset) {
    if (engine_scroll_in_progress_) {
      engine_scroll_anchor_adjustment_ += offset - content_offset_;
    }
    SetContentOffset(offset);
  }
  float GetWidth() const;
  float GetHeight() const;
  float GetPaddingLeft() const;
  float GetPaddingRight() const;
  float GetPaddingTop() const;
  float GetPaddingBottom() const;
  bool CanScrollHorizontally() const {
    return orientation_ == Orientation::kHorizontal;
  }
  bool CanScrollVertically() const {
    return orientation_ == Orientation::kVertical;
  }
  bool ItemHolderVisibleInList(const ItemHolder* item_holder) const;
  bool IsItemHolderNotAtStickyPosition(const ItemHolder* item_holder) const;
  bool CanItemHolderBeAnchor(const ItemHolder* item_holder) const;
  void UpdateDiffAnchorReference() {
    list_anchor_manager_->UpdateDiffAnchorReference();
  }

  void SetMainAxisGap(float main_axis_gap) { main_axis_gap_ = main_axis_gap; }
  void SetCrossAxisGap(float cross_axis_gap) {
    cross_axis_gap_ = cross_axis_gap;
  }
  void SetInitialScrollIndex(int initial_scroll_index) {
    list_anchor_manager_->SetInitialScrollIndex(initial_scroll_index);
  }
  void SetAnchorPriorityFromBegin(bool anchor_priority_from_begin) {
    list_anchor_manager_->SetAnchorPriorityFromBegin(
        anchor_priority_from_begin);
  }
  void SetAnchorAlignToBottom(bool anchor_align_to_bottom) {
    list_anchor_manager_->SetAnchorAlignToBottom(anchor_align_to_bottom);
  }
  void SetAnchorVisibility(AnchorVisibility anchor_visibility) {
    list_anchor_manager_->SetAnchorVisibility(anchor_visibility);
  }
  bool SetPreloadBufferCount(int count) {
    bool count_changed = false;
    if (count < 0) {
      DLIST_LOGE(
          "ListLayoutManager::SetPreloadBufferCount: invalid preload buffer "
          "count = "
          << count);
      count_changed = preload_buffer_count_ != 0;
      preload_buffer_count_ = 0;
    } else {
      count_changed = preload_buffer_count_ != count;
      preload_buffer_count_ = count;
    }
    return count_changed;
  }
  void SetEnablePreloadSection(bool value) { enable_preload_section_ = value; }
  void SetSpanCount(int span_count);
  void SetContentOffset(float content_offset, bool with_clamp = true) {
    content_offset_ =
        with_clamp ? ClampContentOffsetToEdge(content_offset, content_size_)
                   : std::max(content_offset, 0.f);
  }
  void ResetContentOffsetAndContentSize(float content_offset,
                                        float content_size) {
    content_size_ = content_size;
    content_offset_ = content_offset;
  }

  int initial_scroll_index() const {
    return list_anchor_manager_->initial_scroll_index();
  }
  int preload_buffer_count() const { return preload_buffer_count_; }
  int span_count() const { return span_count_; }
  float content_size() const { return content_size_; }
  Orientation orientation() const { return orientation_; }
  float main_axis_gap() const { return main_axis_gap_; }
  float cross_axis_gap() const { return cross_axis_gap_; }
  float content_offset() const { return content_offset_; }
  ListOrientationHelper* orientation_helper() const {
    return list_orientation_helper_.get();
  }
  bool enable_preload_section() const { return enable_preload_section_; }
  float main_axis_size() const {
    return list_orientation_helper_ ? list_orientation_helper_->GetMeasurement()
                                    : 0.f;
  }

 protected:
  // Handle scrolling events from the platform.
  virtual void ScrollByInternal(float content_offset, float original_offset,
                                bool from_platform) = 0;
  // Layout ItemHolder from specified index to end.
  virtual void LayoutInvalidItemHolder(int first_invalid_index) = 0;
  // Get list's content size.
  virtual float GetTargetContentSize() = 0;
  // Use ListAnchorManager's offset correction for finite lists by default.
  // Subclasses can align the anchor using window coordinates.
  virtual void AdjustContentOffsetWithAnchor(
      ListAnchorManager::AnchorInfo& anchor_info, float content_offset) {
    list_anchor_manager_->AdjustContentOffsetWithAnchor(anchor_info,
                                                        content_offset);
  }
  virtual bool ShouldRecycleItemHolder(const ItemHolder* item_holder) const;
#if ENABLE_TRACE_PERFETTO
  virtual void UpdateTraceDebugInfo(TraceEvent* event) const;
#endif

  // Init AnchorInfo and layout all item_holders.
  virtual void InitLayoutAndAnchor(ListAnchorManager::AnchorInfo& anchor_info,
                                   int finishing_binding_index);
  // Layout strategies can initialize the physical scroll offset independently
  // of initial-scroll-index.
  virtual bool IsInitialScrollOffset() const {
    // Finite lists treat the offset as initial only while a valid
    // initial-scroll-index is still pending.
    return list_anchor_manager_->IsValidInitialScrollIndex();
  }
  virtual bool IsCircularLayout() const { return false; }
  // Preserve the default handling of update animations. Circular layouts can
  // opt out of animating position changes caused by data updates.
  virtual bool SupportsUpdateAnimation() const { return true; }
  // Control threshold and boundary checks at both ends of the list.
  // Circular layouts have no logical boundaries to report.
  virtual bool ShouldSendScrollBoundaryEvents() const { return true; }
  void RecycleOffScreenItemHolders();
  void FlushContentSizeAndOffsetToPlatform(
      float content_offset_before_adjustment, bool from_layout);
  void SendLayoutCompleteEvent();
  void SendScrollEvents(float scroll_delta, float original_offset,
                        EventSource event_source);
  // Sticky methods
  int UpdateStickyItems();
  bool ShouldRecycleStickyItemHolder(const ItemHolder* item_holder) const;
  bool UpdateStickyItemsAfterLayout(ListAnchorManager::AnchorInfo& anchor_info);
  // Calculated content_offset must be clamped to [0, content_size], or Android
  // may stop at an over-edge index
  float ClampContentOffsetToEdge(float content_offset, float content_size);
  bool ValidPreloadBufferCount() const {
    return preload_buffer_count_ > 0 && !enable_preload_section_;
  }
  void OnPrepareForLayoutChildren();
  void SetListLayoutInfoToAllItemHolders();
  void HandleLayoutOrScrollResult(bool is_layout);
  void RecycleRemovedItemHolders();

 private:
  bool UpdateStickyItemsInternal(int& layout_changed_position,
                                 float sticky_offset, int index);
  virtual void FlushScrollInfoToPlatformIfNeeded();

 protected:
  bool is_non_smooth_scroll_{false};
  Orientation orientation_{Orientation::kVertical};
  int span_count_{1};
  float content_size_{0.f};
  float content_offset_{0.f};
  float last_content_offset_{0.f};
  bool engine_scroll_in_progress_{false};
  float engine_scroll_anchor_adjustment_{0.f};
  float main_axis_gap_{0.f};
  float cross_axis_gap_{0.f};
  int preload_buffer_count_{0};
  bool enable_preload_section_{false};
  std::unique_ptr<ListAnchorManager> list_anchor_manager_;
  std::unique_ptr<ListOrientationHelper> list_orientation_helper_;
  ListContainerImpl* list_container_{nullptr};
  ListChildrenHelper* list_children_helper_{nullptr};
};

}  // namespace list
}  // namespace lynx

#endif  // CORE_LIST_DECOUPLED_LIST_LAYOUT_MANAGER_H_

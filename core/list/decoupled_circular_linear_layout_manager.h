// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_LIST_DECOUPLED_CIRCULAR_LINEAR_LAYOUT_MANAGER_H_
#define CORE_LIST_DECOUPLED_CIRCULAR_LINEAR_LAYOUT_MANAGER_H_

#include <vector>

#include "core/list/decoupled_linear_layout_manager.h"

namespace lynx {
namespace list {

class CircularLinearLayoutManager : public LinearLayoutManager {
 public:
  explicit CircularLinearLayoutManager(ListContainerImpl* container)
      : LinearLayoutManager(container) {}

  void OnItemHoldersUpdated() override;

 protected:
  void OnLayoutBefore(LayoutState& layout_state) override;

  void OnScrollBefore() override;

  void InitLayoutAndAnchor(ListAnchorManager::AnchorInfo& anchor_info,
                           int finishing_binding_index) override;

  bool InitScrollAnchor(ListAnchorManager::AnchorInfo& anchor_info) override;

  // Laying out items in index order would overwrite the positions set by Fill.
  void LayoutInvalidItemHolder(int /* first_invalid_index */) override {}

  // TODO: Support batch rendering in circular layouts by estimating which
  // items are visible from the anchor before FillWithAnchor().
  // OnBatchLayoutChildren() currently calls this method while
  // filled_item_holders_ is still empty.
  void UpdateOnScreenChildren() override;

  bool ShouldRecycleItemHolder(const ItemHolder* item_holder) const override;

  void FillWithAnchor(
      LayoutState& layout_state,
      const ListAnchorManager::AnchorInfo& anchor_info) override;

  void UpdateLayoutStateToFillStart(
      LayoutState& layout_state,
      const ListAnchorManager::AnchorInfo& anchor_info) override;

  void UpdateLayoutStateToFillEnd(
      LayoutState& layout_state,
      const ListAnchorManager::AnchorInfo& anchor_info) override;

  void LayoutChunk(LayoutChunkResult& result, LayoutState& layout_state,
                   bool preload_section = false) override;

  float GetTargetContentSize() override;

  void AdjustContentOffsetWithAnchor(ListAnchorManager::AnchorInfo& anchor_info,
                                     float content_offset) override;

  bool Preload(LayoutState& layout_state) override;

  // TODO: PreloadSection will be deleted.
  void PreloadSection() override {}

  // TODO: PreloadSection will be deleted.
  void PreloadSectionOnNextFrame() override {}

  void HandleLayoutOrScrollResult(LayoutState& layout_state,
                                  bool is_layout) override;

  bool IsInitialScrollOffset() const override;

  // TODO: Support smooth scrolling in circular layouts. Choose the target
  // cycle in ScrollToPosition() and track it as indices wrap. A holder's
  // position may be unset or belong to a different cycle.
  void FlushScrollInfoToPlatformIfNeeded() override {}

  // Indices wrap, so skip the threshold and boundary events that finite
  // lists send at either end.
  bool ShouldSendScrollBoundaryEvents() const override { return false; }

  // Wrapping repositions existing holders. Skip data update animations for
  // these moves.
  bool SupportsUpdateAnimation() const override { return false; }

 private:
  struct Frame {
    fml::WeakPtr<ItemHolder> holder;
    float start{0.f};
    float end{0.f};
  };

  ItemHolder* GetItemHolderFromFrame(const Frame& frame) const {
    return frame.holder ? frame.holder.get() : nullptr;
  }

  void ConfigureAllItemHolders(int data_count) const;
  void ConfigureItemHolder(ItemHolder* holder) const;

  void InitScrollAnchorFromOffset(ListAnchorManager::AnchorInfo& anchor_info);

  bool BuildRelativeOffsetsInCycle();

  void FindAnchorFromOffset(ListAnchorManager::AnchorInfo& out_anchor_info);

  void UpdateAnchorInfo(ListAnchorManager::AnchorInfo& anchor_info, int index,
                        float start_offset) const;

  void ReportDuplicateBinding(const ItemHolder* holder);

 private:
  bool scroll_offset_needs_reset_{true};
  bool should_mark_initial_scroll_offset_{false};
  bool binding_conflict_reported_{false};
  // Each item's offset relative to the cycle start; the final entry is the
  // total cycle span.
  std::vector<float> relative_offsets_in_cycle_;
  // Frames from the previous pass, sorted by physical start position.
  // The data indices can wrap around, e.g., N - 1, 0, 1.
  std::vector<Frame> frames_;
  // Append frames in fill order, then sort them and replace frames_ at the
  // end of this pass.
  std::vector<Frame> next_frames_;
  // Filling and preloading in both directions share this set. Only membership
  // matters, regardless of index order. Reserve holders during asynchronous
  // binding so a single request cannot occupy two layout positions.
  ItemHolderSet filled_item_holders_;
  Orientation previous_orientation_{Orientation::kVertical};
};

}  // namespace list
}  // namespace lynx

#endif  // CORE_LIST_DECOUPLED_CIRCULAR_LINEAR_LAYOUT_MANAGER_H_

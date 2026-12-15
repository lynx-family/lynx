// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/list/decoupled_circular_linear_layout_manager.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "base/include/float_comparison.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/list/decoupled_list_container_impl.h"

namespace lynx {
namespace list {
namespace {

/*
 * Use a fixed range of 2^20 layout units and start at its midpoint (2^19)
 * to leave room to scroll in both directions. The initial layout can skip
 * summing item sizes, and later measurements do not change the range.
 * Compute cycle offsets from the current item spans only when no previous
 * frame can anchor the new viewport.
 *
 * For IEEE 754 floats in [0, 2^20), the gap between adjacent values is at
 * most 1/16 of a layout unit. At 2^20, the gap to the next value grows to 1/8.
 * Finer fractional coordinates can still lose precision to rounding.
 *
 * Data indices wrap, but scrolling stops at the physical limits. A very long
 * list may reach a limit before completing one cycle.
 *
 * A future implementation could recenter the viewport when its start leaves
 * the safe range below. Moving the anchor by the same amount and updating
 * the platform offset would keep the anchor in place on screen.
 *
 * 0          262144          524288          786432       1048576
 * |-------------|---------------|---------------|-------------|
 *    recenter   |<--------- safe range -------->|   recenter
 *                               ^
 *                        recenter target
 */
constexpr float kInfiniteContentSize = 1 << 20;
constexpr float kInitialOffset = kInfiniteContentSize / 2.f;

}  // namespace

/*
 * Start each layout pass with an empty set of reserved holders and no new
 * frames. Changing the main axis also invalidates the previous frames.
 * For a nonempty list, start the initial fill at the midpoint of the
 * physical range to leave room for scrolling in both directions.
 */
void CircularLinearLayoutManager::OnLayoutBefore(LayoutState& layout_state) {
  LinearLayoutManager::OnLayoutBefore(layout_state);

  should_mark_initial_scroll_offset_ = false;
  filled_item_holders_.clear();
  next_frames_.clear();
  // Coordinates from the previous main axis no longer apply.
  if (previous_orientation_ != orientation_) {
    frames_.clear();
    scroll_offset_needs_reset_ = true;
    previous_orientation_ = orientation_;
  }

  content_size_ = GetTargetContentSize();
  if (list_container_->GetDataCount() == 0) {
    // Reset the offset to kInitialOffset on the next layout pass with data.
    scroll_offset_needs_reset_ = true;
  } else if (scroll_offset_needs_reset_) {
    scroll_offset_needs_reset_ = false;
    should_mark_initial_scroll_offset_ = true;
    SetContentOffset(kInitialOffset);
  }
}

// Reset the reserved set and new frames for this scroll. Keep frames_ from
// the previous pass for anchor selection.
void CircularLinearLayoutManager::OnScrollBefore() {
  LinearLayoutManager::OnScrollBefore();
  filled_item_holders_.clear();
  next_frames_.clear();
  // TODO: Update the configuration only when the layout parameters change
  // or the set of holders changes.
  SetListLayoutInfoToAllItemHolders();
}

/*
 * Choose an anchor from the previous frames in physical order, e.g.,
 * [8, 9, 0, 1]. Preserve its offset from the viewport start across layout
 * passes. If no target is pending and no visible anchor is valid, place
 * item 0 at the current scroll offset and start filling there.
 */
void CircularLinearLayoutManager::InitLayoutAndAnchor(
    ListAnchorManager::AnchorInfo& anchor_info, int finishing_binding_index) {
  anchor_info.Reset();
  if (list_container_->GetDataCount() == 0) {
    return;
  }
  // 1. frames_ is sorted by physical start position, so indices can wrap
  //    around, e.g., [8, 9, 0, 1, 2]. Use the previous frame bounds to find
  //    visible items and keep them in this order for anchor selection.
  std::vector<ItemHolder*> visible_holders;
  for (const auto& frame : frames_) {
    auto* item_holder = GetItemHolderFromFrame(frame);
    if (item_holder &&
        item_holder->VisibleInList(list_orientation_helper_.get(),
                                   content_offset_, frame.start, frame.end)) {
      visible_holders.push_back(item_holder);
    }
  }

  // 2. Use the items' binding states to find an anchor candidate.
  list_anchor_manager_->RetrieveAnchorInfoBeforeLayoutForCircular(
      anchor_info, finishing_binding_index, visible_holders);

  if (list_anchor_manager_->has_pending_target()) {
    if (!anchor_info.valid_) {
      return;
    }

    // Place the pending target at the start of the current viewport. Apply
    // the requested align and offset after measurement.
    SetContentOffset(content_offset_);
    anchor_info.start_offset_ = content_offset_;
    anchor_info.start_alignment_delta_ = 0.f;
    return;
  }
  if (anchor_info.valid_) {
    const auto it = std::find_if(frames_.begin(), frames_.end(),
                                 [this, &anchor_info](const Frame& frame) {
                                   return anchor_info.item_holder_ &&
                                          anchor_info.item_holder_ ==
                                              GetItemHolderFromFrame(frame);
                                 });
    if (it != frames_.end()) {
      anchor_info.start_offset_ = it->start;
      anchor_info.start_alignment_delta_ = it->start - content_offset_;
    } else {
      anchor_info.valid_ = false;
    }
  }
  if (!anchor_info.valid_) {
    anchor_info.valid_ = true;
    anchor_info.index_ = 0;
    anchor_info.item_holder_ = list_container_->GetItemHolderForIndex(0);
    anchor_info.start_offset_ = content_offset_;
    anchor_info.start_alignment_delta_ = 0.f;
  }
}

/*
 * Check the previous frames against the new viewport. Prefer a clean holder
 * with a bound node, then an item whose start is still visible, then the
 * first eligible visible item. If no previous frame qualifies, try locating
 * the anchor by the offset within a cycle. Return true for a valid anchor.
 */
bool CircularLinearLayoutManager::InitScrollAnchor(
    ListAnchorManager::AnchorInfo& anchor_info) {
  anchor_info.Reset();
  auto* list_adapter = list_container_->list_adapter();
  const Frame* first_visible_frame = nullptr;
  const Frame* start_visible_frame = nullptr;
  const Frame* anchor_frame = nullptr;
  // frames_ is in physical order. Consider only valid frames that intersect
  // the new viewport.
  for (const auto& frame : frames_) {
    auto* holder = GetItemHolderFromFrame(frame);
    if (!holder ||
        !holder->VisibleInList(list_orientation_helper_.get(), content_offset_,
                               frame.start, frame.end)) {
      continue;
    }
    if (!IsItemHolderNotAtStickyPosition(holder)) {
      continue;
    }
    if (!first_visible_frame) {
      // Keep the first valid visible frame as the third choice.
      first_visible_frame = &frame;
    }
    // The first choice is a clean holder already bound to a platform node.
    if (!list_adapter->IsDirty(holder) &&
        list_adapter->GetItemElementDelegate(holder)) {
      anchor_frame = &frame;
      break;
    }
    // The second choice is an item whose start is still visible.
    if (!start_visible_frame &&
        base::FloatsLargerOrEqual(frame.start, content_offset_)) {
      start_visible_frame = &frame;
    }
  }
  if (!anchor_frame) {
    anchor_frame =
        start_visible_frame ? start_visible_frame : first_visible_frame;
  }
  if (anchor_frame) {
    // Case 1. A previous frame is still usable in the new viewport. Compute
    // its distance from the viewport start using its physical position and
    // the new scroll offset.
    UpdateAnchorInfo(anchor_info,
                     GetItemHolderFromFrame(*anchor_frame)->index(),
                     anchor_frame->start);
  } else if (list_container_->GetDataCount() > 0) {
    // Case 2. No previous frame qualifies, e.g., all are offscreen. Use a
    // valid previous frame as a reference, if available, to map the new
    // viewport start to an offset within one cycle. Use the prefix sums to
    // find the anchor index and its physical start in the target cycle.
    std::vector<float> relative_offsets_in_cycle;
    if (BuildRelativeOffsetsInCycle(relative_offsets_in_cycle)) {
      FindAnchorFromOffset(anchor_info, relative_offsets_in_cycle);
    }
  }
  return anchor_info.valid_;
}

void CircularLinearLayoutManager::UpdateOnScreenChildren() {
  // Check only holders used in this pass. Stale coordinates in the full set
  // of children could make other items appear visible. The shared helper
  // handles visibility checks and tracing. Preload maintains its own set.
  list_children_helper_->UpdateOnScreenChildren(
      list_orientation_helper_.get(), content_offset_, filled_item_holders_);
}

bool CircularLinearLayoutManager::ShouldRecycleItemHolder(
    const ItemHolder* item_holder) const {
  if (!item_holder || !item_holder->recyclable()) {
    return false;
  }
  // Keep the holders in the rebuilt window. The set includes both visible
  // and preloaded items from this pass.
  return filled_item_holders_.find(const_cast<ItemHolder*>(item_holder)) ==
         filled_item_holders_.end();
}

/*
 * Fill the viewport in both directions. The forward pass starts at the
 * anchor and the backward pass starts at the preceding item. Save the next
 * data index and main-axis position for each direction so preloading can
 * resume there.
 */
void CircularLinearLayoutManager::FillWithAnchor(
    LayoutState& layout_state,
    const ListAnchorManager::AnchorInfo& anchor_info) {
  UpdateLayoutStateToFillEnd(layout_state, anchor_info);
  Fill(layout_state);
  // Save only the forward cursor before changing direction. Keep the
  // duplicate index and content offset in the shared layout state.
  layout_state.end_fill_cursor_ = {layout_state.next_bind_index_,
                                   layout_state.next_layout_offset_};
  UpdateLayoutStateToFillStart(layout_state, anchor_info);
  Fill(layout_state);
  layout_state.start_fill_cursor_ = {layout_state.next_bind_index_,
                                     layout_state.next_layout_offset_};
}

void CircularLinearLayoutManager::UpdateLayoutStateToFillEnd(
    LayoutState& state, const ListAnchorManager::AnchorInfo& anchor_info) {
  state.next_bind_index_ = anchor_info.index_;
  state.next_layout_offset_ = anchor_info.start_offset_;
  state.layout_direction_ = LayoutDirection::kLayoutToEnd;
  state.available_ =
      std::min(content_size_, content_offset_ + main_axis_size()) -
      anchor_info.start_offset_;
  state.extra_ = 0.f;
}

void CircularLinearLayoutManager::UpdateLayoutStateToFillStart(
    LayoutState& state, const ListAnchorManager::AnchorInfo& anchor_info) {
  state.next_bind_index_ = anchor_info.index_ == 0
                               ? list_container_->GetDataCount() - 1
                               : anchor_info.index_ - 1;
  // The shared backward layout calculation adds the gap back. Subtract it
  // here so the frame bounds still include the trailing gap.
  state.next_layout_offset_ = anchor_info.start_offset_ - main_axis_gap_;
  state.layout_direction_ = LayoutDirection::kLayoutToStart;
  state.available_ = anchor_info.start_offset_ - content_offset_;
  state.extra_ = 0.f;
}

/*
 * Position one holder in the current window and record its frame. For
 * example, in a list of 10 items, the forward index wraps from 9 to 0 while
 * the fill loop keeps advancing the physical position by result.consumed_.
 * Stop filling in this direction at a physical boundary or if the holder
 * is missing or already reserved in this pass.
 */
void CircularLinearLayoutManager::LayoutChunk(
    LayoutChunkResult& result, LayoutState& state,
    bool preload_section /* = false */) {
  const bool layout_to_end =
      state.layout_direction_ == LayoutDirection::kLayoutToEnd;
  float next_layout_offset = state.next_layout_offset_;
  if (!layout_to_end) {
    // Restore the gap subtracted from the backward cursor to get the next
    // frame's end coordinate.
    next_layout_offset += main_axis_gap_;
  }
  if (layout_to_end
          ? base::FloatsLargerOrEqual(next_layout_offset, content_size_)
          : base::FloatsLargerOrEqual(0.f, next_layout_offset)) {
    result.finished_ = true;
    return;
  }

  ListAdapter* list_adapter = list_container_->list_adapter();
  const int next_bind_index = state.next_bind_index_;
  ItemHolder* item_holder =
      list_adapter->GetItemHolderForIndex(next_bind_index);

  // Visible items and preloaded items share the same set. Reserve the holder
  // even if asynchronous binding is still in progress.
  if (!item_holder || !filled_item_holders_.insert(item_holder).second) {
    result.finished_ = true;
    if (item_holder && state.duplicate_fill_index_ == kInvalidIndex) {
      state.duplicate_fill_index_ = next_bind_index;
      if (!binding_conflict_reported_) {
        binding_conflict_reported_ = true;
        ReportDuplicateBinding(item_holder);
      }
    }
    return;
  }

  // The adapter uses the item's state to decide whether to start a binding
  // or replace an existing one.
  list_adapter->BindItemHolder(item_holder, next_bind_index);
  // Synchronous binding can resize the item, making the difference between
  // earlier prefix sums stale. Use the span measured after binding.
  result.consumed_ =
      list_orientation_helper_->GetDecoratedMeasurement(item_holder);
  LayoutSingleItemHolder(item_holder, state, result.consumed_, false);
  const float start = layout_to_end ? next_layout_offset
                                    : next_layout_offset - result.consumed_;
  next_frames_.push_back(
      {item_holder->WeakFromThis(), start, start + result.consumed_});
  const int data_count = list_container_->GetDataCount();
  state.next_bind_index_ =
      layout_to_end
          ? (next_bind_index + 1 == data_count ? 0 : next_bind_index + 1)
          : (next_bind_index == 0 ? data_count - 1 : next_bind_index - 1);
}

float CircularLinearLayoutManager::GetTargetContentSize() {
  if (!list_container_ || !list_orientation_helper_ ||
      list_container_->GetDataCount() == 0) {
    // For an empty list, reuse the main-axis padding calculation and pixel
    // alignment for finite lists.
    return LinearLayoutManager::GetTargetContentSize();
  }
  return kInfiniteContentSize;
}

/*
 * Read the anchor's new start from next_frames_ and subtract its previous
 * distance from the viewport start. For example, an anchor at 524440 with
 * a distance of 40 gives an adjusted viewport offset of 524400.
 */
void CircularLinearLayoutManager::AdjustContentOffsetWithAnchor(
    ListAnchorManager::AnchorInfo& anchor_info, float /* content_offset */) {
  // Both Frame and anchor_info measure offsets from the margin box start.
  if (anchor_info.valid_) {
    for (const auto& frame : next_frames_) {
      if (frame.holder.get() == anchor_info.item_holder_) {
        content_offset_ = frame.start - anchor_info.start_alignment_delta_;
        break;
      }
    }
  }
}

/*
 * Resume from each cursor saved after filling the viewport. Preload up to
 * preload_buffer_count_ chunks in each direction. For a visible window of
 * [8, 9, 0, 1], resume at 2 toward the end and at 7 toward the start.
 * Add the holders for the new frames to the preload set. Return true if
 * preloading appended any frames.
 */
bool CircularLinearLayoutManager::Preload(LayoutState& layout_state) {
  // The layout already read the initial positioning flag when it sent the
  // offset update after filling the viewport. If preloading adds frames,
  // HandlePreloadIfNeeded() sends a correction relative to that offset.
  // Clear the flag so the second update is a regular offset correction.
  should_mark_initial_scroll_offset_ = false;
  list_children_helper_->ClearInPreloadChildren();
  if (next_frames_.empty()) {
    return false;
  }

  const size_t previous_size = next_frames_.size();
  // Change only the cursor and direction between preload calls so the same
  // LayoutState retains the first duplicate index.
  UpdateLayoutStateToFillPreloadBuffer(
      layout_state, layout_state.end_fill_cursor_.index_,
      layout_state.end_fill_cursor_.offset_, LayoutDirection::kLayoutToEnd);
  PreloadInternal(layout_state, kInvalidIndex, false, preload_buffer_count_);
  UpdateLayoutStateToFillPreloadBuffer(
      layout_state, layout_state.start_fill_cursor_.index_,
      layout_state.start_fill_cursor_.offset_, LayoutDirection::kLayoutToStart);
  PreloadInternal(layout_state, kInvalidIndex, false, preload_buffer_count_);

  // Skip existing frames and collect only holders added during preloading.
  size_t frame_index = 0;
  for (const auto& frame : next_frames_) {
    if (frame_index++ < previous_size) {
      continue;
    }
    if (auto* holder = GetItemHolderFromFrame(frame)) {
      list_children_helper_->AddChild(
          list_children_helper_->in_preload_children(), holder);
    }
  }

  return next_frames_.size() != previous_size;
}

/*
 * Sort the current frames by physical start position and save them for
 * anchor selection in the next pass. Then decide which holders to keep or
 * recycle and send the layout to the platform. Delegate to the base class
 * for batch rendering or platform view insertion.
 */
void CircularLinearLayoutManager::HandleLayoutOrScrollResult(
    LayoutState& layout_state, bool is_layout) {
  // Suppose the viewport shows [8, 9, 0, 1] with item 9 as the anchor.
  // Filling toward the end appends 9, 0, 1, then filling toward the start
  // appends 8. This leaves next_frames_ in the order [9, 0, 1, 8]. Sort by
  // physical start position to restore [8, 9, 0, 1] before saving to frames_.
  std::sort(
      next_frames_.begin(), next_frames_.end(),
      [](const Frame& lhs, const Frame& rhs) { return lhs.start < rhs.start; });
  frames_ = std::move(next_frames_);

  if (list_container_->enable_batch_render() ||
      list_container_->enable_insert_platform_view_operation()) {
    ListLayoutManager::HandleLayoutOrScrollResult(is_layout);
  } else {
    // The overridden predicate retains the occupied visible and preload window.
    RecycleOffScreenItemHolders();
    if (is_layout) {
      RecycleRemovedItemHolders();
    }
    ListAdapter* list_adapter = list_container_->list_adapter();
    list_children_helper_->ForEachChild(
        [this, list_adapter](ItemHolder* item_holder) {
          item_holder->UpdateLayoutToPlatform(
              content_size_, GetWidth(),
              list_adapter->GetItemElementDelegate(item_holder));
          return false;
        });
    list_container_->FlushPatching();
  }

  // A completed pass without duplicates allows the next conflict to be
  // reported.
  binding_conflict_reported_ =
      layout_state.duplicate_fill_index_ != kInvalidIndex;
  should_mark_initial_scroll_offset_ = false;
}

bool CircularLinearLayoutManager::IsInitialScrollOffset() const {
  return should_mark_initial_scroll_offset_ ||
         ListLayoutManager::IsInitialScrollOffset();
}

// Accumulate main-axis spans in data index order. Each prefix sum gives the
// item's start within the cycle. The final entry gives the total cycle span.
bool CircularLinearLayoutManager::BuildRelativeOffsetsInCycle(
    std::vector<float>& relative_offsets_in_cycle) const {
  const int data_count = list_container_->GetDataCount();
  relative_offsets_in_cycle.reserve(static_cast<size_t>(data_count) + 1);
  relative_offsets_in_cycle.assign(1, 0.f);
  for (int index = 0; index < data_count; ++index) {
    ItemHolder* holder = list_container_->GetItemHolderForIndex(index);
    if (!holder) {
      return false;
    }
    relative_offsets_in_cycle.push_back(
        relative_offsets_in_cycle.back() +
        list_orientation_helper_->GetDecoratedMeasurement(holder));
  }
  return data_count > 0 && std::isfinite(relative_offsets_in_cycle.back());
}

/*
 * If no previous frame is usable in the new viewport, derive the anchor
 * index and physical start from the new scroll offset. A valid previous
 * frame provides a physical reference. The current prefix sums give each
 * item's start within a cycle, with the final entry giving the cycle span.
 */
void CircularLinearLayoutManager::FindAnchorFromOffset(
    ListAnchorManager::AnchorInfo& out_anchor_info,
    const std::vector<float>& relative_offsets_in_cycle) const {
  const Frame* reference_frame = nullptr;
  for (const auto& frame : frames_) {
    if (GetItemHolderFromFrame(frame)) {
      reference_frame = &frame;
      break;
    }
  }
  const float cycle_span = relative_offsets_in_cycle.back();
  if (!reference_frame || cycle_span <= 0.f) {
    // Without a reference frame or a positive cycle span, start filling
    // from index 0 at the viewport start plus padding.
    UpdateAnchorInfo(
        out_anchor_info, 0,
        content_offset_ + list_orientation_helper_->GetStartAfterPadding());
    return;
  }
  const int reference_item_index =
      GetItemHolderFromFrame(*reference_frame)->index();
  /*
   * To find the start of the reference cycle, subtract the item's offset
   * within the cycle from its previous physical start.
   *
   * For 3 items spanning 20 units each, relative_offsets_in_cycle is
   * [0, 20, 40, 60]. In the old viewport [120, 160), frames_ contains item 1
   * at [120, 140) and item 2 at [140, 160). Both holders are still valid.
   * The new viewport [175, 215) overlaps neither frame. Use the first valid
   * frame as reference_frame. It starts at 120 and belongs to item 1.
   *
   * Physical coordinates
   * 100       120       140       160       180       200       220
   * |--- 0 ---|--- 1 ---|--- 2 ---|--- 0 ---|--- 1 ---|--- 2 ---|
   * |------ reference cycle ------|-------- next cycle ---------|
   *           ^                           ^
   *    reference frame           new viewport at 175
   *
   * Item 1 starts at 20 within its cycle, so the cycle starts at
   * 120 - 20 = 100. The new viewport's offset from this start is
   * 175 - (120 - 20) = 175 - 120 + 20 = 75.
   */
  const float offset_from_reference_cycle_start =
      content_offset_ - reference_frame->start +
      relative_offsets_in_cycle[reference_item_index];

  // The offset of 75 spans one full cycle of 60 plus 15 units. The viewport
  // therefore starts 15 units into the next cycle. The offset 15 falls in
  // item 0's interval [0, 20), so choose index 0 as the fill anchor.
  float viewport_offset_in_cycle =
      std::fmod(offset_from_reference_cycle_start, cycle_span);
  if (viewport_offset_in_cycle < 0.f) {
    // If the viewport starts before the reference cycle, add one cycle span
    // to bring the negative remainder back into the cycle.
    viewport_offset_in_cycle += cycle_span;
  }

  // Negative margins can make prefix sums decrease. Scan in data order
  // so that for [0, 100, 20, 120, 220], offset 50 selects item 0 before item 2.
  const auto next_offset_it = std::find_if(
      relative_offsets_in_cycle.begin(), relative_offsets_in_cycle.end(),
      [viewport_offset_in_cycle](float offset) {
        return offset > viewport_offset_in_cycle;
      });
  // N items have N + 1 prefix sums. The final entry marks the end of the
  // cycle, so the last data index is size() - 2.
  const int anchor_index = std::clamp(
      static_cast<int>(next_offset_it - relative_offsets_in_cycle.begin()) - 1,
      0, static_cast<int>(relative_offsets_in_cycle.size()) - 2);
  // Subtract the offset within the cycle from the viewport offset to get
  // the target cycle's physical start. Then add the anchor's relative start.
  UpdateAnchorInfo(out_anchor_info, anchor_index,
                   content_offset_ - viewport_offset_in_cycle +
                       relative_offsets_in_cycle[anchor_index]);
}

void CircularLinearLayoutManager::ReportDuplicateBinding(
    const ItemHolder* holder) {
  list_container_->list_delegate()->OnErrorOccurred(base::LynxError(
      error::E_COMPONENT_LIST_DUPLICATED_CELL,
      "enable-circular-layout skipped a duplicate binding for item-key '" +
          holder->item_key() + "' at index " + std::to_string(holder->index()) +
          ". One VDOM item can be bound to only one DOM node.",
      "Provide enough distinct items for the visible and preload ranges, "
      "reduce preload-buffer-count, or disable enable-circular-layout.",
      base::LynxErrorLevel::Error));
}

void CircularLinearLayoutManager::UpdateAnchorInfo(
    ListAnchorManager::AnchorInfo& anchor_info, int index,
    float start_offset) const {
  auto* item_holder = list_container_->GetItemHolderForIndex(index);
  if (item_holder) {
    anchor_info.valid_ = true;
    anchor_info.index_ = index;
    anchor_info.item_holder_ = item_holder;
    anchor_info.start_offset_ = start_offset;
    anchor_info.start_alignment_delta_ = start_offset - content_offset_;
  }
}

}  // namespace list
}  // namespace lynx

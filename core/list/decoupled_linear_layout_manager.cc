// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/list/decoupled_linear_layout_manager.h"

#include <algorithm>
#include <limits>
#include <unordered_set>
#include <vector>

#include "base/include/float_comparison.h"
#include "core/list/decoupled_list_container_impl.h"
#include "core/renderer/trace/renderer_trace_event_def.h"

namespace lynx {
namespace list {

LinearLayoutManager::LinearLayoutManager(ListContainerImpl* list_container_impl)
    : ListLayoutManager(list_container_impl) {}

void LinearLayoutManager::OnBatchLayoutChildren() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_BATCH_CHILDREN,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });

  OnPrepareForLayoutChildren();

  // Note: To avoid nested invoking OnBatchLayoutChildren,
  // StartInterceptListElementUpdated() and StopInterceptListElementUpdated()
  // need to be invoked at the begin or end of OnBatchLayoutChildren().
  list_container_->StartInterceptListElementUpdated();
  LayoutState layout_state;
  layout_state.latest_updated_content_offset_ = content_offset_;
  OnLayoutBefore(layout_state);

  // step 1. Update anchor info and layout all item_holders
  ListAnchorManager::AnchorInfo anchor_info;
  InitLayoutAndAnchor(anchor_info, kInvalidIndex);
  list_container_->list_event_manager()->SendAnchorDebugInfoIfNeeded(
      anchor_info);

  // step 2. Invoke batch render.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_BATCH_RENDER);
  LayoutInvalidItemHolder(0);
  UpdateOnScreenChildren();
  list_container_->list_adapter()->BindItemHolders(
      list_children_helper_->on_screen_children());
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 3. Invoke OnLayoutChildren after batch render.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_LAYOUT_CHILDREN_INTERNAL);
  OnLayoutChildrenInternal(anchor_info, layout_state);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 4. Handle layout result: recycle and update layout to platform.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_LAYOUT_AFTER);
  OnLayoutAfter(layout_state);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);
}

void LinearLayoutManager::OnLayoutChildren(
    bool is_component_finished /* = false */, int component_index /* = -1 */) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_LAYOUT_CHILDREN,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });

  if (!list_container_ || !list_children_helper_) {
    return;
  }

  OnPrepareForLayoutChildren();

  // Note: To avoid nested invoking OnLayoutChildren,
  // StartInterceptListElementUpdated() and StopInterceptListElementUpdated()
  // need to be invoked at the begin or end of OnLayoutChildren().
  list_container_->StartInterceptListElementUpdated();
  LayoutState layout_state;
  layout_state.latest_updated_content_offset_ = content_offset_;
  OnLayoutBefore(layout_state);

  // step 1. Update anchor info and layout all item_holders
  ListAnchorManager::AnchorInfo anchor_info;
  InitLayoutAndAnchor(anchor_info, component_index);
  list_container_->list_event_manager()->SendAnchorDebugInfoIfNeeded(
      anchor_info);

  // step 2. Fill after find anchor.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_LAYOUT_CHILDREN_INTERNAL);
  OnLayoutChildrenInternal(anchor_info, layout_state);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 3. Handle layout result: recycle and update layout to platform.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_LAYOUT_AFTER);
  OnLayoutAfter(layout_state);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);
}

void LinearLayoutManager::OnLayoutChildrenInternal(
    ListAnchorManager::AnchorInfo& anchor_info, LayoutState& layout_state) {
  // Handle empty data source.
  if (list_container_->GetDataCount() == 0) {
    content_size_ = GetTargetContentSize();
    // Reset content offset to 0.
    SetContentOffset(0.f);
    FlushContentSizeAndOffsetToPlatform(
        layout_state.latest_updated_content_offset_, true);
    layout_state.latest_updated_content_offset_ = content_offset_;
    // Note: need update on screen children.
    UpdateOnScreenChildren();
    return;
  }

  // step 1. Fill from anchor.
  if (anchor_info.valid_) {
    FillWithAnchor(layout_state, anchor_info);
  }

  // step 2. Update content size and offset
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_HANDLE_CONTENT_SIZE_AND_OFFSET);
  LayoutInvalidItemHolder(0);
  content_size_ = GetTargetContentSize();
  AdjustContentOffsetWithAnchor(anchor_info, content_offset_);

  // step 2.5 Update sticky items
  UpdateStickyItemsAfterLayout(anchor_info);
  FlushContentSizeAndOffsetToPlatform(
      layout_state.latest_updated_content_offset_, true);
  layout_state.latest_updated_content_offset_ = content_offset_;

  // The previous AdjustOffsetWithAnchor was called twice(the second one is
  // caused by sticky), so the scrolled value should be set only when both of
  // these calls have finished
  list_anchor_manager_->MarkScrolledInitialScrollIndex();
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 3. Handle Preload.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_HANDLE_PRELOAD_IF_NEED);
  UpdateOnScreenChildren();
  if (enable_preload_section_) {
    PreloadSectionOnNextFrame();
  } else {
    HandlePreloadIfNeeded(layout_state, anchor_info, true);
  }
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);
}

void LinearLayoutManager::HandlePreloadIfNeeded(
    LayoutState& layout_state, ListAnchorManager::AnchorInfo& anchor_info,
    bool from_layout) {
  if (ValidPreloadBufferCount() && Preload(layout_state)) {
    LayoutInvalidItemHolder(0);
    content_size_ = GetTargetContentSize();
    AdjustContentOffsetWithAnchor(anchor_info, content_offset_);
    FlushContentSizeAndOffsetToPlatform(
        layout_state.latest_updated_content_offset_, from_layout);
    layout_state.latest_updated_content_offset_ = content_offset_;
    // Note: need re-update on screen children after preload
    UpdateOnScreenChildren();
  }
}

void LinearLayoutManager::OnLayoutAfter(LayoutState& layout_state) {
  if (SupportsUpdateAnimation() &&
      list_container_->use_new_update_animation()) {
    // Logical layout is complete, but this pass's regular layout patches have
    // not been flushed. Capture POST state now and transfer ownership of
    // removed holders before the normal recycling path runs.
    list_container_->animation_manager()->AfterLayoutBeforeFlush();
  }
  HandleLayoutOrScrollResult(layout_state, true);
  if (SupportsUpdateAnimation() &&
      list_container_->use_new_update_animation()) {
    // The regular layout patches have been flushed. Start pending animations
    // now; AnimationManager then flushes the initial updates accumulated while
    // starting the batch.
    list_container_->animation_manager()->AfterFlush();
  }
  // Send layout events.
  // Note: Events has to be called after StopInterceptListElementUpdated to
  // avoid reenter in worklet
  list_container_->StopInterceptListElementUpdated();
  float scroll_delta = content_offset_ - last_content_offset_;
  last_content_offset_ = content_offset_;
  list_container_->list_event_manager()->RecordVisibleItemIfNeeded(false);
  EventSource event_source = list_container_->has_valid_diff()
                                 ? EventSource::kDiff
                                 : EventSource::kLayout;
  SendLayoutCompleteEvent();
  SendScrollEvents(scroll_delta, content_offset_, event_source);
  list_container_->ClearValidDiff();
}

void LinearLayoutManager::HandleLayoutOrScrollResult(LayoutState& layout_state,
                                                     bool is_layout) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              LINEAR_LAYOUT_MANAGER_HANDLE_LAYOUT_OR_SCROLL,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (list_container_->enable_batch_render() ||
      list_container_->enable_insert_platform_view_operation()) {
    ListLayoutManager::HandleLayoutOrScrollResult(is_layout);
  } else {
    // No Batch Render.
    ListAdapter* list_adapter = list_container_->list_adapter();
    // 1. Recycle off-screen or off-preload's item holder.
    if (!ValidPreloadBufferCount()) {
      // No preload case.
      RecycleOffScreenItemHolders();
    } else if (layout_state.ValidPreload()) {
      // valid preload case.
      if (layout_state.preload_min_index_ != kInvalidIndex) {
        RecycleOffPreloadItemHolders(false, layout_state.preload_min_index_);
      }
      if (layout_state.preload_max_index_ != kInvalidIndex) {
        RecycleOffPreloadItemHolders(true, layout_state.preload_max_index_);
      }
    }
    if (is_layout) {
      // 2. Recycle all removed child.
      RecycleRemovedItemHolders();
    }
    // 3. Update layout info to platform.
    list_children_helper_->ForEachChild(
        [this, list_adapter](ItemHolder* item_holder) {
          item_holder->UpdateLayoutToPlatform(
              content_size_, GetWidth(),
              list_adapter->GetItemElementDelegate(item_holder));
          return false;
        });
    list_container_->FlushPatching();
  }
}

void LinearLayoutManager::PreloadSectionOnNextFrame() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_PRELOAD_SECTION);
  if (list_container_ &&
      list_container_->need_preload_section_on_next_frame()) {
    list_container_->list_delegate()->RequestNextFrame();
  }
}

void LinearLayoutManager::PreloadSection() {
  if (list_container_ &&
      list_container_->need_preload_section_on_next_frame()) {
    LayoutState layout_state;
    PreloadSection(layout_state);
  }
}

/**
 * @description: The main linear layout fill steps are as follows:
 *
 * step 1. Fill to end: From anchor's index and coordinate, calculate
 * available space to end, then try to render children to fill all available
 * space.
 *
 * step 2. Fill to start: From anchor's index and coordinate,
 * calculate available space to start. Considering if has remaining space that
 * not be filled in step2, we also add it to available space, then try to render
 * children to fill.
 *
 * step 3. Fill extra: Considering if has remaining space in
 * step3 but not in step2, we also needs render children to end again to fill
 * all remaining space.
 */
void LinearLayoutManager::FillWithAnchor(
    LayoutState& layout_state,
    const ListAnchorManager::AnchorInfo& anchor_info) {
  // step1. Fill to end from anchor_info's index
  float extra_for_start = list_orientation_helper_->GetStartAfterPadding();
  float extra_for_end = list_orientation_helper_->GetEndPadding();
  UpdateLayoutStateToFillEnd(layout_state, anchor_info);
  layout_state.extra_ = extra_for_end;
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_FILL_ANCHOR_END,
                    "anchor_index", std::to_string(anchor_info.index_));
  Fill(layout_state);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step2. Fill to start from anchor_info's index - 1
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_FILL_ANCHOR_START);
  if (layout_state.available_ > 0.f) {
    extra_for_start += layout_state.available_;
  }
  layout_state.extra_ = extra_for_start;
  UpdateLayoutStateToFillStart(layout_state, anchor_info);
  Fill(layout_state);
  // Record the min laid out index after this fill.
  layout_state.min_layout_chunk_index_ = layout_state.next_bind_index_;
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step3. Fill extra from anchor index instead of the index which is recorded
  // after filling to end, which can avoid the situation that the available
  // space calculated incorrectly.
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_FILL_ANCHOR_EXTRA);
  if (layout_state.available_ > 0.f) {
    layout_state.extra_ = layout_state.available_;
    UpdateLayoutStateToFillEnd(layout_state, anchor_info);
    Fill(layout_state);
  }
}

/**
 * @description: This function can be used in OnLayoutChildren() or
 * ScrollByInternal(), and the main steps of preloading are as follows:
 *
 * step 1. Find first or last visible item holder according to on screen
 * children.
 *
 * step 2. Update layout state, calculate target index and preload to start
 * or end.
 */
bool LinearLayoutManager::Preload(LayoutState& layout_state) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LIST_PRELOAD,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  const auto& on_screen_children = list_children_helper_->on_screen_children();
  layout_state.ResetPreloadIndex();
  list_children_helper_->ClearInPreloadChildren();
  if (on_screen_children.empty()) {
    DLIST_LOGE("LinearLayoutManager::Preload: empty on screen children");
  } else {
    const auto* first_visible_item_holder = *(on_screen_children.cbegin());
    const auto* last_visible_item_holder = *(on_screen_children.crbegin());
    if (!first_visible_item_holder || !last_visible_item_holder) {
      DLIST_LOGE(
          "LinearLayoutManager::Preload: visible item holder is nullptr");
    } else {
      const ItemHolderSet& in_preload_children =
          list_children_helper_->in_preload_children();
      int first_visible_index = first_visible_item_holder->index();
      int last_visible_index = last_visible_item_holder->index();
      int start_index = first_visible_index +
                        static_cast<int32_t>(LayoutDirection::kLayoutToStart);
      int end_index = last_visible_index +
                      static_cast<int32_t>(LayoutDirection::kLayoutToEnd);
      int target_start_index = GetTargetIndexForPreloadBuffer(
          start_index, LayoutDirection::kLayoutToStart);
      int target_end_index = GetTargetIndexForPreloadBuffer(
          end_index, LayoutDirection::kLayoutToEnd);
      // Fill to end for preload
      TRACE_EVENT_BEGIN(
          LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_HANDLE_PRELOAD_TO_END,
          "info",
          base::FormatString("[%d -> %d]", end_index, target_end_index));
      DLIST_LOGD(
          "LinearLayoutManager::Preload: preload to end, "
          "last_visible_index = "
          << last_visible_index << ", preload range = [" << end_index << " -> "
          << target_end_index << "]");
      if (end_index != kInvalidIndex && target_end_index != kInvalidIndex &&
          end_index <= target_end_index) {
        UpdateLayoutStateToFillPreloadBuffer(
            layout_state, end_index,
            list_orientation_helper_->GetDecoratedEnd(last_visible_item_holder),
            LayoutDirection::kLayoutToEnd);
        // Fill preload buffer item holders
        PreloadInternal(layout_state, target_end_index);
        layout_state.preload_max_index_ = target_end_index;
        for (int i = end_index; i <= target_end_index; ++i) {
          list_children_helper_->AddChild(
              in_preload_children, list_container_->GetItemHolderForIndex(i));
        }
      }
      TRACE_EVENT_END(LYNX_TRACE_CATEGORY);
      // Fill to start for preload
      TRACE_EVENT(
          LYNX_TRACE_CATEGORY, LIST_PRE_RENDER_OFF_SCREEN_UPPER_ELEMENT, "info",
          base::FormatString("[%d -> %d]", start_index, target_start_index));
      DLIST_LOGD(
          "LinearLayoutManager::Preload: preload to start, "
          "first_visible_index = "
          << first_visible_index << ", preload range = [" << start_index
          << " -> " << target_start_index << "]");
      if (start_index != kInvalidIndex && target_start_index != kInvalidIndex &&
          target_start_index <= start_index) {
        UpdateLayoutStateToFillPreloadBuffer(
            layout_state, start_index,
            list_orientation_helper_->GetDecoratedStart(
                first_visible_item_holder),
            LayoutDirection::kLayoutToStart);
        // Fill preload buffer item holders
        PreloadInternal(layout_state, target_start_index);
        // Record the min laid out index after this fill.
        layout_state.min_layout_chunk_index_ = layout_state.next_bind_index_;
        layout_state.preload_min_index_ = target_start_index;
        for (int i = target_start_index; i <= start_index; ++i) {
          list_children_helper_->AddChild(
              in_preload_children, list_container_->GetItemHolderForIndex(i));
        }
      }
    }
  }
  return layout_state.preload_max_index_ != kInvalidIndex ||
         layout_state.preload_min_index_ != kInvalidIndex;
}

/*
 * Resume preloading at the index and offset in layout_state. HasMore first
 * checks that the index is in bounds.
 * If max_chunk_count is negative, stop after processing the target index.
 * For example, preloading from 6 to 8 visits 6, 7, and 8.
 * Otherwise, preload at most max_chunk_count chunks. In a single-column
 * circular list of 10 items, a limit of 2 starting at index 9 visits 9 and 0.
 * LayoutChunk advances the index. This loop advances the main-axis offset by
 * the space each chunk consumes in the layout direction.
 */
void LinearLayoutManager::PreloadInternal(LayoutState& layout_state,
                                          int target_index,
                                          bool preload_section /* = false */,
                                          int max_chunk_count /* = -1 */) {
  int remaining_chunk_count = max_chunk_count;
  // Keep the result local so a nested call during synchronous binding cannot
  // overwrite the outer call's result.
  LayoutChunkResult result;
  while (HasMore(layout_state, target_index, remaining_chunk_count)) {
    result.Reset();
    LayoutChunk(result, layout_state, preload_section);
    if (result.finished_) {
      // Stop before advancing the offset or counting this chunk.
      break;
    }
    layout_state.next_layout_offset_ +=
        result.consumed_ * static_cast<int32_t>(layout_state.layout_direction_);
    if (remaining_chunk_count >= 0) {
      --remaining_chunk_count;
    }
  }
}

/**
 * @description: Recycle all item holders out of preload buffer
 */
void LinearLayoutManager::RecycleOffPreloadItemHolders(bool recycle_to_end,
                                                       int target_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_RECYCLE_PRELOAD_ITEM);
  if (target_index != kInvalidIndex) {
    list_children_helper_->ForEachChild(
        [this, target_index, recycle_to_end,
         use_new_update_animation =
             list_container_->use_new_update_animation()](
            ItemHolder* item_holder) {
          if (item_holder) {
            const int index = item_holder->index();
            const bool outside_preload_buffer =
                recycle_to_end ? index > target_index : index < target_index;
            // TODO: Honor recyclable() regardless of the animation mode.
            // When new update animations are disabled, the condition below
            // bypasses ShouldRecycleItemHolder() and can recycle non-recyclable
            // items outside the preload buffer.
            if (outside_preload_buffer &&
                // TODO: Temporarily gate ShouldRecycleItemHolder with
                // use_new_update_animation. Remove this gate on the develop
                // branch.
                (!use_new_update_animation ||
                 ShouldRecycleItemHolder(item_holder)) &&
                ShouldRecycleStickyItemHolder(item_holder)) {
              list_container_->list_adapter()->RecycleItemHolder(item_holder);
            }
          }
          return false;
        });
  }
}

/**
 * @description: Calculate target index with start index and preload
 * buffer count
 */
int LinearLayoutManager::GetTargetIndexForPreloadBuffer(
    int start_index, LayoutDirection layout_direction) {
  const int data_count = list_container_->GetDataCount();
  int target_index = kInvalidIndex;
  if (start_index >= 0 && start_index < data_count) {
    target_index = layout_direction == LayoutDirection::kLayoutToEnd
                       ? start_index + preload_buffer_count_ - 1
                       : start_index - preload_buffer_count_ + 1;
    target_index = std::max(0, std::min(target_index, data_count));
  }
  return target_index;
}

/**
 * @description: The main handling scroll steps are as follows:
 * step 1. Update anchor info in scroll using the latest content offset.
 *
 * step 2. Fill from anchor item holder.
 *
 * step 3. Update content offset and size: After filling, we
 * need calculate new content offset and content size.
 *
 * step 4. Handle sticky /
 * Recycle / Flush: Handle sticky, recycle ItemHolder out of list's visible
 * range, and flush children's layout infos to platform in OnLayoutCompleted.
 */
std::optional<float> LinearLayoutManager::ScrollByDelta(float delta) {
  if (!std::isfinite(delta) || !list_container_ || !list_children_helper_ ||
      !list_orientation_helper_) {
    return std::nullopt;
  }
  const float viewport = list_orientation_helper_->GetMeasurement();
  if (!std::isfinite(viewport) || viewport <= 0) return std::nullopt;
  if (delta == 0 || list_container_->GetDataCount() == 0) return 0.f;

  auto* adapter = list_container_->list_adapter();
  // Keep a measured item in the overlapping viewport while filling. A large
  // jump to an estimated offset can otherwise discard every valid anchor.
  const double step_limit = std::max(1.f, viewport / 2.f);
  double remaining = delta;
  double consumed = 0;
  while (remaining != 0) {
    const float step =
        static_cast<float>(std::clamp(remaining, -step_limit, step_limit));
    const float before = content_offset_;
    const float target = ClampContentOffsetToEdge(before + step, content_size_);
    if (target == before) break;
    auto* anchor = list_children_helper_->GetFirstChild(
        list_children_helper_->on_screen_children(),
        [this, adapter](const ItemHolder* item) {
          return !adapter->IsDirty(item) && !adapter->IsBinding(item) &&
                 adapter->GetItemElementDelegate(item) &&
                 CanItemHolderBeAnchor(item);
        });
    if (!anchor) return std::nullopt;
    const auto key = anchor->item_key();
    const int index = anchor->index();
    const float anchor_before = list_orientation_helper_->GetStart(anchor);
    ScrollByInternal(target, before, false);
    if (!list_container_->AreOnScreenItemsReady()) return std::nullopt;
    // Callbacks may update data; never dereference a stale ItemHolder.
    anchor = list_container_->GetItemHolderForIndex(index);
    if (!anchor || anchor->item_key() != key) return std::nullopt;
    // Measuring newly bound items can adjust the global content offset. Only
    // the displacement of the retained anchor is scrolling consumption.
    const float anchor_after = list_orientation_helper_->GetStart(anchor);
    const float moved =
        (content_offset_ - before) - (anchor_after - anchor_before);
    // Absorb float rounding relative to the anchor's viewport-local position.
    const float tolerance =
        std::max(1e-6f, 2.f * std::numeric_limits<float>::epsilon() *
                            std::max(std::abs(anchor_before - before),
                                     std::abs(anchor_after - content_offset_)));
    const float bounded =
        moved != 0 && std::abs(moved - step) <= tolerance
            ? step
            : std::clamp(moved, std::min(0.f, step), std::max(0.f, step));
    consumed += bounded;
    // A short step reached an edge; also stop if |remaining| cannot shrink.
    if (bounded != step || remaining - step == remaining) break;
    remaining -= step;
  }
  return static_cast<float>(consumed);
}

bool LinearLayoutManager::InitScrollAnchor(
    ListAnchorManager::AnchorInfo& anchor_info) {
  UpdateOnScreenChildren();
  const auto& on_screen_children = list_children_helper_->on_screen_children();
  if (on_screen_children.empty()) {
    DLIST_LOGE(
        "LinearLayoutManager::ScrollByInternal: empty on screen children");
    anchor_info.Reset();
    return false;
  }
  UpdateScrollAnchorInfo(anchor_info, on_screen_children, content_offset_);
  if (!anchor_info.valid_) {
    DLIST_LOGE(
        "LinearLayoutManager::ScrollByInternal: null anchor item holder");
  }
  return anchor_info.valid_;
}

void LinearLayoutManager::ScrollByInternal(float content_offset,
                                           float original_offset,
                                           bool from_platform) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_SCROLL_BY_INTERNAL,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!list_container_ || !list_children_helper_) {
    return;
  }
  list_container_->StartInterceptListElementUpdated();

  // step1. Update anchor info in scroll.
  LayoutState layout_state;
  layout_state.latest_updated_content_offset_ =
      from_platform ? content_offset : content_offset_;
  content_offset_ = content_offset;

  OnScrollBefore();

  // Subclasses can reposition the anchor when the previous window is entirely
  // offscreen and still reuse the scroll update and cleanup steps below.
  ListAnchorManager::AnchorInfo anchor_info;
  if (!InitScrollAnchor(anchor_info)) {
    list_container_->StopInterceptListElementUpdated();
    return;
  }

  // step 2. Fill
  FillWithAnchor(layout_state, anchor_info);

  // step 3. Update content size and offset
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    FLUSH_CONTENT_SIZE_AND_OFFSET_TO_PLATFORM);
  LayoutInvalidItemHolder(
      layout_state.min_layout_chunk_index_ -
      static_cast<int32_t>(LayoutDirection::kLayoutToStart));
  content_size_ = GetTargetContentSize();
  AdjustContentOffsetWithAnchor(anchor_info,
                                layout_state.latest_updated_content_offset_);
  FlushContentSizeAndOffsetToPlatform(
      layout_state.latest_updated_content_offset_, false);
  layout_state.latest_updated_content_offset_ = content_offset_;
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 3.5. Handle sticky.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_UPDATE_STICKY_ITEMS);
  if (list_container_->compose_scroll_managed()) {
    const float anchor_screen_before =
        list_orientation_helper_->GetStart(anchor_info.item_holder_) -
        content_offset_;
    if (UpdateStickyItemsAfterLayout(anchor_info)) {
      if (base::FloatsNotEqual(
              list_orientation_helper_->GetStart(anchor_info.item_holder_) -
                  content_offset_,
              anchor_screen_before)) {
        anchor_info.start_offset_ =
            list_orientation_helper_->GetStart(anchor_info.item_holder_);
        anchor_info.start_alignment_delta_ =
            anchor_info.start_offset_ - content_offset_;
        FillWithAnchor(layout_state, anchor_info);
        LayoutInvalidItemHolder(0);
        content_size_ = GetTargetContentSize();
        AdjustContentOffsetWithAnchor(anchor_info, content_offset_);
        UpdateStickyItemsAfterLayout(anchor_info);
      }
      layout_state.latest_updated_content_offset_ = content_offset_;
    }
  } else {
    UpdateStickyItems();
  }
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 4. Handle preload
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY,
                    LINEAR_LAYOUT_MANAGER_HANDLE_PRELOAD_IF_NEED);
  UpdateOnScreenChildren();
  HandlePreloadIfNeeded(layout_state, anchor_info, false);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  // step 5. Handle scroll result.
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_ON_SCROLL_AFTER);
  OnScrollAfter(layout_state, original_offset);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);
}

void LinearLayoutManager::OnScrollAfter(LayoutState& layout_state,
                                        float original_offset) {
  HandleLayoutOrScrollResult(layout_state, false);
  // Send scroll event
  // Events has to be called after StopInterceptListElementUpdated to avoid
  // reenter in worklet
  list_container_->StopInterceptListElementUpdated();
  float scroll_delta = content_offset_ - last_content_offset_;
  last_content_offset_ = content_offset_;
  SendScrollEvents(scroll_delta, original_offset, EventSource::kScroll);
}

void LinearLayoutManager::UpdateScrollAnchorInfo(
    ListAnchorManager::AnchorInfo& anchor_info,
    const ItemHolderSet& on_screen_children, const float content_offset) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              LINEAR_LAYOUT_MANAGER_UPDATE_SCROLL_ANCHOR_INFO);
  ItemHolder* first_visible_item_holder = list_children_helper_->GetFirstChild(
      on_screen_children,
      [this, list_adapter = list_container_->list_adapter()](
          const ItemHolder* item_holder) {
        return !list_adapter->IsDirty(item_holder) &&
               list_adapter->GetItemElementDelegate(item_holder) &&
               CanItemHolderBeAnchor(item_holder);
      });
  ItemHolder* last_visible_item_holder = list_children_helper_->GetLastChild(
      on_screen_children,
      [this, list_adapter = list_container_->list_adapter()](
          const ItemHolder* item_holder) {
        return !list_adapter->IsDirty(item_holder) &&
               list_adapter->GetItemElementDelegate(item_holder) &&
               CanItemHolderBeAnchor(item_holder);
      });
  ItemHolder* anchor_item_holder = nullptr;
  if (!first_visible_item_holder || !last_visible_item_holder) {
    anchor_item_holder = list_children_helper_->GetFirstChild(
        on_screen_children, [this](const ItemHolder* item_holder) {
          return base::FloatsLargerOrEqual(
                     list_orientation_helper_->GetStart(item_holder),
                     content_offset_) &&
                 CanItemHolderBeAnchor(item_holder);
        });
    if (!anchor_item_holder) {
      anchor_item_holder = *(on_screen_children.begin());
    }
  } else {
    anchor_item_holder = first_visible_item_holder;
  }
  if (anchor_item_holder) {
    anchor_info.item_holder_ = anchor_item_holder;
    anchor_info.index_ = anchor_item_holder->index();
    anchor_info.start_offset_ =
        list_orientation_helper_->GetStart(anchor_item_holder);
    anchor_info.start_alignment_delta_ =
        anchor_info.start_offset_ - content_offset;
    anchor_info.valid_ = true;
  } else {
    anchor_info.valid_ = false;
  }
}

void LinearLayoutManager::LayoutInvalidItemHolder(int first_invalid_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_LAYOUT_INVALID_ITEM,
              "first_invalid_index", std::to_string(first_invalid_index));
  if (!list_container_ || !list_children_helper_ || first_invalid_index < 0 ||
      first_invalid_index >= list_container_->GetDataCount()) {
    return;
  }
  float offset = 0.f;
  list_children_helper_->ForEachChild(
      [this, &offset, first_invalid_index](ItemHolder* item_holder) {
        if (item_holder->index() >= first_invalid_index) {
          item_holder->SetOrientation(orientation());
          if (item_holder->index() > 0) {
            item_holder->SetMainAxisGap(main_axis_gap_);
          } else {
            // A reused holder may still carry the gap between cycles.
            item_holder->SetMainAxisGap(0.f);
            offset += list_orientation_helper_->GetStartAfterPadding();
          }
          offset += item_holder->main_axis_gap();
          float main_axis = 0.f, cross_axis = 0.f;
          main_axis =
              offset +
              list_orientation_helper_->GetItemHolderMainMargin(item_holder);
          cross_axis = list_orientation_helper_->GetStartAfterPaddingInOther();
          if (orientation_ == Orientation::kVertical) {
            item_holder->UpdateLayoutFromManager(cross_axis, main_axis);
          } else {
            item_holder->UpdateLayoutFromManager(main_axis, cross_axis);
          }
        }
        offset = list_orientation_helper_->GetDecoratedEnd(item_holder);
        return false;
      });
}

float LinearLayoutManager::GetTargetContentSize() {
  // Note: content size == padding top + sum of children's height + padding
  // bottom
  if (!list_container_ || !list_orientation_helper_) {
    return 0.f;
  }
  if (list_container_->list_adapter()->GetDataCount() == 0) {
    return list_container_->RoundValueToPixelGrid(
        list_orientation_helper_->GetStartAfterPadding() +
        list_orientation_helper_->GetEndPadding());
  } else {
    int last_element_index =
        list_container_->list_adapter()->GetDataCount() - 1;
    // Last ItemHolder's end + list's padding-bottom or padding-right
    return list_container_->RoundValueToPixelGrid(
        list_orientation_helper_->GetDecoratedEnd(
            list_container_->GetItemHolderForIndex(last_element_index)) +
        list_orientation_helper_->GetEndPadding());
  }
}

// Render and layout one ItemHolder, GridLayoutManager overrides this function
// to render column-count ItemHolders or a full-span ItemHolder.
void LinearLayoutManager::LayoutChunk(LayoutChunkResult& result,
                                      LayoutState& layout_state,
                                      bool preload_section) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_LAYOUT_CHUNK, "index",
              base::FormatString("%d", layout_state.next_bind_index_));
  if (!list_container_ || !list_children_helper_ || !list_orientation_helper_) {
    result.consumed_ = 0.f;
    return;
  }
  int index = layout_state.next_bind_index_;
  ItemHolder* item_holder = list_container_->GetItemHolderForIndex(index);
  if (item_holder) {
    list_container_->list_adapter()->BindItemHolder(item_holder, index,
                                                    preload_section);
    result.consumed_ =
        list_orientation_helper_->GetDecoratedMeasurement(item_holder);
    LayoutSingleItemHolder(item_holder, layout_state, result.consumed_);
  }
  layout_state.next_bind_index_ +=
      static_cast<int32_t>(layout_state.layout_direction_);
}

void LinearLayoutManager::LayoutSingleItemHolder(
    ItemHolder* item_holder, const LayoutState& layout_state, float consumed,
    bool update_animation) {
  float left = 0.f, top = 0.f;
  if (orientation_ == Orientation::kVertical) {
    // vertical
    left = list_orientation_helper_->GetStartAfterPaddingInOther() +
           item_holder->GetMargin(FrameDirection::kLeft);
    if (layout_state.layout_direction_ == LayoutDirection::kLayoutToEnd) {
      // fill to end
      top = layout_state.next_layout_offset_ +
            item_holder->GetMargin(FrameDirection::kTop);
    } else {
      // fill to start
      top = layout_state.next_layout_offset_ - consumed +
            item_holder->main_axis_gap() +
            item_holder->GetMargin(FrameDirection::kTop);
    }
  } else {
    // horizontal
    top = list_orientation_helper_->GetStartAfterPaddingInOther() +
          item_holder->GetMargin(FrameDirection::kTop);
    if (layout_state.layout_direction_ == LayoutDirection::kLayoutToEnd) {
      // fill to end
      left = layout_state.next_layout_offset_ +
             item_holder->GetMargin(FrameDirection::kLeft);
    } else {
      // fill to start
      left = layout_state.next_layout_offset_ - consumed +
             item_holder->main_axis_gap() +
             item_holder->GetMargin(FrameDirection::kLeft);
    }
  }
  if (update_animation) {
    item_holder->UpdateLayoutFromManager(left, top);
  } else {
    // Repositioning the same holder as the list wraps should not trigger a
    // data update animation.
    item_holder->SetLeft(left);
    item_holder->SetTop(top);
  }
}

// Update layout state to fill to start, GridLayoutManager overrides this
// function to handle LayoutState by it self.
void LinearLayoutManager::UpdateLayoutStateToFillStart(
    LayoutState& layout_state,
    const ListAnchorManager::AnchorInfo& anchor_info) {
  // anchor_info.coordinate_ is the top value of anchor item holder, which is
  // including main axis gap. For example, item_holder's height == 100 and
  // main_axis_gap == 10, the top value of item_holder_1 is 110.
  float main_axis_gap = anchor_info.item_holder_
                            ? anchor_info.item_holder_->main_axis_gap()
                            : 0.f;
  float offset = anchor_info.start_offset_ - main_axis_gap;
  int index = anchor_info.index_ +
              static_cast<int32_t>(LayoutDirection::kLayoutToStart);
  // Update layout state.
  layout_state.available_ = offset - content_offset_ -
                            list_orientation_helper_->GetStartAfterPadding();
  layout_state.next_bind_index_ = index;
  layout_state.next_layout_offset_ = offset;
  layout_state.layout_direction_ = LayoutDirection::kLayoutToStart;
}

// Update layout state to fill to end, GridLayoutManager overrides this function
// to handle LayoutState by it self.
void LinearLayoutManager::UpdateLayoutStateToFillEnd(
    LayoutState& layout_state,
    const ListAnchorManager::AnchorInfo& anchor_info) {
  float offset = anchor_info.start_offset_;
  int index = anchor_info.index_;
  // Update layout state.
  layout_state.available_ =
      list_orientation_helper_->GetEndAfterPadding() + content_offset_ - offset;
  layout_state.next_bind_index_ = index;
  layout_state.next_layout_offset_ = offset;
  layout_state.layout_direction_ = LayoutDirection::kLayoutToEnd;
}

// Update layout state to fill preload buffer
void LinearLayoutManager::UpdateLayoutStateToFillPreloadBuffer(
    LayoutState& layout_state, int index, float offset,
    LayoutDirection layout_direction) {
  layout_state.next_bind_index_ = index;
  layout_state.next_layout_offset_ = offset;
  layout_state.layout_direction_ = layout_direction;
}

// Try to render as many ItemHolders as possible to fill the specified available
// area. The filling's direction, start index, start coordinate and the size
// of the available area are specified by the LayoutState.
void LinearLayoutManager::Fill(LayoutState& layout_state) {
  float remaining = layout_state.available_ + layout_state.extra_;
  // Keep the result local because synchronous binding can call Fill on
  // another list before this call returns.
  LayoutChunkResult result;
  while (HasMore(layout_state.next_bind_index_, remaining)) {
    result.Reset();
    LayoutChunk(result, layout_state);
    if (result.finished_) {
      break;
    }
    layout_state.next_layout_offset_ +=
        result.consumed_ * static_cast<int32_t>(layout_state.layout_direction_);
    layout_state.available_ -= result.consumed_;
    remaining -= result.consumed_;
  }
}

// Return whether list has more available space and data source to fill.
bool LinearLayoutManager::HasMore(int next_bind_index, float remaining) const {
  return base::FloatsLarger(remaining, 0.f) && list_container_ &&
         next_bind_index >= 0 &&
         next_bind_index < list_container_->GetDataCount();
}

// Check the data index first, then use the remaining chunk count or the
// target index to decide whether to continue preloading.
bool LinearLayoutManager::HasMore(const LayoutState& layout_state,
                                  int target_index,
                                  int remaining_chunk_count) const {
  const int next_bind_index = layout_state.next_bind_index_;
  if (next_bind_index < 0 ||
      next_bind_index >= list_container_->GetDataCount()) {
    return false;
  }
  if (remaining_chunk_count >= 0) {
    return remaining_chunk_count > 0;
  }
  if (layout_state.layout_direction_ == LayoutDirection::kLayoutToEnd) {
    return next_bind_index <= target_index;
  } else {
    return next_bind_index >= target_index;
  }
}

void LinearLayoutManager::PreloadSection(LayoutState& layout_state) {
  if (!enable_preload_section_) {
    return;
  }
  const auto& on_screen_children = list_children_helper_->on_screen_children();
  if (on_screen_children.empty()) {
    DLIST_LOGE("LinearLayoutManager::PreloadSection: empty on screen children");
  } else {
    const auto* first_visible_item_holder = *(on_screen_children.cbegin());
    const auto* last_visible_item_holder = *(on_screen_children.crbegin());
    if (!first_visible_item_holder || !last_visible_item_holder) {
      DLIST_LOGE(
          "LinearLayoutManager::PreloadSection: visible item holder is "
          "nullptr");
    } else {
      int first_visible_index = first_visible_item_holder->index();
      int last_visible_index = last_visible_item_holder->index();
      int start_index = first_visible_index +
                        static_cast<int32_t>(LayoutDirection::kLayoutToStart);
      int end_index = last_visible_index +
                      static_cast<int32_t>(LayoutDirection::kLayoutToEnd);
      const int data_count = list_container_->GetDataCount();
      int target_end_index = end_index;
      int section_count = last_visible_index - first_visible_index + 1;
      if (section_count <= 0) {
        DLIST_LOGE("LinearLayoutManager::PreloadSection: invalid section count "
                   << section_count);
        return;
      }
      while (end_index >= 0 && end_index < data_count &&
             last_visible_item_holder) {
        target_end_index = std::min(end_index + section_count, data_count - 1);
        TRACE_EVENT(
            LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_PRELOAD_SECTION_TO_END,
            "info",
            base::FormatString("[%d -> %d]", end_index, target_end_index));
        UpdateLayoutStateToFillPreloadBuffer(
            layout_state, end_index,
            list_orientation_helper_->GetDecoratedEnd(last_visible_item_holder),
            LayoutDirection::kLayoutToEnd);
        // Fill preload section item holders
        PreloadInternal(layout_state, target_end_index, true);
        // Recycle
        RecycleOffScreenItemHolders();
        last_visible_item_holder =
            list_container_->GetItemHolderForIndex(target_end_index);
        end_index = target_end_index + 1;
      }
      int target_start_index = start_index;
      while (start_index >= 0 && start_index < data_count &&
             first_visible_item_holder) {
        target_start_index = std::max(start_index - section_count, 0);
        TRACE_EVENT(
            LYNX_TRACE_CATEGORY, LINEAR_LAYOUT_MANAGER_PRELOAD_SECTION_TO_START,
            "info",
            base::FormatString("[%d -> %d]", start_index, target_start_index));
        UpdateLayoutStateToFillPreloadBuffer(
            layout_state, start_index,
            list_orientation_helper_->GetDecoratedStart(
                first_visible_item_holder),
            LayoutDirection::kLayoutToStart);
        // Fill preload section item holders
        PreloadInternal(layout_state, target_start_index, true);
        // Recycle
        RecycleOffScreenItemHolders();
        first_visible_item_holder =
            list_container_->GetItemHolderForIndex(target_start_index);
        start_index = target_start_index - 1;
      }
    }
  }
}

#if ENABLE_TRACE_PERFETTO
void LinearLayoutManager::UpdateTraceDebugInfo(TraceEvent* event) const {
  ListLayoutManager::UpdateTraceDebugInfo(event);
  auto* list_type_info = event->add_debug_annotations();
  list_type_info->set_name("list_type");
  list_type_info->set_string_value("single");
}
#endif

}  // namespace list
}  // namespace lynx

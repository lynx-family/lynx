// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/list/decoupled_list_anchor_manager.h"

#include <algorithm>

#include "core/list/decoupled_list_container_impl.h"
#include "core/list/decoupled_list_layout_manager.h"

namespace lynx {
namespace list {

ListAnchorManager::ListAnchorManager(ListLayoutManager* list_layout_manager)
    : list_layout_manager_(list_layout_manager) {}

// Update anchor info when layout children.
void ListAnchorManager::RetrieveAnchorInfoBeforeLayout(
    AnchorInfo& anchor_info, int finishing_binding_index) {
  // 1. Try find anchor from pending data, include initial-scroll-index or
  // non-smooth scroll target.
  if (FindAnchorFromPendingData(anchor_info)) {
    DLIST_LOGI("[" << list_container_
                   << "] Find anchor info from pending data.");
    return;
  }
  // 2. Try find anchor from children.
  DLIST_LOGI("[" << list_container_
                 << "] Find anchor info from existing children.");
  FindAnchorFromChildren(anchor_info, finishing_binding_index);
}

/*
 * Choose an anchor before the next layout pass of a circular list. The caller
 * uses each item's previous Frame to identify visible items and orders
 * visible_holders by physical position along the main axis, e.g., [8, 9, 0, 1].
 * If an item finished binding and triggered this layout, pass its index as
 * finishing_binding_index. Otherwise, pass kInvalidIndex. Store the anchor
 * in anchor_info for the subsequent fill.
 *
 * Check initial-scroll-index and any non-smooth scroll target first. For
 * example, look up a pending target of 2 by data index even if item 2 was
 * offscreen in the previous pass. Use the binding states of visible items
 * only when no target is pending. The circular layout computes the physical
 * coordinates and handles the fallback if no anchor is found.
 */
void ListAnchorManager::RetrieveAnchorInfoBeforeLayoutForCircular(
    AnchorInfo& anchor_info, int finishing_binding_index,
    const std::vector<ItemHolder*>& visible_holders) {
  // Clear the previous anchor and its coordinates before choosing a new one.
  anchor_info.Reset();
  if (FindAnchorFromPendingData(anchor_info)) {
    // A pending target ends the search even if its holder is unavailable.
    return;
  }
  FindAnchorFromChildrenForCircular(anchor_info, finishing_binding_index,
                                    visible_holders);
}

/*
 * Both regular and circular layouts check for a pending scroll request before
 * scanning visible items for an anchor. Use initial-scroll-index if it is in
 * bounds. Otherwise, use the non-smooth scroll target if one is set. Smooth
 * scrolling follows a separate path.
 *
 * For a list of 10 items with initial-scroll-index set to 2 and a non-smooth
 * scroll target of 1, look up the holder at index 2. If only a non-smooth
 * scroll target of 12 remains, the index is out of bounds and the adapter
 * cannot find a holder. The function still returns true, so the caller skips
 * the scan of visible items. The return value indicates whether a target is
 * pending. Callers check anchor_info.valid_ to see if an anchor was found.
 */
bool ListAnchorManager::FindAnchorFromPendingData(AnchorInfo& anchor_info) {
  int anchor_index = kInvalidIndex;
  bool valid_init_scroll_index = IsValidInitialScrollIndex();
  bool valid_non_smooth_scroll_target =
      scrolling_info_.IsValidNonSmoothScrollTarget();
  if (valid_init_scroll_index) {
    anchor_index = initial_scroll_index_;
  } else if (valid_non_smooth_scroll_target) {
    anchor_index = scrolling_info_.scrolling_target_;
  }
  ItemHolder* item_holder = list_adapter_->GetItemHolderForIndex(anchor_index);
  if (item_holder) {
    // Note: Use initial-scroll-index or no-smooth scroll target as anchor and
    // fill a screen size area, and since item_holders' layout not finished, do
    // not set coordinate here.
    // Record the target index and holder now. The layout strategy determines
    // the start coordinate later.
    anchor_info.valid_ = true;
    anchor_info.index_ = anchor_index;
    anchor_info.item_holder_ = item_holder;
    anchor_info.start_alignment_delta_ = 0;
  }
  // TODO: Return whether a holder was found so callers can fall back to
  // visible items when the target holder is temporarily unavailable.
  return valid_init_scroll_index || valid_non_smooth_scroll_target;
}

void ListAnchorManager::FindAnchorFromChildren(AnchorInfo& anchor_info,
                                               int finishing_binding_index) {
  // TODO(dingwang.wxx): impl another find anchor logic for layout from end.
  FindAnchor(anchor_info, !anchor_priority_from_begin_,
             finishing_binding_index);
  ClearDiffReference();
}

/*
 * A regular layout selects an anchor, lays out the holders again, then
 * updates the anchor coordinate and content offset here. For a pending target
 * or a reference anchor for a removed item, position the viewport using the
 * new coordinates. For a visible item, add the change in its start coordinate
 * to the previous content offset.
 *
 * For example, an anchor at 300 with a viewport offset of 260 is 40 units
 * from the start of the viewport. If an insertion moves the anchor to 380,
 * adjusting the offset to 340 keeps that distance at 40.
 * Passing false as the second argument to SetContentOffset enforces only a
 * lower bound of 0. A later step clamps the offset at the end of the list.
 */
void ListAnchorManager::AdjustAnchorInfoAfterLayout(AnchorInfo& anchor_info) {
  if (has_pending_target() || anchor_info.is_removed_child_ref_) {
    // For cases:
    // a. valid initial-scroll-index
    // b. non-smooth scroll
    // c. anchor is from removed child ref.
    float start =
        list_orientation_helper_->GetDecoratedStart(anchor_info.item_holder_);
    // Align the viewport with the target's new start, including spacing.
    list_layout_manager_->SetContentOffset(start, false);
    anchor_info.start_offset_ = start;
    if (anchor_info.is_removed_child_ref_) {
      if (anchor_info.align_start_) {
        // Set the alignment delta to 0 to align the anchor with the start
        // of the viewport.
        anchor_info.start_alignment_delta_ = 0;
      } else {
        // For end alignment, use the viewport length plus the main-axis gap
        // as the alignment delta, then subtract it from the item's start to
        // get the viewport offset.
        anchor_info.start_alignment_delta_ =
            list_orientation_helper_->GetMeasurement() +
            anchor_info.item_holder_->main_axis_gap();
        float adjusted_content_offset =
            list_orientation_helper_->GetStart(anchor_info.item_holder_) -
            anchor_info.start_alignment_delta_;
        list_layout_manager_->SetContentOffset(adjusted_content_offset, false);
      }
    }
  } else {
    // Note: The anchor_info.start_offset_ is firstly updated in FindAnchor()
    // which is invoked before LayoutInvalidItemHolder(). Here need update
    // anchor layout coordinate(start_offset_) after invoking
    // LayoutInvalidItemHolder(0) because it is possible to insert or delete
    // some items before the anchor.
    // Use the old start in start_offset_ to compute the adjustment before
    // storing the new start.
    float coordinate =
        list_orientation_helper_->GetDecoratedStart(anchor_info.item_holder_);
    float content_offset = list_layout_manager_->content_offset();
    list_layout_manager_->SetContentOffset(
        content_offset + coordinate - anchor_info.start_offset_, false);
    // Rest anchor's coordinate
    anchor_info.start_offset_ = coordinate;
  }
}

void ListAnchorManager::AdjustContentOffsetWithAnchor(
    ListAnchorManager::AnchorInfo& anchor_info, float content_offset) {
  if (anchor_info.valid_) {
    list_layout_manager_->SetContentOffsetFromAnchor(
        list_orientation_helper_->GetStart(anchor_info.item_holder_) -
        anchor_info.start_alignment_delta_);
  } else {
    // Note: due to the update in content_size, here needs invoke
    // SetContentOffset() again to trim the content_offset.
    list_layout_manager_->SetContentOffset(content_offset);
  }
}

void ListAnchorManager::UpdateAnchorWithItemHolder(AnchorInfo& anchor_info,
                                                   ItemHolder* item_holder) {
  anchor_info.valid_ = true;
  anchor_info.index_ = item_holder->index();
  anchor_info.item_holder_ = item_holder;
  AdjustAnchorAlignment(anchor_info);
}

void ListAnchorManager::FindAnchor(AnchorInfo& anchor_info, bool from_end,
                                   int finishing_binding_index) {
  if (list_container_->GetDataCount() == 0) {
    anchor_info.Reset();
    return;
  }
  // 1. Get anchor candidates from children.
  const auto& anchor_candidates =
      GetAnchorCandidates(finishing_binding_index, from_end);
  // The priority of all anchor candidates:
  //   no_dirty_item_holder > updated_item_holder >
  //   binding_item_holder > finishing_binding_item_holder
  auto it = std::find_if(anchor_candidates.begin(), anchor_candidates.end(),
                         [](ItemHolder* item_holder) { return item_holder; });
  if (!anchor_info.valid_ && it != anchor_candidates.end()) {
    UpdateAnchorWithItemHolder(anchor_info, *it);
  }
  // 2. Get anchor from outside children.
  if (!anchor_info.valid_) {
    if (list_container_->ShouldSearchRefAnchor()) {
      FindAnchorFromRef(anchor_info);
    } else {
      ItemHolder* outside_bounds_item_holder =
          from_end ? first_valid_item_holder_below_screen_
                   : last_valid_item_holder_up_screen_;
      if (outside_bounds_item_holder) {
        anchor_info.valid_ = true;
        anchor_info.index_ = outside_bounds_item_holder->index();
        anchor_info.item_holder_ = outside_bounds_item_holder;
        anchor_info.start_offset_ = list_orientation_helper_->GetDecoratedStart(
            outside_bounds_item_holder);
        anchor_visibility_ = AnchorVisibility::kAnchorVisibilityHide;
        AdjustAnchorAlignment(anchor_info);
      }
    }
  }
  // 3. No anchor found. layout from list padding top
  DLIST_LOGI("[" << list_container_ << "] Find anchor info from begin or end.");
  if (!anchor_info.valid_) {
    anchor_info.valid_ = true;
    anchor_info.index_ = 0;
    anchor_info.item_holder_ = list_adapter_->GetItemHolderForIndex(0);
    anchor_info.AssignCoordinateFromPadding(list_orientation_helper_);
    anchor_info.start_alignment_delta_ = anchor_info.start_offset_;
  }
}

/*
 * Scan the visible holders supplied by the circular layout in physical order,
 * collecting one candidate per state. Use the highest-priority nonempty slot
 * to set valid_, index_, and item_holder_ in anchor_info.
 *
 * For example, in [8, 9, 0, 1], item 8 was updated, 9 is still binding, 0
 * just finished binding (finishing_binding_index is 0), and 1 was already
 * bound. Scanning from the start yields slots [1, 8, 9, 0], so select item 1.
 * If all slots are empty, an invalid anchor stays invalid. This method only
 * considers the supplied holders. The circular layout reads the coordinates
 * from the selected item's Frame or falls back to index 0.
 */
void ListAnchorManager::FindAnchorFromChildrenForCircular(
    AnchorInfo& anchor_info, int finishing_binding_index,
    const std::vector<ItemHolder*>& visible_holders) {
  const auto anchor_candidates = GetAnchorCandidatesForCircular(
      finishing_binding_index, !anchor_priority_from_begin_, visible_holders);
  auto it = std::find_if(anchor_candidates.begin(), anchor_candidates.end(),
                         [](ItemHolder* item_holder) { return item_holder; });
  if (!anchor_info.valid_ && it != anchor_candidates.end()) {
    // Select the item here. The caller computes start_offset_ and
    // start_alignment_delta_.
    anchor_info.valid_ = true;
    anchor_info.index_ = (*it)->index();
    anchor_info.item_holder_ = *it;
  }
}

void ListAnchorManager::FindAnchorFromRef(AnchorInfo& anchor_info) {
  const auto& children = list_children_helper_->children();
  const auto& on_screen_children = list_children_helper_->on_screen_children();
  SearchRefAnchorStrategy search_strategy =
      list_container_->search_ref_anchor_strategy();
  if (!children.empty() && !on_screen_children.empty()) {
    ItemHolder* target_ref_child = nullptr;
    list_children_helper_->ForEachChild(
        on_screen_children,
        [this, &target_ref_child, &children](ItemHolder* on_screen_child) {
          if (!list_adapter_->IsRemoved(on_screen_child)) {
            return false;
          }
          if (ItemHolder* ref_holder = on_screen_child->GetAnchorRefHolder();
              ref_holder && children.find(ref_holder) != children.end()) {
            target_ref_child = ref_holder;
            return true;
          }
          return false;
        },
        search_strategy == SearchRefAnchorStrategy::kToEnd);
    // update anchor info.
    anchor_info.valid_ = true;
    anchor_info.is_removed_child_ref_ = true;
    if (search_strategy == SearchRefAnchorStrategy::kToStart) {
      anchor_info.align_start_ = true;
      if (target_ref_child) {
        //        col-0            col-1
        //                   +______________+
        //                   |              |
        //   +--------------+|              |  ----- content offset
        //   |              ||  target ref  |
        //   |    Item1     ||              |
        //   | (next fill)  |+______________+
        //   |              |+______________+
        //   +______________+|              |
        //                   |    Item2     |
        //                   |              |
        //                   |              |
        //                   +______________+
        anchor_info.index_ =
            std::min(target_ref_child->index() +
                         static_cast<int>(LayoutDirection::kLayoutToEnd),
                     static_cast<int>(children.size()) - 1);
      } else {
        anchor_info.index_ = 0;
      }
    } else if (search_strategy == SearchRefAnchorStrategy::kToEnd) {
      anchor_info.align_start_ = false;
      if (target_ref_child) {
        //        col-0            col-1
        //                   +______________+
        //                   |              |
        //   +--------------+|              |
        //   |              ||    Item2     |
        //   |    Item1     ||              |
        //   | (next fill)  |+______________+
        //   |              |+______________+
        //   +______________+|              | ----- list end
        //                   |  target ref  |
        //                   |              |
        //                   |              |
        //                   +______________+
        anchor_info.index_ = target_ref_child->index();
      } else {
        // Note: here we want to layout from the last one, so need to reset
        // anchor_info.align_start_ to true.
        anchor_info.align_start_ = true;
        anchor_info.index_ = static_cast<int>(children.size()) - 1;
      }
    }
    anchor_info.item_holder_ =
        list_container_->GetItemHolderForIndex(anchor_info.index_);
  }
}

/*
 * Scan a regular list's on_screen_children in data index order, starting at
 * the highest index if from_end is true and the lowest otherwise. Stop at
 * the first stable item. Keep the first updated item and the first item
 * still binding as fallback candidates.
 *
 * Pass each holder to UpdateAnchorCandidates. The four slots hold, in order,
 * a stable item (already bound or recycled), an updated item, an item still
 * binding, and the item whose binding completion triggered this layout.
 * For example, scanning [1, 2, 3] visits updated item 1 before bound item 2.
 * The first slot holds 2 and the second holds 1, so the caller selects 2.
 */
base::InlineVector<ItemHolder*, kAnchorCandidateSize>
ListAnchorManager::GetAnchorCandidates(int finishing_binding_index,
                                       bool from_end) {
  // The priority level is:
  // 1. No dirty item_holder
  // 2. No dirty but binding item_holder(multi-thread)
  // 3. The item_holder finishing binding which cause this layout
  // 4. Updated item_holder (Not removed or newly inserted)
  // Find these item_holders can be chosen from.
  ItemHolder* no_dirty_item_holder = nullptr;
  ItemHolder* updated_item_holder = nullptr;
  ItemHolder* binding_item_holder = nullptr;
  ItemHolder* finishing_binding_item_holder = nullptr;
  const auto& on_screen_children = list_children_helper_->on_screen_children();
  list_children_helper_->ForEachChild(
      on_screen_children,
      [this, &no_dirty_item_holder, &updated_item_holder, &binding_item_holder,
       &finishing_binding_item_holder,
       finishing_binding_index](ItemHolder* item_holder) {
        return UpdateAnchorCandidates(item_holder, finishing_binding_index,
                                      no_dirty_item_holder, updated_item_holder,
                                      binding_item_holder,
                                      finishing_binding_item_holder);
      },
      from_end);
  return {no_dirty_item_holder, updated_item_holder, binding_item_holder,
          finishing_binding_item_holder};
}

/*
 * Scan visible items in a circular list using the same state checks and slot
 * order as a regular list. The caller sorts visible_holders by physical
 * position in the previous layout using each item's Frame, so data indices
 * can wrap around. For [8, 9, 0, 1], scan 8, 9, 0, 1 when from_end is false
 * and 1, 0, 9, 8 when it is true. If both ends have stable items, the scan
 * direction determines which one is selected first.
 */
base::InlineVector<ItemHolder*, kAnchorCandidateSize>
ListAnchorManager::GetAnchorCandidatesForCircular(
    int finishing_binding_index, bool from_end,
    const std::vector<ItemHolder*>& visible_holders) {
  ItemHolder* no_dirty_item_holder = nullptr;
  ItemHolder* updated_item_holder = nullptr;
  ItemHolder* binding_item_holder = nullptr;
  ItemHolder* finishing_binding_item_holder = nullptr;
  for (size_t pos = 0; pos < visible_holders.size(); ++pos) {
    // index is a position in visible_holders. The holder's index() returns
    // its data index.
    const size_t index = from_end ? visible_holders.size() - 1 - pos : pos;
    auto* item_holder = visible_holders[index];
    if (UpdateAnchorCandidates(item_holder, finishing_binding_index,
                               no_dirty_item_holder, updated_item_holder,
                               binding_item_holder,
                               finishing_binding_item_holder)) {
      break;
    }
  }
  // Return candidates in priority order, from stable to updated to still
  // binding, with the item that just finished binding last.
  return {no_dirty_item_holder, updated_item_holder, binding_item_holder,
          finishing_binding_item_holder};
}

/*
 * Use the holder's state in the adapter to choose its candidate slot. Both
 * scans pass their slots by reference so each candidate remains available
 * to later iterations and to the caller making the final selection.
 * finishing_binding_index identifies the item whose binding completion
 * triggered this layout. The first branch excludes that item even though it
 * has just finished binding, giving other bound or recycled items priority.
 *
 * For example, with finishing_binding_index set to 0, store updated item 8
 * and return false. Store item 0 in the slot for the item that just finished
 * binding and keep scanning. When bound item 1 fills the stable slot, return
 * true to stop the scan. The caller selects item 1.
 */
bool ListAnchorManager::UpdateAnchorCandidates(
    ItemHolder* item_holder, int finishing_binding_index,
    ItemHolder*& no_dirty_item_holder, ItemHolder*& updated_item_holder,
    ItemHolder*& binding_item_holder,
    ItemHolder*& finishing_binding_item_holder) {
  // Check whether the layout allows this anchor. Sticky items managed by
  // Compose keep their normal flow coordinates and can serve as anchors.
  if (!item_holder ||
      !list_layout_manager_->CanItemHolderBeAnchor(item_holder)) {
    return false;
  }
  const int index = item_holder->index();
  if ((list_adapter_->IsFinishedBinding(item_holder) ||
       list_adapter_->IsRecycled(item_holder)) &&
      index != finishing_binding_index) {
    no_dirty_item_holder = item_holder;
    // Stop scanning once we find a candidate with the highest priority.
    return true;
  } else if (!list_adapter_->IsDirty(item_holder) &&
             list_adapter_->IsBinding(item_holder) && !binding_item_holder) {
    // Keep only the first item still binding in this scan direction.
    binding_item_holder = item_holder;
  } else if (!list_adapter_->IsDirty(item_holder) &&
             index == finishing_binding_index) {
    // The item that just finished binding is the last fallback.
    finishing_binding_item_holder = item_holder;
  } else if (list_adapter_->IsDirty(item_holder) &&
             list_adapter_->IsUpdated(item_holder) && !updated_item_holder) {
    // Keep the first updated item in this direction. It takes priority over
    // both an item still binding and the one that just finished binding.
    updated_item_holder = item_holder;
  }
  // Keep looking for a stable item and retain the fallbacks for selection.
  return false;
}

void ListAnchorManager::InitScrollToPositionParam(ItemHolder* item_holder,
                                                  int index, float offset,
                                                  int align, bool smooth) {
  scrolling_info_.scrolling_target_ = index;
  scrolling_info_.scrolling_offset_ = offset;
  scrolling_info_.scrolling_align_ = (ScrollingInfoAlignment)align;
  scrolling_info_.scrolling_smooth_ = smooth;
  scrolling_info_.item_holder_ = item_holder;
}

float ListAnchorManager::CalculateTargetScrollingOffset(
    ItemHolder* item_holder) {
  return scrolling_info_.CalcScrollingOffset(
      list_orientation_helper_->GetMeasurement(),
      list_layout_manager_->content_size(),
      list_orientation_helper_->GetStart(item_holder),
      list_orientation_helper_->GetDecoratedMeasurement(item_holder));
}

void ListAnchorManager::AdjustAnchorAlignment(AnchorInfo& anchor_info) {
  switch (anchor_visibility_) {
    case AnchorVisibility::kAnchorVisibilityNoAdjustment:
      if (anchor_align_to_bottom_) {
        anchor_info.start_offset_ = list_orientation_helper_->GetDecoratedStart(
            anchor_info.item_holder_);
        anchor_info.start_alignment_delta_ =
            list_orientation_helper_->GetDecoratedEnd(
                anchor_info.item_holder_) -
            list_layout_manager_->content_offset();
      } else {
        anchor_info.start_offset_ = list_orientation_helper_->GetDecoratedStart(
            anchor_info.item_holder_);
        anchor_info.start_alignment_delta_ =
            list_orientation_helper_->GetStart(anchor_info.item_holder_) -
            list_layout_manager_->content_offset();
      }
      break;
    case AnchorVisibility::kAnchorVisibilityHide:
      anchor_info.start_offset_ =
          list_orientation_helper_->GetDecoratedStart(anchor_info.item_holder_);
      anchor_info.start_alignment_delta_ =
          -list_orientation_helper_->GetDecoratedMeasurement(
              anchor_info.item_holder_);
      break;
    case AnchorVisibility::kAnchorVisibilityShow:
      anchor_info.start_offset_ = 0;
      anchor_info.start_alignment_delta_ = 0;
    default:
      break;
  }
}

void ListAnchorManager::UpdateDiffAnchorReference() {
  ClearDiffReference();
  const ItemHolderSet& on_screen_children =
      list_children_helper_->on_screen_children();
  ItemHolder* first_visible_item_holder = list_children_helper_->GetFirstChild(
      on_screen_children, [this](const ItemHolder* item_holder) {
        return !list_adapter_->IsRemoved(item_holder) &&
               list_layout_manager_->CanItemHolderBeAnchor(item_holder);
      });
  ItemHolder* last_visible_item_holder = list_children_helper_->GetLastChild(
      on_screen_children, [this](const ItemHolder* item_holder) {
        return !list_adapter_->IsRemoved(item_holder) &&
               list_layout_manager_->CanItemHolderBeAnchor(item_holder);
      });
  if (!first_visible_item_holder || !last_visible_item_holder ||
      !list_children_helper_) {
    return;
  }
  // TODO(fangzhou) provide more options here
  list_children_helper_->ForEachChild([this, first_visible_item_holder,
                                       last_visible_item_holder](
                                          ItemHolder* item_holder) {
    if (!list_adapter_->IsDirty(item_holder)) {
      if (item_holder->index() < first_visible_item_holder->index() &&
          (!last_valid_item_holder_up_screen_ ||
           item_holder->index() > last_valid_item_holder_up_screen_->index())) {
        last_valid_item_holder_up_screen_ = item_holder;
      }
      if (item_holder->index() > last_visible_item_holder->index() &&
          (!first_valid_item_holder_below_screen_ ||
           item_holder->index() <
               first_valid_item_holder_below_screen_->index())) {
        first_valid_item_holder_below_screen_ = item_holder;
      }
    }
    return false;
  });
}

bool ListAnchorManager::IsValidInitialScrollIndex() const {
  return initial_scroll_index_ >= 0 &&
         initial_scroll_index_ < list_adapter_->GetDataCount();
}

void ListAnchorManager::MarkScrolledInitialScrollIndex() {
  if (IsValidInitialScrollIndex()) {
    initial_scroll_index_ = -1;
  }
}

// Calculate scroll offset by alignment
float ListAnchorManager::ScrollingInfo::CalcScrollingOffset(
    float list_size, float list_content_size, float item_offset,
    float item_size) {
  float estimated_offset = 0;
  if (scrolling_align_ == ScrollingInfoAlignment::kTop) {
    estimated_offset = item_offset - scrolling_offset_;
  } else if (scrolling_align_ == ScrollingInfoAlignment::kMiddle) {
    estimated_offset =
        item_offset - (list_size - item_size) / 2.0 - scrolling_offset_;
  } else if (scrolling_align_ == ScrollingInfoAlignment::kBottom) {
    estimated_offset = item_offset - list_size + item_size - scrolling_offset_;
  }
  // Clamp estimated_offset to [0.f, max content offset].
  if (base::FloatsLargerOrEqual(0.f, estimated_offset) ||
      base::FloatsLargerOrEqual(list_size, list_content_size)) {
    estimated_offset = 0.f;
  } else if (estimated_offset > list_content_size - list_size) {
    estimated_offset = list_content_size - list_size;
  }
  return estimated_offset;
}

}  // namespace list
}  // namespace lynx

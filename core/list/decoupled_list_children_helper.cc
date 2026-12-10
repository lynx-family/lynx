// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/list/decoupled_list_children_helper.h"

#include <string>

#include "core/base/threading/task_runner_manufactor.h"
#include "core/list/decoupled_list_orientation_helper.h"
#include "core/renderer/trace/renderer_trace_event_def.h"

namespace lynx {
namespace list {

// Insert ItemHolder to children_ set. It will be invoked by
// ListAdapter::UpdateItemHolderToLatest() when list's data source has new inset
// child.
void ListChildrenHelper::AddChild(const ItemHolderSet& children,
                                  ItemHolder* item_holder) {
  if (item_holder) {
    const_cast<ItemHolderSet&>(children).insert(item_holder);
  }
}

void ListChildrenHelper::AddChild(const WeakItemHolderSet& children,
                                  ItemHolder* item_holder) {
  if (item_holder) {
    const_cast<WeakItemHolderSet&>(children).insert(
        item_holder->WeakFromThis());
  }
}

// Insert ItemHolder to attached_children_ set. It will be invoked by
// ListContainer::OnComponentFinished() when the ItemHolder is bound with
// element.
void ListChildrenHelper::AttachChild(ItemHolder* item_holder,
                                     ItemElementDelegate* item_delegate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LIST_CHILDREN_ATTACH_CHILD, "index",
              std::to_string(item_holder ? item_holder->index() : -1),
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!item_holder) {
    return;
  }
  attached_children_.insert(item_holder);
  if (item_delegate) {
    attached_delegate_item_holder_map_[item_delegate] = item_holder;
  }
}

// Delete ItemHolder from attached_children_ set. It will be invoked by
// ListContainer::RecycleChild() when the ItemHolder is recycled.
void ListChildrenHelper::DetachChild(ItemHolder* item_holder,
                                     ItemElementDelegate* item_delegate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LIST_CHILDREN_DETACH_CHILD, "index",
              std::to_string(item_holder ? item_holder->index() : -1),
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!item_holder) {
    return;
  }
  if (!attached_children_.erase(item_holder)) {
    DLIST_LOGE("Fail to erase item holder at pos = " << item_holder->index());
  }
  if (item_delegate) {
    attached_delegate_item_holder_map_.erase(item_delegate);
  }
}

// Traverse child nodes. When reverse == true, traverse in backward order
void ListChildrenHelper::ForEachChild(
    const ItemHolderSet& children, const std::function<bool(ItemHolder*)>& func,
    bool reverse) const {
  if (!reverse) {
    for (auto* item_holder : children) {
      if (item_holder && func(item_holder)) {
        return;
      }
    }
  } else {
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
      if (*it && func(*it)) {
        return;
      }
    }
  }
}

// Traverse child nodes. When reverse == true, traverse in backward order
void ListChildrenHelper::ForEachChild(
    const WeakItemHolderSet& children,
    const std::function<bool(ItemHolder*)>& func, bool reverse) const {
  if (!reverse) {
    for (const auto& item_holder : children) {
      if (item_holder && func(item_holder.get())) {
        return;
      }
    }
  } else {
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
      if (const auto& item_holder = *it;
          item_holder && func(item_holder.get())) {
        return;
      }
    }
  }
}

// Traverse child nodes. When reverse == true, traverse in backward order
void ListChildrenHelper::ForEachChild(
    const std::function<bool(ItemHolder*)>& func, bool reverse) const {
  ForEachChild(children_, func, reverse);
}

ItemHolder* ListChildrenHelper::GetFirstChild(
    const std::function<bool(const ItemHolder*)>& func) const {
  return GetFirstChild(children_, func);
}

ItemHolder* ListChildrenHelper::GetLastChild(
    const std::function<bool(const ItemHolder*)>& func) const {
  return GetLastChild(children_, func);
}

//(TODO)fangzhou.fz: After implementing preload, this first child is incorrect.
ItemHolder* ListChildrenHelper::GetFirstChild(
    const ItemHolderSet& children,
    const std::function<bool(const ItemHolder*)>& func) const {
  ItemHolder* res = nullptr;
  ForEachChild(children, [&res, &func](ItemHolder* item_holder) {
    if (item_holder && func(item_holder)) {
      res = item_holder;
      return true;
    }
    return false;
  });
  return res;
}

ItemHolder* ListChildrenHelper::GetLastChild(
    const ItemHolderSet& children,
    const std::function<bool(const ItemHolder*)>& func) const {
  ItemHolder* res = nullptr;
  ForEachChild(
      children,
      [&res, &func](ItemHolder* item_holder) {
        if (item_holder && func(item_holder)) {
          res = item_holder;
          return true;
        }
        return false;
      },
      true);
  return res;
}

void ListChildrenHelper::InitStickyItemHolderSet(int thread_mode) {
  in_sticky_top_children_.Clear();
  in_sticky_bottom_children_.Clear();
  if (use_default_sticky_buffer_count_) {
    int capacity = kStickyItemSetCapacityForSyncMode;
    if (thread_mode > base::ThreadStrategyForRendering::ALL_ON_UI &&
        thread_mode <= base::ThreadStrategyForRendering::MULTI_THREADS) {
      capacity = kStickyItemSetCapacityForASyncMode;
    }
    in_sticky_top_children_.SetCapacity(capacity);
    in_sticky_bottom_children_.SetCapacity(capacity);
  }
}

bool ListChildrenHelper::AddToStickyItemHolderSet(ItemHolder* item_holder) {
  if (item_holder->sticky_top()) {
    return in_sticky_top_children_.AddItemHolder(item_holder);
  } else if (item_holder->sticky_bottom()) {
    return in_sticky_bottom_children_.AddItemHolder(item_holder);
  }
  return false;
}

bool ListChildrenHelper::InStickyItemHolderSet(
    const ItemHolder* item_holder) const {
  if (item_holder->sticky_top()) {
    return in_sticky_top_children_.Contain(item_holder);
  } else if (item_holder->sticky_bottom()) {
    return in_sticky_bottom_children_.Contain(item_holder);
  }
  return false;
}

void ListChildrenHelper::UpdateOnScreenChildren(
    ListOrientationHelper* orientation_helper, float content_offset) {
  // Regular layouts continue to check all children.
  UpdateOnScreenChildren(orientation_helper, content_offset, children_);
}

/*
 * Rebuild on_screen_children_ from the holders in candidates that intersect
 * the current viewport. Regular lists pass children_. Circular lists pass
 * only the holders used for filling or preloading in this pass.
 * For example, if this pass fills only items 9, 0, and 1, item 5 is excluded
 * even if its old coordinates still fall within the viewport.
 */
void ListChildrenHelper::UpdateOnScreenChildren(
    ListOrientationHelper* orientation_helper, float content_offset,
    const ItemHolderSet& candidates) {
  if (!orientation_helper) {
    return;
  }
  on_screen_children_.clear();
  ForEachChild(candidates, [this, content_offset,
                            &orientation_helper](ItemHolder* item_holder) {
    if (item_holder &&
        item_holder->VisibleInList(orientation_helper, content_offset)) {
      on_screen_children_.insert(item_holder);
    }
    return false;
  });
  // This trace event is used to output the debug info.
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LIST_CHILDREN_UPDATE_ON_SCREEN_CHILD,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
}

void ListChildrenHelper::UpdateInStickyChildren(
    ListOrientationHelper* orientation_helper, float content_offset,
    float content_size, float sticky_offset) {
  if (!orientation_helper || !orientation_helper->IsVertical()) {
    // Not support sticky in horizontal direction.
    return;
  }
  in_sticky_children_.clear();
  ForEachChild([this, orientation_helper, content_offset, content_size,
                sticky_offset](ItemHolder* item_holder) {
    if (item_holder &&
        item_holder->IsAtStickyPosition(
            content_offset, orientation_helper->GetMeasurement(), content_size,
            sticky_offset, orientation_helper->GetStart(item_holder),
            orientation_helper->GetEnd(item_holder))) {
      in_sticky_children_.insert(item_holder);
    }
    return false;
  });
}

void ListChildrenHelper::EraseFromLastBindingChildren(ItemHolder* item_holder) {
  if (item_holder) {
    last_binding_children_.erase(item_holder);
  }
}

void ListChildrenHelper::HandleLayoutOrScrollResult(
    const std::function<bool(ItemHolder*)>& insert_handler,
    const std::function<bool(ItemHolder*)>& recycle_handler,
    const std::function<bool(ItemHolder*)>& update_handler) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              LIST_CHILDREN_HANDLE_LAYOUT_OR_SCROLL_RESULT);
  ItemHolderSet new_binding_children;
  ItemHolderSet new_added_children;
  // Merge all need binding children from on_screen_children_ /
  // in_preload_children_ / in_sticky_children_.
  ForEachChild(attached_children_, [this, &new_binding_children](
                                       ItemHolder* item_holder) {
    bool in_sticky = recycle_item_holder_
                         ? (in_sticky_top_children_.Contain(item_holder) ||
                            in_sticky_bottom_children_.Contain(item_holder))
                         : (in_sticky_children_.find(item_holder) !=
                            in_sticky_children_.end());
    if (!item_holder->recyclable() || in_sticky ||
        on_screen_children_.find(item_holder) != on_screen_children_.end() ||
        in_preload_children_.find(item_holder) != in_preload_children_.end()) {
      new_binding_children.insert(item_holder);
    }
    return false;
  });
  // Update new added ItemHolders.
  ForEachChild(new_binding_children,
               [this, &new_added_children](ItemHolder* item_holder) {
                 if (last_binding_children_.find(item_holder) ==
                     last_binding_children_.end()) {
                   new_added_children.insert(item_holder);
                 }
                 return false;
               });
  // TODO: Base recycling on attached_children_ - new_binding_children.
  // A late async binding can attach outside the retained window without ever
  // entering last_binding_children_, so the current difference misses it.
  // Update new removed ItemHolders.
  ForEachChild(new_binding_children, [this](ItemHolder* item_holder) {
    last_binding_children_.erase(item_holder);
    return false;
  });
  // Handle insert.
  ForEachChild(new_added_children, insert_handler);
  // TODO: With batch rendering or platform view insertion, relayout can push
  // waterfall items bound during this scroll offscreen. Recycle newly attached
  // items that no longer need to be kept as well as those in
  // last_binding_children_.
  ForEachChild(last_binding_children_, recycle_handler);
  // Update layout info to platform.
  last_binding_children_.clear();
  last_binding_children_.insert(new_binding_children.begin(),
                                new_binding_children.end());
  ForEachChild(last_binding_children_, update_handler);
}

ItemHolder* ListChildrenHelper::GetFirstChildFrom(
    const ItemHolderSet& children, ItemHolder* start_child,
    const std::function<bool(const ItemHolder*)>& condition_func,
    bool reverse /* = false */) const {
  if (auto start_it = children.find(start_child); start_it != children.end()) {
    if (!reverse) {
      auto target_it =
          std::find_if(start_it, children.end(),
                       [&condition_func](const ItemHolder* item_holder) {
                         return condition_func(item_holder);
                       });
      return target_it != children.end() ? *target_it : nullptr;
    } else {
      auto reverse_start_it = std::make_reverse_iterator(std::next(start_it));
      auto reverse_target_it =
          std::find_if(reverse_start_it, children.rend(),
                       [&condition_func](const ItemHolder* item_holder) {
                         return condition_func(item_holder);
                       });
      return reverse_target_it != children.rend() ? *reverse_target_it
                                                  : nullptr;
    }
  } else {
    // start_child is not in children or children is empty.
    return nullptr;
  }
}

#if ENABLE_TRACE_PERFETTO
void ListChildrenHelper::UpdateTraceDebugInfo(TraceEvent* event) {
  // attached children
  auto* attached_children = event->add_debug_annotations();
  attached_children->set_name("attached_children");
  std::string attached_children_str = "";
  int index = 0;
  for (const auto* item_holder : attached_children_) {
    attached_children_str += "(" + std::to_string(index++) + ") ";
    if (item_holder) {
      attached_children_str += "[" + std::to_string(item_holder->index()) +
                               ", " + item_holder->item_key() + "]\n";
    } else {
      attached_children_str += "[-1, nullptr]\n";
    }
  }
  attached_children->set_string_value(attached_children_str);

  // on screen children
  auto* on_screen_children = event->add_debug_annotations();
  on_screen_children->set_name("on_screen_children");
  std::string on_screen_children_str = "";
  index = 0;
  for (const auto* item_holder : on_screen_children_) {
    on_screen_children_str += "(" + std::to_string(index++) + ") ";
    if (item_holder) {
      on_screen_children_str += "[" + std::to_string(item_holder->index()) +
                                ", " + item_holder->item_key() + "]\n";
    } else {
      on_screen_children_str += "[-1, nullptr]\n";
    }
  }
  on_screen_children->set_string_value(on_screen_children_str);

  // children
  auto* children = event->add_debug_annotations();
  children->set_name("children");
  std::string children_str = "";
  index = 0;
  for (const auto* item_holder : children_) {
    children_str += "(" + std::to_string(index++) + ") ";
    if (item_holder) {
      children_str += "[" + std::to_string(item_holder->index()) + ", " +
                      item_holder->item_key() + "]\n";
    } else {
      children_str += "[-1, nullptr]\n";
    }
  }
  children->set_string_value(children_str);
}
#endif

}  // namespace list
}  // namespace lynx

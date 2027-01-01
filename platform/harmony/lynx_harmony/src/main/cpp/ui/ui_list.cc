// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_list.h"

#include <arkui/native_node.h>
#include <deviceinfo.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include "base/include/algorithm.h"
#include "base/include/float_comparison.h"
#include "base/include/platform/harmony/harmony_vsync_manager.h"
#include "base/trace/native/trace_event.h"
#include "core/animation/basic_animation/basic_animation.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/list/decoupled_list_types.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/auto_scroller.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"

namespace lynx {
namespace tasm {
namespace harmony {

namespace {

constexpr int32_t kOnWillStopDraggingVersion = 20;
constexpr int32_t kDefaultMaxSnapCount = 1;
constexpr float kItemSnapFlingDistanceGain = 1.f;
constexpr float kItemSnapExtraDistanceVelocityThreshold = 4000.f;
constexpr float kItemSnapVelocityToViewportRatio = 4.f;

int32_t GetHarmonySdkApiVersion() {
  static int32_t sdk_api_version = OH_GetSdkApiVersion();
  return sdk_api_version;
}

bool IsOnWillStopDraggingSupported() {
  return GetHarmonySdkApiVersion() >= kOnWillStopDraggingVersion;
}

}  // namespace

UIList::UIList(LynxContext* context, int sign, const std::string& tag)
    : BaseScrollContainer(context, sign, tag) {
  container_layout_ = NodeManager::Instance().CreateNode(ARKUI_NODE_CUSTOM);
  NodeManager::Instance().SetAttributeWithNumberValue(
      node_, NODE_ALIGNMENT, static_cast<int32_t>(ARKUI_ALIGNMENT_TOP_START));
  NodeManager::Instance().RegisterNodeEvent(node_, NODE_TOUCH_EVENT, this);
  NodeManager::Instance().InsertNode(node_, container_layout_, 0);
  NodeManager::Instance().SetAttributeWithNumberValue(node_, NODE_POSITION, 0,
                                                      0);
  // the receiver should be dispatched by the ui on the node_manager，but the
  // list should send the broadcast to the custom_node which is the child of
  // the list.
  NodeManager::Instance().AddNodeEventReceiver(container_layout_,
                                               UIBase::EventReceiver);
  NodeManager::Instance().AddNodeCustomEventReceiver(
      container_layout_, UIBase::CustomEventReceiver);

  for (auto eventType : LIST_NODE_EVENT_TYPES) {
    NodeManager::Instance().RegisterNodeEvent(node_, eventType, this);
  }
  if (IsOnWillStopDraggingSupported()) {
    // API 20 introduces a release-velocity callback. Older versions retain
    // the touch-up single-step snap path.
    NodeManager::Instance().RegisterNodeEvent(
        node_, NODE_SCROLL_EVENT_ON_WILL_STOP_DRAGGING, this);
  }
  NodeManager::Instance().RegisterNodeCustomEvent(
      container_layout_, ARKUI_NODE_CUSTOM_EVENT_ON_MEASURE, this);
  auto_scroller_ = std::make_shared<AutoScroller>(this);
}

UIList::~UIList() {
  if (list_state_scroll_listener_registered_) {
    NodeManager::Instance().UnregisterNodeEvent(
        node_, NODE_SCROLL_EVENT_ON_DID_SCROLL);
  }
  for (auto eventType : LIST_NODE_EVENT_TYPES) {
    NodeManager::Instance().UnregisterNodeEvent(node_, eventType);
  }
  if (IsOnWillStopDraggingSupported()) {
    NodeManager::Instance().UnregisterNodeEvent(
        node_, NODE_SCROLL_EVENT_ON_WILL_STOP_DRAGGING);
  }
  NodeManager::Instance().UnregisterNodeCustomEvent(
      container_layout_, ARKUI_NODE_CUSTOM_EVENT_ON_MEASURE);
  NodeManager::Instance().UnregisterNodeEvent(node_, NODE_TOUCH_EVENT);

  NodeManager::Instance().RemoveNodeEventReceiver(container_layout_,
                                                  UIBase::EventReceiver);
  NodeManager::Instance().RemoveNodeCustomEventReceiver(
      container_layout_, UIBase::CustomEventReceiver);
  NodeManager::Instance().DisposeNode(container_layout_);
}

void UIList::UpdateProps(PropBundleHarmony* props) {
  BaseScrollContainer::UpdateProps(props);
  if (enable_list_sticky_ && update_sticky_for_diff_) {
    // Generate sticky top/bottom item key set.
    GenerateStickyItemKeySet(sticky_top_item_key_set_, sticky_top_item_map_,
                             sticky_top_indexes_);
    GenerateStickyItemKeySet(sticky_bottom_item_key_set_,
                             sticky_bottom_item_map_, sticky_bottom_indexes_);
  }
}

void UIList::GenerateStickyItemKeySet(
    std::unordered_set<std::string>& sticky_item_key_set,
    std::unordered_map<std::string, UIComponent*>& sticky_item_map,
    const std::vector<int>& sticky_indexes) {
  sticky_item_key_set.clear();
  for (auto index : sticky_indexes) {
    if (index >= 0 && index < static_cast<int>(item_keys_.size())) {
      sticky_item_key_set.insert(item_keys_[index]);
    }
  }
  // Remove item from sticky dict if not sticky.
  for (auto it = sticky_item_map.begin(); it != sticky_item_map.end();) {
    if (it->second &&
        sticky_item_key_set.find(it->first) == sticky_item_key_set.end()) {
      ResetStickyItem(it->second);
      it->second->SetNodeReadyListener(nullptr);
      it = sticky_item_map.erase(it);
    } else {
      ++it;
    }
  }
}

void UIList::OnPropUpdate(const std::string& name, const lepus::Value& value) {
  if (name == list::kListContainerInfo) {
    UpdateListContainerInfo(value);
  } else if (name == list::kPropVerticalOrientation && value.IsBool()) {
    // TODO: @deprecated vertical-orientation
    SetHorizontal(!value.Bool());
  } else if (name == list::kPropExperimentalRecycleStickyItem &&
             value.IsBool()) {
    enable_recycle_sticky_item_ = value.Bool();
  } else if (name == list::kPropSticky && value.IsBool()) {
    enable_list_sticky_ = value.Bool();
  } else if (name == list::kPropStickyOffset && value.IsNumber()) {
    sticky_offset_ = value.Number();
  } else if (name == list::kPropExperimentalBatchRenderStrategy &&
             value.IsNumber()) {
    enable_batch_render_ = value.Number() > 0;
  } else if (name == list::kPropEnableScroll && value.IsBool()) {
    SetEnableScrollInteraction(value.Bool());
  } else if (name == list::kPropEnableNestedScroll && value.IsBool()) {
    SetNestedScroll(value.Bool());
  } else if (name == list::kPropEnableScrollBar) {
    SetScrollbar(value.Bool());
  } else if (name == list::kPropBounces && value.IsBool()) {
    SetBounces(value.Bool(), true);
  } else if (name == list::kPropNeedVisibleItemInfo && value.IsBool()) {
    enable_need_visible_item_info = value.Bool();
  } else if (name == list::kPropExperimentalUpdateStickyForDiff &&
             value.IsBool()) {
    update_sticky_for_diff_ = value.Bool();
  } else if (name == list::kPropItemSnap) {
    ResolveItemSnapProp(value);
  } else if (name == list::kPropEnableInsertPlatformViewOperation) {
    enable_insert_platform_view_operation_ = value.Bool();
  } else {
    BaseScrollContainer::OnPropUpdate(name, value);
  }
}

void UIList::ResolveItemSnapProp(const lepus::Value& value) {
  if (!value.IsObject()) {
    ResetItemSnapProp();
  } else {
    bool need_reset_item_snap = true;
    int32_t max_snap_count = kDefaultMaxSnapCount;
    tasm::ForEachLepusValue(
        value, [this, &need_reset_item_snap, &max_snap_count](
                   const lepus::Value& key, const lepus::Value& val) {
          if (key.StdString() == "factor" && val.IsNumber()) {
            snap_factor_ = val.Number();
            need_reset_item_snap = false;
          } else if (key.StdString() == "offset" && val.IsNumber()) {
            snap_offset_ = val.Number();
            need_reset_item_snap = false;
          } else if (key.StdString() == "maxSnapCount" && val.IsNumber()) {
            // maxSnapCount only limits the number of snap candidates crossed
            // by one fling. factor/offset still enable item snap.
            max_snap_count = static_cast<int32_t>(val.Number());
          }
        });
    if (need_reset_item_snap) {
      ResetItemSnapProp();
    } else {
      if (snap_factor_ < 0 || snap_factor_ > 1) {
        auto error = lynx::base::LynxError(
            error::E_COMPONENT_LIST_INVALID_PROPS_ARG,
            Tag() + " item-snap arguments invalid!",
            "The factor should be constrained to the range of [0,1].",
            base::LynxErrorLevel::Error);
        lynx::base::ErrorStorage::GetInstance().SetError(std::move(error));
        snap_factor_ = 0;
      }
      if (max_snap_count < kDefaultMaxSnapCount) {
        auto error =
            lynx::base::LynxError(error::E_COMPONENT_LIST_INVALID_PROPS_ARG,
                                  Tag() + " item-snap arguments invalid!",
                                  "The maxSnapCount should be greater than 0.",
                                  base::LynxErrorLevel::Warn);
        lynx::base::ErrorStorage::GetInstance().SetError(std::move(error));
        max_snap_count = kDefaultMaxSnapCount;
      }
      max_snap_count_ = max_snap_count;
      // Set the friction value to 1000.f (a big value) to avoid the fling
      // animation.
      NodeManager::Instance().SetAttributeWithNumberValue(
          node_, NODE_SCROLL_FRICTION, 1000.f);
    }
  }
}

void UIList::ResetItemSnapProp() {
  snap_factor_ = -1;
  max_snap_count_ = kDefaultMaxSnapCount;
  // 0.6 is the default friction value.
  NodeManager::Instance().SetAttributeWithNumberValue(
      node_, NODE_SCROLL_FRICTION, 0.6f);
}

void UIList::OnNodeReady() {
  if (!list_container_proxy_ && context_->GetListEngineProxy()) {
    list_container_proxy_ = std::make_unique<shell::ListContainerProxy>(
        context_->GetListEngineProxy().get());
  }
  BaseScrollContainer::OnNodeReady();
  if (GetPlatformRenderer() && !list_state_scroll_listener_registered_) {
    NodeManager::Instance().RegisterNodeEvent(
        node_, NODE_SCROLL_EVENT_ON_DID_SCROLL, this);
    list_state_scroll_listener_registered_ = true;
  }
  UpdateStickyView();
  PublishScrollState();
}

void UIList::PublishScrollState() {
  if (auto* renderer = GetPlatformRenderer()) {
    const auto offset = GetScrollOffset();
    renderer->UpdateScrollOffset(offset.first, offset.second);
  }
}

void UIList::PublishListItemState(UIComponent* child, bool is_on_tree) {
  auto* renderer = child->GetPlatformRenderer();
  if (!GetPlatformRenderer() || !renderer) return;
  renderer->UpdateIsOnTree(is_on_tree);
  if (is_on_tree) {
    renderer->UpdateLayoutPosition(child->left_, child->top_);
    renderer->UpdateStickyOffset(-child->OffsetXForCalcPosition(),
                                 -child->OffsetYForCalcPosition(), true);
  }
  // Detaching preserves the relative order of the remaining items.
  list_item_order_dirty_ |= is_on_tree;
}

void UIList::PublishStickyItemState(UIComponent* child, bool sticky) {
  auto* renderer = child->GetPlatformRenderer();
  if (!GetPlatformRenderer() || !renderer) return;
  renderer->UpdateStickyOffset(sticky ? -child->OffsetXForCalcPosition() : 0.f,
                               sticky ? -child->OffsetYForCalcPosition() : 0.f,
                               sticky);
  int32_t z_index = 0;
  NodeManager::Instance().GetAttributeValues(child->DrawNode(), NODE_Z_INDEX,
                                             &z_index);
  const int32_t next_z =
      sticky ? std::numeric_limits<int32_t>::max() : child->z_index();
  list_item_order_dirty_ |= z_index != next_z;
}

void UIList::OnListItemZIndexChanged() {
  if (!GetPlatformRenderer()) return;
  list_item_order_dirty_ = true;
  PublishListItemOrder();
}

void UIList::PublishListItemOrder() {
  if (!GetPlatformRenderer() || !list_item_order_dirty_) return;
  list_item_order_dirty_ = false;
  auto& manager = NodeManager::Instance();
  std::unordered_map<ArkUI_NodeHandle, PlatformRenderer*> renderers;
  for (auto* child : children_) {
    if (auto* renderer = child->GetPlatformRenderer()) {
      renderers.emplace(child->DrawNode(), renderer);
    }
  }
  std::vector<std::pair<PlatformRenderer*, int32_t>> items;
  for (auto node = manager.GetFirstChild(container_layout_); node;
       node = manager.GetNextSibling(node)) {
    if (auto it = renderers.find(node); it != renderers.end()) {
      int32_t z_index = 0;
      manager.GetAttributeValues(node, NODE_Z_INDEX, &z_index);
      items.emplace_back(it->second, z_index);
    }
  }
  // Stable sorting retains native child order for equal Z values.
  base::InsertionSort(items.data(), items.size(),
                      [](const auto& left, const auto& right) {
                        return left.second < right.second;
                      });
  list_item_max_z_ = items.empty() ? 0 : items.back().second;
  list_item_next_order_ = static_cast<int32_t>(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    items[i].first->UpdateSiblingOrder(static_cast<int32_t>(i));
  }
}

void UIList::UpdateStickyView() {
  std::pair result = GetScrollOffset();
  UpdateStickyStartView(result.first, result.second);
  UpdateStickyEndView(result.first, result.second);
  PublishListItemOrder();
}

void UIList::AutoScrollStopped() {
  SendScrollEndEvent();
  SetScrollState(list::ScrollState::kIdle);
}

void UIList::InvokeMethod(
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (method == "scrollToPosition") {
    int index{-1};
    float offset{0};
    bool smooth{false};
    int aline_to{0};
    std::string item_key{};
    if (!args.IsTable()) {
      callback(LynxGetUIResult::PARAM_INVALID,
               lepus_value("params is not object!"));
      return;
    }
    auto table = args.Table();
    for (const auto& [k, v] : *table) {
      if (k.IsEqual("position") && v.IsNumber()) {
        index = static_cast<int32_t>(v.Number());
      } else if (k.IsEqual("index") && v.IsNumber()) {
        index = static_cast<int32_t>(v.Number());
      } else if (k.IsEqual("itemKey") && v.IsString()) {
        item_key = v.StdString();
      } else if (k.IsEqual("offset") && v.IsNumber()) {
        offset = v.Number();
      } else if (k.IsEqual("smooth") && v.IsBool()) {
        smooth = v.Bool();
      } else if (k.IsEqual("alignTo") && v.IsString()) {
        const auto& v_str = v.StdString();
        if (v_str == "middle") {
          aline_to = 1;
        } else if (v_str == "bottom") {
          aline_to = 2;
        }
      }
    }

    int resolved_index = index;
    if (!item_key.empty()) {
      int idx_by_key = GetIndexFromItemKey(item_key);
      if (idx_by_key >= 0) {
        resolved_index = idx_by_key;
      }
    }

    if (resolved_index < 0 || resolved_index >= item_keys_.size()) {
      callback(LynxGetUIResult::OPERATION_ERROR,
               lepus_value("position < 0 or position >= data count"));
      return;
    }

    scroll_callback_ = std::move(callback);
    ScrollToPosition(resolved_index, offset, aline_to, smooth);
    if (!smooth) {
      scroll_callback_(LynxGetUIResult::SUCCESS, lepus_value(""));
      scroll_callback_ = nullptr;
    }

  } else if (method == "autoScroll") {
    if (!args.IsTable()) {
      callback(LynxGetUIResult::PARAM_INVALID,
               lepus_value("params is not object!"));
      return;
    }
    float rate{0.f};
    bool start{false};
    bool auto_stop{true};

    auto table = args.Table();
    for (auto& [k, v] : *table) {
      if (k.IsEqual("rate")) {
        if (v.IsNumber()) {
          rate = v.Number();
        } else if (v.IsString()) {
          float screen_size[2] = {0};
          context_->ScreenSize(screen_size);
          rate = LynxUnitUtils::ToVPFromUnitValue(v.StdString(), screen_size[0],
                                                  context_->DevicePixelRatio());
        }
      } else if (k.IsEqual("start") && v.IsBool()) {
        start = v.Bool();
      } else if (k.IsEqual("autoStop") && v.IsBool()) {
        auto_stop = v.Bool();
      }
    }
    InvokeAutoScroll(rate, start, auto_stop, std::move(callback));
  } else if (method == "getVisibleCells") {
    auto array = GetVisibleCells();
    callback(LynxGetUIResult::SUCCESS, lepus_value(array));
  } else if (method == "getScrollInfo") {
    const auto& offset = GetScrollOffset();
    auto scroll_info = lepus::Dictionary::Create();
    scroll_info->SetValue("scrollX", offset.first);
    scroll_info->SetValue("scrollY", offset.second);
    scroll_info->SetValue("maxScrollOffset", GetScrollRange());
    callback(LynxGetUIResult::SUCCESS, lepus_value(std::move(scroll_info)));
  } else if (method == "scrollBy") {
    if (!args.IsTable()) {
      callback(LynxGetUIResult::PARAM_INVALID,
               lepus_value("params is not object!"));
      return;
    }
    float offset{0};
    auto table = args.Table();
    for (const auto& [k, v] : *table) {
      if (k.IsEqual("offset") && v.IsNumber()) {
        offset = v.Number();
      }
    }
    std::vector<float> result = BaseScrollContainer::ScrollBy(offset, offset);
    auto dictionary = lepus::Dictionary::Create();
    if (result.size() >= 4) {
      dictionary->SetValue("consumedX", result[0]);
      dictionary->SetValue("consumedY", result[1]);
      dictionary->SetValue("unconsumedX", result[2]);
      dictionary->SetValue("unconsumedY", result[3]);
    }
    callback(LynxGetUIResult::SUCCESS, lepus_value(std::move(dictionary)));
  } else {
    UIBase::InvokeMethod(method, args, std::move(callback));
  }
}

void UIList::UpdateListContainerInfo(const lepus::Value& params) {
  if (!params.IsTable()) {
    return;
  }
  auto table = params.Table();
  for (const auto& [k, v] : *table) {
    if (k.IsEqual(list::kListContainerInfoItemKeys)) {
      item_keys_.clear();
      if (!v.IsArray()) {
        continue;
      }
      auto& key_data = *v.Array();
      for (size_t i = 0; i < key_data.size(); ++i) {
        const auto& item_key = key_data.get(i);
        if (item_key.IsString()) {
          item_keys_.emplace_back(item_key.StdString());
        }
      }
    } else if (k.IsEqual(list::kListContainerInfoStickyEnd)) {
      sticky_bottom_indexes_.clear();
      if (!v.IsArray()) {
        continue;
      }
      const auto& sticky_bottom_array = *v.Array();
      for (size_t i = 0; i < sticky_bottom_array.size(); ++i) {
        auto& sticky_bottom_item = sticky_bottom_array.get(i);
        if (sticky_bottom_item.IsNumber()) {
          sticky_bottom_indexes_.emplace_back(
              static_cast<int32_t>(sticky_bottom_item.Number()));
        }
      }
    } else if (k.IsEqual(list::kListContainerInfoStickyStart)) {
      sticky_top_indexes_.clear();
      if (!v.IsArray()) {
        continue;
      }
      const auto& sticky_top_item_array = *v.Array();
      for (size_t i = 0; i < sticky_top_item_array.size(); ++i) {
        auto& sticky_top_item = sticky_top_item_array.get(i);
        if (sticky_top_item.IsNumber()) {
          sticky_top_indexes_.emplace_back(
              static_cast<int32_t>(sticky_top_item.Number()));
        }
      }
    }
  }
}

void UIList::AddChild(lynx::tasm::harmony::UIBase* child, int index) {
  if (index == -1) {
    children_.emplace_back(child);
  } else {
    children_.insert(children_.begin() + index, child);
  }
  child->SetParent(this);
  PublishListItemState(static_cast<UIComponent*>(child), false);
}

void UIList::RemoveChild(lynx::tasm::harmony::UIBase* child) {
  PublishListItemState(static_cast<UIComponent*>(child), false);
  child->SetParent(nullptr);
  NodeManager::Instance().RemoveNode(container_layout_, child->DrawNode());
  children_.erase(std::remove(children_.begin(), children_.end(), child),
                  children_.end());
  static_cast<UIComponent*>(child)->SetNodeReadyListener(nullptr);
  PublishListItemOrder();
}

void UIList::OnComponentNodeReady(UIComponent* ui_component) {
  // This callback is invoked by component's onNodeReady(), which means
  // component has valid item-key info, so handle component's item-key changed
  // for sticky.
  if (enable_list_sticky_ && update_sticky_for_diff_ && ui_component) {
    const auto& item_key = ui_component->item_key();
    if (sticky_top_item_key_set_.find(item_key) !=
        sticky_top_item_key_set_.end()) {
      // Update sticky top list item map.
      UpdateStickyItemMap(ui_component, sticky_top_item_map_, true);
    } else if (sticky_bottom_item_key_set_.find(item_key) !=
               sticky_bottom_item_key_set_.end()) {
      // Update sticky bottom list item map.
      UpdateStickyItemMap(ui_component, sticky_bottom_item_map_, true);
    } else {
      // Not sticky top or bottom list item, remove it from map.
      UpdateStickyItemMap(ui_component, sticky_top_item_map_, false);
      UpdateStickyItemMap(ui_component, sticky_bottom_item_map_, false);
    }
  }
  PublishListItemOrder();
}

void UIList::UpdateStickyItemMap(
    UIComponent* ui_component,
    std::unordered_map<std::string, UIComponent*>& sticky_item_map,
    bool is_sticky_item) {
  if (ui_component && !ui_component->item_key().empty()) {
    if (is_sticky_item) {
      const auto& new_updated_item_key = ui_component->item_key();
      auto it = sticky_item_map.end();
      if ((it = sticky_item_map.find(new_updated_item_key)) !=
              sticky_item_map.end() &&
          it->second == ui_component) {
        // No need to update sticky item map.
        return;
      }
      for (it = sticky_item_map.begin(); it != sticky_item_map.end(); ++it) {
        const auto& item_key = it->first;
        UIComponent* component = it->second;
        if (component == ui_component && item_key != new_updated_item_key) {
          // Delete old and insert new <item-key, list-item> pair to finish
          // updating item-key.
          sticky_item_map.erase(it);
          sticky_item_map.emplace(new_updated_item_key, ui_component);
          break;
        }
      }
    } else {
      // The component is not sticky top or bottom list item, remove it from
      // map.
      for (auto it = sticky_item_map.begin(); it != sticky_item_map.end();
           ++it) {
        if (it->second == ui_component) {
          // Delete old <item-key, list-item> pair.
          sticky_item_map.erase(it);
          ResetStickyItem(ui_component);
          break;
        }
      }
    }
  }
}

void UIList::OnMeasure(ArkUI_LayoutConstraint* layout_constraint) {
  // set the layout_constraint for the container view.
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_LIST_ON_MEASURE);
  int32_t max = std::numeric_limits<int32_t>::max();
  ArkUI_LayoutConstraint* constraint = OH_ArkUI_LayoutConstraint_Create();
  OH_ArkUI_LayoutConstraint_SetMinHeight(constraint, 0);
  OH_ArkUI_LayoutConstraint_SetMaxHeight(constraint, max);
  OH_ArkUI_LayoutConstraint_SetMinWidth(constraint, 0);
  OH_ArkUI_LayoutConstraint_SetMaxWidth(constraint, max);
  for (const auto child : children_) {
    NodeManager::Instance().MeasureNode(child->DrawNode(), constraint);
  }
  OH_ArkUI_LayoutConstraint_Dispose(constraint);
  NodeManager::Instance().SetMeasuredSize(
      container_layout_, context_->ScaledDensity() * content_width_,
      context_->ScaledDensity() * content_height_);
  if (engine_scroll_managed_) {
    // A new content size takes effect after measurement. Reapply the absolute
    // target in case the immediate scroll was clamped to the previous range.
    ScheduleComposeScrollProjection();
    return;
  }
  if (base::FloatsLarger(pending_delta_offset_, 0)) {
    if (is_horizontal_) {
      ScrollToAsync(pending_delta_offset_, 0);
    } else {
      ScrollToAsync(0, pending_delta_offset_);
    }
    pending_delta_offset_ = 0;
  }
}

void UIList::ScrollToAsync(float delta_x, float delta_y) {
  const auto& vm = context_->VSyncMonitor();
  if (!vm) {
    return;
  }
  // Note: Use async_delta_scroll_offset_ to record all delta scroll offsets in
  // one vsync period, and invoke ScheduleVSyncSecondaryCallback to make sure
  // every UIList object can receive one vsync call.
  async_delta_offset_.first += delta_x;
  async_delta_offset_.second += delta_y;
  vm->ScheduleVSyncSecondaryCallback(
      reinterpret_cast<uintptr_t>(this),
      [weak_this = weak_from_this()](int64_t, int64_t) {
        auto shared_this = weak_this.lock();
        if (!shared_this) {
          return;
        }
        auto* list = static_cast<UIList*>(shared_this.get());
        auto offset = list->GetScrollOffset();
        list->ScrollTo(offset.first + list->async_delta_offset_.first,
                       offset.second + list->async_delta_offset_.second, false);
        list->async_delta_offset_.first = 0.f;
        list->async_delta_offset_.second = 0.f;
        list->UpdateStickyView();
      });
}

void UIList::OnNodeEvent(ArkUI_NodeEvent* event) {
  auto type = OH_ArkUI_NodeEvent_GetEventType(event);
  // Applying Engine offsets can emit native scroll callbacks. Keep them from
  // feeding the projected state back into Engine.
  if (engine_scroll_managed_ && (type == NODE_SCROLL_EVENT_ON_SCROLL_START ||
                                 type == NODE_SCROLL_EVENT_ON_SCROLL ||
                                 type == NODE_SCROLL_EVENT_ON_SCROLL_STOP ||
                                 type == NODE_SCROLL_EVENT_ON_WILL_SCROLL)) {
    return;
  }
  if (type == NODE_SCROLL_EVENT_ON_DID_SCROLL) {
    PublishScrollState();
    PublishListItemOrder();
  } else if (type == NODE_SCROLL_EVENT_ON_SCROLL_START) {
    HandleScrollStartEvent();
  } else if (type == NODE_SCROLL_EVENT_ON_SCROLL) {
    GestureRecognized();
  } else if (type == NODE_SCROLL_EVENT_ON_SCROLL_STOP) {
    HandleScrollStopEvent();
  } else if (type == NODE_SCROLL_EVENT_ON_WILL_SCROLL) {
    // Note: Handle scroll offset in any scroll state case, because we need to
    // use delta_offset_ from c++ to modify the scroll offset in this
    // ON_WLL_SCROLL EVENT.
    HandleWillScrollEvent(event);
  } else if (type == NODE_TOUCH_EVENT) {
    HandleTouchEvent(event);
  } else if (type == NODE_SCROLL_EVENT_ON_WILL_STOP_DRAGGING) {
    HandleWillStopDraggingEvent(event);
  } else {
    UIBase::OnNodeEvent(event);
  }
}

bool UIList::IsListItem(UIBase* list_item) const {
  if (list_item != nullptr &&
      (list_item->Tag() == "component" || list_item->Tag() == "list-item")) {
    return true;
  }
  return false;
}

void UIList::HandleTouchEvent(ArkUI_NodeEvent* event) {
  if (HasValidSnapFactor()) {
    int32_t action = OH_ArkUI_UIInputEvent_GetAction(
        OH_ArkUI_NodeEvent_GetInputEvent(event));
    switch (action) {
      case UI_TOUCH_EVENT_ACTION_DOWN:
      case UI_TOUCH_EVENT_ACTION_MOVE:
        last_scroll_offset_ = GetScrollOffset();
        break;
      case UI_TOUCH_EVENT_ACTION_UP: {
        if (!IsOnWillStopDraggingSupported() || !HasValidMaxSnapCount()) {
          // Fall back to touch-up single-step snapping when release velocity
          // is unavailable or multi-step snapping is disabled.
          DetectSnapScroll();
        }
        break;
      }
      default:
        break;
    }
  }
}

void UIList::HandleWillStopDraggingEvent(ArkUI_NodeEvent* event) {
  if (HasValidSnapFactor()) {
    std::tuple<int32_t, float, float> scroll_target(-1, 0.f, 0.f);
    auto* component_event = OH_ArkUI_NodeEvent_GetNodeComponentEvent(event);
    // ArkUI provides the velocity in the scroll direction (vp/s) just before
    // the drag ends.
    float velocity = component_event->data[0].f32;
    bool has_velocity = base::FloatsNotEqual(velocity, 0.f);
    bool forward = base::FloatsLarger(0.f, velocity);
    if (HasValidMaxSnapCount()) {
      if (has_velocity) {
        scroll_target = CalculateMultiStepSnapScroll(forward, velocity);
      }
      if (std::get<0>(scroll_target) == -1) {
        scroll_target = CalculateSingleStepSnapScroll(forward, has_velocity);
      }
      ApplySnapScrollTarget(scroll_target);
    }
  }
}

bool UIList::HasValidSnapFactor() const {
  return base::FloatsLargerOrEqual(snap_factor_, 0.f) &&
         base::FloatsLargerOrEqual(1.f, snap_factor_);
}

bool UIList::HasValidMaxSnapCount() const {
  return max_snap_count_ > kDefaultMaxSnapCount;
}

void UIList::DetectSnapScroll() {
  auto scroll_offset = GetScrollOffset();
  bool vertical = IsVerticalScrollView();
  bool forward = false;
  if (vertical) {
    if (last_scroll_offset_.second == scroll_offset.second &&
        scroll_offset.second == 0) {
      // At top
      forward = false;
    } else {
      forward = scroll_offset.second >= last_scroll_offset_.second;
    }
  } else {
    if (last_scroll_offset_.first == scroll_offset.first &&
        scroll_offset.first == 0) {
      // At Left
      forward = false;
    } else {
      forward = scroll_offset.first >= last_scroll_offset_.first;
    }
  }
  bool has_velocity = vertical
                          ? last_scroll_offset_.second != scroll_offset.second
                          : last_scroll_offset_.first != scroll_offset.first;
  auto scroll_target = CalculateSingleStepSnapScroll(forward, has_velocity);
  ApplySnapScrollTarget(scroll_target);
}

UIComponent* UIList::GetItemAtIndex(int32_t index) {
  for (const auto child : children_) {
    if (IsListItem(child)) {
      if (GetIndexFromItemKey(static_cast<UIComponent*>(child)->item_key()) ==
          index) {
        return static_cast<UIComponent*>(child);
      }
    }
  }
  return nullptr;
}

std::pair<float, float> UIList::CalculateOffsets(UIComponent* item) {
  bool vertical = IsVerticalScrollView();
  // Clamp scroll offset to scroll range to make sure that we never paas a litte
  // bit larger value to Harmony scroll component.
  float offset_x =
      vertical
          ? 0
          : std::clamp(item->left_ - (width_ - item->width_) * snap_factor_ +
                           snap_offset_,
                       0.f, GetScrollRange());
  float offset_y =
      vertical
          ? std::clamp(item->top_ - (height_ - item->height_) * snap_factor_ +
                           snap_offset_,
                       0.f, GetScrollRange())
          : 0;
  return std::make_pair(offset_x, offset_y);
}

float UIList::GetScrollRange() {
  ArkUI_IntSize list_size;
  ArkUI_IntSize content_size;
  // Get list size and content size in pixel.
  OH_ArkUI_NodeUtils_GetLayoutSize(node_, &list_size);
  OH_ArkUI_NodeUtils_GetLayoutSize(container_layout_, &content_size);
  // Convert scroll range from pixel to VP, which is the consistent with Harmony
  // scroll component.
  if (IsVerticalScrollView()) {
    return std::max(0, content_size.height - list_size.height) /
           context_->ScaledDensity();
  } else {
    return std::max(0, content_size.width - list_size.width) /
           context_->ScaledDensity();
  }
}

bool UIList::HasParentDrawNode(UIBase* child) const {
  return child->DrawNode() &&
         NodeManager::Instance().GetParent(child->DrawNode()) != nullptr;
}

std::tuple<int32_t, float, float> UIList::CalculateSingleStepSnapScroll(
    bool forward, bool has_velocity) {
  bool vertical = IsVerticalScrollView();
  std::pair scroll_offset = GetScrollOffset();
  UIComponent* closest_item_before_position = nullptr;
  UIComponent* closest_item_after_position = nullptr;
  UIComponent* clamped_item_before_position = nullptr;
  UIComponent* clamped_item_after_position = nullptr;

  float distance_before = std::numeric_limits<float>::lowest();
  float distance_after = std::numeric_limits<float>::max();
  float min_scroll_range = 0.f;
  float max_scroll_range = GetScrollRange();
  float content_offset =
      is_horizontal_ ? scroll_offset.first : scroll_offset.second;

  for (UIBase* child : children_) {
    // Note: use HasParentDrawNode() to make sure that child is on view tree.
    if (IsListItem(child) && HasParentDrawNode(child)) {
      auto* list_item = static_cast<UIComponent*>(child);
      if (vertical ? IsVisibleCellVertical(list_item)
                   : IsVisibleCellHorizontal(list_item)) {
        float item_snap_offset = GetListItemSnapScrollOffset(list_item);
        float clamped_item_snap_offset = item_snap_offset;
        if (item_snap_offset > max_scroll_range) {
          clamped_item_snap_offset = max_scroll_range;
          // Consider child's item_snap_offset may be clamped by
          // max_scroll_range, here we choose the child which has the min
          // item_snap_offset.
          if (!clamped_item_after_position ||
              item_snap_offset <
                  GetListItemSnapScrollOffset(clamped_item_after_position)) {
            clamped_item_after_position = list_item;
          } else {
            // Use clamped_item_after_position instead of current list item.
            list_item = clamped_item_after_position;
          }
        } else if (item_snap_offset < min_scroll_range) {
          clamped_item_snap_offset = min_scroll_range;
          // Consider child's item_snap_offset may be clamped by
          // min_scroll_range, here we choose the child which has the max
          // item_snap_offset.
          if (!clamped_item_before_position ||
              item_snap_offset >
                  GetListItemSnapScrollOffset(clamped_item_before_position)) {
            clamped_item_before_position = list_item;
          } else {
            // Use clamped_item_before_position instead of current list item.
            list_item = clamped_item_before_position;
          }
        }
        float distance = clamped_item_snap_offset - content_offset;
        if (base::FloatsLargerOrEqual(0.f, distance) &&
            distance > distance_before) {
          // Choose child with clamped_item_snap_offset is nearest-before
          // content offset.
          distance_before = distance;
          closest_item_before_position = list_item;
        }
        if (base::FloatsLargerOrEqual(distance, 0.f) &&
            distance < distance_after) {
          // Choose child with clamped_item_snap_offset is nearest-after content
          // offset.
          distance_after = distance;
          closest_item_after_position = list_item;
        }
      }
    }
  }

  int32_t target_position = -1;
  UIComponent* target_item = nullptr;

  if (!has_velocity) {
    if (closest_item_after_position != nullptr &&
        closest_item_before_position != nullptr) {
      if (abs(distance_after) < abs(distance_before)) {
        target_item = closest_item_after_position;
        target_position =
            GetIndexFromItemKey(closest_item_after_position->item_key());
      } else {
        target_item = closest_item_before_position;
        target_position =
            GetIndexFromItemKey(closest_item_before_position->item_key());
      }
    } else if (closest_item_after_position != nullptr) {
      target_item = closest_item_after_position;
      target_position =
          GetIndexFromItemKey(closest_item_after_position->item_key());
    } else if (closest_item_before_position != nullptr) {
      target_item = closest_item_before_position;
      target_position =
          GetIndexFromItemKey(closest_item_before_position->item_key());
    }
  } else {
    // Return the position of the first child from the position, in the
    // direction of the fling
    if (forward && closest_item_after_position != nullptr) {
      target_item = closest_item_after_position;
      target_position =
          GetIndexFromItemKey(closest_item_after_position->item_key());
    } else if (!forward && closest_item_before_position != nullptr) {
      target_item = closest_item_before_position;
      target_position =
          GetIndexFromItemKey(closest_item_before_position->item_key());
    }
  }

  // There is no child in the direction of the fling. Either it doesn't
  // exist (start/end of the list), or it is not yet attached (very rare
  // case when children are larger then the viewport). Extrapolate from the
  // child that is visible to get the position of the view to snap to.
  if (target_item != nullptr) {
    auto offsets = CalculateOffsets(target_item);
    return {target_position, offsets.first, offsets.second};
  }

  UIComponent* visible_item =
      forward ? closest_item_before_position : closest_item_after_position;

  if (visible_item == nullptr) {
    return {-1, scroll_offset.first, scroll_offset.second};
  }

  target_position =
      GetIndexFromItemKey(visible_item->item_key()) + (forward ? 1 : -1);

  if (target_position < 0) {
    target_position = 0;
  }

  if (GetItemAtIndex(target_position) == nullptr) {
    return {-1, scroll_offset.first, scroll_offset.second};
  }

  target_item = GetItemAtIndex(target_position);

  auto offsets = CalculateOffsets(target_item);
  return {target_position, offsets.first, offsets.second};
}

std::tuple<int32_t, float, float> UIList::CalculateMultiStepSnapScroll(
    bool forward, float velocity) {
  bool vertical = IsVerticalScrollView();
  float viewport_size = vertical ? height_ : width_;
  std::pair scroll_offset = GetScrollOffset();
  if (!base::FloatsLarger(viewport_size, 0.f)) {
    return {-1, scroll_offset.first, scroll_offset.second};
  }

  float content_offset =
      is_horizontal_ ? scroll_offset.first : scroll_offset.second;
  float effective_distance =
      CalculateEffectiveFlingDistance(velocity, viewport_size);
  float projected_offset =
      content_offset + (forward ? effective_distance : -effective_distance);
  std::vector<SnapCandidate> candidates =
      CollectDirectionalSnapCandidates(content_offset, forward);
  if (candidates.empty()) {
    return {-1, scroll_offset.first, scroll_offset.second};
  }

  const auto first_candidate_iter =
      std::min_element(candidates.begin(), candidates.end(),
                       [](const SnapCandidate& lhs, const SnapCandidate& rhs) {
                         return std::abs(lhs.distance_to_current) <
                                std::abs(rhs.distance_to_current);
                       });
  SnapCandidate best_candidate = *first_candidate_iter;
  float best_distance = std::abs(best_candidate.offset - projected_offset);
  for (const auto& candidate : candidates) {
    int32_t snap_count =
        std::abs(candidate.position - first_candidate_iter->position) + 1;
    if (snap_count > max_snap_count_) {
      continue;
    }
    float distance = std::abs(candidate.offset - projected_offset);
    if (distance < best_distance) {
      best_distance = distance;
      best_candidate = candidate;
    }
  }

  if (vertical) {
    return {best_candidate.position, 0.f, best_candidate.offset};
  }
  return {best_candidate.position, best_candidate.offset, 0.f};
}

std::vector<UIList::SnapCandidate> UIList::CollectDirectionalSnapCandidates(
    float content_offset, bool forward) {
  std::vector<SnapCandidate> candidates;
  float min_scroll_range = 0.f;
  float max_scroll_range = GetScrollRange();
  bool has_start_candidate = false;
  bool has_end_candidate = false;
  SnapCandidate start_candidate{-1, 0.f, 0.f};
  SnapCandidate end_candidate{-1, 0.f, 0.f};
  float start_candidate_raw_offset = std::numeric_limits<float>::lowest();
  float end_candidate_raw_offset = std::numeric_limits<float>::max();

  for (UIBase* child : children_) {
    if (!IsListItem(child) || !HasParentDrawNode(child)) {
      continue;
    }
    auto* list_item = static_cast<UIComponent*>(child);
    int32_t position = GetIndexFromItemKey(list_item->item_key());
    if (position == -1) {
      continue;
    }

    float item_snap_offset = GetListItemSnapScrollOffset(list_item);
    float snap_offset =
        std::clamp(item_snap_offset, min_scroll_range, max_scroll_range);
    float distance_to_current = snap_offset - content_offset;
    bool directional_candidate =
        (forward && base::FloatsLarger(distance_to_current, 0.f)) ||
        (!forward && base::FloatsLarger(0.f, distance_to_current));
    if (!directional_candidate) {
      continue;
    }

    SnapCandidate candidate{position, snap_offset, distance_to_current};
    // Multiple items can clamp to the same scroll boundary. Keep only the
    // representative nearest to that boundary to avoid duplicate snap pages.
    if (item_snap_offset <= min_scroll_range) {
      if (!has_start_candidate ||
          item_snap_offset > start_candidate_raw_offset) {
        start_candidate = candidate;
        start_candidate_raw_offset = item_snap_offset;
        has_start_candidate = true;
      }
      continue;
    }
    if (item_snap_offset >= max_scroll_range) {
      if (!has_end_candidate || item_snap_offset < end_candidate_raw_offset) {
        end_candidate = candidate;
        end_candidate_raw_offset = item_snap_offset;
        has_end_candidate = true;
      }
      continue;
    }
    candidates.emplace_back(candidate);
  }

  if (has_start_candidate) {
    candidates.emplace_back(start_candidate);
  }
  if (has_end_candidate) {
    candidates.emplace_back(end_candidate);
  }
  return candidates;
}

float UIList::CalculateEffectiveFlingDistance(float velocity,
                                              float viewport_size) const {
  float abs_vel = std::abs(velocity);
  float normalized_velocity =
      std::max(abs_vel - kItemSnapExtraDistanceVelocityThreshold, 0.f) /
      (viewport_size * kItemSnapVelocityToViewportRatio);
  return viewport_size * std::log1p(normalized_velocity) *
         kItemSnapFlingDistanceGain;
}

float UIList::GetListItemSnapScrollOffset(UIComponent* list_item) const {
  if (is_horizontal_) {
    return list_item->left_ - (width_ - list_item->width_) * snap_factor_ +
           snap_offset_;
  } else {
    return list_item->top_ - (height_ - list_item->height_) * snap_factor_ +
           snap_offset_;
  }
}

void UIList::HandleScrollStartEvent() {
  // TODO(zhangkaijie.9): "tag" may need be replaced by prop
  // 'scroll-monitor-tag'
  context_->StartFluencyTrace(Sign(), harmony::kFluencyScrollEvent, "tag");
}

void UIList::HandleScrollStopEvent() {
  SetScrollState(list::ScrollState::kIdle);
  context_->StopFluencyTrace(Sign());
  SendScrollEndEvent();
}

void UIList::ApplySnapScrollTarget(
    const std::tuple<int32_t, float, float>& scroll_target) {
  auto scroll_offset = GetScrollOffset();
  int32_t scroll_position = std::get<0>(scroll_target);
  if (scroll_position != -1) {
    if (scroll_position >= item_keys_.size()) {
      scroll_position =
          std::max(0, static_cast<int32_t>(item_keys_.size() - 1));
    }
    NodeManager::Instance().SetAttributeWithNumberValue(
        node_, NODE_SCROLL_OFFSET, std::get<1>(scroll_target),
        std::get<2>(scroll_target), 250, static_cast<int>(ARKUI_CURVE_SMOOTH),
        0);
  }
  auto dict = lepus::Dictionary::Create();
  dict->SetValue("position", scroll_position);
  dict->SetValue("currentScrollLeft", scroll_offset.first);
  dict->SetValue("currentScrollTop", scroll_offset.second);
  dict->SetValue("targetScrollLeft", std::get<1>(scroll_target));
  dict->SetValue("targetScrollTop", std::get<2>(scroll_target));
  CustomEvent event{Sign(), list::kEventSnap, "detail", lepus_value(dict)};
  context_->SendEvent(event);
}

void UIList::SendScrollEndEvent() {
  auto offset = GetScrollOffset();
  auto param = lepus::Dictionary::Create();
  param->SetValue(list::kScrollInfoDeltaX, 0);
  param->SetValue(list::kScrollInfoDeltaY, 0);
  param->SetValue(list::kScrollInfoScrollLeft, offset.first);
  param->SetValue(list::kScrollInfoScrollTop, offset.second);
  param->SetValue(list::kScrollInfoScrollWidth,
                  is_horizontal_ ? content_width_ : width_);
  param->SetValue(list::kScrollInfoScrollHeight,
                  is_horizontal_ ? height_ : content_height_);
  param->SetValue(list::kScrollInfoListWidth, width_);
  param->SetValue(list::kScrollInfoListHeight, height_);
  CustomEvent event{Sign(), list::kEventScrollEnd, "detail",
                    lepus_value(param)};
  context_->SendEvent(event);
}

void UIList::HandleWillScrollEvent(ArkUI_NodeEvent* event) {
  auto* component_event = OH_ArkUI_NodeEvent_GetNodeComponentEvent(event);
  if (IsEnableNewGesture() && !consume_gesture_) {
    component_event->data[0].f32 = 0.f;
    component_event->data[1].f32 = 0.f;
  }
  // component_event->data[0].f32 and component_event->data[1].f32 is the delta
  // of content offset that will be consumed.
  float delta_offset_x = component_event->data[0].f32;
  float delta_offset_y = component_event->data[1].f32;
  // ARKUI_SCROLL_STATE_IDLE = 0, ARKUI_SCROLL_STATE_SCROLL = 1,
  // ARKUI_SCROLL_STATE_FLING = 2 We can only get 1 or 2 here.
  int32_t scroll_state = component_event->data[2].i32;
  if (scroll_state == ARKUI_SCROLL_STATE_SCROLL) {
    SetScrollState(list::ScrollState::kDragging);
  } else if (scroll_state == ARKUI_SCROLL_STATE_FLING) {
    SetScrollState(list::ScrollState::kFling);
  }
  if (scroll_state_ != list::ScrollState::kNone) {
    std::pair result = GetScrollOffset();
    if (!should_block_scroll_) {
      ScrollByListContainer(
          result.first + delta_offset_x, result.second + delta_offset_y,
          result.first + delta_offset_x, result.second + delta_offset_y);
    }
    float scroll_offset_x = result.first + delta_offset_x;
    float scroll_offset_y = result.second + delta_offset_y;
    if (IsHorizontal()) {
      component_event->data[0].f32 += delta_offset_;
      scroll_offset_x += delta_offset_;
    } else {
      component_event->data[1].f32 += delta_offset_;
      scroll_offset_y += delta_offset_;
    }
    // delta_offset_ is the delta of content offset got from c++ list in
    // UIList::UpdateContentSizeAndOffset() function, so we need to add it to
    // the component_event->data[0].f32 or component_event->data[1].f32 and
    // reset delta_offset_ to 0.
    delta_offset_ = 0;
    UpdateStickyStartView(scroll_offset_x, scroll_offset_y);
    UpdateStickyEndView(scroll_offset_x, scroll_offset_y);
    PublishListItemOrder();
    context_->NotifyUIScroll();
  }
}

void UIList::SetScrollState(list::ScrollState state) {
  if (scroll_state_ != state) {
    this->scroll_state_ = state;
    auto param = lepus::Dictionary::Create();
    param->SetValue("state", static_cast<int>(state));
    if (enable_need_visible_item_info) {
      param->SetValue("attachedCells", GetVisibleCells());
    }
    CustomEvent event{Sign(), list::kEventScrollStateChange, "detail",
                      lepus_value(param)};
    context_->SendEvent(event);
  }
}

void UIList::ScrollByListContainer(float content_offset_x,
                                   float content_offset_y, float original_x,
                                   float original_y) {
  if (list_container_proxy_) {
    list_container_proxy_->ScrollByListContainer(
        Sign(), content_offset_x, content_offset_y, original_x, original_y);
  } else {
    context_->ScrollByListContainer(Sign(), content_offset_x, content_offset_y,
                                    original_x, original_y);
  }
}

void UIList::ScrollToPosition(int index, float offset, int align, bool smooth) {
  if (list_container_proxy_) {
    list_container_proxy_->ScrollToPosition(Sign(), index, offset, align,
                                            smooth);
  } else {
    context_->ScrollToPosition(Sign(), index, offset, align, smooth);
  }

  if (!smooth) {
    SendScrollEndEvent();
  }
}

void UIList::ScrollStopped() {
  if (scroll_callback_) {
    scroll_callback_(LynxGetUIResult::SUCCESS, lepus_value(""));
    scroll_callback_ = nullptr;
  }
  if (list_container_proxy_) {
    list_container_proxy_->ScrollStopped(Sign());
  } else {
    context_->ScrollStopped(Sign());
  }

  SendScrollEndEvent();
  SetScrollState(list::ScrollState::kIdle);
}

void UIList::UpdateContentSizeAndOffset(float content_size, float delta_x,
                                        float delta_y,
                                        bool is_init_scroll_offset,
                                        bool from_layout) {
  // record last main_size
  float last_content_size = is_horizontal_ ? content_width_ : content_height_;
  // update the latest size
  if (is_horizontal_) {
    if (content_size != content_width_ || height_ != content_height_) {
      UpdateContentSize(content_size, height_);
    }
  } else {
    if (width_ != content_width_ || content_size != content_height_) {
      UpdateContentSize(width_, content_size);
    }
  }
  float delta_scroll_offset = is_horizontal_ ? delta_x : delta_y;
  if (!base::FloatsEqual(delta_scroll_offset, 0.f)) {
    should_block_scroll_ = true;
    if (is_init_scroll_offset) {
      ScrollToAsync(delta_x, delta_y);
    } else {
      if (from_layout) {
        auto offset = GetScrollOffset();
        // The latest "contentSize" can only take effect on the next frame, so
        // need to judge whether you can scroll directly based on the
        // last_content_size.
        if (!base::FloatsLarger(
                GetViewPortSize() + GetScrollDistance() + delta_scroll_offset,
                last_content_size)) {
          ScrollTo(offset.first + delta_x, offset.second + delta_y, false);
        } else {
          // the "delta_y" offset has exceeded the list scroll range area
          pending_delta_offset_ = delta_scroll_offset;
        }
      } else {
        delta_offset_ = delta_scroll_offset;
      }
    }
    should_block_scroll_ = false;
  }
}

void UIList::UpdateContentSize(float width, float height) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_LIST_UPDATE_CONTENT_SIZE);
  BaseScrollContainer::UpdateContentSize(width, height);
  NodeManager::Instance().SetAttributeWithNumberValue(container_layout_,
                                                      NODE_SIZE, width, height);
}

std::pair<float, float> UIList::GetScrollOffset() const {
  return engine_scroll_managed_ ? compose_scroll_offset_
                                : BaseScrollContainer::GetScrollOffset();
}

void UIList::ApplyListScrollState(float scroll_x, float scroll_y,
                                  float content_width, float content_height,
                                  bool cmp_managed) {
  engine_scroll_managed_ = cmp_managed;
  compose_scroll_offset_ = {scroll_x, scroll_y};
  const bool content_size_changed =
      content_width_ != content_width || content_height_ != content_height;
  if (content_size_changed) UpdateContentSize(content_width, content_height);
  BaseScrollContainer::ScrollTo(scroll_x, scroll_y, false);
  UpdateStickyView();
  PublishScrollState();
}

void UIList::ScheduleComposeScrollProjection() {
  const auto& monitor = context_->VSyncMonitor();
  if (!monitor) return;
  monitor->ScheduleVSyncSecondaryCallback(
      reinterpret_cast<uintptr_t>(&compose_scroll_offset_),
      [weak_this = weak_from_this()](int64_t, int64_t) {
        auto shared_this = weak_this.lock();
        if (!shared_this) return;
        auto* list = static_cast<UIList*>(shared_this.get());
        if (!list->engine_scroll_managed_) return;
        list->BaseScrollContainer::ScrollTo(list->compose_scroll_offset_.first,
                                            list->compose_scroll_offset_.second,
                                            false);
        list->UpdateStickyView();
      });
}

void UIList::StartScroller() {
  if (init_smooth_scroll_end_estimated_offset_ < 0) {
    return;
  }

  // set TimingFunctionData
  starlight::TimingFunctionData timing_function_data;
  timing_function_data.timing_func =
      starlight::TimingFunctionType::kEaseInEaseOut;

  // set AnimationData
  starlight::AnimationData data;
  // duration: 250ms
  data.duration = 250;
  data.fill_mode = starlight::AnimationFillModeType::kForwards;
  data.timing_func = timing_function_data;

  if (!smooth_scroller_animator_) {
    smooth_scroller_animator_ =
        std::make_shared<animation::basic::LynxBasicAnimator>(
            data, nullptr,
            animation::basic::LynxBasicAnimator::BasicValueType::FLOAT);

    // register the complete callback
    smooth_scroller_animator_->RegisterEventCallback(
        [weak_this = weak_from_this()]() {
          auto shared_this = weak_this.lock();
          if (!shared_this) {
            return;
          }
          auto list = static_cast<UIList*>(shared_this.get());
          list->ScrollStopped();
        },
        animation::basic::Animation::EventType::End);

    // register the progress callback
    smooth_scroller_animator_->RegisterCustomCallback(
        [weak_this = weak_from_this()](float progress) {
          auto shared_this = weak_this.lock();
          if (!shared_this) {
            return;
          }
          auto list = static_cast<UIList*>(shared_this.get());

          // when clicking a button during the fling process to trigger the
          // smooth process, the execution sequence is
          // startScroller->stopEvent->animatorRunnable.run(), which will cause
          // the scrollState to be incorrect during executing the runnable.
          list->SetScrollState(list::ScrollState::kScrollAnimation);

          float scroll_distance =
              list->init_smooth_scroll_start_offset_ +
              list->content_offset_percent_during_scroll_ * progress *
                  (list->init_smooth_scroll_end_estimated_offset_ -
                   list->init_smooth_scroll_start_offset_);

          if (list->is_horizontal_) {
            list->ScrollTo(scroll_distance, 0, false);
          } else {
            list->ScrollTo(0, scroll_distance, false);
          }
        });
  }

  smooth_scroller_animator_->Start();
}

bool UIList::ShouldCallScroll(float delta_x, float delta_y) {
  bool vertical = !IsHorizontal();
  if ((vertical && delta_y == 0) || (!vertical && delta_x == 0)) {
    return false;
  }
  return true;
}

void UIList::UpdateScrollInfo(bool smooth, float estimated_offset,
                              bool scrolling) {
  if (!scrolling) {
    init_smooth_scroll_end_estimated_offset_ = estimated_offset;
    init_smooth_scroll_start_offset_ = GetScrollDistance();
    StartScroller();
    SetScrollState(list::ScrollState::kScrollAnimation);
  } else {
    if (init_smooth_scroll_end_estimated_offset_ > 0) {
      content_offset_percent_during_scroll_ =
          estimated_offset / init_smooth_scroll_end_estimated_offset_;
    }
  }
}

void UIList::InsertListItemNode(lynx::tasm::harmony::UIComponent* child) {
  if (!child) {
    return;
  }
  child->SetIsListItem(true);
  if (enable_list_sticky_) {
    if (update_sticky_for_diff_) {
      // This method is invoked in FinishLayoutOperation or by c++ list element
      // which means component has valid item-key info.
      const std::string& item_key = child->item_key();
      // Add <item-key, list-item> to map if current component is sticky item,
      // and add list as component node ready listener.
      if (sticky_top_item_key_set_.find(item_key) !=
          sticky_top_item_key_set_.end()) {
        sticky_top_item_map_.emplace(item_key, child);
        child->SetNodeReadyListener(this);
      } else if (sticky_bottom_item_key_set_.find(item_key) !=
                 sticky_bottom_item_key_set_.end()) {
        sticky_bottom_item_map_.emplace(item_key, child);
        child->SetNodeReadyListener(this);
      }
    } else {
      UpdateStickyComponentInfoForUpdateAction(child);
    }
  }
  auto& manager = NodeManager::Instance();
  const bool can_append =
      GetPlatformRenderer() && !list_item_order_dirty_ &&
      list_item_next_order_ > 0 &&
      manager.GetParent(child->DrawNode()) != container_layout_;
  if (manager.InsertNode(container_layout_, child->DrawNode(), -1)) {
    // PlatformRendererHarmony::OnAddChild calls InsertUI and then
    // OnAttachedToFragmentLayerTree. For lists, InsertUI does not attach the
    // list-item view, so that notification cannot reorder it in the native
    // tree. InsertListItemNode runs afterward and appends the view to the end
    // of the container. Notify attachment again after insertion to restore its
    // drawing order.
    child->OnAttachedToFragmentLayerTree();
  }
  if (GetPlatformRenderer() && NodeManager::Instance().GetParent(
                                   child->DrawNode()) == container_layout_) {
    PublishListItemState(child, true);
    int32_t z_index = 0;
    manager.GetAttributeValues(child->DrawNode(), NODE_Z_INDEX, &z_index);
    if (can_append && !manager.GetNextSibling(child->DrawNode()) &&
        z_index >= list_item_max_z_ &&
        list_item_next_order_ < std::numeric_limits<int32_t>::max() &&
        child->GetPlatformRenderer()) {
      // Appending above the published Z range does not change existing ranks.
      child->GetPlatformRenderer()->UpdateSiblingOrder(list_item_next_order_++);
      list_item_max_z_ = z_index;
      list_item_order_dirty_ = false;
    } else {
      PublishListItemOrder();
    }
  }
}

void UIList::RemoveListItemNode(lynx::tasm::harmony::UIComponent* child) {
  if (!child) {
    return;
  }
  child->SetIsListItem(false);
  if (enable_list_sticky_) {
    if (update_sticky_for_diff_) {
      // Remove <item-key, list-item> from map if current component is sticky
      // item. Note: need set node ready listener to null because this component
      // may be reused by any no sticky item.
      const std::string& item_key = child->item_key();
      auto top_item_iter = sticky_top_item_map_.end();
      auto bottom_item_iter = sticky_bottom_item_map_.end();
      if ((top_item_iter = sticky_top_item_map_.find(item_key)) !=
              sticky_top_item_map_.end() &&
          top_item_iter->second == child) {
        sticky_top_item_map_.erase(top_item_iter);
        child->SetNodeReadyListener(nullptr);
        if (enable_recycle_sticky_item_) {
          ResetStickyItem(child);
        }
      } else if ((bottom_item_iter = sticky_bottom_item_map_.find(item_key)) !=
                     sticky_bottom_item_map_.end() &&
                 bottom_item_iter->second == child) {
        sticky_bottom_item_map_.erase(bottom_item_iter);
        child->SetNodeReadyListener(nullptr);
        if (enable_recycle_sticky_item_) {
          ResetStickyItem(child);
        }
      }
    } else {
      UpdateStickyComponentForRemoveAction(child);
    }
  }
  NodeManager::Instance().RemoveNode(container_layout_, child->DrawNode());
  if (GetPlatformRenderer() && NodeManager::Instance().GetParent(
                                   child->DrawNode()) != container_layout_) {
    PublishListItemState(child, false);
    PublishListItemOrder();
  }
}

void UIList::OnLayoutFinish(UIBase* base, int64_t operation_id) {
  if (!base || enable_batch_render_ || enable_insert_platform_view_operation_) {
    return;
  }
  UIComponent* component = static_cast<UIComponent*>(base);
  InsertListItemNode(component);
}

int UIList::GetIndexFromItemKey(const std::string& item_key) const {
  if (item_key.empty()) {
    return -1;
  }
  auto it = std::find(item_keys_.begin(), item_keys_.end(), item_key);

  if (it != item_keys_.end()) {
    // calculate index
    int index = std::distance(item_keys_.begin(), it);
    return index;
  } else {
    return -1;
  }
}

void UIList::UpdateStickyComponentInfoForUpdateAction(UIComponent* component) {
  auto index = GetIndexFromItemKey(component->item_key());
  if (index < 0 || index >= item_keys_.size()) {
    return;
  }
  // update sticky top
  auto top_iterator =
      std::find(sticky_top_indexes_.begin(), sticky_top_indexes_.end(), index);
  if (top_iterator != sticky_top_indexes_.end()) {
    sticky_top_items_[index] = component;
  }
  // update sticky bottom
  auto bottom_iterator = std::find(sticky_bottom_indexes_.begin(),
                                   sticky_bottom_indexes_.end(), index);
  if (bottom_iterator != sticky_bottom_indexes_.end()) {
    sticky_bottom_items_[index] = component;
  }
}

void UIList::UpdateStickyComponentForRemoveAction(UIComponent* component) {
  auto index = GetIndexFromItemKey(component->item_key());
  if (sticky_top_items_.erase(index) && enable_recycle_sticky_item_) {
    ResetStickyItem(component);
  }
  if (sticky_bottom_items_.erase(index) && enable_recycle_sticky_item_) {
    ResetStickyItem(component);
  }
}

void UIList::ResetStickyItem(UIComponent* component) {
  if (component) {
    PublishStickyItemState(component, false);
    NodeManager::Instance().SetAttributeWithNumberValue(
        component->DrawNode(), NODE_TRANSLATE, 0, 0, 0);
    NodeManager::Instance().SetAttributeWithNumberValue(
        component->DrawNode(), NODE_Z_INDEX, component->z_index());
    component->SetStickyXOffset(0);
    component->SetStickyYOffset(0);
  }
}

UIComponent* UIList::GetStickyItemWithIndex(int index, bool is_sticky_top) {
  UIComponent* ui_component = nullptr;
  if (update_sticky_for_diff_) {
    const auto& sticky_item_map =
        is_sticky_top ? sticky_top_item_map_ : sticky_bottom_item_map_;
    if (index >= 0 && index < item_keys_.size()) {
      const std::string& item_key = item_keys_[index];
      auto it = sticky_item_map.find(item_key);
      ui_component = it != sticky_item_map.end() ? it->second : nullptr;
    }
  } else {
    const auto& sticky_items =
        is_sticky_top ? sticky_top_items_ : sticky_bottom_items_;
    auto it = sticky_items.find(index);
    ui_component = it != sticky_items.end() ? it->second : nullptr;
  }
  return ui_component;
}

void UIList::UpdateStickyStartView(float scroll_offset_x,
                                   float scroll_offset_y) {
  if (!enable_list_sticky_) {
    return;
  }
  float offset =
      (!is_horizontal_ ? scroll_offset_y : scroll_offset_x) + sticky_offset_;
  UIComponent* sticky_start_item = nullptr;
  UIComponent* next_sticky_start_item = nullptr;

  for (auto rit = sticky_top_indexes_.rbegin();
       rit != sticky_top_indexes_.rend(); ++rit) {
    UIComponent* element = GetStickyItemWithIndex(*rit, true);
    if (!element) {
      continue;
    }
    float current_offset = !is_horizontal_ ? element->top_ : element->left_;
    if (base::FloatsLarger(current_offset, offset)) {
      next_sticky_start_item = element;
      ResetStickyItem(element);
    } else if (sticky_start_item) {
      ResetStickyItem(element);
    } else {
      sticky_start_item = element;
    }
  }

  if (sticky_start_item) {
    if (prev_sticky_top_item_ != sticky_start_item) {
      if (!is_horizontal_) {
        auto top_param = lepus::Dictionary::Create();
        top_param->SetValue("top", sticky_start_item->item_key());
        CustomEvent top_event{Sign(), "stickytop", "detail",
                              lepus_value(top_param)};
        context_->SendEvent(top_event);
      }
      auto start_param = lepus::Dictionary::Create();
      start_param->SetValue("start", sticky_start_item->item_key());
      CustomEvent start_event{Sign(), "stickystart", "detail",
                              lepus_value(start_param)};
      context_->SendEvent(start_event);

      prev_sticky_top_item_ = sticky_start_item;
    }

    float sticky_start_offset = offset;
    if (next_sticky_start_item) {
      float next_sticky_start_item_distance_from_offset = 0;
      float squash_sticky_start_delta = 0;
      if (!is_horizontal_) {
        next_sticky_start_item_distance_from_offset =
            next_sticky_start_item->top_ - offset;
        squash_sticky_start_delta = sticky_start_item->height_ -
                                    next_sticky_start_item_distance_from_offset;
      } else {
        next_sticky_start_item_distance_from_offset =
            next_sticky_start_item->left_ - offset;
        squash_sticky_start_delta = sticky_start_item->width_ -
                                    next_sticky_start_item_distance_from_offset;
      }

      if (squash_sticky_start_delta > 0) {
        // need push sticky top item to upper
        sticky_start_offset -= squash_sticky_start_delta;
      }
    }
    if (!is_horizontal_) {
      float sticky_y_offset = sticky_start_offset - sticky_start_item->top_;
      sticky_start_item->SetStickyYOffset(sticky_y_offset);
      NodeManager::Instance().SetAttributeWithNumberValue(
          sticky_start_item->DrawNode(), NODE_TRANSLATE, 0, sticky_y_offset, 0);
    } else {
      float sticky_x_offset = sticky_start_offset - sticky_start_item->left_;
      sticky_start_item->SetStickyXOffset(sticky_x_offset);
      NodeManager::Instance().SetAttributeWithNumberValue(
          sticky_start_item->DrawNode(), NODE_TRANSLATE, sticky_x_offset, 0, 0);
    }

    PublishStickyItemState(sticky_start_item, true);
    NodeManager::Instance().SetAttributeWithNumberValue(
        sticky_start_item->DrawNode(), NODE_Z_INDEX,
        std::numeric_limits<int32_t>::max());
  }
}

void UIList::UpdateStickyEndView(float scroll_offset_x, float scroll_offset_y) {
  if (!enable_list_sticky_) {
    return;
  }

  float offset = 0;

  if (!is_horizontal_) {
    offset = scroll_offset_y + height_ - sticky_offset_;
  } else {
    offset = scroll_offset_x + width_ - sticky_offset_;
  }

  UIComponent* sticky_end_item = nullptr;
  UIComponent* next_sticky_end_item = nullptr;

  for (auto index : sticky_bottom_indexes_) {
    UIComponent* element = GetStickyItemWithIndex(index, false);
    if (!element) {
      continue;
    }
    float current_offset = !is_horizontal_ ? (element->top_ + element->height_)
                                           : (element->left_ + element->width_);

    if (base::FloatsLarger(offset, current_offset)) {
      next_sticky_end_item = element;
      ResetStickyItem(element);
    } else if (sticky_end_item != nullptr) {
      ResetStickyItem(element);
    } else {
      sticky_end_item = element;
    }
  }

  if (sticky_end_item) {
    if (prev_sticky_bottom_item_ != sticky_end_item) {
      if (!is_horizontal_) {
        auto bottom_param = lepus::Dictionary::Create();
        bottom_param->SetValue("bottom", sticky_end_item->item_key());
        CustomEvent bottom_event{Sign(), "stickybottom", "detail",
                                 lepus_value(bottom_param)};
        context_->SendEvent(bottom_event);
      }

      auto end_param = lepus::Dictionary::Create();
      end_param->SetValue("end", sticky_end_item->item_key());
      CustomEvent end_event{Sign(), "stickyend", "detail",
                            lepus_value(end_param)};
      context_->SendEvent(end_event);

      prev_sticky_bottom_item_ = sticky_end_item;
    }

    float sticky_start_offset =
        offset -
        (!is_horizontal_ ? sticky_end_item->height_ : sticky_end_item->width_);
    if (next_sticky_end_item) {
      float next_sticky_item_distance_from_offset = 0;
      float squash_sticky_start_delta = 0;

      if (!is_horizontal_) {
        next_sticky_item_distance_from_offset =
            offset - next_sticky_end_item->top_ - next_sticky_end_item->height_;
        squash_sticky_start_delta =
            sticky_end_item->height_ - next_sticky_item_distance_from_offset;
      } else {
        next_sticky_item_distance_from_offset =
            offset - next_sticky_end_item->left_ - next_sticky_end_item->width_;
        squash_sticky_start_delta =
            sticky_end_item->width_ - next_sticky_item_distance_from_offset;
      }

      if (squash_sticky_start_delta > 0) {
        // need push sticky top item to upper
        sticky_start_offset += squash_sticky_start_delta;
      }
    }

    if (!is_horizontal_) {
      float sticky_y_offset = sticky_start_offset - sticky_end_item->top_;
      sticky_end_item->SetStickyYOffset(sticky_y_offset);
      NodeManager::Instance().SetAttributeWithNumberValue(
          sticky_end_item->DrawNode(), NODE_TRANSLATE, 0, sticky_y_offset, 0);
    } else {
      float sticky_x_offset = sticky_start_offset - sticky_end_item->left_;
      sticky_end_item->SetStickyXOffset(sticky_x_offset);
      NodeManager::Instance().SetAttributeWithNumberValue(
          sticky_end_item->DrawNode(), NODE_TRANSLATE, sticky_x_offset, 0, 0);
    }

    PublishStickyItemState(sticky_end_item, true);
    NodeManager::Instance().SetAttributeWithNumberValue(
        sticky_end_item->DrawNode(), NODE_Z_INDEX,
        std::numeric_limits<int32_t>::max());
  }
}

void UIList::InvokeAutoScroll(
    float rate, bool start, bool auto_stop,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (auto_scroller_) {
    SetScrollState(list::ScrollState::kScrollAnimation);
    auto_scroller_->AutoScroll(rate, start, auto_stop, std::move(callback));
  }
}

fml::RefPtr<lepus::CArray> UIList::GetVisibleCells() const {
  auto array = lepus::CArray::Create();
  bool vertical = !IsHorizontal();
  float scroll_x = GetScrollOffset().first;
  float scroll_y = GetScrollOffset().second;
  std::vector<UIBase*> visible_children;
  for (UIBase* child : children_) {
    if (IsListItem(child) && HasParentDrawNode(child)) {
      if (vertical
              ? IsVisibleCellVertical(static_cast<UIComponent*>(child))
              : IsVisibleCellHorizontal(static_cast<UIComponent*>(child))) {
        visible_children.emplace_back(child);
      }
    }
  }
  if (!visible_children.empty()) {
    std::sort(visible_children.begin(), visible_children.end(),
              [this](UIBase* lhs, UIBase* rhs) {
                return GetIndexFromItemKey(
                           static_cast<UIComponent*>(lhs)->item_key()) <
                       GetIndexFromItemKey(
                           static_cast<UIComponent*>(rhs)->item_key());
              });
    for (UIBase* child : visible_children) {
      auto param = lepus::Dictionary::Create();
      param->SetValue("id", child->IdSelector());
      auto index =
          GetIndexFromItemKey(static_cast<UIComponent*>(child)->item_key());
      param->SetValue("position", index);
      param->SetValue("index", index);
      param->SetValue("itemKey", static_cast<UIComponent*>(child)->item_key());
      param->SetValue("top", child->top_ - scroll_y);
      param->SetValue("bottom", child->top_ + child->height_ - scroll_y);
      param->SetValue("left", child->left_ - scroll_x);
      param->SetValue("right", child->left_ + child->width_ - scroll_x);
      array->emplace_back(std::move(param));
    }
  }
  return array;
}

bool UIList::IsVisibleCellVertical(UIComponent* component) const {
  float min_y = component->ViewTop();
  float max_y = min_y + component->height_;
  float offset_min_y = GetScrollOffset().second;
  float offset_max_y = offset_min_y + height_;
  return ((min_y <= offset_min_y && max_y >= offset_min_y) ||
          (min_y <= offset_max_y && max_y >= offset_max_y) ||
          (min_y >= offset_min_y && max_y <= offset_max_y));
}

bool UIList::IsVisibleCellHorizontal(UIComponent* component) const {
  float min_x = component->ViewLeft();
  float max_x = min_x + component->width_;
  float offset_min_x = GetScrollOffset().first;
  float offset_max_x = offset_min_x + width_;
  return ((min_x <= offset_min_x && max_x >= offset_min_x) ||
          (min_x <= offset_max_x && max_x >= offset_max_x) ||
          (min_x >= offset_min_x && max_x <= offset_max_x));
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

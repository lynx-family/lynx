// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"

#include <memory>
#include <utility>

#include "base/include/float_comparison.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_dispatcher.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
namespace lynx {
namespace tasm {
namespace harmony {
UIRoot::UIRoot(LynxContext* context, int sign, const std::string& tag)
    : UIView(context, ARKUI_NODE_STACK, sign, tag) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_ROOT_CONSTRUCTOR);
  root_proxy_ = NodeManager::Instance().CreateNode(ARKUI_NODE_STACK);
  normal_sibling_ = NodeManager::Instance().CreateNode(ARKUI_NODE_STACK);
  transparent_sibling_ = NodeManager::Instance().CreateNode(ARKUI_NODE_STACK);

  NodeManager::Instance().InsertNode(root_proxy_, normal_sibling_, 0);
  NodeManager::Instance().InsertNode(root_proxy_, transparent_sibling_, 1);
  NodeManager::Instance().InsertNode(normal_sibling_, node_, 0);
  NodeManager::Instance().SetAttributeWithNumberValue(
      transparent_sibling_, NODE_HIT_TEST_BEHAVIOR,
      static_cast<int32_t>(ARKUI_HIT_TEST_MODE_TRANSPARENT));
  ArkUI_NumberValue change_ratio[] = {{.f32 = 0.01f}};
  ArkUI_AttributeItem item{
      .value = change_ratio,
      .size = sizeof(change_ratio) / sizeof(ArkUI_NumberValue)};
  NodeManager::Instance().SetAttribute(root_proxy_,
                                       NODE_VISIBLE_AREA_CHANGE_RATIO, &item);
  // Exclude infrastructure nodes while keeping their descendants accessible.
  for (auto node :
       {root_proxy_, normal_sibling_, transparent_sibling_, node_}) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        node, NODE_ACCESSIBILITY_MODE,
        static_cast<int32_t>(ARKUI_ACCESSIBILITY_MODE_DISABLED));
  }
  NodeManager::Instance().AddNodeEventReceiver(transparent_sibling_,
                                               UIBase::EventReceiver);
  NodeManager::Instance().AddNodeEventReceiver(root_proxy_,
                                               UIBase::EventReceiver);
  NodeManager::Instance().RegisterNodeEvent(transparent_sibling_,
                                            NODE_TOUCH_EVENT, this);
  NodeManager::Instance().RegisterNodeEvent(normal_sibling_, NODE_TOUCH_EVENT,
                                            this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_,
                                            NODE_ON_TOUCH_INTERCEPT, this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_, NODE_TOUCH_EVENT,
                                            this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_, NODE_ON_FOCUS, this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_, NODE_ON_BLUR, this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_, NODE_EVENT_ON_ATTACH,
                                            this);
  NodeManager::Instance().RegisterNodeEvent(root_proxy_, NODE_EVENT_ON_DETACH,
                                            this);
  NodeManager::Instance().RegisterNodeEvent(
      root_proxy_, NODE_EVENT_ON_VISIBLE_AREA_CHANGE, this);
}

UIRoot::~UIRoot() {
  if (are_gestures_attached_) {
    context_->DetachGesturesFromRoot(this);
    are_gestures_attached_ = false;
  }
  DetachFromParent();
  if (node_content_) {
    OH_ArkUI_NodeContent_RemoveNode(node_content_->NodeContentHandle(),
                                    root_proxy_);
  }

  NodeManager::Instance().RemoveNodeEventReceiver(transparent_sibling_,
                                                  UIBase::EventReceiver);
  NodeManager::Instance().UnregisterNodeEvent(transparent_sibling_,
                                              NODE_TOUCH_EVENT);
  NodeManager::Instance().UnregisterNodeEvent(normal_sibling_,
                                              NODE_TOUCH_EVENT);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_,
                                              NODE_ON_TOUCH_INTERCEPT);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_, NODE_TOUCH_EVENT);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_, NODE_ON_FOCUS);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_, NODE_ON_BLUR);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_,
                                              NODE_EVENT_ON_ATTACH);
  NodeManager::Instance().UnregisterNodeEvent(root_proxy_,
                                              NODE_EVENT_ON_DETACH);
  if (is_position_change_observation_enabled_) {
    NodeManager::Instance().UnregisterNodeEvent(root_proxy_,
                                                NODE_EVENT_ON_AREA_CHANGE);
  }
  NodeManager::Instance().UnregisterNodeEvent(
      root_proxy_, NODE_EVENT_ON_VISIBLE_AREA_CHANGE);
  NodeManager::Instance().DisposeNode(root_proxy_);
  NodeManager::Instance().DisposeNode(normal_sibling_);
  NodeManager::Instance().DisposeNode(transparent_sibling_);
}

void UIRoot::UpdateLayout(float left, float top, float width, float height,
                          const float* paddings, const float* margins,
                          const float* sticky, float max_height,
                          uint32_t node_index) {
  UIBase::UpdateLayout(left, top, width, height, paddings, margins, sticky,
                       max_height, node_index);
  NodeManager::Instance().SetAttributeWithNumberValue(root_proxy_, NODE_WIDTH,
                                                      width);
  NodeManager::Instance().SetAttributeWithNumberValue(root_proxy_, NODE_HEIGHT,
                                                      height);
  NodeManager::Instance().SetAttributeWithNumberValue(root_proxy_,
                                                      NODE_POSITION, left, top);
  NodeManager::Instance().SetAttributeWithNumberValue(normal_sibling_,
                                                      NODE_WIDTH, width);
  NodeManager::Instance().SetAttributeWithNumberValue(normal_sibling_,
                                                      NODE_HEIGHT, height);
  NodeManager::Instance().SetAttributeWithNumberValue(transparent_sibling_,
                                                      NODE_WIDTH, width);
  NodeManager::Instance().SetAttributeWithNumberValue(transparent_sibling_,
                                                      NODE_HEIGHT, height);
  UIBase::RequestLayout();
}

void UIRoot::OnNodeEvent(ArkUI_NodeEvent* event) {
  auto event_type = OH_ArkUI_NodeEvent_GetEventType(event);
  auto* owner = context_->GetUIOwner();
  auto* dispatcher = owner ? owner->GetEventDispatcher() : nullptr;
  if (is_child_lynx_page_ui_ && (event_type == NODE_ON_TOUCH_INTERCEPT ||
                                 event_type == NODE_TOUCH_EVENT)) {
    return;
  }
  if (event_type == NODE_EVENT_ON_VISIBLE_AREA_CHANGE) {
    ArkUI_NodeComponentEvent* visible_event =
        OH_ArkUI_NodeEvent_GetNodeComponentEvent(event);
    is_root_visible_ = visible_event->data[0].i32;
    context_->NotifyUIScroll();
  } else if (event_type == NODE_EVENT_ON_ATTACH) {
    is_root_attached_ = true;
    context_->OnRootAttachedToViewTree();
    if (auto ref = context_->GetNativePaintingContext()) {
      ref->SetIntersectionObserverHostAttached(true);
      if (dispatcher) {
        ref->NotifyInputRootStateChanged(Sign(), true, false);
      }
    }
  } else if (event_type == NODE_EVENT_ON_DETACH) {
    is_root_attached_ = false;
    if (auto ref = context_->GetNativePaintingContext()) {
      ref->SetIntersectionObserverHostAttached(false);
      if (dispatcher) {
        ref->NotifyInputRootStateChanged(Sign(), false, false);
      }
    }
    context_->OnRootDetachedFromViewTree();
  } else if (event_type == NODE_ON_FOCUS || event_type == NODE_ON_BLUR) {
    if (dispatcher) {
      const bool focused =
          event_type == NODE_ON_FOCUS && dispatcher->InputWindowFocused();
      if (auto input_context = context_->GetNativePaintingContext()) {
        input_context->NotifyInputRootStateChanged(Sign(), is_root_attached_,
                                                   focused);
      }
    }
  } else if (event_type == NODE_EVENT_ON_AREA_CHANGE) {
    if (auto* owner = context_->GetUIOwner(); owner != nullptr) {
      owner->RequestPositionChangeEvents();
    }
  } else if (event_type == NODE_ON_TOUCH_INTERCEPT) {
    auto* input = OH_ArkUI_NodeEvent_GetInputEvent(event);
    const bool raw_input_enabled =
        dispatcher && dispatcher->RawInputExclusive();
    if (!raw_input_enabled) {
      context_->OnTouchEvent(input, context_->Root());
    }
    if (raw_input_enabled || context_->EventThrough()) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          transparent_sibling_, NODE_HIT_TEST_BEHAVIOR,
          static_cast<int32_t>(ARKUI_HIT_TEST_MODE_DEFAULT));
    }
    context_->UpdateNativeInteractionEnabledForTree(context_->Root());
  } else if (event_type == NODE_TOUCH_EVENT) {
    ArkUI_UIInputEvent* touch_event = OH_ArkUI_NodeEvent_GetInputEvent(event);
    if (OH_ArkUI_NodeEvent_GetNodeHandle(event) == root_proxy_) {
      if (dispatcher && dispatcher->RawInputExclusive()) {
        OH_ArkUI_PointerEvent_SetStopPropagation(touch_event, true);
        context_->OnTouchEvent(touch_event, this);
      }
      return;
    }
    if (OH_ArkUI_NodeEvent_GetNodeHandle(event) == normal_sibling_ &&
        context_->ShouldBlockNativeEvent()) {
      OH_ArkUI_PointerEvent_SetStopPropagation(touch_event, true);
    }
    if (OH_ArkUI_NodeEvent_GetNodeHandle(event) != transparent_sibling_) {
      return;
    }
    if (dispatcher && dispatcher->RawInputExclusive()) {
      return;
    }
    auto touch_action = OH_ArkUI_UIInputEvent_GetAction(touch_event);
    if (touch_action == UI_TOUCH_EVENT_ACTION_UP ||
        touch_action == UI_TOUCH_EVENT_ACTION_CANCEL) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          transparent_sibling_, NODE_HIT_TEST_BEHAVIOR,
          static_cast<int32_t>(ARKUI_HIT_TEST_MODE_TRANSPARENT));
    }
    if (touch_action == UI_TOUCH_EVENT_ACTION_DOWN ||
        context_->EventThrough()) {
      return;
    }
    context_->OnTouchEvent(touch_event, this);
  }
}

ArkUI_NodeHandle UIRoot::GetProxyNode() { return root_proxy_; }

void UIRoot::AttachToNodeContent(NativeNodeContent* content) {
  node_content_ = std::unique_ptr<NativeNodeContent>(content);
  // FIXME(chengjunnan): adpat to draw node.
  OH_ArkUI_NodeContent_AddNode(content->NodeContentHandle(), root_proxy_);
  node_content_->SetUI(this);
}

bool UIRoot::AttachToParent(ArkUI_NodeHandle parent) {
  if (parent_node_ == parent) {
    return true;
  }
  DetachFromParent();
  if (!parent || !NodeManager::Instance().InsertNode(parent, root_proxy_, 0)) {
    return false;
  }
  parent_node_ = parent;
  return true;
}

void UIRoot::DetachFromParent() {
  if (!parent_node_) {
    return;
  }
  NodeManager::Instance().RemoveNode(parent_node_, root_proxy_);
  parent_node_ = nullptr;
}

bool UIRoot::IsRoot() { return true; }

bool UIRoot::IsVisible() {
  return is_root_attached_ && UIBase::IsVisible() &&
         (!context_->EnableHarmonyVisibleAreaChangeForExposure() ||
          is_root_visible_);
}

void UIRoot::SetPositionChangeObservationEnabled(bool enabled) {
  if (is_position_change_observation_enabled_ == enabled) {
    return;
  }
  is_position_change_observation_enabled_ = enabled;
  if (enabled) {
    NodeManager::Instance().RegisterNodeEvent(root_proxy_,
                                              NODE_EVENT_ON_AREA_CHANGE, this);
  } else {
    NodeManager::Instance().UnregisterNodeEvent(root_proxy_,
                                                NODE_EVENT_ON_AREA_CHANGE);
  }
}

void UIRoot::OnNodeReady() {
  UIBase::OnNodeReady();
  if (!is_child_lynx_page_ui_ && !are_gestures_attached_) {
    context_->AttachGesturesToRoot(this);
    are_gestures_attached_ = true;
  }
  if (DrawNode() != Node()) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_ACCESSIBILITY_MODE,
        static_cast<int32_t>(ARKUI_ACCESSIBILITY_MODE_DISABLED));
  }
}

bool UIRoot::EventThrough(float point[2]) {
  bool is_event_through = UIBase::EventThrough(point);
  if (!is_event_through) {
    is_event_through |= context_->EnableEventThrough();
  }

  if (event_through_active_regions_.empty()) {
    return is_event_through;
  }

  bool is_hit_event_through_active_regions = false;
  for (const auto& region : event_through_active_regions_) {
    float x = region[0].GetValue(width_);
    float y = region[1].GetValue(height_);
    float w = region[2].GetValue(width_);
    float h = region[3].GetValue(height_);
    is_hit_event_through_active_regions =
        base::FloatsLargerOrEqual(point[0], x) &&
        base::FloatsLargerOrEqual(x + w, point[0]) &&
        base::FloatsLargerOrEqual(point[1], y) &&
        base::FloatsLargerOrEqual(y + h, point[1]);
    if (is_hit_event_through_active_regions) {
      break;
    }
  }
  return is_hit_event_through_active_regions ? is_event_through
                                             : !is_event_through;
}

std::weak_ptr<EventTarget> UIRoot::ParentLynxPageUI() {
  return parent_lynx_page_ui_;
}

void UIRoot::SetParentLynxPageUI(std::weak_ptr<EventTarget> parent) {
  is_child_lynx_page_ui_ = !parent.expired();
  parent_lynx_page_ui_ = std::move(parent);
  if (is_child_lynx_page_ui_ && are_gestures_attached_) {
    context_->DetachGesturesFromRoot(this);
    are_gestures_attached_ = false;
  }
}

EventTarget::LynxPageUIMap* UIRoot::ChildrenLynxPageUI() {
  return children_lynx_page_ui_map_.get();
}

void UIRoot::SetChildrenLynxPageUI(EventTarget::LynxPageUIMap children) {
  children_lynx_page_ui_map_ =
      std::make_unique<EventTarget::LynxPageUIMap>(std::move(children));
}

bool UIRoot::GetOffsetToScreen(float offset_screen[2]) {
  if (!offset_screen) {
    return false;
  }
  offset_screen[0] = 0.f;
  offset_screen[1] = 0.f;
  ArkUI_IntOffset page_offset{};
  if (OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
          root_proxy_, &page_offset) != ARKUI_ERROR_CODE_NO_ERROR) {
    return false;
  }
  const float scaled_density = context_ ? context_->ScaledDensity() : 0.f;
  if (!(scaled_density > 0.f)) {
    return false;
  }
  offset_screen[0] = page_offset.x / scaled_density;
  offset_screen[1] = page_offset.y / scaled_density;
  return true;
}

bool UIRoot::GetOffsetToWindow(float offset_window[2]) {
  ArkUI_IntOffset page_offset{};
  if (OH_ArkUI_NodeUtils_GetPositionWithTranslateInWindow(
          root_proxy_, &page_offset) != ARKUI_ERROR_CODE_NO_ERROR) {
    return false;
  }
  const float scaled_density = context_->ScaledDensity();
  if (!(scaled_density > 0.f)) {
    return false;
  }
  offset_window[0] = page_offset.x / scaled_density;
  offset_window[1] = page_offset.y / scaled_density;
  return true;
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"

#include <chrono>
#include <mutex>
#include <string>
#include <utility>

#include "base/include/closure.h"
#include "base/include/fml/task_runner.h"
#include "core/services/timing_handler/timing_constants.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/custom_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_target.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/gesture_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/lynx_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/touch_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/frame_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/image_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/inline_placeholder_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/inline_text_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/inline_truncation_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/js_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/raw_text_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/shadow_node_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/text_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/scroll/lynx_ui_scroll_view.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_bounce.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_frame.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_new_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_scroll.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_text.h"

namespace lynx {
namespace tasm {
namespace harmony {

namespace {
std::unordered_map<std::string, LynxContext::PageLifecycleFactory>&
PageLifecycleFactories() {
  static base::NoDestructor<
      std::unordered_map<std::string, LynxContext::PageLifecycleFactory>>
      factories;
  return *factories;
}
}  // namespace

void LynxContext::RegisterPageLifecycleFactory(const std::string& key,
                                               PageLifecycleFactory factory) {
  PageLifecycleFactories().emplace(key, std::move(factory));
}

std::shared_ptr<LynxContext::PageLifecycleListener>
LynxContext::GetPageLifecycleListener(const std::string& key) const {
  auto it = page_lifecycle_listeners_.find(key);
  return it == page_lifecycle_listeners_.end() ? nullptr : it->second;
}

void LynxContext::NotifyPageDestroyed() {
  std::call_once(page_destroyed_, [this]() {
    for (const auto& entry : page_lifecycle_listeners_) {
      entry.second->OnPageDestroy();
    }
  });
}

void LynxContext::SetWindowInfo(int32_t window_id, int32_t window_left_px,
                                int32_t window_top_px) {
  window_id_ = window_id;
  window_left_px_ = window_left_px;
  window_top_px_ = window_top_px;
  if (ui_owner_ != nullptr) {
    ui_owner_->RequestPositionChangeEvents();
  }
}

std::unordered_map<std::string, LynxContext::NodeInfo>&
LynxContext::GetCAPINodeInfoMap() {
  static base::NoDestructor<
      std::unordered_map<std::string, LynxContext::NodeInfo>>
      kNodeTypeInfoMap{{
          {"text",
           {UIText::Make, TextShadowNode::Make, LayoutNodeType::CUSTOM}},
          {"x-text",
           {UIText::Make, TextShadowNode::Make, LayoutNodeType::CUSTOM}},
          {"raw-text",
           {nullptr, RawTextShadowNode::Make,
            LayoutNodeType::CUSTOM | LayoutNodeType::VIRTUAL}},
          {"inline-truncation",
           {nullptr, InlineTruncationShadowNode::Make,
            LayoutNodeType::CUSTOM | LayoutNodeType::VIRTUAL}},
          {"inline-text",
           {nullptr, InlineTextShadowNode::Make,
            LayoutNodeType::CUSTOM | LayoutNodeType::VIRTUAL}},
          {"x-inline-truncation",
           {nullptr, InlineTruncationShadowNode::Make,
            LayoutNodeType::CUSTOM | LayoutNodeType::VIRTUAL}},
          {"x-inline-text",
           {nullptr, InlineTextShadowNode::Make,
            LayoutNodeType::CUSTOM | LayoutNodeType::VIRTUAL}},
          {"view", {UIView::Make}},
          {"origin-image",
           {UIImage::Make, ImageShadowNode::Make, LayoutNodeType::CUSTOM}},
          {"image",
           {UIImage::Make, ImageShadowNode::Make, LayoutNodeType::CUSTOM}},
          {"filter-image",
           {UIImage::Make, ImageShadowNode::Make, LayoutNodeType::CUSTOM}},
          // Node type is common because the layout logic of inline image and
          // inline view is the same.
          {"inline-image",
           {UIImage::Make, InlinePlaceholderShadowNode::Make,
            LayoutNodeType::COMMON}},
          {"x-inline-image",
           {UIImage::Make, InlinePlaceholderShadowNode::Make,
            LayoutNodeType::COMMON}},

          {"component", {UIComponent::Make}},
          {"list", {UIList::Make}},
          {"list-container", {UIList::Make}},
          {"list-item", {UIComponent::Make}},
          {"scroll-view", {UIScroll::Make}},
          {"bounce-view", {UIBounce::Make}},
          {"scroll-view-new-arch", {LynxUIScrollView::Make}},
          {"frame",
           {UIFrame::Make, FrameShadowNode::Make, LayoutNodeType::CUSTOM}},
      }};
  return *kNodeTypeInfoMap;
}

LynxContext::~LynxContext() {
  NotifyPageDestroyed();
  DCHECK(!host_);
  DCHECK(!ui_owner_);
  DCHECK(!node_owner_);
  LOGD("~LynxContext");
}

void LynxContext::SetEnableMultiTouch(bool enable_multi_touch) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetEnableMultiTouch(enable_multi_touch);
}

void LynxContext::SetTapSlop(const std::string& tap_slop) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetTapSlop(tap_slop);
}

void LynxContext::SetHasTouchPseudo(bool has_touch_pseudo) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetHasTouchPseudo(has_touch_pseudo);
}

void LynxContext::SetEnableFiberTargetOnlyDestroy(bool enable) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetEnableFiberTargetOnlyDestroy(enable);
}

void LynxContext::SetEnableHarmonyNewOverlay(bool enable_new_overlay) {
  enable_harmony_new_overlay_ = enable_new_overlay;
}

void LynxContext::SetLongPressDuration(int32_t long_press_duration) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetLongPressDuration(long_press_duration);
}

void LynxContext::SendEvent(const LynxEvent& event) const {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SendEvent(event);
}

bool LynxContext::StartEventGenerate(const TouchEvent& touch_event) const {
  if (!engine_proxy_) {
    return false;
  }
  engine_proxy_->StartEventGenerate(PubLepusValue(touch_event.EventParams()));
  return true;
}

void LynxContext::StartEventCapture(int64_t event_id) const {
  if (engine_proxy_) {
    engine_proxy_->StartEventCapture(event_id);
  }
}

void LynxContext::StartEventBubble(int64_t event_id) const {
  if (engine_proxy_) {
    engine_proxy_->StartEventBubble(event_id);
  }
}

void LynxContext::StartEventFire(bool is_stop, int64_t event_id) const {
  if (engine_proxy_) {
    engine_proxy_->StartEventFire(is_stop, event_id);
  }
}

void LynxContext::HandleTouchEvent(const TouchEvent& touch_event) const {
  float target_point[2] = {0}, page_point[2] = {0}, client_point[2] = {0};
  touch_event.GetTargetPoint(target_point);
  touch_event.GetPagePoint(page_point);
  touch_event.GetClientPoint(client_point);
  if (delegate_ && delegate_->touch_event_callback) {
    delegate_->touch_event_callback(
        touch_event.Name(), touch_event.ID(), target_point[0], target_point[1],
        client_point[0], client_point[1], page_point[0], page_point[1],
        delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->SendTouchEvent(
      touch_event.Name(), touch_event.ID(), target_point[0], target_point[1],
      client_point[0], client_point[1], page_point[0], page_point[1],
      touch_event.TimeStamp(), touch_event.CurrentTargetPoints());
}

void LynxContext::HandleMultiTouchEvent(const TouchEvent& touch_event) const {
  if (delegate_ && delegate_->multi_touch_event_callback) {
    float target_point[2] = {0}, page_point[2] = {0}, client_point[2] = {0};
    touch_event.GetTargetPoint(target_point);
    touch_event.GetPagePoint(page_point);
    touch_event.GetClientPoint(client_point);
    delegate_->multi_touch_event_callback(
        touch_event.Name(), touch_event.ID(), target_point[0], target_point[1],
        client_point[0], client_point[1], page_point[0], page_point[1],
        delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->SendTouchEvent(touch_event.Name(),
                                PubLepusValue(touch_event.UITouchMap()),
                                touch_event.TimeStamp());
}

void LynxContext::HandleCustomEvent(const CustomEvent& custom_event) const {
  if (delegate_ && delegate_->custom_event_callback) {
    delegate_->custom_event_callback(custom_event.Name(), custom_event.ID(),
                                     PubLepusValue(custom_event.ParamValue()),
                                     custom_event.ParamName(), delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->SendCustomEvent(custom_event.Name(), custom_event.ID(),
                                 PubLepusValue(custom_event.ParamValue()),
                                 custom_event.ParamName());
}

void LynxContext::OnPseudoStatusesChanged(
    std::vector<event::PseudoStatusChange> changes) const {
  if (!engine_proxy_ || changes.empty()) {
    return;
  }
  engine_proxy_->OnPseudoStatusesChanged(std::move(changes));
}

void LynxContext::HandleGestureEvent(const GestureEvent& gesture_event) const {
  if (delegate_ && delegate_->gesture_event_callback) {
    delegate_->gesture_event_callback(
        gesture_event.ID(), gesture_event.GestureId(), gesture_event.Name(),
        PubLepusValue(gesture_event.ParamValue()), delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->SendGestureEvent(gesture_event.ID(), gesture_event.GestureId(),
                                  gesture_event.Name(),
                                  PubLepusValue(gesture_event.ParamValue()));
}

void LynxContext::SendGlobalEvent(lepus::Value params) const {
  if (delegate_ && delegate_->global_event_callback) {
    delegate_->global_event_callback(PubLepusValue(params), delegate_->data);
    return;
  }
  CallJSFunction("GlobalEventEmitter", "emit", std::move(params));
}

void LynxContext::SetConsoleMessageCallback(ConsoleMessageCallback callback) {
  std::lock_guard<std::mutex> guard(console_message_callback_mutex_);
  console_message_callback_ = std::move(callback);
}

void LynxContext::ShowMessageOnConsole(const std::string& message,
                                       int32_t level) const {
  ConsoleMessageCallback callback;
  {
    std::lock_guard<std::mutex> guard(console_message_callback_mutex_);
    callback = console_message_callback_;
  }
  if (!callback) {
    return;
  }
  auto time_stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
  callback(message, level, time_stamp);
}

void LynxContext::SetInvokeCDPFromSDKCallback(
    InvokeCDPFromSDKCallback callback) {
  std::lock_guard<std::mutex> guard(invoke_cdp_from_sdk_callback_mutex_);
  invoke_cdp_from_sdk_callback_ = std::move(callback);
}

void LynxContext::InvokeCDPFromSDK(const std::string& cdp_msg,
                                   CDPResultCallback callback) const {
  InvokeCDPFromSDKCallback cdp_callback;
  {
    std::lock_guard<std::mutex> guard(invoke_cdp_from_sdk_callback_mutex_);
    cdp_callback = invoke_cdp_from_sdk_callback_;
  }
  if (!cdp_callback) {
    return;
  }
  cdp_callback(cdp_msg, std::move(callback));
}

void LynxContext::SetEnableEventThrough(bool enable_event_through) {
  enable_event_through_ = enable_event_through;
}

bool LynxContext::EnableEventThrough() { return enable_event_through_; }

void LynxContext::SetEnableEventThroughInheritFromPage(
    bool enable_event_through_inherit_from_page) {
  enable_event_through_inherit_from_page_ =
      enable_event_through_inherit_from_page;
}

bool LynxContext::EnableEventThroughInheritFromPage() {
  return enable_event_through_inherit_from_page_;
}

void LynxContext::SetEnableHarmonyVisibleAreaChangeForExposure(
    bool enable_harmony_visible_area_change_for_exposure) {
  enable_harmony_visible_area_change_for_exposure_ =
      enable_harmony_visible_area_change_for_exposure;
}

bool LynxContext::EnableHarmonyVisibleAreaChangeForExposure() {
  return enable_harmony_visible_area_change_for_exposure_;
}

void LynxContext::SetEnableExposureWhenReload(
    bool enable_exposure_when_reload) {
  enable_exposure_when_reload_ = enable_exposure_when_reload;
}

bool LynxContext::EnableExposureWhenReload() {
  return enable_exposure_when_reload_;
}

void LynxContext::SetEnableTransformedTouchPosition(
    bool enable_transformed_touch_position) {
  enable_transformed_touch_position_ = enable_transformed_touch_position;
}

bool LynxContext::EnableTransformedTouchPosition() {
  return enable_transformed_touch_position_;
}

void LynxContext::SetEnableCurrentTargetTouchPosition(
    bool enable_current_target_touch_position) {
  enable_current_target_touch_position_ = enable_current_target_touch_position;
}

bool LynxContext::EnableCurrentTargetTouchPosition() const {
  return enable_current_target_touch_position_;
}

void LynxContext::CallJSApiCallbackWithValue(int32_t callback_id,
                                             const lepus::Value& params) const {
  if (!runtime_proxy_) {
    return;
  }
  runtime_proxy_->CallJSApiCallbackWithValue(
      callback_id,
      std::make_unique<pub::ValueImplLepus>(lepus::Value::ShallowCopy(params)));
}

void LynxContext::CallJSFunction(const std::string& module_id,
                                 const std::string& method_id,
                                 lepus::Value&& params) const {
  if (!runtime_proxy_) {
    return;
  }
  runtime_proxy_->CallJSFunction(
      module_id, method_id,
      std::make_unique<pub::ValueImplLepus>(
          lepus::Value::ShallowCopy(std::move(params))));
}

void LynxContext::CallJSIntersectionObserver(int32_t observer_id,
                                             int32_t callback_id,
                                             lepus::Value params) const {
  if (!runtime_proxy_) {
    return;
  }
  runtime_proxy_->CallJSIntersectionObserver(
      observer_id, callback_id,
      std::make_unique<pub::ValueImplLepus>(
          lepus::Value::ShallowCopy(std::move(params))));
}

float LynxContext::ScaledDensity() const {
  if (delegate_) {
    return delegate_->device_pixel_ratio;
  }
  std::shared_lock<std::shared_mutex> guard(host_shared_mutex_);
  if (!host_) {
    return 1.f;
  }
  return host_->DevicePixelRatio();
}

UIBase* LynxContext::FindUIBySign(int sign) const {
  if (!ui_owner_) {
    return nullptr;
  }
  return ui_owner_->FindUIBySign(sign);
}

UIBase* LynxContext::FindUIByIdSelector(const std::string& id_selector) const {
  if (!ui_owner_) {
    return nullptr;
  }
  return ui_owner_->FindUIByIdSelector(id_selector);
}

void LynxContext::InvokeUIMethod(
    const std::string& component_id, const std::string& node,
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->InvokeUIMethod(component_id, node, method, args,
                            std::move(callback));
}

ShadowNode* LynxContext::FindShadowNodeBySign(int sign) const {
  if (!node_owner_) {
    return nullptr;
  }
  return node_owner_->FindShadowNodeBySign(sign);
}

void LynxContext::FindShadowNodeAndRunTask(
    int sign, base::MoveOnlyClosure<void, ShadowNode*> task) const {
  if (!node_owner_) {
    return;
  }
  node_owner_->FindShadowNodeAndRunTask(sign, std::move(task));
}

void LynxContext::ScrollByListContainer(int32_t tag, float x, float y,
                                        float original_x, float original_y) {
  if (delegate_ && delegate_->list_scroll_callback) {
    delegate_->list_scroll_callback(tag, x, y, original_x, original_y,
                                    delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->ScrollByListContainer(tag, x, y, original_x, original_y);
}

void LynxContext::ScrollToPosition(int32_t tag, int index, float offset,
                                   int align, bool smooth) {
  if (delegate_ && delegate_->list_scroll_to_position_callback) {
    delegate_->list_scroll_to_position_callback(tag, index, offset, align,
                                                smooth, delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->ScrollToPosition(tag, index, offset, align, smooth);
}

void LynxContext::ScrollStopped(int32_t tag) {
  if (delegate_ && delegate_->list_scroll_stopped_callback) {
    delegate_->list_scroll_stopped_callback(tag, delegate_->data);
    return;
  }
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->ScrollStopped(tag);
}

void LynxContext::AddUIToExposedMap(UIBase* ui, std::string unique_id,
                                    lepus::Value extra_data,
                                    bool is_custom_event) {
  if (!ui_owner_) {
    return;
  }
  if (unique_id.empty() && !is_custom_event &&
      (ui->HasAppearEvent() || ui->HasDisappearEvent())) {
    ui_owner_->AddUIToExposedMap(ui, std::to_string(ui->Sign()), lepus::Value(),
                                 true);
  }
  if (unique_id.empty() && ui->ExposureID().empty()) {
    return;
  }
  ui_owner_->AddUIToExposedMap(ui, std::move(unique_id), std::move(extra_data),
                               is_custom_event);
}

void LynxContext::RemoveUIFromExposedMap(UIBase* ui, std::string unique_id) {
  if (!ui_owner_) {
    return;
  }
  if (unique_id.empty() && (ui->HasAppearEvent() || ui->HasDisappearEvent())) {
    ui_owner_->RemoveUIFromExposedMap(ui, std::to_string(ui->Sign()));
  }
  if (unique_id.empty() && ui->ExposureID().empty()) {
    return;
  }
  ui_owner_->RemoveUIFromExposedMap(ui, std::move(unique_id));
}

void LynxContext::RefreshUIInExposedMap(UIBase* ui, std::string unique_id) {
  if (!ui_owner_) {
    return;
  }
  if (unique_id.empty() && (ui->HasAppearEvent() || ui->HasDisappearEvent())) {
    ui_owner_->RefreshUIInExposedMap(ui, std::to_string(ui->Sign()));
  }
  if (unique_id.empty() && ui->ExposureID().empty()) {
    return;
  }
  ui_owner_->RefreshUIInExposedMap(ui, std::move(unique_id));
}

void LynxContext::TriggerExposureCheck() {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->TriggerExposureCheck();
}

void LynxContext::StopExposure(const lepus::Value& options) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->StopExposure(options);
}

void LynxContext::ResumeExposure() {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->ResumeExposure();
}

void LynxContext::OnRootAttachedToViewTree() {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->OnRootAttachedToViewTree();
}

void LynxContext::OnRootDetachedFromViewTree() {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->OnRootDetachedFromViewTree();
}

void LynxContext::SetObserverFrameRate(const lepus::Value& options) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetObserverFrameRate(options);
}

void LynxContext::CreateUIIntersectionObserver(
    int intersection_observer_id, const std::string& js_component_id,
    const lepus::Value& options) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->CreateUIIntersectionObserver(intersection_observer_id,
                                          js_component_id, options);
}

UIIntersectionObserver* LynxContext::GetUIIntersectionObserver(
    int intersection_observer_id) {
  if (!ui_owner_) {
    return nullptr;
  }
  return ui_owner_->GetUIIntersectionObserver(intersection_observer_id);
}

void LynxContext::NotifyUIScroll() {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->NotifyUIScroll();
}

void LynxContext::ScreenSize(float size[2]) const {
  if (delegate_) {
    size[0] = delegate_->screen_width;
    size[1] = delegate_->screen_height;
    return;
  }
  std::shared_lock<std::shared_mutex> guard(host_shared_mutex_);
  if (!host_) {
    return;
  }
  host_->ScreenSize(size);
}

void LynxContext::OnTouchEvent(const ArkUI_UIInputEvent* event, UIBase* root,
                               bool from_overlay) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->OnTouchEvent(event, root, from_overlay);
}

void LynxContext::OnEventCapture(long target_id, bool is_catch,
                                 int64_t event_id) {
  if (!ui_owner_) {
    return;
  }
  auto* target = ui_owner_->FindUIBySign(static_cast<int>(target_id));
  if (target) {
    target->OnEventCapture(is_catch, event_id);
  }
}

void LynxContext::OnEventBubble(long target_id, bool is_catch,
                                int64_t event_id) {
  if (!ui_owner_) {
    return;
  }
  auto* target = ui_owner_->FindUIBySign(static_cast<int>(target_id));
  if (target) {
    target->OnEventBubble(is_catch, event_id);
  }
}

void LynxContext::OnEventFire(long target_id, bool is_stop, int64_t event_id) {
  if (!ui_owner_) {
    return;
  }
  auto* target = ui_owner_->FindUIBySign(static_cast<int>(target_id));
  if (target) {
    target->OnEventFire(is_stop, event_id);
  }
}

bool LynxContext::EventThrough() {
  if (!ui_owner_) {
    return false;
  }
  return ui_owner_->EventThrough();
}

bool LynxContext::ShouldBlockNativeEvent() {
  if (!ui_owner_) {
    return false;
  }
  return ui_owner_->ShouldBlockNativeEvent();
}

void LynxContext::AttachGesturesToRoot(UIBase* root) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->AttachGesturesToRoot(root);
}

void LynxContext::AttachGesturesToOverlayRoot(UIBase* root, int32_t level) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->AttachGesturesToOverlayRoot(root, level);
}

void LynxContext::DetachGesturesFromRoot(UIBase* root) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->DetachGesturesFromRoot(root);
}

void LynxContext::OnGestureRecognized(UIBase* ui) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->OnGestureRecognized(ui);
}

void LynxContext::OnGestureRecognizedWithSign(int sign) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->OnGestureRecognizedWithSign(sign);
}

void LynxContext::UpdateNativeInteractionEnabledForTree(UIBase* root) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->UpdateNativeInteractionEnabledForTree(root);
}

void LynxContext::SetKeyframes(const lepus::Value& value) {
  if (keyframes_) {
    lepus::Value::MergeValue(*keyframes_, value);
  } else {
    keyframes_ = value;
  }
}

const lepus::Value& LynxContext::GetKeyframes(const std::string& name) {
  if (!keyframes_) {
    static lepus::Value nil;
    return nil;
  }
  return keyframes_->Table()->GetValue(name);
}

void LynxContext::SetFocusedTarget(
    const std::weak_ptr<EventTarget>& focused_target) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->SetFocusedTarget(focused_target);
}

void LynxContext::UnsetFocusedTarget(
    const std::weak_ptr<EventTarget>& focused_target) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->UnsetFocusedTarget(focused_target);
}

void LynxContext::StartFluencyTrace(int sign, const std::string& scene,
                                    const std::string& tag) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->StartFluencyTrace(sign, scene, tag);
}

void LynxContext::StopFluencyTrace(int sign) {
  if (!ui_owner_) {
    return;
  }
  ui_owner_->StopFluencyTrace(sign);
}

int32_t LynxContext::GetInstanceId() const {
  std::shared_lock<std::shared_mutex> guard(host_shared_mutex_);
  return host_ ? host_->GetInstanceId() : 0;
}

UIRoot* LynxContext::Root() {
  if (!ui_owner_) {
    return nullptr;
  }
  return ui_owner_->Root();
}

const std::string& LynxContext::OwnerId() {
  if (!ui_owner_) {
    static const base::NoDestructor<std::string> kEmpty;
    return *kEmpty;
  }
  return ui_owner_->Id();
}

void LynxContext::CreateNodeContent(UIBase* ui) const {
  if (!ui_owner_) {
    return;
  }
  return ui_owner_->CreateNodeContent(ui);
}

const std::shared_ptr<base::VSyncMonitor> LynxContext::VSyncMonitor() {
  if (ui_owner_) {
    return ui_owner_->VSyncMonitor();
  }
  return nullptr;
}

std::shared_ptr<FontFaceManager> LynxContext::GetFontFaceManager() const {
  std::shared_lock<std::shared_mutex> guard(node_owner_shared_mutex_);
  if (!node_owner_) {
    return nullptr;
  }
  return node_owner_->GetFontFaceManager();
}

void LynxContext::OnLynxCreate(
    const std::shared_ptr<shell::ListEngineProxy>& list_engine_proxy,
    const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy,
    const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy,
    const std::shared_ptr<shell::PerfControllerProxy>& perf_controller_proxy,
    const std::shared_ptr<shell::EventTrackerProxy>& event_tracker_proxy,
    const std::shared_ptr<pub::LynxResourceLoader>& resource_loader,
    const fml::RefPtr<fml::TaskRunner>& ui_task_runner,
    const fml::RefPtr<fml::TaskRunner>& layout_task_runner,
    bool is_embedded_mode) {
  list_engine_proxy_ = list_engine_proxy;
  engine_proxy_ = engine_proxy;
  runtime_proxy_ = runtime_proxy;
  perf_controller_proxy_ = perf_controller_proxy;
  event_tracker_proxy_ = event_tracker_proxy;
  resource_loader_ = resource_loader;
  ui_task_runner_ = ui_task_runner;
  layout_task_runner_ = layout_task_runner;
  for (const auto& entry : PageLifecycleFactories()) {
    if (page_lifecycle_listeners_.find(entry.first) !=
        page_lifecycle_listeners_.end()) {
      continue;
    }
    auto listener = entry.second(weak_from_this(), runtime_proxy_);
    if (listener) {
      page_lifecycle_listeners_.emplace(entry.first, std::move(listener));
    }
  }
}

void LynxContext::MarkPaintEndTiming(const PipelineID& pipeline_id,
                                     uint64_t timestamp_us) const {
  if (!perf_controller_proxy_) {
    return;
  }
  perf_controller_proxy_->SetTiming(timing::kPaintEnd, timestamp_us,
                                    pipeline_id);
  perf_controller_proxy_->SetTiming(timing::kPipelineEnd, timestamp_us,
                                    pipeline_id);
}

void LynxContext::PostTaskOnUIThread(base::closure task) const {
  if (!ui_task_runner_) {
    return;
  }
  ui_task_runner_->PostTask(std::move(task));
}

void LynxContext::RunOnUIThread(base::closure task) const {
  if (!ui_task_runner_) {
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(ui_task_runner_, std::move(task));
}

void LynxContext::RunOnTASMThread(base::closure task) const {
  if (!engine_proxy_) {
    return;
  }
  engine_proxy_->DispatchTaskToLynxEngine(std::move(task));
}

void LynxContext::RunOnLayoutThread(base::closure task) const {
  if (!layout_task_runner_) {
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(layout_task_runner_, std::move(task));
}

void LynxContext::PostSyncTaskOnUIThread(base::closure task) const {
  if (!ui_task_runner_) {
    return;
  }
  ui_task_runner_->PostSyncTask(std::move(task));
}

const LynxContext::NodeInfo* LynxContext::GetNodeInfo(
    const std::string& node_name) {
  auto& static_map = GetCAPINodeInfoMap();
  if (auto iter = static_map.find(node_name); iter != static_map.end()) {
    return &iter->second;
  }

  if (auto iter = dynamic_node_info_map_.find(node_name);
      iter != dynamic_node_info_map_.end()) {
    return &iter->second;
  }

  return nullptr;
}

void LynxContext::RegisterNodeInfo(const std::string& node_name,
                                   NodeInfo node_info) {
  if (dynamic_node_info_map_.find(node_name) == dynamic_node_info_map_.end()) {
    dynamic_node_info_map_[node_name] = node_info;
  }
}

void LynxContext::TakeScreenShot(
    size_t max_width, size_t max_height, int quality,
    const fml::RefPtr<fml::TaskRunner>& screenshot_runner,
    TakeSnapshotCompletedCallback callback, const std::string& format) {
  std::shared_lock<std::shared_mutex> guard(host_shared_mutex_);
  if (host_) {
    host_->TakeSnapshot(max_width, max_height, quality, format,
                        screenshot_runner, callback, "lynxview");
  }
}

fluency::harmony::FluencyTraceHelperHarmony&
LynxContext::GetFluencyTraceHelper() {
  return fluency_trace_helper_;
}

napi_env LynxContext::GetNapiEnv() const { return env_; }

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_

#include <node_api.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/include/fml/memory/ref_counted.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/public/external_memory_snapshot.h"
#include "core/public/pipeline_option.h"
#include "core/renderer/ui_wrapper/common/harmony/prop_bundle_harmony.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_dispatcher.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_emitter.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/public/image_service.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_observer.h"

namespace lynx {
namespace tasm {
class LynxTemplateBundle;

namespace harmony {
class UIRoot;
class CustomUIFactory;
class GestureArenaManager;
class LynxImageConfig;

class UIOwner {
 public:
  static ImageService* image_service;
  UIOwner();
  using UICreatorFunc = UIBase* (*)(LynxContext*, int, const std::string&);
  using AttachLynxPageUICallback = std::function<void(UIBase*)>;
  using IntrinsicContentSizeChangeCallback = std::function<void(float, float)>;
  static napi_value Init(napi_env env, napi_value exports);
  void CreateUI(
      int sign, const std::string& tag, PropBundleHarmony* painting_data,
      uint32_t node_index,
      std::shared_ptr<LynxRendererContext> renderer_context = nullptr);
  UIBase* CreateFragmentLayerRootHost(int sign);
  UIBase* CreateFragmentLayerHost(int sign);
  UIBase* CreateJSUI(int sign, const std::string& tag);
  void InsertUI(int parent, int child, int index);
  void RemoveUI(int parent, int child, int index, bool is_move);
  void UpdateUI(int sign, PropBundleHarmony* props);
  void DestroyUI(int parent, int child, int index);
  void OnNodeReady(int sign);
  void OnNodeReload(int sign);
  void OnNodeRemoved(int sign);

  void UpdateLayout(int sign, float left, float top, float width, float height,
                    const float* paddings, const float* margins,
                    const float* sticky, float max_height, uint32_t node_index);

  void SetContext(const std::shared_ptr<LynxContext>& context) {
    context_ = context;
    context_->SetArkUIContext(ark_ui_context_);
  }
  void SetArkUIContext(ArkUI_ContextHandle context) {
    ark_ui_context_ = context;
    if (context_) {
      context_->SetArkUIContext(context);
    }
  }

  LynxContext* Context() const { return context_.get(); }
  void SetCustomUIFactory(std::shared_ptr<CustomUIFactory> factory);
  void OnLayoutFinish(int32_t component_id, int64_t operation_id);
  void UpdateContentOffsetForListContainer(int32_t container_id,
                                           float content_size, float delta_x,
                                           float delta_y,
                                           bool is_init_scroll_offset,
                                           bool from_layout);
  void UpdateScrollInfo(int32_t container_id, bool smooth,
                        float estimated_offset, bool scrolling);
  void InsertListItemPaintingNode(int list_sign, int child_sign);
  void RemoveListItemPaintingNode(int list_sign, int child_sign);
  void ListReusePaintingNode(int sign, const std::string& item_key);
  void ListCellWillAppear(int sign, const std::string& item_key);
  void ListCellDisappear(int sign, bool isExist, const std::string& item_key);

  ~UIOwner();

  void UpdateExtraData(
      int sign,
      const fml::RefPtr<fml::RefCountedThreadSafeStorage>& extra_data);
  void SetFrameAppBundle(int sign,
                         std::shared_ptr<tasm::LynxTemplateBundle> bundle);
  int32_t GetTagInfo(const std::string& tag) const;
  UIBase* FindUIBySign(int sign) const;
  UIBase* FindUIByIdSelector(const std::string& id_selector) const;
  void TrackPlatformAccessibilityId(int sign, bool has_id);
  UIBase* FindLynxUIByComponentId(const std::string& component_id);
  // SelectQuery
  void InvokeUIMethod(int32_t id, const std::string& method,
                      PropBundleHarmony* args, int32_t callback_id);
  // getNodeRef
  void InvokeUIMethod(
      const std::string& component_id, const std::string& node,
      const std::string& method, const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  // MTS
  void InvokeUIMethod(
      int32_t id, const std::string& method, const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);

  void SetKeyframes(PropBundleHarmony* prop_bundle);

  static constexpr int32_t kLynxRootSign = -1;
  static constexpr const char* kDefaultComponentId = "-1";

  UIRoot* Root();
  bool RequestRootFocus(int32_t sign, bool focused);

  void CreateNodeContent(UIBase* ui) const;
  napi_value CreateFrameHost(napi_value native_frame, int sign) const;
  // The returned handle is valid within the caller's active N-API handle scope.
  napi_value CreateForegroundFilterHost(float radius_px,
                                        int32_t stack_id) const;

  void AddUIToExposedMap(UIBase* ui, std::string unique_id,
                         lepus::Value extra_data, bool is_custom_event);
  void RemoveUIFromExposedMap(UIBase* ui, std::string unique_id);
  void RefreshUIInExposedMap(UIBase* ui, std::string unique_id);
  void TriggerExposureCheck();
  void StopExposure(const lepus::Value& options);
  void ResumeExposure();
  void OnRootAttachedToViewTree();
  void OnRootDetachedFromViewTree();
  void SetObserverFrameRate(const lepus::Value& options);
  void CreateUIIntersectionObserver(int intersection_observer_id,
                                    const std::string& js_component_id,
                                    const lepus::Value& options);
  UIIntersectionObserver* GetUIIntersectionObserver(
      int intersection_observer_id);
  void NotifyUIScroll();
  void UpdatePositionChangeListener(int32_t sign, bool listens);
  void RequestPositionChangeEvents();
  void DispatchPositionChangeEventsNow();
  void OnTouchEvent(const ArkUI_UIInputEvent* event, UIBase* root,
                    bool from_overlay = false);
  void EmulateTouch(const std::string& event_type, int x, int y,
                    const std::string& button, float delta_x, float delta_y,
                    int modifiers, int click_count);
  bool EventThrough();
  bool ShouldBlockNativeEvent();
  void SetFocusedTarget(const std::weak_ptr<EventTarget>& focused_target);
  void UnsetFocusedTarget(const std::weak_ptr<EventTarget>& focused_target);
  void AttachGesturesToRoot(UIBase* root);
  void AttachGesturesToOverlayRoot(UIBase* root, int32_t level);
  void DetachGesturesFromRoot(UIBase* root);
  void OnGestureRecognized(UIBase* ui);
  void OnGestureRecognizedWithSign(int sign);
  void UpdateNativeInteractionEnabledForTree(UIBase* root);
  void SetEnableMultiTouch(bool enable_multi_touch);
  void SetTapSlop(const std::string& tap_slop);
  void SetHasTouchPseudo(bool has_touch_pseudo);
  void SetEnableFiberTargetOnlyDestroy(bool enable);
  void SetLongPressDuration(int32_t long_press_duration);
  void SetRawInputEnabled(bool enabled);
  void SetEnableIntersectionObserverInitialRatioCompatibility(bool enabled) {
    enable_intersection_observer_initial_ratio_compatibility_ = enabled;
  }
  bool EnableIntersectionObserverInitialRatioCompatibility() const {
    return enable_intersection_observer_initial_ratio_compatibility_;
  }
  void SendEvent(const LynxEvent& event) const;
  bool StartEventGenerate(const TouchEvent& touch_event) const;
  void SetEventID(int64_t event_id);
  void StartEventCapture(int64_t event_id) const;
  void StartEventBubble(int64_t event_id) const;
  void StartEventFire(bool is_stop, int64_t event_id) const;
  EventDispatcher* GetEventDispatcher() const {
    return event_dispatcher_.get();
  }
  void HandleTouchEvent(const TouchEvent& touch_event) const;
  void HandleMultiTouchEvent(const TouchEvent& touch_event) const;
  void HandleCustomEvent(const CustomEvent& custom_event) const;
  void SendPseudoStatusEvents(
      std::vector<event::PseudoStatusChange> changes) const;
  void OnPseudoStatusesChanged(
      std::vector<event::PseudoStatusChange> changes) const;
  // for gesture handler

  void SetGestureDetectorState(int64_t id, int32_t gesture_id,
                               int32_t state) const;

  void ConsumeGesture(int64_t id, int32_t gesture_id,
                      const lepus::Value& param) const;

  std::shared_ptr<GestureArenaManager> GetGestureArenaManager() const;
  void InitGestureArenaManager(LynxContext* context, bool unified = false,
                               bool enabled = true);
  void SetEnableSyncXElementRegistry();

  void DispatchTouchEventToGestureArena(
      const std::string& type, const std::shared_ptr<TouchEvent>& touch_event,
      const ArkUI_UIInputEvent* event) const;

  void SetActiveUIToGestureArenaAtDownEvent(std::weak_ptr<EventTarget> target);

  void SetVelocityToGestureArena(float velocity_x, float velocity_y);

  bool CanConsumeTouchEvent(float point[2]);

  bool CanConsumeTouchEventAtRoot(float point[2], UIBase* root);

  void UpdateRootTarget(UIBase* root);

  void SendGlobalEvent(lepus::Value params) const;
  void PostTaskOnUIThread(base::closure task) const;
  void RunTaskOnUIThread(base::closure task) const;
  void RunTaskOnTASMThread(base::closure task) const;
  const fml::RefPtr<fml::TaskRunner>& GetUITaskRunner() const;
  void UpdateNodeReadyPatching(const std::vector<int32_t>& ready_ids,
                               const std::vector<int32_t>& remove_ids,
                               bool should_cache_external_memory_candidates);
  ExternalMemorySnapshot GetExternalMemorySnapshot();
  void RequestExternalMemoryReport(int64_t delay_ms);
  const std::shared_ptr<base::VSyncMonitor>& VSyncMonitor();

  // for lynx fluency metrics
  void StartFluencyTrace(int sign, const std::string& scene,
                         const std::string& tag) const;
  void StopFluencyTrace(int sign) const;
  void PostDrawEndTimingFrameCallback(const tasm::PipelineID& pipeline_id);
  void OnAvoidKeyboardCallback(float translate_y) const;
  void SetSoftInputMode(const std::string& mode) const;
  void KeyboardAvoidingInputDidFocus(UIBase* owner, bool avoid_keyboard,
                                     float spacing);
  void KeyboardAvoidingInputDidBlur(UIBase* owner, bool is_focus_transition);
  void KeyboardAvoidingInputDidLayout(UIBase* owner, bool avoid_keyboard,
                                      float spacing);
  void AvoidKeyboardPropsDidChangeForOwner(UIBase* owner, bool avoid_keyboard,
                                           float spacing);
  void KeyboardWillShowForOwner(UIBase* owner, float keyboard_height,
                                bool avoid_keyboard, float spacing);
  bool KeyboardWillHideForOwner(UIBase* owner);

  void OnEnterForeground();
  void OnEnterBackground();
  void OnWindowFocusChanged(bool focused);

  void PrepareForDestroy();
  bool Destroyed() const { return destroyed_; }

  const std::string& Id() { return id_; }
  void AttachPageRoot(NativeNodeContent* native_node_content);
  void SetAttachLynxPageUICallback(AttachLynxPageUICallback callback);
  void SetIntrinsicContentSizeChangeCallback(
      IntrinsicContentSizeChangeCallback callback);
  bool HasAccessibilityExclusiveUI() {
    return !accessibility_exclusive_.empty();
  }
  void AddOrRemoveUIFromExclusiveSet(int32_t sign, bool exclusive);
  bool ContainAccessibilityExclusiveUI(int32_t sign);
  void ResetAccessibilityAttrs();
  void AddKeyboardEventObserver(int32_t sign);
  void OnResourceLoadCallback(const lepus::Value& value) const;
  LynxImageConfig* GetLynxImageConfig() const;
  bool HasInvalidationObservers() const {
    return invalidation_observer_count_ > 0;
  }
  void QueueInvalidationObserver(int observer_sign);
  void NotifyInvalidationObserver(int observer_sign);

 private:
  struct DrawEndTimingFrameState;
  struct PositionChangeDispatchState;
  void UpdateInvalidationObserver(UIBase* ui, int observer_sign);
  void FlushInvalidationObservers();

  static const std::unordered_map<std::string, UICreatorFunc> behaviors_;
  static napi_value Constructor(napi_env env, napi_callback_info info);
  static napi_value AttachPageRoot(napi_env env, napi_callback_info info);
  static napi_value GetId(napi_env, napi_callback_info info);
  static napi_value ResolveComponentId(napi_env, napi_callback_info info);
  static napi_value Destroy(napi_env, napi_callback_info info);
  static napi_value RequestLayout(napi_env env, napi_callback_info info);
  static napi_value CanConsumeTouchEvent(napi_env env, napi_callback_info info);
  static napi_value CanConsumeTouchEventAtRoot(napi_env env,
                                               napi_callback_info info);
  static napi_value KeyboardStatusChanged(napi_env env,
                                          napi_callback_info info);
  static napi_value UpdateRootTarget(napi_env env, napi_callback_info info);
  static napi_value OnEnterForeground(napi_env env, napi_callback_info info);
  static napi_value OnEnterBackground(napi_env env, napi_callback_info info);
  static napi_value OnWindowFocusChanged(napi_env env, napi_callback_info info);
  static napi_value SetLynxImageConfig(napi_env env, napi_callback_info info);

  void DestroySubTree(UIBase* root);
  void DestroyTarget(UIBase* target);
  void OnNodeRemovedRecursively(UIBase* root);
  int64_t GetExternalMemoryUsageRecursively(UIBase* root) const;
  void MarkHasUIOperations(UIBase* ui);
  void MarkHasUIOperationsBottomUp(UIBase* ui);
  void RequestLayout();
  void NotifyIntrinsicContentSizeChangedIfNeeded();
  static void OnNativeTimingFrame(uint64_t nano_timestamp, uint32_t frame_count,
                                  void* data);
  void UpdateComponentIdMap(UIBase* ui, PropBundleHarmony* painting_data);
  void InitLynxImageConfig(bool enable_image_load_callback,
                           bool enable_redirect_url);
  void SaveKeyboardAvoidingTarget(UIBase* owner, bool avoid_keyboard,
                                  float spacing);
  void UpdateKeyboardAvoidDistance();
  void ApplyKeyboardAvoidDistance(float target_distance);
  float CalculateKeyboardAvoidDistance(UIBase* owner);
  float GetKeyboardAvoidingScreenBottom();
  void ResetKeyboardAvoidingTargetIfNeeded(int32_t sign);
  bool IsAttachedToRoot(UIBase* ui) const;

  int GetJSNodeType(int sign, const std::string& tag) const;
  static constexpr int32_t kInvalidKeyboardAvoidingSign = -2;
  std::unordered_map<int32_t, std::shared_ptr<UIBase>> ui_holder_;
  std::unordered_set<int32_t> platform_accessibility_id_nodes_;
  std::unordered_set<int32_t> accessibility_exclusive_;
  std::unordered_map<std::string, int32_t> component_map_;
  std::unordered_map<int32_t, std::weak_ptr<UIBase>> layout_changed_nodes_;
  int invalidation_observer_count_{0};
  std::unordered_set<int> pending_invalidation_observers_;
  std::unordered_map<int32_t, std::weak_ptr<UIBase>> keyboard_event_observers_;
  std::unordered_set<UIBase*> window_state_listeners_;
  std::unordered_set<int32_t> position_change_listeners_;
  std::shared_ptr<PositionChangeDispatchState> position_change_dispatch_state_;

  napi_env env_{nullptr};
  std::shared_ptr<CustomUIFactory> custom_ui_factory_;
  napi_ref js_this_{nullptr};
  napi_ref js_ui_context_{nullptr};
  napi_ref js_create_{nullptr};
  napi_ref js_create_node_content_{nullptr};
  napi_ref js_start_fluency_trace_{nullptr};
  napi_ref js_stop_fluency_trace_{nullptr};
  napi_ref post_draw_end_timing_frame_callback_{nullptr};
  napi_ref on_avoid_keyboard_callback_{nullptr};
  napi_ref js_get_node_type_{nullptr};
  napi_ref on_resource_load_callback_{nullptr};
  napi_ref js_create_frame_host_{nullptr};

  std::shared_ptr<LynxContext> context_{nullptr};
  bool external_memory_report_pending_ = false;
  std::unordered_set<int32_t> external_memory_report_candidate_ids_;
  std::unique_ptr<EventDispatcher> event_dispatcher_ =
      std::make_unique<EventDispatcher>(this);
  std::shared_ptr<EventEmitter> event_emitter_ =
      std::make_shared<EventEmitter>(this);
  std::unique_ptr<UIObserver> ui_observer_ = std::make_unique<UIObserver>(this);
  // TODO(@renzhongyue) implement the lynxContext wrapper and store the
  // ark_ui_context into the lynxContext.
  ArkUI_ContextHandle ark_ui_context_{nullptr};
  std::shared_ptr<UIBase> root_{nullptr};
  bool root_ui_created_{false};
  // Accessed on the UI thread. Reset before release to suppress late callbacks.
  std::shared_ptr<DrawEndTimingFrameState> draw_end_timing_frame_state_;
  AttachLynxPageUICallback attach_lynx_page_ui_callback_;
  IntrinsicContentSizeChangeCallback intrinsic_content_size_change_callback_;

  std::shared_ptr<base::VSyncMonitor> vsync_monitor_{nullptr};
  std::string id_;

  bool destroyed_ = false;
  bool enable_intersection_observer_initial_ratio_compatibility_{false};
  bool enable_fiber_target_only_destroy_ = false;
  float last_intrinsic_content_width_{0.f};
  float last_intrinsic_content_height_{0.f};

  std::shared_ptr<GestureArenaManager> gesture_arena_manager_{nullptr};
  std::unique_ptr<LynxImageConfig> image_config_{nullptr};
  int32_t keyboard_avoiding_active_owner_{kInvalidKeyboardAvoidingSign};
  int32_t keyboard_avoiding_last_event_owner_{kInvalidKeyboardAvoidingSign};
  float keyboard_height_{0.f};
  float keyboard_avoiding_screen_bottom_{0.f};
  float current_avoid_distance_{0.f};
  bool is_keyboard_transition_{false};
  bool avoid_keyboard_{false};
  float avoid_keyboard_spacing_{0.f};
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_

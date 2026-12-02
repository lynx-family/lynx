// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_JS_UI_BASE_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_JS_UI_BASE_H_

#include <node_api.h>

#include <memory>
#include <string>
#include <utility>

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/custom_ui_factory.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_view.h"

namespace lynx {
namespace tasm {
namespace harmony {

using UIMethodCallback =
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&>;

struct JSCallbackWrapper {
  UIMethodCallback callback;
};

class JSUIBase : public UIBase {
 public:
  static napi_value Init(napi_env env, napi_value exports);
  static JSUIBase* Unwrap(napi_env env, napi_value value);

  void SetBehaviorContext(std::unique_ptr<BehaviorContextBinding> binding) {
    behavior_context_ = std::move(binding);
  }

  void AddChild(UIBase* child, int index) override;
  void UpdateProps(PropBundleHarmony* props) override;
  void UpdateLayout(float left, float top, float width, float height,
                    const float* paddings, const float* margins,
                    const float* sticky, float max_height,
                    uint32_t node_index) override;
  void OnNodeReady() override;
  void OnNodeRemoved() override;
  void OnNodeReload() override;
  void RemoveChild(UIBase* child) override;
  bool Focusable() override;
  bool IsScrollable() override;
  float ScrollX() override;
  float ScrollY() override;
  int64_t GetMemoryUsageBytes() const override;
  void OnFocusChange(bool has_focus, bool is_focus_transition) override;
  bool ShouldHitTest() override;
  JSUIBase(LynxContext* context, ArkUI_NodeHandle node, int sign,
           const std::string& tag, bool has_customized_layout,
           const bool need_window_state_change_event,
           const bool is_layout_placeholder,
           const bool observe_invalidation = false)
      : UIBase(context, ARKUI_NODE_CUSTOM, sign, tag, has_customized_layout,
               observe_invalidation),
        need_window_state_change_event_(need_window_state_change_event),
        is_layout_placeholder_(is_layout_placeholder) {
    if (node) {
      frame_node_ = node;
      NodeManager::Instance().InsertNode(node_, node, 0);
    }
  }

  void InvokeMethod(const std::string& method, const lepus::Value& args,
                    UIMethodCallback callback) override;

  void SetFrameNode(ArkUI_NodeHandle frame_node);
  bool HasJSObject() override { return true; }
  void UpdateExtraData(
      const fml::RefPtr<fml::RefCountedThreadSafeStorage>& extra_data) override;
  bool NeedWindowStateChangeEvent() const override {
    return need_window_state_change_event_;
  }
  void OnEnterForeground() override;
  void OnEnterBackground() override;
  void OnDestroy() override;

 private:
  void OnDescendantInvalidated() override;
  static napi_value Constructor(napi_env env, napi_callback_info info);
  static napi_value GetChildren(napi_env env, napi_callback_info info);
  static napi_value SetFrameNode(napi_env env, napi_callback_info info);
  static napi_value SetFocusedUI(napi_env env, napi_callback_info info);
  static napi_value UnsetFocusedUI(napi_env env, napi_callback_info info);
  static napi_value GestureRecognized(napi_env env, napi_callback_info info);
  static napi_value SetChildrenManagementFuncs(napi_env env,
                                               napi_callback_info);
  static napi_value AttachGestureToNode(napi_env env, napi_callback_info info);
  static napi_value ReuseNativeContent(napi_env env, napi_callback_info info);
  static napi_value DetachGestureFromNode(napi_env env,
                                          napi_callback_info info);
  static void SetOverlayContent(UIBase* ui, bool is_overlay_content);

  static napi_value GetUIFromNativeContent(napi_env env,
                                           napi_callback_info info);
  static napi_value GetContentSize(napi_env env, napi_callback_info info);

  ~JSUIBase() override;

  napi_env env_{nullptr};
  napi_ref js_ref_{nullptr};
  napi_ref wrapper_ref_{nullptr};
  napi_ref js_update_{nullptr};
  napi_ref js_layout_{nullptr};
  napi_ref js_node_ready_{nullptr};
  napi_ref js_node_removed_{nullptr};
  napi_ref js_node_reload_{nullptr};
  napi_ref js_ui_method_{nullptr};
  napi_ref js_dispose_{nullptr};
  napi_ref js_focus_change_{nullptr};
  napi_ref js_focusable_{nullptr};
  napi_ref js_is_scrollable_{nullptr};
  napi_ref js_scroll_x_{nullptr};
  napi_ref js_scroll_y_{nullptr};
  napi_ref js_insert_child_{nullptr};
  napi_ref js_remove_child_{nullptr};
  napi_ref js_update_extra_data_{nullptr};
  napi_ref js_on_enter_foreground_{nullptr};
  napi_ref js_on_enter_background_{nullptr};
  napi_ref js_invalidate_{nullptr};
  ArkUI_NodeHandle frame_node_{nullptr};
  const bool need_window_state_change_event_{false};
  const bool is_layout_placeholder_{false};
  bool is_reused_by_client_{false};
  bool destroyed_{false};
  std::unique_ptr<BehaviorContextBinding> behavior_context_;
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_JS_UI_BASE_H_

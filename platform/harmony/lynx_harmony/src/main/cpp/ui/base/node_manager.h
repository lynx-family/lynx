// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_NODE_MANAGER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_NODE_MANAGER_H_

#include <arkui/native_dialog.h>
#include <arkui/native_gesture.h>
#include <arkui/native_interface.h>
#include <arkui/native_node.h>
#include <node_api.h>
#include <window_manager/oh_display_info.h>
#include <window_manager/oh_display_manager.h>

#include <string>
#include <unordered_map>
#include <utility>

#include "base/include/base_export.h"
#include "core/base/lynx_export.h"

typedef ArkUI_GestureInterruptResult (*GestureInterrupter)(
    ArkUI_GestureInterruptInfo* info);
typedef void (*GestureReceiver)(ArkUI_GestureEvent* event, void* extraParams);

namespace lynx {
namespace tasm {
namespace harmony {

constexpr int LYNX_EVENT_ID = 'l' + 'y' + 'n' + 'x';

class EventDispatcher;
class BASE_EXPORT NodeManager {
 public:
  static NodeManager& Instance() {
    static NodeManager instance;
    return instance;
  }

  static ArkUI_NativeDialogAPI_1* DialogInstance() {
    static ArkUI_NativeDialogAPI_1* dialog = GetDialog();
    return dialog;
  }

  static ArkUI_NativeDialogAPI_2* DialogInstance2() {
    static ArkUI_NativeDialogAPI_2* dialog = GetDialog2();
    return dialog;
  }

  static NativeDisplayManager_Orientation GetOrientation() {
    NativeDisplayManager_Orientation orientation = DISPLAY_MANAGER_UNKNOWN;
    OH_NativeDisplayManager_GetDefaultDisplayOrientation(&orientation);
    return orientation;
  }

  static int32_t GetScreenWidth() {
    int32_t width;
    OH_NativeDisplayManager_GetDefaultDisplayWidth(&width);
    return width;
  }

  static int32_t GetScreenHeight() {
    int32_t height;
    OH_NativeDisplayManager_GetDefaultDisplayHeight(&height);
    return height;
  }

  LYNX_EXPORT ArkUI_NodeHandle CreateNode(ArkUI_NodeType type);
  LYNX_EXPORT void DisposeNode(ArkUI_NodeHandle node);
  LYNX_EXPORT bool SetAttribute(ArkUI_NodeHandle node,
                                ArkUI_NodeAttributeType type,
                                const ArkUI_AttributeItem* item);
  LYNX_EXPORT const ArkUI_AttributeItem* GetAttribute(
      ArkUI_NodeHandle node, ArkUI_NodeAttributeType type);
  LYNX_EXPORT void GetTranslateValues(ArkUI_NodeHandle node, float* translate_x,
                                      float* translate_y, float* translate_z);

  LYNX_EXPORT bool ResetAttribute(ArkUI_NodeHandle node,
                                  ArkUI_NodeAttributeType type);

  LYNX_EXPORT bool InsertNode(ArkUI_NodeHandle parent, ArkUI_NodeHandle child,
                              int index);
  LYNX_EXPORT bool InsertNodeAfter(ArkUI_NodeHandle parent,
                                   ArkUI_NodeHandle child,
                                   ArkUI_NodeHandle after);
  LYNX_EXPORT bool RemoveNode(ArkUI_NodeHandle parent, ArkUI_NodeHandle child);
  LYNX_EXPORT void RequestLayout(ArkUI_NodeHandle node);
  void RequestMeasure(ArkUI_NodeHandle node);
  LYNX_EXPORT void Invalidate(ArkUI_NodeHandle node);
  LYNX_EXPORT ArkUI_NodeHandle GetParent(ArkUI_NodeHandle node);
  ArkUI_NodeHandle GetFirstChild(ArkUI_NodeHandle node);
  ArkUI_NodeHandle GetNextSibling(ArkUI_NodeHandle node);

  /**
   * Add event to the target node.
   * @param node Node instance the event binds to.
   * @param type Type of the event that you wants to receive.
   * @param data Customized data. If you registered the node with {RegisterNode}
   * before, you must pass a pointer to {UIBase} instance to handle the event by
   * the default event receiver.
   * @return
   */
  LYNX_EXPORT bool RegisterNodeEvent(ArkUI_NodeHandle node,
                                     ArkUI_NodeEventType type, void* data);
  LYNX_EXPORT bool RegisterNodeCustomEvent(ArkUI_NodeHandle node,
                                           ArkUI_NodeCustomEventType type,
                                           void* data);

  LYNX_EXPORT void UnregisterNodeEvent(ArkUI_NodeHandle node,
                                       ArkUI_NodeEventType type);
  LYNX_EXPORT void UnregisterNodeCustomEvent(ArkUI_NodeHandle node,
                                             ArkUI_NodeCustomEventType type);

  LYNX_EXPORT void AddNodeEventReceiver(
      ArkUI_NodeHandle node, void (*eventReceiver)(ArkUI_NodeEvent* event));
  LYNX_EXPORT void AddNodeCustomEventReceiver(
      ArkUI_NodeHandle node,
      void (*eventReceiver)(ArkUI_NodeCustomEvent* event));
  LYNX_EXPORT void RemoveNodeEventReceiver(
      ArkUI_NodeHandle node, void (*eventReceiver)(ArkUI_NodeEvent* event));
  LYNX_EXPORT void RemoveNodeCustomEventReceiver(
      ArkUI_NodeHandle node,
      void (*eventReceiver)(ArkUI_NodeCustomEvent* event));

  void SetMeasuredSize(ArkUI_NodeHandle node, int32_t width, int32_t height);
  void SetLayoutPosition(ArkUI_NodeHandle node, int32_t x, int32_t y);

  ArkUI_IntSize GetMeasuredSize(ArkUI_NodeHandle node);

  int32_t MeasureNode(ArkUI_NodeHandle node,
                      ArkUI_LayoutConstraint* Constraint);

  int32_t LayoutNode(ArkUI_NodeHandle node, int32_t x, int32_t y);

  LYNX_EXPORT ArkUI_GestureRecognizer* CreateLongPressGesture(
      int32_t fingers_num = 1, bool repeat_result = false,
      int32_t duration_num = 500);

  LYNX_EXPORT ArkUI_GestureRecognizer* createTapGestureWithDistanceThreshold(
      int32_t count_num = 1, int32_t fingers_num = 1,
      double distance_threshold = 5);

  LYNX_EXPORT ArkUI_GestureRecognizer* CreatePanGesture(
      int32_t fingers_num = 1,
      ArkUI_GestureDirectionMask directions = GESTURE_DIRECTION_ALL,
      double distance_num = 5);

  LYNX_EXPORT void SetGestureEventTarget(
      ArkUI_GestureRecognizer* recognizer,
      ArkUI_GestureEventActionTypeMask action_type_mask, void* extra_params,
      void (*target_receiver)(ArkUI_GestureEvent* event, void* extra_params));

  LYNX_EXPORT void SetGestureInterrupterToNode(
      ArkUI_NodeHandle node,
      ArkUI_GestureInterruptResult (*interrupter)(
          ArkUI_GestureInterruptInfo* info),
      void* user_data = nullptr);

  LYNX_EXPORT void AddGestureToNode(ArkUI_NodeHandle node,
                                    ArkUI_GestureRecognizer* recognizer,
                                    ArkUI_GesturePriority mode,
                                    ArkUI_GestureMask mask);

  LYNX_EXPORT void RemoveGestureFromNode(ArkUI_NodeHandle node,
                                         ArkUI_GestureRecognizer* recognizer);

  LYNX_EXPORT void DisposeGesture(ArkUI_GestureRecognizer* recognizer);

  void SetEventDispatcher(EventDispatcher* dispatcher) {
    event_dispatcher_ = dispatcher;
  }

  EventDispatcher* GetEventDispatcher() { return event_dispatcher_; }

  template <typename... Args>
  void SetAttributeWithNumberValue(ArkUI_NodeHandle node,
                                   ArkUI_NodeAttributeType type,
                                   Args&&... args) {
    static_assert(
        ((std::is_same_v<ArkUI_NumberValue, std::remove_reference_t<Args>> ||
          std::is_arithmetic_v<std::remove_reference_t<Args>>)&&...),
        "Arguments must be of type ArkUI_NumberValue or arithmetic types");
    ArkUI_AttributeItem item{};
    ArkUI_NumberValue value[] = {NumberValue(std::forward<Args>(args))...};
    item.value = value;
    item.size = sizeof...(args);
    Instance().SetAttribute(node, type, &item);
  }

  template <typename... Args>
  void GetAttributeValues(ArkUI_NodeHandle node, ArkUI_NodeAttributeType type,
                          Args*... args) {
    const auto* item = native_node_api_->getAttribute(node, type);
    // Missing attributes preserve initialized output values.
    if (!item || !item->value || item->size < sizeof...(args)) {
      return;
    }
    auto* data = item->value;
    size_t i = 0;
    ((*args = GetValue<Args>(&data[i++])), ...);
  }

  template <typename T>
  T GetAttribute(ArkUI_NodeHandle node, ArkUI_NodeAttributeType type,
                 size_t index = 0) {
    const auto* item = native_node_api_->getAttribute(node, type);
    if (!item) {
      return T{};
    }
    // Size of value is always 1 no matter what type it is. We can not use
    // item->size to prevent index out of bounds error here.
    return GetValue<T>(&(item->value[index]));
  }

  template <>
  std::string GetAttribute<std::string>(ArkUI_NodeHandle node,
                                        ArkUI_NodeAttributeType type,
                                        size_t index) {
    const auto* item = native_node_api_->getAttribute(node, type);
    if (!item || !item->string) {
      return std::string{};
    }
    return item->string;
  }

  template <>
  void GetAttributeValues<std::string>(ArkUI_NodeHandle node,
                                       ArkUI_NodeAttributeType type,
                                       std::string* dst) {
    *dst = native_node_api_->getAttribute(node, type)->string;
  }

 private:
  LYNX_EXPORT NodeManager();
  template <typename T>
  ArkUI_NumberValue NumberValue(T val) {
    if constexpr (std::is_arithmetic_v<T>) {
      return {.f32 = static_cast<float>(val)};
    } else {
      static_assert(
          std::is_same_v<T, ArkUI_NumberValue>,
          "Arguments must be of type ArkUI_NumberValue or arithmetic types");
      return val;
    }
  }

  template <>
  ArkUI_NumberValue NumberValue(int32_t val) {
    return {.i32 = val};
  }

  template <>
  ArkUI_NumberValue NumberValue(uint32_t val) {
    return {.u32 = val};
  }

  template <typename T>
  T GetValue(const ArkUI_NumberValue* number_value) {
    static_assert(std::is_same_v<T, int> || std::is_same_v<T, float> ||
                      std::is_same_v<T, double> ||
                      std::is_same_v<T, uint32_t> ||
                      std::is_same_v<T, std::string>,
                  "Only accept float, double, int and unsigned int here.");

    if constexpr (std::is_same_v<T, int>) {
      return number_value->i32;
    } else if constexpr (std::is_same_v<T, float> ||
                         std::is_same_v<T, double>) {
      return number_value->f32;
    } else if constexpr (std::is_same_v<T, uint32_t>) {
      return number_value->u32;
    }
    return 0;
  }

  static ArkUI_NativeDialogAPI_1* GetDialog() {
    ArkUI_NativeDialogAPI_1* dialog = nullptr;
    OH_ArkUI_GetModuleInterface(ARKUI_NATIVE_DIALOG, ArkUI_NativeDialogAPI_1,
                                dialog);
    return dialog;
  }

  static ArkUI_NativeDialogAPI_2* GetDialog2() {
    ArkUI_NativeDialogAPI_2* dialog = nullptr;
    OH_ArkUI_GetModuleInterface(ARKUI_NATIVE_DIALOG, ArkUI_NativeDialogAPI_2,
                                dialog);
    return dialog;
  }

  ArkUI_NativeNodeAPI_1* native_node_api_{nullptr};
  ArkUI_NativeGestureAPI_1* native_gesture_api_{nullptr};
  void* native_gesture_api_2{nullptr};
  EventDispatcher* event_dispatcher_{nullptr};
};
}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_NODE_MANAGER_H_

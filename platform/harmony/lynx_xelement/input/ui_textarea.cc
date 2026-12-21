// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_xelement/input/ui_textarea.h"

#include <arkui/native_key_event.h>
#include <arkui/native_node.h>
#include <arkui/native_node_napi.h>
#include <deviceinfo.h>
#include <dlfcn.h>

#include <cmath>
#include <string>
#include <utility>

#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/dom/element_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"
#include "platform/harmony/lynx_xelement/input/input_shadow_node.h"

namespace lynx {
namespace tasm {
namespace harmony {

// Key events were added in API 14. Keep the library loadable on older devices.
static constexpr int kKeyEventApi = 14;

static bool IsForwardDelete(const ArkUI_UIInputEvent* key) {
  static void* handle =
      base::harmony::GetSharedObjectHandler(base::harmony::kAceNdkSoName);
  if (!key || !handle) {
    return false;
  }
  static auto get_type = reinterpret_cast<decltype(&OH_ArkUI_KeyEvent_GetType)>(
      dlsym(handle, "OH_ArkUI_KeyEvent_GetType"));
  static auto get_code =
      reinterpret_cast<decltype(&OH_ArkUI_KeyEvent_GetKeyCode)>(
          dlsym(handle, "OH_ArkUI_KeyEvent_GetKeyCode"));
  return get_type && get_code && get_type(key) == ARKUI_KEY_EVENT_DOWN &&
         get_code(key) == ARKUI_KEYCODE_FORWARD_DEL;
}

UIBase* UITextArea::Make(LynxContext* context, int sign,
                         const std::string& tag) {
  return new UITextArea(context, ARKUI_NODE_CUSTOM, sign, tag);
}

ArkUI_TextAreaType UITextArea::ParseTextAreaType(const lepus::Value& value) {
  ArkUI_TextAreaType type = ARKUI_TEXTAREA_TYPE_NORMAL;
  if (value.IsString()) {
    const auto& val = value.StdString();
    if (val == "text") {
      type = ARKUI_TEXTAREA_TYPE_NORMAL;
    } else if (val == "number" || val == "digit") {
      type = ARKUI_TEXTAREA_TYPE_NUMBER;
    } else if (val == "tel") {
      type = ARKUI_TEXTAREA_TYPE_PHONE_NUMBER;
    } else if (val == "email") {
      type = ARKUI_TEXTAREA_TYPE_EMAIL;
    } else {
      LOGE("x-textarea-ng can not recognize a undefined type")
    }
  }
  return type;
}

void UITextArea::OnNodeReady() { UIBaseInput::OnNodeReady(); }

UITextArea::UITextArea(LynxContext* context, ArkUI_NodeType type, int sign,
                       const std::string& tag)
    : UIBaseInput(context, type, sign, tag, ARKUI_NODE_TEXT_AREA) {
  NodeManager::Instance().RegisterNodeEvent(Node(), NODE_TOUCH_EVENT, this);
  if (OH_GetSdkApiVersion() >= kKeyEventApi) {
    NodeManager::Instance().RegisterNodeEvent(input_node_, NODE_ON_KEY_PRE_IME,
                                              this);
  }
  NodeManager::Instance().RegisterNodeEvent(input_node_,
                                            NODE_TEXT_AREA_ON_CHANGE, this);
  NodeManager::Instance().RegisterNodeEvent(
      input_node_, NODE_TEXT_AREA_ON_TEXT_SELECTION_CHANGE, this);

  NodeManager::Instance().RegisterNodeEvent(input_node_,
                                            NODE_TEXT_AREA_ON_SUBMIT, this);

  NodeManager::Instance().RegisterNodeEvent(input_node_,
                                            GetOnWillInsertEventType(), this);
  NodeManager::Instance().RegisterNodeEvent(input_node_,
                                            GetOnWillDeleteEventType(), this);
  NodeManager::Instance().RegisterNodeEvent(input_node_, GetOnPasteEventType(),
                                            this);

  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_TEXT_AREA_PLACEHOLDER_COLOR, INPUT_DEFAULT_COLOR);
}

UITextArea::~UITextArea() {
  NodeManager::Instance().UnregisterNodeEvent(Node(), NODE_TOUCH_EVENT);
  if (OH_GetSdkApiVersion() >= kKeyEventApi) {
    NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                                NODE_ON_KEY_PRE_IME);
  }
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              NODE_TEXT_AREA_ON_CHANGE);
  NodeManager::Instance().UnregisterNodeEvent(
      input_node_, NODE_TEXT_AREA_ON_TEXT_SELECTION_CHANGE);
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              NODE_TEXT_AREA_ON_SUBMIT);

  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              GetOnWillInsertEventType());
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              GetOnWillDeleteEventType());
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              GetOnPasteEventType());
}

void UITextArea::FrameDidChanged() {
  UIBaseInput::FrameDidChanged();
  NodeManager::Instance().SetAttributeWithNumberValue(input_node_,
                                                      NODE_POSITION, 0, 0);
  NodeManager::Instance().SetAttributeWithNumberValue(input_node_, NODE_WIDTH,
                                                      width_);
}

void UITextArea::OnPropUpdate(const std::string& name,
                              const lepus::Value& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_TEXT_AREA_ON_PROP_UPDATE);
  UIBaseInput::OnPropUpdate(name, value);
  if (name == "type") {
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_TYPE,
        static_cast<int32_t>(ParseTextAreaType(value)));
  } else if (name == "caret-color") {
    if (value.IsNil()) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_AREA_CARET_COLOR, 0xFF000000);
    } else {
      CSSStringParser parser =
          CSSStringParser::FromLepusString(value, CSSParserConfigs());
      CSSValue color = parser.ParseCSSColor();
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_AREA_CARET_COLOR, color.GetValue().UInt32());
    }
  } else if (name == "placeholder-color" || name == "-x-placeholder-color") {
    if (value.IsNil()) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_AREA_PLACEHOLDER_COLOR, INPUT_DEFAULT_COLOR);
    } else {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_AREA_PLACEHOLDER_COLOR,
          static_cast<uint32_t>(value.Number()));
    }
  } else if (name == "maxlength") {
    SetSelectedBreak(-1);
    textarea_max_length_ = static_cast<int32_t>(value.Number());
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_MAX_LENGTH, textarea_max_length_);
  } else if (name == "maxlines") {
    max_lines_ = value.IsNumber() ? static_cast<int32_t>(value.Number()) : 0;
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_MAX_LINES, max_lines_);
  } else if (name == "confirm-type") {
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_ENTER_KEY_TYPE,
        static_cast<int32_t>(ParseEnterKeyType(value)));
  } else if (name == "show-soft-input-on-focus") {
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_ENABLE_KEYBOARD_ON_FOCUS,
        static_cast<int32_t>(value.Bool()));

    show_soft_input_on_focus_ = value.Bool();
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_ENABLE_KEYBOARD_ON_FOCUS,
        show_soft_input_on_focus_ ? 1 : 0);
    // Not exposed from ArkUI
    // if (show_soft_input_on_focus_) {
    //   ArkUI_AttributeItem item = {.object = nullptr};
    //   NodeManager::Instance().SetAttribute(
    //     input_node_, NODE_TEXT_AREA_CUSTOM_KEYBOARD,
    //     &item);
    // } else {
    //   ArkUI_AttributeItem item = {.object = custom_keyboard_};
    //   NodeManager::Instance().SetAttribute(
    //     input_node_, NODE_TEXT_AREA_CUSTOM_KEYBOARD,
    //     &item);
    // }
  } else if (name == "line-spacing") {
    float line_spacing = 0;
    float screen_size[2] = {0};
    const int32_t width_index = 0;
    context_->ScreenSize(screen_size);
    if (value.IsString()) {
      line_spacing = LynxUnitUtils::ToVPFromUnitValue(
          value.StdString(), screen_size[width_index],
          context_->DevicePixelRatio());
    } else if (value.IsNumber()) {
      line_spacing = static_cast<float>(value.Number());
    }
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_LINE_SPACING, line_spacing);
  } else if (name == "input-filter") {
    ArkUI_AttributeItem item = {.string = value.CString()};
    NodeManager::Instance().SetAttribute(input_node_,
                                         NODE_TEXT_AREA_INPUT_FILTER, &item);
  }
}

void UITextArea::OnNodeEvent(ArkUI_NodeEvent* event) {
  UIBaseInput::OnNodeEvent(event);
  const auto type = OH_ArkUI_NodeEvent_GetEventType(event);
  if (type == NODE_TOUCH_EVENT && !readonly_) {
    auto* input_event = OH_ArkUI_NodeEvent_GetInputEvent(event);
    const auto action = OH_ArkUI_UIInputEvent_GetAction(input_event);
    if (action == UI_TOUCH_EVENT_ACTION_UP) {
      NodeManager::Instance().SetAttributeWithNumberValue(input_node_,
                                                          NODE_FOCUS_STATUS, 1);
    }
  } else if (type == NODE_ON_KEY_PRE_IME && selected_break_ >= 0 &&
             !readonly_) {
    // Backspace deletes from the right edge. Forward delete needs the left
    // edge.
    if (IsForwardDelete(OH_ArkUI_NodeEvent_GetInputEvent(event))) {
      const auto start = selected_break_;
      SetSelectedBreak(-1);
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, GetCaretAttributeType(), start);
    }
  } else if (type == NODE_TEXT_AREA_ON_CHANGE) {
    if (!ShouldSuppressDefaultValueEvent()) {
      SendInputEvent();
    }
    const int32_t line = NodeManager::Instance().GetAttribute<int32_t>(
        input_node_, NODE_TEXT_AREA_CONTENT_LINE_COUNT);
    if (line != current_lines_) {
      current_lines_ = line;
      const auto param = lepus::Dictionary::Create();
      param->SetValue("line", current_lines_);
      CustomEvent event{Sign(), "line", "detail", lepus_value(param)};
      context_->SendEvent(event);
    }

  } else if (type == NODE_TEXT_AREA_ON_TEXT_SELECTION_CHANGE) {
    if (ShouldSuppressDefaultValueEvent()) {
      return;
    }
    auto* component_event = OH_ArkUI_NodeEvent_GetNodeComponentEvent(event);
    auto start = component_event->data[0].i32;
    const auto end = component_event->data[1].i32;
    if (selected_break_ >= 0) {
      if (start == end && end == selected_break_ + 1) {
        start = selected_break_;
      } else {
        SetSelectedBreak(-1);
      }
    }
    SendSelectionChangeEvent(start, end);
  } else if (type == NODE_TEXT_AREA_ON_SUBMIT) {
    SendConfirmEvent();
  }
}

ArkUI_NodeAttributeType UITextArea::GetTextAttributeType() const {
  return NODE_TEXT_AREA_TEXT;
}

ArkUI_NodeAttributeType UITextArea::GetPlaceholderAttributeType() const {
  return NODE_TEXT_INPUT_PLACEHOLDER_FONT;
}

ArkUI_NodeAttributeType UITextArea::GetSelectionAttributeType() const {
  return NODE_TEXT_AREA_TEXT_SELECTION;
}

ArkUI_NodeAttributeType UITextArea::GetCaretAttributeType() const {
  return NODE_TEXT_AREA_CARET_OFFSET;
}

ArkUI_NodeAttributeType UITextArea::GetEditingAttributeType() const {
  return NODE_TEXT_AREA_EDITING;
}

ArkUI_NodeAttributeType UITextArea::GetPlaceholderTextAttributeType() const {
  return NODE_TEXT_AREA_PLACEHOLDER;
}

ArkUI_NodeAttributeType UITextArea::GetBlurOnSubmitAttributeType() const {
  return NODE_TEXT_AREA_BLUR_ON_SUBMIT;
}

ArkUI_NodeEventType UITextArea::GetOnWillInsertEventType() const {
  return NODE_TEXT_AREA_ON_WILL_INSERT;
}

ArkUI_NodeEventType UITextArea::GetOnWillDeleteEventType() const {
  return NODE_TEXT_AREA_ON_WILL_DELETE;
}

ArkUI_NodeEventType UITextArea::GetOnPasteEventType() const {
  return NODE_TEXT_AREA_ON_PASTE;
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

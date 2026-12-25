// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_xelement/input/ui_base_input.h"

#include <harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "base/include/platform/harmony/harmony_vsync_manager.h"
#include "base/include/string/string_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"
#include "platform/harmony/lynx_xelement/input/input_shadow_node.h"
namespace lynx {
namespace tasm {
namespace harmony {
ArkUI_EnterKeyType UIBaseInput::ParseEnterKeyType(const lepus::Value& value) {
  ArkUI_EnterKeyType type = ARKUI_ENTER_KEY_TYPE_DONE;
  if (value.IsString()) {
    const auto& val = value.StdString();
    if (val == "send") {
      type = ARKUI_ENTER_KEY_TYPE_SEND;
    } else if (val == "search") {
      type = ARKUI_ENTER_KEY_TYPE_SEARCH;
    } else if (val == "go") {
      type = ARKUI_ENTER_KEY_TYPE_GO;
    } else if (val == "done") {
      type = ARKUI_ENTER_KEY_TYPE_DONE;
    } else if (val == "next") {
      type = ARKUI_ENTER_KEY_TYPE_NEXT;
    } else {
      LOGE("x-input-ng can not recognize a undefined confirm-type")
    }
  }
  return type;
}

UIBaseInput::UIBaseInput(LynxContext* context, ArkUI_NodeType type, int sign,
                         const std::string& tag, ArkUI_NodeType input_node_type)
    : UIView(context, type, sign, tag) {
  NodeManager::Instance().SetAttributeWithNumberValue(
      Node(), NODE_SCROLL_BAR_DISPLAY_MODE,
      static_cast<int32_t>(ARKUI_SCROLL_BAR_DISPLAY_MODE_OFF));
  input_node_ = NodeManager::Instance().CreateNode(input_node_type);
  custom_keyboard_ = NodeManager::Instance().CreateNode(ARKUI_NODE_CUSTOM);

  NodeManager::Instance().RegisterNodeCustomEvent(
      Node(), ARKUI_NODE_CUSTOM_EVENT_ON_MEASURE, this);

  NodeManager::Instance().AddNodeEventReceiver(input_node_,
                                               UIBase::EventReceiver);
  NodeManager::Instance().InsertNode(Node(), input_node_, 0);
  NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_CLIP, 1);

  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_BACKGROUND_COLOR, 0x00000000);
  NodeManager::Instance().SetAttributeWithNumberValue(input_node_, NODE_PADDING,
                                                      0.0, 0.0, 0.0, 0.0);
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_BORDER_RADIUS, 0.0, 0.0, 0.0, 0.0);

  NodeManager::Instance().RegisterNodeEvent(input_node_,
                                            NODE_EVENT_ON_AREA_CHANGE, this);
  NodeManager::Instance().RegisterNodeEvent(input_node_, NODE_ON_FOCUS, this);
  NodeManager::Instance().RegisterNodeEvent(input_node_, NODE_ON_BLUR, this);
  NodeManager::Instance().RegisterNodeEvent(input_node_, NODE_EVENT_ON_APPEAR,
                                            this);
}

UIBaseInput::~UIBaseInput() {
  NodeManager::Instance().UnregisterNodeCustomEvent(
      Node(), ARKUI_NODE_CUSTOM_EVENT_ON_MEASURE);
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              NODE_EVENT_ON_AREA_CHANGE);
  NodeManager::Instance().UnregisterNodeEvent(input_node_,
                                              NODE_EVENT_ON_APPEAR);

  NodeManager::Instance().UnregisterNodeEvent(input_node_, NODE_ON_FOCUS);
  NodeManager::Instance().UnregisterNodeEvent(input_node_, NODE_ON_BLUR);

  NodeManager::Instance().RemoveNodeEventReceiver(input_node_,
                                                  UIBase::EventReceiver);
  NodeManager::Instance().DisposeNode(input_node_);
  NodeManager::Instance().DisposeNode(custom_keyboard_);
  context_->UnsetFocusedTarget(weak_from_this());
}

bool UIBaseInput::Focusable() { return !readonly_; }

void UIBaseInput::UpdateLayout(float left, float top, float width, float height,
                               const float* paddings, const float* margins,
                               const float* sticky, float max_height,
                               uint32_t node_index) {
  UIView::UpdateLayout(left, top, width, height, paddings, margins, sticky,
                       max_height, node_index);
  if (background_drawable_) {
    padding_top_ = background_drawable_->GetBorderTopWidth() + padding_top_;
    padding_left_ = background_drawable_->GetBorderLeftWidth() + padding_left_;
    padding_bottom_ =
        background_drawable_->GetBorderBottomWidth() + padding_bottom_;
    padding_right_ =
        background_drawable_->GetBorderRightWidth() + padding_right_;
  }
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_PADDING, padding_top_, padding_right_, padding_bottom_,
      padding_left_);
  context_->FindShadowNodeAndRunTask(Sign(), [this](ShadowNode* node) {
    InputShadowNode* shadow_node = reinterpret_cast<InputShadowNode*>(node);
    float max_height = shadow_node->ComputedMaxHeight();
    if (max_height == LayoutNodeStyle::UNDEFINED_MAX_SIZE) {
      max_height = INPUT_UNDEFINED_FLOAT;
    }
    if (max_height != this->max_height_) {
      this->max_height_ = max_height;
    }
    float computed_height = shadow_node->ComputedHeight();
    // TODO: We can not distinguish between computed_height == 0 and
    // computed_height == auto
    if (computed_height == 0) {
      computed_height = INPUT_UNDEFINED_FLOAT;
    }
    if (computed_height != this->computed_height_) {
      this->computed_height_ = computed_height;
    }
  });
  context_->GetUIOwner()->KeyboardAvoidingInputDidLayout(
      this, avoid_keyboard_in_lynx_view_, avoid_keyboard_spacing_in_lynx_view_);
}

void UIBaseInput::OnPropUpdate(const std::string& name,
                               const lepus::Value& value) {
  UIView::OnPropUpdate(name, value);
  // A rejected edit can leave its source pending without an ON_CHANGE.
  if (name == "input-filter" || name == "maxlength") {
    if (pending_input_source_ != InputSource::kSilent) {
      pending_input_source_ = InputSource::kUser;
      text_before_edit_.clear();
      replacing_break_ = false;
    }
  }
  if (!keyboard_event_observer_registered_) {
    keyboard_event_observer_registered_ = true;
    context_->GetUIOwner()->AddKeyboardEventObserver(Sign());
  }

  if (name == "disabled") {
    bool disabled = value.Bool();
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_HIT_TEST_BEHAVIOR,
        static_cast<int32_t>(disabled ? ARKUI_HIT_TEST_MODE_NONE
                                      : ARKUI_HIT_TEST_MODE_DEFAULT));
    NodeManager::Instance().SetAttributeWithNumberValue(
        node_, NODE_HIT_TEST_BEHAVIOR,
        static_cast<int32_t>(disabled ? ARKUI_HIT_TEST_MODE_NONE
                                      : ARKUI_HIT_TEST_MODE_DEFAULT));
    readonly_ = disabled;
    if (disabled) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, GetEditingAttributeType(), 0);
      NodeManager::Instance().SetAttributeWithNumberValue(input_node_,
                                                          NODE_FOCUS_STATUS, 0);
    }
  } else if (name == "readonly") {
    readonly_ = value.Bool();
  } else if (name == "default-value") {
    if (default_value_consumed_) {
      return;
    }
    if (value.IsNil() || value.IsString()) {
      const std::string text = value.IsString() ? value.StdString() : "";
      const std::string current_text =
          NodeManager::Instance().GetAttribute<std::string>(
              input_node_, GetTextAttributeType());
      if (current_text == text) {
        return;
      }
      // ON_CHANGE can arrive after the UI task that restores selection events.
      pending_input_source_ = InputSource::kSilent;
      should_suppress_default_value_events_ = true;
      SetTextValue(text);
      ScheduleClearDefaultValueEventSuppression();
    }
  } else if (name == "text-align") {
    int32_t align = static_cast<int32_t>(value.Number());
    if (align == 0 || align == 3) {  // left && start
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_ALIGN,
          static_cast<int32_t>(ARKUI_TEXT_ALIGNMENT_START));
    } else if (align == 2 || align == 4) {  // right && end
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_ALIGN,
          static_cast<int32_t>(ARKUI_TEXT_ALIGNMENT_END));
    } else if (align == 1) {  // center
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_ALIGN,
          static_cast<int32_t>(ARKUI_TEXT_ALIGNMENT_CENTER));
    } else if (align == 5) {  // justify
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_TEXT_ALIGN,
          static_cast<int32_t>(ARKUI_TEXT_ALIGNMENT_JUSTIFY));
    }
  } else if (name == "font-size") {
    if (value.IsNil()) {
      font_size_ = INPUT_UNDEFINED_FLOAT;
    } else {
      font_size_ = value.Number();
    }
  } else if (name == "placeholder-font-size" ||
             name == "-x-placeholder-font-size") {
    if (value.IsNil()) {
      placeholder_font_size_ = INPUT_UNDEFINED_FLOAT;
    } else {
      placeholder_font_size_ = value.Number();
    }
  } else if (name == "color") {
    if (value.IsNil()) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_FONT_COLOR, 0xFFFFFFFF);
    } else {
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, NODE_FONT_COLOR, static_cast<uint32_t>(value.Number()));
    }
  } else if (name == "font-style") {
    int32_t intValue = static_cast<int32_t>(value.Number());
    if (intValue != 0 && intValue != 1) {
      font_style_ = INPUT_UNDEFINED_INT;
    } else {
      font_style_ = intValue;
    }
  } else if (name == "placeholder-font-style" ||
             name == "-x-placeholder-font-style") {
    int32_t intValue = static_cast<int32_t>(value.Number());
    if (intValue != 0 && intValue != 1) {
      placeholder_font_style_ = INPUT_UNDEFINED_INT;
    } else {
      placeholder_font_style_ = intValue;
    }
  } else if (name == "font-weight") {
    int32_t font_weight = static_cast<int32_t>(value.Number());
    int32_t ark_ui_font_weight = ARKUI_FONT_WEIGHT_NORMAL;
    if (font_weight == 0) {
      ark_ui_font_weight = ARKUI_FONT_WEIGHT_NORMAL;
    } else if (font_weight == 1) {
      ark_ui_font_weight = ARKUI_FONT_WEIGHT_BOLD;
    } else if (font_weight >= 2 && font_weight <= 10) {
      ark_ui_font_weight = font_weight - 2;
    } else {
      ark_ui_font_weight = INPUT_UNDEFINED_INT;
    }
    font_weight_ = ark_ui_font_weight;
  } else if (name == "placeholder-font-weight" ||
             name == "-x-placeholder-font-weight") {
    int32_t font_weight = static_cast<int32_t>(value.Number());
    int32_t ark_ui_font_weight = ARKUI_FONT_WEIGHT_NORMAL;
    if (font_weight == 0) {
      ark_ui_font_weight = ARKUI_FONT_WEIGHT_NORMAL;
    } else if (font_weight == 1) {
      ark_ui_font_weight = ARKUI_FONT_WEIGHT_BOLD;
    } else if (font_weight >= 2 && font_weight <= 10) {
      ark_ui_font_weight = font_weight - 2;
    } else {
      ark_ui_font_weight = INPUT_UNDEFINED_INT;
    }
    placeholder_font_weight_ = ark_ui_font_weight;
  } else if (name == "font-family") {
    font_family_ = value.StdString();
  } else if (name == "placeholder-font-family" ||
             name == "-x-placeholder-font-family") {
    placeholder_font_family_ = value.StdString();
  } else if (name == "placeholder") {
    if (value.IsNil()) {
      placeholder_ = "";
    } else {
      placeholder_ = value.StdString();
    }
  } else if (name == "confirm-enter") {
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, GetBlurOnSubmitAttributeType(),
        static_cast<uint32_t>(!value.Bool()));
  } else if (name == "set-soft-input-mode") {
    if (!value.IsString()) {
      return;
    }
    context_->GetUIOwner()->SetSoftInputMode(value.StdString());
  } else if (name == "avoid-keyboard") {
    avoid_keyboard_in_lynx_view_ = value.Bool();
    context_->GetUIOwner()->AvoidKeyboardPropsDidChangeForOwner(
        this, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
  } else if (name == "avoid-keyboard-spacing") {
    if (value.IsString()) {
      float screen_size[2] = {0};
      const int32_t width_index = 0;
      context_->ScreenSize(screen_size);
      avoid_keyboard_spacing_in_lynx_view_ = LynxUnitUtils::ToVPFromUnitValue(
          value.StdString(), screen_size[width_index],
          context_->DevicePixelRatio());
    } else if (value.IsNumber()) {
      avoid_keyboard_spacing_in_lynx_view_ = static_cast<float>(value.Number());
    }
    context_->GetUIOwner()->AvoidKeyboardPropsDidChangeForOwner(
        this, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
  } else if (name == "hold-keyboard") {
    hold_keyboard_ = value.Bool();
  }
}

void UIBaseInput::OnNodeReady() {
  UIView::OnNodeReady();
  SetupFont();
  SetupPlaceholderFont();
  default_value_consumed_ = true;
  bool focused = NodeManager::Instance().GetAttribute<int>(
                     input_node_, NODE_FOCUS_STATUS) == 1;
  if (focused) {
    context_->GetUIOwner()->KeyboardAvoidingInputDidFocus(
        this, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
  }
}

void UIBaseInput::SetupFont() {
  float font_size = font_size_;
  if (font_size == INPUT_UNDEFINED_FLOAT) {
    font_size = 14.f;
  }
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_FONT_SIZE, font_size);

  int32_t font_style = font_style_;
  if (font_style == INPUT_UNDEFINED_INT) {
    font_style = 0;
  }

  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_FONT_STYLE, font_style);

  int32_t font_weight = font_weight_;
  if (font_weight == INPUT_UNDEFINED_INT) {
    font_weight = ARKUI_FONT_WEIGHT_NORMAL;
  }
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, NODE_FONT_WEIGHT, font_weight);

  ArkUI_AttributeItem item = {.string = font_family_.c_str()};
  NodeManager::Instance().SetAttribute(input_node_, NODE_FONT_FAMILY, &item);
}

void UIBaseInput::SetupPlaceholderFont() {
  float placeholder_font_size = placeholder_font_size_;
  if (placeholder_font_size == INPUT_UNDEFINED_FLOAT) {
    placeholder_font_size = NodeManager::Instance()
                                .GetAttribute(input_node_, NODE_FONT_SIZE)
                                ->value[0]
                                .f32;
  }
  int32_t placeholder_font_style = placeholder_font_style_;
  if (placeholder_font_style == INPUT_UNDEFINED_INT) {
    placeholder_font_style = NodeManager::Instance()
                                 .GetAttribute(input_node_, NODE_FONT_STYLE)
                                 ->value[0]
                                 .i32;
  }
  int32_t placeholder_font_weight = placeholder_font_weight_;
  if (placeholder_font_weight == INPUT_UNDEFINED_INT) {
    placeholder_font_weight = NodeManager::Instance()
                                  .GetAttribute(input_node_, NODE_FONT_WEIGHT)
                                  ->value[0]
                                  .i32;
  }
  std::string placeholder_font_family = placeholder_font_family_;
  if (placeholder_font_family.empty()) {
    placeholder_font_family = NodeManager::Instance()
                                  .GetAttribute(input_node_, NODE_FONT_FAMILY)
                                  ->string;
  }

  ArkUI_AttributeItem item{};
  ArkUI_NumberValue value[] = {{.f32 = placeholder_font_size},
                               {.i32 = placeholder_font_style},
                               {.i32 = placeholder_font_weight}};
  item.value = value;
  item.string = placeholder_font_family.c_str();
  item.size = sizeof(value) / sizeof(ArkUI_NumberValue);
  NodeManager::Instance().SetAttribute(input_node_,
                                       GetPlaceholderAttributeType(), &item);

  ArkUI_AttributeItem placeholder = {.string = placeholder_.c_str()};
  NodeManager::Instance().SetAttribute(
      input_node_, GetPlaceholderTextAttributeType(), &placeholder);
}

void UIBaseInput::OnMeasure(ArkUI_LayoutConstraint* layout_constraint) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_INPUT_ON_MEASURE);

  ArkUI_LayoutConstraint* indefinite_constraint =
      OH_ArkUI_LayoutConstraint_Create();
  OH_ArkUI_LayoutConstraint_SetMinHeight(indefinite_constraint, 0);
  OH_ArkUI_LayoutConstraint_SetMaxHeight(indefinite_constraint, INT_MAX);

  OH_ArkUI_LayoutConstraint_SetMinWidth(indefinite_constraint,
                                        context_->ScaledDensity() * width_);
  OH_ArkUI_LayoutConstraint_SetMaxWidth(indefinite_constraint,
                                        context_->ScaledDensity() * width_);
  NodeManager::Instance().MeasureNode(input_node_, indefinite_constraint);
  OH_ArkUI_LayoutConstraint_Dispose(indefinite_constraint);

  float ui_height = OnArkUILayoutChanged();

  ArkUI_LayoutConstraint* definite_constraint =
      OH_ArkUI_LayoutConstraint_Create();
  OH_ArkUI_LayoutConstraint_SetMinHeight(definite_constraint, 0);
  OH_ArkUI_LayoutConstraint_SetMaxHeight(definite_constraint,
                                         context_->ScaledDensity() * height_);

  if ((ui_height > height_ || height_ - ui_height < 1.0f) &&
      (max_height_ == INPUT_UNDEFINED_FLOAT || ui_height < max_height_)) {
    OH_ArkUI_LayoutConstraint_SetMaxHeight(
        definite_constraint, context_->ScaledDensity() * ui_height);
  }

  if (computed_height_ != INPUT_UNDEFINED_FLOAT) {
    OH_ArkUI_LayoutConstraint_SetMaxHeight(
        definite_constraint, context_->ScaledDensity() * computed_height_);
  } else if (max_height_ != INPUT_UNDEFINED_FLOAT && ui_height > max_height_) {
    OH_ArkUI_LayoutConstraint_SetMaxHeight(
        definite_constraint, context_->ScaledDensity() * max_height_);
  }

  OH_ArkUI_LayoutConstraint_SetMinWidth(definite_constraint,
                                        context_->ScaledDensity() * width_);
  OH_ArkUI_LayoutConstraint_SetMaxWidth(definite_constraint,
                                        context_->ScaledDensity() * width_);
  NodeManager::Instance().MeasureNode(input_node_, definite_constraint);
  OH_ArkUI_LayoutConstraint_Dispose(definite_constraint);

  NodeManager::Instance().SetMeasuredSize(Node(),
                                          context_->ScaledDensity() * width_,
                                          context_->ScaledDensity() * height_);
}

void UIBaseInput::OnNodeEvent(ArkUI_NodeEvent* event) {
  UIView::OnNodeEvent(event);
  auto type = OH_ArkUI_NodeEvent_GetEventType(event);
  if (type == NODE_TOUCH_EVENT || type == NODE_ON_BLUR) {
    SetSelectedBreak(-1);
  }
  if (type == NODE_EVENT_ON_APPEAR) {
  } else if (type == NODE_EVENT_ON_AREA_CHANGE) {
  } else if (type == NODE_ON_FOCUS) {
    context_->GetUIOwner()->KeyboardAvoidingInputDidFocus(
        this, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
    SendFocusEvent();
    context_->SetFocusedTarget(weak_from_this());
  } else if (type == NODE_ON_BLUR) {
    context_->GetUIOwner()->KeyboardAvoidingInputDidBlur(this, false);
    SendBlurEvent();
    context_->UnsetFocusedTarget(weak_from_this());
  } else if (type == GetOnWillInsertEventType() ||
             type == GetOnWillDeleteEventType()) {
    // A rejected paste or filtered setValue may never send ON_CHANGE.
    // ArkUI reports a paste separately from keyboard insertions/deletions.
    if (type == GetOnWillInsertEventType()) {
      CaptureEdit(InputSource::kInsert);
    } else {
      SetSelectedBreak(-1);
      // Replacing a selection sends WILL_INSERT followed by WILL_DELETE.
      // Keep the original range if ArkUI filters out the entire insertion.
      if (pending_input_source_ == InputSource::kInsert &&
          !text_before_edit_.empty() && edit_start_ != edit_end_) {
        pending_input_source_ = InputSource::kReplace;
      } else {
        CaptureEdit(InputSource::kUser);
      }
    }
    should_suppress_default_value_events_ = false;
    ArkUI_NumberValue value[] = {
        {.i32 = readonly_ ? 0 : 1},
    };
    OH_ArkUI_NodeEvent_SetReturnNumberValue(event, value, 1);
  } else if (type == GetOnPasteEventType()) {
    CaptureEdit(InputSource::kPaste);
    should_suppress_default_value_events_ = false;
  }
}

void UIBaseInput::OnFocusChange(bool has_focus, bool is_focus_transition) {
  if (has_focus) {
    context_->GetUIOwner()->KeyboardAvoidingInputDidFocus(
        this, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
  } else {
    context_->GetUIOwner()->KeyboardAvoidingInputDidBlur(this,
                                                         is_focus_transition);
    if (!is_focus_transition) {
      if (!hold_keyboard_) {
        NodeManager::Instance().SetAttributeWithNumberValue(
            input_node_, GetEditingAttributeType(), 0);
        NodeManager::Instance().SetAttributeWithNumberValue(
            input_node_, NODE_FOCUS_STATUS, 0);
      }
    }
  }
}

float UIBaseInput::OnArkUILayoutChanged() {
  int32_t ui_height =
      NodeManager::Instance().GetMeasuredSize(input_node_).height /
      GetContext()->ScaledDensity();

  float placeholder_font_size = placeholder_font_size_;
  if (placeholder_font_size == INPUT_UNDEFINED_FLOAT) {
    placeholder_font_size = NodeManager::Instance()
                                .GetAttribute(input_node_, NODE_FONT_SIZE)
                                ->value[0]
                                .f32;
  }

  std::string place_holder_font_family = placeholder_font_family_;
  if (place_holder_font_family.empty()) {
    place_holder_font_family = NodeManager::Instance()
                                   .GetAttribute(input_node_, NODE_FONT_FAMILY)
                                   ->string;
  }

  int32_t placeholder_font_style = placeholder_font_style_;
  if (placeholder_font_style == INPUT_UNDEFINED_INT) {
    placeholder_font_style = NodeManager::Instance()
                                 .GetAttribute(input_node_, NODE_FONT_STYLE)
                                 ->value[0]
                                 .i32;
  }
  int32_t placeholder_font_weight = placeholder_font_weight_;
  if (placeholder_font_weight == INPUT_UNDEFINED_INT) {
    placeholder_font_weight = NodeManager::Instance()
                                  .GetAttribute(input_node_, NODE_FONT_WEIGHT)
                                  ->value[0]
                                  .i32;
  }

  int32_t width_used_by_measure =
      width_for_measure_ != INPUT_UNDEFINED_FLOAT ? width_for_measure_ : width_;

  float placeholder_height = MeasureTextHeight(
      placeholder_font_size, width_used_by_measure, placeholder_font_weight,
      placeholder_font_style, 0, place_holder_font_family, placeholder_);

  float font_size = NodeManager::Instance()
                        .GetAttribute(input_node_, NODE_FONT_SIZE)
                        ->value[0]
                        .f32;
  int32_t font_style = NodeManager::Instance()
                           .GetAttribute(input_node_, NODE_FONT_STYLE)
                           ->value[0]
                           .i32;
  int32_t font_weight = NodeManager::Instance()
                            .GetAttribute(input_node_, NODE_FONT_WEIGHT)
                            ->value[0]
                            .i32;
  std::string font_family = NodeManager::Instance()
                                .GetAttribute(input_node_, NODE_FONT_FAMILY)
                                ->string;

  float min_content_height =
      MeasureTextHeight(font_size, width_used_by_measure, font_weight,
                        font_style, 0, font_family, " ");

  if (placeholder_height > ui_height) {
    ui_height = placeholder_height;
  }

  if (min_content_height > ui_height) {
    ui_height = min_content_height;
  }

  context_->FindShadowNodeAndRunTask(Sign(), [ui_height](ShadowNode* node) {
    InputShadowNode* shadow_node = reinterpret_cast<InputShadowNode*>(node);
    if (shadow_node->UIHeight() != ui_height) {
      shadow_node->SetUIHeight(ui_height);
      shadow_node->RequestLayout();
    }
  });

  return ui_height;
}

int32_t UIBaseInput::MeasureTextHeight(float font_size, float max_width,
                                       int font_weight, int font_style,
                                       int line_spacing,
                                       std::string font_family,
                                       std::string value) {
  ParagraphStyleHarmony paragraph_style;

  std::shared_ptr<FontFaceManager> font_face_manager =
      context_->GetFontFaceManager();
  std::shared_ptr<FontCollectionHarmony> font_collection = nullptr;
  if (font_face_manager != nullptr) {
    font_collection = font_face_manager->GetFontCollection();
  }
  if (font_collection == nullptr) {
    font_collection = FontCollectionHarmony::MakeSharedFontCollectionHarmony();
    ;
  }

  paragraph_style.SetLineSpacingScale((font_size + line_spacing) / font_size);

  std::unique_ptr<ParagraphBuilderHarmony> builder =
      std::make_unique<ParagraphBuilderHarmony>(&paragraph_style,
                                                font_collection.get());

  TextStyleHarmony text_style;
  text_style.SetFontSize(font_size);

  if (!font_family.empty()) {
    auto family_vec =
        font_face_manager->GetCustomFamiliesFromRawString(font_family);
    text_style.SetCustomFontFamilyVector(std::move(family_vec));
  }

  text_style.SetFontWeight(static_cast<OH_Drawing_FontWeight>(font_weight));
  text_style.SetFontStyle(static_cast<OH_Drawing_FontStyle>(font_style));
  builder->PushTextStyle(text_style);
  builder->AddText(value.c_str());
  builder->PopTextStyle();
  auto paragraph = builder->CreateParagraph(font_collection, 0);
  paragraph->Layout(max_width);

  float height = paragraph->GetHeight();

  return height;
}

void UIBaseInput::SetSelectedBreak(int32_t index) {
  if (selected_break_ == index) {
    return;
  }
  selected_break_ = index;
  // The native buffer still contains the selected break. Reserve its slot
  // until the replacement is applied, including at the length limit.
  if (textarea_max_length_ > 0 &&
      textarea_max_length_ < std::numeric_limits<int32_t>::max()) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, NODE_TEXT_AREA_MAX_LENGTH,
        textarea_max_length_ + (index >= 0 ? 1 : 0));
  }
}

// ArkUI handles paste separately from WILL_INSERT, and applies its regex
// and length filters before ON_CHANGE. Save the replaced range so we can
// distinguish a rejected paste from a deletion and keep the original suffix.
void UIBaseInput::CaptureEdit(InputSource source) {
  pending_input_source_ = source;
  text_before_edit_.clear();
  replacing_break_ = false;
  if (source == InputSource::kUser && max_lines_ <= 0) {
    return;
  }
  const auto* selection = NodeManager::Instance().GetAttribute(
      input_node_, GetSelectionAttributeType());
  if (!selection || selection->size < 2) {
    return;
  }
  edit_start_ = std::max(0, selection->value[0].i32);
  edit_end_ = std::max(0, selection->value[1].i32);
  if (edit_start_ > edit_end_) {
    std::swap(edit_start_, edit_end_);
  }
  replacing_break_ = selected_break_ >= 0 && edit_start_ == edit_end_ &&
                     edit_start_ == static_cast<size_t>(selected_break_) + 1;
  if (max_lines_ > 0 || edit_start_ != edit_end_ || replacing_break_) {
    text_before_edit_ =
        base::U8StringToU16(NodeManager::Instance().GetAttribute<std::string>(
            input_node_, GetTextAttributeType()));
  }
}

// CRLF uses one line, and a truncated prefix must not retain half the pair.
// The same scan works for UTF-8 setValue and UTF-16 selection offsets.
template <typename String>
static size_t LineLimit(const String& text, size_t start, size_t end,
                        int32_t& lines) {
  for (size_t i = start; i < end; ++i) {
    if (text[i] == '\r' || text[i] == '\n') {
      if (--lines <= 0) {
        return i;
      }
      if (text[i] == '\r' && i + 1 < end && text[i + 1] == '\n') {
        ++i;
      }
    }
  }
  return end;
}

bool UIBaseInput::ApplyEditLimits(std::string& text, InputSource source) {
  const bool replace_break = std::exchange(replacing_break_, false);
  if (max_lines_ <= 0 && text_before_edit_.empty()) {
    return true;
  }
  auto before = std::move(text_before_edit_);
  auto after = base::U8StringToU16(text);
  if (edit_end_ > before.size()) {
    return true;
  }
  const size_t suffix = before.size() - edit_end_;
  if (after.size() < edit_start_ + suffix ||
      after.compare(0, edit_start_, before, 0, edit_start_) ||
      after.compare(after.size() - suffix, suffix, before, edit_end_, suffix)) {
    return true;
  }
  // A collapsed native selection inserts after the break. Only remove
  // that break once ArkUI has accepted the new text at the expected caret.
  const bool remove_break = replace_break && edit_start_ > 0 &&
                            before[edit_start_ - 1] == u'\n' &&
                            after.size() > before.size();
  if (remove_break) {
    after.erase(--edit_start_, 1);
  }
  size_t end = after.size() - suffix;
  if (max_lines_ > 0) {
    // Only the inserted part may be truncated. Reserve the prefix and suffix.
    int32_t lines = max_lines_;
    LineLimit(before, 0, edit_start_, lines);
    LineLimit(before, edit_end_, before.size(), lines);
    end = LineLimit(after, edit_start_, end, lines);
  }
  const bool rejected =
      end == edit_start_ &&
      (source == InputSource::kPaste || source == InputSource::kReplace ||
       end < after.size() - suffix);
  if (!rejected && !remove_break && end == after.size() - suffix) {
    return true;
  }
  after.erase(end, after.size() - suffix - end);
  const bool changed = !rejected && after != before;
  text = base::U16StringToU8(changed ? after : before);
  // The corrective write can itself deliver a deferred ON_CHANGE.
  pending_input_source_ = rejected && edit_start_ != edit_end_
                              ? InputSource::kRestoreSelection
                              : InputSource::kSilent;
  SetTextValue(text);
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, GetSelectionAttributeType(),
      static_cast<int32_t>(rejected ? edit_start_ : end),
      static_cast<int32_t>(rejected ? edit_end_ : end));
  return changed;
}

void UIBaseInput::SendInputEvent() {
  const auto source = std::exchange(pending_input_source_, InputSource::kUser);
  if (source == InputSource::kRestoreSelection) {
    // A fully rejected paste can leave the native buffer empty until the
    // corrective ON_CHANGE. Only then can ArkUI select the old range again.
    NodeManager::Instance().SetAttributeWithNumberValue(
        input_node_, GetSelectionAttributeType(),
        static_cast<int32_t>(edit_start_), static_cast<int32_t>(edit_end_));
    return;
  }
  if (source == InputSource::kSilent) {
    return;
  }
  auto value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());

  const bool changed =
      source == InputSource::kProgrammatic || ApplyEditLimits(value, source);
  const int32_t selected_break = selected_break_;
  SetSelectedBreak(-1);
  if (!changed) {
    if (selected_break >= 0 &&
        pending_input_source_ != InputSource::kRestoreSelection) {
      SendSelectionChangeEvent(selected_break + 1, selected_break + 1);
    }
    return;
  }
  bool focused = NodeManager::Instance().GetAttribute<int>(
                     input_node_, NODE_FOCUS_STATUS) == 1;

  auto cursor = NodeManager::Instance().GetAttribute(
      input_node_, GetSelectionAttributeType());

  auto selectionStart = focused ? cursor->value[0].i32 : -1;
  auto selectionEnd = focused ? cursor->value[1].i32 : -1;

  const auto param = lepus::Dictionary::Create();
  param->SetValue("value", value);
  param->SetValue("selectionStart", selectionStart);
  param->SetValue("selectionEnd", selectionEnd);
  param->SetValue("isComposing", false);
  const bool pasting = source == InputSource::kPaste;
  param->SetValue("inputType", std::string(pasting ? "paste" : "normal"));
  param->SetValue("source", std::string(source == InputSource::kProgrammatic
                                            ? "programmatic"
                                            : (pasting ? "paste" : "user")));
  CustomEvent event{Sign(), "input", "detail", lepus_value(param)};
  context_->SendEvent(event);
  // Replacing a selected newline with one character leaves the native
  // caret in place, so ArkUI does not report the collapsed selection.
  if (selected_break >= 0 && selectionStart == selectionEnd &&
      selectionEnd == selected_break + 1) {
    SendSelectionChangeEvent(selectionStart, selectionEnd);
  }
}

void UIBaseInput::SendSelectionChangeEvent(const int32_t start,
                                           const int32_t end) const {
  const auto param = lepus::Dictionary::Create();
  param->SetValue("selectionStart", start);
  param->SetValue("selectionEnd", end);
  // param->SetValue("direction", start <= end ? "forward" : "backward");
  CustomEvent event{Sign(), "selection", "detail", lepus_value(param)};
  context_->SendEvent(event);
}

void UIBaseInput::SendConfirmEvent() const {
  const std::string& value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());
  const auto param = lepus::Dictionary::Create();
  param->SetValue("value", value);
  CustomEvent event{Sign(), "confirm", "detail", lepus_value(param)};
  context_->SendEvent(event);
}

void UIBaseInput::SendFocusEvent() const {
  const std::string& value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());
  const auto param = lepus::Dictionary::Create();
  param->SetValue("value", value);
  CustomEvent event{Sign(), "focus", "detail", lepus_value(param)};
  context_->SendEvent(event);
}

void UIBaseInput::SendBlurEvent() const {
  const std::string& value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());
  const auto param = lepus::Dictionary::Create();
  param->SetValue("value", value);
  CustomEvent event{Sign(), "blur", "detail", lepus_value(param)};
  context_->SendEvent(event);
}

void UIBaseInput::SendKeyboardHeightChangedEvent(float height) const {
  const std::string& value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());
  const auto param = lepus::Dictionary::Create();
  param->SetValue("height", height);
  CustomEvent event{Sign(), "keyboardheightchange", "detail",
                    lepus_value(param)};
  context_->SendEvent(event);
}

std::unordered_map<std::string, UIBaseInput::UIMethod>
    UIBaseInput::input_base_ui_method_map_ = {
        {"focus", &UIBaseInput::Focus},
        {"blur", &UIBaseInput::Blur},
        {"setValue", &UIBaseInput::SetValue},
        {"getValue", &UIBaseInput::GetValue},
        {"setSelectionRange", &UIBaseInput::SetSelectionRange}};

void UIBaseInput::InvokeMethod(
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (auto it = input_base_ui_method_map_.find(method);
      it != input_base_ui_method_map_.end()) {
    (this->*it->second)(args, std::move(callback));
  } else {
    UIBase::InvokeMethod(method, args, std::move(callback));
  }
}

void UIBaseInput::Focus(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, GetEditingAttributeType(), 1);
  NodeManager::Instance().SetAttributeWithNumberValue(input_node_,
                                                      NODE_FOCUS_STATUS, 1);
  callback(LynxGetUIResult::SUCCESS, lepus::Value());
}

void UIBaseInput::Blur(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  context_->GetUIOwner()->KeyboardAvoidingInputDidBlur(this, false);
  NodeManager::Instance().SetAttributeWithNumberValue(
      input_node_, GetEditingAttributeType(), 0);
  NodeManager::Instance().SetAttributeWithNumberValue(input_node_,
                                                      NODE_FOCUS_STATUS, 0);
  callback(LynxGetUIResult::SUCCESS, lepus::Value());
}
void UIBaseInput::SetValue(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (args.IsTable()) {
    const auto params = args.Table();
    if (params->Contains("value")) {
      const auto& value = params->GetValue("value");
      if (value.IsString()) {
        // ArkUI delivers ON_CHANGE after layout for the final, filtered value.
        // A cursor-only update must not mark the next keystroke as setValue.
        const auto current = NodeManager::Instance().GetAttribute<std::string>(
            input_node_, GetTextAttributeType());
        const auto text = value.StdString();
        if (current != text) {
          SetSelectedBreak(-1);
          should_suppress_default_value_events_ = false;
          pending_input_source_ = InputSource::kProgrammatic;
          SetTextValue(text);
          // Apply the line limit after native filtering but before getValue
          // or another setValue can observe an intermediate value.
          if (max_lines_ > 0 &&
              text.find_first_of("\r\n") != std::string::npos) {
            auto filtered = NodeManager::Instance().GetAttribute<std::string>(
                input_node_, GetTextAttributeType());
            int32_t lines = max_lines_;
            const auto end = LineLimit(filtered, 0, filtered.size(), lines);
            if (end < filtered.size()) {
              filtered.resize(end);
              SetTextValue(filtered);
            }
          }
        }
        if (params->Contains("cursor")) {
          const auto& cursor = params->GetValue("cursor");
          if (!cursor.IsNumber()) {
            const auto ret = lepus::Dictionary::Create();
            ret->SetValue("err", "cursor must be a number");
            callback(LynxGetUIResult::PARAM_INVALID, lepus::Value(ret));
            return;
          }
          const double cursor_value = cursor.Number();
          if (!std::isfinite(cursor_value) ||
              std::trunc(cursor_value) != cursor_value ||
              cursor_value > std::numeric_limits<int32_t>::max()) {
            const auto ret = lepus::Dictionary::Create();
            ret->SetValue(
                "err",
                "cursor must be a finite integer no greater than INT32_MAX");
            callback(LynxGetUIResult::PARAM_INVALID, lepus::Value(ret));
            return;
          }
          if (cursor_value >= 0) {
            const int32_t selected_break = selected_break_;
            SetSelectedBreak(-1);
            if (pending_input_source_ == InputSource::kRestoreSelection) {
              pending_input_source_ = InputSource::kSilent;
            }
            const auto cursor_index = static_cast<int32_t>(cursor_value);
            ArkUI_NumberValue caret[] = {{.i32 = cursor_index}};
            ArkUI_AttributeItem item = {.value = caret, .size = 1};
            const bool success = NodeManager::Instance().SetAttribute(
                input_node_, GetCaretAttributeType(), &item);
            if (!success) {
              const auto ret = lepus::Dictionary::Create();
              ret->SetValue("err", "failed to set caret position");
              callback(LynxGetUIResult::OPERATION_ERROR, lepus::Value(ret));
              return;
            }
            if (selected_break >= 0) {
              const auto* selection = NodeManager::Instance().GetAttribute(
                  input_node_, GetSelectionAttributeType());
              if (selection && selection->size >= 2 &&
                  selection->value[0].i32 == selected_break + 1) {
                SendSelectionChangeEvent(selected_break + 1,
                                         selected_break + 1);
              }
            }
          }
        }
        callback(LynxGetUIResult::SUCCESS, lepus::Value());
        return;
      }
    }
  }
  const auto ret = lepus::Dictionary::Create();
  ret->SetValue("err", "value is not assigned");
  callback(LynxGetUIResult::PARAM_INVALID, lepus::Value(ret));
}

void UIBaseInput::SetTextValue(const std::string& value) {
  ArkUI_AttributeItem item = {.string = value.c_str()};
  NodeManager::Instance().SetAttribute(input_node_, GetTextAttributeType(),
                                       &item);
}

bool UIBaseInput::ShouldSuppressDefaultValueEvent() const {
  return should_suppress_default_value_events_;
}

void UIBaseInput::ScheduleClearDefaultValueEventSuppression() {
  if (!context_ || !context_->GetUITaskRunner()) {
    should_suppress_default_value_events_ = false;
    return;
  }
  context_->PostTaskOnUIThread([weak_self = weak_from_this()] {
    auto self = weak_self.lock();
    if (!self) {
      return;
    }
    auto input = std::static_pointer_cast<UIBaseInput>(self);
    input->should_suppress_default_value_events_ = false;
  });
}

void UIBaseInput::GetValue(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  const std::string value = NodeManager::Instance().GetAttribute<std::string>(
      input_node_, GetTextAttributeType());
  const auto ret = lepus::Dictionary::Create();
  ret->SetValue("value", std::move(value));
  bool focused = NodeManager::Instance().GetAttribute<int>(
                     input_node_, NODE_FOCUS_STATUS) == 1;

  auto cursor = NodeManager::Instance().GetAttribute(
      input_node_, GetSelectionAttributeType());

  auto selectionStart = focused ? cursor->value[0].i32 : -1;
  auto selectionEnd = focused ? cursor->value[1].i32 : -1;

  if (selected_break_ >= 0 && selectionStart == selectionEnd &&
      selectionEnd == selected_break_ + 1) {
    selectionStart = selected_break_;
  }
  ret->SetValue("selectionStart", selectionStart);
  ret->SetValue("selectionEnd", selectionEnd);
  ret->SetValue("isComposing", false);

  callback(LynxGetUIResult::SUCCESS, lepus::Value(ret));
}

void UIBaseInput::SetSelectionRange(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (args.IsTable()) {
    const auto params = args.Table();
    const auto& start = params->GetValue("selectionStart");
    const auto& end = params->GetValue("selectionEnd");
    if (start.IsNumber() && end.IsNumber()) {
      const int32_t old_break = selected_break_;
      SetSelectedBreak(-1);
      if (pending_input_source_ == InputSource::kRestoreSelection) {
        pending_input_source_ = InputSource::kSilent;
      }
      const auto first = static_cast<int32_t>(start.Number());
      const auto last = static_cast<int32_t>(end.Number());
      const auto* previous = NodeManager::Instance().GetAttribute(
          input_node_, GetSelectionAttributeType());
      const bool same_caret = previous && previous->size >= 2 &&
                              previous->value[0].i32 == last &&
                              previous->value[1].i32 == last;
      NodeManager::Instance().SetAttributeWithNumberValue(
          input_node_, GetSelectionAttributeType(), first, last);

      // ArkUI collapses a newline-only selection when its two handles
      // coincide. Anchor the native caret after the break for backspace,
      // and keep the requested range until the next edit or caret move.
      if (GetSelectionAttributeType() == NODE_TEXT_AREA_TEXT_SELECTION &&
          first >= 0 && last > first && last - first == 1) {
        const auto* selection = NodeManager::Instance().GetAttribute(
            input_node_, GetSelectionAttributeType());
        if (selection && selection->size >= 2 &&
            selection->value[0].i32 == first &&
            selection->value[1].i32 == first) {
          const auto text = base::U8StringToU16(
              NodeManager::Instance().GetAttribute<std::string>(
                  input_node_, GetTextAttributeType()));
          if (static_cast<size_t>(first) < text.size() &&
              text[first] == u'\n') {
            SetSelectedBreak(first);
            NodeManager::Instance().SetAttributeWithNumberValue(
                input_node_, GetCaretAttributeType(), last);
          }
        }
      }

      // ArkUI cannot report a change when both logical selections share a
      // caret.
      if (same_caret && old_break != selected_break_ &&
          (first == last || selected_break_ >= 0)) {
        SendSelectionChangeEvent(first, last);
      }
      callback(LynxGetUIResult::SUCCESS, lepus::Value());
      return;
    }
  }
  const auto ret = lepus::Dictionary::Create();
  ret->SetValue("err", "selection is not assigned");
  callback(LynxGetUIResult::PARAM_INVALID, lepus::Value(ret));
}

void UIBaseInput::OnKeyboardWillShow(float height) {
  bool focused = NodeManager::Instance().GetAttribute<int>(
                     input_node_, NODE_FOCUS_STATUS) == 1;
  if (focused) {
    context_->GetUIOwner()->KeyboardWillShowForOwner(
        this, height, avoid_keyboard_in_lynx_view_,
        avoid_keyboard_spacing_in_lynx_view_);
    SendKeyboardHeightChangedEvent(height);
  }
}

void UIBaseInput::OnKeyboardWillHide() {
  if (context_->GetUIOwner()->KeyboardWillHideForOwner(this)) {
    SendKeyboardHeightChangedEvent(0);
  }
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

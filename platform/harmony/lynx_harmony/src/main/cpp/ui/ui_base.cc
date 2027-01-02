// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore positionchange

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"

#include <arkui/native_node.h>
#include <deviceinfo.h>
#include <native_drawing/drawing_canvas.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>

#include "base/include/cast_util.h"
#include "base/include/float_comparison.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/log/logging.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/base_value.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/events/events.h"
#include "core/renderer/events/gesture.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/ui_wrapper/common/harmony/prop_bundle_harmony.h"
#include "core/renderer/ui_wrapper/painting/harmony/path_harmony.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "core/runtime/lepus/lepus_date.h"
#include "gfx/public/display_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/animation/animation_info.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/animation/keyframe_animator.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/animation/keyframe_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/custom_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_dispatcher.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/touch_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/gesture/arena/gesture_arena_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/gesture/handler/base_gesture_handler.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/renderer/lynx_renderer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/foreground_filter.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_frame.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_ui_helper.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_ui_screenshot_helper.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/svg_path_utils.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/transform.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/ui_sticky_scroller.h"

namespace lynx {
namespace tasm {
namespace harmony {

bool UIBase::SetCrossLanguageAttributeAccess(ArkUI_NodeHandle node,
                                             bool enabled) {
  auto* api = base::harmony::GetHarmonyCompatFunctionsHandler();
  if (!api) {
    return false;
  }
  auto* option = api->oh_create_cross_language_option_func();
  if (!option) {
    return false;
  }
  api->oh_set_cross_language_option_set_attribute_setting_status_func(option,
                                                                      enabled);
  const auto result =
      api->oh_set_node_utils_set_cross_language_option_func(node, option);
  api->oh_destroy_cross_language_option_func(option);
  return result == 0;
}

constexpr uint32_t kFlagFrameChanged = 1;
constexpr uint32_t kFlagFrameSizeChanged = 1 << 1;
constexpr uint32_t kFlagTransformChanged = 1 << 2;
constexpr uint32_t kFlagRadiusChanged = 1 << 3;
constexpr uint32_t kFlagOverflowChanged = 1 << 4;
constexpr uint32_t kFlagBackgroundChanged = 1 << 5;
constexpr uint32_t kFlagTransformOriginChanged = 1 << 6;
constexpr uint32_t kFlagClipPathChanged = 1 << 7;
constexpr uint32_t kFlagIdChanged = 1 << 8;
constexpr uint32_t kFlagAccessibilityLabel = 1 << 9;
constexpr uint32_t kFlagAccessibilityTraits = 1 << 10;
constexpr uint32_t kFlagAccessibilityMode = 1 << 11;
constexpr uint32_t kFlagAccessibilityExclusive = 1 << 12;
constexpr uint32_t kFlagBackgroundColor = 1 << 13;
constexpr uint32_t kFlagMaskChanged = 1 << 14;
constexpr uint32_t kFlagRenderGroup = 1 << 15;
constexpr uint32_t kFlagOffsetChanged = 1 << 16;
constexpr uint32_t kFlagAccessibilityDescription = 1 << 17;
constexpr uint32_t kFlagPlatformAccessibilityId = 1 << 18;

constexpr uint32_t kFlagAccessibilityClick = 1 << 19;

// std::sqrt(5.0) is not constexpr in C++17, so we use an approximation
// to allow this value to be used in compile-time constants.
// This value (~2.236068) is accurate enough for current use cases.
static constexpr float kCameraDistanceNormalizationMultiplier = 2.236068;
static constexpr int kDrawBehindVersion = 20;
static constexpr float kOffsetRotateAutoWithAngleBase = -1000000.0f;
static constexpr float kOffsetRotateAutoWithAngleRange = 360.0f;

namespace {
constexpr int kTransform3DMinApiVersion = 26;
constexpr int kTransform3DMinPatchVersion = 1;

bool SupportsTransform3D() {
  const int api_version = OH_GetSdkApiVersion();
  if (api_version != kTransform3DMinApiVersion) {
    return api_version > kTransform3DMinApiVersion;
  }
  if (base::harmony::GetSdkMinorApiVersion() > 0) {
    return true;
  }
  return base::harmony::GetSdkPatchApiVersion() >= kTransform3DMinPatchVersion;
}

ArkUI_NodeAttributeType GetTransformAttribute() {
  static const auto attribute = [] {
    // NODE_TRANSFORM_3D has ABI value 128 starting with API 26.0.1.
    constexpr auto kTransform3D = static_cast<ArkUI_NodeAttributeType>(128);
    return SupportsTransform3D() ? kTransform3D : NODE_TRANSFORM;
  }();
  return attribute;
}

bool IsFragmentLayerDecorationProperty(const std::string& name) {
  return name == "box-shadow" || name.rfind("background-", 0) == 0 ||
         name.rfind("border-", 0) == 0;
}

bool IsEncodedAutoOffsetRotate(float rotate) {
  return rotate <= kOffsetRotateAutoWithAngleBase &&
         rotate >
             kOffsetRotateAutoWithAngleBase - kOffsetRotateAutoWithAngleRange;
}

float DecodeAutoOffsetRotateAngle(float rotate) {
  return IsEncodedAutoOffsetRotate(rotate)
             ? kOffsetRotateAutoWithAngleBase - rotate
             : 0.f;
}

bool NeedsAccessibilityClickWorkaround(ArkUI_NodeType node_type) {
  // Starting with HarmonyOS 7, a screen reader double-tap can generate touch
  // events that follow the normal Lynx hit testing and tap dispatch path.
  constexpr int kHarmonyOS7ApiVersion = 26;
  static const bool kNeeded = OH_GetSdkApiVersion() < kHarmonyOS7ApiVersion;
  // Moving accessibility focus to a draw node would hide the native scroll
  // node's forward and backward scroll actions from screen readers.
  // TODO: Set the scroll container's accessibility mode, label, description,
  // and role on Node(). Register the CLICK action there when the container
  // has its own tap or click handler. Keep these attributes and actions on
  // Node() even when styles such as box-shadow create a draw node, so screen
  // reader users can double-tap to activate the container and scroll forward
  // or backward without moving focus.
  return kNeeded && node_type != ARKUI_NODE_SCROLL;
}
}  // namespace

std::unordered_map<std::string, UIBase::PropSetter> UIBase::prop_setters_ = {
    {"idSelector", &UIBase::SetIdSelector},
    {"react-ref", &UIBase::SetReactRef},
    {"lynx-test-tag", &UIBase::SetTestTag},
    {"background-color", &UIBase::SetBackgroundColor},
    {"transform", &UIBase::SetTransform},
    {"transform-origin", &UIBase::SetTransformOrigin},
    {"border-top-left-radius", &UIBase::SetBorderTopLeftRadius},
    {"border-top-right-radius", &UIBase::SetBorderTopRightRadius},
    {"border-bottom-right-radius", &UIBase::SetBorderBottomRightRadius},
    {"border-bottom-left-radius", &UIBase::SetBorderBottomLeftRadius},
    {"border-radius", &UIBase::SetBorderRadius},
    {"overflow-x", &UIBase::SetOverflowX},
    {"overflow-y", &UIBase::SetOverflowY},
    {"overflow", &UIBase::SetOverflow},
    {"opacity", &UIBase::SetOpacity},
    {"overlap", &UIBase::SetOverlap},
    {"harmony-use-foreground-filter", &UIBase::SetUseForegroundFilter},
    {"visibility", &UIBase::SetVisibility},
    {"image-rendering", &UIBase::SetImageRendering},
    {"border-width", &UIBase::SetBorderWidth},
    {"border-left-width", &UIBase::SetBorderLeftWidth},
    {"border-right-width", &UIBase::SetBorderRightWidth},
    {"border-top-width", &UIBase::SetBorderTopWidth},
    {"border-bottom-width", &UIBase::SetBorderBottomWidth},
    {"border-style", &UIBase::SetBorderStyle},
    {"border-left-style", &UIBase::SetBorderLeftStyle},
    {"border-top-style", &UIBase::SetBorderTopStyle},
    {"border-bottom-style", &UIBase::SetBorderBottomStyle},
    {"border-right-style", &UIBase::SetBorderRightStyle},
    {"border-color", &UIBase::SetBorderColor},
    {"border-top-color", &UIBase::SetBorderTopColor},
    {"border-right-color", &UIBase::SetBorderRightColor},
    {"border-bottom-color", &UIBase::SetBorderBottomColor},
    {"border-left-color", &UIBase::SetBorderLeftColor},
    {"background-clip", &UIBase::SetBackgroundClip},
    {"background-repeat", &UIBase::SetBackgroundRepeat},
    {"background-origin", &UIBase::SetBackgroundOrigin},
    {"background-size", &UIBase::SetBackgroundSize},
    {"background-image", &UIBase::SetBackgroundImage},
    {"background-position", &UIBase::SetBackgroundPosition},
    {"mask-position", &UIBase::SetMaskPosition},
    {"mask-size", &UIBase::SetMaskSize},
    {"mask-origin", &UIBase::SetMaskOrigin},
    {"mask-repeat", &UIBase::SetMaskRepeat},
    {"mask-clip", &UIBase::SetMaskClip},
    {"mask-image", &UIBase::SetMaskImage},
    {"box-shadow", &UIBase::SetBoxShadow},
    {"pointer-events", &UIBase::SetPointerEvents},
    {"user-interaction-enabled", &UIBase::SetUserInteractionEnabled},
    {"native-interaction-enabled", &UIBase::SetNativeInteractionEnabled},
    {"hit-slop", &UIBase::SetHitSlop},
    {"ignore-focus", &UIBase::SetIgnoreFocus},
    {"event-through", &UIBase::SetEventThrough},
    {"event-through-active-regions", &UIBase::SetEventThroughActiveRegions},
    {"block-native-event", &UIBase::SetBlockNativeEvent},
    {"block-native-event-areas", &UIBase::SetBlockNativeEventAreas},
    {"consume-slide-event", &UIBase::SetConsumeSlideEvent},
    {"enable-touch-pseudo-propagation",
     &UIBase::SetEnableTouchPseudoPropagation},
    {"filter", &UIBase::SetFilter},
    {"exposure-id", &UIBase::SetExposureID},
    {"exposure-scene", &UIBase::SetExposureScene},
    {"exposure-screen-margin-left", &UIBase::SetExposureScreenMarginLeft},
    {"exposure-screen-margin-right", &UIBase::SetExposureScreenMarginRight},
    {"exposure-screen-margin-top", &UIBase::SetExposureScreenMarginTop},
    {"exposure-screen-margin-bottom", &UIBase::SetExposureScreenMarginBottom},
    {"exposure-ui-margin-left", &UIBase::SetExposureUIMarginLeft},
    {"exposure-ui-margin-right", &UIBase::SetExposureUIMarginRight},
    {"exposure-ui-margin-top", &UIBase::SetExposureUIMarginTop},
    {"exposure-ui-margin-bottom", &UIBase::SetExposureUIMarginBottom},
    {"exposure-area", &UIBase::SetExposureArea},
    {"enable-exposure-ui-clip", &UIBase::SetEnableExposureUIClip},
    {"dataset", &UIBase::SetDataset},
    {"clip-path", &UIBase::SetClipPath},
    {"offset-path", &UIBase::SetOffsetPath},
    {"offset-distance", &UIBase::SetOffsetDistance},
    {"offset-rotate", &UIBase::SetOffsetRotate},
    {"perspective", &UIBase::SetPerspective},
    {"block-list-event", &UIBase::SetBlockListEvent},
    {"skip-redirection", &UIBase::SetSkipRedirection},
    {"accessibility-element", &UIBase::SetAccessibilityElement},
    {"accessibility-label", &UIBase::SetAccessibilityLabel},
    {"accessibility-description", &UIBase::SetAccessibilityDescription},
    {"accessibility-traits", &UIBase::SetAccessibilityTraits},
    {"accessibility-elements-hidden", &UIBase::SetAccessibilityElementsHidden},
    {"accessibility-exclusive-focus", &UIBase::SetAccessibilityExclusiveFocus},
    {"a11y-id", &UIBase::SetAccessibilityId},
    {"accessibility-id", &UIBase::SetPlatformAccessibilityId},
    {"enable-cross-language-option", &UIBase::SetCrossLanguageOption}};

std::unordered_map<std::string, UIBase::UIMethod> UIBase::ui_method_map_ = {
    {"boundingClientRect", &UIBase::GetBoundingClientRect},
    {"scrollIntoView", &UIBase::ScrollIntoView},
    {"takeScreenshot", &UIBase::TakeScreenshot},
};

UIBase::UIBase(LynxContext* context, ArkUI_NodeType type, int sign,
               const std::string& tag, bool has_customized_layout)
    : UIBase(context, type, sign, tag, has_customized_layout, false) {}

UIBase::UIBase(LynxContext* context, ArkUI_NodeType type, int sign,
               const std::string& tag, bool has_customized_layout,
               bool observe_invalidation)
    : context_(context),
      node_type_(type),
      sign_(sign),
      tag_(tag),
      has_customized_layout_(has_customized_layout),
      observe_invalidation_(observe_invalidation) {
  if (type != ARKUI_NODE_UNDEFINED) {
    ArkUI_NodeHandle node = NodeManager::Instance().CreateNode(type);
    InitNode(node);
  }
}

int64_t UIBase::GetMemoryUsageBytes() const {
  return AddMemoryUsageBytes(static_cast<int64_t>(sizeof(UIBase)),
                             GetBackgroundImageMemoryUsageBytes());
}

int64_t UIBase::AddMemoryUsageBytes(int64_t current_size, int64_t extra_size) {
  return extra_size > std::numeric_limits<int64_t>::max() - current_size
             ? std::numeric_limits<int64_t>::max()
             : current_size + extra_size;
}

int64_t UIBase::GetBackgroundImageMemoryUsageBytes() const {
  return background_drawable_ ? background_drawable_->GetMemoryUsageBytes() : 0;
}

int64_t UIBase::EstimateRasterMemoryUsageBytes(float width, float height) {
  // RGBA8888 stores four 8-bit channels for each pixel.
  static constexpr int64_t kRgba8888BytesPerPixel = 4;
  if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.f ||
      height <= 0.f) {
    return 0;
  }
  const double bytes =
      static_cast<double>(width) * height * kRgba8888BytesPerPixel;
  const double max_bytes =
      static_cast<double>(std::numeric_limits<int64_t>::max() - sizeof(UIBase));
  return bytes < max_bytes
             ? static_cast<int64_t>(bytes)
             : std::numeric_limits<int64_t>::max() - sizeof(UIBase);
}

void UIBase::InitNode(ArkUI_NodeHandle node) {
  if (node_) {
    return;
  }
  node_ = node;

  if (CanDrawBehind()) {
    NodeManager::Instance().AddNodeCustomEventReceiver(
        Node(), UIBase::CustomEventReceiver);
    NodeManager::Instance().RegisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_DRAW_BEHIND, this);
  } else if (node_type_ == ARKUI_NODE_CUSTOM) {
    NodeManager::Instance().AddNodeCustomEventReceiver(
        Node(), UIBase::CustomEventReceiver);
    NodeManager::Instance().RegisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_DRAW, this);
  }
  OH_ArkUI_NodeUtils_AddCustomProperty(Node(), "tag", tag_.c_str());
  NodeManager::Instance().AddNodeEventReceiver(Node(), UIBase::EventReceiver);
}

void UIBase::ConsumeGesture(int gesture_id, const lepus::Value& params) {
  if (!IsEnableNewGesture()) {
    return;
  }
  auto manager = GetGestureArenaManager();
  if (manager &&
      !manager->CanControlGesture(GestureArenaMemberId(), gesture_id)) {
    return;
  }
  bool inner = params.GetProperty("inner").Bool();
  bool consume = params.GetProperty("consume").Bool();
  if (inner) {
    consume_gesture_ = consume;
  } else {
    gesture_status_ =
        consume ? LynxInterceptGestureStatus::LynxInterceptGestureStateTrue
                : LynxInterceptGestureStatus::LynxInterceptGestureStateFalse;
  }
}

UIBase::~UIBase() {
  renderer_.reset();
  DetachFromNodeContent();
  // Reset animations before ArkUI node teardown. Animator cancellation may
  // synchronously invoke callbacks that update the node.
  keyframe_manager_.reset();
  if (!node_) {
    return;
  }
  Destroy();
  NodeManager::Instance().DisposeNode(node_);
}

bool UIBase::CanDrawBehind() {
  static bool can_draw_behind =
      OH_GetSdkApiVersion() >= kDrawBehindVersion &&
      LynxEnv::GetInstance().EnableHarmonyDrawBehind();
  return can_draw_behind;
}

void UIBase::SetAnimation(const lepus::Value& value) {
  if (!keyframe_manager_) {
    keyframe_manager_ = std::make_unique<KeyframeManager>(this);
  }
  int size = value.Array()->size();
  std::vector<AnimationInfo> animations;
  for (int i = 0; i < size; ++i) {
    animations.emplace_back(
        AnimationInfo::ToAnimationInfo(value.Array()->get(i)));
  }
  keyframe_manager_->SetAnimations(std::move(animations));
}

const lepus::Value& UIBase::GetKeyframes(const std::string& name) {
  return context_->GetKeyframes(name);
}

void UIBase::EventReceiver(ArkUI_NodeEvent* event) {
  if (OH_ArkUI_NodeEvent_GetTargetId(event) != LYNX_EVENT_ID) {
    return;
  }
  auto* ui = reinterpret_cast<UIBase*>(OH_ArkUI_NodeEvent_GetUserData(event));
  if (!ui) {
    return;
  }
  if (ui->HandleAccessibilityAction(event)) {
    return;
  }
  ui->OnNodeEvent(event);
}

void UIBase::CustomEventReceiver(ArkUI_NodeCustomEvent* event) {
  if (OH_ArkUI_NodeCustomEvent_GetEventTargetId(event) != LYNX_EVENT_ID) {
    return;
  }
  UIBase* ui =
      reinterpret_cast<UIBase*>(OH_ArkUI_NodeCustomEvent_GetUserData(event));
  if (!ui) {
    return;
  }
  ArkUI_NodeCustomEventType type = OH_ArkUI_NodeCustomEvent_GetEventType(event);
  if (type == ARKUI_NODE_CUSTOM_EVENT_ON_DRAW ||
      type == ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW) {
    const auto source_node = OH_ArkUI_NodeCustomEvent_GetNodeHandle(event);
    const auto* filter = ui->foreground_filter_.get();
    // The inner paint node takes over drawing so the filter covers the output.
    if (filter && source_node == ui->draw_node_) {
      return;
    }
    // Draw callbacks expect the outer draw node handle even on the paint
    // canvas.
    const auto callback_node =
        filter && source_node == filter->Paint() ? ui->draw_node_ : source_node;
    ArkUI_DrawContext* context =
        OH_ArkUI_NodeCustomEvent_GetDrawContextInDraw(event);
    auto* canvas = reinterpret_cast<OH_Drawing_Canvas*>(
        OH_ArkUI_DrawContext_GetCanvas(context));
    if (type == ARKUI_NODE_CUSTOM_EVENT_ON_DRAW) {
      ui->OnDraw(canvas, callback_node);
    } else {
      ui->OnOverlayDraw(canvas, callback_node);
    }
  } else if (type == ARKUI_NODE_CUSTOM_EVENT_ON_MEASURE) {
    auto layout_constraint =
        OH_ArkUI_NodeCustomEvent_GetLayoutConstraintInMeasure(event);
    ui->OnMeasure(layout_constraint);
  } else if (type == ARKUI_NODE_CUSTOM_EVENT_ON_LAYOUT) {
    ui->OnLayout();
  } else if (type == ARKUI_NODE_CUSTOM_EVENT_ON_DRAW_BEHIND) {
    auto event_node = OH_ArkUI_NodeCustomEvent_GetNodeHandle(event);
    ArkUI_DrawContext* context =
        OH_ArkUI_NodeCustomEvent_GetDrawContextInDraw(event);
    ui->OnDrawBehind(reinterpret_cast<OH_Drawing_Canvas*>(
                         OH_ArkUI_DrawContext_GetCanvas(context)),
                     event_node);
  }
}

void UIBase::UpdateLayout(float left, float top, float width, float height,
                          const float* paddings, const float* margins,
                          const float* sticky, float max_height,
                          uint32_t node_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_UPDATE_LAYOUT);
  left_ = left;
  top_ = top;
  if (parent_ && parent_->IsList()) {
    if (auto* renderer = GetPlatformRenderer()) {
      renderer->UpdateLayoutPosition(left_, top_);
    }
  }
  padding_left_ = paddings[0];
  padding_top_ = paddings[1];
  padding_right_ = paddings[2];
  padding_bottom_ = paddings[3];
  margin_left_ = margins[0];
  margin_top_ = margins[1];
  margin_right_ = margins[2];
  margin_bottom_ = margins[3];
  if (width_ != width) {
    width_ = width;
    dirty_flags_ |= kFlagFrameSizeChanged;
  }
  if (height_ != height) {
    height_ = height;
    dirty_flags_ |= kFlagFrameSizeChanged;
  }
  dirty_flags_ |= kFlagFrameChanged;
  FrameDidChanged();
  RequestLayout();
  SendLayoutChangeEvent();
}

void UIBase::SendLayoutChangeEvent() {
  if (has_layout_change_event_) {
    SendPositionEvent("layoutchange", false);
  }
}

void UIBase::SendPositionChangeEvent() {
  SendPositionEvent("positionchange", true);
}

void UIBase::SendPositionEvent(const char* event_name,
                               bool require_window_position) {
  float result[4] = {0, 0, width_, height_};
  auto ret = lepus::Dictionary::Create();
  GetBoundingClientRect(result);
  ret->SetValue("id", id_selector_);
  ret->SetValue("left", result[0]);
  ret->SetValue("top", result[1]);
  ret->SetValue("right", result[2]);
  ret->SetValue("bottom", result[3]);
  ret->SetValue("width", result[2] - result[0]);
  ret->SetValue("height", result[3] - result[1]);
  auto* root = context_->Root();
  float root_window_offset[2] = {0.f, 0.f};
  const bool has_window_position = root != nullptr &&
                                   root->IsAttachedToViewTree() &&
                                   root->GetOffsetToWindow(root_window_offset);
  if (has_window_position) {
    const float window_x = result[0] + root_window_offset[0];
    const float window_y = result[1] + root_window_offset[1];
    if (require_window_position) {
      const std::array<float, 4> rect = {
          window_x, window_y, result[2] - result[0], result[3] - result[1]};
      if (last_position_change_rect_ == rect) {
        return;
      }
      last_position_change_rect_ = rect;
    }
    ret->SetValue("windowX", window_x);
    ret->SetValue("windowY", window_y);
  } else if (require_window_position) {
    return;
  }
  ret->SetValue("dataset", dataset_);
  // Only UIFrame needs extra layoutchange detail. Adding a virtual method to
  // UIBase would increase binary size; use a type check until more subclasses
  // share this need, at which point a virtual override is more appropriate.
  if (tag_ == UIFrame::kTag) {
    static_cast<UIFrame*>(this)->BuildLayoutChangeEventDetail(*ret);
  }
  CustomEvent event = {sign_, event_name, "detail",
                       lepus::Value(std::move(ret))};
  context_->SendEvent(event);
}

void UIBase::SetParent(UIBase* parent) { parent_ = parent; }

void UIBase::NotifyInvalidationObserver() {
  if (invalidation_observer_sign_ < 0 || !context_ || !context_->GetUIOwner()) {
    return;
  }
  context_->GetUIOwner()->NotifyInvalidationObserver(
      invalidation_observer_sign_);
}

void UIBase::AddChild(UIBase* child, int index) {
  if (index > static_cast<int>(children_.size())) {
    LOGE("UIBase::AddChild id: " << child->sign_ << ", parent: " << sign_
                                 << ", invalid index: " << index
                                 << ", children size: " << children_.size());
    index = -1;
  }
  if (index == -1) {
    children_.emplace_back(child);
  } else {
    children_.insert(children_.begin() + index, child);
  }
  child->SetParent(this);
  InsertNode(child, index);
  if (renderer_) {
    renderer_->UpdateRenderNodeOrder();
  }
}

void UIBase::RemoveChild(UIBase* child) {
  child->WillRemoveFromUIParent();
  child->SetParent(nullptr);
  RemoveNode(child);
  children_.erase(std::remove(children_.begin(), children_.end(), child),
                  children_.end());
  if (renderer_) {
    renderer_->UpdateRenderNodeOrder();
  }
}

void UIBase::InsertNode(UIBase* child, int index) {
  NodeManager::Instance().InsertNode(Node(), child->DrawNode(), index);
}

void UIBase::RemoveNode(UIBase* child) {
  auto node = child->DrawNode();
  auto parent = NodeManager::Instance().GetParent(node);
  if (parent) NodeManager::Instance().RemoveNode(parent, node);
}

void UIBase::FrameDidChanged() {
  NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_WIDTH,
                                                      width_);
  NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_HEIGHT,
                                                      height_);
  if (!parent_ || !parent_->HasCustomizedLayout()) {
    NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_POSITION,
                                                        left_, top_);
  }
  UpdateDrawNodeFrame();
  ApplyFragmentLayerOwnerClip();
  if (renderer_) renderer_->UpdateRenderNodeOrder();
}

void UIBase::DestroyForegroundFilter() {
  if (foreground_filter_) {
    foreground_filter_->Detach(draw_node_, Node());
    foreground_filter_.reset();
  }
}

void UIBase::Destroy() {
  DestroyForegroundFilter();
  DestroyDrawNode();
  if (CanDrawBehind()) {
    NodeManager::Instance().UnregisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_DRAW_BEHIND);
    NodeManager::Instance().RemoveNodeCustomEventReceiver(
        Node(), UIBase::CustomEventReceiver);
  } else if (node_type_ == ARKUI_NODE_CUSTOM) {
    NodeManager::Instance().UnregisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_DRAW);
    NodeManager::Instance().RemoveNodeCustomEventReceiver(
        Node(), UIBase::CustomEventReceiver);
  }
  NodeManager::Instance().UnregisterNodeCustomEvent(
      Node(), ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW);
  NodeManager::Instance().RemoveNodeEventReceiver(Node(),
                                                  UIBase::EventReceiver);
  DetachFromNodeContent();
  auto manager = GetGestureArenaManager();
  // remove arena member if destroy
  if (manager != nullptr) {
    if (manager->UsesUnifiedGestureHandler()) {
      manager->RemoveUnifiedMember(sign_);
    } else {
      manager->RemoveMember(weak_from_this());
    }
  }
}

void UIBase::SetGestureDetectors(const GestureMap& gesture_detectors) {
  gesture_detectors_.clear();
  for (const auto& gesture : gesture_detectors) {
    gesture_detectors_.emplace(gesture.first, gesture.second);
  }
  auto manager = GetGestureArenaManager();
  if (manager == nullptr) {
    return;
  }
  if (manager->UsesUnifiedGestureHandler()) {
    gesture_arena_member_id_ = manager->AddMember(weak_from_this());
    return;
  }
  if (manager->IsMemberExist(GestureArenaMemberId())) {
    // when update gesture handlers, need to reset it
    gesture_handlers_.clear();
  }
  if (gesture_handlers_.empty() && sign_ > 0) {
    gesture_handlers_ = BaseGestureHandler::ConvertToGestureHandler(
        sign_, context_, weak_from_this(), GetGestureDetectorMap());
  }
  if (manager != nullptr && !manager->IsMemberExist(gesture_arena_member_id_)) {
    gesture_arena_member_id_ = manager->AddMember(weak_from_this());
  }
}

std::shared_ptr<GestureArenaManager> UIBase::GetGestureArenaManager() {
  if (context_ == nullptr || context_->GetUIOwner() == nullptr) {
    return nullptr;
  }
  return context_->GetUIOwner()->GetGestureArenaManager();
}

void UIBase::SetGestureDetectorState(int gesture_id, int state) {
  if (!IsEnableNewGesture()) {
    return;
  }
  std::shared_ptr<GestureArenaManager> gesture_manager =
      GetGestureArenaManager();

  if (gesture_manager == nullptr) {
    return;
  }
  gesture_manager->SetGestureDetectorState(GestureArenaMemberId(), gesture_id,
                                           state);
}

const GestureHandlerMap& UIBase::GetGestureHandlers() {
  auto manager = GetGestureArenaManager();
  if (manager && manager->UsesUnifiedGestureHandler()) {
    static const GestureHandlerMap empty_map;
    return empty_map;
  }
  // Check if the new gesture feature is enabled
  if (!IsEnableNewGesture()) {
    static const GestureHandlerMap empty_map;
    return empty_map;
  }
  // Lazy initialization of gesture handlers
  if (gesture_handlers_.empty()) {
    gesture_handlers_ = BaseGestureHandler::ConvertToGestureHandler(
        sign_, context_, weak_from_this(), GetGestureDetectorMap());
  }
  // Return the initialized gesture handlers
  return gesture_handlers_;
}

void UIBase::UpdateProps(PropBundleHarmony* props) {
  for (const auto& [id, value] : props->GetProps()) {
    if (renderer_ && IsFragmentLayerDecorationProperty(id)) {
      continue;
    }
    OnPropUpdate(id, value);
  }
}

void UIBase::OnNodeRemoved() {
  if (context_ && context_->GetEnableNewSticky()) {
    RemoveSelfFromStickyScrollerIfNeeded();
    ResetStickyTranslate();
  }
}

void UIBase::UpdateSticky(const float* sticky) {
  if (context_ && context_->GetEnableNewSticky()) {
    UpdateNewSticky(sticky);
    return;
  }
  if (sticky) {
    sticky_info_ = StickyInfo{.left = sticky[0],
                              .top = sticky[1],
                              .right = sticky[2],
                              .bottom = sticky[3],
                              .translate_x = 0.f,
                              .translate_y = 0.f};
    if (parent_ && parent_->AsUIStickyScroller()) {
      parent_->AsUIStickyScroller()->EnableSticky();
    }
  }
}

void UIBase::UpdateNewSticky(const float* sticky) {
  if (!sticky) {
    // Current sticky item is not sticky anymore.
    RemoveSelfFromStickyScrollerIfNeeded();
    ResetStickyTranslate();
    sticky_info_.reset();
    return;
  }
  // If has no sticky scroller currently, still need to save sticky info.
  // stickyParent: scroller
  // info[0]: sticky left
  // info[1]: sticky top
  // info[2]: sticky right
  // info[3]: sticky bottom
  // info[4]: sticky item's direct parent's width
  // info[5]: sticky item's direct parent's height
  // info[6]: sticky item's relative left to scroller
  // info[7]: sticky item's relative top to scroller
  // info[8]: sticky item's parent relative left to scroller
  // info[9]: sticky item's parent relative top to scroller
  // Preserve the sticky translate already applied to NODE_TRANSLATE so
  // ApplyStickyTranslate() can replace it with the newly calculated value.
  float last_translate_x = sticky_info_ ? sticky_info_->translate_x : 0.f;
  float last_translate_y = sticky_info_ ? sticky_info_->translate_y : 0.f;
  sticky_info_ = StickyInfo{.left = sticky[0],
                            .top = sticky[1],
                            .right = sticky[2],
                            .bottom = sticky[3],
                            .translate_x = last_translate_x,
                            .translate_y = last_translate_y,
                            .parent_width = sticky[4],
                            .parent_height = sticky[5],
                            .relative_left = sticky[6],
                            .relative_top = sticky[7],
                            .parent_relative_left = sticky[8],
                            .parent_relative_top = sticky[9]};
  UIStickyScroller* ui_sticky_scroller = GetParentUIStickyScroller();
  if (ui_sticky_scroller) {
    BindUIStickyScrollerIfNeeded(ui_sticky_scroller);
    ui_sticky_scroller->RefreshStickyChildren();
  } else {
    // Has no valid sticky scroller, need to reset sticky translate.
    // But we no need to clear sticky info.
    RemoveSelfFromStickyScrollerIfNeeded();
    ResetStickyTranslate();
  }
}

UIStickyScroller* UIBase::GetParentUIStickyScroller() {
  UIBase* current = parent_;
  while (current) {
    if (current && current->AsUIStickyScroller()) {
      return current->AsUIStickyScroller();
    }
    current = current->Parent();
  }
  return nullptr;
}

void UIBase::BindUIStickyScrollerIfNeeded(
    UIStickyScroller* ui_sticky_scroller) {
  if (!ui_sticky_scroller) {
    return;
  }
  const int sticky_scroller_sign = ui_sticky_scroller->GetSignFromImplUI();
  if (sticky_scroller_sign_ != kInvalidStickySign &&
      sticky_scroller_sign_ != sticky_scroller_sign) {
    // If current sticky scroller is not stickyScroller, remove from current
    // sticky scroller.
    RemoveSelfFromStickyScrollerIfNeeded();
  }
  sticky_scroller_sign_ = sticky_scroller_sign;
  ui_sticky_scroller->AddStickyChildSign(Sign());
}

void UIBase::RemoveSelfFromStickyScrollerIfNeeded() {
  if (sticky_scroller_sign_ == kInvalidStickySign) {
    return;
  }
  UIBase* ui_sticky_scroller =
      context_ ? context_->FindUIBySign(sticky_scroller_sign_) : nullptr;
  if (ui_sticky_scroller && ui_sticky_scroller->AsUIStickyScroller()) {
    ui_sticky_scroller->AsUIStickyScroller()->RemoveStickyChildSign(Sign());
  }
  sticky_scroller_sign_ = kInvalidStickySign;
}

void UIBase::CalculateStickyTranslateWithOffset(float offset, bool is_vertical,
                                                float scroller_size,
                                                float max_offset) {
  if (!sticky_info_) {
    return;
  }
  float leading_inset = 0.f;   // sticky left or top
  float trailing_inset = 0.f;  // sticky right or bottom
  float relative_position =
      0.f;  // sticky item position in scroller content coordinates.
  float parent_relative_position =
      0.f;  // direct parent's position in scroller content coordinates.
  float item_size = 0.f;    // sticky item's size on the scrolling axis.
  float parent_size = 0.f;  // direct parent's size on the scrolling axis.
  if (is_vertical) {
    leading_inset = sticky_info_->top;
    trailing_inset = sticky_info_->bottom;
    parent_size = sticky_info_->parent_height;
    relative_position = sticky_info_->relative_top;
    item_size = height_;
    // If sticky item's parent is scroll-view, parentRelativePosition should be
    // 0.
    parent_relative_position = sticky_info_->parent_relative_top;
  } else {
    leading_inset = sticky_info_->left;
    trailing_inset = sticky_info_->right;
    parent_size = sticky_info_->parent_width;
    relative_position = sticky_info_->relative_left;
    item_size = width_;
    // If sticky item's parent is scroll-view, parentRelativePosition should be
    // 0.
    parent_relative_position = sticky_info_->parent_relative_left;
  }
  bool is_direct_child = parent_size < 0.f;

  // 1. calculate sticky range.
  StickyRange leading_range;
  StickyRange trailing_range;
  // When item scrolling into the distance which <= sticky top, the item should
  // be into sticky top status. relativePosition - offset <= leadingInset
  leading_range.start = relative_position - leading_inset;
  // When item scrolling into the distance <= sticky bottom, the item should be
  // into sticky bottom status. offset + scrollerSize - trailingInset <=
  // relativeBottom
  float relative_bottom = relative_position + item_size;
  trailing_range.end = relative_bottom + trailing_inset - scroller_size;
  leading_range.valid = leading_range.start < max_offset;
  trailing_range.valid = trailing_range.end > 0.f;
  if (!leading_range.valid && !trailing_range.valid) {
    // If neither the leading range nor the trailing range is valid, keep the
    // original position.
    sticky_info_->new_translate_x = 0.f;
    sticky_info_->new_translate_y = 0.f;
    return;
  }

  leading_range.end = max_offset;
  if (leading_range.valid && !is_direct_child) {
    // In the grandchild case, the leading range end is also constrained by the
    // direct parent's end edge. leadingInset + itemSize <= parentRelativeBottom
    // - offset
    float parent_relative_bottom = parent_relative_position + parent_size;
    leading_range.end = std::min(
        parent_relative_bottom - leading_inset - item_size, max_offset);
    leading_range.valid = leading_range.end > leading_range.start;
  }
  trailing_range.start = 0.f;
  if (trailing_range.valid && !is_direct_child) {
    // In the grandchild case, the trailing range start is also constrained by
    // the direct parent's start edge. scrollerSize - trailingInset - itemSize
    // >= parentRelativePosition - offset
    trailing_range.start = std::max(
        parent_relative_position + item_size + trailing_inset - scroller_size,
        0.f);
    trailing_range.valid = trailing_range.start < trailing_range.end;
  }

  // 2. Handle conflict with leadingRange and trailingRange.
  // When both sticky top and sticky bottom are set, there are three ranges:
  // trailing sticky range: [trailingRange.start, trailingRange.end]
  // normal scrolling range: [trailingRange.end, leadingRange.start]
  // leading sticky range: [leadingRange.start, leadingRange.end]
  if (leading_range.valid && trailing_range.valid) {
    // If there is no normal scrolling range, let the leading range win.
    trailing_range.end = std::min(trailing_range.end, leading_range.start);
  }

  // 3. calculate translate according to leadingRange and trailingRange.
  float translation = 0.f;
  if (trailing_range.valid && offset < trailing_range.end) {
    // if offset < trailingRange.start, use trailingRange.start to calculate
    // translate.
    translation = std::max(offset, trailing_range.start) - trailing_range.end;
  } else if (leading_range.valid && offset > leading_range.start) {
    // If offset exceeds the leading range end, clamp the maximum translation
    // with leadingRange.end.
    translation = std::min(offset, leading_range.end) - leading_range.start;
  }
  if (is_vertical) {
    sticky_info_->new_translate_y = translation;
    sticky_info_->new_translate_x = 0.f;
  } else {
    sticky_info_->new_translate_x = translation;
    sticky_info_->new_translate_y = 0.f;
  }
}

void UIBase::ApplyStickyTranslate() {
  if (!DrawNode() || !sticky_info_) {
    return;
  }
  // Keep sticky translate as an extra post translate on top of the node's
  // current translate, instead of overwriting the node's own translate.
  float current_translate[3] = {0.f, 0.f, 0.f};
  NodeManager::Instance().GetTranslateValues(DrawNode(), &current_translate[0],
                                             &current_translate[1],
                                             &current_translate[2]);
  const float sticky_translate_x = current_translate[0] -
                                   sticky_info_->translate_x +
                                   sticky_info_->new_translate_x;
  const float sticky_translate_y = current_translate[1] -
                                   sticky_info_->translate_y +
                                   sticky_info_->new_translate_y;
  NodeManager::Instance().SetAttributeWithNumberValue(
      DrawNode(), NODE_TRANSLATE, sticky_translate_x, sticky_translate_y,
      current_translate[2]);
  sticky_info_->translate_x = sticky_info_->new_translate_x;
  sticky_info_->translate_y = sticky_info_->new_translate_y;
  sticky_info_->new_translate_x = 0.f;
  sticky_info_->new_translate_y = 0.f;
}

void UIBase::ResetStickyTranslate() {
  if (!sticky_info_) {
    return;
  }
  if (!DrawNode()) {
    sticky_info_->new_translate_x = 0.f;
    sticky_info_->new_translate_y = 0.f;
    sticky_info_->translate_x = 0.f;
    sticky_info_->translate_y = 0.f;
    return;
  }
  float current_translate[3] = {0.f, 0.f, 0.f};
  NodeManager::Instance().GetTranslateValues(DrawNode(), &current_translate[0],
                                             &current_translate[1],
                                             &current_translate[2]);
  NodeManager::Instance().SetAttributeWithNumberValue(
      DrawNode(), NODE_TRANSLATE,
      current_translate[0] - sticky_info_->translate_x,
      current_translate[1] - sticky_info_->translate_y, current_translate[2]);
  sticky_info_->new_translate_x = 0.f;
  sticky_info_->new_translate_y = 0.f;
  sticky_info_->translate_x = 0.f;
  sticky_info_->translate_y = 0.f;
}

bool UIBase::CheckStickyOnParentScroll(float scroll_left, float scroll_top) {
  if (!sticky_info_) {
    return false;
  }
  float sticky_left = sticky_info_->left;
  float sticky_top = sticky_info_->top;
  float sticky_right = sticky_info_->right;
  float sticky_bottom = sticky_info_->bottom;
  float current_left = left_ - scroll_left;
  float current_top = top_ - scroll_top;
  if (base::FloatsLarger(sticky_left, current_left)) {
    // modify x
    sticky_info_->translate_x = sticky_left - current_left;
  } else {
    if (parent_ == nullptr) {
      return false;
    }
    float parent_width = parent_->width_;
    float cur_r = current_left + width_;
    if (base::FloatsLarger(cur_r + sticky_right, parent_width)) {
      sticky_info_->translate_x = std::max(parent_width - cur_r - sticky_right,
                                           sticky_left - current_left);
    } else {
      sticky_info_->translate_x = 0;
    }
  }
  if (base::FloatsLarger(sticky_top, current_top)) {
    // modify y
    sticky_info_->translate_y = sticky_top - current_top;
  } else {
    if (parent_ == nullptr) {
      return false;
    }
    float parent_height = parent_->height_;
    float current_bottom = current_top + height_;
    if (base::FloatsLarger(current_bottom + sticky_bottom, parent_height)) {
      sticky_info_->translate_y =
          std::max(parent_height - current_bottom - sticky_bottom,
                   sticky_top - current_top);
    } else {
      sticky_info_->translate_y = 0;
    }
  }
  return true;
}

void UIBase::OnNodeEvent(ArkUI_NodeEvent* event) {}

void UIBase::RemoveFromParent() {
  if (parent_) {
    parent_->RemoveChild(this);
  }
  parent_ = nullptr;
}

void UIBase::OnPropUpdate(const std::string& name, const lepus::Value& value) {
  if (auto it = prop_setters_.find(name); it != prop_setters_.end()) {
    PropSetter setter = it->second;
    (this->*setter)(value);
  }
}

void UIBase::OnNodeReady() {
  if (((dirty_flags_ & (kFlagFrameChanged | kFlagBackgroundChanged)) != 0) &&
      background_drawable_) {
    // UpdateBounds may synchronously redirect a background image URL. That
    // ArkTS call can process a microtask which destroys this UI instance.
    auto weak_self = weak_from_this();
    background_drawable_->UpdateBounds(
        0, 0, width_, height_, padding_left_, padding_top_, padding_right_,
        padding_bottom_, context_->ScaledDensity());
    if (weak_self.expired()) {
      LOGE(
          "UIBase was destroyed during the synchronous ArkTS call to "
          "ShouldRedirectUrl");
      return;
    }
    background_drawable_->AdjustBorder();
    if (draw_node_ && ShouldDrawOverlayShadowWithDrawNode()) {
      FrameDidChanged();
    }
    Invalidate();
  }

  if ((dirty_flags_ & kFlagBackgroundColor) != 0) {
    if (background_drawable_) {
      background_drawable_->SetBackgroundColor(background_color_);
      Invalidate();
    }
  }

  if (NeedDrawNode()) {
    InitDrawNode();
  }

  if (dirty_flags_ & kFlagRenderGroup) {
    int group =
        (base::FloatsNotEqual(opacity_, 1.0) && HasOverlappingRendering()) ? 1
                                                                           : 0;
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_RENDER_GROUP, group);
  }

  if ((dirty_flags_ & (kFlagFrameChanged | kFlagFrameSizeChanged |
                       kFlagRadiusChanged | kFlagOverflowChanged)) != 0) {
    if (!renderer_) {
      ApplyOverflowClip();
    }
    Invalidate();
  }
  if (basic_shape_ && !renderer_ &&
      (dirty_flags_ & (kFlagFrameChanged | kFlagFrameSizeChanged |
                       kFlagClipPathChanged)) != 0) {
    basic_shape_->ParsePathWithParentSize(width_, height_);
    if (!basic_shape_->PathString().empty()) {
      ArkUI_NumberValue value[] = {
          {.i32 = static_cast<int32_t>(ARKUI_CLIP_TYPE_PATH)},
          {.f32 = width_},
          {.f32 = height_}};
      ArkUI_AttributeItem item = {
          .value = value,
          .size = sizeof(value) / sizeof(ArkUI_NumberValue),
          .string = basic_shape_->PathString().c_str(),
      };
      NodeManager::Instance().SetAttribute(DrawNode(), NODE_CLIP_SHAPE, &item);
      Invalidate();
    }
  }

  if (((dirty_flags_ & (kFlagFrameChanged | kFlagMaskChanged)) != 0) &&
      mask_drawable_) {
    if (!renderer_) {
      UpdateMaskIsolation(mask_drawable_->HasImage());
    }
    mask_drawable_->UpdateBounds(0, 0, width_, height_, padding_left_,
                                 padding_top_, padding_right_, padding_bottom_,
                                 context_->ScaledDensity());
    if (background_drawable_) {
      mask_drawable_->SetBorderWidth({
          background_drawable_->GetBorderLeftWidth(),
          background_drawable_->GetBorderRightWidth(),
          background_drawable_->GetBorderTopWidth(),
          background_drawable_->GetBorderBottomWidth(),
      });
    }
    mask_drawable_->AdjustBorder();
    Invalidate();
  }

  if ((dirty_flags_ & (kFlagFrameChanged | kFlagTransformOriginChanged)) != 0 &&
      transform_origin_.has_value()) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_TRANSFORM_CENTER,
        transform_origin_->x.GetValue(width_),
        transform_origin_->y.GetValue(height_));
  }

  if ((dirty_flags_ & (kFlagFrameSizeChanged | kFlagTransformChanged |
                       kFlagOffsetChanged)) != 0) {
    ApplyTransform();
    Invalidate();
  }

  if (dirty_flags_ & (kFlagIdChanged | kFlagPlatformAccessibilityId)) {
    auto& manager = NodeManager::Instance();
    std::string id;
    if (dirty_flags_ & kFlagIdChanged) {
      id = context_->OwnerId() + id_selector_;
    }
    if (platform_accessibility_id_) {
      auto& override_id = *platform_accessibility_id_;
      if (dirty_flags_ & kFlagPlatformAccessibilityId) {
        context_->GetUIOwner()->TrackPlatformAccessibilityId(
            Sign(), !override_id.value.empty());
      }
      if (dirty_flags_ & kFlagIdChanged) {
        override_id.original = std::move(id);
      } else if (!override_id.original) {
        override_id.original =
            manager.GetAttribute<std::string>(DrawNode(), NODE_ID);
      }
      if (override_id.value.empty()) {
        id = std::move(*override_id.original);
        platform_accessibility_id_.reset();
      } else {
        id = override_id.value;
      }
    }
    if (id.empty()) {
      manager.ResetAttribute(DrawNode(), NODE_ID);
    } else {
      ArkUI_AttributeItem item{.string = id.c_str()};
      manager.SetAttribute(DrawNode(), NODE_ID, &item);
    }
  }

  if ((dirty_flags_ & kFlagBackgroundColor) != 0) {
    if (background_drawable_) {
      if (has_background_color_) {
        NodeManager::Instance().ResetAttribute(Node(), NODE_BACKGROUND_COLOR);
        has_background_color_ = false;
      }
    } else {
      has_background_color_ = true;
      NodeManager::Instance().SetAttributeWithNumberValue(
          Node(), NODE_BACKGROUND_COLOR, background_color_);
    }
  }
  if (has_background_color_ && ShouldDrawOverlayShadowWithDrawNode()) {
    NodeManager::Instance().ResetAttribute(Node(), NODE_BACKGROUND_COLOR);
    has_background_color_ = false;
  }

  // Attribute for accessibility
  OnNodeReadyForAccessibility();

  dirty_flags_ = 0;

  if (exposure_event_updated_) {
    context_->AddUIToExposedMap(this);
    exposure_event_updated_ = false;
  }

  if (!new_exposure_props_.empty()) {
    bool should_update_exposure_key =
        new_exposure_props_.find("exposure-id") != new_exposure_props_.end() ||
        new_exposure_props_.find("exposure-scene") != new_exposure_props_.end();
    if (old_exposure_props_.empty()) {
      context_->AddUIToExposedMap(this);
    } else {
      if (should_update_exposure_key) {
        if (ExposureUIKey("") == ExposureUIKey("", false)) {
          context_->RefreshUIInExposedMap(this);
        } else {
          context_->AddUIToExposedMap(this);
          context_->RemoveUIFromExposedMap(this);
        }
      }
      context_->TriggerExposureCheck();
    }
    for (auto& it : new_exposure_props_) {
      old_exposure_props_[it.first] = std::move(it.second);
    }
    new_exposure_props_.clear();
  }
}

void UIBase::SetIdSelector(const lepus::Value& value) {
  id_selector_ = value.StdString();
  dirty_flags_ |= kFlagIdChanged;
}

void UIBase::SetReactRef(const lepus::Value& value) {
  react_ref_id_ = value.StdString();
}

void UIBase::SetTestTag(const lepus::Value& value) {
  test_tag_ = value.IsString() ? value.StdString() : "";
}

void UIBase::SetBackgroundColor(const lepus::Value& value) {
  background_color_ = static_cast<uint32_t>(value.Number());
  dirty_flags_ |= kFlagBackgroundColor;
}

void UIBase::SetOpacity(const lepus::Value& value) {
  double opacity = value.Number();
  if (value.IsNil()) {
    opacity = 1;
  }
  opacity_ = opacity;
  dirty_flags_ |= kFlagRenderGroup;
  NodeManager::Instance().SetAttributeWithNumberValue(DrawNode(), NODE_OPACITY,
                                                      opacity);
}

void UIBase::SetOverlap(const lepus::Value& value) {
  bool v = true;
  if (value.IsBool()) {
    v = value.Bool();
  } else if (value.IsString()) {
    v = value.StdString() != "false";
  } else if (!value.IsNil()) {
    v = value.Bool();
  }
  overlap_ = v;
  dirty_flags_ |= kFlagRenderGroup;
}

void UIBase::SetVisibility(const lepus::Value& value) {
  auto v = static_cast<starlight::VisibilityType>(value.Number());
  if (value.IsNil()) {
    v = starlight::VisibilityType::kVisible;
  }
  ArkUI_Visibility visibility = ARKUI_VISIBILITY_VISIBLE;
  if (v == starlight::VisibilityType::kHidden) {
    visibility = ARKUI_VISIBILITY_HIDDEN;
  } else if (v == starlight::VisibilityType::kNone) {
    visibility = ARKUI_VISIBILITY_NONE;
  }
  NodeManager::Instance().SetAttributeWithNumberValue(
      DrawNode(), NODE_VISIBILITY, static_cast<int32_t>(visibility));
}

void UIBase::SetTransform(const lepus::Value& value) {
  if (value.IsNil()) {
    transform_ = nullptr;
  } else {
    transform_ = std::make_unique<Transform>(value);
  }
  dirty_flags_ |= kFlagTransformChanged;
}

void UIBase::SetTransformOrigin(const lepus::Value& value) {
  if (value.IsNil()) {
    transform_origin_ = std::nullopt;
    NodeManager::Instance().ResetAttribute(DrawNode(), NODE_TRANSFORM_CENTER);
    return;
  }
  if (!value.IsArray() || value.Array()->size() != 4) {
    return;
  }
  const auto& val_arr = value.Array();
  const auto& x_val = val_arr->get(0);
  const auto& x_type =
      static_cast<PlatformLengthType>(val_arr->get(1).Number());
  const auto& y_val = val_arr->get(2);
  const auto& y_type =
      static_cast<PlatformLengthType>(val_arr->get(3).Number());
  transform_origin_ = (TransformOrigin){.x = (PlatformLength){x_val, x_type},
                                        .y = (PlatformLength){y_val, y_type}};

  dirty_flags_ |= kFlagTransformOriginChanged;
}

void UIBase::ApplyTransform() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_APPLY_TRANSFORM);

  if (fragment_transform_) {
    const float density = context_->ScaledDensity();
    ArkUI_NumberValue values[16];
    for (size_t i = 0; i < 16; ++i) {
      // Convert M to S * M * inverse(S), including perspective terms.
      const float row_scale = i % 4 == 3 ? 1.f : density;
      const float column_scale = i / 4 == 3 ? 1.f : density;
      values[i].f32 = (*fragment_transform_)[i] * row_scale / column_scale;
    }
    auto& manager = NodeManager::Instance();
    // The display-list matrix already includes transform-origin.
    manager.SetAttributeWithNumberValue(DrawNode(), NODE_TRANSFORM_CENTER, 0.f,
                                        0.f, 0.f, 0.f, 0.f, 0.f);
    ArkUI_AttributeItem item{.value = values, .size = 16};
    manager.SetAttribute(DrawNode(), GetTransformAttribute(), &item);
    auto* list = GetPlatformRenderer() && parent_ && parent_->IsList()
                     ? static_cast<UIList*>(parent_)
                     : nullptr;
    int32_t previous_z = 0;
    if (list) {
      manager.GetAttributeValues(DrawNode(), NODE_Z_INDEX, &previous_z);
    }
    // Match native transform ordering, including resetting translation to zero.
    translation_z_ = values[Transform::kIndexTranslationZ].f32;
    manager.SetAttributeWithNumberValue(DrawNode(), NODE_Z_INDEX,
                                        translation_z_);
    // Compare the existing f32 payload as the native i32 attribute reads it.
    const int32_t next_z = base::BitCast<int32_t>(translation_z_);
    if (list && previous_z != next_z) {
      list->OnListItemZIndexChanged();
    }
    return;
  }

  if (offset_basic_shape_) {
    UpdateOffsetPathCacheIfNeeded();
  }

  const bool has_offset = lynx_offset_calculator_ != nullptr;
  const bool has_transform = transform_ != nullptr;
  const bool has_perspective = !perspective_.IsNil();

  if (!has_transform && !has_offset && !has_perspective) {
    if (has_transform_applied_) {
      NodeManager::Instance().ResetAttribute(DrawNode(),
                                             GetTransformAttribute());
      NodeManager::Instance().ResetAttribute(DrawNode(), NODE_Z_INDEX);
      translation_z_ = 0.0f;
      has_transform_applied_ = false;
    }
    return;
  }

  gfx::Matrix44 matrix;
  if (has_transform) {
    if (transform_origin_.has_value()) {
      transform_->SetTransformOrigin(transform_origin_.value());
    }
    matrix = transform_->GetTransformMatrix(width_, height_,
                                            context_->ScaledDensity());
  } else {
    matrix.setIdentity();
  }

  if (auto offset_matrix = GetOffsetMatrix(); offset_matrix.has_value()) {
    matrix.preConcat(*offset_matrix);
  }

  if (has_perspective) {
    float value = GetPerspectiveValue();
    gfx::Matrix44 per_matrix{};
    per_matrix.setRC(3, 2, value);
    matrix.preConcat(per_matrix);
  }

  const float* data = matrix.Data();
  ArkUI_NumberValue xform_value[16];
  for (int i = 0; i < 16; ++i) {
    xform_value[i].f32 = data[i];
  }
  ArkUI_AttributeItem xform =
      (ArkUI_AttributeItem){.value = xform_value, .size = 16};
  NodeManager::Instance().SetAttribute(DrawNode(), GetTransformAttribute(),
                                       &xform);
  has_transform_applied_ = true;

  translation_z_ = has_transform ? data[Transform::kIndexTranslationZ] : 0.0f;
  NodeManager::Instance().SetAttributeWithNumberValue(DrawNode(), NODE_Z_INDEX,
                                                      translation_z_);
}

void UIBase::SetBorderRadius(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderRadius(value);
  dirty_flags_ |= kFlagRadiusChanged;
}

void UIBase::SetBorderTopLeftRadius(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderTopLeftRadius(value);
  dirty_flags_ |= kFlagRadiusChanged;
}

void UIBase::SetBorderTopRightRadius(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderTopRightRadius(value);
  dirty_flags_ |= kFlagRadiusChanged;
}

void UIBase::SetBorderBottomRightRadius(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderBottomRightRadius(value);
  dirty_flags_ |= kFlagRadiusChanged;
}

void UIBase::SetBorderBottomLeftRadius(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderBottomLeftRadius(value);
  dirty_flags_ |= kFlagRadiusChanged;
}

bool UIBase::ComputeOverflowValue(const lepus::Value& value) {
  if (value.IsNil()) {
    return DefaultOverflowValue();
  }
  return static_cast<starlight::OverflowType>(value.Number()) ==
         starlight::OverflowType::kVisible;
}

void UIBase::SetOverflow(const lepus::Value& value) {
  overflow_.overflow_x = overflow_.overflow_y = ComputeOverflowValue(value);
  dirty_flags_ |= kFlagOverflowChanged;
}

void UIBase::SetOverflowX(const lepus::Value& value) {
  overflow_.overflow_x = ComputeOverflowValue(value);
  dirty_flags_ |= kFlagOverflowChanged;
}

void UIBase::SetOverflowY(const lepus::Value& value) {
  overflow_.overflow_y = ComputeOverflowValue(value);
  dirty_flags_ |= kFlagOverflowChanged;
}

void UIBase::ApplyClipPath(ArkUI_NodeHandle node, float width, float height,
                           const std::string& path) {
  ArkUI_NumberValue values[] = {
      {.i32 = ARKUI_CLIP_TYPE_PATH}, {.f32 = width}, {.f32 = height}};
  ArkUI_AttributeItem item{.value = values, .size = 3, .string = path.c_str()};
  NodeManager::Instance().SetAttribute(node, NODE_CLIP_SHAPE, &item);
}

void UIBase::ApplyOverflowClipPath(float width, float height,
                                   const std::string& path) {
  if (!path.empty()) ApplyClipPath(Node(), width, height, path);
}

void UIBase::ApplyOverflowClipRectangle(float left, float top, float width,
                                        float height) {
  std::ostringstream oss;
  SvgPathUtils::MoveTo(oss, left, top);
  SvgPathUtils::LineTo(oss, left + width, top);
  SvgPathUtils::LineTo(oss, left + width, top + height);
  SvgPathUtils::LineTo(oss, left, top + height);
  SvgPathUtils::LineTo(oss, left, top);
  SvgPathUtils::Close(oss);
  ApplyOverflowClipPath(width, height, oss.str());
}

void UIBase::ApplyOverflowClip() {
  if (!overflow_.overflow_x && !overflow_.overflow_y) {
    // overflow: hidden
    if (CanDrawBehind() && !HasContent()) {
      if (background_drawable_ && background_drawable_->UseClipPath()) {
        // Use canvas clip in BackgroundDrawable::Render
        NodeManager::Instance().ResetAttribute(Node(), NODE_CLIP_SHAPE);
      }
      NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_CLIP, 1);
      return;
    }
    if (background_drawable_ &&
        !background_drawable_->GetBorderRadius()->IsZero()) {
      ApplyOverflowClipPath(width_, height_,
                            background_drawable_->GetClipPath());
    } else {
      NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_CLIP, 1);
    }
  } else {
    NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_CLIP, 0);
    if (overflow_.overflow_x && overflow_.overflow_y) {
      return;
    }
    // overflow-x or overflow-y
    float screen_size[2] = {};
    context_->ScreenSize(screen_size);
    int w = width_;
    int h = height_;
    int x = 0;
    int y = 0;
    if (overflow_.overflow_x) {
      x -= screen_size[0];
      w += 2 * screen_size[0];
    }
    if (overflow_.overflow_y) {
      y -= screen_size[1];
      h += 2 * screen_size[1];
    }
    float density = context_->ScaledDensity();
    ApplyOverflowClipRectangle(x * density, y * density, w * density,
                               h * density);
  }
}

void UIBase::CreateOrUpdateBackground() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_CREATE_OR_UPDATE_BACKGROUND);
  if (!background_drawable_) {
    background_drawable_ =
        std::make_unique<BackgroundDrawable>(weak_from_this(), false);
  }
  dirty_flags_ |= kFlagBackgroundChanged;
  if (has_background_color_) {
    dirty_flags_ |= kFlagBackgroundColor;
  }
}

void UIBase::RequestLayout() {
  NodeManager::Instance().RequestLayout(DrawNode());
}

void UIBase::Invalidate() {
  if (renderer_) {
    renderer_->InvalidateRenderNodes();
  }
  if (draw_node_) {
    NodeManager::Instance().Invalidate(
        foreground_filter_ ? foreground_filter_->Paint() : draw_node_);
  }
  if (node_type_ == ARKUI_NODE_CUSTOM || (CanDrawBehind() && renderer_)) {
    NodeManager::Instance().Invalidate(node_);
  }
}

void UIBase::OnDraw(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_ON_DRAW);
  // The draw function in the UIBase might be triggered by receivers from two
  // different nodes, so drawing is only required when the node returned in
  // the event matches.
  bool need_draw = draw_node_ ? node == draw_node_ : node == Node();
  if (need_draw && background_drawable_) {
    if (draw_node_ && ShouldDrawOverlayShadowWithDrawNode()) {
      auto outset = GetOverlayShadowOutset();
      OH_Drawing_CanvasSave(canvas);
      OH_Drawing_CanvasTranslate(canvas, outset[0] * context_->ScaledDensity(),
                                 outset[1] * context_->ScaledDensity());
      background_drawable_->Render(canvas);
      OH_Drawing_CanvasRestore(canvas);
    } else {
      background_drawable_->Render(canvas);
    }
  }
  if (need_draw && renderer_ &&
      (!CanDrawBehind() || !fragment_content_clip_path_.empty())) {
    renderer_->Draw(canvas);
  }
}

void UIBase::OnDrawBehind(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_ON_DRAW_BEHIND);
  if (draw_node_ && (ShouldDrawOverlayShadowWithDrawNode() ||
                     !fragment_content_clip_path_.empty())) {
    return;
  }
  if (background_drawable_ && !foreground_filter_ &&
      !draw_node_created_for_filter_) {
    background_drawable_->Render(canvas);
  }
  if (renderer_) {
    renderer_->Draw(canvas);
  }
}

void UIBase::AttachFragmentLayerRenderer(
    std::shared_ptr<LynxRendererContext> context, int32_t sign) {
  fragment_clip_bounds_.reset();
  renderer_ = std::make_unique<LynxRenderer>(std::move(context), sign,
                                             weak_from_this());
  if (!CanDrawBehind() && node_type_ != ARKUI_NODE_CUSTOM) {
    InitDrawNode();
  }
  Invalidate();
}

void UIBase::DetachFragmentLayerRenderer() {
  fragment_owner_path_ = nullptr;
  ApplyFragmentLayerOwnerClip();
  renderer_.reset();
  fragment_mask_.reset();
  if (fragment_has_mask_) {
    fragment_has_mask_ = false;
    UpdateMaskIsolation(mask_drawable_ && mask_drawable_->HasImage());
  }
  platform_renderer_.reset();
  if (!fragment_content_clip_path_.empty()) {
    NodeManager::Instance().ResetAttribute(Node(), NODE_CLIP_SHAPE);
    fragment_content_clip_path_.clear();
  }
  if (fragment_clip_rect_) {
    NodeManager::Instance().ResetAttribute(Node(), NODE_CLIP_SHAPE);
    fragment_clip_rect_.reset();
  }
  fragment_clip_bounds_.reset();
  Invalidate();
}

void UIBase::UpdateFragmentLayerDisplayList(const DisplayList* display_list) {
  if (!renderer_) {
    return;
  }
  UpdateFragmentLayerContentClip(*display_list);
  renderer_->UpdateDisplayList(display_list);
  Invalidate();
}

void UIBase::UpdateFragmentLayerMask(std::shared_ptr<const DisplayList> mask) {
  fragment_mask_ = std::move(mask);
  const bool has_mask =
      fragment_mask_ != nullptr && fragment_mask_->GetContentItemsSize() != 0;
  if (has_mask != fragment_has_mask_) {
    fragment_has_mask_ = has_mask;
    if (has_mask) EnsureMaskOverlay();
    UpdateMaskIsolation(has_mask);
  }
  Invalidate();
}

void UIBase::UpdateFragmentLayerContentClip(const DisplayList& display_list) {
  std::string path;
  const auto* items = reinterpret_cast<const DisplayListItem*>(
      display_list.GetContentItemsData());
  // Fragment::OnDraw emits the root clip before any children. Do not scan
  // nested display lists when the root has no clip.
  const size_t count = display_list.GetContentItemsSize();
  for (size_t i = 1;
       count > 0 && items[0].type == DisplayListOpType::kBegin && i < count;
       ++i) {
    const auto& item = items[i];
    if (item.type == DisplayListOpType::kBegin ||
        item.type == DisplayListOpType::kDrawView ||
        item.type == DisplayListOpType::kEnd) {
      break;
    }
    if (item.type == DisplayListOpType::kClipRect) {
      // The root clip follows its background and border. Apply the same clip
      // to native descendants, which are not affected by canvas clipping.
      const auto& clip = item.payload.clip_rect;
      // NODE_CLIP already handles an unrounded clip covering the host bounds.
      if (!clip.has_radii && clip.x == 0.f && clip.y == 0.f &&
          clip.w == width_ && clip.h == height_) {
        break;
      }
      const float density = context_->ScaledDensity();
      const float left = clip.x * density;
      const float top = clip.y * density;
      const float right = (clip.x + clip.w) * density;
      const float bottom = (clip.y + clip.h) * density;
      float radii[8] = {};
      if (clip.has_radii) {
        for (size_t j = 0; j < 8; ++j) {
          radii[j] = clip.radii[j] * density;
        }
      }
      std::ostringstream oss;
      auto corner = [&](size_t index, float x, float y) {
        if (radii[index] > 0.f && radii[index + 1] > 0.f) {
          SvgPathUtils::ArcTo(oss, radii[index], radii[index + 1], x, y);
        } else {
          SvgPathUtils::LineTo(oss, x, y);
        }
      };
      SvgPathUtils::MoveTo(oss, left + radii[0], top);
      SvgPathUtils::LineTo(oss, right - radii[2], top);
      corner(2, right, top + radii[3]);
      SvgPathUtils::LineTo(oss, right, bottom - radii[5]);
      corner(4, right - radii[4], bottom);
      SvgPathUtils::LineTo(oss, left + radii[6], bottom);
      corner(6, left, bottom - radii[7]);
      SvgPathUtils::LineTo(oss, left, top + radii[1]);
      corner(0, left + radii[0], top);
      SvgPathUtils::Close(oss);
      path = oss.str();
      break;
    }
  }
  if (path.empty() && !fragment_content_clip_path_.empty()) {
    NodeManager::Instance().ResetAttribute(Node(), NODE_CLIP_SHAPE);
  }
  fragment_content_clip_path_ = std::move(path);
  ApplyFragmentLayerContentClip();
}

void UIBase::ApplyFragmentLayerContentClip() {
  if (fragment_content_clip_path_.empty()) {
    return;
  }
  // Keep the host's own drawing outside the clipped native content node.
  // Reuse the existing draw wrapper rather than changing Lynx layout bounds.
  InitDrawNode();
  if (draw_node_) {
    const float density = context_->ScaledDensity();
    ApplyOverflowClipPath(width_ * density, height_ * density,
                          fragment_content_clip_path_);
  }
}

void UIBase::SetFragmentLayerClipBounds(bool need_clip, bool overflow_x,
                                        bool overflow_y) {
  auto& manager = NodeManager::Instance();
  if (fragment_clip_bounds_ != need_clip) {
    manager.SetAttributeWithNumberValue(Node(), NODE_CLIP, need_clip ? 1 : 0);
    fragment_clip_bounds_ = need_clip;
  }
  if (overflow_x == overflow_y) {
    if (fragment_clip_rect_) {
      manager.ResetAttribute(Node(), NODE_CLIP_SHAPE);
      fragment_clip_rect_.reset();
    }
    return;
  }

  // Match ordinary overflow clipping: expand only the visible axis.
  float screen_size[2] = {};
  context_->ScreenSize(screen_size);
  const float density = context_->ScaledDensity();
  const std::array<float, 4> rect = {
      (overflow_x ? -screen_size[0] : 0.f) * density,
      (overflow_y ? -screen_size[1] : 0.f) * density,
      (width_ + (overflow_x ? 2 * screen_size[0] : 0.f)) * density,
      (height_ + (overflow_y ? 2 * screen_size[1] : 0.f)) * density};
  if (fragment_clip_rect_ == rect) {
    return;
  }
  ApplyOverflowClipRectangle(rect[0], rect[1], rect[2], rect[3]);
  fragment_clip_rect_ = rect;
}

void UIBase::UpdateFragmentLayerSubtreeProperties(
    const DisplayList& display_list) {
  if (!draw_node_ && NeedDrawNode()) {
    InitDrawNode();
  }
  auto& manager = NodeManager::Instance();
  for (size_t i = 0; i < display_list.GetSubtreePropertiesSize(); ++i) {
    const auto& property = display_list.GetSubtreePropertiesData()[i];
    switch (property.type) {
      case DisplayListSubtreePropertyOpType::kOpacity:
        SetOpacity(lepus::Value(property.data.opacity));
        manager.SetAttributeWithNumberValue(
            DrawNode(), NODE_RENDER_GROUP,
            (base::FloatsNotEqual(opacity_, 1.0) && HasOverlappingRendering())
                ? 1
                : 0);
        break;
      case DisplayListSubtreePropertyOpType::kTransform:
        if (!fragment_transform_) {
          fragment_transform_ = std::make_unique<std::array<float, 16>>();
        }
        std::copy_n(property.data.transform, 16, fragment_transform_->begin());
        ApplyTransform();
        break;
      case DisplayListSubtreePropertyOpType::kFilter: {
        auto filter = lepus::CArray::Create();
        filter->emplace_back(property.data.filter.type);
        filter->emplace_back(property.data.filter.amount);
        SetFilter(lepus::Value(std::move(filter)));
        break;
      }
      case DisplayListSubtreePropertyOpType::kClipPath:
        fragment_owner_path_ = fml::RefPtr<const gfx::Path>(
            property.data.clip_path.path_index == UINT32_MAX
                ? nullptr
                : display_list.GetPath(property.data.clip_path.path_index));
        fragment_owner_fill_ = property.data.clip_path.fill_rule;
        fragment_owner_x_ = property.data.clip_path.x;
        fragment_owner_y_ = property.data.clip_path.y;
        ApplyFragmentLayerOwnerClip();
        break;
      case DisplayListSubtreePropertyOpType::kMask:
        UpdateFragmentLayerMask(property.data.mask.has_mask
                                    ? display_list.MaskDisplayListRef()
                                    : nullptr);
        break;
    }
  }
}

void UIBase::ApplyFragmentLayerOwnerClip() {
  if (!fragment_owner_path_) {
    if (fragment_owner_clip_node_) {
      NodeManager::Instance().ResetAttribute(fragment_owner_clip_node_,
                                             NODE_CLIP_SHAPE);
    }
    fragment_owner_clip_node_ = nullptr;
    fragment_owner_request_.reset();
    return;
  }
  InitDrawNode();
  if (!draw_node_ || !fragment_owner_path_) return;
  const float density = context_->ScaledDensity();
  const auto outset = GetOverlayShadowOutset();
  FragmentOwnerClipRequest request{
      PathHarmony::GetNodeClip(*fragment_owner_path_, fragment_owner_fill_,
                               density)
          .descriptor,
      {(fragment_owner_x_ + outset[0]) * density,
       (fragment_owner_y_ + outset[1]) * density,
       (width_ + outset[0] + outset[2]) * density,
       (height_ + outset[1] + outset[3]) * density}};
  if (!request.first || (fragment_owner_clip_node_ == draw_node_ &&
                         request == fragment_owner_request_))
    return;
  const auto& rect = request.second;
  auto payload = request.first->MakePayload(rect[0], rect[1], rect[2], rect[3]);
  if (payload.status == HarmonyNodePathStatus::kEmpty) {
    // Keep empty clips on the node with a zero-area path.
    payload.commands = "M0 0Z";
  } else if (payload.status != HarmonyNodePathStatus::kReady) {
    return;
  }
  ApplyClipPath(draw_node_, payload.width, payload.height, payload.commands);
  fragment_owner_clip_node_ = draw_node_;
  fragment_owner_request_ = std::move(request);
}

void UIBase::UpdateFragmentLayerOffset(float left, float top) {
  if (left_ == left && top_ == top) {
    return;
  }
  left_ = left;
  top_ = top;
  FrameDidChanged();
}

void UIBase::OnAttachedToFragmentLayerTree() {
  auto* renderer = GetPlatformRenderer();
  if (renderer && !renderer->GetPlatformState()->scroll_offset &&
      IsScrollable()) {
    renderer->UpdateScrollOffset(ScrollX(), ScrollY());
  }
  ApplyFragmentLayerContentClip();
  if (renderer_ && !CanDrawBehind() && node_type_ != ARKUI_NODE_CUSTOM) {
    InitDrawNode();
  }
  ApplyFragmentLayerOwnerClip();
  if (parent_ && parent_->renderer_) {
    parent_->renderer_->UpdateRenderNodeOrder();
  }
}

void UIBase::OnOverlayDraw(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_ON_OVERLAY_DRAW);
  if (node != DrawNode()) return;
  if (renderer_) {
    if (fragment_has_mask_ && fragment_mask_) {
      renderer_->DrawMask(*fragment_mask_, canvas);
    }
  } else if (mask_drawable_) {
    mask_drawable_->Render(canvas);
  }
}

void UIBase::SetBorderStyle(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderStyle(value);
}

void UIBase::SetBorderLeftStyle(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderLeftStyle(value);
}

void UIBase::SetBorderRightStyle(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderRightStyle(value);
}

void UIBase::SetBorderTopStyle(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderTopStyle(value);
}

void UIBase::SetBorderBottomStyle(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderBottomStyle(value);
}

void UIBase::SetBorderColor(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderColor(value);
}

void UIBase::SetBorderLeftColor(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderLeftColor(value);
}

void UIBase::SetBorderRightColor(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderRightColor(value);
}

void UIBase::SetBorderTopColor(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderTopColor(value);
}

void UIBase::SetBorderBottomColor(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderBottomColor(value);
}

void UIBase::SetBorderWidth(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderWidth(value);
}

void UIBase::SetBorderLeftWidth(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderLeftWidth(value);
}

void UIBase::SetBorderRightWidth(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderRightWidth(value);
}

void UIBase::SetBorderTopWidth(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderTopWidth(value);
}

void UIBase::SetBorderBottomWidth(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBorderBottomWidth(value);
}

void UIBase::SetBackgroundClip(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundClip(value);
}

void UIBase::SetBackgroundOrigin(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundOrigin(value);
}

void UIBase::SetBackgroundImage(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundImage(value);
}

void UIBase::SetBackgroundSize(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundSize(value);
}

void UIBase::SetBackgroundPosition(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundPosition(value);
}

void UIBase::SetBackgroundRepeat(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBackgroundRepeat(value);
}

void UIBase::SetBoxShadow(const lepus::Value& value) {
  CreateOrUpdateBackground();
  background_drawable_->SetBoxShadow(value);
}

static constexpr ArkUI_NodeAttributeType kNativeFilterTypes[] = {
    NODE_GRAY_SCALE, NODE_BLUR, NODE_BRIGHTNESS, NODE_CONTRAST,
    NODE_SATURATION};

static void ClearNativeFilters(ArkUI_NodeHandle target) {
  for (auto type : kNativeFilterTypes) {
    NodeManager::Instance().ResetAttribute(target, type);
  }
}

ArkUI_NodeHandle UIBase::NativeFilterTarget() const {
  return renderer_ ? DrawNode() : Node();
}

void UIBase::ClearNativeFiltersIfNeeded(ArkUI_NodeHandle previous_target) {
  has_native_filter_ = false;
  if (!needs_native_filter_clear_) {
    return;
  }
  const auto current_target = NativeFilterTarget();
  if (previous_target && previous_target != current_target) {
    ClearNativeFilters(previous_target);
  }
  ClearNativeFilters(current_target);
  needs_native_filter_clear_ = false;
}

bool UIBase::TryApplyForegroundFilter() {
  if (!foreground_filter_) {
    const auto previous_target = NativeFilterTarget();
    foreground_filter_ = ForegroundFilter::Mount(*this, requested_filter_type_,
                                                 requested_filter_amount_);
    if (!foreground_filter_) {
      return false;
    }
    ClearNativeFiltersIfNeeded(previous_target);
    NodeManager::Instance().Invalidate(draw_node_);
    Invalidate();
  }
  return foreground_filter_->Apply(requested_filter_type_,
                                   requested_filter_amount_);
}

void UIBase::SetUseForegroundFilter(const lepus::Value& value) {
  if (use_foreground_filter_) {
    return;
  }
  use_foreground_filter_ =
      value.IsBool() ? value.Bool()
                     : value.IsString() && value.String().IsEqual("true");
  if (use_foreground_filter_) {
    ApplyFilter();
  }
}

void UIBase::ApplyFilter() {
  if (!use_foreground_filter_) {
    ApplyNativeFilter(NativeFilterTarget());
    return;
  }
  const bool has_value = filter_presence_ == FilterPresence::kValue;
  if (has_value && TryApplyForegroundFilter()) {
    return;
  }
  if (foreground_filter_) {
    DestroyForegroundFilter();
    NodeManager::Instance().InsertNode(draw_node_, Node(), 0);
    Invalidate();
  }
  if (!has_value) {
    ClearNativeFiltersIfNeeded();
    return;
  }
  ApplyNativeFilter(NativeFilterTarget());
}

void UIBase::ApplyNativeFilter(ArkUI_NodeHandle target) {
  auto& manager = NodeManager::Instance();
  has_native_filter_ = filter_presence_ != FilterPresence::kRemoved;
  const bool active = filter_presence_ == FilterPresence::kValue;
  if (!active || requested_filter_type_ == NODE_BLUR) {
    manager.ResetAttribute(target, NODE_GRAY_SCALE);
  }
  if (!active || requested_filter_type_ == NODE_GRAY_SCALE) {
    manager.ResetAttribute(target, NODE_BLUR);
  }
  if (filter_presence_ == FilterPresence::kRemoved) {
    manager.ResetAttribute(target, NODE_BRIGHTNESS);
    manager.ResetAttribute(target, NODE_CONTRAST);
  }
  if (active) {
    needs_native_filter_clear_ = true;
    manager.SetAttributeWithNumberValue(target, requested_filter_type_,
                                        requested_filter_amount_);
  }
}

void UIBase::SetFilter(const lepus::Value& value) {
  using starlight::FilterType;
  const auto type =
      value.IsNil() ? FilterType::kNone
                    : static_cast<FilterType>(value.Array()->get(0).Number());
  double amount = 0.0;
  std::optional<ArkUI_NodeAttributeType> attribute;
  switch (type) {
    case FilterType::kNone:
      break;
    case FilterType::kBlur:
      amount = value.Array()->get(1).Number() * context_->ScaledDensity();
      attribute = NODE_BLUR;
      break;
    case FilterType::kGrayscale:
      amount = value.Array()->get(1).Number();
      attribute = NODE_GRAY_SCALE;
      break;
    case FilterType::kBrightness:
      amount = std::clamp(value.Array()->get(1).Number(), 0.0, 3.0);
      attribute = NODE_BRIGHTNESS;
      break;
    case FilterType::kContrast:
      amount = std::clamp(value.Array()->get(1).Number(), 0.0, 3.0);
      attribute = NODE_CONTRAST;
      break;
    case FilterType::kSaturate:
      amount = value.Array()->get(1).Number();
      amount = amount < 0.0 ? 1.0 : std::min(amount, 3.0);
      attribute = NODE_SATURATION;
      break;
    default:
      return;
  }

  if (attribute) {
    filter_presence_ = FilterPresence::kValue;
    requested_filter_type_ = *attribute;
  } else {
    filter_presence_ =
        value.IsNil() ? FilterPresence::kRemoved : FilterPresence::kNone;
  }
  requested_filter_amount_ = amount;
  ApplyFilter();
}

void UIBase::SetPointerEvents(const lepus::Value& value) {
  if (value.IsNumber() || value.IsEmpty()) {
    int int_value = value.Number();
    if (int_value >= static_cast<int>(LynxPointerEventsValue::kAuto) &&
        int_value < static_cast<int>(LynxPointerEventsValue::kUnset)) {
      pointer_events_ = static_cast<LynxPointerEventsValue>(int_value);
    }
  }
}

LynxPointerEventsValue UIBase::PointerEvents() {
  if (pointer_events_ != LynxPointerEventsValue::kUnset) {
    return pointer_events_;
  }

  EventTarget* parent = this->ParentTarget();
  if (parent) {
    return parent->PointerEvents();
  }
  return LynxPointerEventsValue::kAuto;
}

void UIBase::SetUserInteractionEnabled(const lepus::Value& value) {
  if (value.IsBool()) {
    user_interaction_enabled_ = value.Bool();
  }
}

void UIBase::SetNativeInteractionEnabled(const lepus::Value& value) {
  if (value.IsEmpty()) {
    native_interaction_enabled_ = true;
  } else if (value.IsBool()) {
    native_interaction_enabled_ = value.Bool();
  }
}

void UIBase::SetHitSlop(const lepus::Value& value) {
  float slop = 0;
  if (value.IsString()) {
    slop = ToVPFromUnitValue(value.StdString()).GetValue(0);
    if (base::FloatsNotEqual(slop, -hit_slop_left_) ||
        base::FloatsNotEqual(slop, hit_slop_right_) ||
        base::FloatsNotEqual(slop, -hit_slop_top_) ||
        base::FloatsNotEqual(slop, hit_slop_bottom_)) {
      hit_slop_left_ = hit_slop_right_ = hit_slop_top_ = hit_slop_bottom_ =
          slop;
      return;
    }
  }

  if (!value.IsObject()) {
    return;
  }
  tasm::ForEachLepusValue(value, [this](const auto& key, const auto& val) {
    if (key.StdString() == "left") {
      float slop = ToVPFromUnitValue(val.StdString()).GetValue(width_);
      hit_slop_left_ =
          base::FloatsNotEqual(slop, hit_slop_left_) ? slop : hit_slop_left_;
    } else if (key.StdString() == "right") {
      float slop = ToVPFromUnitValue(val.StdString()).GetValue(width_);
      hit_slop_right_ =
          base::FloatsNotEqual(slop, hit_slop_right_) ? slop : hit_slop_right_;
    } else if (key.StdString() == "top") {
      float slop = ToVPFromUnitValue(val.StdString()).GetValue(height_);
      hit_slop_top_ =
          base::FloatsNotEqual(slop, hit_slop_top_) ? slop : hit_slop_top_;
    } else if (key.StdString() == "bottom") {
      float slop = ToVPFromUnitValue(val.StdString()).GetValue(height_);
      hit_slop_bottom_ = base::FloatsNotEqual(slop, hit_slop_bottom_)
                             ? slop
                             : hit_slop_bottom_;
    }
  });
}

void UIBase::SetIgnoreFocus(const lepus::Value& value) {
  if (value.IsBool()) {
    ignore_focus_ = value.Bool() ? LynxEventPropStatus::kEnable
                                 : LynxEventPropStatus::kDisable;
  }
}

void UIBase::SetEventThrough(const lepus::Value& value) {
  if (value.IsBool()) {
    event_through_ = value.Bool() ? LynxEventPropStatus::kEnable
                                  : LynxEventPropStatus::kDisable;
  } else if (value.IsString()) {
    auto bool_str = value.StdString();
    if (bool_str == "true") {
      event_through_ = LynxEventPropStatus::kEnable;
    } else if (bool_str == "false") {
      event_through_ = LynxEventPropStatus::kDisable;
    }
  }
}

void UIBase::ParseRegionArray(
    const lepus::Value& value,
    std::vector<std::vector<PlatformLength>>& regions) {
  regions.clear();
  if (!value.IsArrayOrJSArray()) {
    return;
  }

  tasm::ForEachLepusValue(
      value, [this, &regions](const auto& index, const auto& region) {
        if (region.IsArrayOrJSArray() && region.GetLength() == 4) {
          std::vector<PlatformLength> region_vec(4);
          tasm::ForEachLepusValue(
              region, [this, &region_vec](const auto& index, const auto& str) {
                auto size_str = str.StdString();
                int idx = index.Number();
                region_vec[idx] = ToVPFromUnitValue(size_str);
              });
          regions.push_back(region_vec);
        }
      });
}

void UIBase::SetEventThroughActiveRegions(const lepus::Value& value) {
  ParseRegionArray(value, event_through_active_regions_);
}

void UIBase::SetBlockNativeEvent(const lepus::Value& value) {
  if (value.IsBool()) {
    block_native_event_ = value.Bool();
  }
}

void UIBase::SetBlockNativeEventAreas(const lepus::Value& value) {
  ParseRegionArray(value, block_native_event_areas_);
}

void UIBase::SetConsumeSlideEvent(const lepus::Value& value) {
  if (value.IsNumber()) {
    const double direction = value.Number();
    if (std::isfinite(direction) &&
        direction >= static_cast<double>(ConsumeSlideDirection::kNone) &&
        direction <= static_cast<double>(ConsumeSlideDirection::kAll) &&
        direction == std::trunc(direction)) {
      consume_slide_event_ =
          static_cast<ConsumeSlideDirection>(static_cast<int>(direction));
    } else {
      consume_slide_event_ = ConsumeSlideDirection::kNone;
    }
    return;
  }
  if (!value.IsArrayOrJSArray()) {
    consume_slide_event_ = ConsumeSlideDirection::kNone;
    return;
  }

  std::vector<float> ranges;
  tasm::ForEachLepusValue(
      value, [&ranges](const auto& index, const auto& angles) {
        if (!angles.IsArrayOrJSArray() || angles.GetLength() != 2) {
          return;
        }
        const auto& begin = angles.GetProperty(0);
        const auto& end = angles.GetProperty(1);
        if (begin.IsNumber() && end.IsNumber()) {
          ranges.push_back(static_cast<float>(begin.Number()));
          ranges.push_back(static_cast<float>(end.Number()));
        }
      });
  consume_slide_event_ =
      EventDispatcher::ConsumeSlideDirectionFromAngleRanges(ranges);
}

void UIBase::SetEnableTouchPseudoPropagation(const lepus::Value& value) {
  if (value.IsBool()) {
    enable_touch_pseudo_propagation_ = value.Bool();
  }
}

void UIBase::SetExposureID(const lepus::Value& value) {
  std::string exposure_id_value;
  lepus::Value prop_value;
  bool has_valid_value = false;

  if (value.IsString()) {
    exposure_id_value = value.StdString();
    prop_value = value;
    has_valid_value = true;
  } else if (value.IsNumber()) {
    exposure_id_value = std::to_string(value.Number());
    prop_value = lepus::Value(exposure_id_value);
    has_valid_value = true;
  }

  if (has_valid_value) {
    exposure_id_ = exposure_id_value;
    new_exposure_props_["exposure-id"] = prop_value;
  }
}

void UIBase::SetExposureScene(const lepus::Value& value) {
  if (value.IsString()) {
    exposure_scene_ = value.StdString();
    new_exposure_props_["exposure-scene"] = value;
  }
}

PlatformLength UIBase::ToVPFromUnitValue(const std::string& value) {
  if (!value.empty() && value.rfind("%") == value.size() - 1) {
    return PlatformLength(std::stof(value.substr(0, value.size() - 1)) / 100.f,
                          PlatformLengthType::kPercentage);
  }
  float screen_size[2] = {0.f};
  context_->ScreenSize(screen_size);
  return PlatformLength(
      LynxUnitUtils::ToVPFromUnitValue(value, screen_size[0],
                                       context_->DevicePixelRatio()),
      PlatformLengthType::kNumber);
}

void UIBase::SetExposureScreenMarginLeft(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(width_);
  }
  exposure_screen_margin_left_ = num;
  new_exposure_props_["exposure-screen-margin-left"] = value;
}

void UIBase::SetExposureScreenMarginRight(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(width_);
  }
  exposure_screen_margin_right_ = num;
  new_exposure_props_["exposure-screen-margin-right"] = value;
}

void UIBase::SetExposureScreenMarginTop(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(height_);
  }
  exposure_screen_margin_top_ = num;
  new_exposure_props_["exposure-screen-margin-top"] = value;
}

void UIBase::SetExposureScreenMarginBottom(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(height_);
  }
  exposure_screen_margin_bottom_ = num;
  new_exposure_props_["exposure-screen-margin-bottom"] = value;
}

void UIBase::SetExposureUIMarginLeft(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(width_);
  }
  exposure_ui_margin_left_ = num;
  new_exposure_props_["exposure-ui-margin-left"] = value;
}

void UIBase::SetExposureUIMarginRight(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(width_);
  }
  exposure_ui_margin_right_ = num;
  new_exposure_props_["exposure-ui-margin-right"] = value;
}

void UIBase::SetExposureUIMarginTop(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(height_);
  }
  exposure_ui_margin_top_ = num;
  new_exposure_props_["exposure-ui-margin-top"] = value;
}

void UIBase::SetExposureUIMarginBottom(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    num = ToVPFromUnitValue(value.StdString()).GetValue(height_);
  }
  exposure_ui_margin_bottom_ = num;
  new_exposure_props_["exposure-ui-margin-bottom"] = value;
}

void UIBase::SetExposureArea(const lepus::Value& value) {
  float num = 0.f;
  if (value.IsNumber()) {
    num = value.Number();
  } else if (value.IsString()) {
    auto str = value.StdString();
    if (!str.empty() && str.find("%") == str.size() - 1) {
      num = std::stof(str.substr(0, str.size() - 1)) / 100.f;
    }
  }
  exposure_area_ = num;
  new_exposure_props_["exposure-area"] = value;
}

void UIBase::SetEnableExposureUIClip(const lepus::Value& value) {
  if (value.IsBool()) {
    enable_exposure_ui_clip_ = value.Bool() ? LynxEventPropStatus::kEnable
                                            : LynxEventPropStatus::kDisable;
  }
  new_exposure_props_["enable-exposure-ui-clip"] = value;
}

void UIBase::SetDataset(const lepus::Value& value) {
  dataset_ = std::move(value);
}

void UIBase::SetImageRendering(const lepus::Value& value) {
  rendering_type_ = static_cast<starlight::ImageRenderingType>(value.Number());
}

void UIBase::SetEvents(const std::vector<lepus::Value>& events) {
  events_.clear();
  response_chain_events_.clear();
  bool has_position_change_event = false;
  for (const auto& e : events) {
    if (!e.IsArray()) {
      continue;
    }
    const auto& name = e.Array()->get(0).StdString();
    events_.emplace_back(name);
    const bool is_global_bind =
        e.Array()->size() > 1 &&
        e.Array()->get(1).StdString() == tasm::kEventGlobalBind;
    if (!is_global_bind) {
      response_chain_events_.emplace_back(name);
    }
    if (!has_appear_event_) {
      has_appear_event_ = name == "uiappear";
    }
    if (!has_disappear_event_) {
      has_disappear_event_ = name == "uidisappear";
    }
    if (has_appear_event_ || has_disappear_event_) {
      exposure_event_updated_ = true;
    }
    if (!has_layout_change_event_ && name == "layoutchange") {
      has_layout_change_event_ = true;
    }
    has_position_change_event |= !is_global_bind && name == "positionchange";
  }
  if (NeedsAccessibilityClickWorkaround(node_type_)) {
    dirty_flags_ |= kFlagAccessibilityClick;
  }
  last_position_change_rect_.reset();
  if (context_ != nullptr && context_->GetUIOwner() != nullptr) {
    context_->GetUIOwner()->UpdatePositionChangeListener(
        sign_, has_position_change_event);
  }
}

bool UIBase::HasResponseChainEvent(const std::string& event_name) const {
  return std::find(response_chain_events_.begin(), response_chain_events_.end(),
                   event_name) != response_chain_events_.end();
}

UIBase* UIBase::FindViewById(const std::string& id, bool by_ref_id,
                             bool traverse_children) {
  if (id.empty()) {
    return nullptr;
  }
  const std::string& node_id = by_ref_id ? react_ref_id_ : id_selector_;
  if (node_id == id) {
    return this;
  }
  // Only top level component can traverse children
  if (!traverse_children && is_component_) {
    return nullptr;
  }
  for (const auto& child : children_) {
    auto ret = child->FindViewById(id, by_ref_id, false);
    if (ret != nullptr) {
      return ret;
    }
  }
  return nullptr;
}

void UIBase::InvokeMethod(
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (auto it = ui_method_map_.find(method); it != ui_method_map_.end()) {
    (this->*it->second)(args, std::move(callback));
  } else {
    callback(LynxGetUIResult::METHOD_NOT_FOUND,
             lepus::Value("method not found: " + method));
  }
}

void UIBase::GetBoundingClientRect(float* res, bool to_screen) {
  float rect[4] = {0, 0, width_, height_};
  if (to_screen) {
    LynxUIHelper::ConvertRectFromUIToScreen(res, this, rect);
  } else {
    LynxUIHelper::ConvertRectFromUIToRootUI(res, this, rect);
  }
}

UIBase* UIBase::GetRelativeUI(const std::string& relativeId) {
  if (relativeId.empty()) {
    return nullptr;
  }
  UIBase* current = parent_;
  while (current != nullptr && current->Parent() != current) {
    if (relativeId == current->IdSelector()) {
      return current;
    }
    current = current->Parent();
  }
  return nullptr;
}

void UIBase::GetBoundingClientRect(const lepus::Value& args, float result[4]) {
  std::string relativeId;
  bool enable_android_transform = false;
  bool enable_harmony_transform = false;
  bool has_harmony = false;
  if (args.IsTable() || args.IsJSTable()) {
    tasm::ForEachLepusValue(args, [&relativeId, &enable_android_transform,
                                   &enable_harmony_transform, &has_harmony](
                                      const auto& key, const auto& val) {
      if (key.StdString() == "androidEnableTransformProps") {
        enable_android_transform = val.Bool();
      }
      if (key.StdString() == "harmonyEnableTransformProps") {
        has_harmony = true;
        enable_harmony_transform = val.Bool();
      }
      if (key.StdString() == "relativeTo") {
        relativeId = val.StdString();
      }
    });
  }

  bool enable_transform =
      has_harmony ? enable_harmony_transform : enable_android_transform;
  if (relativeId == "screen") {
    LynxUIHelper::ConvertRectFromUIToScreen(result, this, result,
                                            enable_transform);
  } else {
    UIBase* relativeUI = GetRelativeUI(relativeId);
    relativeUI = relativeUI == nullptr
                     ? context_->FindUIByIdSelector(relativeId)
                     : relativeUI;
    relativeUI = relativeUI == nullptr
                     ? reinterpret_cast<UIBase*>(context_->Root())
                     : relativeUI;
    LynxUIHelper::ConvertRectFromUIToAnotherUI(result, this, relativeUI, result,
                                               enable_transform);
  }
}

void UIBase::GetBoundingClientRect(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  float result[4] = {0, 0, width_, height_};
  GetBoundingClientRect(args, result);

  auto ret = lepus::Dictionary::Create();
  ret->SetValue("id", id_selector_);
  ret->SetValue("left", result[0]);
  ret->SetValue("top", result[1]);
  ret->SetValue("right", result[2]);
  ret->SetValue("bottom", result[3]);
  ret->SetValue("width", result[2] - result[0]);
  ret->SetValue("height", result[3] - result[1]);
  callback(LynxGetUIResult::SUCCESS, lepus::Value(ret));
}

void UIBase::ScrollIntoView(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (!args.IsObject()) {
    callback(LynxGetUIResult::PARAM_INVALID,
             lepus_value("missing the param of `scrollIntoViewOptions`"));
    return;
  }
  auto option = args.GetProperty("scrollIntoViewOptions");

  if (!option.IsTable()) {
    callback(LynxGetUIResult::PARAM_INVALID,
             lepus_value("missing the param of `scrollIntoViewOptions`"));
    return;
  }

  auto behavior = "auto";
  auto block = "start";
  auto inline_value = "nearest";

  auto table = option.Table();
  for (const auto& [k, v] : *table) {
    if (v.IsString()) {
      const char* v_str = v.CString();
      if (k.IsEqual("behavior")) {
        behavior = v_str;
      } else if (k.IsEqual("block")) {
        block = v_str;
      } else if (k.IsEqual("inline")) {
        inline_value = v_str;
      }
    }
  }
  bool find_scroll_view = false;
  UIBase* base = parent_;
  while (base) {
    if (base->Tag() == "scroll-view" || base->Tag() == "scroll-view-new-arch") {
      find_scroll_view = true;
      base->ScrollIntoView(base::StringEqual(behavior, "smooth"), this, block,
                           inline_value);
      callback(LynxGetUIResult::SUCCESS, lepus_value(""));
      break;
    }
    base = base->parent_;
  }

  if (!find_scroll_view) {
    LOGE("UIBase scrollIntoView failed for nodeId:" << Sign());
    callback(LynxGetUIResult::OPERATION_ERROR,
             lepus_value(base::FormatString(
                 "UIBase scrollIntoView failed for nodeId: %d", sign_)));
  } else {
    callback(LynxGetUIResult::SUCCESS, lepus_value(""));
  }
}

bool UIBase::NeedDrawNode() {
  if (renderer_ && !CanDrawBehind() && node_type_ != ARKUI_NODE_CUSTOM) {
    return true;
  }
  if (!background_drawable_) {
    return false;
  }

  if (ShouldDrawOverlayShadowWithDrawNode()) {
    return true;
  }

  if (CanDrawBehind()) {
    if (!NeedClip()) {
      // If clipping is not needed, a draw node is not required
      return false;
    }
    if (background_drawable_->HasShadow()) {
      // When clipping is needed and there is a shadow, a draw node is required
      // to render the shadow
      return true;
    }
    bool has_background =
        background_drawable_->HasBorder() || background_drawable_->HasImage();
    if (!has_background) {
      // When there is neither background nor border, no draw node is needed;
      // UIBase::ApplyOverflowClip's clip path can be used directly and works
      // with or without border radius
      return false;
    }
    // When both background and content are drawn, and there is a border radius,
    // draw the border and background on the outer layer, and use
    // UIBase::ApplyOverflowClip's clip path inside
    return HasContent() && !background_drawable_->GetBorderRadius()->IsZero();
  }

  if (node_type_ == ARKUI_NODE_CUSTOM) {
    if (!NeedClip()) {
      return false;
    }

    if (background_drawable_->HasShadow()) {
      return true;
    }

    return background_drawable_->HasBorder() ||
           background_drawable_->HasImage();
  }
  return background_drawable_->HasBorder() ||
         background_drawable_->HasImage() || background_drawable_->HasShadow();
}

bool UIBase::ShouldDrawOverlayShadowWithDrawNode() const {
  if (!background_drawable_ || !background_drawable_->HasShadow()) {
    return false;
  }
  const UIBase* ui = this;
  while (ui != nullptr && ui->Parent() != ui) {
    if (ui->IsOverlayContent() || ui->Tag() == "overlay" ||
        ui->Tag() == "x-overlay-ng") {
      return true;
    }
    ui = ui->Parent();
  }
  return false;
}

std::array<float, 4> UIBase::GetOverlayShadowOutset() const {
  if (!ShouldDrawOverlayShadowWithDrawNode()) {
    return {0.f, 0.f, 0.f, 0.f};
  }
  return background_drawable_->GetBoxShadowOutset(context_->ScaledDensity());
}

void UIBase::AttachToNodeContent(NativeNodeContent* content) {
  node_content_ = std::unique_ptr<NativeNodeContent>(content);
  OH_ArkUI_NodeContent_AddNode(content->NodeContentHandle(), DrawNode());
  node_content_->SetUI(this);
  ApplyFragmentLayerOwnerClip();
}

void UIBase::DetachFromNodeContent() {
  if (node_content_) {
    if (node_content_->UI() == this) {
      OH_ArkUI_NodeContent_RemoveNode(node_content_->NodeContentHandle(),
                                      DrawNode());
    }
    node_content_ = nullptr;
  }
}

void UIBase::InitDrawNode(DrawNodeReason reason) {
  const bool for_filter = reason == DrawNodeReason::kForegroundFilter;
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UIBASE_INIT_DRAW_NODE);
  if (draw_node_) {
    return;
  }
  auto parent = NodeManager::Instance().GetParent(Node());
  if (parent || (node_content_ && node_content_->UI() == this) ||
      fragment_owner_path_ || for_filter) {
    draw_node_ = NodeManager::Instance().CreateNode(ARKUI_NODE_CUSTOM);
    if (!draw_node_) {
      return;
    }
    // A selector may already be on the content node when a style update
    // creates the wrapper, even before the first accessibility-id is set.
    if (platform_accessibility_id_ || !id_selector_.empty()) {
      auto& manager = NodeManager::Instance();
      const auto id = manager.GetAttribute<std::string>(Node(), NODE_ID);
      if (!id.empty()) {
        ArkUI_AttributeItem item{.string = id.c_str()};
        manager.ResetAttribute(Node(), NODE_ID);
        manager.SetAttribute(draw_node_, NODE_ID, &item);
      }
    }
    draw_node_created_for_filter_ = for_filter;
    // register draw event
    NodeManager::Instance().AddNodeCustomEventReceiver(
        draw_node_, UIBase::CustomEventReceiver);
    NodeManager::Instance().RegisterNodeCustomEvent(
        draw_node_, ARKUI_NODE_CUSTOM_EVENT_ON_DRAW, this);
    NodeManager::Instance().RegisterNodeCustomEvent(
        draw_node_, ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW, this);
    auto& manager = NodeManager::Instance();
    if (parent) {
      manager.InsertNodeAfter(parent, draw_node_, Node());
      manager.RemoveNode(parent, Node());
    } else if (node_content_ && node_content_->UI() == this) {
      OH_ArkUI_NodeContent_RemoveNode(node_content_->NodeContentHandle(),
                                      Node());
      OH_ArkUI_NodeContent_AddNode(node_content_->NodeContentHandle(),
                                   draw_node_);
    }
    manager.InsertNode(draw_node_, Node(), 0);
    if (accessibility_status_ == LynxAccessibilityStatus::kFocus &&
        NeedsAccessibilityClickWorkaround(node_type_)) {
      // The content node was already exposed to accessibility. Hide it before
      // applying the accessibility attributes to the new draw node.
      manager.SetAttributeWithNumberValue(
          Node(), NODE_ACCESSIBILITY_MODE,
          static_cast<int32_t>(ARKUI_ACCESSIBILITY_MODE_DISABLED));
      if (accessibility_mode_ == LynxAccessibilityMode::kEnable) {
        dirty_flags_ |= kFlagAccessibilityMode;
        ResetAccessibilityAttrs();
      }
    }
    if (renderer_ || for_filter) {
      auto& manager = NodeManager::Instance();
      auto move_attribute = [&](ArkUI_NodeAttributeType type) {
        const auto* attribute = manager.GetAttribute(Node(), type);
        if (!attribute || !attribute->value || attribute->size <= 0) {
          return;
        }
        std::vector<ArkUI_NumberValue> values(
            attribute->value, attribute->value + attribute->size);
        ArkUI_AttributeItem item = {
            .value = values.data(),
            .size = static_cast<int32_t>(values.size())};
        manager.SetAttribute(draw_node_, type, &item);
        manager.ResetAttribute(Node(), type);
      };
      if (fragment_transform_ || (for_filter && has_transform_applied_)) {
        move_attribute(NODE_TRANSFORM_CENTER);
        move_attribute(GetTransformAttribute());
      }
      if (renderer_ && has_native_filter_) {
        for (auto type : kNativeFilterTypes) {
          move_attribute(type);
        }
      }
    }
    // update opacity
    float opacity{1.f};
    NodeManager::Instance().GetAttributeValues(Node(), NODE_OPACITY, &opacity);
    NodeManager::Instance().ResetAttribute(Node(), NODE_OPACITY);
    NodeManager::Instance().SetAttributeWithNumberValue(draw_node_,
                                                        NODE_OPACITY, opacity);
    auto group =
        NodeManager::Instance().GetAttribute(Node(), NODE_RENDER_GROUP);
    NodeManager::Instance().ResetAttribute(Node(), NODE_RENDER_GROUP);
    NodeManager::Instance().SetAttribute(draw_node_, NODE_RENDER_GROUP, group);

    auto blend_mode =
        NodeManager::Instance().GetAttribute(Node(), NODE_BLEND_MODE);
    NodeManager::Instance().ResetAttribute(Node(), NODE_BLEND_MODE);
    NodeManager::Instance().SetAttribute(draw_node_, NODE_BLEND_MODE,
                                         blend_mode);

    // update visibility
    int32_t visibility{ARKUI_VISIBILITY_VISIBLE};
    NodeManager::Instance().GetAttributeValues(Node(), NODE_VISIBILITY,
                                               &visibility);
    NodeManager::Instance().ResetAttribute(Node(), NODE_VISIBILITY);
    NodeManager::Instance().SetAttributeWithNumberValue(
        draw_node_, NODE_VISIBILITY, visibility);

    NodeManager::Instance().ResetAttribute(Node(), NODE_Z_INDEX);
    NodeManager::Instance().SetAttributeWithNumberValue(
        draw_node_, NODE_Z_INDEX, translation_z_);
  }
  UpdateDrawNodeFrame();
  ApplyFragmentLayerOwnerClip();
  if (parent_ && parent_->renderer_) {
    parent_->renderer_->UpdateRenderNodeOrder();
  }
}

void UIBase::DestroyDrawNode() {
  // CLICK may be registered on the content node even without a draw node.
  UpdateAccessibilityClick(false);
  if (draw_node_) {
    fragment_owner_clip_node_ = nullptr;
    fragment_owner_request_.reset();
    NodeManager::Instance().UnregisterNodeCustomEvent(
        draw_node_, ARKUI_NODE_CUSTOM_EVENT_ON_DRAW);
    NodeManager::Instance().UnregisterNodeCustomEvent(
        draw_node_, ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW);
    NodeManager::Instance().RemoveNodeCustomEventReceiver(
        draw_node_, UIBase::CustomEventReceiver);
    NodeManager::Instance().DisposeNode(draw_node_);
    draw_node_ = nullptr;
  }
}

void UIBase::UpdateDrawNodeFrame() {
  if (!draw_node_) {
    return;
  }
  auto position = NodeManager::Instance().GetAttribute(Node(), NODE_POSITION);
  float x = position->value[0].f32;
  float y = position->value[1].f32;
  auto size = NodeManager::Instance().GetAttribute(Node(), NODE_SIZE);
  float width = size->value[0].f32;
  float height = size->value[1].f32;
  if (ShouldDrawOverlayShadowWithDrawNode()) {
    auto outset = GetOverlayShadowOutset();
    NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_POSITION,
                                                        outset[0], outset[1]);
    NodeManager::Instance().SetAttributeWithNumberValue(
        draw_node_, NODE_SIZE, width + outset[0] + outset[2],
        height + outset[1] + outset[3]);
    NodeManager::Instance().SetAttributeWithNumberValue(
        draw_node_, NODE_POSITION, left_ - outset[0], top_ - outset[1]);
    return;
  }
  NodeManager::Instance().SetAttributeWithNumberValue(Node(), NODE_POSITION, 0,
                                                      0);
  NodeManager::Instance().SetAttributeWithNumberValue(draw_node_, NODE_SIZE,
                                                      width, height);
  NodeManager::Instance().SetAttributeWithNumberValue(draw_node_, NODE_POSITION,
                                                      x, y);
}

bool UIBase::NeedDraw(ArkUI_NodeHandle node) { return node_ == node; }

float UIBase::TranslateZ() const {
  return NodeManager::Instance().GetAttribute<int>(DrawNode(), NODE_Z_INDEX, 0);
}

float UIBase::ViewLeft() const {
  ArkUI_IntOffset child_offset{0, 0};
  ArkUI_IntOffset parent_offset{0, 0};
  if (parent_ && parent_->HasJSObject() && parent_->HasCustomizedLayout() &&
      OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
          Node(), &child_offset) == ARKUI_ERROR_CODE_NO_ERROR &&
      OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
          parent_->Node(), &parent_offset) == ARKUI_ERROR_CODE_NO_ERROR) {
    // ContentSlot children can have ArkUI layout ancestors outside the Lynx
    // UI tree. Include their transforms when querying screen positions.
    // Remove this UI's transform and sticky offsets, which callers apply
    // separately, and add back parent scrolling for content coordinates.
    float transformed_origin[2] = {0.f, 0.f};
    if (transform_) {
      transform_->GetTransformMatrix(width_, height_, 1.f, true)
          .mapPoint(transformed_origin, transformed_origin);
    }
    const float sticky_translate =
        sticky_info_ ? sticky_info_->translate_x : 0.f;
    return (child_offset.x - parent_offset.x) / context_->ScaledDensity() +
           parent_->ScrollX() - transformed_origin[0] - sticky_translate;
  }
  float left =
      NodeManager::Instance().GetAttribute<float>(DrawNode(), NODE_POSITION, 0);
  if (draw_node_ && ShouldDrawOverlayShadowWithDrawNode()) {
    left = left_;
  }
  return left;
}

float UIBase::ViewTop() const {
  ArkUI_IntOffset child_offset{0, 0};
  ArkUI_IntOffset parent_offset{0, 0};
  if (parent_ && parent_->HasJSObject() && parent_->HasCustomizedLayout() &&
      OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
          Node(), &child_offset) == ARKUI_ERROR_CODE_NO_ERROR &&
      OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
          parent_->Node(), &parent_offset) == ARKUI_ERROR_CODE_NO_ERROR) {
    // Keep transform, sticky and scroll compensation consistent with ViewLeft.
    float transformed_origin[2] = {0.f, 0.f};
    if (transform_) {
      transform_->GetTransformMatrix(width_, height_, 1.f, true)
          .mapPoint(transformed_origin, transformed_origin);
    }
    const float sticky_translate =
        sticky_info_ ? sticky_info_->translate_y : 0.f;
    return (child_offset.y - parent_offset.y) / context_->ScaledDensity() +
           parent_->ScrollY() - transformed_origin[1] - sticky_translate;
  }
  float top =
      NodeManager::Instance().GetAttribute<float>(DrawNode(), NODE_POSITION, 1);
  if (draw_node_ && ShouldDrawOverlayShadowWithDrawNode()) {
    top = top_;
  }
  return top;
}

// TODO(hexionghui): Remove this later, and replace it with GetPointInTarget.
void UIBase::GetTargetPoint(float target_point[2], float point[2],
                            float scroll[2], float target_origin_rect[4],
                            Transform* target_transform) {
  target_point[0] = point[0] - target_origin_rect[0] + scroll[0];
  target_point[1] = point[1] - target_origin_rect[1] + scroll[1];
  if (target_transform) {
    gfx::Matrix44 invert_matrix;
    if (target_transform
            ->GetTransformMatrix(target_origin_rect[2], target_origin_rect[3],
                                 1.f, true)
            .invert(&invert_matrix)) {
      invert_matrix.mapPoint(target_point, target_point);
    }
  }
}

// TODO(hexionghui): Remove this later, and replace it with GetPointInTarget.
void UIBase::GetOriginRect(float origin_rect[4]) {
  origin_rect[0] = ViewLeft();
  origin_rect[1] = ViewTop();
  origin_rect[2] = width_;
  origin_rect[3] = height_;
}

bool UIBase::ContainsPoint(float point[2]) {
  float x = point[0], y = point[1];
  bool contain = base::FloatsLargerOrEqual(x, -hit_slop_left_) &&
                 base::FloatsLargerOrEqual(width_ + hit_slop_right_, x) &&
                 base::FloatsLargerOrEqual(y, -hit_slop_top_) &&
                 base::FloatsLargerOrEqual(height_ + hit_slop_bottom_, y);
  if (!contain) {
    if (overflow_.overflow_x && !overflow_.overflow_y &&
        (base::FloatsLarger(hit_slop_top_, y) ||
         base::FloatsLarger(y, height_ + hit_slop_bottom_))) {
      return contain;
    }
    if (overflow_.overflow_y && !overflow_.overflow_x &&
        (base::FloatsLarger(hit_slop_left_, x) ||
         base::FloatsLarger(x, width_ + hit_slop_right_))) {
      return contain;
    }
    if (overflow_.overflow_x || overflow_.overflow_y) {
      // TODO(hexionghui): need to optimize to avoid redundant hit-test when
      // HitTest(point) != this
      return HitTest(point) != this;
    }
  }
  return contain;
}

bool UIBase::ShouldHitTest() {
  if (!overlay_content_active_) {
    return false;
  }
  // When the parent node is JSUIBase, in the case of Custom Layout, the parent
  // of FrameNode is nullptr, which will cause the child node to fail to respond
  // to HitTest. Therefore, this needs to be avoided.
  // TODO(hexionghui): When JSUIBase does not mount child nodes to the system's
  // view tree but mounts them to Lynx's UIBase tree, a problem may occur where
  // HitTest hits an invisible node. This issue can be fixed when the query
  // interface for obtaining the status of the rendered node (similar to
  // getlsOnRenderTree) is exposed.
  bool is_parent_js_ui = parent_ ? parent_->HasJSObject() : false;
  if (!node_ || (!is_parent_js_ui &&
                 NodeManager::Instance().GetParent(DrawNode()) == nullptr)) {
    return false;
  }
  if (NodeManager::Instance().GetAttribute<int>(
          DrawNode(), NODE_VISIBILITY, 0) != ARKUI_VISIBILITY_VISIBLE) {
    return false;
  }
  return user_interaction_enabled_;
}

EventTarget* UIBase::HitTest(float point[2]) {
  return HitTestInternal(point, nullptr);
}

EventTarget* UIBase::HitTestExcluding(
    float point[2], const std::vector<UIBase*>& excluded_roots) {
  return HitTestInternal(point, &excluded_roots);
}

EventTarget* UIBase::HitTestInternal(
    float point[2], const std::vector<UIBase*>* excluded_roots) {
  gesture_status_ = LynxInterceptGestureStatus::LynxInterceptGestureStateUnset;
  float origin_point[2]{point[0], point[1]};
  EventTarget* target = nullptr;
  float target_point[] = {point[0], point[1]};
  float child_point[2] = {0};
  std::vector<UIBase*> sibling_targets;
  for (int i = children_.size() - 1; i >= 0; --i) {
    UIBase* ui = children_[i];
    if (excluded_roots &&
        std::find(excluded_roots->begin(), excluded_roots->end(), ui) !=
            excluded_roots->end()) {
      continue;
    }
    if (!ui->ShouldHitTest()) {
      continue;
    }

    ui->GetPointInTarget(child_point, this, point);
    if (ui->ContainsPoint(child_point)) {
      sibling_targets.push_back(ui);
      if (ui->IsOnResponseChain()) {
        target = ui;
        target_point[0] = child_point[0];
        target_point[1] = child_point[1];
        break;
      }
      if (target == nullptr ||
          base::FloatsLarger(ui->TranslateZ(),
                             reinterpret_cast<UIBase*>(target)->TranslateZ())) {
        target = ui;
        target_point[0] = child_point[0];
        target_point[1] = child_point[1];
      }
    }
  }

  auto hit_test_child = [this, excluded_roots](UIBase* child,
                                               float child_point[2]) {
    if (excluded_roots) {
      for (UIBase* excluded_root : *excluded_roots) {
        for (UIBase* ancestor = excluded_root->Parent();
             ancestor && ancestor != this; ancestor = ancestor->Parent()) {
          if (ancestor == child) {
            return child->HitTestInternal(child_point, excluded_roots);
          }
        }
      }
    }
    return child->HitTest(child_point);
  };
  EventTarget* best_hittest_target =
      target ? hit_test_child(static_cast<UIBase*>(target), target_point)
             : this;
  if (!best_hittest_target ||
      best_hittest_target->PointerEvents() == LynxPointerEventsValue::kNone) {
    best_hittest_target = nullptr;
    for (auto it = sibling_targets.begin(); it != sibling_targets.end(); ++it) {
      UIBase* sibling = *it;
      if (!sibling || sibling == target) {
        continue;
      }
      float sibling_point[] = {origin_point[0], origin_point[1]};
      sibling->GetPointInTarget(sibling_point, this, origin_point);
      best_hittest_target = hit_test_child(sibling, sibling_point);
      if (!best_hittest_target || best_hittest_target->PointerEvents() ==
                                      LynxPointerEventsValue::kNone) {
        best_hittest_target = nullptr;
        continue;
      } else {
        break;
      }
    }
  }
  return best_hittest_target ? best_hittest_target : this;
}

float UIBase::OffsetXForCalcPosition() {
  if (!sticky_info_.has_value()) {
    return 0.f;
  }
  return -sticky_info_->translate_x;
}

float UIBase::OffsetYForCalcPosition() {
  if (!sticky_info_.has_value()) {
    return 0;
  }
  return -sticky_info_->translate_y;
}

bool UIBase::IsVisible() {
  bool is_parent_js_ui = parent_ ? parent_->HasJSObject() : false;
  if (!node_ || (!is_parent_js_ui &&
                 NodeManager::Instance().GetParent(DrawNode()) == nullptr)) {
    return false;
  }

  if (base::FloatsLargerOrEqual(0.01f,
                                NodeManager::Instance().GetAttribute<float>(
                                    DrawNode(), NODE_OPACITY, 0))) {
    return false;
  }

  if (NodeManager::Instance().GetAttribute<int>(
          DrawNode(), NODE_VISIBILITY, 0) != ARKUI_VISIBILITY_VISIBLE) {
    return false;
  }

  if (!IsOverlayContent() &&
      ((base::FloatsEqual(width_, 0.0f) && !overflow_.overflow_x) ||
       (base::FloatsEqual(height_, 0.0f) && !overflow_.overflow_y))) {
    return false;
  }

  return true;
}

bool UIBase::IsScrollable() { return false; }

void UIBase::GestureRecognized() {
  // When there is a UI sliding on the touch response chain, the corresponding
  // UI needs to call this method to prevent the tap event from being triggered.
  context_->OnGestureRecognized(this);
}

std::string UIBase::ExposureUIKey(const std::string& unique_id,
                                  bool is_add) const {
  std::string exposure_scene, exposure_id;
  auto update_exposure_key = [&exposure_scene,
                              &exposure_id](const auto& exposure_props) {
    if (auto it = exposure_props.find("exposure-scene");
        it != exposure_props.end()) {
      exposure_scene = it->second.StdString();
    }
    if (auto it = exposure_props.find("exposure-id");
        it != exposure_props.end()) {
      exposure_id = it->second.StdString();
    }
  };
  update_exposure_key(old_exposure_props_);
  if (is_add) {
    update_exposure_key(new_exposure_props_);
  }
  if (!unique_id.empty()) {
    return unique_id + "_" + exposure_scene + "_" + exposure_id;
  } else {
    return exposure_scene + "_" + exposure_id + "_" + std::to_string(sign_);
  }
}

void UIBase::GetExposureUIRect(float rect[4]) {
  rect[0] -= exposure_ui_margin_left_;
  rect[1] -= exposure_ui_margin_top_;
  rect[2] += exposure_ui_margin_right_;
  rect[3] += exposure_ui_margin_bottom_;
}

void UIBase::GetExposureWindowRect(float rect[4]) {
  rect[0] -= exposure_screen_margin_left_;
  rect[1] -= exposure_screen_margin_top_;
  rect[2] += exposure_screen_margin_right_;
  rect[3] += exposure_screen_margin_bottom_;
}

bool UIBase::IsVisibleForExposure(
    std::unordered_map<int, UIExposure::CommonAncestorUIRect>&
        common_ancestor_ui_rect_map,
    float offset_screen[2]) {
  float parent_rect[4] = {0};
  std::vector<UIBase*> parent_array;
  UIBase* current = this;
  while (current != nullptr && current->Parent() != current) {
    if (!current->IsVisible()) {
      return false;
    }
    if (current->IsOverlayContent()) {
      break;
    }
    if (current->EnableExposureUIClip() == LynxEventPropStatus::kEnable ||
        (current->EnableExposureUIClip() == LynxEventPropStatus::kUndefined &&
         current->IsScrollable()) ||
        current->IsRoot()) {
      parent_array.push_back(current);
      int sign = current->Sign();
      parent_rect[0] = 0;
      parent_rect[1] = 0;
      parent_rect[2] = current->width_;
      parent_rect[3] = current->height_;
      auto it = common_ancestor_ui_rect_map.find(sign);
      if (it != common_ancestor_ui_rect_map.end()) {
        if (it->second.ui_rect_updated) {
          auto& rect = it->second.ui_rect;
          parent_rect[0] = rect[0];
          parent_rect[1] = rect[1];
          parent_rect[2] = rect[2];
          parent_rect[3] = rect[3];
        } else {
          current->GetBoundingClientRect(parent_rect);
          LynxUIHelper::OffsetRect(parent_rect, offset_screen);
          auto& rect = it->second.ui_rect;
          rect[0] = parent_rect[0];
          rect[1] = parent_rect[1];
          rect[2] = parent_rect[2];
          rect[3] = parent_rect[3];
          it->second.ui_rect_updated = true;
        }
      } else {
        current->GetBoundingClientRect(parent_rect);
        LynxUIHelper::OffsetRect(parent_rect, offset_screen);
        UIExposure::CommonAncestorUIRect rect = {.ui_count = 1,
                                                 .ui_rect_updated = true,
                                                 .ui_rect[0] = parent_rect[0],
                                                 .ui_rect[1] = parent_rect[1],
                                                 .ui_rect[2] = parent_rect[2],
                                                 .ui_rect[3] = parent_rect[3]};
        common_ancestor_ui_rect_map.emplace(sign, std::move(rect));
      }
    }
    current = current->Parent();
  }
  float root_rect[4] = {0};
  std::memcpy(root_rect, parent_rect, sizeof(float) * 4);

  float ui_rect[4] = {0, 0, width_, height_};
  bool ui_rect_calculated = false;
  for (auto parent : parent_array) {
    int sign = parent->Sign();
    auto it = common_ancestor_ui_rect_map.find(sign);
    if (it != common_ancestor_ui_rect_map.end()) {
      auto& rect = it->second.ui_rect;
      parent_rect[0] = rect[0];
      parent_rect[1] = rect[1];
      parent_rect[2] = rect[2];
      parent_rect[3] = rect[3];
    } else {
      parent->GetBoundingClientRect(parent_rect);
      LynxUIHelper::OffsetRect(parent_rect, offset_screen);
      UIExposure::CommonAncestorUIRect rect = {.ui_count = 1,
                                               .ui_rect_updated = true,
                                               .ui_rect[0] = parent_rect[0],
                                               .ui_rect[1] = parent_rect[1],
                                               .ui_rect[2] = parent_rect[2],
                                               .ui_rect[3] = parent_rect[3]};
      common_ancestor_ui_rect_map.emplace(sign, std::move(rect));
    }
    if (!ui_rect_calculated) {
      LynxUIHelper::ConvertRectFromDescendantToAncestor(ui_rect, this, parent,
                                                        ui_rect);
      LynxUIHelper::OffsetRect(ui_rect, parent_rect);
      GetExposureUIRect(ui_rect);
      ui_rect_calculated = true;
    }
    if (!LynxUIHelper::CheckViewportIntersectWithRatio(ui_rect, parent_rect,
                                                       exposure_area_)) {
      return false;
    }
  }

  float window_rect[4] = {0};
  auto it = common_ancestor_ui_rect_map.find(-10);
  if (it != common_ancestor_ui_rect_map.end()) {
    if (it->second.ui_rect_updated) {
      auto& rect = it->second.ui_rect;
      window_rect[0] = rect[0];
      window_rect[1] = rect[1];
      window_rect[2] = rect[2];
      window_rect[3] = rect[3];
    } else {
      float size[2] = {0};
      context_->ScreenSize(size);
      window_rect[2] = size[0];
      window_rect[3] = size[1];
      auto& rect = it->second.ui_rect;
      rect[0] = window_rect[0];
      rect[1] = window_rect[1];
      rect[2] = window_rect[2];
      rect[3] = window_rect[3];
      it->second.ui_rect_updated = true;
    }
  } else {
    float size[2] = {0};
    context_->ScreenSize(size);
    window_rect[2] = size[0];
    window_rect[3] = size[1];
    UIExposure::CommonAncestorUIRect rect = {.ui_count = 1,
                                             .ui_rect_updated = true,
                                             .ui_rect[0] = window_rect[0],
                                             .ui_rect[1] = window_rect[1],
                                             .ui_rect[2] = window_rect[2],
                                             .ui_rect[3] = window_rect[3]};
    common_ancestor_ui_rect_map.emplace(-10, std::move(rect));
  }
  GetExposureWindowRect(window_rect);

  bool is_root_intersect_with_window =
      LynxUIHelper::CheckViewportIntersectWithRatio(root_rect, window_rect, 0);
  bool is_intersect_with_window = LynxUIHelper::CheckViewportIntersectWithRatio(
      ui_rect, window_rect, exposure_area_);
  return is_intersect_with_window && is_root_intersect_with_window;
}

void UIBase::WillRemoveFromUIParent() {
  if (draw_node_) {
    auto attachment = DrawNode();
    auto parent = NodeManager::Instance().GetParent(attachment);
    if (parent) NodeManager::Instance().RemoveNode(parent, attachment);
  }
}

void UIBase::GetTransformValue(float left, float right, float top, float bottom,
                               std::vector<float>& point) {
  std::pair<float, float> left_top{left, top};
  GetLocationOnScreen(left_top);
  point[0] = left_top.first;
  point[1] = left_top.second;
  std::pair<float, float> right_top{width_ + right, top};
  GetLocationOnScreen(right_top);
  point[2] = right_top.first;
  point[3] = right_top.second;
  std::pair<float, float> right_bottom{width_ + right, height_ + bottom};
  GetLocationOnScreen(right_bottom);
  point[4] = right_bottom.first;
  point[5] = right_bottom.second;
  std::pair<float, float> left_bottom{left, height_ + bottom};
  GetLocationOnScreen(left_bottom);
  point[6] = left_bottom.first;
  point[7] = left_bottom.second;
}

void UIBase::GetLocationOnScreen(std::pair<float, float>& point) {
  float origin_point[2] = {point.first, point.second};
  float root_point[2] = {point.first, point.second};
  LynxUIHelper::ConvertPointFromUIToRootUI(root_point, this, origin_point);

  float scaled_density = context_ ? context_->ScaledDensity() : 1.f;
  if (base::FloatsLargerOrEqual(0.f, scaled_density)) {
    scaled_density = 1.f;
  }
  point.first = root_point[0] * scaled_density;
  point.second = root_point[1] * scaled_density;
}

void UIBase::SetVisibility(bool visible) {
  ArkUI_Visibility visibility =
      visible ? ARKUI_VISIBILITY_VISIBLE : ARKUI_VISIBILITY_HIDDEN;
  NodeManager::Instance().SetAttributeWithNumberValue(
      DrawNode(), NODE_VISIBILITY, static_cast<int32_t>(visibility));
}

EventTarget* UIBase::ParentTarget() {
  return reinterpret_cast<EventTarget*>(parent_);
}

void UIBase::GetPointInTarget(float res[2], EventTarget* parent_target,
                              float point[2]) {
  return LynxUIHelper::ConvertPointFromAncestorToDescendant(
      res, static_cast<UIBase*>(parent_target), this, point);
}

bool UIBase::NativeInteractionEnabled() { return native_interaction_enabled_; }

bool UIBase::BlockNativeEvent(float point[2]) {
  if (block_native_event_) {
    return true;
  }
  if (block_native_event_areas_.empty()) {
    return false;
  }

  bool is_hit_block_native_event_areas = false;
  for (const auto& area : block_native_event_areas_) {
    float x = area[0].GetValue(width_);
    float y = area[1].GetValue(height_);
    float w = area[2].GetValue(width_);
    float h = area[3].GetValue(height_);
    is_hit_block_native_event_areas =
        base::FloatsLargerOrEqual(point[0], x) &&
        base::FloatsLargerOrEqual(x + w, point[0]) &&
        base::FloatsLargerOrEqual(point[1], y) &&
        base::FloatsLargerOrEqual(y + h, point[1]);
    if (is_hit_block_native_event_areas) {
      break;
    }
  }
  return is_hit_block_native_event_areas;
}

bool UIBase::EventThrough(float point[2]) {
  bool is_event_through = false;
  if (event_through_ == LynxEventPropStatus::kEnable) {
    is_event_through = true;
  } else if (event_through_ == LynxEventPropStatus::kDisable) {
    is_event_through = false;
  } else {
    EventTarget* parent = this->ParentTarget();
    if (parent) {
      if (parent == context_->Root() &&
          !context_->EnableEventThroughInheritFromPage()) {
        is_event_through = false;
      } else {
        float target_point[2] = {point[0], point[1]};
        if (parent->HasUI()) {
          LynxUIHelper::ConvertPointFromDescendantToAncestor(
              target_point, this, static_cast<UIBase*>(parent), point);
        }
        is_event_through = parent->EventThrough(target_point);
      }
    }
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

bool UIBase::IgnoreFocus() {
  if (ignore_focus_ == LynxEventPropStatus::kEnable) {
    return true;
  } else if (ignore_focus_ == LynxEventPropStatus::kDisable) {
    return false;
  }

  EventTarget* parent = this->ParentTarget();
  if (parent) {
    return parent->IgnoreFocus();
  }
  return false;
}

ConsumeSlideDirection UIBase::ConsumeSlideEvent() {
  return consume_slide_event_;
}

bool UIBase::IsInterceptGesture() {
  return gesture_status_ ==
         LynxInterceptGestureStatus::LynxInterceptGestureStateTrue;
}

bool UIBase::TouchPseudoPropagation() {
  return enable_touch_pseudo_propagation_;
}

void UIBase::OnPseudoStatusChanged(PseudoStatus pre_status,
                                   PseudoStatus current_status) {
  pseudo_status_ = current_status;
}

PseudoStatus UIBase::GetPseudoStatus() { return pseudo_status_; }

std::weak_ptr<EventTarget> UIBase::ParentLynxPageUI() {
  auto* root = context_ ? context_->Root() : nullptr;
  return root ? root->ParentLynxPageUI() : std::weak_ptr<EventTarget>();
}

void UIBase::SetParentLynxPageUI(std::weak_ptr<EventTarget> parent) {
  auto* root = context_ ? context_->Root() : nullptr;
  if (!root) {
    return;
  }
  root->SetParentLynxPageUI(std::move(parent));
}

EventTarget::LynxPageUIMap* UIBase::ChildrenLynxPageUI() {
  auto* root = context_ ? context_->Root() : nullptr;
  return root ? root->ChildrenLynxPageUI() : nullptr;
}

void UIBase::SetChildrenLynxPageUI(EventTarget::LynxPageUIMap children) {
  auto* root = context_ ? context_->Root() : nullptr;
  if (!root) {
    return;
  }
  root->SetChildrenLynxPageUI(std::move(children));
}

std::weak_ptr<EventTarget> UIBase::RootLynxPageUI() {
  EventTarget* current = this;
  while (current && !current->ParentLynxPageUI().expired()) {
    current = current->ParentLynxPageUI().lock().get();
  }
  return current ? current->WeakTarget() : std::weak_ptr<EventTarget>();
}

void UIBase::SetEventID(int64_t event_id) {
  auto* children_lynx_page_ui = ChildrenLynxPageUI();
  if (!children_lynx_page_ui) {
    return;
  }
  auto child_it = children_lynx_page_ui->find(this);
  if (child_it == children_lynx_page_ui->end()) {
    return;
  }
  auto child_lynx_page_ui = child_it->second.lock();
  if (!child_lynx_page_ui) {
    return;
  }
  auto* child_ui = static_cast<UIBase*>(child_lynx_page_ui->FirstUITarget());
  if (!child_ui || !child_ui->GetContext() ||
      !child_ui->GetContext()->GetUIOwner()) {
    return;
  }
  child_ui->GetContext()->GetUIOwner()->SetEventID(event_id);
}

void UIBase::StartEventCapture(int64_t event_id) {
  if (!context_ || !context_->GetUIOwner()) {
    return;
  }
  context_->GetUIOwner()->StartEventCapture(event_id);
}

void UIBase::OnEventCapture(bool is_catch, int64_t event_id) {
  if (is_catch) {
    auto root_lynx_page_ui = RootLynxPageUI().lock();
    if (root_lynx_page_ui) {
      root_lynx_page_ui->StartEventFire(false, event_id);
    }
    return;
  }

  auto* children_lynx_page_ui = ChildrenLynxPageUI();
  if (children_lynx_page_ui) {
    auto child_it = children_lynx_page_ui->find(this);
    if (child_it == children_lynx_page_ui->end()) {
      StartEventBubble(event_id);
      return;
    }
    auto child_lynx_page_ui = child_it->second.lock();
    if (!child_lynx_page_ui) {
      StartEventBubble(event_id);
      return;
    }
    child_lynx_page_ui->StartEventCapture(event_id);
    return;
  }
  StartEventBubble(event_id);
}

void UIBase::StartEventBubble(int64_t event_id) {
  if (!context_ || !context_->GetUIOwner()) {
    return;
  }
  context_->GetUIOwner()->StartEventBubble(event_id);
}

void UIBase::OnEventBubble(bool is_catch, int64_t event_id) {
  if (is_catch) {
    auto root_lynx_page_ui = RootLynxPageUI().lock();
    if (root_lynx_page_ui) {
      root_lynx_page_ui->StartEventFire(false, event_id);
    }
    return;
  }

  auto parent_lynx_page_ui = ParentLynxPageUI().lock();
  if (parent_lynx_page_ui) {
    parent_lynx_page_ui->StartEventBubble(event_id);
  } else {
    StartEventFire(false, event_id);
  }
}

void UIBase::StartEventFire(bool is_stop, int64_t event_id) {
  if (!context_ || !context_->GetUIOwner()) {
    return;
  }
  context_->GetUIOwner()->StartEventFire(is_stop, event_id);
}

void UIBase::OnEventFire(bool is_stop, int64_t event_id) {
  auto* children_lynx_page_ui = ChildrenLynxPageUI();
  if (!children_lynx_page_ui) {
    return;
  }
  auto child_it = children_lynx_page_ui->find(this);
  if (child_it == children_lynx_page_ui->end()) {
    return;
  }
  auto child_lynx_page_ui = child_it->second.lock();
  if (!child_lynx_page_ui) {
    return;
  }
  child_lynx_page_ui->StartEventFire(is_stop, event_id);
}

std::vector<float> UIBase::ScrollBy(float delta_x, float delta_y) {
  return std::vector<float>{0, 0, delta_x, delta_y};
}

std::vector<float> UIBase::GestureScrollBy(float delta_x, float delta_y) {
  return std::vector<float>{0, 0, delta_x, delta_y};
}

starlight::ImageRenderingType UIBase::RenderingType() {
  return rendering_type_;
}

void UIBase::SetMaskClip(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundClip(value);
}

void UIBase::SetMaskOrigin(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundOrigin(value);
}

void UIBase::SetMaskImage(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundImage(value);
}

void UIBase::SetMaskSize(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundSize(value);
}

void UIBase::SetMaskPosition(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundPosition(value);
}

void UIBase::SetMaskRepeat(const lepus::Value& value) {
  CreateOrUpdateMask();
  mask_drawable_->SetBackgroundRepeat(value);
}

void UIBase::UpdateMaskIsolation(bool enabled) {
  // Isolate this subtree so DST_IN cannot erase the parent or its siblings.
  if (enabled) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_BLEND_MODE,
        static_cast<int32_t>(ARKUI_BLEND_MODE_SRC_OVER),
        static_cast<int32_t>(BLEND_APPLY_TYPE_OFFSCREEN));
  } else {
    NodeManager::Instance().ResetAttribute(DrawNode(), NODE_BLEND_MODE);
  }
}

void UIBase::EnsureMaskOverlay() {
  // InitDrawNode registers its own overlay. Node's callback can be shared
  // with SVG content and remains registered until Destroy.
  if (!draw_node_ && !mask_overlay_registered_) {
    NodeManager::Instance().RegisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW, this);
    mask_overlay_registered_ = true;
  }
}

void UIBase::CreateOrUpdateMask() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "UIBase::CreateOrUpdateMask");
  if (!mask_drawable_) {
    EnsureMaskOverlay();
    mask_drawable_ =
        std::make_unique<BackgroundDrawable>(weak_from_this(), true);
  }
  dirty_flags_ |= kFlagMaskChanged;
}

void UIBase::SetClipPath(const lepus::Value& value) {
  basic_shape_ = std::make_unique<BasicShape>(value, context_->ScaledDensity());
  dirty_flags_ |= kFlagClipPathChanged;
}

void UIBase::SetOffsetPath(const lepus::Value& value) {
  if (value.IsNil()) {
    offset_basic_shape_.reset();
    lynx_offset_calculator_.reset();
  } else {
    offset_basic_shape_ =
        std::make_unique<BasicShape>(value, context_->ScaledDensity());
    lynx_offset_calculator_.reset();
  }
  dirty_flags_ |= kFlagOffsetChanged;
}

void UIBase::SetOffsetDistance(const lepus::Value& value) {
  float progress = value.IsNil() ? 0.0f : static_cast<float>(value.Number());
  offset_distance_ = std::clamp(progress, 0.0f, 1.0f);
  dirty_flags_ |= kFlagOffsetChanged;
}

void UIBase::SetOffsetRotate(const lepus::Value& value) {
  if (value.IsNil()) {
    offset_rotate_ = kOffsetRotateAuto;
    is_auto_offset_rotate_ = true;
    offset_rotate_angle_ = 0.f;
  } else {
    float rotate = static_cast<float>(value.Number());
    if (base::FloatsEqual(rotate, kOffsetRotateAuto)) {
      offset_rotate_ = kOffsetRotateAuto;
      is_auto_offset_rotate_ = true;
      offset_rotate_angle_ = 0.f;
    } else if (IsEncodedAutoOffsetRotate(rotate)) {
      offset_rotate_ = rotate;
      is_auto_offset_rotate_ = true;
      offset_rotate_angle_ = DecodeAutoOffsetRotateAngle(rotate);
    } else {
      offset_rotate_ = rotate;
      is_auto_offset_rotate_ = false;
      offset_rotate_angle_ = 0.f;
    }
  }
  dirty_flags_ |= kFlagOffsetChanged;
}

void UIBase::UpdateOffsetPathCacheIfNeeded() {
  if (!offset_basic_shape_) {
    lynx_offset_calculator_.reset();
    return;
  }

  // Parse BasicShape with current view size to get concrete path data.
  offset_basic_shape_->ParsePathWithParentSize(width_, height_);
  const auto& path_string = offset_basic_shape_->PathString();
  if (path_string.empty()) {
    // An empty path string means there is no valid offset-path.
    lynx_offset_calculator_.reset();
    return;
  }

  // At this stage, we only ensure that a LynxOffsetCalculator instance exists.
  // The actual path parsing and caching is handled inside
  // LynxOffsetCalculator::PointAtProgress
  if (!lynx_offset_calculator_) {
    lynx_offset_calculator_ = std::make_unique<LynxOffsetCalculator>();
  }
}

std::optional<gfx::Matrix44> UIBase::GetOffsetMatrix() const {
  // No basic shape or no calculator instance means no offset-path effect.
  if (!offset_basic_shape_ || !lynx_offset_calculator_) {
    return std::nullopt;
  }

  const auto& path_string = offset_basic_shape_->PathString();
  if (path_string.empty()) {
    return std::nullopt;
  }
  auto state_opt =
      lynx_offset_calculator_->PointAtProgress(path_string, offset_distance_);
  if (!state_opt.has_value()) {
    return std::nullopt;
  }

  const auto& state = *state_opt;
  // state.deg is the tangent angle relative to the +X axis, which matches CSS
  // offset-rotate:auto.
  float rotate = is_auto_offset_rotate_ ? state.deg + offset_rotate_angle_
                                        : offset_rotate_;
  if (is_auto_offset_rotate_) {
    rotate = std::fmod(rotate, 360.0f);
    if (rotate < 0.0f) {
      rotate += 360.0f;
    }
  }

  // Make sure the translation vector is not affected by rotation.
  // We want: v' = T * R * v (rotate around origin, then translate to path
  // point).
  gfx::Matrix44 matrix;
  matrix.setIdentity();
  matrix.preTranslate(state.x, state.y, 0);
  gfx::Matrix44 rotate_matrix;
  rotate_matrix.setRotateAboutZAxis(rotate);
  matrix.preConcat(rotate_matrix);
  return matrix;
}

void UIBase::SetPerspective(const lepus::Value& value) {
  perspective_ = std::move(value);
  dirty_flags_ |= kFlagTransformChanged;
}

void UIBase::SetBlockListEvent(const lepus::Value& value) {
  if (value.IsBool()) {
    block_list_event_ = value.Bool();
  } else if (value.IsNil()) {
    block_list_event_ = false;
  }
}

void UIBase::SetSkipRedirection(const lepus::Value& value) {
  skip_redirection_ = value.Bool();
}

void UIBase::OnListCellAppear(const std::string& item_key, UIBase* ui_list) {
  if (block_list_event_) {
    return;
  }
  for (UIBase* child : children_) {
    child->OnListCellAppear(item_key, ui_list);
  }
}

void UIBase::OnListCellDisAppear(const std::string& item_key, UIBase* ui_list,
                                 bool is_exist) {
  if (block_list_event_) {
    return;
  }
  for (UIBase* child : children_) {
    child->OnListCellDisAppear(item_key, ui_list, is_exist);
  }
}

void UIBase::OnListCellPrepareForReuse(const std::string& item_key,
                                       UIBase* ui_list) {
  if (block_list_event_) {
    return;
  }
  for (UIBase* child : children_) {
    child->OnListCellPrepareForReuse(item_key, ui_list);
  }
}

float UIBase::GetPerspectiveValue() {
  float result = 0;
  if (perspective_.IsArray()) {
    const auto& perspective_data = perspective_.Array();
    if (perspective_data->size() > 1) {
      float perspective = perspective_data->get(0).Number();
      auto unit = static_cast<starlight::PerspectiveLengthUnit>(
          perspective_data->get(1).Number());
      if (unit == starlight::PerspectiveLengthUnit::VW) {
        result = perspective / 100.0f * context_->Root()->width_;
      } else if (unit == starlight::PerspectiveLengthUnit::VH) {
        result = perspective / 100.0f * context_->Root()->height_;
      } else {
        result = perspective;
      }
    }
  }
  return result != 0 ? 1.0 / (result * kCameraDistanceNormalizationMultiplier)
                     : 0;
}

void UIBase::SetAccessibilityElement(const lepus::Value& value) {
  if (value.IsBool()) {
    accessibility_mode_ = value.Bool() ? LynxAccessibilityMode::kEnable
                                       : LynxAccessibilityMode::kDisable;
    dirty_flags_ |= kFlagAccessibilityMode;
  }
}

void UIBase::SetAccessibilityElementsHidden(const lepus::Value& value) {
  if (value.IsBool()) {
    accessibility_mode_ = value.Bool()
                              ? LynxAccessibilityMode::kDisableForDescendants
                              : LynxAccessibilityMode::kEnable;
    dirty_flags_ |= kFlagAccessibilityMode;
  }
}

void UIBase::SetAccessibilityLabel(const lepus::Value& value) {
  if (value.IsString()) {
    accessibility_label_ = value.StdString();
    dirty_flags_ |= kFlagAccessibilityLabel;
  }
}

void UIBase::SetAccessibilityDescription(const lepus::Value& value) {
  if (value.IsString()) {
    accessibility_description_ = value.StdString();
    dirty_flags_ |= kFlagAccessibilityDescription;
  } else if (value.IsNil()) {
    accessibility_description_.clear();
    dirty_flags_ |= kFlagAccessibilityDescription;
  }
}

void UIBase::SetAccessibilityId(const lepus::Value& value) {
  if (value.IsString()) {
    accessibility_id_ = value.StdString();
  }
}

void UIBase::SetPlatformAccessibilityId(const lepus::Value& value) {
  auto id = value.IsString() ? value.StdString() : std::string{};
  if (!platform_accessibility_id_) {
    if (id.empty()) {
      return;
    }
    platform_accessibility_id_ = std::make_unique<PlatformAccessibilityId>();
  }
  if (platform_accessibility_id_->value != id) {
    platform_accessibility_id_->value = std::move(id);
    dirty_flags_ |= kFlagPlatformAccessibilityId;
  }
}

void UIBase::SetCrossLanguageOption(const lepus::Value& value) {
  if (value.IsBool() &&
      !SetCrossLanguageAttributeAccess(DrawNode(), value.Bool())) {
    LOGE("Failed to set cross-language attribute access");
  }
}

ArkUI_NodeType UIBase::GetAccessibilityType(const std::string& traits) {
  if (traits == "text") {
    return ARKUI_NODE_TEXT;
  }
  if (traits == "image") {
    return ARKUI_NODE_IMAGE;
  }
  if (traits == "button") {
    return ARKUI_NODE_BUTTON;
  }
  return ARKUI_NODE_CUSTOM;
}

void UIBase::SetAccessibilityTraits(const lepus::Value& value) {
  if (value.IsString()) {
    accessibility_traits_ = value.StdString();
    dirty_flags_ |= kFlagAccessibilityTraits;
  }
}

void UIBase::SetAccessibilityExclusiveFocus(const lepus::Value& value) {
  if (value.IsBool()) {
    context_->GetUIOwner()->AddOrRemoveUIFromExclusiveSet(Sign(), value.Bool());
    dirty_flags_ |= kFlagAccessibilityExclusive;
  }
}

bool UIBase::IsImportantForAccessibility() {
  if (accessibility_mode_ != LynxAccessibilityMode::kEnable) {
    return false;
  }
  if (context_->GetUIOwner()->HasAccessibilityExclusiveUI()) {
    UIBase* parent = parent_;
    while (parent) {
      if (context_->GetUIOwner()->ContainAccessibilityExclusiveUI(
              parent->Sign())) {
        return true;
      }
      parent = parent->parent_;
    }
    return false;
  }
  return true;
}

bool UIBase::IsUserInteractionEnabledInHierarchy() const {
  // Accessibility clicks bypass HitTest. Check the current interaction state
  // of the target and its ancestors at dispatch time.
  for (const auto* ui = this; ui; ui = ui->Parent()) {
    if (!ui->user_interaction_enabled_) {
      return false;
    }
  }
  return true;
}

const char* UIBase::GetAccessibilityClickEventName() const {
  // Prefer tap when both handlers are bound so each activation fires once.
  if (HasResponseChainEvent(TouchEvent::TAP)) {
    return TouchEvent::TAP;
  }
  if (HasResponseChainEvent(TouchEvent::CLICK)) {
    return TouchEvent::CLICK;
  }
  return nullptr;
}

void UIBase::UpdateAccessibilityClick(bool accessible) {
  if (!NeedsAccessibilityClickWorkaround(node_type_)) {
    return;
  }

  // Expose CLICK on the draw node only when this UI is accessible and has
  // its own tap or click handler.
  auto* node =
      accessible && GetAccessibilityClickEventName() ? DrawNode() : nullptr;
  // No update is needed if the node is unchanged or both handles are null.
  if (node == accessibility_click_node_) {
    return;
  }

  auto& manager = NodeManager::Instance();
  // Remove the callback and action from the old node before moving CLICK
  // to a new draw node or disabling it altogether.
  if (auto* old = accessibility_click_node_) {
    accessibility_click_node_ = nullptr;
    manager.UnregisterNodeEvent(old, NODE_ON_ACCESSIBILITY_ACTIONS);
    manager.ResetAttribute(old, NODE_ACCESSIBILITY_ACTIONS);
    if (old != Node()) {
      manager.RemoveNodeEventReceiver(old, UIBase::EventReceiver);
    }
  }

  // Listen only for accessibility actions so ordinary touches stay on their
  // existing path. EventReceiver uses userData to identify the activated UI
  // without hit testing.
  if (!node ||
      !manager.RegisterNodeEvent(node, NODE_ON_ACCESSIBILITY_ACTIONS, this)) {
    return;
  }

  // Roll back the callback if ArkUI fails to expose the CLICK action.
  ArkUI_NumberValue action{.u32 = ARKUI_ACCESSIBILITY_ACTION_CLICK};
  ArkUI_AttributeItem item{.value = &action, .size = 1};
  if (!manager.SetAttribute(node, NODE_ACCESSIBILITY_ACTIONS, &item)) {
    manager.UnregisterNodeEvent(node, NODE_ON_ACCESSIBILITY_ACTIONS);
    return;
  }
  if (node != Node()) {
    // InitNode already added the receiver to the content node.
    manager.AddNodeEventReceiver(node, UIBase::EventReceiver);
  }
  accessibility_click_node_ = node;
}

bool UIBase::HandleAccessibilityAction(ArkUI_NodeEvent* event) {
  // A null handle leaves all events to OnNodeEvent. When CLICK moves to the
  // outer draw node, both nodes share the same UIBase as userData. Check the
  // source handle to ignore stale actions from the old node.
  if (!accessibility_click_node_ ||
      OH_ArkUI_NodeEvent_GetEventType(event) != NODE_ON_ACCESSIBILITY_ACTIONS ||
      accessibility_click_node_ != OH_ArkUI_NodeEvent_GetNodeHandle(event)) {
    return false;
  }

  auto* data = OH_ArkUI_NodeEvent_GetNodeComponentEvent(event);
  auto* owner = context_->GetUIOwner();
  if (owner && data && data->data[0].u32 == ARKUI_ACCESSIBILITY_ACTION_CLICK &&
      IsImportantForAccessibility() && IsUserInteractionEnabledInHierarchy()) {
    if (const auto* event_name = GetAccessibilityClickEventName()) {
      owner->GetEventDispatcher()->DispatchAccessibilityTap(this, event_name);
    }
  }
  // Consume actions from the registered node even when dispatch is blocked.
  return true;
}

void UIBase::ResetAccessibilityAttrs() {
  const bool important = IsImportantForAccessibility();
  UpdateAccessibilityClick(important);
  if (important) {
    if (accessibility_status_ == LynxAccessibilityStatus::kFocus &&
        (dirty_flags_ &
         (kFlagAccessibilityMode | kFlagAccessibilityLabel |
          kFlagAccessibilityTraits | kFlagAccessibilityDescription)) == 0) {
      return;
    }
    accessibility_status_ = LynxAccessibilityStatus::kFocus;
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_ACCESSIBILITY_MODE,
        static_cast<int>(accessibility_mode_));
    std::string label = GetAccessibilityLabel();
    if (!label.empty()) {
      ArkUI_AttributeItem item = {.string = label.c_str()};
      NodeManager::Instance().SetAttribute(DrawNode(), NODE_ACCESSIBILITY_TEXT,
                                           &item);
    }
    if (!accessibility_description_.empty()) {
      ArkUI_AttributeItem item = {.string = accessibility_description_.c_str()};
      NodeManager::Instance().SetAttribute(
          DrawNode(), NODE_ACCESSIBILITY_DESCRIPTION, &item);
    } else {
      NodeManager::Instance().ResetAttribute(DrawNode(),
                                             NODE_ACCESSIBILITY_DESCRIPTION);
    }
    ArkUI_NodeType type = GetAccessibilityType(accessibility_traits_);
    if (type != ARKUI_NODE_CUSTOM) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_ACCESSIBILITY_ROLE, static_cast<int>(type));
    }
  } else {
    if (accessibility_status_ == LynxAccessibilityStatus::kDisable) {
      return;
    }
    accessibility_status_ = LynxAccessibilityStatus::kDisable;
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_ACCESSIBILITY_MODE,
        static_cast<int>(LynxAccessibilityMode::kDisable));
    NodeManager::Instance().ResetAttribute(DrawNode(), NODE_ACCESSIBILITY_TEXT);
    NodeManager::Instance().ResetAttribute(DrawNode(),
                                           NODE_ACCESSIBILITY_DESCRIPTION);
  }
  dirty_flags_ &= ~kFlagAccessibilityMode;
  dirty_flags_ &= ~kFlagAccessibilityLabel;
  dirty_flags_ &= ~kFlagAccessibilityTraits;
  dirty_flags_ &= ~kFlagAccessibilityDescription;
}

void UIBase::OnNodeReadyForAccessibility() {
  if ((dirty_flags_ & kFlagAccessibilityExclusive) != 0) {
    dirty_flags_ &= ~kFlagAccessibilityExclusive;
    context_->GetUIOwner()->ResetAccessibilityAttrs();
    return;
  }

  if ((dirty_flags_ & kFlagAccessibilityMode) != 0) {
    if (accessibility_mode_ != LynxAccessibilityMode::kEnable) {
      UpdateAccessibilityClick(false);
      accessibility_status_ = LynxAccessibilityStatus::kDisable;
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_ACCESSIBILITY_MODE,
          static_cast<int>(accessibility_mode_));
      return;
    }
    if (!IsImportantForAccessibility()) {
      UpdateAccessibilityClick(false);
      return;
    }
    accessibility_status_ = LynxAccessibilityStatus::kFocus;
    NodeManager::Instance().SetAttributeWithNumberValue(
        DrawNode(), NODE_ACCESSIBILITY_MODE,
        static_cast<int>(accessibility_mode_));
  }
  // For exclusive UI, do nothing
  if (accessibility_status_ != LynxAccessibilityStatus::kFocus) {
    return;
  }
  if (dirty_flags_ & (kFlagAccessibilityMode | kFlagAccessibilityClick)) {
    UpdateAccessibilityClick(true);
  }
  if ((accessibility_mode_ == LynxAccessibilityMode::kEnable) &&
      (dirty_flags_ & kFlagAccessibilityLabel) != 0) {
    std::string label = GetAccessibilityLabel();
    if (!label.empty()) {
      ArkUI_AttributeItem item = {.string = label.c_str()};
      NodeManager::Instance().SetAttribute(DrawNode(), NODE_ACCESSIBILITY_TEXT,
                                           &item);
    }
  }
  if ((accessibility_mode_ == LynxAccessibilityMode::kEnable) &&
      (dirty_flags_ &
       (kFlagAccessibilityDescription | kFlagAccessibilityMode)) != 0) {
    if (!accessibility_description_.empty()) {
      ArkUI_AttributeItem item = {.string = accessibility_description_.c_str()};
      NodeManager::Instance().SetAttribute(
          DrawNode(), NODE_ACCESSIBILITY_DESCRIPTION, &item);
    } else {
      NodeManager::Instance().ResetAttribute(DrawNode(),
                                             NODE_ACCESSIBILITY_DESCRIPTION);
    }
  }
  if ((accessibility_mode_ == LynxAccessibilityMode::kEnable) &&
      (dirty_flags_ & kFlagAccessibilityTraits) != 0) {
    ArkUI_NodeType type = GetAccessibilityType(accessibility_traits_);
    if (type != ARKUI_NODE_CUSTOM) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_ACCESSIBILITY_ROLE, static_cast<int>(type));
    }
  }
}

void UIBase::SetAccessibilityLabelDirtyFlag() {
  if (accessibility_label_.empty()) {
    dirty_flags_ |= kFlagAccessibilityLabel;
  }
}

void UIBase::InitAccessibilityAttrs(LynxAccessibilityMode mode,
                                    const std::string& traits) {
  accessibility_mode_ = mode;
  accessibility_traits_ = traits;
  dirty_flags_ |= kFlagAccessibilityMode;
  dirty_flags_ |= kFlagAccessibilityTraits;
}

void UIBase::TakeScreenshot(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  LynxUIScreenshotHelper::TakeScreenshotForNode(
      context_->GetNapiEnv(), DrawNode(), args, std::move(callback));
}

void UIBase::OnResourceLoadCallback(const lepus::Value& value) {
  if (context_ && context_->GetUIOwner()) {
    context_->GetUIOwner()->OnResourceLoadCallback(value);
  }
}

float UIBase::GetArkUIProperty(AnimationProperty type) const {
  switch (type) {
    case AnimationProperty::kOpacity: {
      float opacity{1.f};
      NodeManager::Instance().GetAttributeValues(DrawNode(), NODE_OPACITY,
                                                 &opacity);
      return opacity;
    }
    case AnimationProperty::kTranslateX:
    case AnimationProperty::kTranslateY:
    case AnimationProperty::kTranslateZ: {
      float trans[3] = {0.f};
      NodeManager::Instance().GetAttributeValues(
          DrawNode(), NODE_TRANSLATE, &trans[0], &trans[1], &trans[2]);
      return trans[static_cast<int>(type) -
                   static_cast<int>(AnimationProperty::kTranslateX)];
    }
    case AnimationProperty::kRotateX:
    case AnimationProperty::kRotateY:
    case AnimationProperty::kRotateZ: {
      float angles[4] = {0.f};
      NodeManager::Instance().GetAttributeValues(DrawNode(), NODE_ROTATE_ANGLE,
                                                 &angles[0], &angles[1],
                                                 &angles[2], &angles[3]);
      return angles[static_cast<int>(type) -
                    static_cast<int>(AnimationProperty::kRotateX)];
    }
    case AnimationProperty::kScaleX:
    case AnimationProperty::kScaleY: {
      float scales[2] = {1.f, 1.f};
      NodeManager::Instance().GetAttributeValues(DrawNode(), NODE_SCALE,
                                                 &scales[0], &scales[1]);
      return scales[static_cast<int>(type) -
                    static_cast<int>(AnimationProperty::kScaleX)];
    }
    default:
      return 0.f;
  }
}

void UIBase::SetAnimationProperty(AnimationProperty type, float value) {
  switch (type) {
    case AnimationProperty::kOpacity:
      NodeManager::Instance().SetAttributeWithNumberValue(DrawNode(),
                                                          NODE_OPACITY, value);
      break;
    case AnimationProperty::kTranslateX:
    case AnimationProperty::kTranslateY:
    case AnimationProperty::kTranslateZ: {
      float trans[3] = {0.f};
      NodeManager::Instance().GetAttributeValues(
          DrawNode(), NODE_TRANSLATE_WITH_PERCENT, &trans[0], &trans[1],
          &trans[2]);
      trans[static_cast<int>(type) -
            static_cast<int>(AnimationProperty::kTranslateX)] = value;
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_TRANSLATE, trans[0], trans[1], trans[2]);
    } break;
    case AnimationProperty::kRotateX:
    case AnimationProperty::kRotateY:
    case AnimationProperty::kRotateZ: {
      float angles[4] = {0.f, 0.f, 0.f, 0.f};
      NodeManager::Instance().GetAttributeValues(DrawNode(), NODE_ROTATE_ANGLE,
                                                 &angles[0], &angles[1],
                                                 &angles[2], &angles[3]);
      angles[static_cast<int>(type) -
             static_cast<int>(AnimationProperty::kRotateX)] = value;
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_ROTATE_ANGLE, angles[0], angles[1], angles[2],
          angles[3]);
    } break;
    case AnimationProperty::kScaleX:
    case AnimationProperty::kScaleY: {
      float scales[2] = {1.f, 1.f};
      NodeManager::Instance().GetAttributeValues(DrawNode(), NODE_SCALE,
                                                 &scales[0], &scales[1]);
      scales[static_cast<int>(type) -
             static_cast<int>(AnimationProperty::kScaleX)] = value;
      NodeManager::Instance().SetAttributeWithNumberValue(
          DrawNode(), NODE_SCALE, scales[0], scales[1]);
    }
    default:
      break;
  }
}

void UIBase::SendAnimationEvent(const char* event, const std::string& name) {
  if (std::find(events_.begin(), events_.end(), event) == events_.end()) {
    return;
  }
  auto ret = lepus::Dictionary::Create();
  ret->SetValue("animation_type", "keyframe-animation");
  ret->SetValue("animation_name", name);
  CustomEvent custom_event = {sign_, event, "detail", lepus_value(ret)};
  context_->SendEvent(custom_event);
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

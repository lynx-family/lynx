// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/input_request_handler.h"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "devtool/base_devtool/native/public/cdp_param_utils.h"
#include "devtool/lynx_devtool/agent/devtool_platform_facade.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/base/mouse_event.h"
#include "devtool/lynx_devtool/input/input_event_target.h"
#include "devtool/lynx_devtool/input/synthetic_gesture_controller.h"
#include "devtool/lynx_devtool/input/synthetic_tap_gesture.h"
#include "devtool/lynx_devtool/input/synthetic_touch_pinch_gesture.h"
#include "devtool/lynx_devtool/input/synthetic_touch_scroll_gesture.h"

namespace lynx {
namespace devtool {

namespace {

// Android MotionEvent accepts pointer IDs from 0 to 31.
constexpr int kMaxDispatchTouchPointId = 31;
constexpr char kTouchCoordinateError[] =
    "Could not convert legacy touch coordinates";
constexpr int kDefaultTapDurationMs = 50;
constexpr int kDefaultTapCount = 1;
constexpr int kMaxSyntheticTapCount = 200;
constexpr int64_t kMaxSyntheticTapSequenceDurationMs = 10000;
constexpr int kDefaultPinchRelativeSpeed = 800;
constexpr int kRequiredPinchTouchPoints = 2;
constexpr double kMaxSyntheticScrollDurationUs = 10000000;

bool ConvertGesturePoint(DevToolPlatformFacade& platform_facade,
                         const std::shared_ptr<CDPResponder>& responder,
                         float& x, float& y) {
  double target_x = x;
  double target_y = y;
  constexpr double kMaxCoordinate = std::numeric_limits<float>::max();
  if (!platform_facade.ConvertLegacyTouchPoint(target_x, target_y) ||
      !std::isfinite(target_x) || std::abs(target_x) > kMaxCoordinate ||
      !std::isfinite(target_y) || std::abs(target_y) > kMaxCoordinate) {
    if (responder) {
      responder->SendError(CDPErrorCode::ServerError, kTouchCoordinateError);
    }
    return false;
  }
  x = static_cast<float>(target_x);
  y = static_cast<float>(target_y);
  return true;
}

bool HasFiniteScrollPath(
    const input::SyntheticTouchScrollGestureParams& gesture) {
  const float end_x = gesture.x + gesture.x_distance;
  const float end_y = gesture.y + gesture.y_distance;
  return std::isfinite(end_x) && std::isfinite(end_y) &&
         std::isfinite(end_x - gesture.x_overscroll) &&
         std::isfinite(end_y - gesture.y_overscroll);
}

std::string ButtonFromButtons(int buttons) {
  if ((buttons & 1) != 0) {
    return "left";
  }
  if ((buttons & 2) != 0) {
    return "right";
  }
  if ((buttons & 4) != 0) {
    return "middle";
  }
  if ((buttons & 8) != 0) {
    return "back";
  }
  if ((buttons & 16) != 0) {
    return "forward";
  }
  return "none";
}

class TapGestureResponse {
 public:
  TapGestureResponse(std::shared_ptr<CDPResponder> responder, int tap_count)
      : responder_(std::move(responder)), remaining_(tap_count) {}

  void OnGestureResult(input::SyntheticGestureResult result) {
    if (responded_) {
      return;
    }
    if (result != input::SyntheticGestureResult::kDone) {
      responded_ = true;
      responder_->SendError(CDPErrorCode::ServerError,
                            "Input.synthesizeTapGesture failed");
      return;
    }
    if (--remaining_ == 0) {
      responded_ = true;
      responder_->SendSuccess();
    }
  }

 private:
  std::shared_ptr<CDPResponder> responder_;
  int remaining_;
  bool responded_{false};
};

const char* SourceTypeToString(input::PointerSourceType source_type) {
  switch (source_type) {
    case input::PointerSourceType::kDefault:
      return "default";
    case input::PointerSourceType::kTouch:
      return "touch";
    case input::PointerSourceType::kMouse:
      return "mouse";
  }
  return "unknown";
}

bool ParseGestureSourceType(const Json::Value& params,
                            input::PointerSourceType& source_type) {
  if (!params.isMember("gestureSourceType") ||
      params["gestureSourceType"].isNull()) {
    source_type = input::PointerSourceType::kDefault;
    return true;
  }
  if (!params["gestureSourceType"].isString()) {
    return false;
  }

  const std::string value = params["gestureSourceType"].asString();
  if (value == "default") {
    source_type = input::PointerSourceType::kDefault;
  } else if (value == "touch") {
    source_type = input::PointerSourceType::kTouch;
  } else if (value == "mouse") {
    source_type = input::PointerSourceType::kMouse;
  } else {
    return false;
  }
  return true;
}

struct ValidatedTapGesture {
  std::shared_ptr<input::InputEventTarget> target;
  float x = 0.f;
  float y = 0.f;
  int duration_ms = kDefaultTapDurationMs;
  int tap_count = kDefaultTapCount;
  input::PointerSourceType source_type = input::PointerSourceType::kDefault;
};

bool IsValidTapGesture(
    const Json::Value& params,
    const std::shared_ptr<DevToolPlatformFacade>& platform_facade,
    ValidatedTapGesture& gesture, CDPErrorCode& error_code,
    std::string& error_message) {
  if (!params.isObject() || !ReadFiniteFloatParam(params["x"], gesture.x) ||
      !ReadFiniteFloatParam(params["y"], gesture.y)) {
    error_code = CDPErrorCode::InvalidParams;
    error_message = "Invalid params: expected finite numeric x and y";
    return false;
  }

  if (!platform_facade) {
    error_code = CDPErrorCode::ServerError;
    error_message = "Input target is unavailable";
    return false;
  }

  gesture.target = platform_facade->GetInputEventTarget();
  if (!gesture.target) {
    error_code = CDPErrorCode::ServerError;
    error_message = "Not implemented: Input.synthesizeTapGesture";
    return false;
  }

  if (!ParseGestureSourceType(params, gesture.source_type)) {
    error_code = CDPErrorCode::InvalidParams;
    error_message =
        "Invalid params: expected gestureSourceType default, touch, or mouse";
    return false;
  }

  const auto capabilities = gesture.target->GetPointerCapabilities();
  if (gesture.source_type == input::PointerSourceType::kDefault) {
    gesture.source_type = capabilities.default_source_type;
  }
  if (gesture.source_type == input::PointerSourceType::kDefault ||
      !capabilities.Supports(gesture.source_type)) {
    error_code = CDPErrorCode::ServerError;
    error_message =
        std::string("Not implemented: Input.synthesizeTapGesture source ") +
        SourceTypeToString(gesture.source_type);
    return false;
  }

  if (params.isMember("duration")) {
    if (!ReadIntParam(params["duration"], gesture.duration_ms) ||
        gesture.duration_ms < 0) {
      error_code = CDPErrorCode::InvalidParams;
      error_message = "Invalid params: duration must be a non-negative integer";
      return false;
    }
  }
  if (params.isMember("tapCount")) {
    if (!ReadIntParam(params["tapCount"], gesture.tap_count) ||
        gesture.tap_count < 0) {
      error_code = CDPErrorCode::InvalidParams;
      error_message = "Invalid params: tapCount must be a non-negative integer";
      return false;
    }
  }

  if (gesture.tap_count > kMaxSyntheticTapCount) {
    error_code = CDPErrorCode::InvalidParams;
    error_message = "Invalid params: tapCount exceeds 200";
    return false;
  }
  const int64_t sequence_duration_ms =
      static_cast<int64_t>(gesture.duration_ms) * gesture.tap_count;
  if (sequence_duration_ms > kMaxSyntheticTapSequenceDurationMs) {
    error_code = CDPErrorCode::InvalidParams;
    error_message = "Invalid params: tap sequence duration exceeds 10000 ms";
    return false;
  }
  return true;
}

struct ValidatedPinchGesture {
  std::shared_ptr<input::InputEventTarget> target;
  float x = 0.f;
  float y = 0.f;
  float scale_factor = 1.f;
  int relative_speed = kDefaultPinchRelativeSpeed;
  input::PointerSourceType source_type = input::PointerSourceType::kDefault;
};

bool IsValidPinchGesture(
    const Json::Value& params,
    const std::shared_ptr<DevToolPlatformFacade>& platform_facade,
    ValidatedPinchGesture& gesture, CDPErrorCode& error_code,
    std::string& error_message) {
  if (!params.isObject() || !ReadFiniteFloatParam(params["x"], gesture.x) ||
      !ReadFiniteFloatParam(params["y"], gesture.y)) {
    error_code = CDPErrorCode::InvalidParams;
    error_message = "Invalid params: expected finite numeric x and y";
    return false;
  }
  if (!ReadFiniteFloatParam(params["scaleFactor"], gesture.scale_factor) ||
      gesture.scale_factor <= 0.f) {
    error_code = CDPErrorCode::InvalidParams;
    error_message =
        "Invalid params: scaleFactor must be a finite positive number";
    return false;
  }
  if (params.isMember("relativeSpeed")) {
    if (!ReadIntParam(params["relativeSpeed"], gesture.relative_speed) ||
        gesture.relative_speed <= 0) {
      error_code = CDPErrorCode::InvalidParams;
      error_message =
          "Invalid params: relativeSpeed must be a positive integer";
      return false;
    }
  }

  if (!platform_facade) {
    error_code = CDPErrorCode::ServerError;
    error_message = "Input target is unavailable";
    return false;
  }

  gesture.target = platform_facade->GetInputEventTarget();
  if (!gesture.target) {
    error_code = CDPErrorCode::ServerError;
    error_message = "Not implemented: Input.synthesizePinchGesture";
    return false;
  }

  if (!ParseGestureSourceType(params, gesture.source_type)) {
    error_code = CDPErrorCode::InvalidParams;
    error_message =
        "Invalid params: expected gestureSourceType default, touch, or mouse";
    return false;
  }

  const auto capabilities = gesture.target->GetPointerCapabilities();
  if (gesture.source_type == input::PointerSourceType::kDefault) {
    gesture.source_type = capabilities.default_source_type;
  }

  // Pinch is dispatched per resolved source type. Only the touch (touchscreen)
  // variant is implemented today. A mouse/touchpad pinch (gestureSourceType
  // "mouse") is a distinct event model -- a single cursor plus ctrl-modified
  // wheel deltas -- so it is intentionally kept as an additive seam rather than
  // folded into the two-finger path.
  switch (gesture.source_type) {
    case input::PointerSourceType::kTouch:
      if (!capabilities.Supports(input::PointerSourceType::kTouch)) {
        break;
      }
      if (capabilities.max_touch_points < kRequiredPinchTouchPoints) {
        error_code = CDPErrorCode::ServerError;
        error_message =
            "Not implemented: Input.synthesizePinchGesture requires two touch "
            "points";
        return false;
      }
      return true;
    case input::PointerSourceType::kMouse:
      // To light this up: build a SyntheticTouchpadPinchGesture that emits a
      // single cursor with ctrl-modified PointerEventType::kScroll deltas, and
      // gate it on a dedicated scroll/wheel-zoom capability (not
      // supports_mouse, which is a click capability). No change to the touch
      // path above.
      break;
    case input::PointerSourceType::kDefault:
      break;
  }
  error_code = CDPErrorCode::ServerError;
  error_message =
      std::string("Not implemented: Input.synthesizePinchGesture source ") +
      SourceTypeToString(gesture.source_type);
  return false;
}

bool IsValidScrollGesture(
    const Json::Value& params,
    const std::shared_ptr<DevToolPlatformFacade>& platform_facade,
    input::SyntheticTouchScrollGestureParams& gesture, CDPErrorCode& error_code,
    std::string& error_message) {
  error_code = CDPErrorCode::InvalidParams;
  if (!params.isObject() || !ReadFiniteFloatParam(params["x"], gesture.x) ||
      !ReadFiniteFloatParam(params["y"], gesture.y)) {
    error_message = "Invalid params: expected finite numeric x and y";
    return false;
  }
  const std::pair<const char*, float*> distances[] = {
      {"xDistance", &gesture.x_distance},
      {"yDistance", &gesture.y_distance},
      {"xOverscroll", &gesture.x_overscroll},
      {"yOverscroll", &gesture.y_overscroll}};
  for (const auto& distance : distances) {
    if (params.isMember(distance.first) &&
        !ReadFiniteFloatParam(params[distance.first], *distance.second)) {
      error_message = std::string("Invalid params: ") + distance.first +
                      " must be a finite number";
      return false;
    }
  }
  if (params.isMember("speed") &&
      (!ReadIntParam(params["speed"], gesture.speed) || gesture.speed <= 0)) {
    error_message = "Invalid params: speed must be a positive integer";
    return false;
  }
  if (params.isMember("preventFling")) {
    if (!params["preventFling"].isBool()) {
      error_message = "Invalid params: preventFling must be a boolean";
      return false;
    }
    gesture.prevent_fling = params["preventFling"].asBool();
  }
  if (params.isMember("repeatCount") &&
      (!ReadIntParam(params["repeatCount"], gesture.repeat_count) ||
       gesture.repeat_count < 0)) {
    error_message =
        "Invalid params: repeatCount must be a non-negative integer";
    return false;
  }
  if (params.isMember("repeatDelayMs") &&
      (!ReadIntParam(params["repeatDelayMs"], gesture.repeat_delay_ms) ||
       gesture.repeat_delay_ms < 0)) {
    error_message =
        "Invalid params: repeatDelayMs must be a non-negative integer";
    return false;
  }
  if (params.isMember("interactionMarkerName") &&
      !params["interactionMarkerName"].isString()) {
    error_message = "Invalid params: interactionMarkerName must be a string";
    return false;
  }
  // Validate arithmetic before constructing a gesture with integer durations.
  if (input::SyntheticTouchScrollGesture::TotalDurationUs(gesture) >
      kMaxSyntheticScrollDurationUs) {
    error_message = "Invalid params: scroll sequence duration exceeds 10000 ms";
    return false;
  }
  if (!HasFiniteScrollPath(gesture)) {
    error_message = "Invalid params: scroll coordinates overflow";
    return false;
  }

  input::PointerSourceType source_type;
  if (!ParseGestureSourceType(params, source_type)) {
    error_message =
        "Invalid params: expected gestureSourceType default, touch, or mouse";
    return false;
  }
  error_code = CDPErrorCode::ServerError;
  if (!params.get("interactionMarkerName", "").asString().empty()) {
    error_message =
        "Not implemented: Input.synthesizeScrollGesture interaction markers";
    return false;
  }
  if (!platform_facade) {
    error_message = "Input target is unavailable";
    return false;
  }
  const auto target = platform_facade->GetInputEventTarget();
  if (!target) {
    error_message = "Not implemented: Input.synthesizeScrollGesture";
    return false;
  }
  const auto capabilities = target->GetPointerCapabilities();
  if (source_type == input::PointerSourceType::kDefault) {
    source_type = capabilities.default_source_type;
  }
  if (source_type != input::PointerSourceType::kTouch ||
      !capabilities.Supports(source_type) ||
      capabilities.max_touch_points < 1) {
    error_message =
        std::string("Not implemented: Input.synthesizeScrollGesture source ") +
        SourceTypeToString(source_type);
    return false;
  }
  return true;
}

}  // namespace

InputRequestHandler::InputRequestHandler(
    const std::weak_ptr<LynxDevToolMediator>& devtool_mediator)
    : devtool_mediator_wp_(devtool_mediator) {}

InputRequestHandler::~InputRequestHandler() = default;

void InputRequestHandler::SetDevToolPlatformFacade(
    const std::shared_ptr<DevToolPlatformFacade>& devtool_platform_facade) {
  devtool_platform_facade_ = devtool_platform_facade;
}

void InputRequestHandler::Reset(const DevToolPlatformFacade* facade) {
  const auto target = facade ? facade->GetInputEventTarget() : nullptr;
  CancelActiveTouches(target.get());
  synthetic_gesture_controller_.reset();
}

void InputRequestHandler::EmulateTouchFromMouseEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  if (!devtool_platform_facade_) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input target is unavailable");
    return;
  }
  // TODO(devtool): MouseEvent is a legacy input model. Consider migrating this
  // handler onto the pointer-event pipeline used by SynthesizeTapGesture, which
  // models pointer source types explicitly and validates its parameters.
  auto input = std::make_shared<MouseEvent>();
  input->button_ = params["button"].asString();
  input->click_count_ = params["clickCount"].asInt();
  input->delta_x_ = params["deltaX"].asFloat();
  input->delta_y_ = params["deltaY"].asFloat();
  input->modifiers_ = params["modifiers"].asInt();
  input->type_ = params["type"].asString();
  input->x_ = params["x"].asInt();
  input->y_ = params["y"].asInt();
  if (!devtool_platform_facade_->EmulateTouch(input)) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Touch emulation is unavailable for this target");
    return;
  }
  responder->SendSuccess();
}

void InputRequestHandler::DispatchMouseEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  if (!devtool_platform_facade_) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input target is unavailable");
    return;
  }
  auto input = std::make_shared<MouseEvent>();
  input->button_ = params.get("button", "none").asString();
  if (input->button_ == "none" && params.isMember("buttons")) {
    input->button_ = ButtonFromButtons(params["buttons"].asInt());
  }
  input->click_count_ = params.get("clickCount", 0).asInt();
  input->delta_x_ = params.get("deltaX", 0).asFloat();
  input->delta_y_ = params.get("deltaY", 0).asFloat();
  input->modifiers_ = params.get("modifiers", 0).asInt();
  input->type_ = params["type"].asString();
  input->x_ = params["x"].asInt();
  input->y_ = params["y"].asInt();
  devtool_platform_facade_->EmulateMouse(input);
  responder->SendSuccess();
}

std::size_t InputRequestHandler::TouchPoints::Find(int32_t id) const {
  std::size_t index = 0;
  while (index < count && points[index].id != id) {
    ++index;
  }
  return index;
}

bool InputRequestHandler::TouchPoints::Inject(input::InputEventTarget& target,
                                              input::PointerEventType type,
                                              int32_t action_pointer_id) const {
  // Build the platform's vector only when dispatching a native event.
  input::PointerEvent event{
      input::PointerSourceType::kTouch, type,
      std::vector<input::Pointer>(points.data(), points.data() + count),
      action_pointer_id};
  if (type == input::PointerEventType::kDown) {
    event.buttons = input::kPrimaryButton;
  }
  return target.InjectPointerEvent(event);
}

const char* InputRequestHandler::ParseDispatchTouchEvent(
    const Json::Value& params, input::PointerEventType& type,
    TouchPoints& request) {
  using input::PointerEventType;
  const char* begin;
  const char* end;
  if (!params.isObject() || !params["type"].getString(&begin, &end)) {
    return "Invalid params: expected a touch event type";
  }
  const std::string_view name(begin, end - begin);
  if (name == "touchStart") {
    type = PointerEventType::kDown;
  } else if (name == "touchMove") {
    type = PointerEventType::kMove;
  } else if (name == "touchEnd") {
    type = PointerEventType::kUp;
  } else if (name == "touchCancel") {
    type = PointerEventType::kCancel;
  } else {
    return "Invalid params: expected touchStart, touchMove, touchEnd, or "
           "touchCancel";
  }

  const auto& points = params["touchPoints"];
  const auto count = points.size();
  if (!points.isArray() || count > request.points.size() ||
      (type == PointerEventType::kCancel
           ? count != 0
           : type != PointerEventType::kUp && count == 0)) {
    return "Invalid params: invalid touchPoints for this event type";
  }

  bool explicit_ids = false;
  constexpr std::string_view kId = "id";
  for (Json::ArrayIndex i = 0; i < count; ++i) {
    const auto& point = points[i];
    auto& pointer = request.points[i];
    if (!point.isObject() || !ReadFiniteFloatParam(point["x"], pointer.x) ||
        !ReadFiniteFloatParam(point["y"], pointer.y)) {
      return "Invalid params: touch points require finite numeric x and y";
    }
    const auto* id_value = point.find(kId.data(), kId.data() + kId.size());
    const bool has_id = id_value != nullptr;
    if (i != 0 && has_id != explicit_ids) {
      return "Invalid params: all or none of the touch points must supply ids";
    }
    explicit_ids = has_id;
    double id = i;
    if ((has_id && !ReadFiniteNumberParam(*id_value, id)) || id < 0 ||
        id > kMaxDispatchTouchPointId) {
      return "Invalid params: touch point ids must be unique integers 0..31";
    }
    pointer.id = static_cast<int32_t>(id);
    if (id != pointer.id || (i != 0 && request.points[0].id == pointer.id)) {
      return "Invalid params: touch point ids must be unique integers 0..31";
    }
  }
  request.count = count;
  return nullptr;
}

void InputRequestHandler::DispatchTouchEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  const auto result = DispatchTouchEventImpl(params);
  if (result.error) {
    responder->SendError(result.code, result.error);
  } else {
    responder->SendSuccess();
  }
}

InputRequestHandler::TouchDispatchResult
InputRequestHandler::DispatchTouchEventImpl(const Json::Value& params) {
  using input::PointerEventType;
  PointerEventType type;
  TouchPoints request;
  if (const char* error = ParseDispatchTouchEvent(params, type, request)) {
    return {error};
  }

  const auto target = devtool_platform_facade_
                          ? devtool_platform_facade_->GetInputEventTarget()
                          : nullptr;
  const auto capabilities =
      target ? target->GetPointerCapabilities() : input::PointerCapabilities{};
  if (!capabilities.supports_touch || capabilities.max_touch_points <= 0) {
    CancelActiveTouches(target.get());
    return {"Touch input is unavailable for this target",
            CDPErrorCode::ServerError};
  }
  DiscardCanceledTouches(target.get());
  if (synthetic_gesture_controller_ &&
      synthetic_gesture_controller_->HasPendingGestures()) {
    return {"A synthetic gesture is in progress", CDPErrorCode::ServerError};
  }
  if (type != PointerEventType::kDown && active_touch_points_.count == 0) {
    return {"Invalid params: send touchStart first"};
  }
  if (type == PointerEventType::kDown || type == PointerEventType::kMove) {
    std::size_t active_count = request.count;
    for (std::size_t i = 0; i < active_touch_points_.count; ++i) {
      if (request.Find(active_touch_points_.points[i].id) == request.count) {
        ++active_count;
      }
    }
    if (active_count > request.points.size()) {
      return {"Invalid params: at most two touch points can be active"};
    }
    if (active_count >
        static_cast<std::size_t>(capabilities.max_touch_points)) {
      return {"Too many touch points for this target",
              CDPErrorCode::ServerError};
    }
  }
  for (std::size_t i = 0; i < request.count; ++i) {
    auto& pointer = request.points[i];
    if (!ConvertGesturePoint(*devtool_platform_facade_, nullptr, pointer.x,
                             pointer.y)) {
      return {kTouchCoordinateError, CDPErrorCode::ServerError};
    }
  }

  const bool injected = type == PointerEventType::kCancel
                            ? CancelActiveTouches(target.get())
                            : UpdateTouchSequence(*target, type, request);
  if (!injected) {
    CancelActiveTouches(target.get());
    return {"Input.dispatchTouchEvent failed", CDPErrorCode::ServerError};
  }
  return {};
}

bool InputRequestHandler::UpdateTouchSequence(input::InputEventTarget& target,
                                              input::PointerEventType type,
                                              const TouchPoints& request) {
  using input::PointerEventType;
  auto active = active_touch_points_;

  // Chromium updates the listed IDs in ID order. An empty touchEnd releases
  // all active points. Preserve the native pointer order within each event.
  const bool releasing = type == PointerEventType::kUp;
  auto updates = releasing && request.count == 0 ? active : request;
  if (updates.count == 2 && updates.points[0].id > updates.points[1].id) {
    std::swap(updates.points[0], updates.points[1]);
  }
  for (std::size_t i = 0; i < updates.count; ++i) {
    const auto& pointer = updates.points[i];
    const auto index = active.Find(pointer.id);
    PointerEventType action;
    if (releasing) {
      if (index == active.count) {
        continue;
      }
      action = PointerEventType::kUp;
    } else if (index == active.count) {
      if (active.count == active.points.size()) {
        return false;
      }
      ++active.count;
      action = PointerEventType::kDown;
    } else {
      const auto& previous = active.points[index];
      if (previous.x == pointer.x && previous.y == pointer.y) {
        continue;
      }
      action = PointerEventType::kMove;
    }

    active.points[index] = pointer;
    if (!active.Inject(target, action, pointer.id)) {
      return false;
    }
    if (releasing) {
      --active.count;
      if (index < active.count) {
        // There is at most one contact left after releasing a pointer.
        active.points[index] = active.points[active.count];
      }
    }
    active_touch_points_ = active;
  }
  return true;
}

void InputRequestHandler::DiscardCanceledTouches(
    const input::InputEventTarget* target) {
  if (active_touch_points_.count != 0 && target &&
      !target->HasActiveTouchSequence()) {
    active_touch_points_.count = 0;
  }
}

bool InputRequestHandler::CancelActiveTouches(input::InputEventTarget* target) {
  if (active_touch_points_.count == 0) {
    return true;
  }
  const auto active = active_touch_points_;
  active_touch_points_.count = 0;
  return target && active.Inject(*target, input::PointerEventType::kCancel,
                                 active.points[0].id);
}

void InputRequestHandler::InsertText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  if (!devtool_platform_facade_) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input target is unavailable");
    return;
  }
  if (!params.isObject() || !params["text"].isString()) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid params: expected string text");
    return;
  }
  devtool_platform_facade_->InsertText(params["text"].asString());
  responder->SendSuccess();
}

void InputRequestHandler::DispatchKeyEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  std::string type;
  if (!params.isObject() || !ReadStringParam(params["type"], type) ||
      (type != "keyDown" && type != "rawKeyDown" && type != "keyUp" &&
       type != "char")) {
    responder->SendError(
        CDPErrorCode::InvalidParams,
        "Invalid params: expected type keyDown, rawKeyDown, keyUp, or char");
    return;
  }

  std::string key;
  std::string text;
  if ((params.isMember("key") && !ReadStringParam(params["key"], key)) ||
      (params.isMember("text") && !ReadStringParam(params["text"], text))) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid params: expected string key and text");
    return;
  }
  int modifiers = 0;
  if (params.isMember("modifiers") &&
      (!ReadIntParam(params["modifiers"], modifiers) || modifiers < 0 ||
       modifiers > 15)) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid params: modifiers must be an integer 0..15");
    return;
  }
  bool auto_repeat = false;
  if (params.isMember("autoRepeat") &&
      !ReadBoolParam(params["autoRepeat"], auto_repeat)) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid params: expected boolean autoRepeat");
    return;
  }
  if (params.isMember("commands")) {
    if (!params["commands"].isArray()) {
      responder->SendError(CDPErrorCode::InvalidParams,
                           "Invalid params: expected array of string commands");
      return;
    }
    for (const auto& command : params["commands"]) {
      if (!command.isString()) {
        responder->SendError(
            CDPErrorCode::InvalidParams,
            "Invalid params: expected array of string commands");
        return;
      }
    }
  }

  if (type == "char") {
    responder->SendError(
        CDPErrorCode::ServerError,
        "Not implemented: Input.dispatchKeyEvent char; use Input.insertText");
    return;
  }
  if (key.empty() || key.find('\0') != std::string::npos) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid params: expected non-empty key without NUL");
    return;
  }
  if (modifiers != 0) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Not implemented: Input.dispatchKeyEvent modifiers");
    return;
  }
  if (params.isMember("commands") && !params["commands"].empty()) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Not implemented: Input.dispatchKeyEvent commands");
    return;
  }
  if (!devtool_platform_facade_) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input target is unavailable");
    return;
  }
  // Key events do not commit text. The renderer accepts text for compatibility
  // with the existing simulation proxy, but text input uses Input.insertText.
  if (!devtool_platform_facade_->DispatchKeyEvent(type, key, text, modifiers,
                                                  auto_repeat)) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Not implemented: Input.dispatchKeyEvent");
    return;
  }
  responder->SendSuccess();
}

bool InputRequestHandler::EnsureSyntheticGestureController(
    const std::shared_ptr<CDPResponder>& responder,
    const fml::RefPtr<fml::TaskRunner>& task_runner) {
  auto target = devtool_platform_facade_->GetInputEventTarget();
  DiscardCanceledTouches(target.get());
  if (active_touch_points_.count != 0) {
    responder->SendError(CDPErrorCode::ServerError,
                         "A dispatched touch sequence is in progress");
    return false;
  }
  if (!synthetic_gesture_controller_) {
    synthetic_gesture_controller_ = input::SyntheticGestureController::Create(
        std::move(target), task_runner);
  }
  return true;
}

void InputRequestHandler::SynthesizeTapGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ValidatedTapGesture gesture;
  CDPErrorCode error_code = CDPErrorCode::ServerError;
  std::string error_message;
  if (!IsValidTapGesture(params, devtool_platform_facade_, gesture, error_code,
                         error_message)) {
    responder->SendError(error_code, error_message);
    return;
  }
  if (gesture.tap_count == 0) {
    responder->SendSuccess();
    return;
  }
  auto devtool_mediator = devtool_mediator_wp_.lock();
  const auto task_runner =
      devtool_mediator ? devtool_mediator->GetUITaskRunner() : nullptr;
  if (!task_runner) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input UI task runner is unavailable");
    return;
  }

  if (!ConvertGesturePoint(*devtool_platform_facade_, responder, gesture.x,
                           gesture.y) ||
      !EnsureSyntheticGestureController(responder, task_runner)) {
    return;
  }
  auto response =
      std::make_shared<TapGestureResponse>(responder, gesture.tap_count);
  for (int tap_index = 0; tap_index < gesture.tap_count; ++tap_index) {
    synthetic_gesture_controller_->QueueSyntheticGesture(
        std::make_unique<input::SyntheticTapGesture>(
            gesture.x, gesture.y, gesture.duration_ms, gesture.source_type),
        [response](input::SyntheticGestureResult result) {
          response->OnGestureResult(result);
        });
  }
}

void InputRequestHandler::SynthesizePinchGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ValidatedPinchGesture gesture;
  CDPErrorCode error_code = CDPErrorCode::ServerError;
  std::string error_message;
  if (!IsValidPinchGesture(params, devtool_platform_facade_, gesture,
                           error_code, error_message)) {
    responder->SendError(error_code, error_message);
    return;
  }

  auto devtool_mediator = devtool_mediator_wp_.lock();
  const auto task_runner =
      devtool_mediator ? devtool_mediator->GetUITaskRunner() : nullptr;
  if (!task_runner) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input UI task runner is unavailable");
    return;
  }

  // A pinch with no span change does not need a native point.
  if (gesture.scale_factor != 1.f &&
      !ConvertGesturePoint(*devtool_platform_facade_, responder, gesture.x,
                           gesture.y)) {
    return;
  }
  if (!EnsureSyntheticGestureController(responder, task_runner)) {
    return;
  }
  // Mouse pinch support should route to a separate ctrl-modified scroll
  // gesture here once the corresponding target capability is available.
  synthetic_gesture_controller_->QueueSyntheticGesture(
      std::make_unique<input::SyntheticTouchPinchGesture>(
          gesture.x, gesture.y, gesture.scale_factor, gesture.relative_speed),
      [responder](input::SyntheticGestureResult result) {
        if (result == input::SyntheticGestureResult::kDone) {
          responder->SendSuccess();
          return;
        }
        responder->SendError(CDPErrorCode::ServerError,
                             "Input.synthesizePinchGesture failed");
      });
}

void InputRequestHandler::SynthesizeScrollGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  input::SyntheticTouchScrollGestureParams gesture;
  CDPErrorCode error_code = CDPErrorCode::ServerError;
  std::string error_message;
  if (!IsValidScrollGesture(params, devtool_platform_facade_, gesture,
                            error_code, error_message)) {
    responder->SendError(error_code, error_message);
    return;
  }
  auto devtool_mediator = devtool_mediator_wp_.lock();
  const auto task_runner =
      devtool_mediator ? devtool_mediator->GetUITaskRunner() : nullptr;
  if (!task_runner) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Input UI task runner is unavailable");
    return;
  }
  // The no-displacement gesture completes without injecting any events.
  if (gesture.x_distance != 0.f || gesture.y_distance != 0.f ||
      gesture.x_overscroll != 0.f || gesture.y_overscroll != 0.f) {
    if (!ConvertGesturePoint(*devtool_platform_facade_, responder, gesture.x,
                             gesture.y)) {
      return;
    }
    if (!HasFiniteScrollPath(gesture)) {
      responder->SendError(CDPErrorCode::InvalidParams,
                           "Invalid params: scroll coordinates overflow");
      return;
    }
  }
  if (!EnsureSyntheticGestureController(responder, task_runner)) {
    return;
  }
  synthetic_gesture_controller_->QueueSyntheticGesture(
      std::make_unique<input::SyntheticTouchScrollGesture>(gesture),
      [responder](input::SyntheticGestureResult result) {
        if (result == input::SyntheticGestureResult::kDone) {
          responder->SendSuccess();
        } else {
          responder->SendError(CDPErrorCode::ServerError,
                               "Input.synthesizeScrollGesture failed");
        }
      });
}

}  // namespace devtool
}  // namespace lynx

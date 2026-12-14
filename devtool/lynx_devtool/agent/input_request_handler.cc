// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/input_request_handler.h"

#include <cmath>
#include <limits>
#include <string>
#include <utility>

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
    responder->SendError(CDPErrorCode::ServerError,
                         "Could not convert legacy touch coordinates");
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

bool InputRequestHandler::SetDevToolPlatformFacade(
    const std::shared_ptr<DevToolPlatformFacade>& devtool_platform_facade) {
  const bool facade_changed =
      devtool_platform_facade_ != devtool_platform_facade;
  devtool_platform_facade_ = devtool_platform_facade;
  // The caller resets the gesture controller on the UI thread when the facade
  // changed; the facade itself is updated synchronously so touch/insert
  // requests observe it immediately.
  return facade_changed;
}

void InputRequestHandler::Reset() { synthetic_gesture_controller_.reset(); }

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

void InputRequestHandler::EnsureSyntheticGestureController(
    const fml::RefPtr<fml::TaskRunner>& task_runner) {
  if (synthetic_gesture_controller_) {
    return;
  }
  synthetic_gesture_controller_ = input::SyntheticGestureController::Create(
      devtool_platform_facade_->GetInputEventTarget(), task_runner);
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
                           gesture.y)) {
    return;
  }
  EnsureSyntheticGestureController(task_runner);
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
  EnsureSyntheticGestureController(task_runner);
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
  EnsureSyntheticGestureController(task_runner);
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

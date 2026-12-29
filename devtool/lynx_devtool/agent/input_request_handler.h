// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_INPUT_REQUEST_HANDLER_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_INPUT_REQUEST_HANDLER_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "base/include/fml/task_runner.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/agent_defines.h"
#include "devtool/lynx_devtool/base/input_event.h"

namespace lynx {
namespace devtool {

class DevToolPlatformFacade;
class LynxDevToolMediator;

namespace input {
class InputEventTarget;
class SyntheticGestureController;
}  // namespace input

// Handles CDP Input domain requests on the UI thread.
class InputRequestHandler {
 public:
  explicit InputRequestHandler(
      const std::weak_ptr<LynxDevToolMediator>& devtool_mediator);
  ~InputRequestHandler();

  void SetDevToolPlatformFacade(
      const std::shared_ptr<DevToolPlatformFacade>& devtool_platform_facade);
  // Cancels active input on the outgoing facade. Must run on the UI thread.
  void Reset(const DevToolPlatformFacade* facade);

  DECLARE_DEVTOOL_CDP_METHOD(EmulateTouchFromMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchTouchEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchKeyEvent);
  DECLARE_DEVTOOL_CDP_METHOD(InsertText);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeTapGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizePinchGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeScrollGesture);

 private:
  // Raw CDP touch requests and active sequences hold at most two contacts.
  struct TouchPoints {
    std::array<input::Pointer, 2> points;
    std::size_t count = 0;

    std::size_t Find(int32_t id) const;
    bool Inject(input::InputEventTarget& target, input::PointerEventType type,
                int32_t action_pointer_id) const;
  };

  struct TouchDispatchResult {
    const char* error = nullptr;
    CDPErrorCode code = CDPErrorCode::InvalidParams;
  };

  static const char* ParseDispatchTouchEvent(const Json::Value& params,
                                             input::PointerEventType& type,
                                             TouchPoints& request);
  TouchDispatchResult DispatchTouchEventImpl(const Json::Value& params);
  bool UpdateTouchSequence(input::InputEventTarget& target,
                           input::PointerEventType type,
                           const TouchPoints& request);
  void DiscardCanceledTouches(const input::InputEventTarget* target);
  bool CancelActiveTouches(input::InputEventTarget* target);
  bool EnsureSyntheticGestureController(
      const std::shared_ptr<CDPResponder>& responder,
      const fml::RefPtr<fml::TaskRunner>& task_runner);

  std::weak_ptr<LynxDevToolMediator> devtool_mediator_wp_;
  std::shared_ptr<DevToolPlatformFacade> devtool_platform_facade_;
  TouchPoints active_touch_points_;
  std::shared_ptr<input::SyntheticGestureController>
      synthetic_gesture_controller_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_INPUT_REQUEST_HANDLER_H_

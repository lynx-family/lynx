// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_INPUT_INPUT_EVENT_TARGET_H_
#define DEVTOOL_LYNX_DEVTOOL_INPUT_INPUT_EVENT_TARGET_H_

#include <functional>

#include "devtool/lynx_devtool/base/input_event.h"

namespace lynx {
namespace devtool {
namespace input {

class InputEventTarget {
 public:
  virtual ~InputEventTarget() = default;

  virtual PointerCapabilities GetPointerCapabilities() const = 0;
  virtual bool InjectPointerEvent(const PointerEvent& event) = 0;

  // Called while the caller is tracking a touch sequence. Targets that can
  // cancel touches independently should report whether they are still active.
  virtual bool HasActiveTouchSequence() const { return true; }

  // The callback must run on the same sequence that called this method.
  virtual void WaitForInputProcessed(std::function<void(bool)> callback) {
    callback(true);
  }
};

}  // namespace input
}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_INPUT_INPUT_EVENT_TARGET_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_GESTURE_TESTING_STUBS_PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_GESTURE_TESTING_STUBS_PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_

#include <vector>

#include "core/public/event/pseudo_status.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/touch_event.h"

namespace lynx::tasm::harmony {

class CustomEvent;

// Record the three routes separately so a cross-page event cannot silently
// reach the local handlers as well.
class UIOwner {
 public:
  bool StartEventGenerate(const TouchEvent& event) {
    generated.push_back(event.EventParams());
    return true;
  }
  void HandleTouchEvent(const TouchEvent& event) { single.push_back(event); }
  void HandleMultiTouchEvent(const TouchEvent& event) {
    multi.push_back(event);
  }
  void HandleCustomEvent(const CustomEvent&) {}
  void OnPseudoStatusesChanged(std::vector<event::PseudoStatusChange>) {}

  std::vector<lepus::Value> generated;
  std::vector<TouchEvent> single;
  std::vector<TouchEvent> multi;
};

}  // namespace lynx::tasm::harmony

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_GESTURE_TESTING_STUBS_PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_OWNER_H_

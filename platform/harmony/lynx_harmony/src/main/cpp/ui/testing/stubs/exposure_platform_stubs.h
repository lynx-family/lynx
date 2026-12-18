// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_TESTING_STUBS_EXPOSURE_PLATFORM_STUBS_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_TESTING_STUBS_EXPOSURE_PLATFORM_STUBS_H_

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "platform/harmony/lynx_harmony/src/main/cpp/event/custom_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_exposure.h"

inline constexpr int NODE_VISIBILITY = 0;
inline constexpr int ARKUI_VISIBILITY_VISIBLE = 0;

struct ArkUI_IntOffset {
  int x;
  int y;
};

inline void OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(
    int, ArkUI_IntOffset* offset) {
  *offset = {0, 0};
}

namespace lynx::tasm::harmony {

// Supply visibility, record events, and retain scheduled vsync work without
// running ArkUI or a vsync loop.
class NodeManager {
 public:
  static NodeManager& Instance() {
    static NodeManager instance;
    return instance;
  }

  template <class T>
  T GetAttribute(int, int, int) const {
    return ARKUI_VISIBILITY_VISIBLE;
  }
};

class LynxContext {
 public:
  float ScaledDensity() const { return 1.f; }
};

class UIRoot {
 public:
  int DrawNode() const { return 0; }
  int GetProxyNode() const { return 0; }
  LynxContext* GetContext() { return &context_; }

  void GetOffsetToScreen(float* offset) const {
    offset[0] = 0;
    offset[1] = 0;
  }

  float width_{0.f};
  float height_{0.f};

 private:
  LynxContext context_;
};

class UIBase {
 public:
  explicit UIBase(int sign) : sign_(sign) {}

  int Sign() const { return sign_; }
  UIBase* Parent() const { return nullptr; }
  bool IsScrollable() const { return false; }
  std::string ExposureUIKey(const std::string& unique_id, bool = true) const {
    return std::to_string(sign_) + ":" + unique_id;
  }
  std::string ExposureID() const { return "card"; }
  std::string ExposureScene() const { return "feed"; }
  const lepus::Value& Dataset() const { return dataset; }
  bool HasAppearEvent() const { return true; }
  bool HasDisappearEvent() const { return true; }
  bool IsVisibleForExposure(
      std::unordered_map<int, UIExposure::CommonAncestorUIRect>&,
      float*) const {
    return visible;
  }

  lepus::Value dataset;
  bool visible{false};

 private:
  int sign_;
};

class UIObserver {
 public:
  void AddUILayoutObserver(UIObserverCallback*) {}
  void AddUIScrollObserver(UIObserverCallback*) {}
  void AddUIPropsChangeObserver(UIObserverCallback*) {}
  void RemoveUILayoutObserver(UIObserverCallback*) {}
  void RemoveUIScrollObserver(UIObserverCallback*) {}
  void RemoveUIPropsChangeObserver(UIObserverCallback*) {}
};

class TestVSyncMonitor {
 public:
  void ScheduleVSyncSecondaryCallback(
      uintptr_t, const std::function<void(int64_t, int64_t)>& callback) {
    scheduled_callback_ = callback;
  }

  bool HasScheduledCallback() const {
    return static_cast<bool>(scheduled_callback_);
  }

  bool RunScheduledCallback() {
    if (!scheduled_callback_) {
      return false;
    }
    auto callback = std::exchange(scheduled_callback_, {});
    callback(0, 0);
    return true;
  }

 private:
  std::function<void(int64_t, int64_t)> scheduled_callback_;
};

class UIOwner {
 public:
  explicit UIOwner(UIBase& target) : target_(target) {}

  bool Destroyed() const { return false; }
  UIRoot* Root() { return &root_; }
  std::array<float, 4> GetExposureWindowRect(const float root_offset[2]) const {
    // Use the root bounds as the window in host tests without ArkUI.
    return {root_offset[0], root_offset[1], root_offset[0] + root_.width_,
            root_offset[1] + root_.height_};
  }
  TestVSyncMonitor* VSyncMonitor() { return &vsync_monitor_; }
  UIBase* FindUIBySign(int sign) {
    return sign == target_.Sign() ? &target_ : nullptr;
  }
  void SendEvent(const CustomEvent& event) { events.push_back(event); }
  void SendGlobalEvent(const lepus::Value&) { ++global_event_count; }

  std::vector<CustomEvent> events;
  int global_event_count{0};

 private:
  UIBase& target_;
  UIRoot root_;
  TestVSyncMonitor vsync_monitor_;
};

}  // namespace lynx::tasm::harmony

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_TESTING_STUBS_EXPOSURE_PLATFORM_STUBS_H_

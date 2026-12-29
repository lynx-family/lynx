// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_OBSERVER_SCHEDULER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_OBSERVER_SCHEDULER_H_

#include <array>
#include <cstdint>
#include <optional>

#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"

namespace lynx::tasm {

class NativePaintingCtxPlatformRef;

class ObserverSampleContext {
 public:
  explicit ObserverSampleContext(NativePaintingCtxPlatformRef& platform);

  PlatformEventTargetHelper& Helper() const { return helper_; }
  bool EnsureEventTargetTrees();
  std::array<float, 2> ScreenSize();
  std::optional<std::array<float, 2>> RootHostSize(int32_t root_id);
  PlatformEventTargetHelper::RootOrigin RootOrigin(int32_t root_id,
                                                   CoordinateSpace space);

 private:
  NativePaintingCtxPlatformRef& platform_;
  PlatformEventTargetHelper& helper_;
  std::optional<bool> trees_ready_;
  std::optional<std::array<float, 2>> screen_size_;
  PlatformEventTargetHelper::RootOrigins screen_origins_;
  PlatformEventTargetHelper::RootOrigins window_origins_;
  base::InlineOrderedFlatMap<int32_t, std::optional<std::array<float, 2>>, 2>
      host_sizes_;
};

class PlatformObserverScheduler {
 public:
  explicit PlatformObserverScheduler(NativePaintingCtxPlatformRef& platform)
      : platform_(platform) {}

  void SetFrameRate(int frame_rate);
  int IntervalMs() const { return interval_ms_; }
  void UpdateExposure();
  void UpdatePositionChange();
  void UpdateIntersectionObserver(bool target_added);
  void RequestPositionChange();
  void FlushPositionChange();
  void Destroy();

 private:
  enum Check : uint8_t {
    kExposure = 1,
    kPositionChange = 2,
    kIntersection = 4,
  };

  void SetActive(Check check, bool active);
  void Request(Check check);
  void ScheduleTimer();
  void Run(bool periodic);

  NativePaintingCtxPlatformRef& platform_;
  int interval_ms_{50};
  uint8_t active_{0};
  uint8_t pending_{0};
  bool task_posted_{false};
  bool timer_posted_{false};
  uint64_t timer_generation_{0};
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_OBSERVER_SCHEDULER_H_

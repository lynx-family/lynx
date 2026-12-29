// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/renderer/dom/fragment/event/platform_observer_scheduler.h"

#include <algorithm>
#include <utility>

#include "base/include/fml/time/time_delta.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

namespace lynx::tasm {

ObserverSampleContext::ObserverSampleContext(
    NativePaintingCtxPlatformRef& platform)
    : platform_(platform), helper_(*platform.GetEventTargetHelper()) {}

bool ObserverSampleContext::EnsureEventTargetTrees() {
  if (!trees_ready_) {
    trees_ready_ = platform_.EnsureEventTargetTrees();
  }
  return *trees_ready_;
}

std::array<float, 2> ObserverSampleContext::ScreenSize() {
  if (!screen_size_) {
    helper_.GetScreenSize(screen_size_.emplace().data());
  }
  return *screen_size_;
}

std::optional<std::array<float, 2>> ObserverSampleContext::RootHostSize(
    int32_t root_id) {
  auto [entry, inserted] = host_sizes_.try_emplace(root_id);
  if (inserted && !platform_.GetEventRootHostSize(
                      root_id, entry->second.emplace().data())) {
    entry->second.reset();
  }
  return entry->second;
}

PlatformEventTargetHelper::RootOrigin ObserverSampleContext::RootOrigin(
    int32_t root_id, CoordinateSpace space) {
  auto& origins =
      space == CoordinateSpace::kScreen ? screen_origins_ : window_origins_;
  auto [entry, inserted] = origins.try_emplace(root_id);
  if (inserted) {
    entry->second = helper_.GetRootOrigin(root_id, space);
  }
  return entry->second;
}

void PlatformObserverScheduler::SetFrameRate(int frame_rate) {
  if (frame_rate <= 0) {
    return;
  }
  const int interval = std::max(16, 1000 / frame_rate);
  if (interval_ms_ != interval) {
    interval_ms_ = interval;
    if (timer_posted_) {
      ++timer_generation_;
      timer_posted_ = false;
      ScheduleTimer();
    }
  }
}

void PlatformObserverScheduler::UpdateExposure() {
  SetActive(kExposure, platform_.event_target_exposure_.NeedsCheck());
}

void PlatformObserverScheduler::UpdatePositionChange() {
  SetActive(kPositionChange, platform_.position_change_observer_.HasTargets());
  RequestPositionChange();
}

void PlatformObserverScheduler::UpdateIntersectionObserver(bool target_added) {
  SetActive(kIntersection,
            target_added || platform_.intersection_observer_.HasTargets());
  if (target_added) {
    Request(kIntersection);
  }
}

void PlatformObserverScheduler::SetActive(Check check, bool active) {
  if (static_cast<bool>(active_ & check) == active || platform_.destroyed_) {
    return;
  }
  if (active) {
    active_ |= check;
    ScheduleTimer();
  } else {
    active_ &= ~check;
    pending_ &= ~check;
  }
}

void PlatformObserverScheduler::RequestPositionChange() {
  Request(kPositionChange);
}

void PlatformObserverScheduler::Request(Check check) {
  if (!(active_ & check)) {
    return;
  }
  pending_ |= check;
  if (task_posted_ || !platform_.event_target_task_runner_) {
    return;
  }
  task_posted_ = true;
  platform_.event_target_task_runner_->PostTask(
      [weak = platform_.weak_from_this()] {
        auto platform = weak.lock();
        if (!platform || platform->destroyed_) {
          return;
        }
        auto& scheduler = platform->observer_scheduler_;
        scheduler.task_posted_ = false;
        if (scheduler.pending_) {
          scheduler.Run(false);
        }
      });
}

void PlatformObserverScheduler::ScheduleTimer() {
  if (!active_ || timer_posted_ || !platform_.event_target_task_runner_) {
    return;
  }
  timer_posted_ = true;
  platform_.event_target_task_runner_->PostDelayedTask(
      [weak = platform_.weak_from_this(), generation = timer_generation_] {
        auto platform = weak.lock();
        if (!platform || platform->destroyed_) {
          return;
        }
        auto& scheduler = platform->observer_scheduler_;
        if (generation != scheduler.timer_generation_) {
          return;
        }
        if (scheduler.active_) {
          scheduler.Run(true);
        }
        if (generation == scheduler.timer_generation_) {
          scheduler.timer_posted_ = false;
          scheduler.ScheduleTimer();
        }
      },
      fml::TimeDelta::FromMilliseconds(interval_ms_));
}

void PlatformObserverScheduler::Run(bool periodic) {
  const auto immediate = std::exchange(pending_, 0);
  const auto checks = periodic ? active_ : immediate;
  ObserverSampleContext context(platform_);
  IntersectionObserverNotifications notifications;
  if (checks & kIntersection) {
    if (platform_.intersection_observer_.HasTargets()) {
      notifications =
          platform_.intersection_observer_.Sample(context, !periodic);
    } else {
      SetActive(kIntersection, false);
    }
  }
  if (checks & active_ & kExposure) {
    platform_.event_target_exposure_.DoExposureCheck(context);
    UpdateExposure();
    if ((checks & kPositionChange) &&
        !platform_.dirty_event_root_ids_.empty()) {
      RequestPositionChange();
    }
  }
  if ((checks & active_ & kPositionChange) && !(pending_ & kPositionChange)) {
    auto& position = platform_.position_change_observer_;
    if ((immediate & kPositionChange) || position.RootViewMoved(context)) {
      position.DispatchPositionChange(context);
    }
  }
  platform_.DeliverIntersectionObservers(std::move(notifications));
}

void PlatformObserverScheduler::FlushPositionChange() {
  if (active_ & kPositionChange) {
    pending_ &= ~kPositionChange;
    ObserverSampleContext context(platform_);
    platform_.position_change_observer_.DispatchPositionChange(context);
  }
}

void PlatformObserverScheduler::Destroy() {
  active_ = pending_ = 0;
  task_posted_ = timer_posted_ = false;
}

}  // namespace lynx::tasm

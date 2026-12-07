// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/vsync_observer_impl.h"

#include "base/include/auto_reset.h"
#include "core/base/threading/vsync_monitor.h"

namespace lynx {
namespace shell {

std::shared_ptr<base::VSyncFrameTickWork>
VSyncObserverImpl::GetCurrentFrameTickWork() {
  return js_runner_ && js_runner_->RunsTasksOnCurrentThread()
             ? current_frame_tick_work_
             : nullptr;
}

void VSyncObserverImpl::SetHighRefreshRate() {
  if (vsync_monitor_) {
    vsync_monitor_->SetHighRefreshRate();
  }
}

void VSyncObserverImpl::RequestVSync() {
  if (has_pending_vsync_request_) {
    return;
  }
  if (!runtime_actor_ || !vsync_monitor_) {
    return;
  }
  has_pending_vsync_request_ = true;
  vsync_monitor_->AsyncRequestVSync([this](int64_t frame_start_time,
                                           int64_t frame_end_time) {
    auto run_frame = [this, frame_start_time, frame_end_time](auto&) {
      has_pending_vsync_request_ = false;
      DoFrame(frame_start_time, frame_end_time);
    };
#if defined(ENABLE_FRAME_TICK_FENCE)
    if (auto work = vsync_monitor_->AcquireFrameTickWork(frame_start_time)) {
      runtime_actor_->Act([this, work = std::move(work),
                           run_frame = std::move(run_frame)](auto& runtime) {
        base::AutoReset frame_work(&current_frame_tick_work_, work);
        run_frame(runtime);
      });
      return;
    }
#endif
    runtime_actor_->Act(std::move(run_frame));
  });
}

inline void VSyncObserverImpl::SwapVSyncCallbacks(
    std::vector<VSyncCallback>& swap_callbacks) {
  // first run flush callback; then JS RAF callback
  for (auto& cb_pair : before_animation_frame_callbacks_) {
    swap_callbacks.push_back(std::move(cb_pair.second));
  }
  before_animation_frame_callbacks_.clear();

  for (auto& cb_pair : vsync_callbacks_) {
    swap_callbacks.push_back(std::move(cb_pair.second));
  }
  vsync_callbacks_.clear();
}

inline void VSyncObserverImpl::DoFrame(int64_t frame_start_time,
                                       int64_t frame_end_time) {
  std::vector<VSyncCallback> callbacks;
  SwapVSyncCallbacks(callbacks);
  for (auto& cb : callbacks) {
    cb(frame_start_time, frame_end_time);
  }

  for (auto& cb : after_animation_frame_callbacks_) {
    cb(frame_start_time, frame_end_time);
  }
}

void VSyncObserverImpl::RequestAnimationFrame(
    uintptr_t id, base::MoveOnlyClosure<void, int64_t, int64_t> callback) {
  // make sure to run on Runtime thread
  DCHECK(js_runner_->RunsTasksOnCurrentThread());

  vsync_callbacks_.emplace(id, std::move(callback));
  RequestVSync();
}

void VSyncObserverImpl::RequestBeforeAnimationFrame(
    uintptr_t id, base::MoveOnlyClosure<void, int64_t, int64_t> callback) {
  // make sure to run on Runtime thread
  DCHECK(js_runner_->RunsTasksOnCurrentThread());

  before_animation_frame_callbacks_.emplace(id, std::move(callback));
  RequestVSync();
}

void VSyncObserverImpl::RegisterAfterAnimationFrameListener(
    base::MoveOnlyClosure<void, int64_t, int64_t> callback) {
  after_animation_frame_callbacks_.emplace_back(std::move(callback));
}

}  // namespace shell
}  // namespace lynx

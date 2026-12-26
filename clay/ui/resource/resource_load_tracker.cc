// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/resource/resource_load_tracker.h"

#include <utility>

#include "clay/fml/logging.h"

namespace clay {

ResourceLoadTracker::PendingLoad::PendingLoad(
    fml::WeakPtr<ResourceLoadTracker> tracker)
    : tracker_(std::move(tracker)), batch_id_(tracker_->batch_id_) {
  ++tracker_->pending_count_;
}

ResourceLoadTracker::PendingLoad::~PendingLoad() {
  // A timed-out load can outlive its batch while the tracker is still alive.
  // Its completion must not decrement the next batch's count.
  if (tracker_ && batch_id_ == tracker_->batch_id_) {
    tracker_->OnLoadFinished();
  }
}

ResourceLoadTracker::ResourceLoadTracker(fml::RefPtr<fml::TaskRunner> ui_runner)
    : ui_runner_(std::move(ui_runner)) {}

ResourceLoadTracker::~ResourceLoadTracker() { FinishWait(false); }

std::unique_ptr<ResourceLoadTracker::PendingLoad> ResourceLoadTracker::Track() {
  return std::make_unique<PendingLoad>(WeakFromThis());
}

void ResourceLoadTracker::WaitForIdle(fml::TimeDelta timeout,
                                      std::function<void(bool)> completion) {
  FML_DCHECK(HasPendingLoads());
  FML_DCHECK(!wait_completion_);
  wait_completion_ = std::move(completion);
  ui_runner_->PostDelayedTask(
      [weak = WeakFromThis(), id = batch_id_]() {
        // An earlier wait can finish normally and leave its timer queued.
        // Ignore it even if another draw is already waiting on this page.
        if (!weak || weak->batch_id_ != id || !weak->wait_completion_) {
          return;
        }
        if (weak->HasPendingLoads()) {
          FML_LOG(WARNING) << "Resource wait timed out, drawing with "
                           << weak->pending_count_ << " pending resource loads";
        }
        weak->FinishWait(true);
      },
      timeout);
}

void ResourceLoadTracker::OnLoadFinished() {
  FML_DCHECK(HasPendingLoads());
  if (--pending_count_ != 0 || !wait_completion_) {
    return;
  }
  // This runs from a PendingLoad destructor. Replacing a source can briefly
  // drop the count to zero before the view registers the new load. Post the
  // check to avoid reentering BeginFrame in the middle of the view update.
  ui_runner_->PostTask([weak = WeakFromThis(), id = batch_id_]() {
    if (weak && weak->batch_id_ == id && !weak->HasPendingLoads()) {
      weak->FinishWait(true);
    }
  });
}

void ResourceLoadTracker::FinishWait(bool can_draw) {
  // Clear the callback before invoking it so even a reentrant page teardown
  // cannot complete the same draw twice.
  if (auto completion = std::exchange(wait_completion_, nullptr)) {
    // Start a fresh batch before invoking the callback. It can synchronously
    // enter BeginFrame and register new loads. Any unfinished loads from the
    // previous batch continue without delaying subsequent draws.
    ++batch_id_;
    pending_count_ = 0;
    completion(can_draw);
  }
}

}  // namespace clay

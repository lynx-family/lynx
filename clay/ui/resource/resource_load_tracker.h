// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_RESOURCE_RESOURCE_LOAD_TRACKER_H_
#define CLAY_UI_RESOURCE_RESOURCE_LOAD_TRACKER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/fml/task_runner.h"
#include "base/include/fml/time/time_delta.h"

namespace clay {

// PageView owns this tracker when resource waiting is enabled. DemandDrawHw
// checks it before BeginFrame so the frame can include newly loaded resources.
//
// All access, including destruction of a PendingLoad, must run on the UI
// thread. Background loaders must post their results back to that thread.
class ResourceLoadTracker
    : public fml::EnableWeakFromThis<ResourceLoadTracker> {
 public:
  // Each consumer holds its own handle, even when several views share a
  // fetch. Destroying the handle releases that consumer's wait.
  class PendingLoad {
   public:
    explicit PendingLoad(fml::WeakPtr<ResourceLoadTracker> tracker);
    ~PendingLoad();
    PendingLoad(const PendingLoad&) = delete;
    PendingLoad& operator=(const PendingLoad&) = delete;

    // Resetting or destroying the page invalidates its handles. A timeout
    // leaves them valid so consumers can still apply late results.
    bool IsValid() const { return !!tracker_; }

   private:
    fml::WeakPtr<ResourceLoadTracker> tracker_;
    const uint64_t batch_id_;
  };

  explicit ResourceLoadTracker(fml::RefPtr<fml::TaskRunner> ui_runner);
  ~ResourceLoadTracker();

  // Register before starting the load since a cache hit can complete inline.
  // Keep the handle until the view has applied the result and requested a
  // repaint. Also release it on failure, cancellation or replacement.
  [[nodiscard]] std::unique_ptr<PendingLoad> Track();

  // Only loads in the current batch can delay a draw.
  bool HasPendingLoads() const { return pending_count_ != 0; }

  // Call only when loads are pending and no other draw is waiting. Loads
  // registered during the wait share the original deadline.
  //
  // Calls completion once with true when the batch is idle or the deadline
  // expires, or with false if a page reset or teardown cancels the draw.
  void WaitForIdle(fml::TimeDelta timeout,
                   std::function<void(bool)> completion);

 private:
  void OnLoadFinished();
  void FinishWait(bool can_draw);

  fml::RefPtr<fml::TaskRunner> ui_runner_;
  size_t pending_count_ = 0;
  uint64_t batch_id_ = 0;
  std::function<void(bool)> wait_completion_;
};

}  // namespace clay

#endif  // CLAY_UI_RESOURCE_RESOURCE_LOAD_TRACKER_H_

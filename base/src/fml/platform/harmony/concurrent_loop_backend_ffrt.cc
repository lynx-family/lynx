// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "base/src/fml/platform/harmony/concurrent_loop_backend_ffrt.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "ffrt/ffrt.h"

namespace lynx {
namespace fml {

namespace {
constexpr size_t kMinWorkerCount = 1;

// The backend whose task is running on the current thread, or nullptr.
thread_local ConcurrentLoopBackendFFRT* g_current_worker = nullptr;

ffrt::qos MapQos(Thread::ThreadPriority priority) {
  switch (priority) {
    case Thread::ThreadPriority::HIGH:
      return ffrt::qos_user_initiated;
    case Thread::ThreadPriority::LOW:
    case Thread::ThreadPriority::BACKGROUND:
      return ffrt::qos_background;
    case Thread::ThreadPriority::NORMAL:
      break;
  }
  return ffrt::qos_default;
}

// Marks the current thread as a worker of the backend while a task is
// running, and restores the previous marker when the task is done, whether
// the task returns normally or not.
class ScopedFFRTWorker {
 public:
  ScopedFFRTWorker(ConcurrentLoopBackendFFRT* backend)
      : previous_(g_current_worker) {
    g_current_worker = backend;
  }

  ~ScopedFFRTWorker() { g_current_worker = previous_; }

 private:
  ConcurrentLoopBackendFFRT* previous_;
};
}  // namespace

ConcurrentLoopBackendFFRT::ConcurrentLoopBackendFFRT(
    const std::string& name_prefix, Thread::ThreadPriority priority,
    size_t worker_count)
    : worker_count_(std::max(worker_count, kMinWorkerCount)) {
  // The worker pool of FFRT is shared by the whole process. Capping the
  // concurrency keeps what this loop takes from it bounded, at the same
  // number of tasks an std loop of the same size would run at once.
  // Thread mode gives every task a thread of its own until the task is done,
  // so that thread local state of the tasks is reliable.
  queue_ = std::make_unique<ffrt::queue>(
      ffrt::queue_concurrent, name_prefix.c_str(),
      ffrt::queue_attr()
          .max_concurrency(static_cast<int>(worker_count_))
          .qos(MapQos(priority))
          .thread_mode(true));
}

ConcurrentLoopBackendFFRT::~ConcurrentLoopBackendFFRT() = default;

void ConcurrentLoopBackendFFRT::PostTask(base::closure task) {
  // ffrt::queue::submit takes a std::function, which needs a copyable
  // closure, while base::closure can only be moved.
  auto shared_task = std::make_shared<base::closure>(std::move(task));
  queue_->submit([this, shared_task]() {
    ScopedFFRTWorker scoped_worker(this);
    (*shared_task)();
  });
}

bool ConcurrentLoopBackendFFRT::RunsTasksOnCurrentThreadWorker() const {
  return g_current_worker == this;
}

}  // namespace fml
}  // namespace lynx

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef BASE_INCLUDE_FML_CONCURRENT_MESSAGE_LOOP_BACKEND_H_
#define BASE_INCLUDE_FML_CONCURRENT_MESSAGE_LOOP_BACKEND_H_

#include <cstddef>
#include <memory>
#include <string>

#include "base/include/base_export.h"
#include "base/include/closure.h"
#include "base/include/fml/thread.h"

namespace lynx {
namespace fml {

// The implementation a ConcurrentMessageLoop runs its tasks on. A backend
// only runs tasks: everything else, such as the fallback for tasks posted
// after the loop is terminated, stays in ConcurrentMessageLoop.
class ConcurrentLoopBackend {
 public:
  virtual ~ConcurrentLoopBackend() = default;

  // Posts a task to be run on one of the workers of the backend. The task
  // is never null.
  virtual void PostTask(base::closure task) = 0;

  // Returns true if the calling thread is one of the worker threads owned
  // by this backend.
  virtual bool RunsTasksOnCurrentThreadWorker() const = 0;

  // Returns the number of workers of the backend.
  virtual size_t GetWorkerCount() const = 0;

  // Stops the workers of the backend once the running tasks are done. Tasks
  // that have been posted but not started are dropped.
  virtual void Terminate() = 0;
};

// Creates the backend for a concurrent loop with the given name prefix,
// priority and worker count. It is the backend the system provides, such as
// FFRT on HarmonyOS. Returns nullptr when the loop is to run its tasks on the
// std worker threads of ConcurrentMessageLoop instead, which is the case on
// every platform that has no system backend and whenever the system backend
// is disabled.
BASE_EXPORT std::unique_ptr<ConcurrentLoopBackend> CreateConcurrentLoopBackend(
    const std::string& name_prefix, Thread::ThreadPriority priority,
    size_t worker_count);

// Selects whether concurrent loops created from now on run their tasks on the
// system backend instead of the std worker threads. It only takes effect
// where a system backend is compiled in, which is HarmonyOS only for now;
// elsewhere it does nothing. The value is read when a loop is created, so it
// must be set before the first concurrent loop is created.
BASE_EXPORT void SetSystemBackendEnabled(bool enabled);

}  // namespace fml
}  // namespace lynx

#endif  // BASE_INCLUDE_FML_CONCURRENT_MESSAGE_LOOP_BACKEND_H_

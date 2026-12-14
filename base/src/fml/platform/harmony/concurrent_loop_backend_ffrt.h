// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef BASE_SRC_FML_PLATFORM_HARMONY_CONCURRENT_LOOP_BACKEND_FFRT_H_
#define BASE_SRC_FML_PLATFORM_HARMONY_CONCURRENT_LOOP_BACKEND_FFRT_H_

#include <cstddef>
#include <memory>
#include <string>

#include "base/include/fml/concurrent_message_loop_backend.h"
#include "base/include/fml/thread.h"

namespace ffrt {
class queue;
}  // namespace ffrt

namespace lynx {
namespace fml {

// ConcurrentLoopBackend that runs tasks on an ffrt::queue. Each instance owns
// one concurrent queue whose concurrency is capped at the worker count.
class ConcurrentLoopBackendFFRT final : public ConcurrentLoopBackend {
 public:
  ConcurrentLoopBackendFFRT(const std::string& name_prefix,
                            Thread::ThreadPriority priority,
                            size_t worker_count);
  ~ConcurrentLoopBackendFFRT() override;

  void PostTask(base::closure task) override;
  bool RunsTasksOnCurrentThreadWorker() const override;
  size_t GetWorkerCount() const override { return worker_count_; }

  // Destroying the queue cancels the tasks that have not started and waits
  // for the running ones, so there is nothing to do here.
  void Terminate() override {}

 private:
  std::unique_ptr<ffrt::queue> queue_;
  const size_t worker_count_;
};

}  // namespace fml
}  // namespace lynx

#endif  // BASE_SRC_FML_PLATFORM_HARMONY_CONCURRENT_LOOP_BACKEND_FFRT_H_

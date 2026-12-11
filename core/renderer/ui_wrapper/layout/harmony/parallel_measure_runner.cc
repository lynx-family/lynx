// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root of this source tree.

#include "core/renderer/ui_wrapper/layout/harmony/parallel_measure_runner.h"

#include <algorithm>

#include "base/include/fml/synchronization/count_down_latch.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/starlight/layout/parallel_measure.h"
#include "core/renderer/utils/lynx_env.h"

namespace lynx {
namespace tasm {
namespace {

bool IsParallelMeasureEnabled() {
  return LynxEnv::GetInstance().EnableStarlightParallelMeasure();
}

// Posts one task per chunk to the high priority concurrent loop, then waits
// for every chunk. Posting them all before waiting is what makes them run at
// the same time.
void MeasureIndices(size_t count, size_t first, size_t chunk,
                    void (*fn)(void*, size_t), void* ctx) {
  if (base::TaskRunnerManufactor::IsOnConcurrentLoopWorker(
          base::ConcurrentTaskType::HIGH_PRIORITY)) {
    // The calling thread is one of the workers of that loop. The loop does
    // not promise that another worker picks up a task queued by a busy one,
    // so waiting here could never return. The children are measured here.
    for (size_t idx = first; idx < count; ++idx) {
      fn(ctx, idx);
    }
    return;
  }

  fml::CountDownLatch remaining(1 + (count - first - 1) / chunk);
  for (size_t begin = first; begin < count; begin += chunk) {
    const size_t end = std::min(begin + chunk, count);
    base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
        [fn, ctx, begin, end, &remaining] {
          for (size_t idx = begin; idx < end; ++idx) {
            fn(ctx, idx);
          }
          remaining.CountDown();
        },
        base::ConcurrentTaskType::HIGH_PRIORITY);
  }
  remaining.Wait();
}

constexpr starlight::ParallelMeasureRunner kRunner = {&IsParallelMeasureEnabled,
                                                      &MeasureIndices};

}  // namespace

void RegisterParallelMeasureRunner() {
  starlight::SetParallelMeasureRunner(&kRunner);
}

}  // namespace tasm
}  // namespace lynx

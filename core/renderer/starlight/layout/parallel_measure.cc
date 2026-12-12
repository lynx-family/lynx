// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root of this source tree.

#include "core/renderer/starlight/layout/parallel_measure.h"

#include <algorithm>
#include <atomic>

namespace lynx {
namespace starlight {

#if LYNX_STARLIGHT_PARALLEL_MEASURE

namespace {
std::atomic<const ParallelMeasureRunner*>& Runner() {
  static std::atomic<const ParallelMeasureRunner*> runner{nullptr};
  return runner;
}

// The calling thread measures this many children before the others are handed
// out, which warms up the font caches the measurements share.
constexpr size_t kWarmupCount = 8;
// The remaining children are split into this many tasks of equal size. Fewer
// tasks than this leave CPUs unused, and more make the workers wait on each
// other: on a device with 12 CPUs the parallel part of a 2400 children
// container took about the same time with 4 tasks as with 6, and less CPU.
constexpr size_t kTaskCount = 4;
}  // namespace

void SetParallelMeasureRunner(const ParallelMeasureRunner* runner) {
  Runner().store(runner);
}

bool IsParallelMeasureAvailable(size_t count) {
  if (count < kParallelMeasureThreshold) {
    return false;
  }
  const ParallelMeasureRunner* runner = Runner().load();
  return runner != nullptr && runner->is_enabled();
}

bool ParallelMeasureIndices(size_t count, void (*fn)(void*, size_t),
                            void* ctx) {
  if (!IsParallelMeasureAvailable(count)) {
    return false;
  }

  const ParallelMeasureRunner* runner = Runner().load();
  const size_t warmup = std::min(kWarmupCount, count);
  for (size_t idx = 0; idx < warmup; ++idx) {
    fn(ctx, idx);
  }
  const size_t remaining = count - warmup;
  const size_t chunk = (remaining + kTaskCount - 1) / kTaskCount;
  runner->measure(count, warmup, chunk, fn, ctx);
  return true;
}

#endif  // LYNX_STARLIGHT_PARALLEL_MEASURE

}  // namespace starlight
}  // namespace lynx

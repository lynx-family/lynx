// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root of this source tree.

#ifndef CORE_RENDERER_STARLIGHT_LAYOUT_PARALLEL_MEASURE_H_
#define CORE_RENDERER_STARLIGHT_LAYOUT_PARALLEL_MEASURE_H_

#include <cstddef>

namespace lynx {
namespace starlight {

// Everything below is compiled only where LYNX_STARLIGHT_PARALLEL_MEASURE is
// defined, which is the HarmonyOS build. Elsewhere this header is empty and
// the layout algorithms measure the children serially, as they always did.

#if LYNX_STARLIGHT_PARALLEL_MEASURE

// Fewer children than this are measured serially, whatever the switches say.
constexpr size_t kParallelMeasureThreshold = 32;

// Runs the children measurements in parallel. Starlight has no dependency on
// the concurrent loop or on the runtime switches, so the renderer provides
// this at startup with SetParallelMeasureRunner.
struct ParallelMeasureRunner {
  // True when parallel measure is switched on at runtime.
  bool (*is_enabled)();
  // Runs fn(ctx, idx) for every idx in [first, count), several indices at a
  // time and at most `chunk` of them per task, and returns once all of them
  // are done.
  void (*measure)(size_t count, size_t first, size_t chunk,
                  void (*fn)(void*, size_t), void* ctx);
};

// Sets the runner used by the layout algorithms. `runner` must outlive every
// layout.
void SetParallelMeasureRunner(const ParallelMeasureRunner* runner);

// True when the layout algorithms may measure `count` children in parallel:
// a runner is registered, parallel measure is switched on at runtime, and
// there are enough children.
bool IsParallelMeasureAvailable(size_t count);

// Runs fn(ctx, idx) for every idx in [0, count) and returns true. Returns
// false when nothing was run, because parallel measure is not available; the
// caller must then run its serial loop.
bool ParallelMeasureIndices(size_t count, void (*fn)(void*, size_t), void* ctx);

// Same as ParallelMeasureIndices, with a function object in place of the
// function pointer and the context.
template <typename Fn>
bool ParallelMeasure(size_t count, Fn fn) {
  return ParallelMeasureIndices(
      count,
      [](void* context, size_t idx) {
        (*static_cast<Fn*>(context))(idx);
      },
      &fn);
}

#endif  // LYNX_STARLIGHT_PARALLEL_MEASURE

}  // namespace starlight
}  // namespace lynx

#endif  // CORE_RENDERER_STARLIGHT_LAYOUT_PARALLEL_MEASURE_H_

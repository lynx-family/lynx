// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_LAYOUT_HARMONY_PARALLEL_MEASURE_RUNNER_H_
#define CORE_RENDERER_UI_WRAPPER_LAYOUT_HARMONY_PARALLEL_MEASURE_RUNNER_H_

namespace lynx {
namespace tasm {

// Hands Starlight the runner its layout algorithms use to measure children in
// parallel. Only compiled on HarmonyOS, where the parallel measure is compiled
// in. The switch is read by the runner itself, so this only has to be called
// once, before the first layout.
void RegisterParallelMeasureRunner();

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_LAYOUT_HARMONY_PARALLEL_MEASURE_RUNNER_H_

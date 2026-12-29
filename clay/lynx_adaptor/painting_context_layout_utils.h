// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_LAYOUT_UTILS_H_
#define CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_LAYOUT_UTILS_H_

#include <array>

#include "clay/ui/component/view_context.h"

namespace lynx {
namespace tasm {

// Forward Starlight's layout metrics directly to Clay ViewContext without
// snapping logical coordinates to whole integers. On logical-pixel platforms
// (macOS, Windows, iOS), Starlight has already rounded metrics to 1 / DPR
// physical-pixel increments, and ViewContext::SetMargins / SetBounds /
// SetPaddings apply PageView::RoundPixels (PixelHelper::RoundPixels) using
// the active device pixel ratio.
inline void ApplyClayViewLayoutMetrics(clay::ViewContext* view_context, int tag,
                                       float x, float y, float width,
                                       float height,
                                       const std::array<float, 4>& paddings,
                                       const std::array<float, 4>& margins) {
  // Margins must be applied before bounds because bounds updates may read them.
  view_context->SetMargins(tag, margins[0], margins[1], margins[2], margins[3]);
  view_context->SetBounds(tag, x, y, width, height);
  view_context->SetPaddings(tag, paddings[0], paddings[1], paddings[2],
                            paddings[3]);
}

}  // namespace tasm
}  // namespace lynx

#endif  // CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_LAYOUT_UTILS_H_

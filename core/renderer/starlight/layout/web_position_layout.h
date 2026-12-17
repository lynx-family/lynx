// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_STARLIGHT_LAYOUT_WEB_POSITION_LAYOUT_H_
#define CORE_RENDERER_STARLIGHT_LAYOUT_WEB_POSITION_LAYOUT_H_

#include "core/renderer/starlight/types/layout_constraints.h"
#include "core/renderer/starlight/types/layout_types.h"

namespace lynx::starlight {
class LayoutObject;

namespace position_utils {

float AlignBetweenInsets(LayoutObject* item, const LayoutObject& container,
                         Dimension axis, float area_start, float size,
                         float start_inset, float end_inset);

void ResolveIntrinsicRatio(LayoutObject* item, Constraints& constraints);

Constraints ApplyPositionedAspectRatio(LayoutObject* item,
                                       Constraints constraints,
                                       bool stretch_width, bool stretch_height);

}  // namespace position_utils
}  // namespace lynx::starlight

#endif  // CORE_RENDERER_STARLIGHT_LAYOUT_WEB_POSITION_LAYOUT_H_

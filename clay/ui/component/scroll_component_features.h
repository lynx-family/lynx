// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMPONENT_SCROLL_COMPONENT_FEATURES_H_
#define CLAY_UI_COMPONENT_SCROLL_COMPONENT_FEATURES_H_

#include "build/build_config.h"
#include "core/renderer/dom/fiber/platform_types.h"

namespace clay {

inline constexpr bool kHasBuiltinBounceView =
    lynx::tasm::GetOSType() == lynx::tasm::OSType::kHarmony;
inline constexpr bool kSupportsHeaderConsumeGesture =
    lynx::tasm::GetOSType() == lynx::tasm::OSType::kAndroid ||
    lynx::tasm::GetOSType() == lynx::tasm::OSType::kHarmony;

}  // namespace clay

#endif  // CLAY_UI_COMPONENT_SCROLL_COMPONENT_FEATURES_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_XELEMENT_INPUT_KEYBOARD_SPACING_H_
#define PLATFORM_HARMONY_LYNX_XELEMENT_INPUT_KEYBOARD_SPACING_H_

#include "base/include/value/base_value.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"

namespace lynx::tasm::harmony {

inline float ResolveKeyboardSpacing(const lepus::Value& value, float previous,
                                    float screen_width, float pixel_ratio) {
  if (value.IsString()) {
    return LynxUnitUtils::ToVPFromUnitValue(value.StdString(), screen_width,
                                            pixel_ratio);
  }
  if (value.IsNumber()) {
    return static_cast<float>(value.Number());
  }
  return value.IsNil() ? 0.f : previous;
}

}  // namespace lynx::tasm::harmony

#endif  // PLATFORM_HARMONY_LYNX_XELEMENT_INPUT_KEYBOARD_SPACING_H_

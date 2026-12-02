// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMPONENT_TEXT_TTTEXT_HEADERS_H_
#define CLAY_UI_COMPONENT_TEXT_TTTEXT_HEADERS_H_

#include <textra/textra_unicode.h>

namespace clay {

inline bool HasUnicodeBinaryProperty(uint32_t codepoint,
                                     textra_unicode_property_t property) {
  textra_bool_t value = TEXTRA_FALSE;
  return textra_unicode_has_binary_property(codepoint, property, &value) ==
             TEXTRA_STATUS_OK &&
         value == TEXTRA_TRUE;
}

}  // namespace clay

#endif  // CLAY_UI_COMPONENT_TEXT_TTTEXT_HEADERS_H_

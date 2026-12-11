// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <limits>

#include "clay/ui/component/text/tttext_headers.h"
#include "clay/ui/shadow/icu_substitute.h"

namespace clay::icu_substitute {

bool IsCJKCharacter(uint32_t unicode) {
  textra_bool_t value = TEXTRA_FALSE;
  return textra_unicode_is_cjk(unicode, &value) == TEXTRA_STATUS_OK &&
         value == TEXTRA_TRUE;
}

bool IsRTLCharacter(const std::u16string& text) {
  if (text.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
    return false;
  textra_bool_t value = TEXTRA_FALSE;
  return textra_unicode_is_rtl(reinterpret_cast<const uint16_t*>(text.data()),
                               static_cast<uint32_t>(text.size()),
                               &value) == TEXTRA_STATUS_OK &&
         value == TEXTRA_TRUE;
}

}  // namespace clay::icu_substitute

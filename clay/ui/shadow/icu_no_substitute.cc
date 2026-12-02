// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <unicode/ubidi.h>
#include <unicode/uscript.h>

#include "clay/ui/shadow/icu_substitute.h"

namespace clay {
namespace icu_substitute {

bool IsCJKCharacter(uint32_t unicode) {
  UErrorCode status = U_ZERO_ERROR;
  UScriptCode script = uscript_getScript(unicode, &status);
  return (script == USCRIPT_HAN || script == USCRIPT_HIRAGANA ||
          script == USCRIPT_KATAKANA);
}

bool IsRTLCharacter(const std::u16string& text) {
  UErrorCode status = U_ZERO_ERROR;
  UBiDi* bidi = ubidi_openSized(text.length(), 0, &status);
  // There are differences between uchar types on the Windows platform and uchar
  // types on other platforms.
  const UChar* text_ptr = reinterpret_cast<const UChar*>(text.data());
  ubidi_setPara(bidi, text_ptr, text.length(), UBIDI_DEFAULT_LTR, nullptr,
                &status);
  UBiDiDirection direction = ubidi_getDirection(bidi);

  ubidi_close(bidi);

  return direction == UBIDI_RTL;
}

}  // namespace icu_substitute
}  // namespace clay

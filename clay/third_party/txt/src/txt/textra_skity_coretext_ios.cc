// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/txt/textra_skity_font_source.h"

#include <skity/text/ports/typeface_ct.hpp>

namespace textra::skity_cpp {

const SkityCoreTextFontAccess* GetSkityCoreTextFontAccess() {
  static const SkityCoreTextFontAccess access{
      [](const std::shared_ptr<skity::Typeface>& face) -> const void* {
        return skity::TypefaceCT::CTFontFromTypeface(face);
      },
      [](const void* font) {
        return skity::TypefaceCT::TypefaceFromCTFont(
            static_cast<CTFontRef>(font));
      },
  };
  return &access;
}

}  // namespace textra::skity_cpp

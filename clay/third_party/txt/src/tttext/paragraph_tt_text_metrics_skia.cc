// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"

#include <textra/style.h>

#include "clay/third_party/txt/src/txt/font_collection_skia.h"

namespace txt {

std::shared_ptr<tttext::ITypefaceHelper> ParagraphTTText::FindTypeface(
    const tttext::Style& style) const {
  if (font_collection_ == nullptr || style.GetTextSize() <= 0) {
    return nullptr;
  }
  auto collection = font_collection_->CreateTTFontCollection();
  if (!collection) {
    return nullptr;
  }
  auto typefaces = collection->findTypefaces(style.GetFontDescriptor());
  return typefaces.empty() ? nullptr : typefaces.front();
}

void ParagraphTTText::PopulateBackendFontRunMetrics(tttext::ITypefaceHelper&,
                                                    float,
                                                    FontRunMetrics& out) {
  // The Skia TTText helper does not expose a backend-specific x-height or
  // resolved family. Leave those fields at their unset defaults and keep
  // `x_height_available` / `family_resolved` false; the common TTText
  // ascent/descent/top/bottom read by the caller is still reported separately.
  out.x_height_available = false;
}

}  // namespace txt

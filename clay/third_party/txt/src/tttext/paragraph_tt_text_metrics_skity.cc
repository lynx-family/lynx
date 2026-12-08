// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"

#include <textra/platform/skity/skity_typeface_helper.h>
#include <textra/style.h>

#include "clay/third_party/txt/src/txt/font_collection_skity.h"

namespace txt {

std::shared_ptr<tttext::ITypefaceHelper> ParagraphTTText::FindTypeface(
    const tttext::Style& style) const {
  if (font_collection_ == nullptr || style.GetTextSize() <= 0) {
    return nullptr;
  }
  auto collection =
      font_collection_->GetIFontCollection(variation_font_manager_);
  auto typefaces = collection.findTypefaces(style.GetFontDescriptor());
  return typefaces.empty() ? nullptr : typefaces.front();
}

void ParagraphTTText::PopulateBackendFontRunMetrics(
    tttext::ITypefaceHelper& typeface,
    float text_size,
    FontRunMetrics& out) {
  // The Skity font managers return SkityTypefaceHelper instances.
  auto& helper = static_cast<skity::textlayout::SkityTypefaceHelper&>(typeface);
  auto skity_typeface = helper.GetTypeface();
  if (!skity_typeface) {
    return;
  }

  const auto descriptor = skity_typeface->GetFontDescriptor();
  if (!descriptor.family_name.empty()) {
    out.font_family = descriptor.family_name;
    out.family_resolved = true;
  }
  skity::Font font(skity_typeface, text_size);
  skity::FontMetrics metrics;
  font.GetMetrics(&metrics);
  out.x_height = metrics.x_height_;
  out.x_height_available = true;
  out.top = metrics.top_;
  out.bottom = metrics.bottom_;
}

}  // namespace txt

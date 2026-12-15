// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>
#include <optional>
#include <utility>

#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/txt/font_collection_skia.h"
#include "third_party/skia/include/core/SkFont.h"
#include "third_party/skia/include/core/SkFontMetrics.h"

namespace txt {

std::optional<textra_font_metrics_t> FontCollection::GetFontInfo(
    const textra_style_t* style) {
  const auto collection = CreateTTFontCollection();
  const auto& fonts = *collection;
  return FindTTTextFontMetrics(
      style,
      [&](const char* family, float size,
          const textra_font_style_t& style_descriptor)
          -> std::optional<textra_font_metrics_t> {
        textra_font_metrics_t result{};
        result.struct_size = sizeof(result);
        result.font_size = size;
        const std::array<SkFontMgr*, 4> managers = {
            fonts.dynamic_manager.get(), fonts.asset_manager.get(),
            fonts.test_manager.get(),
            fonts.enable_fallback ? fonts.default_manager.get() : nullptr};
        const SkFontStyle font_style(
            style_descriptor.weight, style_descriptor.width,
            static_cast<SkFontStyle::Slant>(style_descriptor.slant));
        sk_sp<SkTypeface> face;
        for (auto* manager : managers) {
          if (manager && (face = manager->matchFamilyStyle(family, font_style)))
            break;
        }
        if (!face) {
          for (auto* manager : managers) {
            if (manager &&
                (face = manager->legacyMakeTypeface(family, font_style)))
              break;
          }
        }
        if (face) {
          SkFont font(std::move(face), size);
          SkFontMetrics metrics{};
          font.getMetrics(&metrics);
          result.ascent = metrics.fAscent;
          result.descent = metrics.fDescent;
          return result;
        }
        return std::nullopt;
      });
}

}  // namespace txt

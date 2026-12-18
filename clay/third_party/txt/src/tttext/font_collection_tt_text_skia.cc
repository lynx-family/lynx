// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>
#include <optional>
#include <utility>

#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/txt/font_collection_skia.h"
#include "clay/third_party/txt/src/txt/font_run_metrics.h"
#include "third_party/skia/include/core/SkFont.h"
#include "third_party/skia/include/core/SkFontMetrics.h"
#include "third_party/skia/include/core/SkString.h"
#include "third_party/skia/include/core/SkTypeface.h"

namespace txt {

std::optional<textra_font_metrics_t> FontCollection::GetFontInfo(
    const textra_style_t* style,
    FontRunMetrics* run_metrics) {
  const auto collection = CreateTTFontCollection();
  const auto& fonts = *collection;
  return FindTTTextFontMetrics(
      style, run_metrics == nullptr,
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
          if (run_metrics) {
            const auto resolved = face->fontStyle();
            run_metrics->typeface_id = face->uniqueID();
            run_metrics->font_weight = resolved.weight();
            run_metrics->font_slant = static_cast<int>(resolved.slant());
            run_metrics->identity_available = true;
            SkString name;
            face->getFamilyName(&name);
            run_metrics->font_family = name.c_str();
            run_metrics->family_resolved = !run_metrics->font_family.empty();
          }
          SkFont font(std::move(face), size);
          SkFontMetrics metrics{};
          font.getMetrics(&metrics);
          result.ascent = metrics.fAscent;
          result.descent = metrics.fDescent;
          result.top = metrics.fTop;
          result.bottom = metrics.fBottom;
          if (run_metrics) {
            run_metrics->x_height = metrics.fXHeight;
            run_metrics->x_height_available = true;
          }
          return result;
        }
        return std::nullopt;
      });
}

}  // namespace txt

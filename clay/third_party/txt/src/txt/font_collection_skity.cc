// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/txt/font_collection_skity.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <list>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <skity/text/font.hpp>
#include "base/trace/native/trace_event.h"
#include "clay/fml/logging.h"
#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/txt/font_run_metrics.h"
#include "clay/third_party/txt/src/txt/platform.h"
#include "clay/third_party/txt/src/txt/text_style.h"

namespace txt {

FontCollection::FamilyKey::FamilyKey(const std::vector<std::string>& families,
                                     const std::string& loc) {
  locale = loc;

  std::stringstream stream;
  for_each(families.begin(), families.end(),
           [&stream](const std::string& str) { stream << str << ','; });
  font_families = stream.str();
}

bool FontCollection::FamilyKey::operator==(
    const FontCollection::FamilyKey& other) const {
  return font_families == other.font_families && locale == other.locale;
}

size_t FontCollection::FamilyKey::Hasher::operator()(
    const FontCollection::FamilyKey& key) const {
  return std::hash<std::string>()(key.font_families) ^
         std::hash<std::string>()(key.locale);
}

FontCollection::FontCollection() : enable_font_fallback_(true) {}

FontCollection::~FontCollection() {}

size_t FontCollection::GetFontManagersCount() const {
  return GetFontManagerOrder().size();
}

void FontCollection::SetupDefaultFontManager(
    uint32_t font_initialization_data) {
  SetDefaultFontManager(GetDefaultFontManager(font_initialization_data));
}

void FontCollection::SetDefaultFontManager(
    std::shared_ptr<skity::FontManager> font_manager) {
  std::atomic_store(&default_font_manager_, std::move(font_manager));
  ClearFontFamilyCache();
}

void FontCollection::SetAssetFontManager(
    std::shared_ptr<skity::FontManager> font_manager) {
  std::atomic_store(&asset_font_manager_, std::move(font_manager));
  ClearFontFamilyCache();
}

// Return the available font managers in the order they should be queried.
std::vector<std::shared_ptr<skity::FontManager>>
FontCollection::GetFontManagerOrder() const {
  std::vector<std::shared_ptr<skity::FontManager>> order;
  if (auto manager = GetInstalledDefaultFontManager()) {
    order.push_back(std::move(manager));
  }
  if (auto manager = std::atomic_load(&asset_font_manager_)) {
    order.push_back(std::move(manager));
  }
  return order;
}

void FontCollection::DisableFontFallback() {
  enable_font_fallback_ = false;
}

void FontCollection::ClearFontFamilyCache() {
  font_cache_generation_.fetch_add(1, std::memory_order_release);
}

FontCollection::TTFontCollection FontCollection::GetIFontCollection(
    const std::shared_ptr<DynamicFontManager>& dynamic_font_manager) const {
  auto manager = GetInstalledDefaultFontManager();
#if !defined(OS_WIN)
  assert(manager != nullptr);
#endif
  return {std::move(manager), std::atomic_load(&asset_font_manager_),
          dynamic_font_manager};
}

std::optional<textra_font_metrics_t> FontCollection::GetFontInfo(
    const textra_style_t* style,
    const std::shared_ptr<DynamicFontManager>& dynamic_font_manager,
    FontRunMetrics* run_metrics) {
  const auto fonts = GetIFontCollection(dynamic_font_manager);
  return FindTTTextFontMetrics(
      style, run_metrics == nullptr,
      [&](const char* family, float size,
          const textra_font_style_t& style_descriptor)
          -> std::optional<textra_font_metrics_t> {
        textra_font_metrics_t result{};
        result.struct_size = sizeof(result);
        result.font_size = size;
        const std::array<skity::FontManager*, 3> managers = {
            fonts.dynamic_manager.get(), fonts.asset_manager.get(),
            fonts.default_manager.get()};
        const skity::FontStyle font_style(
            style_descriptor.weight, static_cast<int>(style_descriptor.width),
            static_cast<skity::FontStyle::Slant>(style_descriptor.slant));
        for (auto* manager : managers) {
          if (!manager)
            continue;
          auto face = std::string_view(family) == "sans-serif"
                          ? manager->GetDefaultTypeface(font_style)
                          : manager->MatchFamilyStyle(family, font_style);
          if (!face)
            continue;
          if (run_metrics) {
            const auto resolved = face->GetFontStyle();
            run_metrics->typeface_id = face->TypefaceId();
            run_metrics->font_weight = resolved.weight();
            run_metrics->font_slant = static_cast<int>(resolved.slant());
            run_metrics->identity_available = true;
            run_metrics->font_family = face->GetFontDescriptor().family_name;
            run_metrics->family_resolved = !run_metrics->font_family.empty();
          }
          skity::Font font(std::move(face), size);
          font.SetHinting(skity::Font::FontHinting::kSlight);
          skity::FontMetrics metrics{};
          font.GetMetrics(&metrics);
          result.ascent = metrics.ascent_;
          result.descent = metrics.descent_;
          result.top = metrics.top_;
          result.bottom = metrics.bottom_;
          if (run_metrics) {
            run_metrics->x_height = metrics.x_height_;
            run_metrics->x_height_available = true;
          }
          return result;
        }
        return std::nullopt;
      });
}

FontCollection::VariationFontFamilies FontCollection::GetVariationFontFamilies(
    const std::vector<std::string>& font_families,
    const skity::FontStyle& font_style,
    const FontVariations& font_variations,
    const std::shared_ptr<DynamicFontManager>& dynamic_font_manager) {
  VariationFontFamilies result;
  result.font_families.reserve(std::max<size_t>(font_families.size(), 1));
  if (!dynamic_font_manager || font_variations.GetAxisValues().empty()) {
    result.font_families = font_families;
    return result;
  }

  auto default_manager = GetInstalledDefaultFontManager();
  auto asset_manager = std::atomic_load(&asset_font_manager_);
  const auto match_typeface = [&](const std::string& family) {
    const auto match = [&](const std::shared_ptr<skity::FontManager>& manager) {
      if (!manager) {
        return std::shared_ptr<skity::Typeface>();
      }
      if (family == "sans-serif") {
        return manager->GetDefaultTypeface(font_style);
      }
      return manager->MatchFamilyStyle(family.c_str(), font_style);
    };

    auto typeface = match(asset_manager);
    return typeface ? typeface : match(default_manager);
  };

  const auto register_variation =
      [&](const std::shared_ptr<skity::Typeface>& base_typeface) {
        return dynamic_font_manager->GetOrCreateVariation(
            base_typeface, font_variations.GetAxisValues());
      };

  const auto set_primary_style = [&](const auto& variation) {
    if (!variation) {
      return;
    }
    result.font_style = variation->font_style;
    result.overrides_weight = variation->overrides_weight;
    result.overrides_width = variation->overrides_width;
    result.overrides_slant = variation->overrides_slant;
  };

  if (font_families.empty()) {
    if (default_manager) {
      auto variation =
          register_variation(default_manager->GetDefaultTypeface(font_style));
      set_primary_style(variation);
      if (variation) {
        result.font_families.emplace_back(variation->family_name);
      }
    }
    return result;
  }

  bool resolved_primary_typeface = false;
  for (const auto& family : font_families) {
    auto base_typeface = match_typeface(family);
    auto variation = register_variation(base_typeface);
    if (!resolved_primary_typeface && base_typeface) {
      resolved_primary_typeface = true;
      set_primary_style(variation);
    }
    if (variation) {
      result.font_families.emplace_back(variation->family_name);
    } else {
      result.font_families.emplace_back(family);
    }
  }
  return result;
}

}  // namespace txt

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/txt/font_collection_skity.h"

#include <algorithm>
#include <cassert>
#include <list>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/trace/native/trace_event.h"
#include "clay/fml/logging.h"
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
  default_font_manager_ = GetDefaultFontManager(font_initialization_data);
}

void FontCollection::SetDefaultFontManager(
    std::shared_ptr<skity::FontManager> font_manager) {
  default_font_manager_ = std::move(font_manager);
}

void FontCollection::SetAssetFontManager(
    std::shared_ptr<skity::FontManager> font_manager) {
  asset_font_manager_ = std::move(font_manager);
}

// Return the available font managers in the order they should be queried.
std::vector<std::shared_ptr<skity::FontManager>>
FontCollection::GetFontManagerOrder() const {
  std::vector<std::shared_ptr<skity::FontManager>> order;
  if (default_font_manager_) {
    order.push_back(default_font_manager_);
  }
  if (asset_font_manager_) {
    order.push_back(asset_font_manager_);
  }
  return order;
}

void FontCollection::DisableFontFallback() {
  enable_font_fallback_ = false;
}

void FontCollection::ClearFontFamilyCache() {}

std::shared_ptr<textra_text_layout_t> FontCollection::CreateTextLayout(
    const std::shared_ptr<DynamicFontManager>& dynamic_font_manager) {
  assert(default_font_manager_ != nullptr);
  // Retain the existing adapter's system-manager policy. Paragraph-local
  // variation aliases and asset fonts remain higher-priority sources.
  textra_host::SkityFontSource system(
      default_font_manager_ ? skity::FontManager::RefDefault() : nullptr,
      textra_host::SkityFamilyPolicy::kLegacy);
  textra_host::SkityFontSource asset(asset_font_manager_,
                                     textra_host::SkityFamilyPolicy::kLegacy);
  textra_host::SkityFontSource dynamic(dynamic_font_manager,
                                       textra_host::SkityFamilyPolicy::kLegacy);
  textra_text_layout_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.default_font_manager = system.Get();
  options.asset_font_manager = asset.Get();
  options.dynamic_font_manager = dynamic.Get();
  textra_host::Layout engine;
  if (!options.default_font_manager ||
      (asset_font_manager_ && !options.asset_font_manager) ||
      (dynamic_font_manager && !options.dynamic_font_manager) ||
      !CheckTTText(textra_host::CreateHandle(engine, textra_text_layout_create,
                                             &options)))
    return nullptr;
  system.Adopt();
  asset.Adopt();
  dynamic.Adopt();
  return {engine.release(), textra_text_layout_destroy};
}

std::optional<textra_backend_font_metrics_t> FontCollection::GetFontInfo(
    const textra_style_t* style,
    const std::shared_ptr<DynamicFontManager>& dynamic_font_manager) {
  TTFontProperties properties;
  if (!GetTTFontProperties(style, properties) || properties.size <= 0) {
    return std::nullopt;
  }
  std::vector<std::shared_ptr<skity::FontManager>> managers;
  if (dynamic_font_manager)
    managers.push_back(dynamic_font_manager);
  if (asset_font_manager_)
    managers.push_back(asset_font_manager_);
  if (default_font_manager_)
    managers.push_back(skity::FontManager::RefDefault());
  auto match = [&](const std::string& family) {
    for (const auto& manager : managers) {
      textra_host::SkityFontManager source{
          manager, textra_host::SkityFamilyPolicy::kLegacy};
      auto face = textra_host::MatchSkityFamily(
          source, family.c_str(), textra_host::SkityFontStyle(properties.style),
          true);
      if (face)
        return face;
    }
    return std::shared_ptr<skity::Typeface>();
  };
  std::shared_ptr<skity::Typeface> face;
  for (const auto& family : properties.families) {
    face = match(family);
    if (face)
      break;
  }
  if (!face)
    face = match("sans-serif");
  if (!face)
    return std::nullopt;
  skity::Font font(std::move(face), properties.size);
  font.SetHinting(skity::Font::FontHinting::kSlight);
  skity::FontMetrics metrics{};
  font.GetMetrics(&metrics);
  textra_backend_font_metrics_t result{};
  result.struct_size = sizeof(result);
  result.ascent = metrics.ascent_;
  result.descent = metrics.descent_;
  result.font_size = properties.size;
  return result;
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

    auto typeface = match(asset_font_manager_);
    return typeface ? typeface : match(default_font_manager_);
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
    if (default_font_manager_) {
      auto variation = register_variation(
          default_font_manager_->GetDefaultTypeface(font_style));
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

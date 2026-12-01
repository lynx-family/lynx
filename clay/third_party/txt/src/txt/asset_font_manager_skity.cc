// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "clay/third_party/txt/src/txt/asset_font_manager_skity.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <utility>

#include "build/build_config.h"
#include "clay/fml/logging.h"
#if defined(OS_IOS) || defined(OS_MAC) || defined(OS_OSX)
#include "skity/text/ports/typeface_ct.hpp"
#endif
#include "skity/text/typeface.hpp"

namespace txt {
namespace {

void AppendUint32(std::string& key, uint32_t value) {
  key.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

uint64_t NextVariationFontId() {
  static std::atomic<uint64_t> next_id{0};
  return next_id.fetch_add(1, std::memory_order_relaxed);
}

std::shared_ptr<skity::Typeface> MakeSkityVariation(
    const std::shared_ptr<skity::Typeface>& base_typeface,
    const skity::VariationPosition& position) {
  skity::FontArguments arguments;
  arguments
      .SetCollectionIndex(base_typeface->GetFontDescriptor().collection_index)
      .SetVariationDesignPosition(position);
  return base_typeface->MakeVariation(arguments);
}

#if defined(OS_IOS) || defined(OS_MAC) || defined(OS_OSX)
std::shared_ptr<skity::Typeface> MakeDarwinVariationWithoutCache(
    const std::shared_ptr<skity::Typeface>& base_typeface,
    const skity::VariationPosition& position) {
  CTFontRef base_font = skity::TypefaceCT::CTFontFromTypeface(base_typeface);
  if (!base_font) {
    return nullptr;
  }

  CFArrayRef variation_axes = CTFontCopyVariationAxes(base_font);
  if (!variation_axes) {
    return nullptr;
  }
  CFDictionaryRef old_variation = CTFontCopyVariation(base_font);
  const CFIndex axis_count = CFArrayGetCount(variation_axes);
  CFMutableDictionaryRef variation = CFDictionaryCreateMutable(
      kCFAllocatorDefault, axis_count, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  if (!variation) {
    if (old_variation) {
      CFRelease(old_variation);
    }
    CFRelease(variation_axes);
    return nullptr;
  }

  // CoreText expects a complete variation dictionary. Preserve every axis at
  // its current (or default) value, then override the requested coordinates.
  for (CFIndex i = 0; i < axis_count; ++i) {
    CFTypeRef axis_value = CFArrayGetValueAtIndex(variation_axes, i);
    if (CFGetTypeID(axis_value) != CFDictionaryGetTypeID()) {
      continue;
    }
    CFDictionaryRef axis = static_cast<CFDictionaryRef>(axis_value);
    CFNumberRef tag_ref = static_cast<CFNumberRef>(
        CFDictionaryGetValue(axis, kCTFontVariationAxisIdentifierKey));
    CFNumberRef default_ref = static_cast<CFNumberRef>(
        CFDictionaryGetValue(axis, kCTFontVariationAxisDefaultValueKey));
    if (!tag_ref || !default_ref) {
      continue;
    }

    int64_t tag = 0;
    float value = 0.f;
    if (!CFNumberGetValue(tag_ref, kCFNumberLongLongType, &tag) ||
        !CFNumberGetValue(default_ref, kCFNumberFloatType, &value)) {
      continue;
    }
    if (old_variation) {
      CFNumberRef old_value = static_cast<CFNumberRef>(
          CFDictionaryGetValue(old_variation, tag_ref));
      if (old_value) {
        CFNumberGetValue(old_value, kCFNumberFloatType, &value);
      }
    }
    for (const auto& [requested_tag, requested_value] :
         position.GetCoordinates()) {
      if (static_cast<uint32_t>(tag) == requested_tag) {
        value = requested_value;
        break;
      }
    }

    CFNumberRef value_ref =
        CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &value);
    if (value_ref) {
      CFDictionarySetValue(variation, tag_ref, value_ref);
      CFRelease(value_ref);
    }
  }
  if (old_variation) {
    CFRelease(old_variation);
  }
  CFRelease(variation_axes);

  CFMutableDictionaryRef attributes = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  if (!attributes) {
    CFRelease(variation);
    return nullptr;
  }
  CFDictionarySetValue(attributes, kCTFontVariationAttribute, variation);
  CFRelease(variation);

  CTFontDescriptorRef descriptor =
      CTFontDescriptorCreateWithAttributes(attributes);
  CFRelease(attributes);
  if (!descriptor) {
    return nullptr;
  }
  CTFontRef variant_font =
      CTFontCreateCopyWithAttributes(base_font, 0, nullptr, descriptor);
  CFRelease(descriptor);
  if (!variant_font) {
    return nullptr;
  }

  auto varied_typeface =
      skity::TypefaceCT::TypefaceFromCTFontWithoutCache(variant_font);
  CFRelease(variant_font);
  return varied_typeface;
}
#endif

}  // namespace

AssetFontManager::AssetFontManager(
    std::unique_ptr<FontAssetProvider> font_provider)
    : font_provider_(std::move(font_provider)) {
  FML_DCHECK(font_provider_ != nullptr);
}

AssetFontManager::~AssetFontManager() = default;

int AssetFontManager::OnCountFamilies() const {
  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  return font_provider_->GetFamilyCount();
}

std::string AssetFontManager::OnGetFamilyName(int index) const {
  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  return font_provider_->GetFamilyName(index);
}

std::shared_ptr<skity::FontStyleSet> AssetFontManager::OnCreateStyleSet(
    int index) const {
  FML_DCHECK(false);
  return nullptr;
}

std::shared_ptr<skity::FontStyleSet> AssetFontManager::OnMatchFamily(
    const char familyName[]) const {
  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  std::string family_name(familyName);
  return font_provider_->MatchFamily(family_name);
}

std::shared_ptr<skity::Typeface> AssetFontManager::OnMatchFamilyStyle(
    const char familyName[],
    const skity::FontStyle& style) const {
  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  auto font_style_set = font_provider_->MatchFamily(std::string(familyName));
  if (font_style_set == nullptr) {
    return nullptr;
  }
  return font_style_set->MatchStyle(style);
}

std::shared_ptr<skity::Typeface> AssetFontManager::OnMatchFamilyStyleCharacter(
    const char familyName[],
    const skity::FontStyle&,
    const char* bcp47[],
    int bcp47Count,
    skity::Unichar character) const {
  return nullptr;
}

std::shared_ptr<skity::Typeface> AssetFontManager::OnMakeFromData(
    std::shared_ptr<skity::Data> const&,
    int ttcIndex) const {
  FML_DCHECK(false);
  return nullptr;
}

std::shared_ptr<skity::Typeface> AssetFontManager::OnMakeFromFile(
    const char path[],
    int ttcIndex) const {
  FML_DCHECK(false);
  return nullptr;
}

std::shared_ptr<skity::Typeface> AssetFontManager::OnGetDefaultTypeface(
    skity::FontStyle const& font_style) const {
  return nullptr;
}

DynamicFontManager::DynamicFontManager()
    : AssetFontManager(std::make_unique<TypefaceFontAssetProvider>()) {}

std::optional<DynamicFontManager::VariationTypeface>
DynamicFontManager::GetOrCreateVariation(
    const std::shared_ptr<skity::Typeface>& base_typeface,
    const std::map<std::string, float>& axis_values) {
  if (!base_typeface) {
    return std::nullopt;
  }

  // The input map already orders the axes. Use the normalized key directly
  // for lookup and only materialize backend coordinates on a cache miss.
  std::string cache_key;
  AppendUint32(cache_key, base_typeface->TypefaceId());
  const auto supported_axes = base_typeface->GetVariationDesignParameters();
  for (const auto& [axis, value] : axis_values) {
    if (axis.size() != 4 || !std::isfinite(value)) {
      continue;
    }
    const auto tag = skity::SetFourByteTag(axis[0], axis[1], axis[2], axis[3]);
    const auto supported =
        std::find_if(supported_axes.begin(), supported_axes.end(),
                     [tag](const skity::VariationAxis& candidate) {
                       return candidate.tag == tag;
                     });
    if (supported == supported_axes.end()) {
      continue;
    }
    const float clamped = std::clamp(value, supported->min, supported->max);
    cache_key.append(axis);
    cache_key.append(reinterpret_cast<const char*>(&clamped), sizeof(clamped));
  }
  if (cache_key.size() == sizeof(uint32_t)) {
    return std::nullopt;
  }

  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  auto cached = variation_typefaces_.find(cache_key);
  if (cached != variation_typefaces_.end()) {
    return cached->second;
  }

  static_assert(sizeof(float) == sizeof(uint32_t));
  skity::VariationPosition position;
  VariationTypeface result;
  for (size_t offset = sizeof(uint32_t); offset < cache_key.size();
       offset += 4 + sizeof(float)) {
    const char* axis = cache_key.data() + offset;
    const auto tag = skity::SetFourByteTag(axis[0], axis[1], axis[2], axis[3]);
    float value;
    std::memcpy(&value, axis + 4, sizeof(value));
    position.AddCoordinate(tag, value);
    result.overrides_weight |= tag == skity::SetFourByteTag('w', 'g', 'h', 't');
    result.overrides_width |= tag == skity::SetFourByteTag('w', 'd', 't', 'h');
    result.overrides_slant |=
        tag == skity::SetFourByteTag('s', 'l', 'n', 't') ||
        tag == skity::SetFourByteTag('i', 't', 'a', 'l');
  }
#if defined(OS_IOS) || defined(OS_MAC) || defined(OS_OSX)
  constexpr auto kCoreTextFactory = skity::SetFourByteTag('c', 't', 'x', 't');
  auto varied_typeface =
      base_typeface->GetFontDescriptor().factory_id == kCoreTextFactory
          ? MakeDarwinVariationWithoutCache(base_typeface, position)
          : MakeSkityVariation(base_typeface, position);
#else
  auto varied_typeface = MakeSkityVariation(base_typeface, position);
#endif
  if (!varied_typeface) {
    return std::nullopt;
  }

  result.family_name =
      "__clay_internal_variable_font_" + std::to_string(NextVariationFontId());
  result.font_style = varied_typeface->GetFontStyle();
  static_cast<TypefaceFontAssetProvider&>(*font_provider_)
      .RegisterTypeface(std::move(varied_typeface), result.family_name);
  variation_typefaces_.emplace(std::move(cache_key), result);
  return result;
}

bool DynamicFontManager::HasVariations() const {
  std::lock_guard<std::mutex> lock(font_provider_mutex_);
  return !variation_typefaces_.empty();
}

}  // namespace txt

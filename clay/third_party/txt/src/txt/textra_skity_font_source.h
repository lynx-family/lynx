// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_FONT_SOURCE_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_FONT_SOURCE_H_

#include <textra/textra_font_descriptor.h>
#include <textra/textra_platform.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <skity/graphic/paint.hpp>
#include <skity/io/data.hpp>
#include <skity/text/font.hpp>
#include <skity/text/font_descriptor.hpp>
#include <skity/text/font_manager.hpp>
#include <utility>
#include <vector>

namespace textra::skity_cpp {
enum class SkityFamilyPolicy { kCss, kLegacy, kWebKitLegacy };

struct SkityCoreTextFontAccess {
  const void* (*export_font)(const std::shared_ptr<skity::Typeface>&);
  std::shared_ptr<skity::Typeface> (*import_font)(const void*);
};

const SkityCoreTextFontAccess* GetSkityCoreTextFontAccess();

struct ProviderTypeface {
  std::shared_ptr<skity::Typeface> face;
  const void* platform_font;
  std::once_flag data_once;
  std::shared_ptr<skity::Data> data;

  const skity::Data* Data() {
    std::call_once(data_once, [this] { data = face->GetData(); });
    return data.get();
  }
};

inline const skity::Font& NativeFont(const textra_font_t* font) {
  return *static_cast<const skity::Font*>(textra_font_get_native_font(font));
}

inline textra_rect_t Bounds(const skity::Rect& rect) {
  return {rect.Left(), rect.Top(), rect.Right(), rect.Bottom()};
}

inline textra_font_em_height_t SkityFontEmHeight(const skity::Typeface& face,
                                                 const skity::Font& font,
                                                 float size) {
  float ascent = 0.f;
  float descent = 0.f;
  uint8_t metrics[4]{};
  if (face.GetTableData(0x4f532f32u, 68, sizeof(metrics), metrics) ==
      sizeof(metrics)) {
    ascent = static_cast<int16_t>((metrics[0] << 8) | metrics[1]);
    descent = -static_cast<int16_t>((metrics[2] << 8) | metrics[3]);
  }
  if (ascent < 0 || descent < 0 || ascent + descent <= 0 || size < 0) {
    skity::FontMetrics fallback{};
    font.GetMetrics(&fallback);
    ascent = -fallback.ascent_;
    descent = fallback.descent_;
  }
  if (ascent >= 0 && descent >= 0 && ascent + descent > 0 && size >= 0) {
    ascent = ascent * size / (ascent + descent);
    descent = size - ascent;
  }
  return {sizeof(textra_font_em_height_t), ascent, descent};
}

inline const textra_backend_typeface_api_t* SkityTypefaceCallbacks() {
  static const auto callbacks = [] {
    textra_backend_typeface_api_t api{};
    api.struct_size = sizeof(api);
    api.version = TEXTRA_ABI_VERSION;
    api.destroy = [](void*, void* value) {
      delete static_cast<ProviderTypeface*>(value);
    };
    api.create_font = [](void*, void* value, float size, void** out) {
      auto* font = new (std::nothrow)
          skity::Font(static_cast<ProviderTypeface*>(value)->face, size);
      *out = font;
      if (!font)
        return TEXTRA_STATUS_OUT_OF_MEMORY;
      font->SetHinting(skity::Font::FontHinting::kSlight);
      font->SetSubpixel(true);
      font->SetBaselineSnap(true);
      return TEXTRA_STATUS_OK;
    };
    auto& font = api.font_callbacks;
    font.destroy = [](void*, void* value) {
      delete static_cast<skity::Font*>(value);
    };
    font.horizontal_advance = [](void*, const textra_font_t* value,
                                 uint16_t glyph, float* out) {
      NativeFont(value).GetWidths(&glyph, 1, out);
      return TEXTRA_STATUS_OK;
    };
    font.horizontal_advances = [](void*, const textra_font_t* value,
                                  const uint16_t* glyphs, uint32_t count,
                                  float* out) {
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      if (count)
        NativeFont(value).GetWidths(glyphs, static_cast<int>(count), out);
      return TEXTRA_STATUS_OK;
    };
    font.width_bound = [](void*, const textra_font_t* value, uint16_t glyph,
                          textra_rect_t* out) {
      skity::Rect rect;
      NativeFont(value).GetWidthsBounds(&glyph, 1, nullptr, &rect,
                                        skity::Paint());
      *out = Bounds(rect);
      return TEXTRA_STATUS_OK;
    };
    font.width_bounds = [](void*, const textra_font_t* value,
                           const uint16_t* glyphs, uint32_t count,
                           textra_rect_t* out) {
      *out = {};
      if (!count)
        return TEXTRA_STATUS_OK;
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      auto rects =
          std::unique_ptr<skity::Rect[]>(new (std::nothrow) skity::Rect[count]);
      if (!rects)
        return TEXTRA_STATUS_OUT_OF_MEMORY;
      NativeFont(value).GetWidthsBounds(glyphs, static_cast<int>(count),
                                        nullptr, rects.get(), skity::Paint());
      *out = Bounds(rects[0]);
      for (uint32_t i = 1; i < count; ++i) {
        out->top = std::min(out->top, rects[i].Top());
        out->bottom = std::max(out->bottom, rects[i].Bottom());
        out->right += rects[i].Width();
      }
      return TEXTRA_STATUS_OK;
    };
    font.get_metrics = [](void*, const textra_font_t* value,
                          textra_font_metrics_t* out) {
      skity::FontMetrics metrics{};
      NativeFont(value).GetMetrics(&metrics);
      *out = textra_font_metrics_make(metrics.ascent_, metrics.descent_,
                                      textra_font_get_size(value));
      return TEXTRA_STATUS_OK;
    };
    font.em_height = [](void*, const textra_font_t* value,
                        textra_font_em_height_t* out) {
      auto* face = static_cast<ProviderTypeface*>(
          textra_font_get_native_typeface(value));
      *out = SkityFontEmHeight(*face->face, NativeFont(value),
                               textra_font_get_size(value));
      return TEXTRA_STATUS_OK;
    };
    api.font_data = [](void*, void* value, const void** out) {
      const auto* data = static_cast<ProviderTypeface*>(value)->Data();
      *out = data ? data->RawData() : nullptr;
      return data ? TEXTRA_STATUS_OK : TEXTRA_STATUS_UNSUPPORTED;
    };
    api.font_data_size = [](void*, void* value, uint64_t* out) {
      const auto* data = static_cast<ProviderTypeface*>(value)->Data();
      *out = data ? data->Size() : 0;
      return data ? TEXTRA_STATUS_OK : TEXTRA_STATUS_UNSUPPORTED;
    };
    api.font_index = [](void*, void* value, int32_t* out) {
      *out = static_cast<ProviderTypeface*>(value)
                 ->face->GetFontDescriptor()
                 .collection_index;
      return TEXTRA_STATUS_OK;
    };
    api.unichar_to_glyph = [](void*, void* value, uint32_t codepoint,
                              uint32_t variation_selector, uint16_t* out) {
      if (variation_selector)
        return TEXTRA_STATUS_UNSUPPORTED;
      *out = static_cast<ProviderTypeface*>(value)->face->UnicharToGlyph(
          codepoint);
      return TEXTRA_STATUS_OK;
    };
    api.unichars_to_glyphs = [](void*, void* value, const uint32_t* codepoints,
                                uint32_t count, uint16_t* out) {
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      if (count)
        static_cast<ProviderTypeface*>(value)->face->UnicharsToGlyphs(
            codepoints, static_cast<int>(count), out);
      return TEXTRA_STATUS_OK;
    };
    api.units_per_em = [](void*, void* value, uint32_t* out) {
      *out = static_cast<ProviderTypeface*>(value)->face->GetUnitsPerEm();
      return TEXTRA_STATUS_OK;
    };
    api.font_style = [](void*, void* value, textra_font_style_t* out) {
      const auto style =
          static_cast<ProviderTypeface*>(value)->face->GetFontStyle();
      out->weight = static_cast<uint16_t>(style.weight());
      out->width = static_cast<uint8_t>(style.width());
      out->slant = static_cast<textra_font_slant_t>(style.slant());
      return TEXTRA_STATUS_OK;
    };
    api.get_native_font = [](void*, void* value, const void** out) {
      const auto& face = *static_cast<ProviderTypeface*>(value);
      *out = face.platform_font ? face.platform_font : face.face.get();
      return TEXTRA_STATUS_OK;
    };
    api.supports_table_access = [](void*, void*, textra_bool_t* out) {
      *out = TEXTRA_TRUE;
      return TEXTRA_STATUS_OK;
    };
    api.get_table_data = [](void*, void* value, uint32_t tag, uint64_t offset,
                            uint64_t length, void* data, uint64_t* out) {
      const auto& face = static_cast<ProviderTypeface*>(value)->face;
      const auto size = face->GetTableSize(tag);
      if (!data)
        *out = size;
      else if (offset >= size)
        *out = 0;
      else
        *out = face->GetTableData(
            tag, static_cast<size_t>(offset),
            static_cast<size_t>(std::min<uint64_t>(length, size - offset)),
            data);
      return TEXTRA_STATUS_OK;
    };
    return api;
  }();
  return &callbacks;
}

inline textra_status_t WrapSkityTypeface(
    std::shared_ptr<skity::Typeface> face,
    void** out,
    const SkityCoreTextFontAccess* core_text = nullptr) {
  *out = nullptr;
  if (!face)
    return TEXTRA_STATUS_OK;
  const void* platform_font =
      core_text ? core_text->export_font(face) : nullptr;
  if (core_text && !platform_font)
    return TEXTRA_STATUS_UNSUPPORTED;
  *out = new (std::nothrow)
      ProviderTypeface{std::move(face), platform_font, {}, {}};
  return *out ? TEXTRA_STATUS_OK : TEXTRA_STATUS_OUT_OF_MEMORY;
}

class SkityFontSource {
  struct Provider {
    std::shared_ptr<skity::FontManager> manager;
    SkityFamilyPolicy policy;
    const SkityCoreTextFontAccess* core_text;
  };
  static skity::FontStyle Style(const textra_font_style_t& value) {
    return {value.weight, static_cast<int>(value.width),
            static_cast<skity::FontStyle::Slant>(value.slant)};
  }
  static textra_status_t Match(void*,
                               void* object,
                               const char* family,
                               const textra_font_style_t* style,
                               void** out) {
    auto& provider = *static_cast<Provider*>(object);
    if (provider.policy == SkityFamilyPolicy::kWebKitLegacy) {
      auto set = provider.manager->MatchFamily(family);
      return WrapSkityTypeface(set ? set->MatchStyle(Style(*style)) : nullptr,
                               out, provider.core_text);
    }
    if (!family || std::strcmp(family, "sans-serif") == 0)
      return WrapSkityTypeface(
          provider.manager->GetDefaultTypeface(Style(*style)), out,
          provider.core_text);
    return WrapSkityTypeface(
        provider.manager->MatchFamilyStyle(family, Style(*style)), out,
        provider.core_text);
  }
  static const textra_backend_font_manager_api_t& Callbacks() {
    static const auto table = [] {
      textra_backend_font_manager_api_t api{};
      api.struct_size = sizeof(api);
      api.version = TEXTRA_ABI_VERSION;
      api.destroy = [](void*, void* p) { delete static_cast<Provider*>(p); };
      api.count_families = [](void*, void* p, int32_t* out) {
        *out = static_cast<Provider*>(p)->manager->CountFamilies();
        return TEXTRA_STATUS_OK;
      };
      api.match_family_style = Match;
      api.match_generic_family = Match;
      api.match_family_style_literal = [](void* u, void* p, const char* family,
                                          const textra_font_style_t* style,
                                          void** out) {
        auto& provider = *static_cast<Provider*>(p);
        if (provider.policy != SkityFamilyPolicy::kCss)
          return Match(u, p, family, style, out);
        return WrapSkityTypeface(
            provider.manager->MatchFamilyStyle(family, Style(*style)), out,
            provider.core_text);
      };
      api.legacy_make_typeface = api.match_generic_family;
      api.legacy_make_typeface_literal = api.match_family_style_literal;
      api.match_family_style_character =
          [](void*, void* p, const char* family,
             const textra_font_style_t* style, const char* const* languages,
             uint32_t count, uint32_t character, void** out) {
            std::vector<const char*> tags;
            if (count)
              tags.assign(languages, languages + count);
            auto& provider = *static_cast<Provider*>(p);
            return WrapSkityTypeface(
                provider.manager->MatchFamilyStyleCharacter(
                    family, Style(*style), tags.data(), count, character),
                out, provider.core_text);
          };
      api.make_from_file = [](void*, void* p, const char* path, int32_t index,
                              void** out) {
        auto& provider = *static_cast<Provider*>(p);
        return WrapSkityTypeface(provider.manager->MakeFromFile(path, index),
                                 out, provider.core_text);
      };
      api.create_typeface_from_native_font = [](void*, void* p,
                                                const void* font, void** out) {
        *out = nullptr;
        if (!font)
          return TEXTRA_STATUS_INVALID_ARGUMENT;
        const auto* core_text = static_cast<Provider*>(p)->core_text;
        if (core_text) {
          return WrapSkityTypeface(core_text->import_font(font), out,
                                   core_text);
        }
        auto face =
            static_cast<const skity::Typeface*>(font)->weak_from_this().lock();
        return face ? WrapSkityTypeface(
                          std::const_pointer_cast<skity::Typeface>(face), out)
                    : TEXTRA_STATUS_INVALID_ARGUMENT;
      };
      api.get_native_font = [](void*, void*, void* face, const void** out) {
        return SkityTypefaceCallbacks()->get_native_font(nullptr, face, out);
      };
      return api;
    }();
    return table;
  }

 public:
  static const textra_backend_font_manager_api_t& ManagerCallbacks() {
    return Callbacks();
  }
  explicit SkityFontSource(
      std::shared_ptr<skity::FontManager> manager,
      SkityFamilyPolicy policy = SkityFamilyPolicy::kCss,
      const textra_backend_font_manager_api_t* callbacks = nullptr) {
    if (manager) {
      const auto backend =
          textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
      const auto* core_text = backend == TEXTRA_RENDERING_BACKEND_SKITY_CORETEXT
                                  ? GetSkityCoreTextFontAccess()
                                  : nullptr;
      provider_.reset(new (std::nothrow)
                          Provider{std::move(manager), policy, core_text});
    }
    options_.struct_size = sizeof(options_);
    options_.font_manager = provider_.get();
    options_.manager_callbacks = callbacks ? callbacks : &Callbacks();
    options_.typeface_callbacks = SkityTypefaceCallbacks();
  }
  const textra_font_manager_options_t* Get() const {
    return provider_ && options_.typeface_callbacks ? &options_ : nullptr;
  }
  void Adopt() { provider_.release(); }

 private:
  std::unique_ptr<Provider> provider_;
  textra_font_manager_options_t options_{};
};
}  // namespace textra::skity_cpp
#endif  // CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_FONT_SOURCE_H_

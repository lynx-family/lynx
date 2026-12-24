// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstring>
#include <memory>
#include <type_traits>

#include "clay/third_party/txt/src/tttext/paragraph_builder_tt_text.h"

#include <vector>

#include "base/include/string/string_utils.h"
#include "clay/fml/logging.h"
#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/txt/text_decoration.h"

namespace txt {

ParagraphBuilderTTText::ParagraphBuilderTTText(
    const ParagraphStyle& style,
    const std::shared_ptr<FontCollection>& font_collection)
    : font_collection_(font_collection) {
  ParagraphBuilderTTText::PushStyle(style.GetTextStyle());
  ToTTParaStyle(style);
  CheckTTText(textra_paragraph_style_set_default_style(
      paragraph_style_.get(), styles_.front().run.get()));
}
ParagraphBuilderTTText::~ParagraphBuilderTTText() = default;
void ParagraphBuilderTTText::PushStyle(const TextStyle& style) {
  styles_.emplace_front(style, *this);
}
void ParagraphBuilderTTText::Pop() {
  styles_.pop_front();
}
const TextStyle& ParagraphBuilderTTText::PeekStyle() {
  return styles_.front().text;
}
void ParagraphBuilderTTText::AddText(const std::u16string& text) {
  CreateParagraph();
  paragraph_->AddTextRun(styles_.front().run.get(), text);
}
void ParagraphBuilderTTText::AddPlaceholder(PlaceholderRun& span) {
  CreateParagraph();
  paragraph_->AddPlaceholder(styles_.front().run.get(), span, false);
}
std::unique_ptr<Paragraph> ParagraphBuilderTTText::Build() {
  CreateParagraph();
  return std::move(paragraph_);
}
void ParagraphBuilderTTText::AddText(const char* text, size_t len) {
  CreateParagraph();
  paragraph_->AddTextRun(styles_.front().run.get(), std::string(text, len));
}

textra_line_style_t ParagraphBuilderTTText::ToTTLineType(
    TextDecorationStyle decoration_style) {
  switch (decoration_style) {
    case TextDecorationStyle::kDashed:
      return TEXTRA_LINE_STYLE_DASHED;
    case TextDecorationStyle::kDotted:
      return TEXTRA_LINE_STYLE_DOTTED;
    case TextDecorationStyle::kDouble:
      return TEXTRA_LINE_STYLE_DOUBLE;
    case TextDecorationStyle::kSolid:
      return TEXTRA_LINE_STYLE_SOLID;
    case TextDecorationStyle::kWavy:
      return TEXTRA_LINE_STYLE_WAVY;
    default:
      return TEXTRA_LINE_STYLE_NONE;
  }
}

std::unique_ptr<textra_style_t,
                std::integral_constant<decltype(&textra_style_destroy),
                                       &textra_style_destroy>>
ParagraphBuilderTTText::ToTTStyle(const TextStyle& text_style) {
  const int32_t weight =
      (static_cast<int32_t>(text_style.font_weight) + 1) * 100;
  int32_t descriptor_weight = weight;
  uint32_t descriptor_width = TEXTRA_FONT_WIDTH_NORMAL;
  textra_font_slant_t descriptor_slant = TEXTRA_FONT_SLANT_UPRIGHT;
  bool use_synthetic_italic = text_style.font_style != FontStyle::normal;
#if defined(OS_LINUX) && defined(ENABLE_SKITY)
  // Let TTText match italic fonts and synthesize italic only when needed.
  if (use_synthetic_italic) {
    descriptor_slant = TEXTRA_FONT_SLANT_ITALIC;
  }
  use_synthetic_italic = false;
#endif
  auto resolve_font_families = [&]() -> std::vector<std::string> {
#if defined(ENABLE_SKITY)
    if (text_style.font_optical_sizing ||
        !text_style.font_variations.GetAxisValues().empty()) {
      skity::FontStyle::Slant slant = skity::FontStyle::kUpright_Slant;
      if (text_style.font_style == FontStyle::italic) {
        slant = skity::FontStyle::kItalic_Slant;
      } else if (text_style.font_style == FontStyle::oblique) {
        slant = skity::FontStyle::kOblique_Slant;
      }
      auto variation = font_collection_->GetVariationFontFamilies(
          text_style.font_families,
          skity::FontStyle(static_cast<int>(weight),
                           skity::FontStyle::kNormal_Width, slant),
          text_style.GetResolvedFontVariations(), variation_font_manager_);
      if (variation.font_style) {
        if (variation.overrides_weight) {
          descriptor_weight =
              static_cast<int32_t>(variation.font_style->weight());
        }
        if (variation.overrides_width) {
          descriptor_width =
              static_cast<uint32_t>(variation.font_style->width());
        }
        if (variation.overrides_slant) {
          descriptor_slant =
              static_cast<textra_font_slant_t>(variation.font_style->slant());
          use_synthetic_italic = false;
        }
      }
      return std::move(variation.font_families);
    }
#endif
    return text_style.font_families;
  };
  auto font_families = resolve_font_families();
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  std::unique_ptr<
      textra_font_descriptor_t,
      std::integral_constant<decltype(&textra_font_descriptor_destroy),
                             &textra_font_descriptor_destroy>>
      descriptor;
  textra_font_style_t font_style{descriptor_weight, descriptor_width,
                                 descriptor_slant};
  {
    textra_style_t* raw_style = nullptr;
    if (!CheckTTText(textra_style_create(&raw_style)))
      return nullptr;
    style.reset(raw_style);
  }
  {
    textra_font_descriptor_t* raw_descriptor = nullptr;
    if (!CheckTTText(textra_font_descriptor_create(&raw_descriptor)))
      return nullptr;
    descriptor.reset(raw_descriptor);
  }
  if (!CheckTTText(
          textra_font_descriptor_set_font_style(descriptor.get(), &font_style)))
    return nullptr;
  for (const auto& family : font_families) {
    if (!CheckTTText(textra_font_descriptor_add_family(
            descriptor.get(), family.data(), family.size(), true)))
      return nullptr;
  }
  const auto& font_features = text_style.font_features.GetFontFeatures();
  if (!font_features.empty()) {
    std::vector<textra_font_feature_t> features;
    features.reserve(font_features.size());
    for (const auto& [tag, value] : font_features) {
      if (tag.size() != 4 || value < 0) {
        continue;
      }
      textra_font_feature_t feature{};
      std::memcpy(feature.tag, tag.data(), sizeof(feature.tag));
      feature.value = static_cast<int32_t>(value);
      features.push_back(feature);
    }
    if (!features.empty() &&
        !CheckTTText(textra_font_descriptor_set_font_features(
            descriptor.get(), features.data(),
            static_cast<uint32_t>(features.size())))) {
      return nullptr;
    }
  }
  uint32_t foreground = text_style.color;
  uint32_t background = 0;
#if defined(ENABLE_SKITY)
  if (text_style.has_foreground) {
    foreground = text_style.foreground.GetColor();
  }
  if (text_style.has_background) {
    background = text_style.background.GetColor();
  }
#else
  if (text_style.has_foreground) {
    foreground = text_style.foreground.getColor();
  }
  if (text_style.has_background) {
    background = text_style.background.getColor();
  }
#endif  // ENABLE_SKITY
  std::vector<textra_text_shadow_t> shadows;
  for (const auto& shadow : text_style.text_shadows) {
    shadows.push_back(
        {shadow.color, shadow.offset.x, shadow.offset.y, shadow.blur_sigma});
  }
  // Keep the default stroke unset so Skity does not color it as a shadow.
  const bool has_text_stroke =
      text_style.stroke_color != clay::Color::kTransparent();
  textra_word_break_t word_break = TEXTRA_WORD_BREAK_NORMAL;
  if (text_style.word_break == kBreakAll)
    word_break = TEXTRA_WORD_BREAK_BREAK_ALL;
  if (text_style.word_break == kKeepAll)
    word_break = TEXTRA_WORD_BREAK_KEEP_ALL;
  if (!CheckTTText(
          textra_style_set_font_descriptor(style.get(), descriptor.get())) ||
      !CheckTTText(
          textra_style_set_text_size(style.get(), text_style.font_size)) ||
      !CheckTTText(
          textra_style_set_foreground_color(style.get(), foreground)) ||
      (text_style.has_background &&
       !CheckTTText(
           textra_style_set_background_color(style.get(), background))) ||
      (use_synthetic_italic &&
       !CheckTTText(textra_style_set_italic(style.get(), true))) ||
      !CheckTTText(textra_style_set_decoration_type(style.get(),
                                                    text_style.decoration)) ||
      !CheckTTText(textra_style_set_decoration_color(
          style.get(), text_style.decoration_color ? text_style.decoration_color
                                                   : text_style.color)) ||
      !CheckTTText(textra_style_set_decoration_style(
          style.get(), ToTTLineType(text_style.decoration_style))) ||
      !CheckTTText(textra_style_set_decoration_thickness_multiplier(
          style.get(), text_style.decoration_thickness_multiplier)) ||
      !CheckTTText(textra_style_set_word_spacing(style.get(),
                                                 text_style.word_spacing)) ||
      !CheckTTText(textra_style_set_letter_spacing(
          style.get(), text_style.letter_spacing)) ||
      !CheckTTText(textra_style_set_baseline_offset(
          style.get(), text_style.text_baseline_shift)) ||
      !CheckTTText(textra_style_set_word_break(style.get(), word_break)) ||
      !CheckTTText(textra_style_set_text_shadows(style.get(), shadows.data(),
                                                 shadows.size())) ||
      (has_text_stroke &&
       !CheckTTText(textra_style_set_text_stroke(
           style.get(), text_style.stroke_color, text_style.stroke_width))) ||
      !CheckTTText(textra_style_set_vertical_alignment(
          style.get(), text_style.align_type))) {
    return nullptr;
  }
  return style;
}

void ParagraphBuilderTTText::ToTTParaStyle(const ParagraphStyle& para_style) {
  {
    textra_paragraph_style_t* raw_paragraph_style = nullptr;
    if (!CheckTTText(textra_paragraph_style_create(&raw_paragraph_style)))
      return;
    paragraph_style_.reset(raw_paragraph_style);
  }
  auto alignment = TEXTRA_HORIZONTAL_ALIGNMENT_LEFT;
  switch (para_style.effective_align()) {
    case TextAlign::right:
      alignment = TEXTRA_HORIZONTAL_ALIGNMENT_RIGHT;
      break;
    case TextAlign::center:
      alignment = TEXTRA_HORIZONTAL_ALIGNMENT_CENTER;
      break;
    case TextAlign::justify:
      alignment = TEXTRA_HORIZONTAL_ALIGNMENT_JUSTIFY;
      break;
    default:
      break;
  }
  const auto ellipsis = lynx::base::U16StringToU8(para_style.ellipsis);
  // The legacy AUTO setter keeps the default line-height factor at one.
  const auto line_height = para_style.height_type == RulerType::kAuto
                               ? 1.f
                               : static_cast<float>(para_style.height);
  CheckTTText(textra_paragraph_style_set_horizontal_alignment(
      paragraph_style_.get(), alignment));
  CheckTTText(textra_paragraph_style_set_max_lines(
      paragraph_style_.get(),
      para_style.unlimited_lines() ? 0 : para_style.max_lines));
  CheckTTText(textra_paragraph_style_set_ellipsis(
      paragraph_style_.get(), ellipsis.data(), ellipsis.size()));
  CheckTTText(textra_paragraph_style_set_write_direction(
      paragraph_style_.get(), para_style.text_direction == TextDirection::ltr
                                  ? TEXTRA_WRITE_DIRECTION_LTR
                                  : TEXTRA_WRITE_DIRECTION_RTL));
  CheckTTText(textra_paragraph_style_set_line_height_override(
      paragraph_style_.get(), para_style.has_height_override));
  CheckTTText(textra_paragraph_style_set_line_height(
      paragraph_style_.get(), line_height,
      static_cast<textra_line_height_rule_t>(para_style.height_type)));
  CheckTTText(textra_paragraph_style_set_text_bounds_enabled(
      paragraph_style_.get(), para_style.enable_text_bounds));
  CheckTTText(textra_paragraph_style_set_line_space_after(
      paragraph_style_.get(), para_style.line_spacing));
  CheckTTText(textra_paragraph_style_set_half_leading(paragraph_style_.get(),
                                                      para_style.half_leading));
}

void ParagraphBuilderTTText::CreateParagraph() {
  if (paragraph_ == nullptr) {
#ifdef ENABLE_SKITY
    paragraph_ = std::make_unique<ParagraphTTText>(
        font_collection_, paragraph_style_.get(), variation_font_manager_);
#else
    paragraph_ = std::make_unique<ParagraphTTText>(font_collection_,
                                                   paragraph_style_.get());
#endif
  }
}
}  // namespace txt

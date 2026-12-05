// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/paragraph_builder_tt_text.h"

#include "base/include/string/string_utils.h"
#include "clay/fml/logging.h"
#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/txt/text_decoration.h"

namespace txt {
ParagraphBuilderTTText::ParagraphBuilderTTText(
    const ParagraphStyle& style,
    const std::shared_ptr<FontCollection>& font_collection)
    : font_collection_(font_collection) {
  ToTTParaStyle(style);
  ParagraphBuilderTTText::PushStyle(style.GetTextStyle());
}
ParagraphBuilderTTText::~ParagraphBuilderTTText() = default;
void ParagraphBuilderTTText::PushStyle(const TextStyle& style) {
  text_style_stack_.push_back(style);
  run_style_stack_.push_back(ToTTStyle(style));
}
void ParagraphBuilderTTText::Pop() {
  text_style_stack_.pop_back();
  run_style_stack_.pop_back();
}
const TextStyle& ParagraphBuilderTTText::PeekStyle() {
  return text_style_stack_.back();
}
void ParagraphBuilderTTText::AddText(const std::u16string& text) {
  CreateParagraph();
  paragraph_->AddTextRun(run_style_stack_.back().get(), text);
}
void ParagraphBuilderTTText::AddPlaceholder(PlaceholderRun& span) {
  CreateParagraph();
  paragraph_->AddPlaceholder(run_style_stack_.back().get(), span, false);
}
std::unique_ptr<Paragraph> ParagraphBuilderTTText::Build() {
  CreateParagraph();
  return std::move(paragraph_);
}
void ParagraphBuilderTTText::AddText(const char* text, size_t len) {
  CreateParagraph();
  paragraph_->AddTextRun(run_style_stack_.back().get(), std::string(text, len));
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

textra_host::Style ParagraphBuilderTTText::ToTTStyle(
    const TextStyle& text_style) {
  const int32_t weight =
      (static_cast<int32_t>(text_style.font_weight) + 1) * 100;
  auto font_families = text_style.font_families;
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
#if defined(ENABLE_SKITY)
  const auto font_variations = text_style.GetResolvedFontVariations();
  if (!font_variations.GetAxisValues().empty()) {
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
        font_variations, variation_font_manager_);
    font_families = std::move(variation.font_families);
    if (variation.font_style) {
      if (variation.overrides_weight) {
        descriptor_weight =
            static_cast<int32_t>(variation.font_style->weight());
      }
      if (variation.overrides_width) {
        descriptor_width = static_cast<uint32_t>(variation.font_style->width());
      }
      if (variation.overrides_slant) {
        descriptor_slant =
            static_cast<textra_font_slant_t>(variation.font_style->slant());
        use_synthetic_italic = false;
      }
    }
  }
#endif
  textra_host::Style style;
  textra_host::FontDescriptor descriptor;
  textra_font_style_t font_style{descriptor_weight, descriptor_width,
                                 descriptor_slant};
  if (!CheckTTText(textra_host::CreateHandle(style, textra_style_create)) ||
      !CheckTTText(textra_host::CreateHandle(descriptor,
                                             textra_font_descriptor_create)) ||
      !CheckTTText(textra_font_descriptor_set_font_style(descriptor.get(),
                                                         &font_style))) {
    return nullptr;
  }
  for (const auto& family : font_families) {
    if (!CheckTTText(textra_font_descriptor_add_family(
            descriptor.get(), family.data(), family.size(), true)))
      return nullptr;
  }
  uint32_t foreground = text_style.color;
  uint32_t background = 0;
  if (text_style.has_foreground)
    foreground = font_collection_->GetPaintColor(text_style.foreground);
  if (text_style.has_background)
    background = font_collection_->GetPaintColor(text_style.background);
  std::vector<textra_text_shadow_t> shadows;
  for (const auto& shadow : text_style.text_shadows) {
    shadows.push_back(
        {shadow.color, shadow.offset.x, shadow.offset.y, shadow.blur_sigma});
  }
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
      !CheckTTText(textra_style_set_text_stroke(
          style.get(), text_style.stroke_color, text_style.stroke_width)) ||
      !CheckTTText(textra_style_set_vertical_alignment(
          style.get(), text_style.align_type))) {
    return nullptr;
  }
  return style;
}

void ParagraphBuilderTTText::ToTTParaStyle(const ParagraphStyle& para_style) {
  if (!CheckTTText(textra_host::CreateHandle(paragraph_style_,
                                             textra_paragraph_style_create)))
    return;
  auto style = ToTTStyle(para_style.GetTextStyle());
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
  CheckTTText(textra_paragraph_style_set_default_style(paragraph_style_.get(),
                                                       style.get()));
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

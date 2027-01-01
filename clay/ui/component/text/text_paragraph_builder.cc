// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/component/text/text_paragraph_builder.h"

#include <optional>
#include <string>

#include "clay/gfx/graphics_context.h"
#include "clay/third_party/txt/src/txt/paragraph_style.h"
#include "clay/third_party/txt/src/txt/text_style.h"
#include "clay/ui/common/isolate.h"
#include "clay/ui/component/text/text_style.h"
#include "clay/ui/shadow/vertical_align_style.h"

namespace clay {
namespace {

constexpr char16_t kDefaultEllipsis[] = u"\u2026";

#if defined(CLAY_ENABLE_TTTEXT)
textra_character_alignment_t ToTTTextAlign(VerticalAlignType type,
                                           txt::TextStyle& txt_style,
                                           const TextStyle& clay_style) {
  if (type == VerticalAlignType::kVerticalAlignTop) {
    return TEXTRA_CHARACTER_ALIGNMENT_TOP;
  } else if (type == VerticalAlignType::kVerticalAlignCenter) {
    return TEXTRA_CHARACTER_ALIGNMENT_MIDDLE;
  } else if (type == VerticalAlignType::kVerticalAlignBottom) {
    return TEXTRA_CHARACTER_ALIGNMENT_BOTTOM;
  } else if (type == VerticalAlignType::kVerticalAlignMiddle) {
    return TEXTRA_CHARACTER_ALIGNMENT_MIDDLE;
  } else if (type == VerticalAlignType::kVerticalAlignTextTop) {
    return TEXTRA_CHARACTER_ALIGNMENT_TEXT_TOP;
  } else if (type == VerticalAlignType::kVerticalAlignTextBottom) {
    return TEXTRA_CHARACTER_ALIGNMENT_TEXT_BOTTOM;
  } else if (type == VerticalAlignType::kVerticalAlignSub) {
    return TEXTRA_CHARACTER_ALIGNMENT_SUB_SCRIPT;
  } else if (type == VerticalAlignType::kVerticalAlignSuper) {
    return TEXTRA_CHARACTER_ALIGNMENT_SUPER_SCRIPT;
  } else if (type == VerticalAlignType::kVerticalAlignBaseline) {
    // Reprocessed baseline shifts already use the backend's signed offset.
    // Keep the resolved value instead of applying the CSS length conversion.
    if (clay_style.baseline_shift) {
      txt_style.text_baseline_shift = clay_style.baseline_shift.value();
    }
  } else if (type == VerticalAlignType::kVerticalAlignLength) {
    txt_style.text_baseline_shift -= clay_style.baseline_shift.value_or(0);
  } else if (type == VerticalAlignType::kVerticalAlignPercent) {
    txt_style.text_baseline_shift -=
        clay_style.baseline_shift.value_or(0) / 100 *
        (clay_style.line_height ? clay_style.line_height.value()
                                : clay_style.font_size.value_or(0) * 1.2);
  }
  return TEXTRA_CHARACTER_ALIGNMENT_BASELINE;
}
#endif

txt::FontWeight ToTxtFontWeight(FontWeight font_weight) {
  switch (font_weight) {
    case FontWeight::kNormal:
    case FontWeight::k400:
      return txt::FontWeight::w400;
    case FontWeight::kBold:
    case FontWeight::k700:
      return txt::FontWeight::w700;
    case FontWeight::k100:
      return txt::FontWeight::w100;
    case FontWeight::k200:
      return txt::FontWeight::w200;
    case FontWeight::k300:
      return txt::FontWeight::w300;
    case FontWeight::k500:
      return txt::FontWeight::w500;
    case FontWeight::k600:
      return txt::FontWeight::w600;
    case FontWeight::k800:
      return txt::FontWeight::w800;
    case FontWeight::k900:
      return txt::FontWeight::w900;
  }
  FML_UNREACHABLE();
}

txt::FontStyle ToTxtFontStyle(FontStyle font_style) {
  if (font_style == FontStyle::kNormal) {
    return txt::FontStyle::normal;
  }
  if (font_style == FontStyle::kItalic) {
    return txt::FontStyle::italic;
  }
  return txt::FontStyle::oblique;
}

txt::TextAlign ToTxtAlign(TextAlignment align) {
  if (align == TextAlignment::kLeft) {
    return txt::TextAlign::left;
  } else if (align == TextAlignment::kCenter) {
    return txt::TextAlign::center;
  } else if (align == TextAlignment::kRight) {
    return txt::TextAlign::right;
  } else if (align == TextAlignment::kStart) {
    return txt::TextAlign::start;
  } else if (align == TextAlignment::kEnd) {
    return txt::TextAlign::end;
  } else if (align == TextAlignment::kJustify) {
    return txt::TextAlign::justify;
  }

  FML_DCHECK(false) << "unsupported TextAlignment: " << static_cast<int>(align);
  return txt::TextAlign::start;
}

txt::TextDirection ToTxtDirection(TextDirection direction) {
  if (direction == TextDirection::kLtr) {
    return txt::TextDirection::ltr;
  } else if (direction == TextDirection::kRtl) {
    return txt::TextDirection::rtl;
  }
  FML_DCHECK(false);
  return txt::TextDirection::ltr;
}

txt::TextDecorationStyle ToTxtDecorationStyle(TextDecorationStyle style) {
  switch (style) {
    case TextDecorationStyle::kSolid:
      return txt::TextDecorationStyle::kSolid;
    case TextDecorationStyle::kDouble:
      return txt::TextDecorationStyle::kDouble;
    case TextDecorationStyle::kDotted:
      return txt::TextDecorationStyle::kDotted;
    case TextDecorationStyle::kDashed:
      return txt::TextDecorationStyle::kDashed;
    case TextDecorationStyle::kWavy:
      return txt::TextDecorationStyle::kWavy;
  }
  FML_UNREACHABLE();
}

txt::TextDecoration ToTxtDecorationLine(uint8_t line) {
  int res = txt::TextDecoration::kNone;
  if (line & kTextDecorationLineUnderline) {
    res |= txt::TextDecoration::kUnderline;
  }
  if (line & kTextDecorationLineOverline) {
    res |= txt::TextDecoration::kOverline;
  }
  if (line & kTextDecorationLineLineThrough) {
    res |= txt::TextDecoration::kLineThrough;
  }
  return static_cast<txt::TextDecoration>(res);
}

txt::TextShadow ToTextShadow(const Shadow& shadow) {
  return txt::TextShadow(
      shadow.color, {shadow.offset_x, shadow.offset_y},
      GraphicsContext::ConvertRadiusToSigma(shadow.blur_radius));
}

void ApplyParagraphStyle(const TextStyle& clay_style,
                         txt::ParagraphStyle& txt_style) {
  if (clay_style.font_weight) {
    txt_style.font_weight = ToTxtFontWeight(clay_style.font_weight.value());
  }

  if (clay_style.font_style) {
    txt_style.font_style = ToTxtFontStyle(clay_style.font_style.value());
  }

  if (clay_style.font_size) {
    txt_style.font_size = clay_style.font_size.value();
  }

  if (clay_style.text_align) {
    txt_style.text_align = ToTxtAlign(clay_style.text_align.value());
  }

  if (clay_style.text_direction) {
    txt_style.text_direction =
        ToTxtDirection(clay_style.text_direction.value());
  }

  if (clay_style.max_lines) {
    txt_style.max_lines = static_cast<size_t>(*clay_style.max_lines);

    if (clay_style.overflow == TextOverflow::kEllipsis) {
      if (clay_style.ellipsis) {
        txt_style.ellipsis = *clay_style.ellipsis;
      } else {
        txt_style.ellipsis = kDefaultEllipsis;
      }
    }
  }

  if (clay_style.line_height) {
    txt_style.height = clay_style.line_height.value();
    txt_style.has_height_override = true;
    // TODO(WeiGuoliang): lxblxb kEvenLeading not found
    txt_style.text_height_behavior = txt::TextHeightBehavior::kAll;
    txt_style.height_type = txt::RulerType::kExact;
  }

  if (clay_style.line_spacing) {
    txt_style.line_spacing = clay_style.line_spacing.value();
  }

  if (clay_style.keep_trailing_spaces) {
    txt_style.keep_trailing_spaces = clay_style.keep_trailing_spaces.value();
  }

  if (clay_style.strut_enabled) {
    txt_style.strut_enabled = clay_style.strut_enabled.value();

    if (clay_style.strut_font_size) {
      txt_style.strut_font_size = clay_style.strut_font_size.value();
    }

    if (clay_style.strut_font_style) {
      txt_style.strut_font_style =
          ToTxtFontStyle(clay_style.strut_font_style.value());
    }

    if (clay_style.strut_font_weight) {
      txt_style.strut_font_weight =
          ToTxtFontWeight(clay_style.strut_font_weight.value());
    }

    if (clay_style.strut_height) {
      txt_style.strut_height = clay_style.strut_height.value();
    }

    txt_style.strut_font_families = clay_style.strut_font_families;
    txt_style.strut_has_height_override = true;
    txt_style.strut_half_leading = true;
    txt_style.force_strut_height = true;
  }

#if defined(CLAY_ENABLE_TTTEXT)
  if (clay_style.enable_text_bounds) {
    txt_style.enable_text_bounds = clay_style.enable_text_bounds.value();
  }
#endif
}

void ApplyTextStyle(const TextStyle& clay_style, txt::TextStyle& txt_style) {
  if (clay_style.text_color && !clay_style.text_gradient) {
    txt_style.has_foreground = false;
    txt_style.color = ToSk(clay_style.text_color.value());
  }

  if (clay_style.foreground_id) {
    // This attribute if for gradient and text-stroke.
    txt_style.has_foreground_id = true;
    txt_style.foreground_id = clay_style.foreground_id.value();
  }

  if (clay_style.background_color) {
    PAINT_SET_COLOR(txt_style.background,
                    ToSk(clay_style.background_color.value()));
    txt_style.has_background = true;
  }

  if (clay_style.font_weight) {
    txt_style.font_weight = ToTxtFontWeight(clay_style.font_weight.value());
  }

  if (clay_style.font_style) {
    txt_style.font_style = ToTxtFontStyle(clay_style.font_style.value());
  }

  if (clay_style.font_variations) {
    txt_style.font_variations = txt::FontVariations();
    for (const auto& [axis, value] : *clay_style.font_variations) {
      txt_style.font_variations.SetAxisValue(axis, value);
    }
  }

  if (clay_style.font_features) {
    txt_style.font_features = txt::FontFeatures();
    for (const auto& [tag, value] : *clay_style.font_features) {
      txt_style.font_features.SetFeature(tag, value);
    }
  }

  if (clay_style.font_optical_sizing) {
    txt_style.font_optical_sizing = *clay_style.font_optical_sizing;
  }

  if (clay_style.font_size) {
    txt_style.font_size = clay_style.font_size.value();
  }

  if (clay_style.half_leading) {
    txt_style.half_leading = clay_style.half_leading.value();
  }

  if (clay_style.letter_spacing) {
    txt_style.letter_spacing = clay_style.letter_spacing.value();
  }

  if (clay_style.line_height) {
    txt_style.height = clay_style.line_height.value();
    txt_style.has_height_override = true;
  }

  if (clay_style.line_spacing) {
    txt_style.line_spacing = clay_style.line_spacing.value();
  }

  if (clay_style.text_decoration) {
    txt_style.decoration_style =
        ToTxtDecorationStyle(clay_style.text_decoration->style);
    txt_style.decoration =
        ToTxtDecorationLine(clay_style.text_decoration->line);
    txt_style.decoration_color = clay_style.text_decoration->color.has_value()
                                     ? clay_style.text_decoration->color.value()
                                     : txt_style.color;
  }

  if (clay_style.text_shadows) {
    txt_style.text_shadows.clear();
    for (const Shadow& shadow : clay_style.text_shadows.value()) {
      txt_style.text_shadows.emplace_back(ToTextShadow(shadow));
    }
  }
  if (clay_style.word_break) {
    switch (clay_style.word_break.value()) {
      case kNormal:
        txt_style.word_break = txt::kNormal;
        break;
      case kBreakAll:
        txt_style.word_break = txt::kBreakAll;
        break;
      case kKeepAll:
        txt_style.word_break = txt::kKeepAll;
        break;
    }
  }

  if (clay_style.font_family) {
    txt_style.font_families.insert(txt_style.font_families.begin(),
                                   clay_style.font_family.value());
  }

#if defined(CLAY_ENABLE_TTTEXT)
  if (clay_style.align_type) {
    txt_style.align_type =
        ToTTTextAlign(clay_style.align_type.value(), txt_style, clay_style);
    txt_style.enable_text_bounds_ =
        clay_style.enable_text_bounds.value_or(false);
  }
  if (clay_style.stroke_color) {
    txt_style.stroke_color = clay_style.stroke_color.value();
  }
  if (clay_style.stroke_width) {
    txt_style.stroke_width = clay_style.stroke_width.value();
  }
#else
  if (clay_style.baseline_shift) {
    txt_style.text_baseline_shift = clay_style.baseline_shift.value();
  }
#endif
}

}  // namespace

std::unique_ptr<txt::Paragraph> Build(
    std::unique_ptr<TextParagraphBuilder> builder) {
  return std::unique_ptr<txt::Paragraph>(
      static_cast<txt::Paragraph*>(builder->builder_->Build().release()));
}

TextParagraphBuilder::TextParagraphBuilder(
    bool use_skia, const std::optional<TextStyle>& paragraph_style) {
  txt::ParagraphStyle style;

  if (paragraph_style) {
    ApplyParagraphStyle(paragraph_style.value(), style);
  }

#if defined(CLAY_ENABLE_SKSHAPER)
  builder_ = txt::ParagraphBuilder::CreateSkiaBuilder(
      style, Isolate::Instance().GetTxtFontCollection());
#endif
#if defined(CLAY_ENABLE_MINIKIN)
  builder_ = txt::ParagraphBuilder::CreateTxtBuilder(
      style, Isolate::Instance().GetTxtFontCollection());
#endif  // CLAY_ENABLE_MINIKIN
#if defined(CLAY_ENABLE_TTTEXT)
  builder_ = txt::ParagraphBuilder::CreateTTTextBuilder(
      style, Isolate::Instance().GetTxtFontCollection());
#endif
}

TextParagraphBuilder::~TextParagraphBuilder() = default;

void TextParagraphBuilder::PushStyle(const TextStyle& style) {
  txt::TextStyle txt_style = builder_->PeekStyle();
  FML_DCHECK(style.font_size.has_value());
  ApplyTextStyle(style, txt_style);
  builder_->PushStyle(txt_style);
}

void TextParagraphBuilder::Pop() { builder_->Pop(); }

void TextParagraphBuilder::AddText(const std::u16string& text) {
  builder_->AddText(text);
}

void TextParagraphBuilder::AddPlaceholder(txt::PlaceholderRun& placeholder) {
  builder_->AddPlaceholder(placeholder);
}

}  // namespace clay

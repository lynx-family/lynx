// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/shadow/text_render.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/trace/native/trace_event.h"
#include "clay/common/trail_settings.h"
#include "clay/fml/logging.h"
#include "clay/gfx/geometry/float_rect.h"
#include "clay/public/value.h"
#include "clay/third_party/txt/src/txt/text_style.h"
#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/common/isolate.h"
#include "clay/ui/component/inline_image_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/text/layout_context.h"
#include "clay/ui/component/text/text_paragraph_builder.h"
#include "clay/ui/component/text/text_style.h"
#include "clay/ui/component/view.h"
#include "clay/ui/rendering/render_container.h"
#include "clay/ui/rendering/render_image.h"
#include "clay/ui/resource/font_collection.h"
#include "clay/ui/shadow/icu_substitute.h"
#include "clay/ui/shadow/inline_image_shadow_node.h"
#include "clay/ui/shadow/inline_text_shadow_node.h"
#include "clay/ui/shadow/inline_truncation_shadow_node.h"
#include "clay/ui/shadow/inline_view_shadow_node.h"
#include "clay/ui/shadow/measure_utils.h"
#include "clay/ui/shadow/raw_text_shadow_node.h"
#include "clay/ui/shadow/text_shadow_node.h"
#if defined(CLAY_ENABLE_TTTEXT)
#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"
#endif
#if defined(CLAY_TEXT_LAYOUT_REUSE_TESTS)
#include "clay/ui/testing/text_layout_reuse_test_hooks.h"
#endif

namespace clay {
namespace utils = attribute_utils;

constexpr float kLayoutTolerance = 1.f;
static constexpr float kDefaultFontSizeInDip = 14.f;

static bool HasInlineTruncationShadowNode(ShadowNode* node) {
  if (!node) {
    return false;
  }
  for (auto* child : node->GetChildren()) {
    if (child->IsInlineTruncationShadowNode() ||
        HasInlineTruncationShadowNode(child)) {
      return true;
    }
  }
  return false;
}

using FontSizeSnapshot =
    std::vector<std::pair<ShadowNode*, std::optional<float>>>;

static void CaptureFontSizes(ShadowNode* node, FontSizeSnapshot& snapshot) {
  if (node->IsBaseTextShadowNode() && node->text_style_.has_value()) {
    snapshot.emplace_back(node, node->text_style_->font_size);
  }
  for (auto* child : node->GetChildren()) {
    CaptureFontSizes(child, snapshot);
  }
}

static void RestoreFontSizes(const FontSizeSnapshot& snapshot) {
  for (const auto& [node, font_size] : snapshot) {
    node->text_style_->font_size = font_size;
  }
}

static bool InlineTruncationTextBoxFits(const txt::Paragraph::TextBox& box,
                                        double layout_width,
                                        double visible_bottom,
                                        double target_line_top,
                                        double target_line_bottom) {
  if (box.rect.Width() <= kLayoutTolerance &&
      box.rect.Height() <= kLayoutTolerance) {
    return true;
  }
  if (box.rect.Left() < -kLayoutTolerance ||
      box.rect.Right() > layout_width + kLayoutTolerance ||
      box.rect.Bottom() < -kLayoutTolerance ||
      box.rect.Top() > visible_bottom + kLayoutTolerance ||
      box.rect.Bottom() < target_line_top - kLayoutTolerance ||
      box.rect.Top() > target_line_bottom + kLayoutTolerance) {
    return false;
  }
  return true;
}

static bool InlineTruncationTextBoxesFit(txt::Paragraph* paragraph,
                                         ShadowNode* node, double layout_width,
                                         double visible_bottom,
                                         double target_line_top,
                                         double target_line_bottom) {
  if (!paragraph || !node) {
    return false;
  }

  if (node->IsInlineTextShadowNode()) {
    auto* inline_text_node = static_cast<InlineTextShadowNode*>(node);
    for (const auto& range : inline_text_node->range_in_paragraph_) {
      if (range.end() > range.start()) {
        auto last_boxes =
            paragraph->GetRectsForLayoutRange(range.end() - 1, range.end());
        if (last_boxes.empty()) {
          return false;
        }
      }
      auto boxes =
          paragraph->GetRectsForLayoutRange(range.start(), range.end());
      for (const auto& box : boxes) {
        if (!InlineTruncationTextBoxFits(box, layout_width, visible_bottom,
                                         target_line_top, target_line_bottom)) {
          return false;
        }
      }
    }
  } else if (node->IsInlineImageShadowNode() ||
             node->IsInlineViewShadowNode()) {
    size_t start_glyph = 0;
    size_t end_glyph = 0;
    if (node->IsInlineImageShadowNode()) {
      auto* inline_image_node = static_cast<InlineImageShadowNode*>(node);
      start_glyph = inline_image_node->StartGlyph();
      end_glyph = inline_image_node->EndGlyph();
    } else {
      auto* inline_view_node = static_cast<InlineViewShadowNode*>(node);
      start_glyph = inline_view_node->StartGlyph();
      end_glyph = inline_view_node->EndGlyph();
    }
    if (end_glyph <= start_glyph) {
      return false;
    }
    auto boxes = paragraph->GetRectsForLayoutRange(start_glyph, end_glyph);
    if (boxes.empty()) {
      return false;
    }
    for (const auto& box : boxes) {
      if (!InlineTruncationTextBoxFits(box, layout_width, visible_bottom,
                                       target_line_top, target_line_bottom)) {
        return false;
      }
    }
  }

  for (auto* child : node->GetChildren()) {
    if (!InlineTruncationTextBoxesFit(paragraph, child, layout_width,
                                      visible_bottom, target_line_top,
                                      target_line_bottom)) {
      return false;
    }
  }
  return true;
}

clay::Value TextRender::GetTextInfo(const char* text, const clay::Value& params,
                                    const PageView* page_view) {
  const auto& info = utils::GetMap(params);
  TextStyle text_style;
  double fallback_pixel_ratio = 1.0;
  if (!page_view) {
    fallback_pixel_ratio = utils::GetDouble(
        utils::GetMapItem(info, "pixelRatio"), fallback_pixel_ratio);
    if (!std::isfinite(fallback_pixel_ratio) || fallback_pixel_ratio <= 0) {
      fallback_pixel_ratio = 1.0;
    }
  }
  auto font_size_str = utils::GetCString(utils::GetMapItem(info, "fontSize"));
  char* endptr;
  double num = std::strtod(font_size_str.c_str(), &endptr);
  if (endptr == font_size_str.c_str()) {
    text_style.font_size =
        page_view
            ? page_view->ConvertFrom<kPixelTypeLogical>(kDefaultFontSizeInDip)
            : kDefaultFontSizeInDip * fallback_pixel_ratio;
  } else {
    text_style.font_size = page_view
                               ? page_view->ConvertFrom<kPixelTypeLogical>(num)
                               : num * fallback_pixel_ratio;
  }
  // Match the unscaled fallback in ParagraphStyle::GetTextStyle().
  if (*text_style.font_size < 0 || std::isnan(*text_style.font_size)) {
    text_style.font_size = txt::TextStyle{}.font_size;
  }

  double layout_width = std::numeric_limits<double>::max();
  auto it_max_width = info.find("maxWidth");
  if (it_max_width != info.end()) {
    auto layout_width_str = utils::GetCString(it_max_width->second);
    layout_width = std::strtod(layout_width_str.c_str(), &endptr);
    if (endptr == layout_width_str.c_str()) {
      layout_width = std::numeric_limits<double>::max();
    } else if (page_view) {
      layout_width = page_view->ConvertFrom<kPixelTypeLogical>(layout_width);
    } else {
      layout_width *= fallback_pixel_ratio;
    }
  }

  auto it_max_len = info.find("maxLine");
  if (it_max_len != info.end()) {
    text_style.max_lines = utils::GetDouble(it_max_len->second);
  } else {
    text_style.max_lines = 1;
  }
  auto builder = std::make_unique<TextParagraphBuilder>(true, text_style);
  const auto& font_family = utils::GetMapItem(info, "fontFamily");
  if (font_family.IsString() && !font_family.GetString().empty()) {
    text_style.font_family = font_family.GetString();
    builder->PushStyle(text_style);
  }
  builder->AddText(UnicodeUtil::Utf8ToUtf16(text));
  auto paragraph = Build(std::move(builder));
  paragraph->Layout(layout_width);
  const auto& line_metrics = paragraph->GetLineMetrics();
  clay::Value::Array content_array(line_metrics.size());
  for (size_t i = 0; i < content_array.size(); i++) {
    auto value = clay::Value(
        std::string(text + line_metrics[i].start_index,
                    line_metrics[i].end_index - line_metrics[i].start_index));
    content_array[i] = std::move(value);
  }
  clay::Value::Map ret;
  auto measured_width =
      std::min(layout_width, paragraph->GetMaxIntrinsicWidth());
  ret.emplace("width",
              clay::Value(page_view ? page_view->ConvertTo<kPixelTypeLogical>(
                                          measured_width)
                                    : measured_width / fallback_pixel_ratio));
  ret.emplace("content", clay::Value(std::move(content_array)));
  return clay::Value(std::move(ret));
}

void TextRender::MeasureText(const std::string& text, bool show_content,
                             const std::optional<double>& max_width,
                             const std::optional<uint32_t>& max_length,
                             const TextStyle& text_style, float* measured_width,
                             float* measured_height,
                             std::vector<std::string>* measured_content) {
  auto builder = std::make_unique<TextParagraphBuilder>(true, text_style);
  builder->PushStyle(text_style);
  LayoutContextText measure_context;
  measure_context.SetBuilder(builder.get());
  uint32_t max_length_value = max_length.value_or(0);
  float text_indent_value = text_style.text_indent.value_or(0.f);
  if (max_length_value > 0) {
    measure_context.SetMaxLength(max_length_value);
  }
  if (text_indent_value > 0.f) {
    measure_context.SetTextIndent(text_indent_value);
  }
  measure_context.AddText(UnicodeUtil::Utf8ToUtf16(text),
                          text_indent_value > 0.f);
  auto paragraph = Build(std::move(builder));
  double layout_width = max_width.has_value()
                            ? max_width.value()
                            : std::numeric_limits<double>::max();
  paragraph->Layout(layout_width);
  if (measured_width) {
    *measured_width = std::min(layout_width, paragraph->GetMaxIntrinsicWidth());
  }
  if (measured_height) {
    if (text_style.line_spacing.has_value() &&
        paragraph->GetLineMetrics().size() > 0) {
      auto line_spacing =
          std::max(text_style.line_spacing.value() -
                       paragraph->GetLineMetrics().begin()->ascent -
                       paragraph->GetLineMetrics().begin()->descent,
                   0.0);
      *measured_height = std::ceil(paragraph->GetHeight() - line_spacing);
    } else {
      *measured_height = std::ceil(paragraph->GetHeight());
    }
  }
  if (show_content && measured_content) {
    size_t indent = text_indent_value > 0.f ? 1 : 0;
    const auto& line_metrics = paragraph->GetLineMetrics();
    const bool truncated =
        max_length_value > 0 && max_length_value < text.length();
    for (const auto& line : line_metrics) {
      const bool first_indent = indent && &line == &line_metrics.front();
      const bool trim_marker =
          first_indent || (truncated && &line == &line_metrics.back());
      measured_content->emplace_back(
          text.c_str() + line.start_index - (first_indent ? 0 : indent),
          line.end_index - line.start_index - (trim_marker ? 1 : 0));
    }
  }
}

const char* TextRender::GetAtMostShrinkReuseRejectionReason(
    double target_width) const {
#if defined(CLAY_ENABLE_TTTEXT)
  if (measure_node_ == nullptr || !measure_node_->text_style_) {
    return "no_measure_node_or_style";
  }
  if (cache_paragraph_ == nullptr) {
    return "no_paragraph";
  }
  if (const auto* reason = GetAtMostShrinkFeatureRejectionReason()) {
    return reason;
  }

  // Geometry is necessary, but not sufficient: the caller's feature policy
  // above and the conservative text policy below are part of the contract too.
  const auto* paragraph =
      static_cast<const txt::ParagraphTTText*>(cache_paragraph_.get());
  if (const auto* reason =
          paragraph->GetSingleLineGeometryRejectionReason(target_width)) {
    return reason;
  }

  // Feature checks already established that every child is RawText. Reuse each
  // child's cached text check without copying text or retaining a view.
  // Keep this after geometry checks to preserve rejection-reason priority.
  bool has_text = false;
  for (auto* child : measure_node_->GetChildren()) {
    auto* raw_text_node = static_cast<RawTextShadowNode*>(child);
    has_text = has_text || !raw_text_node->GetTruncatedTextView().empty();
    if (!raw_text_node->IsTextSupportedForLayoutReuse()) {
      return "unsupported_text";
    }
  }
  return has_text ? nullptr : "empty_text";
#else
  (void)target_width;
  return "unsupported_platform_or_backend";
#endif
}

const char* TextRender::GetAtMostShrinkFeatureRejectionReason() const {
  // Audited scope, not a universal list of all width-dependent features.
  // When adding width-dependent work to LayoutParagraph, HandleAutoSize or
  // HandleInlineTruncation, review this policy and its regression tests too.
  // Exclusions such as max_lines/nowrap intentionally remain conservative.

  // Content construction and post-layout processing owned by the shadow node.
  if (measure_node_->enable_auto_font_size_) {
    return "auto_font_size";
  }
  if (measure_node_->text_indent_use_percent_) {
    return "percent_text_indent";
  }
  if (measure_node_->text_indent_ != 0.0f) {
    return "text_indent";
  }
  if (measure_node_->max_length_.has_value()) {
    return "max_length";
  }
  if (measure_node_->IsBracketRichType()) {
    return "bracket_rich_text";
  }

  // Style restrictions are separate from the actual geometry checks. In
  // particular, a zero node indent does not rule out a stale style indent.
  const auto& style = *measure_node_->text_style_;
  if (style.white_space.value_or(WhiteSpace::kNormal) != WhiteSpace::kNormal) {
    return "nowrap";
  }
  if (style.text_indent.has_value()) {
    return "text_indent_style";
  }
  if (style.max_lines.has_value()) {
    return "max_lines";
  }
  // A negative spacing can make a prefix wider than the entire line. Even
  // positive spacing is counted differently for zero-advance glyphs by the
  // width and line-break measurers. NaN is rejected by this comparison too.
  if (style.letter_spacing.value_or(0.f) != 0.f) {
    return "nonzero_letter_spacing";
  }

  // Pure RawText also excludes inline truncation and inline text processing.
  // Still check actual placeholders in the geometry policy: margins/padding
  // can create them even when every child is RawText.
  for (auto* child : measure_node_->GetChildren()) {
    if (child == nullptr || !child->IsRawTextShadowNode()) {
      return "complex_children";
    }
  }
  return nullptr;
}

TextAlignment TextRender::EffectAlign() {
  auto text_align =
      measure_node_->text_style_->text_align.value_or(TextAlignment::kStart);
  auto text_direction =
      measure_node_->text_style_->text_direction.value_or(TextDirection::kLtr);
  if (text_align == TextAlignment::kStart) {
    return (text_direction == TextDirection::kLtr) ? TextAlignment::kLeft
                                                   : TextAlignment::kRight;
  } else if (text_align == TextAlignment::kEnd) {
    return (text_direction == TextDirection::kLtr) ? TextAlignment::kRight
                                                   : TextAlignment::kLeft;
  } else {
    return text_align;
  }
}

void TextRender::Measure(const MeasureConstraint& constraint,
                         ShadowLayoutContextMeasure* context) {
  inline_truncation_hidden_count_ = -1;
  if (cache_uses_auto_font_size_) {
    AddUpdateFlag(TextUpdateFlag::kUpdateFlagStyle);
    cache_uses_auto_font_size_ = false;
  }
  BuildTextLayout(constraint, context);

  if (constraint.width_mode == TextMeasureMode::kIndefinite &&
      measure_node_->text_style_) {
    // Do second layout if the width mode is indefinite and the
    // alignment is not left. Because in this case, the paragraph_
    // won't have the actual line and nothing will be painted.
    if (measure_node_->GetResolvedTextAlign() != TextAlignment::kLeft) {
      measure_node_->SetNeedSecondLayout(true);
    }
  }

  if (constraint.width_mode == TextMeasureMode::kAtMost &&
      context->measured_width_ + kLayoutTolerance < context->layout_width_) {
    // Do second layout if actual text width is less than constraints.
    // For example, given at most 200px width and actually 100px is needed,
    // use 100px to layout again. Otherwise text align will be problem.
    bool skip_second_layout = false;
#if (defined(OS_IOS) && defined(CLAY_ENABLE_TTTEXT)) || \
    defined(CLAY_TEXT_LAYOUT_REUSE_TESTS)
    const auto reuse_enabled = [] {
#if defined(CLAY_TEXT_LAYOUT_REUSE_TESTS)
      if (const auto enabled =
              ScopedTextLayoutReuseTestHooks::GetEnabledOverride()) {
        return *enabled;
      }
#endif
#if defined(OS_IOS) && defined(CLAY_ENABLE_TTTEXT)
      return setting::CLAY_ENABLE_TEXT_AT_MOST_LAYOUT_REUSE.value();
#else
      return false;
#endif
    }();
    if (reuse_enabled) {
      skip_second_layout = GetAtMostShrinkReuseRejectionReason(
                               context->measured_width_) == nullptr;
    }
#endif
    // Keep the cached requested width unchanged: a later width change must
    // still trigger the normal BuildTextLayout invalidation path.
    if (!skip_second_layout) {
      measure_node_->SetNeedSecondLayout(true);
    }
  }

  if (cache_paragraph_) {
    HandleAutoSize(constraint, context);
    HandleInlineTruncation(constraint, context);
  }
}

std::vector<LineInfo> TextRender::GetLineInfo() {
  auto res = std::vector<LineInfo>{};
  if (cache_paragraph_ == nullptr) {
    return res;
  }
  const auto& line_metrics = cache_paragraph_->GetLineMetrics();
  res.reserve(line_metrics.size());
  for (const auto& line_metric : line_metrics) {
    res.emplace_back(LineInfo{static_cast<int>(line_metric.start_index),
                              static_cast<int>(line_metric.end_index), 0});
  }
  if (res.size() == 0) {
    return res;
  }
  const int text_length = static_cast<int>(inline_truncation_hidden_count_ >= 0
                                               ? inline_truncation_text_length_
                                               : end_glyph_position_);
  if (inline_truncation_hidden_count_ >= 0) {
    res.back().ellipsis_count = inline_truncation_hidden_count_;
  } else if (res.back().end < text_length) {
    res.back().ellipsis_count = text_length - res.back().end;
  }
  // The last line's event range includes the hidden source text.
  res.back().end = text_length;
  return res;
}

std::unique_ptr<txt::Paragraph> TextRender::LayoutParagraph(
    double layout_width) {
  TRACE_EVENT("clay", "TextRender::LayoutParagraph");
#if defined(CLAY_ENABLE_TTTEXT)
  ReprocessAttributeIfNeededTTText(layout_width);
#else
  ReprocessAttributeIfNeeded(layout_width);
#endif
  auto text_style = measure_node_->text_style_.value();
  if (text_style.white_space == WhiteSpace::kNoWrap) {
    text_style.max_lines = 1;
    if (text_style.overflow != TextOverflow::kEllipsis) {
      layout_width = std::numeric_limits<float>::infinity();
    }
    text_style.text_align = TextAlignment::kLeft;
  }
  auto raw_text = measure_node_->GetRawText();
  if (!text_style.text_direction.has_value() && !raw_text.empty() &&
      icu_substitute::IsRTLCharacter(std::u16string(1, raw_text.front()))) {
    text_style.text_direction = TextDirection::kRtl;
    truncation_direction_ = TextDirection::kRtl;
  } else {
    truncation_direction_ =
        text_style.text_direction.value_or(TextDirection::kLtr);
  }
  auto builder = std::make_unique<TextParagraphBuilder>(true, text_style);
  LayoutContextText context_text;
  if (measure_node_->max_length_.has_value()) {
    context_text.SetMaxLength(measure_node_->max_length_.value());
  }
  context_text.SetBuilder(builder.get());
  context_text.SetTextIndent(
      measure_node_->text_style_->text_indent.value_or(0));
  measure_node_->TextLayout(&context_text);
  measure_node_->SetInlineEmojiInfo(context_text.TakeInlineEmojiInfo());
  auto paragraph = Build(std::move(builder));
  TRACE_EVENT("clay", "TextRender::Layout");
#if defined(CLAY_ENABLE_TTTEXT) && (defined(OS_WIN) || defined(OS_MAC))
  auto* impl = static_cast<txt::ParagraphTTText*>(paragraph.get());
  impl->SetNeedTrimSpace(true);
#endif
#if defined(CLAY_TEXT_LAYOUT_REUSE_TESTS)
  ScopedTextLayoutReuseTestHooks::OnLayout(this);
#endif
  paragraph->Layout(layout_width);
#if defined(CLAY_ENABLE_TTTEXT)
  auto* tttext_paragraph = static_cast<txt::ParagraphTTText*>(paragraph.get());
  truncation_direction_ = tttext_paragraph->GetResolvedWriteDirection() ==
                                  TEXTRA_WRITE_DIRECTION_RTL
                              ? TextDirection::kRtl
                              : TextDirection::kLtr;
#endif
  end_glyph_position_ = context_text.TextSizeIncludingPlaceholders();
  return paragraph;
}

void TextRender::BuildTextLayout(const MeasureConstraint& constraint,
                                 LayoutContext* context) {
  TRACE_EVENT("clay", "TextRender::BuildTextLayout");
  auto* context_measure = static_cast<ShadowLayoutContextMeasure*>(context);
  auto layout_width = context_measure->layout_width_;

  const bool force_rebuild = update_flag_ != TextUpdateFlag::kUpdateFlagNone;
  const bool should_layout =
      force_rebuild || !cache_paragraph_ || prev_layout_width_ != layout_width;

  if (force_rebuild) {
    measure_node_->PreLayout(nullptr);
  }

  std::unique_ptr<txt::Paragraph> paragraph;
  if (should_layout) {
    if (measure_node_->text_indent_ != 0) {
      if (measure_node_->text_indent_use_percent_) {
        measure_node_->text_style_->text_indent =
            measure_node_->text_indent_ * layout_width;
      } else {
        measure_node_->text_style_->text_indent = measure_node_->text_indent_;
      }
    }
    if (measure_node_->text_style_->white_space == WhiteSpace::kNoWrap) {
      if (measure_node_->text_style_->text_align == TextAlignment::kCenter) {
        measure_node_->SetTextPaintAlign(TextAlignment::kCenter);
      } else if (measure_node_->GetResolvedTextAlign() ==
                 TextAlignment::kRight) {
        measure_node_->SetTextPaintAlign(TextAlignment::kRight);
      } else {
        FML_DCHECK(measure_node_->GetResolvedTextAlign() ==
                   TextAlignment::kLeft);
        measure_node_->SetTextPaintAlign(TextAlignment::kLeft);
      }
    } else {
      measure_node_->SetTextPaintAlign(TextAlignment::kLeft);
    }
    paragraph = LayoutParagraph(layout_width);
    cache_paragraph_ = std::move(paragraph);
    measured_width_ = std::ceil(cache_paragraph_->GetMaxIntrinsicWidth());
    if (measure_node_->text_style_->line_spacing.has_value() &&
        cache_paragraph_->GetLineMetrics().size() > 0) {
#ifndef CLAY_ENABLE_TTTEXT
      auto line_spacing =
          std::max(measure_node_->text_style_->line_spacing.value() -
                       cache_paragraph_->GetLineMetrics().begin()->ascent -
                       cache_paragraph_->GetLineMetrics().begin()->descent,
                   0.0);
      measured_height_ =
          std::ceil(cache_paragraph_->GetHeight() - line_spacing);
#else
      measured_height_ = std::ceil(cache_paragraph_->GetHeight());
#endif
    } else {
      measured_height_ = std::ceil(cache_paragraph_->GetHeight());
    }
  }

  if (context_measure) {
    context_measure->measured_width_ = measured_width_;
    context_measure->measured_height_ = measured_height_;
  }

  update_flag_ = TextUpdateFlag::kUpdateFlagNone;
  prev_layout_width_ = layout_width;
}

#ifndef CLAY_ENABLE_TTTEXT
void TextRender::ReprocessAttributeIfNeeded(double layout_width) {
  // Determine if the baseline_shift property needs to be set
  for (auto* child : measure_node_->GetChildren()) {
    if (!child->IsRawTextShadowNode() &&
        child->GetVerticalAlign().has_value()) {
      if (child->GetVerticalAlign()->type ==
          VerticalAlignType::kVerticalAlignLength) {
        child->SetBaselineOffset(child->GetVerticalAlign()->length);
        continue;
      }
      TextStyle style = measure_node_->text_style_.value();
      // According to lynx's current implementation of the vertical-align
      // attribute,
      // the largest text among all texts is aligned. Maybe it is more
      // reasonable to align the largest text on the same line.
      style.font_size = GetMaxFontSize();
      auto parent_paragraph = LayoutXCharacter(layout_width, style);
      auto line_metrics = parent_paragraph->GetLineMetrics();
      if (line_metrics.empty()) {
        return;
      }
      auto parent_run_metrics = line_metrics.front().run_metrics;
      if (parent_run_metrics.empty()) {
        return;
      }
      auto box = parent_paragraph->GetRectsForRange(
          0, 1, txt::Paragraph::RectHeightStyle::kTight,
          txt::Paragraph::RectWidthStyle::kTight);
      if (box.empty()) {
        return;
      }
      FontMetrics parent_metrics{
          0 - parent_paragraph->GetLineMetrics().front().ascent,
          parent_paragraph->GetLineMetrics().front().descent,
          parent_run_metrics.begin()->second.font_metrics.fXHeight,
          measure_node_->text_style_->line_height.value_or(0.f),
          0.f,
          static_cast<float>(parent_paragraph->GetHeight()),
          box[0].rect.Top(),
          box[0].rect.Bottom()};
      if (child->IsInlineTextShadowNode()) {
        static_cast<InlineTextShadowNode*>(child)->EnsureDefaultStyle();
        TextStyle child_text_style =
            static_cast<InlineTextShadowNode*>(child)->text_style_.value();
        auto child_paragraph = LayoutXCharacter(layout_width, child_text_style);
        auto child_line_metrics = child_paragraph->GetLineMetrics();
        if (child_line_metrics.empty()) {
          continue;
        }
        auto child_run_metrics = child_line_metrics.front().run_metrics;
        if (child_run_metrics.empty()) {
          continue;
        }
        child->SetBaselineOffset(
            parent_metrics,
            child_run_metrics.begin()->second.font_metrics.fDescent,
            child_run_metrics.begin()->second.font_metrics.fAscent);
      } else {
        // inline-image need to get real width and height from lynx
        if (child->IsInlineImageShadowNode()) {
          child->UpdateLayoutStylesFromLynx();
        }
        child->SetBaselineOffset(
            parent_metrics, 0,
            0 - (child->Height() + child->MarginTop() + child->MarginBottom()));
      }
    }
  }
}
#endif

#if defined(CLAY_ENABLE_TTTEXT)
namespace {

// Build the parent reference box from a laid-out paragraph line box: top = 0,
// bottom = paragraph height, ascent/descent from the first line. Font-run
// top/bottom extents are never substituted for this line box.
bool BuildParentLineBoxMetrics(txt::Paragraph& paragraph, float line_height,
                               FontMetrics& out) {
  const auto& lines = paragraph.GetLineMetrics();
  if (lines.empty()) {
    return false;
  }
  const auto& first = lines.front();
  out = FontMetrics{};
  out.ascent = -static_cast<double>(first.ascent);
  out.descent = static_cast<double>(first.descent);
  out.line_height = line_height;
  out.top = 0.f;
  out.bottom = static_cast<float>(paragraph.GetHeight());
  return true;
}

// Alignment types that require real tight ink bounds for their glyph slot.
bool NeedsGlyphBounds(VerticalAlignType type) {
  return type == kVerticalAlignSub || type == kVerticalAlignSuper ||
         type == kVerticalAlignTextTop || type == kVerticalAlignTextBottom;
}

}  // namespace

void TextRender::ReprocessAttributeIfNeededTTText(double layout_width) {
  for (auto* child : measure_node_->GetChildren()) {
    // Clear any shift written by a previous resolved pass before this pass
    // decides. This also covers children whose vertical-align was removed or
    // is unsupported: a fallback to native must not retain the old offset.
    if (child->IsInlineTextShadowNode()) {
      static_cast<InlineTextShadowNode*>(child)->ClearResolvedBaselineShift();
    } else if (!child->IsRawTextShadowNode()) {
      child->SetBaselineOffset(0);
    }

    if (child->IsRawTextShadowNode() ||
        !child->GetVerticalAlign().has_value()) {
      continue;
    }
    const auto align = child->GetVerticalAlign().value();

    // A CSS length offset is resolved directly; no paragraph metrics needed.
    if (align.type == kVerticalAlignLength) {
      if (child->IsInlineTextShadowNode()) {
        static_cast<InlineTextShadowNode*>(child)->SetResolvedBaselineShift(
            align.length);
      } else {
        child->SetBaselineOffset(align.length);
      }
      continue;
    }

    TextStyle parent_style = measure_node_->text_style_.value();
    parent_style.font_size = GetMaxFontSize();
    auto parent_paragraph = LayoutXCharacter(layout_width, parent_style);

    FontMetrics parent_metrics;
    if (!BuildParentLineBoxMetrics(
            *parent_paragraph,
            measure_node_->text_style_->line_height.value_or(0.f),
            parent_metrics)) {
      // Parent line box unresolved: keep native handling.
      continue;
    }

    // Real x-height only when the backend reports it. The 0 default must not
    // be read as a real x-height, nor replaced by half a font size.
    txt::FontRunMetrics parent_bridge;
    if (parent_paragraph->GetFontRunMetrics(parent_bridge) &&
        parent_bridge.valid && parent_bridge.x_height_available) {
      parent_metrics.x_height = parent_bridge.x_height;
      parent_metrics.x_height_available = true;
    }

    if (auto tight = parent_paragraph->TryGetTightGlyphBounds(0)) {
      parent_metrics.glyph_top = tight->rect.Top();
      parent_metrics.glyph_bottom = tight->rect.Bottom();
      parent_metrics.glyph_bounds_available = true;
    }

    if (NeedsGlyphBounds(align.type) &&
        !parent_metrics.glyph_bounds_available) {
      continue;  // unresolved glyph slot: keep native handling.
    }
    if (align.type == kVerticalAlignMiddle &&
        !parent_metrics.x_height_available) {
      continue;  // unresolved x-height: keep native handling.
    }

    if (child->IsInlineTextShadowNode()) {
      auto* inline_child = static_cast<InlineTextShadowNode*>(child);
      inline_child->EnsureDefaultStyle();
      TextStyle child_style = inline_child->text_style_.value();
      auto child_paragraph = LayoutXCharacter(layout_width, child_style);
      txt::FontRunMetrics child_bridge;
      if (!child_paragraph->GetFontRunMetrics(child_bridge) ||
          !child_bridge.valid) {
        // Child run metrics unresolved: leave native handling.
        continue;
      }
      const double offset = child->CalculateBaselineOffset(
          parent_metrics, child_bridge.descent, child_bridge.ascent);
      // Render-only effective baseline style; the source style is untouched.
      inline_child->SetResolvedBaselineShift(offset);
    } else {
      // Inline image/view: resolve against its laid-out box, mirroring the
      // legacy consumer. Only the image refreshes its size from Lynx.
      if (child->IsInlineImageShadowNode()) {
        child->UpdateLayoutStylesFromLynx();
      }
      child->SetBaselineOffset(
          parent_metrics, 0,
          0 - (child->Height() + child->MarginTop() + child->MarginBottom()));
    }
  }
}
#endif

std::shared_ptr<txt::Paragraph> TextRender::LayoutXCharacter(
    double layout_width, const TextStyle& style) {
  auto builder = std::make_unique<TextParagraphBuilder>(true, style);
  builder->PushStyle(style);
  // To get the x-height we default the layout "x"
  std::u16string text = u"x";
  builder->AddText(text);
  auto paragraph = Build(std::move(builder));
  paragraph->Layout(layout_width);
  return paragraph;
}

float TextRender::GetMaxFontSize() {
  auto res = measure_node_->text_style_->font_size.value();
  for (auto* child : measure_node_->GetChildren()) {
    if (child->IsInlineTextShadowNode()) {
      static_cast<InlineTextShadowNode*>(child)->EnsureDefaultStyle();
      res = std::max(res, static_cast<InlineTextShadowNode*>(child)
                              ->text_style_->font_size.value());
    }
  }
  return res;
}

void TextRender::HandleAutoSize(const MeasureConstraint& constraint,
                                ShadowLayoutContextMeasure* context) {
  if (measure_node_->enable_auto_font_size_) {
    if (HasInlineTruncationShadowNode(measure_node_)) {
      return;
    }
    if (constraint.width_mode == TextMeasureMode::kIndefinite ||
        !constraint.width.has_value() || constraint.width.value() <= 0.f) {
      return;
    }
    FontSizeSnapshot font_sizes;
    CaptureFontSizes(measure_node_, font_sizes);
    const auto authored_font_size = measure_node_->text_style_->font_size;
    if (!CheckTextFullyDisplayed(constraint, context)) {
      TryShrinkFontSize(constraint, context);
    } else {
      TryExpandFontSize(constraint, context);
    }
    cache_uses_auto_font_size_ =
        measure_node_->text_style_->font_size != authored_font_size;
    RestoreFontSizes(font_sizes);
  }
}

bool TextRender::CheckTextFullyDisplayed(
    const MeasureConstraint& constraint,
    ShadowLayoutContextMeasure* context_measure) {
  bool exceed_maxlines = measure_node_->text_style_->max_lines.has_value() &&
                         cache_paragraph_->DidExceedMaxLines();
  bool height_has_overflow =
      constraint.height_mode != TextMeasureMode::kIndefinite &&
      context_measure->measured_height_ > constraint.height;
  bool width_has_overflow = false;
  if (measure_node_->text_style_->white_space &&
      measure_node_->text_style_->white_space == WhiteSpace::kNoWrap) {
    width_has_overflow =
        cache_paragraph_->GetMinIntrinsicWidth() > constraint.width;
  }
  return !(exceed_maxlines || height_has_overflow || width_has_overflow);
}

void TextRender::TryShrinkFontSize(
    const MeasureConstraint& constraint,
    ShadowLayoutContextMeasure* context_measure) {
  const double step_granularity =
      measure_node_->auto_font_size_step_granularity_ > 0.
          ? measure_node_->auto_font_size_step_granularity_
          : 1.;
  // FIXME: if the number of auto_font_size_preset_sizes_ is too much, we
  // should use dichotomy to find target
  if (!measure_node_->auto_font_size_preset_sizes_.empty()) {
    if (measure_node_->text_style_->font_size <=
        measure_node_->auto_font_size_preset_sizes_.front()) {
      return;
    } else {
      auto sizes = measure_node_->auto_font_size_preset_sizes_.size();
      for (size_t i = 0; i < sizes; i++) {
        if (measure_node_->text_style_->font_size <
            measure_node_->auto_font_size_preset_sizes_[sizes - i - 1])
          continue;
        measure_node_->text_style_->font_size =
            measure_node_->auto_font_size_preset_sizes_[sizes - i - 1];
        update_flag_ = TextUpdateFlag::kUpdateFlagStyle;
        BuildTextLayout(constraint, context_measure);
        if (CheckTextFullyDisplayed(constraint, context_measure)) {
          return;
        }
      }
    }
    return;
  }

  while (measure_node_->text_style_->font_size >=
         measure_node_->auto_font_size_min_size_) {
    auto current_font_size = measure_node_->text_style_->font_size.value_or(
        kDefaultFontSizeInDip * measure_node_->Logical2ClayPixelRatio());
    auto target_font_size = std::max(current_font_size - step_granularity,
                                     measure_node_->auto_font_size_min_size_);
    if (target_font_size == current_font_size) {
      return;
    }
    measure_node_->text_style_->font_size = target_font_size;
    FlexInlineFontSize(true, measure_node_->text_style_->font_size.value(),
                       measure_node_);
    update_flag_ = TextUpdateFlag::kUpdateFlagStyle;
    BuildTextLayout(constraint, context_measure);
    if (CheckTextFullyDisplayed(constraint, context_measure)) {
      return;
    }
    if (target_font_size == measure_node_->auto_font_size_min_size_) {
      return;
    }
  }
}

void TextRender::TryExpandFontSize(
    const MeasureConstraint& constraint,
    ShadowLayoutContextMeasure* context_measure) {
  const double step_granularity =
      measure_node_->auto_font_size_step_granularity_ > 0.
          ? measure_node_->auto_font_size_step_granularity_
          : 1.;
  // FIXME: if the number of auto_font_size_preset_sizes_ is too much, we
  // should use dichotomy to find target
  if (!measure_node_->auto_font_size_preset_sizes_.empty()) {
    if (measure_node_->text_style_->font_size >=
        measure_node_->auto_font_size_preset_sizes_.back()) {
      return;
    } else {
      for (auto auto_font_size_preset_size :
           measure_node_->auto_font_size_preset_sizes_) {
        if (measure_node_->text_style_->font_size >=
            auto_font_size_preset_size) {
          continue;
        }
        auto pre_paragraph = std::move(cache_paragraph_);
        auto original_font_size = measure_node_->text_style_->font_size;
        measure_node_->text_style_->font_size = auto_font_size_preset_size;
        update_flag_ = TextUpdateFlag::kUpdateFlagStyle;
        BuildTextLayout(constraint, context_measure);
        if (!CheckTextFullyDisplayed(constraint, context_measure)) {
          measure_node_->text_style_->font_size = original_font_size;
          cache_paragraph_ = std::move(pre_paragraph);
          return;
        }
      }
    }
    return;
  }

  while (measure_node_->text_style_->font_size <=
         measure_node_->auto_font_size_max_size_) {
    std::unique_ptr<txt::Paragraph> pre_paragraph = std::move(cache_paragraph_);
    measure_node_->text_style_->font_size =
        measure_node_->text_style_->font_size.value_or(
            kDefaultFontSizeInDip * measure_node_->Logical2ClayPixelRatio()) +
        step_granularity;
    FlexInlineFontSize(false, measure_node_->text_style_->font_size.value(),
                       measure_node_);
    if (measure_node_->text_style_->font_size <=
        measure_node_->auto_font_size_max_size_) {
      update_flag_ = TextUpdateFlag::kUpdateFlagStyle;
      BuildTextLayout(constraint, context_measure);
      if (!CheckTextFullyDisplayed(constraint, context_measure)) {
        measure_node_->text_style_->font_size =
            measure_node_->text_style_->font_size.value_or(
                kDefaultFontSizeInDip *
                measure_node_->Logical2ClayPixelRatio()) -
            step_granularity;
        cache_paragraph_ = std::move(pre_paragraph);
        return;
      }
    } else {
      cache_paragraph_ = std::move(pre_paragraph);
    }
  }
}

void TextRender::FlexInlineFontSize(bool shrink_or_expand, float font_size,
                                    ShadowNode* shadow_node) {
  for (auto* child : shadow_node->GetChildren()) {
    if (child->IsInlineTextShadowNode()) {
      auto inline_text_child = static_cast<InlineTextShadowNode*>(child);
      if ((shrink_or_expand &&
           inline_text_child->text_style_->font_size.value() > font_size) ||
          (!shrink_or_expand &&
           inline_text_child->text_style_->font_size.value() < font_size)) {
        static_cast<InlineTextShadowNode*>(child)->text_style_->font_size =
            font_size;
      }
      FlexInlineFontSize(shrink_or_expand, font_size, child);
    } else if (child->IsInlineViewShadowNode()) {
      FlexInlineFontSize(shrink_or_expand, font_size, child);
    }
  }
}

void TextRender::HandleInlineTruncation(const MeasureConstraint& constraint,
                                        ShadowLayoutContextMeasure* context) {
  for (auto child : measure_node_->GetChildren()) {
    if (child->IsInlineTruncationShadowNode()) {
      auto truncation_node = static_cast<InlineTruncationShadowNode*>(child);
      if (cache_paragraph_ &&
          (cache_paragraph_->DidExceedMaxLines() ||
           (constraint.height_mode != MeasureMode::kIndefinite &&
            cache_paragraph_->GetHeight() > constraint.height &&
            cache_paragraph_->GetLineMetrics().size() > 1))) {
        FloatSize truncation_size = truncation_node->CalculateTruncatedSize();
        if (truncation_size.width() > constraint.width) {
          truncation_node->SetNeedMount(false);
          return;
        }
        truncation_node->SetNeedLayout(true);
        truncation_node->SetNeedMount(true);
        const auto& line_metrics = cache_paragraph_->GetLineMetrics();
        if (line_metrics.empty()) {
          truncation_node->SetNeedMount(false);
          return;
        }
        const bool has_hard_break = std::any_of(
            line_metrics.begin(), line_metrics.end(),
            [](const auto& line_metric) { return line_metric.hard_break; });
        const double truncation_layout_width =
            has_hard_break ? prev_layout_width_
                           : cache_paragraph_->GetMaxIntrinsicWidth();
        auto end_dx = truncation_direction_ == TextDirection::kRtl
                          ? truncation_size.width()
                          : truncation_layout_width - truncation_size.width();
        const auto& last_line = line_metrics.back();
        const auto last_line_height = last_line.ascent + last_line.descent;
        auto end_dy = constraint.height_mode == MeasureMode::kIndefinite
                          ? cache_paragraph_->GetHeight()
                          : std::min<double>(cache_paragraph_->GetHeight(),
                                             constraint.height.value_or(0)) -
                                last_line_height + kLayoutTolerance;
        auto end_glyph_index =
            cache_paragraph_->GetGlyphPositionAtCoordinate(end_dx, end_dy);
        auto end_glyph_boxes =
            end_glyph_index.position > 0
                ? cache_paragraph_->GetRectsForLayoutRange(
                      end_glyph_index.position - 1, end_glyph_index.position)
                : std::vector<txt::Paragraph::TextBox>{};
        size_t display_glyph_num = end_glyph_index.position;
        if (!end_glyph_boxes.empty()) {
          auto glyph_box = end_glyph_boxes.front();
          bool glyph_overlaps_truncation =
              glyph_box.rect.Right() >
              prev_layout_width_ - truncation_size.width();
          if (truncation_direction_ == TextDirection::kRtl) {
            glyph_overlaps_truncation =
                glyph_box.rect.Left() < truncation_size.width();
          }
          if (glyph_overlaps_truncation) {
            display_glyph_num =
                end_glyph_index.position > 0 ? end_glyph_index.position - 1 : 0;
          }
        }
        size_t target_visible_line_index = 0;
        size_t last_visible_line_index = line_metrics.size() - 1;
        if (measure_node_->text_style_->max_lines.has_value() &&
            measure_node_->text_style_->max_lines.value() > 0) {
          last_visible_line_index =
              std::min(line_metrics.size(),
                       static_cast<size_t>(
                           measure_node_->text_style_->max_lines.value())) -
              1;
        }
        if (truncation_node->ShouldPreserveEmptyTruncationLine() &&
            last_visible_line_index > 0 &&
            line_metrics[last_visible_line_index - 1].hard_break &&
            line_metrics[last_visible_line_index].width <= kLayoutTolerance) {
          // TODO: Normalize newline-inclusive line-end metrics across paragraph
          // backends and use end_including_newline directly.
          display_glyph_num = std::min(
              std::max(line_metrics[last_visible_line_index - 1].end_index,
                       line_metrics[last_visible_line_index - 1]
                           .end_including_newline),
              end_glyph_position_);
          target_visible_line_index = last_visible_line_index;
        }
        const size_t max_visible_glyph_num = display_glyph_num;
        const size_t original_end_glyph_position = end_glyph_position_;
        const std::optional<TextOverflow> overflow =
            measure_node_->text_style_->overflow;
        if (target_visible_line_index == 0 && max_visible_glyph_num > 0) {
          const size_t target_glyph_index = max_visible_glyph_num - 1;
          for (size_t i = 0; i < line_metrics.size(); ++i) {
            if (target_glyph_index < line_metrics[i].end_index ||
                i == line_metrics.size() - 1) {
              target_visible_line_index = i;
              break;
            }
          }
        }

        auto rebuild_with_visible_glyph_num = [&](size_t visible_glyph_num) {
          measure_node_->ResetEndIndex();
          truncation_node->SetNeedLayout(true);
          size_t remaining_glyph_num = visible_glyph_num;
          ProcessTruncationContent(remaining_glyph_num, measure_node_);
          inline_truncation_text_length_ = original_end_glyph_position;
          inline_truncation_hidden_count_ = static_cast<int>(
              original_end_glyph_position > visible_glyph_num
                  ? original_end_glyph_position - visible_glyph_num
                  : 0);
          measure_node_->text_style_->overflow = TextOverflow::kClip;
          update_flag_ = TextUpdateFlag::kUpdateFlagStyle;
          BuildTextLayout(constraint, context);
          measure_node_->text_style_->overflow = overflow;
          for (auto truncation_child : child->GetChildren()) {
            if (truncation_child->IsInlineTextShadowNode()) {
              static_cast<InlineTextShadowNode*>(truncation_child)
                  ->LayoutRange(cache_paragraph_.get());
            }
          }
          double visible_bottom = cache_paragraph_->GetHeight();
          if (constraint.height_mode != MeasureMode::kIndefinite) {
            visible_bottom =
                std::min<double>(visible_bottom, constraint.height.value_or(0));
          }
          const auto& rebuilt_line_metrics = cache_paragraph_->GetLineMetrics();
          if (rebuilt_line_metrics.empty()) {
            return false;
          }
          const size_t visible_line_index = std::min(
              target_visible_line_index, rebuilt_line_metrics.size() - 1);
          const auto& visible_line = rebuilt_line_metrics[visible_line_index];
          const double target_line_top =
              visible_line.baseline - visible_line.ascent;
          const double target_line_bottom =
              visible_line.baseline + visible_line.descent;
          return InlineTruncationTextBoxesFit(
              cache_paragraph_.get(), truncation_node, prev_layout_width_,
              visible_bottom, target_line_top, target_line_bottom);
        };

        size_t visible_glyph_num = max_visible_glyph_num;
        // Line breaking can change non-monotonically as text is removed, so
        // back off from the original cut point and keep the closest fit.
        bool found_fit = false;
        while (true) {
          found_fit = rebuild_with_visible_glyph_num(visible_glyph_num);
          if (found_fit || visible_glyph_num == 0) {
            break;
          }
          --visible_glyph_num;
        }
        truncation_node->UpdateTruncatedSize(truncation_size.width(),
                                             truncation_size.height());
        truncation_node->SetNeedLayout(false);
        measure_node_->SetNeedSecondLayout(false);
        return;
      } else {
        truncation_node->SetNeedMount(false);
      }
      return;
    }
  }
}

void TextRender::ProcessTruncationContent(size_t& display_glyph_num,
                                          ShadowNode* node) {
  for (auto* child : node->GetChildren()) {
    if (child->IsRawTextShadowNode()) {
      auto* raw_text_node = static_cast<RawTextShadowNode*>(child);
      auto layout_text_length = raw_text_node->GetLayoutTextUtf16Length();
      auto raw_end_index =
          raw_text_node->GetRawEndIndexForLayoutTextUtf16Length(
              display_glyph_num);
      if (layout_text_length < display_glyph_num) {
        display_glyph_num = display_glyph_num - layout_text_length;
      } else {
        raw_text_node->SetEndIndex(raw_end_index);
        measure_node_->MarkNeedsUpdate(TextUpdateFlag::kUpdateFlagChildren);
        display_glyph_num = 0;
      }
    } else if (child->IsInlineTextShadowNode()) {
      ProcessTruncationContent(display_glyph_num, child);
    } else if (child->IsInlineImageShadowNode() ||
               child->IsInlineViewShadowNode()) {
      if (display_glyph_num > 0) {
        display_glyph_num--;
      } else {
        child->SetEndIndex(0);
      }
    }
  }
}

}  // namespace clay

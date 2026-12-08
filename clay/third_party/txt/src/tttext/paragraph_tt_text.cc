// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"

#include <textra/layout_drawer.h>
#include <textra/layout_region.h>
#include <textra/platform_helper.h>
#include <textra/text_layout.h>
#include <textra/text_line.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include "base/include/string/string_utils.h"
#include "clay/third_party/txt/src/txt/placeholder_run.h"
#ifdef ENABLE_SKITY
#include "clay/third_party/txt/src/txt/font_collection_skity.h"
#else
#include "clay/third_party/txt/src/txt/font_collection_skia.h"
#include "third_party/textlayout/textra/public/textra/platform/skia/skia_canvas_helper.h"
#include "third_party/textlayout/textra/public/textra/run_delegate.h"
#endif

namespace txt {

#ifdef ENABLE_SKITY
namespace {

// TTText paints directly to skity::Canvas, so notify GraphicsCanvas after the
// main text blob is drawn. This keeps the text paint discoverable by Clay's
// raster color animation without changing TTText's rendering behavior.
class ClaySkityCanvasHelper final : public tttext::SkityCanvasHelper {
 public:
  explicit ClaySkityCanvasHelper(clay::GraphicsCanvas* canvas,
                                 bool paint_as_mask = false)
      : tttext::SkityCanvasHelper(canvas->GetGrCanvas()),
        canvas_(canvas),
        paint_as_mask_(paint_as_mask) {}

  void DrawGlyphs(const tttext::ITypefaceHelper* font,
                  uint32_t glyph_count,
                  const uint16_t* glyphs,
                  const char* text,
                  uint32_t text_bytes,
                  float ox,
                  float oy,
                  float* pos_x,
                  float* pos_y,
                  tttext::Painter* painter) override {
    if (glyph_count == 0) {
      return;
    }

    if (!paint_as_mask_) {
      tttext::SkityCanvasHelper::DrawGlyphs(font, glyph_count, glyphs, text,
                                            text_bytes, ox, oy, pos_x, pos_y,
                                            painter);
      canvas_->OnDrawDynamicTextBlob();
      return;
    }

    auto* skity_painter = static_cast<tttext::SkityPainter*>(painter);
    // A foreground painter bypasses Painter's fill color in SkityCanvasHelper.
    // Detach it while drawing the mask so every glyph is opaque white.
    auto platform_painter = std::move(skity_painter->platform_painter_);
    const auto fill_color = painter->GetFillColor();
    const auto stroke_color = painter->GetStrokeColor();
    const auto shadows = painter->GetShadowList();
    painter->SetFillColor(tttext::TTColor::WHITE);
    painter->SetStrokeColor(tttext::TTColor::UNDEFINED);
    painter->SetShadowList({});
    tttext::SkityCanvasHelper::DrawGlyphs(font, glyph_count, glyphs, text,
                                          text_bytes, ox, oy, pos_x, pos_y,
                                          painter);
    painter->SetFillColor(fill_color);
    painter->SetStrokeColor(stroke_color);
    painter->SetShadowList(shadows);
    skity_painter->platform_painter_ = std::move(platform_painter);
    canvas_->OnDrawDynamicTextBlob();
  }

 private:
  clay::GraphicsCanvas* canvas_;
  bool paint_as_mask_;
};

float ResolveParentXHeight(
    const std::shared_ptr<FontCollection>& font_collection,
    const tttext::Style* style,
    const std::shared_ptr<DynamicFontManager>& variation_font_manager) {
  // Other parent alignments require their final position in the line box.
  if (style == nullptr || font_collection == nullptr ||
      style->GetTextSize() <= 0 ||
      style->GetVerticalAlignment() !=
          tttext::CharacterVerticalAlignment::kBaseLine) {
    return 0.f;
  }
  auto tt_font_collection =
      font_collection->GetIFontCollection(variation_font_manager);
  auto typefaces = tt_font_collection.findTypefaces(style->GetFontDescriptor());
  if (typefaces.empty() || typefaces.front() == nullptr) {
    return 0.f;
  }
  const auto& typeface = typefaces.front();
  const auto glyph = typeface->UnicharToGlyph('x');
  if (glyph == 0) {
    return 0.f;
  }
  float bounds[4] = {};
  typeface->GetWidthBound(bounds, glyph, style->GetTextSize());
  return std::max(0.f, -bounds[1]);
}

}  // namespace
#endif

class TTShapeRun : public tttext::RunDelegate {
 public:
  TTShapeRun(const PlaceholderRun& span,
             const tttext::Style& style,
             const std::optional<tttext::FontInfo>& font_info) {
    FML_DCHECK(span.baseline == TextBaseline::kAlphabetic);
    const float height = static_cast<float>(span.height);
    switch (span.alignment) {
      case PlaceholderAlignment::kBaseline: {
        const float baseline = static_cast<float>(span.baseline_offset);
        ascent_ = -baseline;
        descent_ = height - baseline;
        break;
      }
      case PlaceholderAlignment::kAboveBaseline:
        // The placeholder bottom edge rests on the baseline, so the whole
        // placeholder sits above the baseline.
        ascent_ = -height;
        descent_ = 0.f;
        break;
      case PlaceholderAlignment::kBelowBaseline:
        // The placeholder top edge rests on the baseline, so the whole
        // placeholder hangs below the baseline.
        ascent_ = 0.f;
        descent_ = height;
        break;
      case PlaceholderAlignment::kTop: {
        float text_size = style.GetTextSize();
        if (text_size <= 0) {
          text_size = height;
        }
        const float font_ascent = font_info.has_value()
                                      ? font_info->GetAscent()
                                      : -text_size * 0.75f;
        ascent_ = font_ascent;
        descent_ = height + font_ascent;
        break;
      }
      case PlaceholderAlignment::kBottom: {
        float text_size = style.GetTextSize();
        if (text_size <= 0) {
          text_size = height;
        }
        const float font_descent = font_info.has_value()
                                       ? font_info->GetDescent()
                                       : text_size * 0.25f;
        ascent_ = font_descent - height;
        descent_ = font_descent;
        break;
      }
      case PlaceholderAlignment::kMiddle: {
        float text_size = style.GetTextSize();
        if (text_size <= 0) {
          text_size = static_cast<float>(span.height);
        }
        const float text_ascent =
            font_info.has_value() ? -font_info->GetAscent() : text_size * 0.75f;
        const float text_descent = font_info.has_value()
                                       ? font_info->GetDescent()
                                       : text_size - text_ascent;
        const float middle = (text_ascent - text_descent) / 2.f;
        ascent_ = -std::max(0.f, middle + static_cast<float>(span.height) / 2.f);
        descent_ = std::max(0.f, -middle + static_cast<float>(span.height) / 2.f);
        break;
      }
    }
    advance_ = span.width;
  }
  float GetAscent() const override { return ascent_; }
  float GetDescent() const override { return descent_; }
  float GetAdvance() const override { return advance_; }

 private:
  float ascent_;
  float descent_;
  float advance_;
};

namespace {

#ifdef ENABLE_SKITY
std::optional<tttext::FontInfo> ResolveFontInfo(
    const std::shared_ptr<FontCollection>& font_collection,
    const tttext::Style& style,
    const std::shared_ptr<DynamicFontManager>& variation_font_manager) {
#else
std::optional<tttext::FontInfo> ResolveFontInfo(
    const std::shared_ptr<FontCollection>& font_collection,
    const tttext::Style& style) {
#endif
  if (font_collection == nullptr || style.GetTextSize() <= 0) {
    return std::nullopt;
  }
#ifdef ENABLE_SKITY
  auto tt_font_collection =
      font_collection->GetIFontCollection(variation_font_manager);
  auto* tt_font_collection_ptr = &tt_font_collection;
#else
  auto tt_font_collection = font_collection->CreateTTFontCollection();
  auto* tt_font_collection_ptr = tt_font_collection.get();
#endif
  if (tt_font_collection_ptr == nullptr) {
    return std::nullopt;
  }
  auto typefaces =
      tt_font_collection_ptr->findTypefaces(style.GetFontDescriptor());
  if (typefaces.empty() || typefaces.front() == nullptr) {
    return std::nullopt;
  }
  return typefaces.front()->GetFontInfo(style.GetTextSize());
}

}  // namespace

#ifdef ENABLE_SKITY
ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const tttext::ParagraphStyle& paragraph_style,
    std::shared_ptr<DynamicFontManager> variation_font_manager)
    : font_collection_(font_collection),
      variation_font_manager_(std::move(variation_font_manager))
#else
ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const tttext::ParagraphStyle& paragraph_style)
    : font_collection_(font_collection)
#endif
{
  paragraph_ = tttext::Paragraph::Create();
  paragraph_->SetParagraphStyle(&paragraph_style);
}
double ParagraphTTText::GetMaxWidth() {
  if (region_ == nullptr)
    return 0;
  return region_->GetLayoutedWidth();
}
double ParagraphTTText::GetHeight() {
  if (region_ == nullptr)
    return 0;
  return region_->GetLayoutedHeight();
}
double ParagraphTTText::GetLongestLine() {
  return GetMaxWidth();
}
double ParagraphTTText::GetMinIntrinsicWidth() {
  return GetMaxWidth();
}
double ParagraphTTText::GetMaxIntrinsicWidth() {
  return GetMaxWidth();
}
double ParagraphTTText::GetAlphabeticBaseline() {
  if (region_ == nullptr || region_->GetLineCount() == 0) {
    return 0;
  }
  return region_->GetLine(0)->GetLineBaseLine();
}
double ParagraphTTText::GetIdeographicBaseline() {
  if (region_ == nullptr || region_->GetLineCount() == 0) {
    return 0;
  }
  return region_->GetLine(0)->GetLineBottom();
}
std::vector<LineMetrics>& ParagraphTTText::GetLineMetrics() {
  return line_metrics_;
}

bool ParagraphTTText::DidExceedMaxLines() {
  if (region_ == nullptr) {
    return false;
  }
  return region_->DidExceedMaxLines();
}

const char* ParagraphTTText::GetSingleLineGeometryRejectionReason(
    double width) const {
  if (paragraph_ == nullptr || region_ == nullptr) {
    return "no_layout";
  }
  if (!std::isfinite(width) || width <= 0.0) {
    return "invalid_target_width";
  }

  // Read the absolute alignment from the paragraph that was actually built.
  // This avoids treating start + RTL as left alignment.
  if (paragraph_->GetParagraphStyle().GetHorizontalAlign() !=
      tttext::ParagraphHorizontalAlignment::kLeft) {
    return "non_left_alignment";
  }
  if (paragraph_->GetResolvedWriteDirection() != tttext::WriteDirection::kLTR) {
    return "non_ltr_direction";
  }

  // This covers inline views/images and the placeholder used for text-indent.
  if (!placeholder_pos_.empty()) {
    return "has_placeholder";
  }
  if (region_->GetLineCount() != 1) {
    return "not_single_line";
  }
  if (region_->DidExceedMaxLines()) {
    return "exceeded_max_lines";
  }

  const auto text_size = paragraph_->GetCharCount();
  const auto* line = region_->GetLine(0);
  if (text_size == 0 || line == nullptr || !line->IsLayouted() ||
      line->IsEmpty()) {
    return "empty_or_unlayouted_line";
  }
  if (line->GetStartCharPos() != 0 || line->GetEndCharPos() != text_size) {
    return "incomplete_line";
  }

  // TTText trims line-tail spaces after line breaking. A width derived from
  // that trimmed line can be too narrow when the paragraph is laid out again.
  // The index/count are code points; the returned string is UTF-8 bytes.
  const auto last_code_point_utf8 =
      paragraph_->GetContentString(text_size - 1, 1);
  if (last_code_point_utf8.empty()) {
    return "missing_last_character";
  }
  // Line-tail trimming removes space, CR, LF, tab and U+3000. Also exclude
  // the remaining ASCII controls, DEL, NEL, line and paragraph separators.
  if ((last_code_point_utf8.size() == 1 &&
       (static_cast<unsigned char>(last_code_point_utf8[0]) <= 0x20u ||
        last_code_point_utf8[0] == '\x7F')) ||
      last_code_point_utf8 == "\xE3\x80\x80" ||
      last_code_point_utf8 == "\xC2\x85" ||
      last_code_point_utf8 == "\xE2\x80\xA8" ||
      last_code_point_utf8 == "\xE2\x80\xA9") {
    return "trailing_space_or_control";
  }

  const auto layouted_width = region_->GetLayoutedWidth();
  if (!std::isfinite(layouted_width) || layouted_width <= 0.0 ||
      width < layouted_width) {
    return "target_too_narrow";
  }

  return nullptr;
}

void ParagraphTTText::Layout(double width) {
#if defined(ENABLE_SKITY)
  auto i_font_collection =
      font_collection_->GetIFontCollection(variation_font_manager_);
  tttext::TextLayout layout(&i_font_collection,
                            tttext::PlatformHelper::GetSelfRenderingBackend(
                                tttext::RenderingBackend::kSkity));
#else
  auto i_font_collection = font_collection_->CreateTTFontCollection();
  tttext::TextLayout layout(i_font_collection.get(),
                            tttext::RenderingBackend::kSkia);
#endif
  auto& paragraph_style = paragraph_->GetParagraphStyle();
  auto halign = paragraph_style.GetHorizontalAlign();
  if (std::isnan(width)) {
    FML_DCHECK(false) << "The TTText layout width must not be NaN.";
    width = 0;
  }
  const bool is_unbounded =
      std::isinf(width) ||
      width >= static_cast<double>(std::numeric_limits<float>::max());
  if (is_unbounded) {
    paragraph_style.SetHorizontalAlign(
        tttext::ParagraphHorizontalAlignment::kLeft);
  }
  auto layout_halign = paragraph_style.GetHorizontalAlign();
  auto width_mode = layout_halign == tttext::ParagraphHorizontalAlignment::kLeft
                        ? tttext::LayoutMode::kAtMost
                        : tttext::LayoutMode::kDefinite;
  region_ = std::make_unique<tttext::LayoutRegion>(
      width, std::numeric_limits<float>::max(), width_mode,
      tttext::LayoutMode::kAtMost);
  tttext::TTTextContext context;
  context.SetEnableSystemFontAdjust(false);
#if defined(ENABLE_SKITY)
  if (variation_font_manager_ && variation_font_manager_->HasVariations()) {
    // Dynamic aliases are paragraph-local. Do not let TextLayout's shared
    // shape cache retain a result resolved through another paragraph manager.
    context.EnableFeature(tttext::FeatureOption::kDisableShapeCache, true);
  }
#endif
  if (need_trim_space_) {
    context.EnableFeature(ttoffice::tttext::FeatureOption::kTrimLineTailSpace,
                          false);
  }
  tttext::LayoutResult result =
      layout.Layout(paragraph_.get(), region_.get(), context);
  if (is_unbounded) {
    paragraph_style.SetHorizontalAlign(halign);
  }
  if (result != tttext::LayoutResult::kNormal &&
      result != tttext::LayoutResult::kBreakPage) {
    FML_DCHECK(false) << "TTText layout result is not normal!";
  }
  line_metrics_.resize(region_->GetLineCount());

  for (uint32_t k = 0; k < region_->GetLineCount(); k++) {
    auto* text_line = region_->GetLine(k);
    auto& metrics = line_metrics_[k];
    metrics.baseline = text_line->GetLineBaseLine();
    metrics.ascent = metrics.baseline - text_line->GetLineTop();
    metrics.descent = text_line->GetLineBottom() - metrics.baseline;
    float rect_ltwh[4];
    text_line->GetBoundingRectForLine(rect_ltwh);
    metrics.width = rect_ltwh[2];
    metrics.height = text_line->GetLineBottom();
    metrics.line_number = k;
    metrics.start_index = text_line->GetStartCharPos();
    metrics.end_index = text_line->GetEndCharPos();
    metrics.start_index = index_mapper_.ToUTF16Position(metrics.start_index);
    metrics.end_index = index_mapper_.ToUTF16Position(metrics.end_index);
    metrics.hard_break =
        paragraph_->GetContentString(text_line->GetEndCharPos(), 1) == "\n";
  }
}

void ParagraphTTText::Paint(SkCanvas* canvas, double x, double y) {
#ifdef ENABLE_SKITY
  FML_DCHECK(false);
#else
  canvas->save();
  canvas->translate(x, y);
  SkiaCanvasHelper helper(canvas);
  tttext::LayoutDrawer drawer(&helper);
  drawer.DrawLayoutPage(region_.get());
  canvas->restore();
#endif
}

void ParagraphTTText::PaintMask(SkCanvas* canvas, double x, double y) {
#ifdef ENABLE_SKITY
  FML_DCHECK(false);
#else
  paragraph_->SaveStyle();
  tttext::Style mask_style;
  mask_style.SetForegroundColor(tttext::TTColor(0xFFFFFFFF));
  mask_style.SetForegroundPainter(nullptr);
  paragraph_->ApplyStyleInRange(mask_style, 0, paragraph_->GetCharCount());
  Paint(canvas, x, y);
  paragraph_->RestoreStyle();
#endif
}

#ifdef ENABLE_SKITY
void ParagraphTTText::Paint(clay::GraphicsCanvas* canvas, double x, double y) {
  canvas->Save();
  canvas->Translate(x, y);
  ClaySkityCanvasHelper helper(canvas);
  tttext::LayoutDrawer drawer(&helper);
  drawer.DrawLayoutPage(region_.get());
  canvas->Restore();
}

void ParagraphTTText::PaintMask(clay::GraphicsCanvas* canvas,
                                double x,
                                double y) {
  canvas->Save();
  canvas->Translate(x, y);
  ClaySkityCanvasHelper helper(canvas, true);
  tttext::LayoutDrawer drawer(&helper);
  drawer.DrawLayoutPage(region_.get());
  canvas->Restore();
}
#endif

std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForRange(
    size_t start,
    size_t end,
    Paragraph::RectHeightStyle rect_height_style,
    Paragraph::RectWidthStyle rect_width_style) {
  std::vector<TextBox> result;
  start = index_mapper_.ToTTTextPosition(start);
  end = index_mapper_.ToTTTextRangeEnd(end);
  // TextLayout's tight bounds API applies to both axes. A request for
  // tight bounds on only one axis uses the layout bounds.
#ifdef CLAY_TTTEXT_HAS_TIGHT_RANGE_BOUNDS
  constexpr bool has_tight_range_bounds = true;
#else
  constexpr bool has_tight_range_bounds = false;
#endif
  // Use logical bounds for RTL paragraphs until range boxes carry run
  // direction. The ink bounds do not preserve the hit and truncation edges.
  const bool tight =
      has_tight_range_bounds && rect_height_style == RectHeightStyle::kTight &&
      rect_width_style == RectWidthStyle::kTight &&
      GetResolvedWriteDirection() == tttext::WriteDirection::kLTR;
  for (uint32_t k = 0; k < region_->GetLineCount(); k++) {
    auto* text_line = region_->GetLine(k);
    size_t start_index = text_line->GetStartCharPos();
    size_t end_index = text_line->GetEndCharPos();

    // Check to see if we are finished.
    if (start_index >= end)
      break;

    if (end_index <= start)
      continue;

    const size_t range_start = std::max(start, start_index);
    const size_t range_end = std::min(end, end_index);
    float rect[4] = {0};
    if (tight) {
      // Returns [left, ascent, right, descent], with ascent/descent relative
      // to the line baseline. Convert to paragraph-absolute LTRB using the
      // line baseline: top = baseline + ascent, bottom = baseline + descent.
      text_line->GetTightBoundingRectByCharRange(rect, range_start, range_end);
      const float baseline = text_line->GetLineBaseLine();
      result.emplace_back(
          TextBox(skity::Rect::MakeLTRB(rect[0], baseline + rect[1], rect[2],
                                        baseline + rect[3]),
                  TextDirection::ltr));
    } else {
      // Normal bounds are already returned as line-absolute LTWH.
      text_line->GetBoundingRectByCharRange(rect, range_start, range_end);
      result.emplace_back(
          TextBox(skity::Rect::MakeXYWH(rect[0], rect[1], rect[2], rect[3]),
                  TextDirection::ltr));
    }
  }
  return result;
}
std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForPlaceholders() {
  std::vector<TextBox> result;
  for (uint32_t k = 0; k < region_->GetLineCount(); k++) {
    auto* text_line = region_->GetLine(k);
    size_t start_index = text_line->GetStartCharPos();
    size_t end_index = text_line->GetEndCharPos();
    for (size_t i = 0; i < placeholder_pos_.size(); i++) {
      if (placeholder_pos_[i] >= start_index &&
          placeholder_pos_[i] < end_index) {
        float rect[4] = {0};
        text_line->GetCharBoundingRect(rect, placeholder_pos_[i]);
        if (rect[2] != 0 && rect[3] != 0) {
          result.push_back(
              TextBox(skity::Rect::MakeXYWH(rect[0], rect[1], rect[2], rect[3]),
                      TextDirection::ltr, i));
        }
      }
    }
  }
  return result;
}
Paragraph::PositionWithAffinity ParagraphTTText::GetGlyphPositionAtCoordinate(
    double dx,
    double dy) {
  ttoffice::tttext::CharPos result = 0;
  for (uint32_t k = 0; k < region_->GetLineCount(); k++) {
    auto* text_line = region_->GetLine(k);
    float rect[4] = {0};
    text_line->GetBoundingRectForLine(rect);
    if (k == region_->GetLineCount() - 1 && dy > rect[1] + rect[3]) {
      dy = rect[1] + rect[3];
    }
    if (rect[2] != 0 && rect[3] != 0 && dy <= rect[1] + rect[3]) {
      if ((k != 0 && dy < rect[1])) {
        break;
      }
      auto char_pos = text_line->GetCharPosByCoordinateX(dx);
      if (char_pos > 0) {
        auto end_char = paragraph_->GetContentString(char_pos - 1, 1);
        if (end_char == "\n") {
          char_pos -= 1;
        }
      }
      result += char_pos;
      break;
    } else {
      result += text_line->GetCharCount();
    }
  }
  result = index_mapper_.ToUTF16Position(result);
  return Paragraph::PositionWithAffinity(result, Paragraph::DOWNSTREAM);
}
Paragraph::Range<size_t> ParagraphTTText::GetWordBoundary(size_t offset) {
  if (region_ == nullptr)
    return Range<size_t>(0, 0);
  if (index_mapper_.GetUTF16Size() == 0)
    return Range<size_t>(0, 0);
  offset = index_mapper_.ToTTTextPosition(offset);
  auto word = paragraph_->GetWordBoundary(offset);
  word.first = index_mapper_.ToUTF16Position(word.first);
  word.second = index_mapper_.ToUTF16Position(word.second);
  return Paragraph::Range<size_t>(word.first, word.second);
}

Paragraph::Range<size_t> ParagraphTTText::GetGraphemeBoundary(
    size_t offset) const {
  auto grapheme =
      paragraph_->GetGraphemeBoundary(index_mapper_.ToTTTextPosition(offset));
  return Paragraph::Range<size_t>(
      index_mapper_.ToUTF16Position(grapheme.first),
      index_mapper_.ToUTF16Position(grapheme.second));
}

void ParagraphTTText::UpdateForegroundPaint(size_t text_size,
#ifdef ENABLE_SKITY
                                            skity::Paint paint) {
#else
                                            SkPaint paint) {
#endif
  sk_paint_ = paint;

#ifdef ENABLE_SKITY
  tt_painter_.platform_painter_ = std::make_unique<skity::Paint>(sk_paint_);
#else
  tt_painter_.sk_paint_ = std::make_unique<SkPaint>(sk_paint_);
#endif
  tttext::Style style;
  style.SetForegroundPainter(&tt_painter_);
  text_size = index_mapper_.ToTTTextRangeEnd(text_size);
  paragraph_->ApplyStyleInRange(style, 0, text_size);
}

#ifdef ENABLE_SKITY
void ParagraphTTText::UpdateForegroundPaint(size_t start,
                                            size_t end,
                                            skity::Paint paint) {
  // Make sure start and end are valid positions.
  tttext::Style style;
  auto skity_painter = std::make_unique<tttext::SkityPainter>();
  tttext::SkityPainter* tt_painter = skity_painter.get();
  tt_painters_.push_back(std::move(skity_painter));
  tt_painter->platform_painter_ = std::make_unique<skity::Paint>(paint);
  style.SetForegroundPainter(tt_painter);
  start = index_mapper_.ToTTTextPosition(start);
  end = index_mapper_.ToTTTextRangeEnd(end);
  paragraph_->ApplyStyleInRange(style, start, end - start);
}
#endif

void ParagraphTTText::AddPlaceholder(tttext::Style& style,
                                     PlaceholderRun& span,
                                     bool is_float,
                                     const tttext::Style* parent_style) {
#ifdef ENABLE_SKITY
  auto font_info =
      ResolveFontInfo(font_collection_, style, variation_font_manager_);
  const float parent_x_height = ResolveParentXHeight(
      font_collection_, parent_style, variation_font_manager_);
  if (parent_x_height > 0.f) {
    // Express CSS middle as baseline-relative metrics so TTText does not apply
    // its line-box middle adjustment a second time.
    auto middle_style = style;
    middle_style.SetVerticalAlignment(
        tttext::CharacterVerticalAlignment::kBaseLine);
    auto middle_span = span;
    middle_span.alignment = PlaceholderAlignment::kBaseline;
    middle_span.baseline_offset = (span.height + parent_x_height) / 2.f;
    auto delegate =
        std::make_unique<TTShapeRun>(middle_span, middle_style, font_info);
    placeholder_pos_.push_back(paragraph_->GetCharCount());
    index_mapper_.AppendText(u"\uFFFC");
    paragraph_->AddShapeRun(&middle_style, std::move(delegate), is_float);
    return;
  }
#else
  (void)parent_style;
  auto font_info = ResolveFontInfo(font_collection_, style);
#endif
  auto delegate = std::make_unique<TTShapeRun>(span, style, font_info);
  placeholder_pos_.push_back(paragraph_->GetCharCount());
  index_mapper_.AppendText(u"\uFFFC");
  paragraph_->AddShapeRun(&style, std::move(delegate), is_float);
}

void ParagraphTTText::AddTextRun(tttext::Style& style,
                                 const std::u16string& content) {
  const std::u16string supported_content =
      content.substr(0, content.find(u'\0'));
  index_mapper_.AppendText(supported_content);
  const std::string utf8_content = lynx::base::U16StringToU8(supported_content);
  paragraph_->AddTextRun(&style, utf8_content.data(),
                         static_cast<uint32_t>(utf8_content.size()));
}
void ParagraphTTText::AddTextRun(tttext::Style& style,
                                 const std::string& content) {
  const std::string supported_content = content.substr(0, content.find('\0'));
  index_mapper_.AppendText(lynx::base::U8StringToU16(supported_content));
  paragraph_->AddTextRun(&style, supported_content.data(),
                         static_cast<uint32_t>(supported_content.size()));
}
uint32_t ParagraphTTText::GetTextSize() const {
  return static_cast<uint32_t>(index_mapper_.GetUTF16Size());
}
tttext::WriteDirection ParagraphTTText::GetResolvedWriteDirection() const {
  return paragraph_->GetResolvedWriteDirection();
}

}  // namespace txt

// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"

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
#endif

namespace txt {

#ifdef ENABLE_SKITY
namespace {

const textra_backend_canvas_api_t& ClayCanvasCallbacks(bool mask) {
  static const auto normal = [] {
    auto api = textra_host::SkityCanvasCallbacks();
    api.draw_glyphs = [](void* userdata, void* canvas, void* face,
                         uint32_t count, const uint16_t* glyphs,
                         const char* text, uint32_t bytes, float x, float y,
                         float* positions_x, float* positions_y,
                         const textra_backend_paint_t* paint) {
      if (!count)
        return TEXTRA_STATUS_OK;
      auto status = textra_host::SkityCanvasCallbacks().draw_glyphs(
          nullptr, canvas, face, count, glyphs, text, bytes, x, y, positions_x,
          positions_y, paint);
      static_cast<clay::GraphicsCanvas*>(userdata)->OnDrawDynamicTextBlob();
      return status;
    };
    return api;
  }();
  static const auto masked = [] {
    auto api = normal;
    api.draw_glyphs = [](void* userdata, void* canvas, void* face,
                         uint32_t count, const uint16_t* glyphs, const char*,
                         uint32_t, float x, float y, float* positions_x,
                         float* positions_y,
                         const textra_backend_paint_t* view) {
      if (!count)
        return TEXTRA_STATUS_OK;
      // A mask deliberately ignores host shaders, stroke and text shadows.
      // Geometry and synthetic font styling remain those of this layout.
      skity::Paint paint;
      paint.SetColor(0xffffffff);
      paint.SetStyle(skity::Paint::kFill_Style);
      paint.SetTextSize(view->text_size);
      auto blob = textra_host::MakeSkityTextBlob(
          *static_cast<textra_host::SkityTypeface*>(face), count, glyphs,
          positions_x, positions_y, *view);
      static_cast<textra_host::SkityCanvasContext*>(canvas)
          ->canvas->DrawTextBlob(blob, x, y, paint);
      static_cast<clay::GraphicsCanvas*>(userdata)->OnDrawDynamicTextBlob();
      return TEXTRA_STATUS_OK;
    };
    return api;
  }();
  return mask ? masked : normal;
}

}  // namespace
#endif

#ifdef ENABLE_SKITY
bool ParagraphTTText::HasFontVariations() const {
  return variation_font_manager_ && variation_font_manager_->HasVariations();
}
ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const textra_paragraph_style_t* paragraph_style,
    std::shared_ptr<DynamicFontManager> variation_font_manager)
    : font_collection_(std::move(font_collection)),
      variation_font_manager_(std::move(variation_font_manager)),
      text_layout_(font_collection_ ? font_collection_->CreateTextLayout(
                                          variation_font_manager_)
                                    : nullptr)
#else
bool ParagraphTTText::HasFontVariations() const {
  return false;
}
ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const textra_paragraph_style_t* paragraph_style)
    : font_collection_(std::move(font_collection)),
      text_layout_(font_collection_ ? font_collection_->CreateTextLayout()
                                    : nullptr)
#endif
{
  if (paragraph_style) {
    if (!CheckTTText(textra_host::CreateHandle(
            paragraph_style_, textra_paragraph_style_clone, paragraph_style)))
      return;
  } else if (!CheckTTText(textra_host::CreateHandle(
                 paragraph_style_, textra_paragraph_style_create)))
    return;
  textra_paragraph_options_t options{};
  options.struct_size = sizeof(options);
  if (!CheckTTText(textra_host::CreateHandle(
          paragraph_, textra_paragraph_create, &options)))
    return;
  CheckTTText(textra_paragraph_set_paragraph_style(paragraph_.get(),
                                                   paragraph_style_.get()));
}

textra_layout_region_metrics_t ParagraphTTText::RegionMetrics() const {
  textra_layout_region_metrics_t metrics{};
  metrics.struct_size = sizeof(metrics);
  if (region_)
    CheckTTText(textra_layout_region_get_metrics(region_.get(), &metrics));
  return metrics;
}

bool ParagraphTTText::LineMetrics(uint32_t index,
                                  textra_text_line_metrics_t* metrics) const {
  metrics->struct_size = sizeof(*metrics);
  return region_ && textra_text_line_get_metrics(region_.get(), index,
                                                 metrics) == TEXTRA_STATUS_OK;
}

uint32_t ParagraphTTText::CharacterCount() const {
  uint32_t count = 0;
  if (paragraph_)
    CheckTTText(textra_paragraph_get_char_count(paragraph_.get(), &count));
  return count;
}

std::string ParagraphTTText::ContentString(uint32_t start,
                                           uint32_t length) const {
  const auto count = CharacterCount();
  if (start >= count || !length)
    return {};
  textra_text_range_t range{start, start + std::min(length, count - start)};
  uint32_t bytes = 0;
  if (!CheckTTText(textra_paragraph_copy_text(paragraph_.get(), &range, nullptr,
                                              0, &bytes)))
    return {};
  std::string text(bytes, '\0');
  if (!CheckTTText(textra_paragraph_copy_text(paragraph_.get(), &range,
                                              text.data(), bytes, &bytes)))
    return {};
  return text;
}

double ParagraphTTText::GetMaxWidth() {
  return RegionMetrics().width;
}
double ParagraphTTText::GetHeight() {
  return RegionMetrics().height;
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
  textra_text_line_metrics_t line{};
  return LineMetrics(0, &line) ? line.baseline : 0;
}
double ParagraphTTText::GetIdeographicBaseline() {
  textra_text_line_metrics_t line{};
  return LineMetrics(0, &line) ? line.bottom : 0;
}
std::vector<LineMetrics>& ParagraphTTText::GetLineMetrics() {
  return line_metrics_;
}
bool ParagraphTTText::DidExceedMaxLines() {
  return RegionMetrics().exceeded_max_lines;
}

const char* ParagraphTTText::GetSingleLineGeometryRejectionReason(
    double width) const {
  if (!paragraph_ || !region_)
    return "no_layout";
  if (!std::isfinite(width) || width <= 0)
    return "invalid_target_width";
  textra_horizontal_alignment_t alignment{};
  if (!CheckTTText(textra_paragraph_style_get_horizontal_alignment(
          paragraph_style_.get(), &alignment)) ||
      alignment != TEXTRA_HORIZONTAL_ALIGNMENT_LEFT)
    return "non_left_alignment";
  if (GetResolvedWriteDirection() != TEXTRA_WRITE_DIRECTION_LTR)
    return "non_ltr_direction";
  if (!placeholder_pos_.empty())
    return "has_placeholder";
  const auto metrics = RegionMetrics();
  if (metrics.line_count != 1)
    return "not_single_line";
  if (metrics.exceeded_max_lines)
    return "exceeded_max_lines";
  const auto count = CharacterCount();
  textra_text_line_metrics_t line{};
  if (!count || !LineMetrics(0, &line) || line.start_char == line.end_char)
    return "empty_or_unlayouted_line";
  if (line.start_char != 0 || line.end_char != count)
    return "incomplete_line";
  const auto last = ContentString(count - 1, 1);
  if (last.empty())
    return "missing_last_character";
  if ((last.size() == 1 &&
       (static_cast<unsigned char>(last[0]) <= 0x20u || last[0] == '\x7f')) ||
      last == "\xe3\x80\x80" || last == "\xc2\x85" || last == "\xe2\x80\xa8" ||
      last == "\xe2\x80\xa9")
    return "trailing_space_or_control";
  if (!std::isfinite(metrics.width) || metrics.width <= 0 ||
      width < metrics.width)
    return "target_too_narrow";
  return nullptr;
}

void ParagraphTTText::Layout(double width) {
  region_.reset();
  line_metrics_.clear();
  if (!paragraph_ || !text_layout_)
    return;
  if (std::isnan(width)) {
    FML_DCHECK(false) << "The TTText layout width must not be NaN.";
    width = 0;
  }
  const bool unbounded = std::isinf(width) || width >= 1e6;
  textra_host::ParagraphStyle style;
  if (!CheckTTText(textra_host::CreateHandle(
          style, textra_paragraph_style_clone, paragraph_style_.get())))
    return;
  textra_horizontal_alignment_t alignment{};
  if (!CheckTTText(textra_paragraph_style_get_horizontal_alignment(style.get(),
                                                                   &alignment)))
    return;
  if (unbounded) {
    alignment = TEXTRA_HORIZONTAL_ALIGNMENT_LEFT;
    if (!CheckTTText(textra_paragraph_style_set_horizontal_alignment(
            style.get(), alignment)))
      return;
  }
  // Keep configured style separate: restoring it after layout would invalidate
  // the C API result. Each layout uses a fresh configuration snapshot.
  if (!CheckTTText(
          textra_paragraph_set_paragraph_style(paragraph_.get(), style.get())))
    return;
  textra_layout_region_options_t options{};
  options.struct_size = sizeof(options);
  options.width = unbounded ? 1e6f : std::max(0.f, static_cast<float>(width));
  options.height = 1e6f;
  options.width_mode = alignment == TEXTRA_HORIZONTAL_ALIGNMENT_LEFT
                           ? TEXTRA_LAYOUT_MODE_AT_MOST
                           : TEXTRA_LAYOUT_MODE_DEFINITE;
  options.height_mode = TEXTRA_LAYOUT_MODE_AT_MOST;
  textra_host::Region region;
  textra_host::Context context;
  if (!CheckTTText(textra_host::CreateHandle(
          region, textra_layout_region_create, &options)) ||
      !CheckTTText(
          textra_host::CreateHandle(context, textra_text_context_create)) ||
      !CheckTTText(textra_text_context_set_feature(
          context.get(), TEXTRA_FEATURE_SYSTEM_FONT_ADJUST, false)))
    return;
  if (HasFontVariations()) {
    if (!CheckTTText(textra_text_context_set_feature(
            context.get(), TEXTRA_FEATURE_DISABLE_SHAPE_CACHE, true)))
      return;
  }
  if (need_trim_space_ &&
      !CheckTTText(textra_text_context_set_feature(
          context.get(), TEXTRA_FEATURE_TRIM_LINE_TAIL_SPACE, false)))
    return;
  textra_layout_flow_t flow{};
  if (!CheckTTText(textra_text_layout_layout(text_layout_.get(),
                                             paragraph_.get(), region.get(),
                                             context.get(), &flow)))
    return;
  FML_DCHECK(flow == TEXTRA_LAYOUT_FLOW_NORMAL ||
             flow == TEXTRA_LAYOUT_FLOW_BREAK_REGION);
  region_ = std::move(region);
  const auto count = RegionMetrics().line_count;
  line_metrics_.resize(count);
  for (uint32_t index = 0; index < count; ++index) {
    textra_text_line_metrics_t line{};
    textra_rect_t bounds{};
    if (!LineMetrics(index, &line) ||
        !CheckTTText(textra_text_line_get_bounds(region_.get(), index, nullptr,
                                                 false, &bounds)))
      continue;
    auto& result = line_metrics_[index];
    result.baseline = line.baseline;
    result.ascent = line.baseline - line.top;
    result.descent = line.bottom - line.baseline;
    result.width = bounds.right - bounds.left;
    result.height = line.bottom;
    result.line_number = index;
    result.start_index = index_mapper_.ToUTF16Position(line.start_char);
    result.end_index = index_mapper_.ToUTF16Position(line.end_char);
    result.hard_break = ContentString(line.end_char, 1) == "\n";
  }
}

void ParagraphTTText::Draw(const textra_canvas_options_t& canvas) {
  if (!region_)
    return;
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas;
  textra_host::Drawer drawer;
  if (!CheckTTText(textra_host::CreateHandle(
          drawer, textra_layout_drawer_create, &options)))
    return;
  CheckTTText(textra_layout_drawer_draw_region(drawer.get(), region_.get()));
}

void ParagraphTTText::Paint(SkCanvas* canvas, double x, double y) {
#ifdef ENABLE_SKITY
  FML_DCHECK(false);
#else
  if (!canvas)
    return;
  canvas->save();
  canvas->translate(x, y);
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.backend = TEXTRA_RENDERING_BACKEND_SKIA;
  options.native_canvas = canvas;
  options.callbacks = &textra_host::SkiaCanvasCallbacks();
  Draw(options);
  canvas->restore();
#endif
}

void ParagraphTTText::PaintMask(SkCanvas* canvas, double x, double y) {
#ifdef ENABLE_SKITY
  FML_DCHECK(false);
#else
  textra_host::Style style;
  textra_text_range_t range{0, CharacterCount()};
  if (!CheckTTText(textra_host::CreateHandle(style, textra_style_create)) ||
      !CheckTTText(
          textra_style_set_foreground_color(style.get(), 0xffffffff)) ||
      !CheckTTText(textra_style_set_foreground_paint(style.get(), nullptr)) ||
      !CheckTTText(textra_paragraph_save_style(paragraph_.get())))
    return;
  if (CheckTTText(
          textra_paragraph_apply_style(paragraph_.get(), style.get(), &range)))
    Paint(canvas, x, y);
  CheckTTText(textra_paragraph_restore_style(paragraph_.get()));
#endif
}

#ifdef ENABLE_SKITY
void ParagraphTTText::Paint(clay::GraphicsCanvas* canvas, double x, double y) {
  if (!canvas)
    return;
  canvas->Save();
  canvas->Translate(x, y);
  textra_host::SkityCanvasContext context{canvas->GetGrCanvas()};
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.native_canvas = &context;
  options.callbacks = &ClayCanvasCallbacks(false);
  options.userdata = canvas;
  Draw(options);
  canvas->Restore();
}
void ParagraphTTText::PaintMask(clay::GraphicsCanvas* canvas,
                                double x,
                                double y) {
  if (!canvas)
    return;
  canvas->Save();
  canvas->Translate(x, y);
  textra_host::SkityCanvasContext context{canvas->GetGrCanvas()};
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.native_canvas = &context;
  options.callbacks = &ClayCanvasCallbacks(true);
  options.userdata = canvas;
  Draw(options);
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
  const bool tight = has_tight_range_bounds &&
                     rect_height_style == RectHeightStyle::kTight &&
                     rect_width_style == RectWidthStyle::kTight &&
                     GetResolvedWriteDirection() == TEXTRA_WRITE_DIRECTION_LTR;
  for (uint32_t index = 0; index < RegionMetrics().line_count; ++index) {
    textra_text_line_metrics_t line{};
    if (!LineMetrics(index, &line) || line.start_char >= end)
      break;
    if (line.end_char <= start)
      continue;
    textra_text_range_t range{
        static_cast<uint32_t>(std::max<size_t>(start, line.start_char)),
        static_cast<uint32_t>(std::min<size_t>(end, line.end_char))};
    textra_rect_t rect{};
    // The C API normalizes both normal and tight bounds to region LTRB.
    if (CheckTTText(textra_text_line_get_bounds(region_.get(), index, &range,
                                                tight, &rect))) {
      result.emplace_back(
          skity::Rect::MakeLTRB(rect.left, rect.top, rect.right, rect.bottom),
          TextDirection::ltr);
    }
  }
  return result;
}
std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForPlaceholders() {
  std::vector<TextBox> result;
  for (uint32_t index = 0; index < RegionMetrics().line_count; ++index) {
    textra_text_line_metrics_t line{};
    if (!LineMetrics(index, &line))
      continue;
    for (size_t placeholder = 0; placeholder < placeholder_pos_.size();
         ++placeholder) {
      const auto position = placeholder_pos_[placeholder];
      if (position < line.start_char || position >= line.end_char)
        continue;
      textra_text_range_t range{static_cast<uint32_t>(position),
                                static_cast<uint32_t>(position + 1)};
      textra_rect_t rect{};
      if (CheckTTText(textra_text_line_get_bounds(region_.get(), index, &range,
                                                  false, &rect)) &&
          rect.right != rect.left && rect.bottom != rect.top) {
        result.emplace_back(
            skity::Rect::MakeLTRB(rect.left, rect.top, rect.right, rect.bottom),
            TextDirection::ltr, placeholder);
      }
    }
  }
  return result;
}
Paragraph::PositionWithAffinity ParagraphTTText::GetGlyphPositionAtCoordinate(
    double dx,
    double dy) {
  uint32_t result = 0;
  const auto count = RegionMetrics().line_count;
  for (uint32_t index = 0; index < count; ++index) {
    textra_text_line_metrics_t line{};
    textra_rect_t rect{};
    if (!LineMetrics(index, &line) ||
        !CheckTTText(textra_text_line_get_bounds(region_.get(), index, nullptr,
                                                 false, &rect)))
      continue;
    if (index == count - 1 && dy > rect.bottom)
      dy = rect.bottom;
    if (rect.right != rect.left && rect.bottom != rect.top &&
        dy <= rect.bottom) {
      if (index != 0 && dy < rect.top)
        break;
      if (!CheckTTText(
              textra_text_line_hit_test(region_.get(), index, dx, &result)))
        break;
      // The hit is paragraph-relative. A preceding newline belongs to the
      // previous line when the hit is at this line's first character.
      if (result > line.start_char && ContentString(result - 1, 1) == "\n")
        --result;
      break;
    }
    result = line.end_char;
  }
  return {index_mapper_.ToUTF16Position(result), Paragraph::DOWNSTREAM};
}
Paragraph::Range<size_t> ParagraphTTText::GetWordBoundary(size_t offset) {
  if (!region_ || !index_mapper_.GetUTF16Size())
    return {0, 0};
  textra_text_range_t range{};
  if (textra_paragraph_get_word_boundary(paragraph_.get(),
                                         index_mapper_.ToTTTextPosition(offset),
                                         &range) != TEXTRA_STATUS_OK)
    return {0, 0};
  return {index_mapper_.ToUTF16Position(range.start),
          index_mapper_.ToUTF16Position(range.end)};
}
Paragraph::Range<size_t> ParagraphTTText::GetGraphemeBoundary(
    size_t offset) const {
  textra_text_range_t range{};
  if (textra_paragraph_get_grapheme_boundary(
          paragraph_.get(), index_mapper_.ToTTTextPosition(offset), &range) !=
      TEXTRA_STATUS_OK)
    return {0, 0};
  return {index_mapper_.ToUTF16Position(range.start),
          index_mapper_.ToUTF16Position(range.end)};
}

void ParagraphTTText::UpdateForegroundPaint(size_t text_size,
                                            ForegroundPaint paint) {
  if (!foreground_paint_) {
    auto object = std::make_unique<ForegroundPaint>(std::move(paint));
    textra_host_paint_options_t options{};
    options.struct_size = sizeof(options);
    options.paint = object.get();
    options.destroy = [](void*, void* value) {
      delete static_cast<ForegroundPaint*>(value);
    };
    if (!CheckTTText(textra_host::CreateHandle(
            foreground_paint_, textra_host_paint_create, &options)))
      return;
    foreground_object_ = object.release();
  } else {
    // Reuse the same owned host object between operations, as the old mutable
    // painter did, so animated full-text colors do not accumulate resources.
    *foreground_object_ = std::move(paint);
  }
  textra_host::Style style;
  textra_text_range_t range{
      0, static_cast<uint32_t>(index_mapper_.ToTTTextRangeEnd(text_size))};
  if (!CheckTTText(textra_host::CreateHandle(style, textra_style_create)) ||
      !CheckTTText(textra_style_set_foreground_paint(style.get(),
                                                     foreground_paint_.get())))
    return;
  CheckTTText(
      textra_paragraph_apply_style(paragraph_.get(), style.get(), &range));
}
#ifdef ENABLE_SKITY
void ParagraphTTText::UpdateForegroundPaint(size_t start,
                                            size_t end,
                                            skity::Paint paint) {
  textra_host::Style style;
  textra_text_range_t range{
      static_cast<uint32_t>(index_mapper_.ToTTTextPosition(start)),
      static_cast<uint32_t>(index_mapper_.ToTTTextRangeEnd(end))};
  if (!CheckTTText(textra_host::CreateHandle(style, textra_style_create)) ||
      !CheckTTText(textra_host::SetSkityForegroundPaint(style.get(), paint)))
    return;
  CheckTTText(
      textra_paragraph_apply_style(paragraph_.get(), style.get(), &range));
}
#endif

void ParagraphTTText::AddPlaceholder(const textra_style_t* style,
                                     PlaceholderRun& span,
                                     bool is_float) {
  FML_DCHECK(span.baseline == TextBaseline::kAlphabetic);
  auto metrics = std::make_unique<textra_run_metrics_t>();
  metrics->struct_size = sizeof(*metrics);
  const float height = static_cast<float>(span.height);
  float text_size = 0;
  CheckTTText(textra_style_get_text_size(style, &text_size));
  if (text_size <= 0)
    text_size = height;
  std::optional<textra_backend_font_metrics_t> font_info;
  if (font_collection_ && (span.alignment == PlaceholderAlignment::kTop ||
                           span.alignment == PlaceholderAlignment::kBottom ||
                           span.alignment == PlaceholderAlignment::kMiddle)) {
#ifdef ENABLE_SKITY
    font_info = font_collection_->GetFontInfo(style, variation_font_manager_);
#else
    font_info = font_collection_->GetFontInfo(style);
#endif
  }
  const float font_ascent = font_info ? font_info->ascent : -text_size * 0.75f;
  const float font_descent = font_info ? font_info->descent : text_size * 0.25f;
  switch (span.alignment) {
    case PlaceholderAlignment::kBaseline:
      metrics->ascent = -span.baseline_offset;
      metrics->descent = height - span.baseline_offset;
      break;
    case PlaceholderAlignment::kAboveBaseline:
      metrics->ascent = -height;
      metrics->descent = 0;
      break;
    case PlaceholderAlignment::kBelowBaseline:
      metrics->ascent = 0;
      metrics->descent = height;
      break;
    case PlaceholderAlignment::kTop:
      metrics->ascent = font_ascent;
      metrics->descent = height + font_ascent;
      break;
    case PlaceholderAlignment::kBottom:
      metrics->ascent = font_descent - height;
      metrics->descent = font_descent;
      break;
    case PlaceholderAlignment::kMiddle: {
      const float text_descent =
          font_info ? font_descent : text_size + font_ascent;
      const float middle = (-font_ascent - text_descent) / 2;
      metrics->ascent = -std::max(0.f, middle + height / 2);
      metrics->descent = std::max(0.f, -middle + height / 2);
      break;
    }
  }
  metrics->advance = span.width;
  textra_run_callbacks_t callbacks{};
  callbacks.struct_size = sizeof(callbacks);
  callbacks.version = 1;
  callbacks.measure = [](void* value, textra_run_metrics_t* result) {
    *result = *static_cast<textra_run_metrics_t*>(value);
    return TEXTRA_STATUS_OK;
  };
  callbacks.draw = [](void*, textra_canvas_t*, float, float) {
    return TEXTRA_STATUS_OK;
  };
  callbacks.destroy = [](void* value) {
    delete static_cast<textra_run_metrics_t*>(value);
  };
  textra_host::RunDelegate delegate;
  if (!CheckTTText(textra_host::CreateHandle(
          delegate, textra_run_delegate_create, &callbacks, metrics.get())))
    return;
  metrics.release();
  const auto position = CharacterCount();
  region_.reset();
  line_metrics_.clear();
  if (!CheckTTText(textra_paragraph_add_shape_run(paragraph_.get(), style,
                                                  delegate.get(), is_float)))
    return;
  placeholder_pos_.push_back(position);
  index_mapper_.AppendText(u"\ufffc");
}
void ParagraphTTText::AddTextRun(const textra_style_t* style,
                                 const std::u16string& content) {
  AddTextRun(style,
             lynx::base::U16StringToU8(content.substr(0, content.find(u'\0'))));
}
void ParagraphTTText::AddTextRun(const textra_style_t* style,
                                 const std::string& content) {
  const auto supported = content.substr(0, content.find('\0'));
  region_.reset();
  line_metrics_.clear();
  if (!CheckTTText(textra_paragraph_add_text_run(
          paragraph_.get(), style, supported.data(), supported.size())))
    return;
  index_mapper_.AppendText(lynx::base::U8StringToU16(supported));
}
uint32_t ParagraphTTText::GetTextSize() const {
  return index_mapper_.GetUTF16Size();
}
textra_write_direction_t ParagraphTTText::GetResolvedWriteDirection() const {
  textra_write_direction_t direction = TEXTRA_WRITE_DIRECTION_AUTO;
  if (paragraph_)
    textra_paragraph_get_resolved_direction(paragraph_.get(), &direction);
  return direction;
}

}  // namespace txt

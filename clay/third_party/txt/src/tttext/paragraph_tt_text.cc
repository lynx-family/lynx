// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <type_traits>

#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "base/include/string/string_utils.h"
#include "clay/third_party/txt/src/txt/placeholder_run.h"
#ifdef ENABLE_SKITY
#include "clay/third_party/txt/src/txt/font_collection_skity.h"
#include "clay/third_party/txt/src/txt/textra_skity_canvas.h"
#include "clay/third_party/txt/src/txt/textra_skity_font_source.h"
#else
#include "clay/third_party/txt/src/tttext/textra_skia_font_source.h"
#include "clay/third_party/txt/src/txt/font_collection_skia.h"
#endif

namespace txt {

#ifdef ENABLE_SKITY
namespace {

class ClaySkityCanvas final : public textra::skity_cpp::SkityCanvas {
 public:
  ClaySkityCanvas(clay::GraphicsCanvas* canvas, bool mask)
      : SkityCanvas(canvas->GetGrCanvas(), false, mask), canvas_(canvas) {}

  textra_canvas_options_t Options() {
    static const auto callbacks = [] {
      auto api = Callbacks();
      api.draw_glyphs = [](void* object, const textra_font_t* font,
                           uint32_t count, const uint16_t* glyphs,
                           textra_write_direction_t direction, float x, float y,
                           const float* px, const float* py,
                           const textra_paint_t* paint) {
        auto& self =
            *static_cast<ClaySkityCanvas*>(static_cast<SkityCanvas*>(object));
        const auto status = Callbacks().draw_glyphs(
            object, font, count, glyphs, direction, x, y, px, py, paint);
        if (count)
          self.canvas_->OnDrawDynamicTextBlob();
        return status;
      };
      return api;
    }();
    return SkityCanvas::Options(&callbacks);
  }

 private:
  clay::GraphicsCanvas* canvas_;
};

}  // namespace
#endif

#ifdef ENABLE_SKITY
std::optional<textra_font_metrics_t> ParagraphTTText::ResolveFontInfo(
    const textra_style_t* style,
    FontRunMetrics* run_metrics) const {
  return font_collection_->GetFontInfo(style, variation_font_manager_,
                                       run_metrics);
}

std::shared_ptr<textra_text_layout_t> ParagraphTTText::CreateTextLayout(
    textra_text_context_t* context) {
  const auto generation = font_collection_->GetFontCacheGeneration();
  auto fonts = font_collection_->GetIFontCollection(variation_font_manager_);
  const bool has_local_variations =
      fonts.dynamic_manager && fonts.dynamic_manager->HasVariations();
  // Do not cache shapes before system fonts arrive or across local aliases.
  if (!fonts.default_manager || has_local_variations) {
    if (!CheckTTText(textra_text_context_set_feature(
            context, TEXTRA_FEATURE_DISABLE_SHAPE_CACHE, true)))
      return {};
  }
  // A Textra font manager must be used serially. Keep one reusable layout
  // per thread and leave paragraph-local variation aliases on private layouts.
  struct LayoutCache {
    std::weak_ptr<FontCollection> collection;
    uint64_t generation = 0;
    std::shared_ptr<textra_text_layout_t> layout;
  };
  thread_local LayoutCache cache;
  const bool can_reuse = fonts.default_manager && !has_local_variations;
  if (can_reuse) {
    if (cache.generation == generation &&
        cache.collection.lock() == font_collection_) {
      return cache.layout;
    }
    // An empty variation manager has no aliases to contribute.
    fonts.dynamic_manager.reset();
  }
  // A null default slot asks Textra to initialize platform fonts synchronously.
  if (!fonts.default_manager)
    fonts.default_manager = std::make_shared<DynamicFontManager>();
  constexpr auto policy = textra::skity_cpp::SkityFamilyPolicy::kLegacy;
  textra::skity_cpp::SkityFontSource system(fonts.default_manager, policy);
  textra::skity_cpp::SkityFontSource asset(fonts.asset_manager, policy);
  textra::skity_cpp::SkityFontSource dynamic(fonts.dynamic_manager, policy);

  textra_text_layout_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.default_font_manager = system.Get();
  options.asset_font_manager = asset.Get();
  options.dynamic_font_manager = dynamic.Get();

  textra_text_layout_t* layout = nullptr;
  if (!options.default_font_manager ||
      (fonts.asset_manager && !options.asset_font_manager) ||
      (fonts.dynamic_manager && !options.dynamic_font_manager) ||
      !CheckTTText(textra_text_layout_create(&options, &layout)))
    return {};
  system.Adopt();
  asset.Adopt();
  dynamic.Adopt();
  std::shared_ptr<textra_text_layout_t> engine(layout, textra_text_layout_destroy);
  if (can_reuse && generation == font_collection_->GetFontCacheGeneration()) {
    cache = {font_collection_, generation, engine};
  }
  return engine;
}

ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const textra_paragraph_style_t* paragraph_style,
    std::shared_ptr<DynamicFontManager> variation_font_manager)
    : font_collection_(std::move(font_collection)),
      variation_font_manager_(std::move(variation_font_manager))
#else
std::optional<textra_font_metrics_t> ParagraphTTText::ResolveFontInfo(
    const textra_style_t* style,
    FontRunMetrics* run_metrics) const {
  return font_collection_->GetFontInfo(style, run_metrics);
}

std::shared_ptr<textra_text_layout_t> ParagraphTTText::CreateTextLayout(
    textra_text_context_t*) {
  auto fonts = font_collection_->CreateTTFontCollection();
  SkiaFontSource system(fonts->default_manager.get());
  SkiaFontSource asset(fonts->asset_manager.get());
  SkiaFontSource dynamic(fonts->dynamic_manager.get());
  SkiaFontSource test(fonts->test_manager.get());

  textra_text_layout_options_t options{};
  options.struct_size = sizeof(options);
  options.backend = TEXTRA_RENDERING_BACKEND_SKIA;
  options.default_font_manager = system.Get();
  options.asset_font_manager = asset.Get();
  options.dynamic_font_manager = dynamic.Get();
  options.test_font_manager = test.Get();
  options.disable_font_fallback = !fonts->enable_fallback;
  if (!options.default_font_manager ||
      (fonts->asset_manager && !options.asset_font_manager) ||
      (fonts->dynamic_manager && !options.dynamic_font_manager) ||
      (fonts->test_manager && !options.test_font_manager))
    return {};

  textra_text_layout_t* layout = nullptr;
  if (!CheckTTText(textra_text_layout_create(&options, &layout)))
    return {};
  system.Adopt();
  asset.Adopt();
  dynamic.Adopt();
  test.Adopt();
  return {layout, textra_text_layout_destroy};
}
ParagraphTTText::ParagraphTTText(
    std::shared_ptr<FontCollection> font_collection,
    const textra_paragraph_style_t* paragraph_style)
    : font_collection_(std::move(font_collection))
#endif
{
  if (paragraph_style) {
    {
      textra_paragraph_style_t* raw_paragraph_style = nullptr;
      if (!CheckTTText(textra_paragraph_style_clone(paragraph_style,
                                                    &raw_paragraph_style)))
        return;
      paragraph_style_.reset(raw_paragraph_style);
    }
  } else if (!CheckTTText([&] {
               textra_paragraph_style_t* raw_paragraph_style = nullptr;
               auto status =
                   textra_paragraph_style_create(&raw_paragraph_style);
               if (status == TEXTRA_STATUS_OK)
                 paragraph_style_.reset(raw_paragraph_style);
               return status;
             }()))
    return;
  textra_paragraph_options_t options{};
  options.struct_size = sizeof(options);
  {
    textra_paragraph_t* raw_paragraph = nullptr;
    if (!CheckTTText(textra_paragraph_create(&options, &raw_paragraph)))
      return;
    paragraph_.reset(raw_paragraph);
  }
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
  return textra_text_line_get_metrics(region_.get(), 0, &line) ==
                 TEXTRA_STATUS_OK
             ? line.baseline
             : 0;
}
double ParagraphTTText::GetIdeographicBaseline() {
  textra_text_line_metrics_t line{};
  return textra_text_line_get_metrics(region_.get(), 0, &line) ==
                 TEXTRA_STATUS_OK
             ? line.bounds.bottom
             : 0;
}
std::vector<LineMetrics>& ParagraphTTText::GetLineMetrics() {
  return line_metrics_;
}

bool ParagraphTTText::GetFontRunMetrics(FontRunMetrics& out) {
  if (!font_collection_ || !CharacterCount() || !RegionMetrics().line_count) {
    return false;
  }

  textra_style_t* raw_style = nullptr;
  if (!CheckTTText(
          textra_paragraph_query_style(paragraph_.get(), 0, &raw_style)) ||
      !raw_style) {
    return false;
  }
  std::unique_ptr<textra_style_t, decltype(&textra_style_destroy)> style(
      raw_style, textra_style_destroy);
  FontRunMetrics metrics;
  const auto info = ResolveFontInfo(style.get(), &metrics);
  if (!info) {
    return false;
  }
  metrics.ascent = info->ascent;
  metrics.descent = info->descent;
  metrics.top = info->top;
  metrics.bottom = info->bottom;
  metrics.valid = true;
  out = std::move(metrics);
  return true;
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
  textra_text_range_t line{};
  if (!count ||
      textra_text_line_get_char_range(region_.get(), 0, &line) !=
          TEXTRA_STATUS_OK ||
      line.start == line.end)
    return "empty_or_unlayouted_line";
  if (line.start != 0 || line.end != count)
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
  if (!paragraph_ || !font_collection_)
    return;
  if (std::isnan(width)) {
    FML_DCHECK(false) << "The TTText layout width must not be NaN.";
    width = 0;
  }
  const bool unbounded =
      std::isinf(width) ||
      width >= static_cast<double>(std::numeric_limits<float>::max());
  std::unique_ptr<
      textra_paragraph_style_t,
      std::integral_constant<decltype(&textra_paragraph_style_destroy),
                             &textra_paragraph_style_destroy>>
      style;
  {
    textra_paragraph_style_t* raw_style = nullptr;
    if (!CheckTTText(
            textra_paragraph_style_clone(paragraph_style_.get(), &raw_style)))
      return;
    style.reset(raw_style);
  }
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
  options.width =
      unbounded
          ? TEXTRA_LAYOUT_MAX_EXTENT
          : static_cast<float>(std::clamp(
                width, 0.0, static_cast<double>(TEXTRA_LAYOUT_MAX_EXTENT)));
  options.height = TEXTRA_LAYOUT_MAX_EXTENT;
  options.width_mode = alignment == TEXTRA_HORIZONTAL_ALIGNMENT_LEFT
                           ? TEXTRA_LAYOUT_MODE_AT_MOST
                           : TEXTRA_LAYOUT_MODE_DEFINITE;
  options.height_mode = TEXTRA_LAYOUT_MODE_AT_MOST;
  std::unique_ptr<
      textra_layout_region_t,
      std::integral_constant<decltype(&textra_layout_region_destroy),
                             &textra_layout_region_destroy>>
      region;
  std::unique_ptr<textra_text_context_t,
                  std::integral_constant<decltype(&textra_text_context_destroy),
                                         &textra_text_context_destroy>>
      context;
  {
    textra_layout_region_t* raw_region = nullptr;
    if (!CheckTTText(textra_layout_region_create(&options, &raw_region)))
      return;
    region.reset(raw_region);
  }
  {
    textra_text_context_t* raw_context = nullptr;
    if (!CheckTTText(textra_text_context_create(&raw_context)))
      return;
    context.reset(raw_context);
  }
  if (!CheckTTText(textra_text_context_set_feature(
          context.get(), TEXTRA_FEATURE_SYSTEM_FONT_ADJUST, false)))
    return;
  if (need_trim_space_ &&
      !CheckTTText(textra_text_context_set_feature(
          context.get(), TEXTRA_FEATURE_TRIM_LINE_TAIL_SPACE, false)))
    return;
  auto engine = CreateTextLayout(context.get());
  if (!engine)
    return;
  // A paragraph may be laid out again after its font managers change.
  // Keep the prior engine alive through the C API call.
  textra_layout_flow_t flow{};
  const auto status = textra_text_layout_layout(
      engine.get(), paragraph_.get(), region.get(), context.get(), &flow);
  text_layout_ = std::move(engine);
  if (!CheckTTText(status))
    return;

  FML_DCHECK(flow == TEXTRA_LAYOUT_FLOW_NORMAL ||
             flow == TEXTRA_LAYOUT_FLOW_BREAK_REGION);
  region_ = std::move(region);
  const auto count = RegionMetrics().line_count;
  line_metrics_.resize(count);
  for (uint32_t index = 0; index < count; ++index) {
    textra_text_line_metrics_t line{};
    textra_text_range_t chars{};
    textra_rect_t bounds{};
    if (textra_text_line_get_metrics(region_.get(), index, &line) !=
            TEXTRA_STATUS_OK ||
        textra_text_line_get_char_range(region_.get(), index, &chars) !=
            TEXTRA_STATUS_OK ||
        !CheckTTText(textra_text_line_get_bounds(region_.get(), index, nullptr,
                                                 false, &bounds)))
      continue;
    auto& result = line_metrics_[index];
    result.baseline = line.baseline;
    result.ascent = line.baseline - line.bounds.top;
    result.descent = line.bounds.bottom - line.baseline;
    result.width = bounds.right - bounds.left;
    result.height = line.bounds.bottom;
    result.line_number = index;
    result.start_index = index_mapper_.ToUTF16Position(chars.start);
    result.end_index = index_mapper_.ToUTF16Position(chars.end);
    result.hard_break = ContentString(chars.end, 1) == "\n";
  }
}

void ParagraphTTText::Draw(const textra_canvas_options_t& canvas) {
  if (!region_)
    return;
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas;
  std::unique_ptr<
      textra_layout_drawer_t,
      std::integral_constant<decltype(&textra_layout_drawer_destroy),
                             &textra_layout_drawer_destroy>>
      drawer;
  {
    textra_layout_drawer_t* raw_drawer = nullptr;
    if (!CheckTTText(textra_layout_drawer_create(&options, &raw_drawer)))
      return;
    drawer.reset(raw_drawer);
  }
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
  if (CheckTTText(textra_skia_canvas_callbacks_initialize(&options)))
    Draw(options);
  canvas->restore();
#endif
}

void ParagraphTTText::PaintMask(SkCanvas* canvas, double x, double y) {
#ifdef ENABLE_SKITY
  FML_DCHECK(false);
#else
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_text_range_t range{0, CharacterCount()};
  {
    textra_style_t* raw_style = nullptr;
    if (!CheckTTText(textra_style_create(&raw_style)))
      return;
    style.reset(raw_style);
  }
  if (!CheckTTText(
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
  ClaySkityCanvas context(canvas, false);
  Draw(context.Options());
  canvas->Restore();
}
void ParagraphTTText::PaintMask(clay::GraphicsCanvas* canvas,
                                double x,
                                double y) {
  if (!canvas)
    return;
  canvas->Save();
  canvas->Translate(x, y);
  ClaySkityCanvas context(canvas, true);
  Draw(context.Options());
  canvas->Restore();
}
#endif

std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForRange(
    size_t start,
    size_t end,
    Paragraph::RectHeightStyle rect_height_style,
    Paragraph::RectWidthStyle rect_width_style) {
  // TextLayout's ink bounds apply to both axes and preserve the expected
  // edges only for LTR paragraphs. Keep other requests on logical bounds.
#ifdef CLAY_TTTEXT_HAS_TIGHT_RANGE_BOUNDS
  constexpr bool has_tight_range_bounds = true;
#else
  constexpr bool has_tight_range_bounds = false;
#endif
  const bool is_ltr = GetResolvedWriteDirection() == TEXTRA_WRITE_DIRECTION_LTR;
  const bool tight = has_tight_range_bounds && is_ltr &&
                     rect_height_style == RectHeightStyle::kTight &&
                     rect_width_style == RectWidthStyle::kTight;
  RangeBounds bounds = RangeBounds::kLayout;
  if (tight) {
    bounds = RangeBounds::kTight;
  } else if (rect_height_style == RectHeightStyle::kMax) {
    bounds = RangeBounds::kFullLineHeight;
  }
  return GetRangeRects(start, end, bounds,
                       is_ltr && rect_width_style == RectWidthStyle::kMax);
}

std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForLayoutRange(
    size_t start,
    size_t end) {
  return GetRangeRects(start, end, RangeBounds::kLayout, false);
}

std::vector<Paragraph::TextBox> ParagraphTTText::GetRangeRects(
    size_t start,
    size_t end,
    RangeBounds bounds,
    bool extend_width) {
  if (!region_ || start >= end) {
    return {};
  }
  std::vector<TextBox> result;
  start = index_mapper_.ToTTTextPosition(start);
  end = index_mapper_.ToTTTextRangeEnd(end);
  if (start >= end) {
    return {};
  }
  const bool tight = bounds == RangeBounds::kTight;
  const auto count = RegionMetrics().line_count;
  for (uint32_t index = 0; index < count; ++index) {
    textra_text_range_t line{};
    if (textra_text_line_get_char_range(region_.get(), index, &line) !=
            TEXTRA_STATUS_OK ||
        line.start >= end)
      break;
    if (line.end <= start)
      continue;
    textra_text_range_t range{
        static_cast<uint32_t>(std::max<size_t>(start, line.start)),
        static_cast<uint32_t>(std::min<size_t>(end, line.end))};
    textra_rect_t rect{};
    // The C API normalizes both normal and tight bounds to region LTRB.
    if (CheckTTText(textra_text_line_get_bounds(region_.get(), index, &range,
                                                tight, &rect))) {
      if (bounds == RangeBounds::kFullLineHeight) {
        textra_text_line_metrics_t metrics{};
        if (textra_text_line_get_metrics(region_.get(), index, &metrics) ==
            TEXTRA_STATUS_OK) {
          rect.top = metrics.bounds.top;
          rect.bottom = metrics.bounds.bottom;
        }
      }
      result.emplace_back(
          skity::Rect::MakeLTRB(rect.left, rect.top, rect.right, rect.bottom),
          TextDirection::ltr);
    }
  }
  if (extend_width && result.size() > 1) {
    float max_line_right = std::numeric_limits<float>::lowest();
    for (uint32_t index = 0; index < count; ++index) {
      textra_rect_t line{};
      if (textra_text_line_get_bounds(region_.get(), index, nullptr, false,
                                      &line) == TEXTRA_STATUS_OK) {
        max_line_right = std::max(max_line_right, line.right);
      }
    }
    // The last selected line ends at the actual selection endpoint.
    for (size_t k = 0; k + 1 < result.size(); ++k) {
      auto& rect = result[k].rect;
      rect = skity::Rect::MakeLTRB(rect.Left(), rect.Top(),
                                   std::max(rect.Right(), max_line_right),
                                   rect.Bottom());
    }
  }
  return result;
}
std::vector<Paragraph::TextBox> ParagraphTTText::GetRectsForPlaceholders() {
  std::vector<TextBox> result;
  if (placeholder_pos_.empty())
    return result;
  for (uint32_t index = 0; index < RegionMetrics().line_count; ++index) {
    textra_text_range_t line{};
    if (textra_text_line_get_char_range(region_.get(), index, &line) !=
        TEXTRA_STATUS_OK)
      continue;
    // Placeholder positions are recorded in logical character order.
    auto pos = std::lower_bound(placeholder_pos_.begin(),
                                placeholder_pos_.end(), line.start);
    for (; pos != placeholder_pos_.end() && *pos < line.end; ++pos) {
      const auto position = *pos;
      const auto placeholder = pos - placeholder_pos_.begin();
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
    textra_text_range_t line{};
    textra_rect_t rect{};
    if (textra_text_line_get_char_range(region_.get(), index, &line) !=
            TEXTRA_STATUS_OK ||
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
      if (result > line.start && ContentString(result - 1, 1) == "\n")
        --result;
      break;
    }
    result = line.end;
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

#ifdef ENABLE_SKITY
void ParagraphTTText::UpdateForegroundPaint(size_t start,
                                            size_t end,
                                            const skity::Paint& paint) {
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_text_range_t range{
      static_cast<uint32_t>(index_mapper_.ToTTTextPosition(start)),
      static_cast<uint32_t>(index_mapper_.ToTTTextRangeEnd(end))};
  {
    textra_style_t* raw_style = nullptr;
    if (!CheckTTText(textra_style_create(&raw_style)))
      return;
    style.reset(raw_style);
  }
  HostPaint host;
  if (!CreateForegroundPaint(paint, host) ||
      !CheckTTText(textra_style_set_foreground_paint(style.get(), host.get())))
    return;
  CheckTTText(
      textra_paragraph_apply_style(paragraph_.get(), style.get(), &range));
}
#endif

bool ParagraphTTText::CreateForegroundPaint(const ForegroundPaint& paint,
                                            HostPaint& owner,
                                            ForegroundPaint** native) {
  auto object = std::make_unique<ForegroundPaint>(paint);
  textra_host_paint_options_t options{};
  options.struct_size = sizeof(options);
  options.paint = object.get();
  options.destroy = [](void*, void* value) {
    delete static_cast<ForegroundPaint*>(value);
  };
  textra_host_paint_t* raw = nullptr;
  if (!CheckTTText(textra_host_paint_create(&options, &raw)))
    return false;
  owner.reset(raw);
  auto* owned_object = object.release();
  if (native)
    *native = owned_object;
  return true;
}

void ParagraphTTText::UpdateForegroundPaint(size_t text_size,
                                            const ForegroundPaint& paint) {
  if (!foreground_paint_) {
    if (!CreateForegroundPaint(paint, foreground_paint_, &foreground_object_))
      return;
  } else {
    // Keep the host object stable while updating an already laid out paragraph.
    *foreground_object_ = paint;
  }
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_text_range_t range{
      0, static_cast<uint32_t>(index_mapper_.ToTTTextRangeEnd(text_size))};
  {
    textra_style_t* raw_style = nullptr;
    if (!CheckTTText(textra_style_create(&raw_style)))
      return;
    style.reset(raw_style);
  }
  if (!CheckTTText(textra_style_set_foreground_paint(style.get(),
                                                     foreground_paint_.get())))
    return;
  CheckTTText(
      textra_paragraph_apply_style(paragraph_.get(), style.get(), &range));
}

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
  std::optional<textra_font_metrics_t> font_info;
  if (font_collection_ && (span.alignment == PlaceholderAlignment::kTop ||
                           span.alignment == PlaceholderAlignment::kBottom ||
                           span.alignment == PlaceholderAlignment::kMiddle)) {
    font_info = ResolveFontInfo(style);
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
  callbacks.version = TEXTRA_ABI_VERSION;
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
  std::unique_ptr<textra_run_delegate_t,
                  std::integral_constant<decltype(&textra_run_delegate_destroy),
                                         &textra_run_delegate_destroy>>
      delegate;
  {
    textra_run_delegate_t* raw_delegate = nullptr;
    if (!CheckTTText(textra_run_delegate_create(&callbacks, metrics.get(),
                                                &raw_delegate)))
      return;
    delegate.reset(raw_delegate);
  }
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
  const std::u16string_view supported(content.c_str());
  // Keep one scalar per unpaired surrogate so editing offsets stay in UTF-16.
  std::u32string scalars;
  scalars.reserve(supported.size());
  for (size_t i = 0; i < supported.size(); ++i) {
    char32_t ch = supported[i];
    if (ch >= 0xD800 && ch <= 0xDFFF) {
      if (ch <= 0xDBFF && i + 1 < supported.size() &&
          supported[i + 1] >= 0xDC00 && supported[i + 1] <= 0xDFFF) {
        ch = 0x10000 + ((ch - 0xD800) << 10) + (supported[++i] - 0xDC00);
      } else {
        ch = U'\uFFFD';
      }
    }
    scalars.push_back(ch);
  }
  if (AppendUtf8Run(style, lynx::base::U32StringToU8(scalars)))
    index_mapper_.AppendText(supported);
}
void ParagraphTTText::AddTextRun(const textra_style_t* style,
                                 const std::string& content) {
  const std::string_view supported(content.c_str());
  if (AppendUtf8Run(style, supported))
    index_mapper_.AppendText(lynx::base::U8StringToU16(supported));
}
bool ParagraphTTText::AppendUtf8Run(const textra_style_t* style,
                                    std::string_view text) {
  region_.reset();
  line_metrics_.clear();
  return CheckTTText(textra_paragraph_add_text_run(paragraph_.get(), style,
                                                   text.data(), text.size()));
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

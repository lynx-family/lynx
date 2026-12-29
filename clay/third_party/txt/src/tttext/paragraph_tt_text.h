// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_

#include <type_traits>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "clay/gfx/graphics_canvas.h"
#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#include "clay/third_party/txt/src/tttext/tttext_index_mapper.h"
#include "clay/third_party/txt/src/txt/paragraph.h"

namespace clay {
class TextParagraphBuilderTTTextTest_BaselineShiftPropagatesToTTTextStyle_Test;
class ReprocessIdempotencyTest_RealLayoutParagraphResolvesMiddleChildOracle_Test;
class ReprocessIdempotencyTest_RealLayoutParagraphResolvesSubSuperChildOracle_Test;
class ReprocessIdempotencyTest_RepeatedAndResizedLayoutKeepsResolvedShift_Test;
class ReprocessIdempotencyTest_FallbackClearsStaleResolvedShift_Test;
class ReprocessIdempotencyTest_RtlGlyphAlignmentKeepsNative_Test;
}  // namespace clay

namespace txt {
class FontCollection;
class PlaceholderRun;
#ifdef ENABLE_SKITY
class DynamicFontManager;
#endif

// Implementation of Paragraph based on Skia's text layout module.
class ParagraphTTText : public Paragraph {
 public:
#ifdef ENABLE_SKITY
  ParagraphTTText(std::shared_ptr<FontCollection> font_collection,
                  const textra_paragraph_style_t* paragraph_style,
                  std::shared_ptr<DynamicFontManager> variation_font_manager);
#else
  ParagraphTTText(std::shared_ptr<FontCollection> font_collection,
                  const textra_paragraph_style_t* paragraph_style);
#endif

  ~ParagraphTTText() override = default;

  double GetMaxWidth() override;

  double GetHeight() override;

  double GetLongestLine() override;

  double GetMinIntrinsicWidth() override;

  double GetMaxIntrinsicWidth() override;

  double GetAlphabeticBaseline() override;

  double GetIdeographicBaseline() override;

  std::vector<LineMetrics>& GetLineMetrics() override;

  bool GetFontRunMetrics(FontRunMetrics& metrics) override;

  bool SupportsTightRangeBounds() const override;

  std::optional<TextBox> TryGetTightGlyphBounds(size_t index) const override;

  bool DidExceedMaxLines() override;

  void Layout(double width) override;

  // Returns nullptr when the current line geometry fits width, otherwise a
  // static diagnostic reason. This is NOT permission to reuse the paragraph:
  // the caller must separately validate content construction, letter spacing
  // and text direction. Keep the complete reuse policy in TextRender.
  const char* GetSingleLineGeometryRejectionReason(double width) const;

  void Paint(SkCanvas* canvas, double x, double y) override;
  void PaintMask(SkCanvas* canvas, double x, double y);

#ifdef ENABLE_SKITY
  void Paint(clay::GraphicsCanvas* canvas, double x, double y);
  void PaintMask(clay::GraphicsCanvas* canvas, double x, double y);
#endif

  std::vector<TextBox> GetRectsForRange(
      size_t start,
      size_t end,
      RectHeightStyle rect_height_style,
      RectWidthStyle rect_width_style) override;

  std::vector<TextBox> GetRectsForLayoutRange(size_t start,
                                              size_t end) override {
    return GetRectsForRange(start, end, RectHeightStyle::kMax,
                            RectWidthStyle::kMax);
  }

  std::vector<TextBox> GetRectsForPlaceholders() override;

  PositionWithAffinity GetGlyphPositionAtCoordinate(double dx,
                                                    double dy) override;

  Range<size_t> GetWordBoundary(size_t offset) override;

  Range<size_t> GetGraphemeBoundary(size_t offset) const;

#ifdef ENABLE_SKITY
  void UpdateForegroundPaint(size_t text_size, const skity::Paint& paint);
  void UpdateForegroundPaint(size_t start,
                             size_t end,
                             const skity::Paint& paint);
#else
  void UpdateForegroundPaint(size_t text_size, const SkPaint& paint);
#endif

  void SetNeedTrimSpace(bool need_trim_space) {
    need_trim_space_ = need_trim_space;
  }
  void AddPlaceholder(const textra_style_t* style,
                      PlaceholderRun& span,
                      bool is_float);
  void AddTextRun(const textra_style_t* style, const std::u16string& content);
  void AddTextRun(const textra_style_t* style, const std::string& content);
  uint32_t GetTextSize() const;
  textra_write_direction_t GetResolvedWriteDirection() const;

 private:
  friend class clay::
      TextParagraphBuilderTTTextTest_BaselineShiftPropagatesToTTTextStyle_Test;
  friend class ParagraphTTTextTest_KeepsIndexesInSyncForEmbeddedNull_Test;
  friend class
      ParagraphTTTextTest_DefaultPlaceholderUsesAlphabeticBaseline_Test;
  friend class
      ParagraphTTTextTest_NormalAndTightRectsShareParagraphCoordinates_Test;
  friend class clay::
      ReprocessIdempotencyTest_RealLayoutParagraphResolvesMiddleChildOracle_Test;
  friend class clay::
      ReprocessIdempotencyTest_RealLayoutParagraphResolvesSubSuperChildOracle_Test;
  friend class clay::
      ReprocessIdempotencyTest_RepeatedAndResizedLayoutKeepsResolvedShift_Test;
  friend class clay::
      ReprocessIdempotencyTest_FallbackClearsStaleResolvedShift_Test;
  friend class clay::
      ReprocessIdempotencyTest_RtlGlyphAlignmentKeepsNative_Test;

  bool AppendUtf8Run(const textra_style_t* style, std::string_view text);
  std::optional<textra_font_metrics_t> ResolveFontInfo(
      const textra_style_t* style,
      FontRunMetrics* run_metrics = nullptr) const;

  std::shared_ptr<FontCollection> font_collection_;
#ifdef ENABLE_SKITY
  std::shared_ptr<DynamicFontManager> variation_font_manager_;
#endif
  std::shared_ptr<textra_text_layout_t> text_layout_;
  std::unique_ptr<
      textra_paragraph_style_t,
      std::integral_constant<decltype(&textra_paragraph_style_destroy),
                             &textra_paragraph_style_destroy>>
      paragraph_style_;
  std::unique_ptr<textra_paragraph_t,
                  std::integral_constant<decltype(&textra_paragraph_destroy),
                                         &textra_paragraph_destroy>>
      paragraph_;
  std::unique_ptr<
      textra_layout_region_t,
      std::integral_constant<decltype(&textra_layout_region_destroy),
                             &textra_layout_region_destroy>>
      region_;
  std::vector<LineMetrics> line_metrics_;
  std::vector<size_t> placeholder_pos_;
  TTTextIndexMapper index_mapper_;
  bool need_trim_space_ = false;
#ifdef ENABLE_SKITY
  using ForegroundPaint = skity::Paint;
#else
  using ForegroundPaint = SkPaint;
#endif
  using HostPaint = std::unique_ptr<
      textra_host_paint_t,
      std::integral_constant<decltype(&textra_host_paint_destroy),
                             &textra_host_paint_destroy>>;
  static bool CreateForegroundPaint(const ForegroundPaint& paint,
                                    HostPaint& owner,
                                    ForegroundPaint** native = nullptr);
  HostPaint foreground_paint_;
  ForegroundPaint* foreground_object_ = nullptr;
  textra_layout_region_metrics_t RegionMetrics() const;
  uint32_t CharacterCount() const;
  std::shared_ptr<textra_text_layout_t> CreateTextLayout(
      textra_text_context_t* context);
  std::string ContentString(uint32_t start, uint32_t length) const;
  void Draw(const textra_canvas_options_t& canvas);
};
}  // namespace txt
#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_

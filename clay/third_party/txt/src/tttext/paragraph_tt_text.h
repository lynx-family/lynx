// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_

#include <memory>
#include <string>
#include <vector>

#include <textra/paragraph_style.h>
#include "clay/gfx/graphics_canvas.h"
#ifdef ENABLE_SKITY
#include "clay/third_party/txt/src/tttext/tttext_headers.h"
#else
#include "third_party/textlayout/textra/public/textra/platform/skia/skia_painter.h"
#endif
#include "clay/third_party/txt/src/tttext/tttext_index_mapper.h"
#include "clay/third_party/txt/src/txt/paragraph.h"

namespace clay {
class TextParagraphBuilderTTTextTest_BaselineShiftPropagatesToTTTextStyle_Test;
}

namespace ttoffice {
namespace tttext {
class ITypefaceHelper;
class Paragraph;
class Style;
class LayoutRegion;
}  // namespace tttext
}  // namespace ttoffice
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
                  const tttext::ParagraphStyle& paragraph_style,
                  std::shared_ptr<DynamicFontManager> variation_font_manager);
#else
  ParagraphTTText(std::shared_ptr<FontCollection> font_collection,
                  const tttext::ParagraphStyle& paragraph_style);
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
  void AddPlaceholder(tttext::Style& style,
                      PlaceholderRun& span,
                      bool is_float);
  void AddTextRun(tttext::Style& style, const std::u16string& content);
  void AddTextRun(tttext::Style& style, const std::string& content);
  uint32_t GetTextSize() const;
  tttext::WriteDirection GetResolvedWriteDirection() const;

 private:
  friend class clay::
      TextParagraphBuilderTTTextTest_BaselineShiftPropagatesToTTTextStyle_Test;
  friend class ParagraphTTTextTest_KeepsIndexesInSyncForEmbeddedNull_Test;
  friend class
      ParagraphTTTextTest_DefaultPlaceholderUsesAlphabeticBaseline_Test;
  friend class
      ParagraphTTTextTest_NormalAndTightRectsShareParagraphCoordinates_Test;

  std::shared_ptr<tttext::ITypefaceHelper> FindTypeface(
      const tttext::Style& style) const;
  static void PopulateBackendFontRunMetrics(tttext::ITypefaceHelper& typeface,
                                            float text_size,
                                            FontRunMetrics& metrics);

  std::shared_ptr<FontCollection> font_collection_;
#ifdef ENABLE_SKITY
  std::shared_ptr<DynamicFontManager> variation_font_manager_;
#endif
  std::unique_ptr<tttext::Paragraph> paragraph_;
  std::unique_ptr<tttext::LayoutRegion> region_;
  std::vector<LineMetrics> line_metrics_;
  std::vector<size_t> placeholder_pos_;
  TTTextIndexMapper index_mapper_;
  bool need_trim_space_ = false;
#ifdef ENABLE_SKITY
  tttext::SkityPainter tt_painter_;
  std::vector<std::unique_ptr<tttext::SkityPainter>> tt_painters_;
#else
  tttext::SkiaPainter tt_painter_;
#endif
};
}  // namespace txt
#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_TT_TEXT_H_

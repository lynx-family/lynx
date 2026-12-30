// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_BUILDER_TT_TEXT_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_BUILDER_TT_TEXT_H_

#include <type_traits>

#include <forward_list>
#include <memory>
#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"
#ifdef ENABLE_SKITY
#include "clay/third_party/txt/src/txt/font_collection_skity.h"
#else
#include "txt/font_collection_skia.h"
#endif
#include "clay/third_party/txt/src/txt/paragraph_builder.h"

namespace txt {
class ParagraphBuilderTTText : public ParagraphBuilder {
 public:
  ParagraphBuilderTTText(
      const ParagraphStyle& style,
      const std::shared_ptr<FontCollection>& font_collection);

  ~ParagraphBuilderTTText() override;

  bool UsesTTText() const override { return true; }

  void PushStyle(const TextStyle& style) override;
  void Pop() override;
  const TextStyle& PeekStyle() override;
  void AddText(const std::u16string& text) override;
  void AddPlaceholder(PlaceholderRun& span) override;
  std::unique_ptr<Paragraph> Build() override;

  void AddText(const char* text, size_t len);

 private:
  textra_line_style_t ToTTLineType(TextDecorationStyle decoration_style);
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
  ToTTStyle(const TextStyle& text_style);
  void ToTTParaStyle(const ParagraphStyle& para_style);
  void CreateParagraph();

 private:
  std::shared_ptr<FontCollection> font_collection_;
#ifdef ENABLE_SKITY
  // Variable typeface aliases must not outlive the paragraph whose styles
  // reference them.
  std::shared_ptr<DynamicFontManager> variation_font_manager_ =
      std::make_shared<DynamicFontManager>();
#endif
  struct StyleEntry {
    StyleEntry(const TextStyle& source, ParagraphBuilderTTText& builder)
        : text(source), run(builder.ToTTStyle(text)) {}
    TextStyle text;
    std::unique_ptr<textra_style_t,
                    std::integral_constant<decltype(&textra_style_destroy),
                                           &textra_style_destroy>>
        run;
  };
  std::forward_list<StyleEntry> styles_;
  std::unique_ptr<ParagraphTTText> paragraph_;
  std::unique_ptr<
      textra_paragraph_style_t,
      std::integral_constant<decltype(&textra_paragraph_style_destroy),
                             &textra_paragraph_style_destroy>>
      paragraph_style_;
};
}  // namespace txt
#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_PARAGRAPH_BUILDER_TT_TEXT_H_

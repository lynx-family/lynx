// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <type_traits>

#include "clay/third_party/txt/src/tttext/paragraph_builder_tt_text.h"
#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"
#include "clay/third_party/txt/src/tttext/tttext_index_mapper.h"

#if defined(ENABLE_SKITY)
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#endif

#if defined(ENABLE_SKITY)
#include <skity/text/font.hpp>
#include "clay/fml/paths.h"
#include "clay/testing/testing.h"
#include "clay/third_party/txt/src/txt/asset_font_manager_skity.h"
#include "clay/third_party/txt/src/txt/typeface_font_asset_provider_skity.h"
#endif
#include "clay/third_party/txt/src/txt/placeholder_run.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace txt {

namespace {

auto MakeTestParagraphStyle() {
  using ParagraphStyle = std::unique_ptr<
      textra_paragraph_style_t,
      std::integral_constant<decltype(&textra_paragraph_style_destroy),
                             &textra_paragraph_style_destroy>>;
  textra_paragraph_style_t* style = nullptr;
  if (textra_paragraph_style_create(&style) != TEXTRA_STATUS_OK)
    return ParagraphStyle{};
  return ParagraphStyle(style);
}

}  // namespace

TEST(ParagraphTTTextTest, GraphemeBoundariesUseUTF16Positions) {
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
#if defined(ENABLE_SKITY)
  ParagraphTTText paragraph(nullptr, paragraph_style.get(), nullptr);
#else
  ParagraphTTText paragraph(nullptr, paragraph_style.get());
#endif
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  paragraph.AddTextRun(style.get(),
                       u"A\U0001F44D\U0001F3FB"
                       u"e\u0301B");

  EXPECT_EQ(paragraph.GetTextSize(), 8u);
  for (size_t offset : {1u, 2u, 3u, 4u}) {
    const auto boundary = paragraph.GetGraphemeBoundary(offset);
    EXPECT_EQ(boundary.start, 1u);
    EXPECT_EQ(boundary.end, 5u);
  }
  for (size_t offset : {5u, 6u}) {
    const auto boundary = paragraph.GetGraphemeBoundary(offset);
    EXPECT_EQ(boundary.start, 5u);
    EXPECT_EQ(boundary.end, 7u);
  }
}

#if defined(ENABLE_SKITY)
namespace {

constexpr char kFixtureFontFamily[] = "FixtureRoboto";

std::shared_ptr<FontCollection> CreateFixtureFontCollection(
    const char* file_name = "Roboto-Bold.ttf",
    const char* family = kFixtureFontFamily) {
  const std::string font_path =
      fml::paths::JoinPaths({clay::testing::GetFixturesPath(), file_name});
  auto font_provider = std::make_unique<TypefaceFontAssetProvider>();
  auto typeface = skity::Typeface::MakeFromFile(font_path.c_str());
  if (typeface == nullptr) {
    return nullptr;
  }
  font_provider->RegisterTypeface(std::move(typeface), family);
  auto font_manager =
      std::make_shared<AssetFontManager>(std::move(font_provider));
  auto font_collection = std::make_shared<FontCollection>();
  font_collection->SetDefaultFontManager(std::move(font_manager));
  return font_collection;
}

std::optional<textra_font_metrics_t> GetFixtureFontInfo(
    const std::shared_ptr<FontCollection>& font_collection,
    const textra_style_t* style) {
  return font_collection->GetFontInfo(style, nullptr);
}

std::unique_ptr<textra_style_t,
                std::integral_constant<decltype(&textra_style_destroy),
                                       &textra_style_destroy>>
MakeFixtureStyle(
    float text_size,
    std::initializer_list<std::string_view> families = {kFixtureFontFamily},
    textra_font_style_t font_style = {700, 5, TEXTRA_FONT_SLANT_UPRIGHT}) {
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  EXPECT_EQ(
      [&] {
        textra_style_t* raw_style = nullptr;
        auto status = textra_style_create(&raw_style);
        if (status == TEXTRA_STATUS_OK)
          style.reset(raw_style);
        return status;
      }(),
      TEXTRA_STATUS_OK);
  std::unique_ptr<
      textra_font_descriptor_t,
      std::integral_constant<decltype(&textra_font_descriptor_destroy),
                             &textra_font_descriptor_destroy>>
      descriptor;
  EXPECT_EQ(
      [&] {
        textra_font_descriptor_t* raw_descriptor = nullptr;
        auto status = textra_font_descriptor_create(&raw_descriptor);
        if (status == TEXTRA_STATUS_OK)
          descriptor.reset(raw_descriptor);
        return status;
      }(),
      TEXTRA_STATUS_OK);
  for (auto family : families) {
    EXPECT_EQ(textra_font_descriptor_add_family(descriptor.get(), family.data(),
                                                family.size(), true),
              TEXTRA_STATUS_OK);
  }
  EXPECT_EQ(
      textra_font_descriptor_set_font_style(descriptor.get(), &font_style),
      TEXTRA_STATUS_OK);
  EXPECT_EQ(textra_style_set_font_descriptor(style.get(), descriptor.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(textra_style_set_text_size(style.get(), text_size),
            TEXTRA_STATUS_OK);
  return style;
}

}  // namespace
#endif

TEST(ParagraphTTTextTest, ConvertsBetweenTTTextAndUTF16Positions) {
  TTTextIndexMapper mapper;
  mapper.AppendText(std::u16string(u"A\U0001F600"));
  mapper.AppendText(std::u16string(u"B\U0001F601C"));

  EXPECT_EQ(mapper.GetUTF16Size(), 7u);

  EXPECT_EQ(mapper.ToTTTextPosition(0), 0u);
  EXPECT_EQ(mapper.ToTTTextPosition(1), 1u);
  EXPECT_EQ(mapper.ToTTTextPosition(2), 1u);
  EXPECT_EQ(mapper.ToTTTextPosition(3), 2u);
  EXPECT_EQ(mapper.ToTTTextPosition(4), 3u);
  EXPECT_EQ(mapper.ToTTTextPosition(5), 3u);
  EXPECT_EQ(mapper.ToTTTextPosition(6), 4u);
  EXPECT_EQ(mapper.ToTTTextPosition(7), 5u);
  EXPECT_EQ(mapper.ToTTTextPosition(99), 5u);

  EXPECT_EQ(mapper.ToTTTextRangeEnd(0), 0u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(1), 1u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(2), 2u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(3), 2u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(4), 3u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(5), 4u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(6), 4u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(7), 5u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(99), 5u);

  EXPECT_EQ(mapper.ToUTF16Position(0), 0u);
  EXPECT_EQ(mapper.ToUTF16Position(1), 1u);
  EXPECT_EQ(mapper.ToUTF16Position(2), 3u);
  EXPECT_EQ(mapper.ToUTF16Position(3), 4u);
  EXPECT_EQ(mapper.ToUTF16Position(4), 6u);
  EXPECT_EQ(mapper.ToUTF16Position(5), 7u);
  EXPECT_EQ(mapper.ToUTF16Position(99), 7u);
}

TEST(ParagraphTTTextTest, HandlesEmptyText) {
  TTTextIndexMapper mapper;

  EXPECT_EQ(mapper.GetUTF16Size(), 0u);
  EXPECT_EQ(mapper.ToTTTextPosition(1), 0u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(1), 0u);
  EXPECT_EQ(mapper.ToUTF16Position(1), 0u);
}

TEST(ParagraphTTTextTest, AppendsOnlyTheRequestedUTF16Slice) {
  TTTextIndexMapper mapper;
  const std::u16string_view source = u"x\U0001F600\U0001F601y";
  mapper.AppendText(u"A");
  mapper.AppendText(source.substr(1, 4));
  mapper.AppendText(source.substr(5, 0));
  mapper.AppendText(u"B");

  ASSERT_EQ(mapper.GetUTF16Size(), 6u);
  // Offset 4 bisects the second emoji: a start rounds down, an end rounds up.
  EXPECT_EQ(mapper.ToTTTextPosition(4), 2u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(4), 3u);
  EXPECT_EQ(mapper.ToUTF16Position(3), 5u);
  EXPECT_EQ(mapper.ToTTTextPosition(6), 4u);
}

TEST(ParagraphTTTextTest, KeepsIndexesInSyncForEmbeddedNull) {
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
#if defined(ENABLE_SKITY)
  ParagraphTTText paragraph(nullptr, paragraph_style.get(), nullptr);
#else
  ParagraphTTText paragraph(nullptr, paragraph_style.get());
#endif
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);

  paragraph.AddTextRun(style.get(), std::u16string(u"A\0B", 3));
  paragraph.AddTextRun(style.get(), std::string("A\0B", 3));

  EXPECT_EQ(paragraph.GetTextSize(), 2u);
  uint32_t count = 0;
  ASSERT_EQ(textra_paragraph_get_char_count(paragraph.paragraph_.get(), &count),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(count, 2u);
  char text[3]{};
  textra_text_range_t range{0, count};
  uint32_t size = 0;
  ASSERT_EQ(textra_paragraph_copy_text(paragraph.paragraph_.get(), &range, text,
                                       sizeof(text), &size),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(std::string(text, size), "AA");
}

#if defined(ENABLE_SKITY)
TEST(ParagraphTTTextTest, UnpairedSurrogatesPreserveCaretOffsets) {
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(nullptr, paragraph_style.get(), nullptr);
  const std::u16string text = {u'A', 0xD800, u'B', 0xDC00, u'C', 0xD800};
  paragraph.AddTextRun(nullptr, text);
  ASSERT_EQ(paragraph.GetTextSize(), text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const auto boundary = paragraph.GetGraphemeBoundary(i);
    EXPECT_EQ(boundary.start, i);
    EXPECT_EQ(boundary.end, i + 1);
  }
}

TEST(ParagraphTTTextTest, PoppingNestedStylesRestoresRunWidths) {
  auto fonts = CreateFixtureFontCollection();
  ASSERT_NE(fonts, nullptr);
  ParagraphStyle style;
  style.font_family = kFixtureFontFamily;
  style.font_size = 16;
  ParagraphBuilderTTText builder(style, fonts);
  auto nested = style.GetTextStyle();
  builder.AddText(u"M");
  nested.font_size = 32;
  builder.PushStyle(nested);
  builder.AddText(u"M");
  nested.font_size = 64;
  builder.PushStyle(nested);
  builder.AddText(u"M");
  builder.Pop();
  builder.AddText(u"M");
  builder.Pop();
  builder.AddText(u"M");

  auto paragraph = builder.Build();
  paragraph->Layout(1024);
  std::vector<float> widths;
  for (size_t i = 0; i < 5; ++i) {
    const auto boxes = paragraph->GetRectsForLayoutRange(i, i + 1);
    ASSERT_EQ(boxes.size(), 1u);
    widths.push_back(boxes.front().rect.Width());
  }
  EXPECT_GT(widths[1], widths[0]);
  EXPECT_GT(widths[2], widths[1]);
  EXPECT_FLOAT_EQ(widths[3], widths[1]);
  EXPECT_FLOAT_EQ(widths[4], widths[0]);
}

TEST(ParagraphTTTextTest, PlaceholderIdsSurviveEmptyLinesAndRelayout) {
  auto fonts = CreateFixtureFontCollection();
  ASSERT_NE(fonts, nullptr);
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(fonts, paragraph_style.get(), nullptr);
  auto style = MakeFixtureStyle(20.f);
  PlaceholderRun first(12.f, 10.f, PlaceholderAlignment::kBaseline,
                       TextBaseline::kAlphabetic, 8.f);
  PlaceholderRun second(23.f, 10.f, PlaceholderAlignment::kBaseline,
                        TextBaseline::kAlphabetic, 8.f);
  paragraph.AddTextRun(style.get(), u"\U0001F600");
  paragraph.AddPlaceholder(style.get(), first, false);
  paragraph.AddTextRun(style.get(), u"\n\n");
  paragraph.AddPlaceholder(style.get(), second, false);
  for (float width : {256.f, 26.f}) {
    SCOPED_TRACE(width);
    paragraph.Layout(width);
    const auto boxes = paragraph.GetRectsForPlaceholders();
    ASSERT_EQ(boxes.size(), 2u);
    EXPECT_EQ(boxes[0].placeholder_id, 0u);
    EXPECT_EQ(boxes[1].placeholder_id, 1u);
    EXPECT_FLOAT_EQ(boxes[0].rect.Width(), first.width);
    EXPECT_FLOAT_EQ(boxes[1].rect.Width(), second.width);
    EXPECT_GT(boxes[1].rect.Top(), boxes[0].rect.Bottom());
  }
}

TEST(ParagraphTTTextTest, MiddleUsesResolvedFontMetrics) {
  constexpr float kFontSize = 40.f;
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  std::unique_ptr<
      textra_font_descriptor_t,
      std::integral_constant<decltype(&textra_font_descriptor_destroy),
                             &textra_font_descriptor_destroy>>
      font_descriptor;
  ASSERT_EQ(
      [&] {
        textra_font_descriptor_t* raw_font_descriptor = nullptr;
        auto status = textra_font_descriptor_create(&raw_font_descriptor);
        if (status == TEXTRA_STATUS_OK)
          font_descriptor.reset(raw_font_descriptor);
        return status;
      }(),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_font_descriptor_add_family(
                font_descriptor.get(), kFixtureFontFamily,
                sizeof(kFixtureFontFamily) - 1, true),
            TEXTRA_STATUS_OK);
  textra_font_style_t font_style{700, 5, TEXTRA_FONT_SLANT_UPRIGHT};
  ASSERT_EQ(
      textra_font_descriptor_set_font_style(font_descriptor.get(), &font_style),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(
      textra_style_set_font_descriptor(style.get(), font_descriptor.get()),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_style_set_text_size(style.get(), kFontSize),
            TEXTRA_STATUS_OK);
  const auto font_info = GetFixtureFontInfo(font_collection, style.get());
  ASSERT_TRUE(font_info.has_value());
  const float expected_center_from_baseline =
      (font_info->ascent + font_info->descent) / 2.f;
  const float heuristic_center_from_baseline =
      (kFontSize * 0.25f - kFontSize * 0.75f) / 2.f;
  EXPECT_GT(
      std::abs(expected_center_from_baseline - heuristic_center_from_baseline),
      0.5f);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  PlaceholderRun placeholder(20.f, 40.f, PlaceholderAlignment::kMiddle,
                             TextBaseline::kAlphabetic, 0.f);
  paragraph.AddPlaceholder(style.get(), placeholder, false);
  paragraph.Layout(100.f);

  const auto boxes = paragraph.GetRectsForPlaceholders();
  ASSERT_EQ(boxes.size(), 1u);
  const auto& rect = boxes.front().rect;
  const float actual_center_from_baseline =
      (rect.Top() + rect.Bottom()) / 2.f - paragraph.GetAlphabeticBaseline();
  EXPECT_NEAR(actual_center_from_baseline, expected_center_from_baseline,
              0.01f);
}

TEST(ParagraphTTTextTest, BridgeReportsRealFontMetricsAndIdentity) {
  constexpr float kFontSize = 40.f;
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto style = MakeFixtureStyle(kFontSize);
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(style, nullptr);
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  paragraph.AddTextRun(style.get(), u"x");
  FontRunMetrics metrics;
  EXPECT_FALSE(paragraph.GetFontRunMetrics(metrics));
  paragraph.Layout(100.f);

  ASSERT_TRUE(paragraph.GetFontRunMetrics(metrics));
  EXPECT_TRUE(metrics.valid);
  EXPECT_LT(metrics.ascent, 0.f);
  EXPECT_GT(metrics.descent, 0.f);
  EXPECT_NE(metrics.typeface_id, 0u);

  auto manager = font_collection->GetInstalledDefaultFontManager();
  ASSERT_NE(manager, nullptr);
  auto typeface =
      manager->MatchFamilyStyle(kFixtureFontFamily, skity::FontStyle::Bold());
  ASSERT_NE(typeface, nullptr);
  const auto resolved_style = typeface->GetFontStyle();
  EXPECT_EQ(metrics.typeface_id, typeface->TypefaceId());
  EXPECT_EQ(metrics.font_weight, static_cast<int>(resolved_style.weight()));
  EXPECT_EQ(metrics.font_slant, static_cast<int>(resolved_style.slant()));
  EXPECT_EQ(metrics.font_family, typeface->GetFontDescriptor().family_name);
  EXPECT_TRUE(metrics.family_resolved);
  EXPECT_TRUE(metrics.identity_available);
  EXPECT_NE(metrics.font_family, kFixtureFontFamily);

  skity::Font font(typeface, kFontSize);
  font.SetHinting(skity::Font::FontHinting::kSlight);
  skity::FontMetrics expected;
  font.GetMetrics(&expected);

  EXPECT_NEAR(metrics.ascent, expected.ascent_, 0.01f);
  EXPECT_NEAR(metrics.descent, expected.descent_, 0.01f);
  EXPECT_NEAR(metrics.x_height, expected.x_height_, 0.01f);
  EXPECT_NEAR(metrics.top, expected.top_, 0.01f);
  EXPECT_NEAR(metrics.bottom, expected.bottom_, 0.01f);
  EXPECT_NE(metrics.x_height, 0.f);
  EXPECT_TRUE(metrics.x_height_available);
}

TEST(ParagraphTTTextTest, BridgeDoesNotEchoRequestedFamilyOnFallback) {
  constexpr float kFontSize = 40.f;
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  // Use the fixture as the second choice so fallback is deterministic.
  constexpr char kMissingFamily[] = "__clay_tt_no_such_family__";
  auto style =
      MakeFixtureStyle(kFontSize, {kMissingFamily, kFixtureFontFamily});
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(style, nullptr);
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  paragraph.AddTextRun(style.get(), u"x");
  paragraph.Layout(100.f);

  FontRunMetrics metrics;
  ASSERT_TRUE(paragraph.GetFontRunMetrics(metrics));
  EXPECT_TRUE(metrics.valid);
  EXPECT_NE(metrics.font_family, kMissingFamily);
  EXPECT_FALSE(metrics.font_family.empty());
  EXPECT_TRUE(metrics.family_resolved);
  EXPECT_TRUE(metrics.identity_available);
}

TEST(ParagraphTTTextTest,
     BridgeResolvesVariationThroughSuppliedDynamicManager) {
  constexpr float kFontSize = 40.f;
  const std::string variable_path =
      std::string(clay::testing::GetFixturesPath()) + "/Variable.ttf";
  auto base = skity::Typeface::MakeFromFile(variable_path.c_str());
  ASSERT_NE(base, nullptr);

  auto dynamic_manager = std::make_shared<DynamicFontManager>();
  const std::map<std::string, float> axes = {{"wght", 715.f}, {"wdth", 150.f}};
  auto varied = dynamic_manager->GetOrCreateVariation(base, axes);
  ASSERT_TRUE(varied.has_value());

  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);
  auto style = MakeFixtureStyle(
      kFontSize, {varied->family_name},
      {static_cast<int32_t>(varied->font_style.weight()),
       static_cast<uint32_t>(varied->font_style.width()),
       static_cast<textra_font_slant_t>(varied->font_style.slant())});
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(style, nullptr);
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(),
                            dynamic_manager);
  paragraph.AddTextRun(style.get(), u"x");
  paragraph.Layout(100.f);

  FontRunMetrics metrics;
  ASSERT_TRUE(paragraph.GetFontRunMetrics(metrics));
  EXPECT_TRUE(metrics.valid);
  EXPECT_TRUE(metrics.identity_available);
  EXPECT_NE(metrics.typeface_id, 0u);
  EXPECT_TRUE(metrics.family_resolved);
  EXPECT_TRUE(metrics.x_height_available);

  auto expected = dynamic_manager->MatchFamilyStyle(varied->family_name.c_str(),
                                                    varied->font_style);
  ASSERT_NE(expected, nullptr);
  EXPECT_NE(expected->TypefaceId(), base->TypefaceId());
  EXPECT_EQ(metrics.typeface_id, expected->TypefaceId());

  const auto expected_desc = expected->GetFontDescriptor();
  EXPECT_EQ(metrics.font_family, expected_desc.family_name);
  EXPECT_EQ(metrics.font_weight,
            static_cast<int>(expected->GetFontStyle().weight()));
  EXPECT_EQ(metrics.font_slant,
            static_cast<int>(expected->GetFontStyle().slant()));
}

TEST(ParagraphTTTextTest, MapsPlaceholderAlignmentsToExpectedMetrics) {
  constexpr float kFontSize = 40.f;
  constexpr float kPlaceholderHeight = 40.f;
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  std::unique_ptr<
      textra_font_descriptor_t,
      std::integral_constant<decltype(&textra_font_descriptor_destroy),
                             &textra_font_descriptor_destroy>>
      font_descriptor;
  ASSERT_EQ(
      [&] {
        textra_font_descriptor_t* raw_font_descriptor = nullptr;
        auto status = textra_font_descriptor_create(&raw_font_descriptor);
        if (status == TEXTRA_STATUS_OK)
          font_descriptor.reset(raw_font_descriptor);
        return status;
      }(),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_font_descriptor_add_family(
                font_descriptor.get(), kFixtureFontFamily,
                sizeof(kFixtureFontFamily) - 1, true),
            TEXTRA_STATUS_OK);
  textra_font_style_t font_style{700, 5, TEXTRA_FONT_SLANT_UPRIGHT};
  ASSERT_EQ(
      textra_font_descriptor_set_font_style(font_descriptor.get(), &font_style),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(
      textra_style_set_font_descriptor(style.get(), font_descriptor.get()),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_style_set_text_size(style.get(), kFontSize),
            TEXTRA_STATUS_OK);

  const auto font_info = GetFixtureFontInfo(font_collection, style.get());
  ASSERT_TRUE(font_info.has_value());
  const float font_ascent = font_info->ascent;
  const float font_descent = font_info->descent;

  struct AlignmentExpectation {
    PlaceholderAlignment alignment;
    float top;
    float bottom;
  };
  const AlignmentExpectation expectations[] = {
      {PlaceholderAlignment::kAboveBaseline, -kPlaceholderHeight, 0.f},
      {PlaceholderAlignment::kBelowBaseline, 0.f, kPlaceholderHeight},
      {PlaceholderAlignment::kTop, font_ascent,
       font_ascent + kPlaceholderHeight},
      {PlaceholderAlignment::kBottom, font_descent - kPlaceholderHeight,
       font_descent},
  };

  for (const auto& expectation : expectations) {
    SCOPED_TRACE(static_cast<int>(expectation.alignment));
    auto paragraph_style = MakeTestParagraphStyle();
    ASSERT_NE(paragraph_style, nullptr);
    ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
    PlaceholderRun placeholder(20.f, kPlaceholderHeight, expectation.alignment,
                               TextBaseline::kAlphabetic, 0.f);
    paragraph.AddPlaceholder(style.get(), placeholder, false);
    paragraph.Layout(100.f);

    const auto boxes = paragraph.GetRectsForPlaceholders();
    ASSERT_EQ(boxes.size(), 1u);
    const auto& rect = boxes.front().rect;
    const float baseline = paragraph.GetAlphabeticBaseline();
    EXPECT_NEAR(rect.Top() - baseline, expectation.top, 0.01f);
    EXPECT_NEAR(rect.Bottom() - baseline, expectation.bottom, 0.01f);
  }
}

TEST(ParagraphTTTextTest, SmallHeightTopBottomKeepSignedOffsetsWithoutClamp) {
  constexpr float kFontSize = 40.f;
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  std::unique_ptr<
      textra_font_descriptor_t,
      std::integral_constant<decltype(&textra_font_descriptor_destroy),
                             &textra_font_descriptor_destroy>>
      font_descriptor;
  ASSERT_EQ(
      [&] {
        textra_font_descriptor_t* raw_font_descriptor = nullptr;
        auto status = textra_font_descriptor_create(&raw_font_descriptor);
        if (status == TEXTRA_STATUS_OK)
          font_descriptor.reset(raw_font_descriptor);
        return status;
      }(),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_font_descriptor_add_family(
                font_descriptor.get(), kFixtureFontFamily,
                sizeof(kFixtureFontFamily) - 1, true),
            TEXTRA_STATUS_OK);
  textra_font_style_t font_style{700, 5, TEXTRA_FONT_SLANT_UPRIGHT};
  ASSERT_EQ(
      textra_font_descriptor_set_font_style(font_descriptor.get(), &font_style),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(
      textra_style_set_font_descriptor(style.get(), font_descriptor.get()),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_style_set_text_size(style.get(), kFontSize),
            TEXTRA_STATUS_OK);

  const auto font_info = GetFixtureFontInfo(font_collection, style.get());
  ASSERT_TRUE(font_info.has_value());
  const float font_ascent = font_info->ascent;
  const float font_descent = font_info->descent;
  // Shorter than both the font ascent magnitude and descent, so the Top
  // descent stays negative and the Bottom ascent stays negative; the
  // contract keeps signed ascent/descent offsets without clamping to zero.
  const float kSmallHeight = std::min(-font_ascent, font_descent) * 0.25f;
  ASSERT_GT(kSmallHeight, 0.f);

  struct AlignmentExpectation {
    PlaceholderAlignment alignment;
    float top;
    float bottom;
  };
  const AlignmentExpectation expectations[] = {
      {PlaceholderAlignment::kTop, font_ascent, font_ascent + kSmallHeight},
      {PlaceholderAlignment::kBottom, font_descent - kSmallHeight,
       font_descent},
  };

  for (const auto& expectation : expectations) {
    SCOPED_TRACE(static_cast<int>(expectation.alignment));
    auto paragraph_style = MakeTestParagraphStyle();
    ASSERT_NE(paragraph_style, nullptr);
    ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
    PlaceholderRun placeholder(20.f, kSmallHeight, expectation.alignment,
                               TextBaseline::kAlphabetic, 0.f);
    paragraph.AddPlaceholder(style.get(), placeholder, false);
    paragraph.Layout(100.f);

    const auto boxes = paragraph.GetRectsForPlaceholders();
    ASSERT_EQ(boxes.size(), 1u);
    const auto& rect = boxes.front().rect;
    const float baseline = paragraph.GetAlphabeticBaseline();
    EXPECT_NEAR(rect.Top() - baseline, expectation.top, 0.01f);
    EXPECT_NEAR(rect.Bottom() - baseline, expectation.bottom, 0.01f);
  }

  // No clamp: a short Top placeholder still reports a negative descent.
  EXPECT_LT(font_ascent + kSmallHeight, 0.f);
}

TEST(ParagraphTTTextTest, TopBottomFallBackToHeuristicMetricsWithoutFontInfo) {
  constexpr float kPlaceholderHeight = 40.f;

  // An unset (zero) text size makes font resolution return nullopt while the
  // paragraph keeps a usable collection; the mapping then falls back to the
  // height-based heuristic ascent/descent instead of a resolved typeface.
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  // A zero text size short-circuits font resolution to nullopt; the mapping
  // then falls back to the height-based heuristic ascent/descent.
  ASSERT_EQ(textra_style_set_text_size(style.get(), 0.f), TEXTRA_STATUS_OK);
  const float heuristic_ascent = -kPlaceholderHeight * 0.75f;
  const float heuristic_descent = kPlaceholderHeight * 0.25f;

  struct AlignmentExpectation {
    PlaceholderAlignment alignment;
    float top;
    float bottom;
  };
  const AlignmentExpectation expectations[] = {
      {PlaceholderAlignment::kTop, heuristic_ascent,
       heuristic_ascent + kPlaceholderHeight},
      {PlaceholderAlignment::kBottom, heuristic_descent - kPlaceholderHeight,
       heuristic_descent},
  };

  for (const auto& expectation : expectations) {
    SCOPED_TRACE(static_cast<int>(expectation.alignment));
    auto paragraph_style = MakeTestParagraphStyle();
    ASSERT_NE(paragraph_style, nullptr);
    ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
    PlaceholderRun placeholder(20.f, kPlaceholderHeight, expectation.alignment,
                               TextBaseline::kAlphabetic, 0.f);
    paragraph.AddPlaceholder(style.get(), placeholder, false);
    paragraph.Layout(100.f);

    const auto boxes = paragraph.GetRectsForPlaceholders();
    ASSERT_EQ(boxes.size(), 1u);
    const auto& rect = boxes.front().rect;
    const float baseline = paragraph.GetAlphabeticBaseline();
    EXPECT_NEAR(rect.Top() - baseline, expectation.top, 0.01f);
    EXPECT_NEAR(rect.Bottom() - baseline, expectation.bottom, 0.01f);
  }
}

TEST(ParagraphTTTextTest, NormalAndTightRectsShareParagraphCoordinates) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  constexpr float kFontSize = 40.f;
  auto style = MakeFixtureStyle(kFontSize);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  paragraph.AddTextRun(style.get(), std::u16string(u"Hello"));
  paragraph.Layout(1024);

  ASSERT_EQ(paragraph.RegionMetrics().line_count, 1u);
  textra_text_range_t line{};
  ASSERT_EQ(textra_text_line_get_char_range(paragraph.region_.get(), 0, &line),
            TEXTRA_STATUS_OK);
  const uint32_t start = line.start;
  const uint32_t end = line.end;
  const textra_text_range_t range{start, end};
  textra_rect_t normal{};
  ASSERT_EQ(textra_text_line_get_bounds(paragraph.region_.get(), 0, &range,
                                        false, &normal),
            TEXTRA_STATUS_OK);

  const auto normal_boxes =
      paragraph.GetRectsForRange(start, end, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(normal_boxes.size(), 1u);
  EXPECT_FLOAT_EQ(normal_boxes[0].rect.Left(), normal.left);
  EXPECT_FLOAT_EQ(normal_boxes[0].rect.Top(), normal.top);
  EXPECT_FLOAT_EQ(normal_boxes[0].rect.Right(), normal.right);
  EXPECT_FLOAT_EQ(normal_boxes[0].rect.Bottom(), normal.bottom);

  const auto inline_boxes = paragraph.GetRectsForLayoutRange(start, end);
  ASSERT_EQ(inline_boxes.size(), 1u);
  EXPECT_EQ(inline_boxes[0].rect, normal_boxes[0].rect);

  const auto tight_boxes =
      paragraph.GetRectsForRange(start, end, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(tight_boxes.size(), 1u);
#ifdef CLAY_TTTEXT_HAS_TIGHT_RANGE_BOUNDS
  textra_rect_t tight{};
  ASSERT_EQ(textra_text_line_get_bounds(paragraph.region_.get(), 0, &range,
                                        true, &tight),
            TEXTRA_STATUS_OK);
  EXPECT_FLOAT_EQ(tight_boxes[0].rect.Left(), tight.left);
  EXPECT_FLOAT_EQ(tight_boxes[0].rect.Right(), tight.right);
  EXPECT_FLOAT_EQ(tight_boxes[0].rect.Top(), tight.top);
  EXPECT_FLOAT_EQ(tight_boxes[0].rect.Bottom(), tight.bottom);

  // Tight glyph bounds stay inside the normal line-metric bounds.
  EXPECT_GE(tight_boxes[0].rect.Top(), normal_boxes[0].rect.Top() - 0.01f);
  EXPECT_LE(tight_boxes[0].rect.Bottom(),
            normal_boxes[0].rect.Bottom() + 0.01f);
  EXPECT_GE(tight_boxes[0].rect.Left(), normal_boxes[0].rect.Left() - 0.01f);
  EXPECT_LE(tight_boxes[0].rect.Right(), normal_boxes[0].rect.Right() + 0.01f);
#else
  EXPECT_EQ(tight_boxes[0].rect, normal_boxes[0].rect);
#endif
}

TEST(ParagraphTTTextTest, RtlTightStylesUseLogicalBounds) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ASSERT_EQ(textra_paragraph_style_set_write_direction(
                paragraph_style.get(), TEXTRA_WRITE_DIRECTION_RTL),
            TEXTRA_STATUS_OK);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style.get(),
                       std::u16string(u"Hello \u0633\u0644\u0627\u0645"));
  paragraph.Layout(1024);
  ASSERT_EQ(paragraph.GetResolvedWriteDirection(), TEXTRA_WRITE_DIRECTION_RTL);

  const size_t end = paragraph.GetTextSize();
  const auto normal =
      paragraph.GetRectsForRange(0, end, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kMax);
  const auto tight =
      paragraph.GetRectsForRange(0, end, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(normal.size(), 1u);
  ASSERT_EQ(tight.size(), 1u);
  EXPECT_GT(normal[0].rect.Right(), normal[0].rect.Left());
  EXPECT_EQ(tight[0].rect, normal[0].rect);
}

TEST(ParagraphTTTextTest, TightBoundsCapabilityReflectsDefineAndDirection) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto ltr_style = MakeFixtureStyle(40.f);
  auto ltr_paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(ltr_paragraph_style, nullptr);
  ParagraphTTText ltr(font_collection, ltr_paragraph_style.get(), nullptr);
  ltr.AddTextRun(ltr_style.get(), std::u16string(u"Hello"));
  ltr.Layout(1024);
  ASSERT_EQ(ltr.GetResolvedWriteDirection(), TEXTRA_WRITE_DIRECTION_LTR);
#ifdef CLAY_TTTEXT_HAS_TIGHT_RANGE_BOUNDS
  EXPECT_TRUE(ltr.SupportsTightRangeBounds());
#else
  EXPECT_FALSE(ltr.SupportsTightRangeBounds());
#endif

  auto rtl_paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(rtl_paragraph_style, nullptr);
  ASSERT_EQ(textra_paragraph_style_set_write_direction(
                rtl_paragraph_style.get(), TEXTRA_WRITE_DIRECTION_RTL),
            TEXTRA_STATUS_OK);
  ParagraphTTText rtl(font_collection, rtl_paragraph_style.get(), nullptr);
  auto rtl_style = MakeFixtureStyle(40.f);
  rtl.AddTextRun(rtl_style.get(),
                 std::u16string(u"Hello \u0633\u0644\u0627\u0645"));
  rtl.Layout(1024);
  ASSERT_EQ(rtl.GetResolvedWriteDirection(), TEXTRA_WRITE_DIRECTION_RTL);
  EXPECT_FALSE(rtl.SupportsTightRangeBounds());
}

// Production real-paragraph signed oracle. Two laid-out paragraphs use the
// checked-in Roboto-Bold.ttf (sha256 prefix 7d0b991e) at 40px (parent) and
// 20px (child). The reference metrics were measured independently against the
// font itself (CoreText), not through a system fallback:
//   40px: ascent 37.109375, descent 9.765625, x-height 21.1328125,
//         ink y-down baseline-relative [-21.1328125, 0]
//   20px: ascent 18.5546875, descent 4.8828125, x-height 10.56640625,
//         ink [-10.56640625, 0]
// From those live measurements the single-line offsets are derived here
// directly; the seam's node-level helper is not copied into this test.
//   middle stored shift = -(x_height_parent + descent_child + ascent_child)/2
//                       = -3.73046875
//   sub offset   = -(ink_height) * 0.1 = -2.11328125
//   super offset =  (ink_height) * 0.1 = +2.11328125
// A stored seam shift is the negated offset. When the backend cannot resolve
// real tight ink bounds the glyph-dependent cases keep native handling and
// their ink-derived expectations are not applied.
TEST(ParagraphTTTextTest, RealParagraphSignedBaselineOracle) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto make_paragraph = [&](float size) {
    auto paragraph_style = MakeTestParagraphStyle();
    EXPECT_NE(paragraph_style, nullptr);
    auto paragraph = std::make_unique<ParagraphTTText>(
        font_collection, paragraph_style.get(), nullptr);
    auto style = MakeFixtureStyle(size);
    paragraph->AddTextRun(style.get(), std::u16string(u"x"));
    paragraph->Layout(100.f);
    return paragraph;
  };

  auto parent = make_paragraph(40.f);
  auto child = make_paragraph(20.f);

  FontRunMetrics parent_metrics;
  FontRunMetrics child_metrics;
  ASSERT_TRUE(parent->GetFontRunMetrics(parent_metrics));
  ASSERT_TRUE(child->GetFontRunMetrics(child_metrics));
  ASSERT_TRUE(parent_metrics.valid);
  ASSERT_TRUE(child_metrics.valid);
  EXPECT_LT(parent_metrics.ascent, 0.f);
  EXPECT_GT(parent_metrics.descent, 0.f);
  EXPECT_LT(child_metrics.ascent, 0.f);
  EXPECT_GT(child_metrics.descent, 0.f);
  EXPECT_TRUE(parent_metrics.x_height_available);
  EXPECT_GT(parent_metrics.x_height, 0.f);

  // Independent reference values measured from the fixture font.
  constexpr double kRefParentXHeight = 21.1328125;
  constexpr double kRefParentDescent = 9.765625;
  constexpr double kRefChildDescent = 4.8828125;
  constexpr double kRefChildAscentMagnitude = 18.5546875;
  constexpr double kRefMiddleStoredShift = -3.73046875;
  constexpr double kRefInkHeight = 21.1328125;
  constexpr double kRefSubOffset = -2.11328125;
  constexpr double kRefSuperOffset = 2.11328125;
  constexpr double kMetricEpsilon = 0.25;
  constexpr double kShiftEpsilon = 0.1;

  EXPECT_NEAR(parent_metrics.x_height, kRefParentXHeight, kMetricEpsilon);
  EXPECT_NEAR(parent_metrics.descent, kRefParentDescent, kMetricEpsilon);
  EXPECT_NEAR(child_metrics.descent, kRefChildDescent, kMetricEpsilon);
  EXPECT_NEAR(-child_metrics.ascent, kRefChildAscentMagnitude, kMetricEpsilon);

  // Middle: offset = (x_height + child_descent + child_ascent)/2; stored =
  // -offset. child_ascent is the signed (negative) bridge value.
  const double middle_offset =
      (parent_metrics.x_height + child_metrics.descent +
       child_metrics.ascent) /
      2.0;
  const double middle_stored = -middle_offset;
  EXPECT_NEAR(middle_stored, kRefMiddleStoredShift, kShiftEpsilon);

  if (parent->SupportsTightRangeBounds()) {
    const auto box = parent->GetRectsForRange(
        0, 1, Paragraph::RectHeightStyle::kTight,
        Paragraph::RectWidthStyle::kTight);
    ASSERT_FALSE(box.empty());
    const double ink_height = box[0].rect.Bottom() - box[0].rect.Top();
    EXPECT_NEAR(ink_height, kRefInkHeight, kMetricEpsilon);
    const double sub_offset = -ink_height * 0.1;
    const double super_offset = ink_height * 0.1;
    EXPECT_NEAR(sub_offset, kRefSubOffset, kShiftEpsilon);
    EXPECT_NEAR(super_offset, kRefSuperOffset, kShiftEpsilon);
  } else {
    // Tight ink unavailable on this backend/direction: glyph-dependent
    // alignment keeps native handling; no ink box is substituted here.
    EXPECT_FALSE(parent->SupportsTightRangeBounds());
  }
}

// Multi-line range: one box per overlapping line, all Y coordinates are
// paragraph-absolute (line baseline based), and the second line sits below
// the first.
TEST(ParagraphTTTextTest, MultiLineRangeRectsShareParagraphCoordinates) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style28 = MakeFixtureStyle(28.f);
  paragraph.AddTextRun(style28.get(), std::u16string(u"First"));
  paragraph.AddTextRun(style28.get(), std::u16string(u"\nSecond"));
  paragraph.Layout(300.f);

  const auto& metrics = paragraph.GetLineMetrics();
  ASSERT_EQ(metrics.size(), 2u);

  const size_t total = paragraph.GetTextSize();
  const auto normal =
      paragraph.GetRectsForRange(0, total, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(normal.size(), 2u);
  const auto tight =
      paragraph.GetRectsForRange(0, total, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(tight.size(), 2u);

  for (size_t k = 0; k < 2u; ++k) {
    // Normal line bounds are paragraph-absolute: top = baseline - ascent,
    // bottom = baseline + descent.
    EXPECT_NEAR(normal[k].rect.Top(),
                static_cast<float>(metrics[k].baseline - metrics[k].ascent),
                0.5f);
    EXPECT_NEAR(normal[k].rect.Bottom(),
                static_cast<float>(metrics[k].baseline + metrics[k].descent),
                0.5f);
    EXPECT_GE(tight[k].rect.Top(), normal[k].rect.Top() - 0.01f);
    EXPECT_LE(tight[k].rect.Bottom(), normal[k].rect.Bottom() + 0.01f);
  }
  EXPECT_GE(normal[1].rect.Top(), normal[0].rect.Bottom() - 0.01f);
}

// Mixed run sizes on one line still return one line box per style; tight
// glyph bounds stay inside the normal line-metric bounds.
TEST(ParagraphTTTextTest, MixedRunSizesReturnPerRunBounds) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style20 = MakeFixtureStyle(20.f);
  auto style40 = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style20.get(), std::u16string(u"Hi"));
  paragraph.AddTextRun(style40.get(), std::u16string(u"World"));
  paragraph.Layout(1024);

  const size_t total = paragraph.GetTextSize();
  ASSERT_EQ(total, 7u);

  const auto normal =
      paragraph.GetRectsForRange(0, total, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(normal.size(), 1u);
  const auto tight =
      paragraph.GetRectsForRange(0, total, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(tight.size(), 1u);
  EXPECT_GT(normal[0].rect.Bottom(), normal[0].rect.Top());
  EXPECT_GE(tight[0].rect.Top(), normal[0].rect.Top() - 0.01f);
  EXPECT_LE(tight[0].rect.Bottom(), normal[0].rect.Bottom() + 0.01f);

  // Second (larger) run range returns a valid, non-empty box.
  const auto second_run =
      paragraph.GetRectsForRange(2, total, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(second_run.size(), 1u);
  EXPECT_GT(second_run[0].rect.Bottom(), second_run[0].rect.Top());
}

// Limited-support contract: the pinned dependency has one combined tight
// API, so a hybrid tight/normal style falls back to normal line-metric
// bounds instead of mixing a tight axis with a normal axis.
TEST(ParagraphTTTextTest, HybridTightStylesFallBackToNormalBounds) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style40 = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style40.get(), std::u16string(u"Hello"));
  paragraph.Layout(1024);

  const auto normal = paragraph.GetRectsForRange(
      0, 5, Paragraph::RectHeightStyle::kMax, Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(normal.size(), 1u);

  const auto tight_height_only =
      paragraph.GetRectsForRange(0, 5, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(tight_height_only.size(), 1u);
  const auto tight_width_only =
      paragraph.GetRectsForRange(0, 5, Paragraph::RectHeightStyle::kMax,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(tight_width_only.size(), 1u);

  for (const auto* hybrid : {&tight_height_only[0], &tight_width_only[0]}) {
    EXPECT_FLOAT_EQ(hybrid->rect.Left(), normal[0].rect.Left());
    EXPECT_FLOAT_EQ(hybrid->rect.Top(), normal[0].rect.Top());
    EXPECT_FLOAT_EQ(hybrid->rect.Right(), normal[0].rect.Right());
    EXPECT_FLOAT_EQ(hybrid->rect.Bottom(), normal[0].rect.Bottom());
  }

  // The combined tight path still produces a no-taller glyph box when both
  // axes request tight bounds.
  const auto tight =
      paragraph.GetRectsForRange(0, 5, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(tight.size(), 1u);
  EXPECT_LE(tight[0].rect.Bottom() - tight[0].rect.Top(),
            normal[0].rect.Bottom() - normal[0].rect.Top() + 0.02f);
}

TEST(ParagraphTTTextTest, RangeAcrossPlaceholderPreservesObjectBounds) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style.get(), std::u16string(u"A"));
  PlaceholderRun placeholder(20.f, 40.f, PlaceholderAlignment::kMiddle,
                             TextBaseline::kAlphabetic, 0.f);
  paragraph.AddPlaceholder(style.get(), placeholder, false);
  paragraph.AddTextRun(style.get(), std::u16string(u"B"));
  paragraph.Layout(100.f);

  EXPECT_EQ(paragraph.GetTextSize(), 3u);
  const auto placeholders = paragraph.GetRectsForPlaceholders();
  ASSERT_EQ(placeholders.size(), 1u);

  const auto normal = paragraph.GetRectsForRange(
      0, 3, Paragraph::RectHeightStyle::kMax, Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(normal.size(), 1u);
  EXPECT_GT(normal[0].rect.Bottom(), normal[0].rect.Top());
  EXPECT_LE(normal[0].rect.Top(), placeholders[0].rect.Top() + 0.01f);
  EXPECT_GE(normal[0].rect.Bottom(), placeholders[0].rect.Bottom() - 0.01f);

  const auto object =
      paragraph.GetRectsForRange(1, 2, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(object.size(), 1u);
  EXPECT_NEAR(object[0].rect.Left(), placeholders[0].rect.Left(), 0.01f);
  EXPECT_NEAR(object[0].rect.Top(), placeholders[0].rect.Top(), 0.01f);
  EXPECT_NEAR(object[0].rect.Right(), placeholders[0].rect.Right(), 0.01f);
  EXPECT_NEAR(object[0].rect.Bottom(), placeholders[0].rect.Bottom(), 0.01f);

  const auto mixed =
      paragraph.GetRectsForRange(0, 3, Paragraph::RectHeightStyle::kTight,
                                 Paragraph::RectWidthStyle::kTight);
  ASSERT_EQ(mixed.size(), 1u);
  EXPECT_LT(mixed[0].rect.Left(), object[0].rect.Left());
  EXPECT_GT(mixed[0].rect.Right(), object[0].rect.Right());
  EXPECT_LE(mixed[0].rect.Top(), object[0].rect.Top());
  EXPECT_GE(mixed[0].rect.Bottom(), object[0].rect.Bottom());
}

// Range rects and hit-testing share the same paragraph coordinate space: a
// point inside a range box maps back into that range.
TEST(ParagraphTTTextTest, HitTestCoordinateMatchesRangeRect) {
  auto font_collection = CreateFixtureFontCollection();
  ASSERT_NE(font_collection, nullptr);

  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(font_collection, paragraph_style.get(), nullptr);
  auto style40 = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style40.get(), std::u16string(u"Hello"));
  paragraph.Layout(1024);

  const auto boxes = paragraph.GetRectsForRange(
      0, 5, Paragraph::RectHeightStyle::kMax, Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(boxes.size(), 1u);
  const float cx = (boxes[0].rect.Left() + boxes[0].rect.Right()) / 2.f;
  const float cy = (boxes[0].rect.Top() + boxes[0].rect.Bottom()) / 2.f;
  const auto position = paragraph.GetGlyphPositionAtCoordinate(cx, cy);
  EXPECT_GE(position.position, 0u);
  EXPECT_LE(position.position, 5u);
}
TEST(ParagraphTTTextTest, MapsSurrogatesAcrossTextRuns) {
  TTTextIndexMapper mapper;
  mapper.AppendText(u"A");
  mapper.AppendText(std::u16string{0xD800, u'B', 0xD83D, 0xDE00, 0xD800});
  ASSERT_EQ(mapper.GetUTF16Size(), 6u);
  // The emoji spans [3, 5). Each unpaired surrogate occupies one unit.
  EXPECT_EQ(mapper.ToTTTextPosition(4), 3u);
  EXPECT_EQ(mapper.ToTTTextRangeEnd(4), 4u);
  EXPECT_EQ(mapper.ToUTF16Position(4), 5u);
  for (size_t offset : {0u, 1u, 2u, 3u, 5u, 6u}) {
    EXPECT_EQ(mapper.ToUTF16Position(mapper.ToTTTextPosition(offset)), offset);
  }
}

TEST(ParagraphTTTextTest, HitInsideSecondLineUsesParagraphOffset) {
  auto fonts = CreateFixtureFontCollection();
  ASSERT_NE(fonts, nullptr);
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
  ParagraphTTText paragraph(fonts, paragraph_style.get(), nullptr);
  auto style = MakeFixtureStyle(40.f);
  paragraph.AddTextRun(style.get(), std::u16string(u"A\nBCDE"));
  paragraph.Layout(400);
  // D is at offset 2 in the line but offset 4 in the paragraph.
  const auto boxes = paragraph.GetRectsForRange(
      4, 5, Paragraph::RectHeightStyle::kMax, Paragraph::RectWidthStyle::kMax);
  ASSERT_EQ(boxes.size(), 1u);
  const auto& rect = boxes.front().rect;
  const auto hit = paragraph.GetGlyphPositionAtCoordinate(
      rect.Left() + rect.Width() * 0.25f, (rect.Top() + rect.Bottom()) / 2.f);
  EXPECT_EQ(hit.position, 4u);
}

TEST(ParagraphTTTextTest, NewlineDoesNotMoveLineStartHitToPreviousLine) {
  auto fonts = CreateFixtureFontCollection();
  ASSERT_NE(fonts, nullptr);
  for (auto alignment :
       {TEXTRA_HORIZONTAL_ALIGNMENT_LEFT, TEXTRA_HORIZONTAL_ALIGNMENT_CENTER,
        TEXTRA_HORIZONTAL_ALIGNMENT_RIGHT}) {
    SCOPED_TRACE(static_cast<int>(alignment));
    auto paragraph_style = MakeTestParagraphStyle();
    ASSERT_NE(paragraph_style, nullptr);
    ASSERT_EQ(textra_paragraph_style_set_horizontal_alignment(
                  paragraph_style.get(), alignment),
              TEXTRA_STATUS_OK);
    ParagraphTTText paragraph(fonts, paragraph_style.get(), nullptr);
    auto style = MakeFixtureStyle(40.f);
    paragraph.AddTextRun(style.get(), std::u16string(u"AAA\nBBB\nCCC"));
    paragraph.Layout(400);
    const auto& lines = paragraph.GetLineMetrics();
    ASSERT_EQ(lines.size(), 3u);
    for (const auto& line : lines) {
      SCOPED_TRACE(line.line_number);
      const auto start = line.start_index;
      const auto boxes = paragraph.GetRectsForRange(
          start, start + 1, Paragraph::RectHeightStyle::kMax,
          Paragraph::RectWidthStyle::kMax);
      ASSERT_EQ(boxes.size(), 1u);
      const auto& rect = boxes.front().rect;
      const auto position = paragraph.GetGlyphPositionAtCoordinate(
          rect.Left() + rect.Width() * 0.25f,
          (rect.Top() + rect.Bottom()) / 2.f);
      EXPECT_EQ(position.position, start);
      EXPECT_EQ(position.affinity, Paragraph::DOWNSTREAM);
    }
  }
}

#endif

TEST(ParagraphTTTextTest, DefaultPlaceholderUsesAlphabeticBaseline) {
  auto paragraph_style = MakeTestParagraphStyle();
  ASSERT_NE(paragraph_style, nullptr);
#if defined(ENABLE_SKITY)
  ParagraphTTText paragraph(nullptr, paragraph_style.get(), nullptr);
#else
  ParagraphTTText paragraph(nullptr, paragraph_style.get());
#endif
  std::unique_ptr<textra_style_t,
                  std::integral_constant<decltype(&textra_style_destroy),
                                         &textra_style_destroy>>
      style;
  textra_style_t* raw_style = nullptr;
  ASSERT_EQ(textra_style_create(&raw_style), TEXTRA_STATUS_OK);
  style.reset(raw_style);
  PlaceholderRun placeholder;
  placeholder.width = 10;
  placeholder.height = 1;

  EXPECT_EQ(placeholder.alignment, PlaceholderAlignment::kBaseline);
  EXPECT_EQ(placeholder.baseline, TextBaseline::kAlphabetic);
  paragraph.AddPlaceholder(style.get(), placeholder, false);

  EXPECT_EQ(paragraph.GetTextSize(), 1u);
  uint32_t count = 0;
  ASSERT_EQ(textra_paragraph_get_char_count(paragraph.paragraph_.get(), &count),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(count, 1u);
}

#if defined(ENABLE_SKITY)
class ParagraphTTTextReuseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fonts_ = CreateFixtureFontCollection();
    ASSERT_NE(fonts_, nullptr);
    style_.font_family = kFixtureFontFamily;
    style_.font_weight = FontWeight::w700;
    style_.text_align = TextAlign::left;
  }

  std::unique_ptr<Paragraph> Build(const std::u16string& text) {
    ParagraphBuilderTTText builder(style_, fonts_);
    auto text_style = style_.GetTextStyle();
    text_style.word_break = word_break_;
    builder.PushStyle(text_style);
    builder.AddText(text);
    builder.Pop();
    return builder.Build();
  }

  static const char* Reject(Paragraph& paragraph, double width) {
    return static_cast<ParagraphTTText&>(paragraph)
        .GetSingleLineGeometryRejectionReason(width);
  }

  void ExpectShrinkingPreservesGeometry(const std::u16string& text) {
    for (double font_size : {12.0, 17.5, 32.0}) {
      SCOPED_TRACE(::testing::Message()
                   << "font_size=" << font_size << "text_size=" << text.size());
      style_.font_size = font_size;
      auto original = Build(text);
      original->Layout(1024);
      const double target = std::ceil(original->GetMaxIntrinsicWidth());
      ASSERT_GT(target, 0);
      ASSERT_LT(target, 1023);
      ASSERT_EQ(Reject(*original, target), nullptr);
      auto rebuilt = Build(text);
      rebuilt->Layout(target);

      EXPECT_DOUBLE_EQ(original->GetHeight(), rebuilt->GetHeight());
      EXPECT_DOUBLE_EQ(original->GetMaxIntrinsicWidth(),
                       rebuilt->GetMaxIntrinsicWidth());
      EXPECT_DOUBLE_EQ(original->GetAlphabeticBaseline(),
                       rebuilt->GetAlphabeticBaseline());
      EXPECT_DOUBLE_EQ(original->GetIdeographicBaseline(),
                       rebuilt->GetIdeographicBaseline());
      const auto& before = original->GetLineMetrics();
      const auto& after = rebuilt->GetLineMetrics();
      ASSERT_EQ(before.size(), 1u);
      ASSERT_EQ(after.size(), 1u);
      EXPECT_EQ(before[0].start_index, after[0].start_index);
      EXPECT_EQ(before[0].end_index, after[0].end_index);
      EXPECT_EQ(before[0].hard_break, after[0].hard_break);
      EXPECT_DOUBLE_EQ(before[0].width, after[0].width);
      EXPECT_DOUBLE_EQ(before[0].height, after[0].height);
      EXPECT_DOUBLE_EQ(before[0].left, after[0].left);
      EXPECT_DOUBLE_EQ(before[0].baseline, after[0].baseline);
      EXPECT_DOUBLE_EQ(before[0].ascent, after[0].ascent);
      EXPECT_DOUBLE_EQ(before[0].descent, after[0].descent);
      for (size_t i = 0; i < text.size(); ++i) {
        const auto a = original->GetRectsForRange(
            i, i + 1, Paragraph::RectHeightStyle::kTight,
            Paragraph::RectWidthStyle::kTight);
        const auto b = rebuilt->GetRectsForRange(
            i, i + 1, Paragraph::RectHeightStyle::kTight,
            Paragraph::RectWidthStyle::kTight);
        ASSERT_EQ(a.size(), b.size());
        for (size_t j = 0; j < a.size(); ++j) {
          EXPECT_EQ(a[j].direction, b[j].direction);
          EXPECT_FLOAT_EQ(a[j].rect.Left(), b[j].rect.Left());
          EXPECT_FLOAT_EQ(a[j].rect.Right(), b[j].rect.Right());
          EXPECT_FLOAT_EQ(a[j].rect.Top(), b[j].rect.Top());
          EXPECT_FLOAT_EQ(a[j].rect.Bottom(), b[j].rect.Bottom());
        }
      }
      for (double x = -1; x <= target + 1; x += 0.5) {
        const auto a = original->GetGlyphPositionAtCoordinate(x, 0);
        const auto b = rebuilt->GetGlyphPositionAtCoordinate(x, 0);
        EXPECT_EQ(a.position, b.position);
        EXPECT_EQ(a.affinity, b.affinity);
      }
    }
  }

  std::shared_ptr<FontCollection> fonts_;
  ParagraphStyle style_;
  WordBreak word_break_ = WordBreak::kNormal;
};

TEST_F(ParagraphTTTextReuseTest, ShrinkingPreservesRealLayoutGeometry) {
  // Compare independent real layouts with a fixture font, not mocked metrics.
  for (const std::u16string text :
       {u"Text", u"123456", u"Hello world", u"office", u"Cafe\u0301"}) {
    ExpectShrinkingPreservesGeometry(text);
  }
}

TEST_F(ParagraphTTTextReuseTest, ShrinkingPreservesRealCjkGeometry) {
  constexpr char kCjkFixture[] = "NotoSansCJK-VF-subset.otf.ttc";
  constexpr char kCjkFamily[] = "FixtureCJK";
  const auto path =
      fml::paths::JoinPaths({clay::testing::GetFixturesPath(), kCjkFixture});
  auto typeface = skity::Typeface::MakeFromFile(path.c_str());
  ASSERT_NE(typeface, nullptr);
  // The existing subset contains U+662F. Require a real Han glyph, not tofu.
  ASSERT_NE(typeface->UnicharToGlyph(0x662F), 0u);
  fonts_ = CreateFixtureFontCollection(kCjkFixture, kCjkFamily);
  ASSERT_NE(fonts_, nullptr);
  style_.font_family = kCjkFamily;
  style_.font_weight = FontWeight::w400;
  for (auto word_break :
       {WordBreak::kNormal, WordBreak::kBreakAll, WordBreak::kKeepAll}) {
    SCOPED_TRACE(static_cast<int>(word_break));
    word_break_ = word_break;
    ExpectShrinkingPreservesGeometry(u"\u662f\u662f\u662f");
  }
}

TEST_F(ParagraphTTTextReuseTest, PaintUpdatesPreserveLayoutAndHitTesting) {
  auto paragraph = Build(u"AB\U0001f600 CD");
  paragraph->Layout(1000);
  auto& native = static_cast<ParagraphTTText&>(*paragraph);
  const auto width = paragraph->GetMaxWidth();
  const auto height = paragraph->GetHeight();
  ASSERT_GT(width, 0);
  const auto initial =
      paragraph->GetGlyphPositionAtCoordinate(width / 2, height / 2);
  const auto boxes =
      paragraph->GetRectsForRange(0, 8, Paragraph::RectHeightStyle::kTight,
                                  Paragraph::RectWidthStyle::kTight);
  ASSERT_FALSE(boxes.empty());
  for (uint32_t frame = 0; frame < 20; ++frame) {
    skity::Paint paint;
    paint.SetColor(0xff000000u | frame);
    native.UpdateForegroundPaint(native.GetTextSize(), paint);
    EXPECT_DOUBLE_EQ(paragraph->GetMaxWidth(), width);
    EXPECT_DOUBLE_EQ(paragraph->GetHeight(), height);
    EXPECT_EQ(
        paragraph->GetGlyphPositionAtCoordinate(width / 2, height / 2).position,
        initial.position);
    EXPECT_EQ(paragraph
                  ->GetRectsForRange(0, 8, Paragraph::RectHeightStyle::kTight,
                                     Paragraph::RectWidthStyle::kTight)
                  .size(),
              boxes.size());
  }
  skity::Paint range_paint;
  range_paint.SetColor(0xff00ff00);
  native.UpdateForegroundPaint(2, 4, range_paint);
  EXPECT_DOUBLE_EQ(paragraph->GetHeight(), height);
  EXPECT_DOUBLE_EQ(paragraph->GetMaxWidth(), width);
}

TEST_F(ParagraphTTTextReuseTest, UnboundedLayoutUsesSupportedExtent) {
  auto paragraph = Build(u"Text");
  paragraph->Layout(std::numeric_limits<double>::infinity());
  const auto width = paragraph->GetMaxWidth();
  ASSERT_GT(width, 0);
  const auto height = paragraph->GetHeight();
  paragraph->Layout(std::numeric_limits<double>::max());
  EXPECT_DOUBLE_EQ(paragraph->GetMaxWidth(), width);
  EXPECT_DOUBLE_EQ(paragraph->GetHeight(), height);
  paragraph->Layout(1000);
  EXPECT_DOUBLE_EQ(paragraph->GetMaxWidth(), width);
}

TEST_F(ParagraphTTTextReuseTest, WidthBoundaryAndInvalidValues) {
  auto paragraph = Build(u"Text");
  EXPECT_STREQ(Reject(*paragraph, 100), "no_layout");
  paragraph->Layout(1000);
  const double width = paragraph->GetMaxIntrinsicWidth();
  ASSERT_GT(width, 0);
  EXPECT_EQ(Reject(*paragraph, width), nullptr);
  EXPECT_STREQ(Reject(*paragraph, std::nextafter(width, 0.0)),
               "target_too_narrow");
  for (double invalid : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_STREQ(Reject(*paragraph, invalid), "invalid_target_width");
  }
}

TEST_F(ParagraphTTTextReuseTest, RejectsWidthDependentGeometry) {
  for (auto alignment :
       {TextAlign::right, TextAlign::center, TextAlign::justify}) {
    style_.text_align = alignment;
    auto paragraph = Build(u"Text");
    paragraph->Layout(1000);
    EXPECT_STREQ(Reject(*paragraph, 1000), "non_left_alignment");
  }
  style_.text_align = TextAlign::left;
  auto multiline = Build(u"first\nsecond");
  multiline->Layout(1000);
  EXPECT_STREQ(Reject(*multiline, 1000), "not_single_line");

  for (const auto* text : {u"Text ", u"Text\u3000"}) {
    auto paragraph = Build(text);
    paragraph->Layout(1000);
    EXPECT_STREQ(Reject(*paragraph, 1000), "trailing_space_or_control");
  }

  ParagraphBuilderTTText builder(style_, fonts_);
  builder.AddText(u"Text");
  PlaceholderRun placeholder;
  placeholder.width = 10;
  placeholder.height = 10;
  builder.AddPlaceholder(placeholder);
  auto with_placeholder = builder.Build();
  with_placeholder->Layout(1000);
  EXPECT_STREQ(Reject(*with_placeholder, 1000), "has_placeholder");
}
#endif

}  // namespace txt

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

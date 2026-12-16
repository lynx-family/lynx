// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Minimal runtime gate for the Skia backend-neutral font run metrics bridge.
// GN includes this test only when SkShaper is enabled.
//
// The bridge metrics are cross-checked against a fresh SkFont loaded from the
// same fixture file: x-height/top/bottom come from the font's own metrics, not
// from a tight glyph bounding box. The Skia bridge does not retain a resolved
// typeface handle through the public RunMetrics surface, so identity is
// reported as unavailable (`identity_available == false`) instead of echoing
// the requested style.

#include <memory>
#include <string>
#include <vector>

#include "clay/fml/paths.h"
#include "clay/testing/testing.h"
#include "clay/third_party/txt/src/skia/paragraph_builder_skia.h"
#include "clay/third_party/txt/src/txt/asset_font_manager_skia.h"
#include "clay/third_party/txt/src/txt/font_collection_skia.h"
#include "clay/third_party/txt/src/txt/paragraph_builder.h"
#include "clay/third_party/txt/src/txt/paragraph_style.h"
#include "clay/third_party/txt/src/txt/text_style.h"
#include "clay/third_party/txt/src/txt/typeface_font_asset_provider_skia.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/icu/source/common/unicode/unistr.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkFont.h"
#include "third_party/skia/include/core/SkFontMetrics.h"
#include "third_party/skia/include/core/SkRefCnt.h"
#include "third_party/skia/include/core/SkTypeface.h"

namespace txt {
namespace {

constexpr double kFixtureFontSize = 40.0;
constexpr char kFixtureFamily[] = "FixtureRoboto";

std::shared_ptr<FontCollection> CreateFixtureFontCollection(
    sk_sp<SkTypeface>& typeface_out) {
  const std::string font_path = fml::paths::JoinPaths(
      {clay::testing::GetFixturesPath(), "Roboto-Bold.ttf"});
  auto font_provider = std::make_unique<TypefaceFontAssetProvider>();
  typeface_out = SkTypeface::MakeFromFile(font_path.c_str());
  if (typeface_out == nullptr) {
    return nullptr;
  }
  font_provider->RegisterTypeface(typeface_out, kFixtureFamily);
  auto font_manager = sk_make_sp<AssetFontManager>(std::move(font_provider));
  auto font_collection = std::make_shared<FontCollection>();
  font_collection->SetDefaultFontManager(font_manager);
  return font_collection;
}

TEST(ParagraphSkiaMetricsTest, ResolvesMetricsWithoutPretendingIdentity) {
  sk_sp<SkTypeface> typeface;
  std::shared_ptr<FontCollection> collection =
      CreateFixtureFontCollection(typeface);
  ASSERT_NE(collection, nullptr);
  ASSERT_NE(typeface, nullptr);

  ParagraphStyle paragraph_style;
  ParagraphBuilderSkia builder(paragraph_style, collection);

  TextStyle text_style;
  text_style.font_families = std::vector<std::string>(1, kFixtureFamily);
  text_style.font_size = kFixtureFontSize;
  text_style.color = SK_ColorBLACK;
  builder.PushStyle(text_style);

  auto icu_text = icu::UnicodeString::fromUTF8("Hello");
  std::u16string u16_text(icu_text.getBuffer(),
                          icu_text.getBuffer() + icu_text.length());
  builder.AddText(u16_text);
  builder.Pop();

  auto paragraph = builder.Build();
  ASSERT_NE(paragraph, nullptr);
  paragraph->Layout(400.0);

  FontRunMetrics metrics;
  ASSERT_TRUE(paragraph->GetFontRunMetrics(metrics));

  // Fresh reference from the same resolved face, read directly from the font
  // metrics rather than any glyph bounding box.
  SkFont reference_font(typeface, static_cast<SkScalar>(kFixtureFontSize));
  SkFontMetrics reference;
  reference_font.getMetrics(&reference);

  // Metrics are resolved on this backend and match the fresh reference.
  EXPECT_TRUE(metrics.valid);
  EXPECT_FLOAT_EQ(static_cast<float>(metrics.ascent), reference.fAscent);
  EXPECT_FLOAT_EQ(static_cast<float>(metrics.descent), reference.fDescent);
  EXPECT_FLOAT_EQ(metrics.x_height, reference.fXHeight);
  EXPECT_TRUE(metrics.x_height_available);
  EXPECT_FLOAT_EQ(metrics.top, reference.fTop);
  EXPECT_FLOAT_EQ(metrics.bottom, reference.fBottom);

  // Identity is unavailable: no resolved typeface handle is exposed, and the
  // requested family/weight/slant must not be echoed as the actual font.
  EXPECT_FALSE(metrics.identity_available);
  EXPECT_FALSE(metrics.family_resolved);
  EXPECT_TRUE(metrics.font_family.empty());
  EXPECT_EQ(metrics.typeface_id, 0u);
  EXPECT_EQ(metrics.font_weight, 0);
  EXPECT_EQ(metrics.font_slant, 0);
}

}  // namespace
}  // namespace txt

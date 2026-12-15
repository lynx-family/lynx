// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "core/renderer/css/css_fragment.h"

#include <thread>
#include <vector>

#include "base/include/value/byte_array.h"
#include "core/renderer/css/shared_css_fragment.h"
#include "core/template_bundle/lynx_template_bundle.h"
#include "core/template_bundle/template_codec/binary_decoder/template_binary_reader.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace test {

class CSSFragmentTest : public ::testing::Test {
 protected:
  CSSFragmentTest() {}
  ~CSSFragmentTest() {}

  // Byte array containing a fragment ID, dependency count and rule count.
  static std::vector<uint8_t> SheetData() {
    return {lepus::Value_ByteArray, 3, 0, 0, 0};
  }

  static void DecodeSheet(LynxBinaryReader& reader, bool variables = true) {
    auto header = lepus::Value(lepus::Dictionary::Create());
    header.SetProperty(
        "encoding",
        lepus::Value(static_cast<int>(CustomSectionEncodingType::CSS)));
    CustomSectionRoute route{};
    route.custom_section_headers.emplace(
        "sheet",
        CustomSectionHeader(
            header, {0, static_cast<uint32_t>(reader.GetStream()->size())}));

    auto& bundle = reader.template_bundle();
    bundle.compile_options_.target_sdk_version_ = "3.2";
    bundle.compile_options_.enable_css_selector_ = true;
    bundle.compile_options_.enable_css_invalidation_ = true;
    bundle.compile_options_.enable_css_variable_ = variables;
    reader.page_configs_ = std::make_shared<PageConfig>();
    reader.page_configs_->SetEnableCSSRule(true);
    ASSERT_TRUE(reader.DecodeCustomSectionsByRoute(route));
    ASSERT_TRUE(reader.DidDecodeTemplate());
    ASSERT_TRUE(bundle.GetCustomSection("sheet").IsByteArray());
  }
};

TEST_F(CSSFragmentTest, PreparedStyleSheetHasOneOwnerAcrossBundleCopies) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(
      SheetData(), /*predecode_external_style_sheets=*/true);
  DecodeSheet(reader);
  auto bundle = reader.GetTemplateBundle();
  ASSERT_TRUE(bundle.runtime_style_sheets_);
  const auto source = bundle.GetCustomSection("sheet");
  auto& sheet = bundle.runtime_style_sheets_->at("sheet");
  auto* prepared = sheet.fragment.get();
  ASSERT_NE(prepared, nullptr);
  EXPECT_TRUE(prepared->enable_css_rule());

  auto copy = bundle;
  const auto replacement =
      lepus::Value(lepus::ByteArray::Create(std::make_unique<uint8_t[]>(3), 3));
  EXPECT_TRUE(copy.LoadRuntimeStyleSheet("sheet", replacement, true));
  EXPECT_TRUE(copy.LoadRuntimeStyleSheet("sheet", source, false));
  EXPECT_EQ(sheet.fragment.get(), prepared);

  std::unique_ptr<SharedCSSFragment> first;
  std::thread worker(
      [&] { first = copy.LoadRuntimeStyleSheet("sheet", source, true); });
  auto second = bundle.LoadRuntimeStyleSheet("sheet", source, true);
  worker.join();
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_NE(first.get(), second.get());
  EXPECT_NE(first.get() == prepared, second.get() == prepared);
  EXPECT_FALSE(sheet.fragment);
}

TEST_F(CSSFragmentTest, ExternalStyleSheetsLoadOnDemandByDefault) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
  DecodeSheet(reader);
  auto bundle = reader.GetTemplateBundle();
  EXPECT_FALSE(bundle.runtime_style_sheets_);
  EXPECT_TRUE(bundle.LoadRuntimeStyleSheet(
      "sheet", bundle.GetCustomSection("sheet"), true));
}

TEST_F(CSSFragmentTest, LazyAndSkippedSheetsLoadOnDemand) {
  TemplateBinaryReader lazy(
      std::make_unique<lepus::ByteArrayInputStream>(SheetData()));
  auto skipped = LynxBinaryReader::CreateLynxBinaryReader(
      SheetData(), /*predecode_external_style_sheets=*/true);
  skipped.SetSkipCSSDecode(true);
  for (auto* reader : {static_cast<LynxBinaryReader*>(&lazy), &skipped}) {
    DecodeSheet(*reader);
    auto& bundle = reader->template_bundle();
    EXPECT_FALSE(bundle.runtime_style_sheets_);
    EXPECT_TRUE(bundle.LoadRuntimeStyleSheet(
        "sheet", bundle.GetCustomSection("sheet"), true));
  }
}

TEST_F(CSSFragmentTest, RuntimeStyleSheetRejectsDetachedSource) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(
      SheetData(), /*predecode_external_style_sheets=*/true);
  DecodeSheet(reader);
  auto bundle = reader.GetTemplateBundle();
  const auto source = bundle.GetCustomSection("sheet");
  ASSERT_TRUE(bundle.runtime_style_sheets_);
  ASSERT_TRUE(bundle.runtime_style_sheets_->at("sheet").fragment);
  source.ByteArray()->MovePtr();
  EXPECT_FALSE(bundle.LoadRuntimeStyleSheet("sheet", source, true));
  EXPECT_FALSE(bundle.LoadRuntimeStyleSheet("sheet", source, false));
  EXPECT_TRUE(bundle.runtime_style_sheets_->at("sheet").available.load());
}

TEST_F(CSSFragmentTest, RuntimeStyleSheetWithoutVariablesWorksInEitherMode) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(
      SheetData(), /*predecode_external_style_sheets=*/true);
  DecodeSheet(reader, false);
  auto bundle = reader.GetTemplateBundle();
  ASSERT_TRUE(bundle.runtime_style_sheets_);
  auto& sheet = bundle.runtime_style_sheets_->at("sheet");
  const auto source = bundle.GetCustomSection("sheet");
  auto* prepared = sheet.fragment.get();
  ASSERT_TRUE(prepared);
  auto loaded = bundle.LoadRuntimeStyleSheet("sheet", source, false);
  EXPECT_EQ(loaded.get(), prepared);
  EXPECT_FALSE(sheet.fragment);
  EXPECT_TRUE(bundle.LoadRuntimeStyleSheet("sheet", source, true));
}

TEST_F(CSSFragmentTest, TestGetFontFaceRule) {
  SharedCSSFragment fragment(0, {}, {}, {}, {});

  const auto& font_face_token_map = fragment.GetFontFaceRuleMap();
  EXPECT_TRUE(font_face_token_map.empty());

  const auto& font_face_rule = fragment.GetFontFaceRule("test");
  EXPECT_TRUE(font_face_rule.empty());
}

}  // namespace test
}  // namespace tasm
}  // namespace lynx

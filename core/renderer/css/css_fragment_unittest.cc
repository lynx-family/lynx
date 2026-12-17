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

  void SetUp() override {}

  void TearDown() override {}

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
    reader.compile_options_ = bundle.compile_options_;
    reader.compile_options_.enable_css_rule_ = true;
    ASSERT_TRUE(reader.DecodeCustomSectionsByRoute(route));
    ASSERT_TRUE(reader.DidDecodeTemplate());
    ASSERT_TRUE(bundle.GetCustomSection("sheet").IsByteArray());
  }
};

TEST_F(CSSFragmentTest, PreparedStyleSheetHasOneOwnerAcrossBundleCopies) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
  reader.SetPredecodeExternalStyleSheets(true);
  DecodeSheet(reader);
  auto bundle = reader.GetTemplateBundle();
  ASSERT_TRUE(bundle.runtime_style_sheets_);
  const auto source = bundle.GetCustomSection("sheet");
  auto& sheet = bundle.runtime_style_sheets_->sheets.at("sheet");
  auto* prepared = sheet.fragment.get();
  ASSERT_NE(prepared, nullptr);
  EXPECT_TRUE(prepared->enable_css_rule());

  auto copy = bundle;
  const auto replacement =
      lepus::Value(lepus::ByteArray::Create(std::make_unique<uint8_t[]>(3), 3));
  EXPECT_FALSE(copy.TakePreparedStyleSheet("sheet", replacement, true));
  EXPECT_FALSE(copy.TakePreparedStyleSheet("missing", source, true));
  EXPECT_TRUE(bundle.HasPreparedStyleSheets());

  std::unique_ptr<SharedCSSFragment> first;
  std::thread worker(
      [&] { first = copy.TakePreparedStyleSheet("sheet", source, false); });
  auto second = bundle.TakePreparedStyleSheet("sheet", source, true);
  worker.join();
  EXPECT_NE(bool(first), bool(second));
  EXPECT_EQ(first ? first.get() : second.get(), prepared);
  EXPECT_FALSE(sheet.fragment);
  EXPECT_FALSE(bundle.HasPreparedStyleSheets());
  EXPECT_FALSE(copy.HasPreparedStyleSheets());
  EXPECT_FALSE(copy.TakePreparedStyleSheet("sheet", source, true));
}

TEST_F(CSSFragmentTest, SkipPredecodeByDefaultOrWhenSkippingCSS) {
  auto defaults = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
  auto disabled = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
  disabled.SetPredecodeExternalStyleSheets(false);
  auto skipped = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
  skipped.SetPredecodeExternalStyleSheets(true);
  skipped.SetSkipCSSDecode(true);
  TemplateBinaryReader lazy(
      std::make_unique<lepus::ByteArrayInputStream>(SheetData()));
  for (auto* reader : {&defaults, &disabled, &skipped,
                       static_cast<LynxBinaryReader*>(&lazy)}) {
    DecodeSheet(*reader);
    auto& bundle = reader->template_bundle();
    EXPECT_FALSE(bundle.runtime_style_sheets_);
    EXPECT_FALSE(bundle.HasPreparedStyleSheets());
    auto bytes = bundle.GetCustomSection("sheet").ByteArray();
    EXPECT_EQ(bytes->GetLength(), 3u);
    EXPECT_NE(bytes->GetPtr(), nullptr);
  }
}

TEST_F(CSSFragmentTest, EmptySourceDoesNotCountAsPrepared) {
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(
      std::vector<uint8_t>{lepus::Value_ByteArray, 0});
  reader.SetPredecodeExternalStyleSheets(true);
  DecodeSheet(reader);
  EXPECT_FALSE(reader.template_bundle().HasPreparedStyleSheets());
}

TEST_F(CSSFragmentTest, SheetWithoutVariablesRequiresLiveSource) {
  for (bool detached : {false, true}) {
    auto reader = LynxBinaryReader::CreateLynxBinaryReader(SheetData());
    reader.SetPredecodeExternalStyleSheets(true);
    DecodeSheet(reader, false);
    auto bundle = reader.GetTemplateBundle();
    auto source = bundle.GetCustomSection("sheet");
    if (detached) {
      source.ByteArray()->MovePtr();
    }
    // Without variables, either inline mode can reuse the live source.
    EXPECT_EQ(bool(bundle.TakePreparedStyleSheet("sheet", source, false)),
              !detached);
    EXPECT_FALSE(bundle.TakePreparedStyleSheet("sheet", source, true));
  }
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

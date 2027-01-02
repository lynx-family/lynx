// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <any>
#include <sstream>
#include <vector>

#define private public
#define protected public

#include "core/renderer/css/unit_handler.h"
#include "core/services/event_report/event_tracker.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_config_decoder_unittest.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_reader.h"
#include "core/template_bundle/template_codec/generator/page_config_compile_options_helper.h"
#include "template_bundle/template_codec/binary_decoder/lynx_config_auto_gen.h"

namespace lynx {
namespace tasm {
namespace report {
namespace test {

void GetEventParams(MoveOnlyEvent& event, int event_depth) {
  auto& event_builders = EventTracker::Instance()->tracker_event_builder_stack_;
  ASSERT_GE(event_builders.size(), static_cast<size_t>(event_depth));
  event_builders[event_builders.size() - event_depth](event);
  for (int i = 0; i < event_depth; ++i) {
    event_builders.pop_back();
  }
}

}  // namespace test
}  // namespace report
namespace test {

namespace {

class ScopedGlobalFeatureSwitchStatisticEnv {
 public:
  ScopedGlobalFeatureSwitchStatisticEnv() : env_(LynxEnv::GetInstance()) {
    std::lock_guard<std::recursive_mutex> lock(env_.external_env_mutex_);
    auto it = env_.external_env_map_.find(
        LynxEnv::Key::ENABLE_GLOBAL_FEATURE_SWITCH_STATISTIC);
    if (it != env_.external_env_map_.end()) {
      has_old_value_ = true;
      old_value_ = it->second;
    }
    env_.external_env_map_
        [LynxEnv::Key::ENABLE_GLOBAL_FEATURE_SWITCH_STATISTIC] =
        LynxEnv::kLocalEnvValueTrue;
  }

  ~ScopedGlobalFeatureSwitchStatisticEnv() {
    std::lock_guard<std::recursive_mutex> lock(env_.external_env_mutex_);
    if (has_old_value_) {
      env_.external_env_map_
          [LynxEnv::Key::ENABLE_GLOBAL_FEATURE_SWITCH_STATISTIC] = old_value_;
      return;
    }
    env_.external_env_map_.erase(
        LynxEnv::Key::ENABLE_GLOBAL_FEATURE_SWITCH_STATISTIC);
  }

 private:
  LynxEnv& env_;
  bool has_old_value_{false};
  std::string old_value_{};
};

}  // namespace

TEST_F(LynxBinaryConfigDecoderTest,
       LayoutOnlyTransitionOrderFixDefaultsForExistingTemplates) {
  EXPECT_TRUE(page_config_->GetEnableLayoutOnlyTransitionOrderFix());
  for (const auto& template_info :
       {lepus::Value(), lepus::Value(lepus::Dictionary::Create())}) {
    auto reader =
        LynxBinaryReader::CreateLynxBinaryReader(std::vector<uint8_t>{});
    reader.template_info_ = template_info;
    ASSERT_TRUE(reader.DidDecodeHeader());
    reader.EnsurePageConfig();
    EXPECT_TRUE(reader.page_configs_->GetEnableLayoutOnlyTransitionOrderFix());
  }
}

TEST_F(LynxBinaryConfigDecoderTest,
       LayoutOnlyTransitionOrderFixReadsTemplateMetadata) {
  for (bool enabled : {false, true}) {
    SCOPED_TRACE(enabled);
    auto reader =
        LynxBinaryReader::CreateLynxBinaryReader(std::vector<uint8_t>{});
    reader.template_info_ = lepus::Value(lepus::Dictionary::Create());
    reader.template_info_.SetProperty("enableLayoutOnlyTransitionOrderFix",
                                      lepus::Value(enabled));
    ASSERT_TRUE(reader.DidDecodeHeader());
    EXPECT_EQ(reader.page_configs_->GetEnableLayoutOnlyTransitionOrderFix(),
              enabled);
    // Decoding the page config must preserve the compiler option.
    reader.config_decoder_->DecodePageConfig("{}", reader.page_configs_);
    EXPECT_EQ(reader.page_configs_->GetEnableLayoutOnlyTransitionOrderFix(),
              enabled);
  }
}

TEST_F(LynxBinaryConfigDecoderTest, RejectsMalformedOrNonObjectPageConfig) {
  for (const std::string json : {"{", "[]", "null"}) {
    SCOPED_TRACE(json);
    EXPECT_FALSE(config_decoder_->DecodePageConfig(json, page_config_));
  }
}

TEST_F(LynxBinaryConfigDecoderTest, ReadPipelineSchedulerConfig) {
  EXPECT_FALSE(page_config_->GetEnableParallelParseElementTemplate());
  config_decoder_->DecodePageConfig("{\n  \"pipelineSchedulerConfig\" : 1\n}",
                                    page_config_);
  EXPECT_TRUE(page_config_->GetEnableParallelParseElementTemplate());
}

TEST_F(LynxBinaryConfigDecoderTest, ReadEnableAsyncResolveSubtree) {
  EXPECT_FALSE(page_config_->GetEnableAsyncResolveSubtree() ==
               TernaryBool::TRUE_VALUE);
  config_decoder_->DecodePageConfig(
      "{\n  \"enableAsyncResolveSubtree\" : true\n}", page_config_);
  EXPECT_TRUE(page_config_->GetEnableAsyncResolveSubtree() ==
              TernaryBool::TRUE_VALUE);
}

TEST_F(LynxBinaryConfigDecoderTest, ReadEnableParseIntFlex) {
  EXPECT_FALSE(page_config_->GetEnableParseIntFlex());
  EXPECT_FALSE(page_config_->GetCSSParserConfigs().enable_parse_int_flex);
  config_decoder_->DecodePageConfig("{\n  \"enableParseIntFlex\" : true\n}",
                                    page_config_);
  EXPECT_TRUE(page_config_->GetEnableParseIntFlex());
  EXPECT_TRUE(page_config_->GetCSSParserConfigs().enable_parse_int_flex);
}

TEST_F(LynxBinaryConfigDecoderTest,
       ParseIntFlexDisabledKeepsLegacyFlexParsing) {
  auto id = CSSPropertyID::kPropertyIDFlex;
  auto impl = lepus::Value(2);
  StyleMap output;

  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_TRUE(ret);
  EXPECT_EQ(output.size(), 3);
  EXPECT_TRUE(output[kPropertyIDFlexGrow].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexGrow].AsNumber(), 0);
  EXPECT_TRUE(output[kPropertyIDFlexShrink].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexShrink].AsNumber(), 1);
  EXPECT_TRUE(output[kPropertyIDFlexBasis].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexBasis].AsNumber(), 0);
}

TEST_F(LynxBinaryConfigDecoderTest, EnableParseIntFlexAffectsFlexParsing) {
  auto id = CSSPropertyID::kPropertyIDFlex;
  auto impl = lepus::Value(2);
  StyleMap output;

  config_decoder_->DecodePageConfig("{\n  \"enableParseIntFlex\" : true\n}",
                                    page_config_);
  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_TRUE(ret);
  EXPECT_EQ(output.size(), 3);
  EXPECT_TRUE(output[kPropertyIDFlexGrow].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexGrow].AsNumber(), 2);
  EXPECT_TRUE(output[kPropertyIDFlexShrink].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexShrink].AsNumber(), 1);
  EXPECT_TRUE(output[kPropertyIDFlexBasis].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexBasis].AsNumber(), 0);
}

TEST_F(LynxBinaryConfigDecoderTest, ReadEnableFlexBasisZeroPercent) {
  EXPECT_FALSE(page_config_->GetEnableFlexBasisZeroPercent());
  EXPECT_FALSE(
      page_config_->GetCSSParserConfigs().enable_flex_basis_zero_percent);
  config_decoder_->DecodePageConfig(
      "{\n  \"enableFlexBasisZeroPercent\" : true\n}", page_config_);
  EXPECT_TRUE(page_config_->GetEnableFlexBasisZeroPercent());
  EXPECT_TRUE(
      page_config_->GetCSSParserConfigs().enable_flex_basis_zero_percent);
}

TEST_F(LynxBinaryConfigDecoderTest,
       FlexBasisZeroPercentDisabledKeepsDefaultBehavior) {
  auto id = CSSPropertyID::kPropertyIDFlex;
  auto impl = lepus::Value(1);
  StyleMap output;

  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_TRUE(ret);
  EXPECT_EQ(output.size(), 3);
  EXPECT_TRUE(output[kPropertyIDFlexBasis].IsNumber());
  EXPECT_EQ(output[kPropertyIDFlexBasis].GetPattern(), CSSValuePattern::NUMBER);
  EXPECT_EQ(output[kPropertyIDFlexBasis].AsNumber(), 0);
}

TEST_F(LynxBinaryConfigDecoderTest,
       EnableFlexBasisZeroPercentUsesPercentPattern) {
  auto id = CSSPropertyID::kPropertyIDFlex;
  auto impl = lepus::Value(1);
  StyleMap output;

  config_decoder_->DecodePageConfig(
      "{\n  \"enableFlexBasisZeroPercent\" : true\n}", page_config_);
  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_TRUE(ret);
  EXPECT_EQ(output.size(), 3);
  EXPECT_EQ(output[kPropertyIDFlexBasis].GetPattern(),
            CSSValuePattern::PERCENT);
  EXPECT_EQ(output[kPropertyIDFlexBasis].AsNumber(), 0);
}

TEST_F(LynxBinaryConfigDecoderTest, WebBackgroundAndMaskParsing) {
  struct Case {
    const char* version;
    const char* json;
    bool enabled;
  };
  const Case cases[] = {
      {"4.6.9", "{}", false},
      {"4.7", "{}", true},
      {"4.10", "{}", true},
      {"4.6", R"({"enableWebBackgroundAndMaskParsing":true})", true},
      {"4.7", R"({"enableWebBackgroundAndMaskParsing":false})", false},
      {"4.7", R"({"enableWebBackgroundAndMaskParsing":"false"})", true},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.version);
    SCOPED_TRACE(test.json);
    CompileOptions options;
    options.target_sdk_version_ = test.version;
    ApplyPageConfigDerivedCompileOptions(options, test.json);
    const auto encoded =
        CSSParserConfigs::GetCSSParserConfigsByComplierOptions(options);
    EXPECT_EQ(encoded.enable_web_background_and_mask_parsing, test.enabled);

    CompileOptions decoded;
    LynxBinaryConfigDecoder decoder(decoded, test.version, true, true);
    auto page = std::make_shared<PageConfig>();
    ASSERT_TRUE(decoder.DecodePageConfig(test.json, page));
    EXPECT_EQ(page->GetEnableWebBackgroundAndMaskParsing(), test.enabled);
    EXPECT_EQ(
        page->GetCSSParserConfigs().enable_web_background_and_mask_parsing,
        test.enabled);
    EXPECT_EQ(decoded.enable_web_background_and_mask_parsing_, test.enabled);
  }
}

TEST_F(LynxBinaryConfigDecoderTest, ReadEnableGridPlacementShorthands) {
  EXPECT_FALSE(page_config_->GetEnableGridPlacementShorthands());
  EXPECT_FALSE(
      page_config_->GetCSSParserConfigs().enable_grid_placement_shorthands);
  config_decoder_->DecodePageConfig(
      "{\n  \"enableGridPlacementShorthands\" : true\n}", page_config_);
  EXPECT_TRUE(page_config_->GetEnableGridPlacementShorthands());
  EXPECT_TRUE(
      page_config_->GetCSSParserConfigs().enable_grid_placement_shorthands);
}

TEST_F(LynxBinaryConfigDecoderTest,
       GridPlacementShorthandsDisabledKeepsDefaultBehavior) {
  auto id = CSSPropertyID::kPropertyIDGridColumn;
  auto impl = lepus::Value("1 / 4");
  StyleMap output;

  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_FALSE(ret);
  EXPECT_TRUE(output.empty());
}

TEST_F(LynxBinaryConfigDecoderTest,
       EnableGridPlacementShorthandsUsesShorthandHandler) {
  auto id = CSSPropertyID::kPropertyIDGridColumn;
  auto impl = lepus::Value("1 / 4");
  StyleMap output;

  config_decoder_->DecodePageConfig(
      "{\n  \"enableGridPlacementShorthands\" : true\n}", page_config_);
  auto ret = UnitHandler::Process(id, impl, output,
                                  page_config_->GetCSSParserConfigs());
  EXPECT_TRUE(ret);
  EXPECT_EQ(output.size(), static_cast<size_t>(2));
  EXPECT_TRUE(output[kPropertyIDGridColumnStart].IsNumber());
  EXPECT_EQ(output[kPropertyIDGridColumnStart].AsNumber(), 1);
  EXPECT_TRUE(output[kPropertyIDGridColumnEnd].IsNumber());
  EXPECT_EQ(output[kPropertyIDGridColumnEnd].AsNumber(), 4);
}

TEST_F(LynxBinaryConfigDecoderTest, EnableLayoutOnlyEventThrough) {
  EXPECT_FALSE(page_config_->GetEnableLayoutOnlyEventThrough());

  config_decoder_->DecodePageConfig(
      "{\n  \"enableLayoutOnlyEventThrough\" : true\n}", page_config_);

  EXPECT_TRUE(page_config_->GetEnableLayoutOnlyEventThrough());
}

TEST_F(LynxBinaryConfigDecoderTest, EnableEventThroughInheritFromPage) {
  EXPECT_FALSE(page_config_->GetEnableEventThroughInheritFromPage());

  config_decoder_->DecodePageConfig(
      "{\n  \"enableEventThroughInheritFromPage\" : true\n}", page_config_);

  EXPECT_TRUE(page_config_->GetEnableEventThroughInheritFromPage());
}

TEST_F(LynxBinaryConfigDecoderTest, ReadDebugMetadataUrl) {
  config_decoder_->DecodePageConfig(
      "{\n  \"debugMetadataUrl\" : \"https://example.com/debug-info.json\"\n}",
      page_config_);
  EXPECT_EQ(page_config_->GetDebugMetadataUrl(),
            "https://example.com/debug-info.json");
}

TEST_F(LynxBinaryConfigDecoderTest, ReadEnableFSP) {
  EXPECT_EQ(page_config_->GetEnableFSP(), TernaryBool::UNDEFINE_VALUE);

  config_decoder_->DecodePageConfig("{\n  \"enableFSP\" : true\n}",
                                    page_config_);
  EXPECT_EQ(page_config_->GetEnableFSP(), TernaryBool::TRUE_VALUE);

  config_decoder_->DecodePageConfig("{\n  \"enableFSP\" : false\n}",
                                    page_config_);
  EXPECT_EQ(page_config_->GetEnableFSP(), TernaryBool::FALSE_VALUE);
}

TEST_F(LynxBinaryConfigDecoderTest,
       NativeEnableFSPOnlyFillsUndefinedPageConfig) {
  page_config_->DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableFSP\" : true\n}");
  EXPECT_EQ(page_config_->GetEnableFSP(), TernaryBool::TRUE_VALUE);

  page_config_->SetEnableFSP(TernaryBool::FALSE_VALUE);
  page_config_->DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableFSP\" : true\n}");
  EXPECT_EQ(page_config_->GetEnableFSP(), TernaryBool::FALSE_VALUE);
}

TEST_F(LynxBinaryConfigDecoderTest, NativeDisableQuickTracingGC) {
  EXPECT_FALSE(page_config_->GetDisableQuickTracingGC());

  page_config_->DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"disableQuickTracingGC\" : true\n}");
  EXPECT_TRUE(page_config_->GetDisableQuickTracingGC());

  auto second_page_config = std::make_shared<PageConfig>();
  second_page_config->SetDisableQuickTracingGC(true);
  second_page_config->DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"disableQuickTracingGC\" : false\n}");
  EXPECT_FALSE(second_page_config->GetDisableQuickTracingGC());

  page_config_->DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"disableQuickTracingGC\" : \"true\"\n}");
  EXPECT_TRUE(page_config_->GetDisableQuickTracingGC());
}

TEST_F(LynxBinaryConfigDecoderTest,
       ReportGlobalFeatureSwitchReportsOriginalConfigString) {
  ScopedGlobalFeatureSwitchStatisticEnv scoped_env;
  const std::string config_str =
      "{\n  \"enableAsyncDisplay\": true,\n  \"enableEventThrough\": false\n}";

  config_decoder_->ReportGlobalFeatureSwitch(config_str);

  report::MoveOnlyEvent event;
  report::test::GetEventParams(event, 1);

  EXPECT_EQ(event.GetName(), "lynxsdk_global_feature_switch_statistic");
  const auto props = event.GetPropsAsMap();
  ASSERT_EQ(props.size(), 1u);
  EXPECT_EQ(props.at("config_str").GetStringValue(), config_str);
}

TEST_F(LynxBinaryConfigDecoderTest, CompileOptionsPropagatesDerivedCSSFlags) {
  tasm::CompileOptions options;
  EXPECT_FALSE(options.enable_parse_int_flex_);
  EXPECT_FALSE(options.enable_flex_basis_zero_percent_);
  EXPECT_FALSE(options.enable_grid_placement_shorthands_);

  auto decoder =
      std::make_unique<LynxBinaryConfigDecoder>(options, "3.2", true, false);

  decoder->DecodePageConfig(
      "{\n"
      "  \"enableParseIntFlex\": true,\n"
      "  \"enableFlexBasisZeroPercent\": true,\n"
      "  \"enableGridPlacementShorthands\": true\n"
      "}",
      page_config_);

  EXPECT_TRUE(options.enable_parse_int_flex_);
  EXPECT_TRUE(options.enable_flex_basis_zero_percent_);
  EXPECT_TRUE(options.enable_grid_placement_shorthands_);
}

}  // namespace test
}  // namespace tasm
}  // namespace lynx

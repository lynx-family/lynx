// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "core/public/page_options.h"
#include "core/renderer/utils/lynx_trail_hub.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_config_decoder.h"
#include "core/template_bundle/template_codec/binary_decoder/page_config.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace test {

/**
 * 1. if target config has not been set,
 * GetValue() shoule be equal to expect_default_value;
 * 2. if target config has been set to true,
 * GetValue() shoule be equal to expect_true_value;
 * 3. if target config has been set to false,
 * GetValue() shoule be equal to expect_false_value.
 */
#define CHECK_CONFIG_VALUE(func_name, expect_default_value, expect_true_value, \
                           expect_false_value)                                 \
  PageConfig page_config;                                                      \
  EXPECT_EQ(expect_default_value, page_config.Get##func_name());               \
  page_config.Set##func_name(TernaryBool::TRUE_VALUE);                         \
  EXPECT_EQ(expect_true_value, page_config.Get##func_name());                  \
  page_config.Set##func_name(TernaryBool::FALSE_VALUE);                        \
  EXPECT_EQ(expect_false_value, page_config.Get##func_name());

TEST(PageConfigTest, SchedulerReportingKeepsTemplateFlagSeparateFromOverrides) {
  PageConfig config;
  config.SetEnableParallelElement(false);
  config.SetPipelineSchedulerConfig(kEnableParallelElementMask);
  EXPECT_FALSE(config.GetTemplateEnableParallelElement());
  EXPECT_TRUE(config.GetEnableParallelElement());
  config.SetEnableParallelElement(true);
  config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\"pipelineSchedulerConfig\":131072}");
  EXPECT_TRUE(config.GetTemplateEnableParallelElement());
  EXPECT_FALSE(config.GetEnableParallelElement());
  EXPECT_EQ(config.GetPipelineSchedulerConfig(), kDisableParallelElementMask);
}

TEST(PageConfigTest,
     SchedulerReportingRetainsExternalValueAcrossExplicitOverride) {
  auto& env = LynxEnv::GetInstance();
  const auto key = LynxEnv::Key::ENABLE_LEVEL_ORDER_TRAVERSING;
  auto previous = env.external_env_map_.find(key);
  std::optional<std::string> previous_value;
  if (previous != env.external_env_map_.end()) {
    previous_value = previous->second;
  }
  env.external_env_map_[key] = "true";
  PageConfig config;
  config.SetPipelineSchedulerConfig(kDisableParallelElementLevelOrderMask);
  EXPECT_TRUE(config.GetLevelOrderTraversingEnv());
  EXPECT_FALSE(config.GetEnableLevelOrderTraversing());
  env.external_env_map_[key] = "false";
  EXPECT_TRUE(config.GetLevelOrderTraversingEnv());
  EXPECT_FALSE(config.GetEnableLevelOrderTraversing());
  PageConfig new_config;
  EXPECT_FALSE(new_config.GetLevelOrderTraversingEnv());
  if (previous_value) {
    env.external_env_map_[key] = *previous_value;
  } else {
    env.external_env_map_.erase(key);
  }
}

TEST(PageConfigTest, EnableParallelParseElementTemplate) {
  PageConfig page_config;
  EXPECT_FALSE(page_config.GetEnableParallelParseElementTemplate());

  page_config.pipeline_scheduler_config_ = 1;
  EXPECT_TRUE(page_config.GetEnableParallelParseElementTemplate());
}

TEST(PageConfigTest, EnableUseContextPool) {
  CHECK_CONFIG_VALUE(EnableUseContextPool, true, true, false);
}

TEST(PageConfigTest, IntersectionObserverInitialRatioCompatibility) {
  auto config = std::make_shared<PageConfig>();
  EXPECT_FALSE(
      config->GetEnableIntersectionObserverInitialRatioCompatibility());
  for (bool enabled : {true, false}) {
    rapidjson::Document doc;
    doc.Parse(
        enabled
            ? "{\"enableIntersectionObserverInitialRatioCompatibility\":true}"
            : "{\"enableIntersectionObserverInitialRatioCompatibility\":"
              "false}");
    LynxConfigDecoder::DecodePageConfig(config, doc, "");
    EXPECT_EQ(config->GetEnableIntersectionObserverInitialRatioCompatibility(),
              enabled);
  }
}

TEST(PageConfigTest, UnifiedGestureHandlerPageOverride) {
  auto config = std::make_shared<PageConfig>();
  rapidjson::Document defaults;
  defaults.Parse("{}");
  LynxConfigDecoder::DecodePageConfig(config, defaults, "");
  EXPECT_TRUE(config->GetEnableUnifiedGestureHandler());

  rapidjson::Document disabled;
  disabled.Parse(R"({"enableUnifiedGestureHandler":false})");
  LynxConfigDecoder::DecodePageConfig(config, disabled, "");
  EXPECT_FALSE(config->GetEnableUnifiedGestureHandler());

  rapidjson::Document enabled;
  enabled.Parse(R"({"enableUnifiedGestureHandler":true})");
  LynxConfigDecoder::DecodePageConfig(config, enabled, "");
  EXPECT_TRUE(config->GetEnableUnifiedGestureHandler());
}

TEST(PageConfigTest, UnifiedGestureHandlerReadsUpdatedSettings) {
  class GestureTrail final : public LynxTrailHub::TrailImpl {
   public:
    std::optional<std::string> value;

    std::optional<std::string> GetStringForTrailKey(
        const std::string& key) override {
      EXPECT_EQ(key, "enable_unified_gesture_handler");
      return value;
    }
  };

  auto& hub = LynxTrailHub::GetInstance();
  auto original = std::move(hub.impl_);
  auto trail = std::make_unique<GestureTrail>();
  auto* settings = trail.get();
  hub.impl_ = std::move(trail);
  auto& env = LynxEnv::GetInstance();

  EXPECT_TRUE(env.EnableUnifiedGestureHandler());
  settings->value = "false";
  EXPECT_FALSE(env.EnableUnifiedGestureHandler());
  settings->value = "true";
  EXPECT_TRUE(env.EnableUnifiedGestureHandler());
  settings->value = std::nullopt;
  EXPECT_TRUE(env.EnableUnifiedGestureHandler());
  hub.impl_ = std::move(original);
}

TEST(PageConfigTest, FetchBundleInCurrentThreadIsOptIn) {
  constexpr struct {
    const char* json;
    bool expected;
  } cases[] = {
      {"{}", false},
      {R"({"fetchBundleInCurrentThread":false})", false},
      {R"({"fetchBundleInCurrentThread":true})", true},
  };
  for (const auto& test_case : cases) {
    SCOPED_TRACE(test_case.json);
    rapidjson::Document doc;
    doc.Parse(test_case.json);
    auto config = std::make_shared<PageConfig>();
    LynxConfigDecoder::DecodePageConfig(config, doc, "");
    EXPECT_EQ(config->GetFetchBundleInCurrentThread(), test_case.expected);
  }
}

TEST(PageConfigTest, EnableFrameNativeData) {
  auto& env = LynxEnv::GetInstance();
  env.external_env_map_.erase(LynxEnv::Key::ENABLE_FRAME_NATIVE_DATA);

  rapidjson::Document empty_doc;
  empty_doc.Parse("{}");
  std::shared_ptr<PageConfig> default_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(default_config, empty_doc, "");
  EXPECT_FALSE(default_config->GetEnableFrameNativeData());

  env.external_env_map_[LynxEnv::Key::ENABLE_FRAME_NATIVE_DATA] = "true";
  std::shared_ptr<PageConfig> settings_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(settings_config, empty_doc, "");
  EXPECT_TRUE(settings_config->GetEnableFrameNativeData());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse("{\"enableFrameNativeData\": false}");
  std::shared_ptr<PageConfig> explicit_false_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(explicit_false_config->GetEnableFrameNativeData());

  env.external_env_map_.erase(LynxEnv::Key::ENABLE_FRAME_NATIVE_DATA);
}

TEST(PageConfigTest, EnableElementApiNewRegistration) {
  auto& env = LynxEnv::GetInstance();
  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_ELEMENT_API_NEW_REGISTRATION);

  rapidjson::Document empty_doc;
  empty_doc.Parse("{}");
  std::shared_ptr<PageConfig> default_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(default_config, empty_doc, "");
  EXPECT_FALSE(default_config->GetEnableElementApiNewRegistration());

  env.external_env_map_[LynxEnv::Key::ENABLE_ELEMENT_API_NEW_REGISTRATION] =
      "true";
  std::shared_ptr<PageConfig> settings_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(settings_config, empty_doc, "");
  EXPECT_TRUE(settings_config->GetEnableElementApiNewRegistration());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse("{\"enableElementApiNewRegistration\": false}");
  std::shared_ptr<PageConfig> explicit_false_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(explicit_false_config->GetEnableElementApiNewRegistration());

  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_ELEMENT_API_NEW_REGISTRATION);
}

TEST(PageConfigTest, EnableSimpleStyleNoPatchOptimization) {
  auto& env = LynxEnv::GetInstance();
  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_SIMPLE_STYLE_NO_PATCH_OPTIMIZATION);

  rapidjson::Document empty_doc;
  empty_doc.Parse("{}");
  auto default_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(default_config, empty_doc, "");
  EXPECT_FALSE(default_config->GetEnableSimpleStyleNoPatchOptimization());

  env.external_env_map_
      [LynxEnv::Key::ENABLE_SIMPLE_STYLE_NO_PATCH_OPTIMIZATION] = "true";
  auto settings_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(settings_config, empty_doc, "");
  EXPECT_TRUE(settings_config->GetEnableSimpleStyleNoPatchOptimization());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse("{\"enableSimpleStyleNoPatchOptimization\": false}");
  auto explicit_false_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(
      explicit_false_config->GetEnableSimpleStyleNoPatchOptimization());

  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_SIMPLE_STYLE_NO_PATCH_OPTIMIZATION);
}

TEST(PageConfigTest, EnableUnifyFixedOrderFix) {
  auto& env = LynxEnv::GetInstance();
  const auto key = LynxEnv::Key::ENABLE_UNIFY_FIXED_ORDER_FIX;
  auto previous = env.external_env_map_.find(key);
  std::optional<std::string> previous_value;
  if (previous != env.external_env_map_.end()) {
    previous_value = previous->second;
  }
  env.external_env_map_.erase(key);

  auto decode = [](const char* json) {
    rapidjson::Document doc;
    doc.Parse(json);
    auto config = std::make_shared<PageConfig>();
    LynxConfigDecoder::DecodePageConfig(config, doc, "");
    return config;
  };
  EXPECT_FALSE(PageConfig().GetEnableUnifyFixedOrderFix());
  EXPECT_FALSE(decode("{}")->GetEnableUnifyFixedOrderFix());

  env.external_env_map_[key] = "true";
  auto enabled = decode("{}");
  EXPECT_TRUE(enabled->GetEnableUnifyFixedOrderFix());
  EXPECT_FALSE(decode(R"({"enableUnifyFixedOrderFix":false})")
                   ->GetEnableUnifyFixedOrderFix());

  env.external_env_map_[key] = "false";
  EXPECT_FALSE(decode("{}")->GetEnableUnifyFixedOrderFix());
  EXPECT_TRUE(decode(R"({"enableUnifyFixedOrderFix":true})")
                  ->GetEnableUnifyFixedOrderFix());
  // Settings changes apply to the next load, not an already decoded page.
  EXPECT_TRUE(enabled->GetEnableUnifyFixedOrderFix());
  // Native JSON follows the same override semantics as
  // enableUnifyFixedBehavior.
  enabled->DecodePageConfigFromJsonStringWhileUndefined(
      R"({"enableUnifyFixedOrderFix":false})");
  EXPECT_FALSE(enabled->GetEnableUnifyFixedOrderFix());
  enabled->DecodePageConfigFromJsonStringWhileUndefined(
      R"({"enableUnifyFixedOrderFix":true})");
  EXPECT_TRUE(enabled->GetEnableUnifyFixedOrderFix());
  enabled->DecodePageConfigFromJsonStringWhileUndefined(
      R"({"enableUnifyFixedOrderFix":"false"})");
  EXPECT_TRUE(enabled->GetEnableUnifyFixedOrderFix());

  if (previous_value) {
    env.external_env_map_[key] = *previous_value;
  } else {
    env.external_env_map_.erase(key);
  }
}

TEST(PageConfigTest, EnableEventTargetInfoNodeIndex) {
  std::shared_ptr<PageConfig> page_config = std::make_shared<PageConfig>();
  EXPECT_FALSE(page_config->GetEnableEventTargetInfoNodeIndex());

  rapidjson::Document doc;
  doc.Parse("{\n  \"enableEventTargetInfoNodeIndex\" : true\n}");
  LynxConfigDecoder::DecodePageConfig(page_config, doc, "");
  EXPECT_TRUE(page_config->GetEnableEventTargetInfoNodeIndex());
}

TEST(PageConfigTest, EnableCurrentTargetTouchPosition) {
  std::shared_ptr<PageConfig> page_config = std::make_shared<PageConfig>();
  EXPECT_FALSE(page_config->GetEnableCurrentTargetTouchPosition());

  rapidjson::Document doc;
  doc.Parse("{\n  \"enableCurrentTargetTouchPosition\" : true\n}");
  LynxConfigDecoder::DecodePageConfig(page_config, doc, "");
  EXPECT_TRUE(page_config->GetEnableCurrentTargetTouchPosition());
}

TEST(PageConfigTest, EnableMouseDragScroll) {
  rapidjson::Document empty_doc;
  empty_doc.Parse(R"({})");

  std::shared_ptr<PageConfig> legacy_config = std::make_shared<PageConfig>();
  EXPECT_TRUE(legacy_config->GetEnableMouseDragScroll());
  LynxConfigDecoder::DecodePageConfig(legacy_config, empty_doc, "4.1");
  EXPECT_TRUE(legacy_config->GetEnableMouseDragScroll());

  std::shared_ptr<PageConfig> version_4_2_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(version_4_2_config, empty_doc, "4.2");
  EXPECT_TRUE(version_4_2_config->GetEnableMouseDragScroll());

  std::shared_ptr<PageConfig> fixed_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(fixed_config, empty_doc, "4.3");
  EXPECT_FALSE(fixed_config->GetEnableMouseDragScroll());

  rapidjson::Document explicit_doc;
  explicit_doc.Parse(R"({"enableMouseDragScroll":true})");
  std::shared_ptr<PageConfig> explicit_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_config, explicit_doc, "4.3");
  EXPECT_TRUE(explicit_config->GetEnableMouseDragScroll());
}

TEST(PageConfigTest, EnableFrontendCustomEventBubbleCompatible) {
  std::shared_ptr<PageConfig> default_config = std::make_shared<PageConfig>();
  EXPECT_TRUE(default_config->GetEnableFrontendCustomEventBubbleCompatible());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse(
      "{\n  \"enableFrontendCustomEventBubbleCompatible\" : false\n}");
  std::shared_ptr<PageConfig> explicit_false_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(
      explicit_false_config->GetEnableFrontendCustomEventBubbleCompatible());
}

TEST(PageConfigTest, EnableElementInvokeUIMethodPendingTask) {
  auto& env = LynxEnv::GetInstance();
  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_ELEMENT_INVOKE_UI_METHOD_PENDING_TASK);

  rapidjson::Document empty_doc;
  empty_doc.Parse("{}");
  std::shared_ptr<PageConfig> default_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(default_config, empty_doc, "");
  EXPECT_FALSE(default_config->GetEnableElementInvokeUIMethodPendingTask());

  env.external_env_map_
      [LynxEnv::Key::ENABLE_ELEMENT_INVOKE_UI_METHOD_PENDING_TASK] = "true";
  std::shared_ptr<PageConfig> settings_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(settings_config, empty_doc, "");
  EXPECT_TRUE(settings_config->GetEnableElementInvokeUIMethodPendingTask());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse(
      "{\"enableElementInvokeUIMethodPendingTask\": false}");
  std::shared_ptr<PageConfig> explicit_false_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(
      explicit_false_config->GetEnableElementInvokeUIMethodPendingTask());

  env.external_env_map_.erase(
      LynxEnv::Key::ENABLE_ELEMENT_INVOKE_UI_METHOD_PENDING_TASK);
}

TEST(PageConfigTest, EnableAutoNonFlatten) {
  auto& env = LynxEnv::GetInstance();
  env.external_env_map_.erase(LynxEnv::Key::ENABLE_AUTO_NON_FLATTEN);

  rapidjson::Document empty_doc;
  empty_doc.Parse("{}");
  std::shared_ptr<PageConfig> default_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(default_config, empty_doc, "");
  EXPECT_FALSE(default_config->GetEnableAutoNonFlatten());

  env.external_env_map_[LynxEnv::Key::ENABLE_AUTO_NON_FLATTEN] = "true";
  std::shared_ptr<PageConfig> settings_config = std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(settings_config, empty_doc, "");
  EXPECT_TRUE(settings_config->GetEnableAutoNonFlatten());

  rapidjson::Document explicit_false_doc;
  explicit_false_doc.Parse("{\"enableAutoNonFlatten\": false}");
  std::shared_ptr<PageConfig> explicit_false_config =
      std::make_shared<PageConfig>();
  LynxConfigDecoder::DecodePageConfig(explicit_false_config, explicit_false_doc,
                                      "");
  EXPECT_FALSE(explicit_false_config->GetEnableAutoNonFlatten());

  env.external_env_map_.erase(LynxEnv::Key::ENABLE_AUTO_NON_FLATTEN);
}

TEST(PageConfigTest, EnableComponentAsyncDecode) {
  CHECK_CONFIG_VALUE(EnableComponentAsyncDecode, false, true, false);
}

TEST(PageConfigTest, EnableSignalAPI0) {
  PageConfig page_config;
  EXPECT_EQ(page_config.GetEnableSignalAPIBoolValue(), false);
  EXPECT_EQ(page_config.GetEnableSignalAPI(), TernaryBool::UNDEFINE_VALUE);

  page_config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableSignalAPI\" : true\n}");
  EXPECT_EQ(page_config.GetEnableSignalAPIBoolValue(), true);
  EXPECT_EQ(page_config.GetEnableSignalAPI(), TernaryBool::TRUE_VALUE);
}

TEST(PageConfigTest, EnableSignalAPI1) {
  PageConfig page_config;
  EXPECT_EQ(page_config.GetEnableSignalAPIBoolValue(), false);
  EXPECT_EQ(page_config.GetEnableSignalAPI(), TernaryBool::UNDEFINE_VALUE);

  page_config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableSignalAPI\" : false\n}");
  EXPECT_EQ(page_config.GetEnableSignalAPIBoolValue(), false);
  EXPECT_EQ(page_config.GetEnableSignalAPI(), TernaryBool::FALSE_VALUE);
}

TEST(PageConfigTest, GetEnableParallelElement) {
  PageConfig page_config;
  page_config.pipeline_scheduler_config_ = 0;
  page_config.enable_parallel_element_ = false;
  EXPECT_EQ(page_config.GetEnableParallelElement(), false);

  page_config.pipeline_scheduler_config_ = 0;
  page_config.enable_parallel_element_ = true;
  EXPECT_EQ(page_config.GetEnableParallelElement(), true);

  page_config.pipeline_scheduler_config_ = 0;
  page_config.enable_parallel_element_ = false;
  page_config.enable_level_order_traversing_ = TernaryBool::TRUE_VALUE;
  EXPECT_EQ(page_config.GetEnableParallelElement(), true);

  page_config.pipeline_scheduler_config_ = 0;
  page_config.enable_parallel_element_ = true;
  page_config.enable_level_order_traversing_ = TernaryBool::FALSE_VALUE;
  EXPECT_EQ(page_config.GetEnableParallelElement(), true);

  page_config.pipeline_scheduler_config_ = kEnableParallelElementMask;
  page_config.enable_parallel_element_ = false;
  EXPECT_EQ(page_config.GetEnableParallelElement(), true);

  page_config.pipeline_scheduler_config_ = kEnableParallelElementMask;
  page_config.enable_parallel_element_ = true;
  EXPECT_EQ(page_config.GetEnableParallelElement(), true);

  page_config.pipeline_scheduler_config_ = kDisableParallelElementMask;
  page_config.enable_parallel_element_ = true;
  EXPECT_EQ(page_config.GetEnableParallelElement(), false);
}

TEST(PageConfigTest, GetEnableLevelOrderTraversing) {
  PageConfig page_config;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), false);

  page_config.enable_level_order_traversing_ = TernaryBool::UNDEFINE_VALUE;
  page_config.pipeline_scheduler_config_ = kEnableParallelElementLevelOrderMask;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), true);

  page_config.enable_level_order_traversing_ = TernaryBool::UNDEFINE_VALUE;
  page_config.pipeline_scheduler_config_ =
      kDisableParallelElementLevelOrderMask;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), false);

  LynxEnv::GetInstance()
      .external_env_map_[LynxEnv::Key::ENABLE_LEVEL_ORDER_TRAVERSING] = "true";
  page_config.level_order_traversing_env_.reset();
  page_config.enable_level_order_traversing_ = TernaryBool::UNDEFINE_VALUE;
  page_config.pipeline_scheduler_config_ =
      kDisableParallelElementLevelOrderMask;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), false);

  page_config.enable_level_order_traversing_ = TernaryBool::UNDEFINE_VALUE;
  page_config.pipeline_scheduler_config_ = 0;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), true);

  LynxEnv::GetInstance()
      .external_env_map_[LynxEnv::Key::ENABLE_LEVEL_ORDER_TRAVERSING] = "false";
  page_config.level_order_traversing_env_.reset();
  page_config.enable_level_order_traversing_ = TernaryBool::UNDEFINE_VALUE;
  page_config.pipeline_scheduler_config_ = 0;
  EXPECT_EQ(page_config.GetEnableLevelOrderTraversing(), false);
}

TEST(PageConfigTest, EnableReloadLifecycleFromHost) {
  PageConfig config;
  EXPECT_FALSE(config.GetEnableReloadLifecycle());
  config.DecodePageConfigFromJsonStringWhileUndefined(
      R"({"enableReloadLifecycle":true})");
  EXPECT_TRUE(config.GetEnableReloadLifecycle());

  PageConfig another_view;
  EXPECT_FALSE(another_view.GetEnableReloadLifecycle());
}

TEST(PageConfigTest, EnableNativeScheduleCreateViewAsync) {
  PageConfig page_config;
  EXPECT_EQ(page_config.GetEnableNativeScheduleCreateViewAsyncAsBool(), false);
  EXPECT_EQ(page_config.GetEnableNativeScheduleCreateViewAsync(),
            TernaryBool::UNDEFINE_VALUE);

  page_config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableNativeScheduleCreateViewAsync\" : false\n}");
  EXPECT_EQ(page_config.GetEnableNativeScheduleCreateViewAsyncAsBool(), false);
  EXPECT_EQ(page_config.GetEnableNativeScheduleCreateViewAsync(),
            TernaryBool::FALSE_VALUE);
}

TEST(PageConfigTest, EnableUnifiedPipeline) {
  PageConfig page_config;
  EXPECT_EQ(page_config.GetEnableUnifiedPipeline(),
            TernaryBool::UNDEFINE_VALUE);

  page_config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableNativeScheduleCreateViewAsync\" : false\n}");
  EXPECT_EQ(page_config.GetEnableUnifiedPipeline(),
            TernaryBool::UNDEFINE_VALUE);

  PageConfig page_config_0;
  page_config_0.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableUnifiedPipeline\" : true\n}");
  EXPECT_EQ(page_config_0.GetEnableUnifiedPipeline(), TernaryBool::TRUE_VALUE);

  PageConfig page_config_1;
  page_config_1.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableUnifiedPipeline\" : false\n}");
  EXPECT_EQ(page_config_1.GetEnableUnifiedPipeline(), TernaryBool::FALSE_VALUE);
}

TEST(PageConfigTest, EnableParseIntFlex) {
  PageConfig page_config;
  EXPECT_FALSE(page_config.GetEnableParseIntFlex());
  EXPECT_FALSE(page_config.GetCSSParserConfigs().enable_parse_int_flex);

  page_config.DecodePageConfigFromJsonStringWhileUndefined(
      "{\n  \"enableParseIntFlex\" : true\n}");
  EXPECT_FALSE(page_config.GetEnableParseIntFlex());
  EXPECT_FALSE(page_config.GetCSSParserConfigs().enable_parse_int_flex);
}

#undef CHECK_CONFIG_VALUE

TEST(PageOptionsTest, FragmentLayerRenderDoesNotImplyTextService) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::FRAGMENT_LAYER_RENDER);
  EXPECT_TRUE(options.IsLayoutInElementModeOn());
  EXPECT_FALSE(options.IsUsingTextService());

  options.SetEmbeddedMode(static_cast<EmbeddedMode>(
      EmbeddedMode::FRAGMENT_LAYER_RENDER | EmbeddedMode::USE_TEXT_SERVICE));
  EXPECT_TRUE(options.IsUsingTextService());
}

}  // namespace test
}  // namespace tasm
}  // namespace lynx

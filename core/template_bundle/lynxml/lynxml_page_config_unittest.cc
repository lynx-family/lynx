// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>

#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/ng/style/rule_set.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/template_bundle/lynx_template_bundle.h"
#include "core/template_bundle/lynxml/lynxml_style_parser.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace {

std::string DocumentWithAttributes(const std::string& attributes) {
  return "<!doctype lynx><lynx " + attributes +
         "><script thread=main>globalThis.loaded = true;</script></lynx>";
}

std::string DocumentWithConfig(const std::string& json) {
  return DocumentWithAttributes("engine-version=4.0 config='" + json + "'");
}

TEST(LynxMLPageConfigTest, AppliesExplicitConfig) {
  LynxTemplateBundle bundle;
  ASSERT_TRUE(bundle
                  .FromLynxML(DocumentWithConfig(R"({
    "enableAsyncRequestImage": true,
    "asyncRedirect": false,
    "enableTextRefactor": false
  })"),
                              "test.lynxml")
                  .empty());
  auto config = bundle.GetPageConfig();
  EXPECT_TRUE(config->GetEnableAsyncRequestImage());
  EXPECT_EQ(config->GetAsyncRedirectUrl(), TernaryBool::FALSE_VALUE);
  // Explicit values override version defaults.
  EXPECT_FALSE(config->GetEnableTextRefactor());
}

TEST(LynxMLPageConfigTest, AppliesVersionAndEnvironmentDefaults) {
  for (const std::string version : {"2.1", "4.0"}) {
    for (const std::string attributes : {"", "config='{}'"}) {
      SCOPED_TRACE(version + " " + attributes);
      LynxTemplateBundle bundle;
      ASSERT_TRUE(
          bundle
              .FromLynxML(DocumentWithAttributes("engine-version=" + version +
                                                 " " + attributes),
                          "test.lynxml")
              .empty());
      auto config = bundle.GetPageConfig();
      EXPECT_EQ(config->GetEnableTextRefactor(), version == "4.0");
      EXPECT_EQ(config->GetEnableFixedNew(),
                LynxEnv::GetInstance().EnableFixedNew());
    }
  }
}

TEST(LynxMLPageConfigTest, RejectsMalformedOrNonObjectJson) {
  for (const std::string json : {"{", "[]"}) {
    SCOPED_TRACE(json);
    LynxTemplateBundle bundle;
    EXPECT_EQ(bundle.FromLynxML(DocumentWithConfig(json), "test.lynxml"),
              "invalid LynxML: 'config' must be a JSON object");
  }
}

TEST(LynxMLPageConfigTest, KeepsRequiredSourceRuntimeSettings) {
  LynxTemplateBundle bundle;
  ASSERT_TRUE(bundle
                  .FromLynxML(DocumentWithConfig(R"JSON({
    "enableEventHandleRefactor": false,
    "compilerOptions": {"enableFiber": false, "enableLepusNG": false}
  })JSON"),
                              "test.lynxml")
                  .empty());
  auto config = bundle.GetPageConfig();
  EXPECT_TRUE(config->GetEnableEventHandleRefactor());
  EXPECT_TRUE(config->GetEnableFiberArch());
  EXPECT_TRUE(config->GetEnableStandardCSSSelector());
  EXPECT_TRUE(config->GetEnableCSSInvalidation());
  EXPECT_EQ(config->GetDSL(), PackageInstanceDSL::REACT_NODIFF);
  EXPECT_EQ(config->GetBundleModuleMode(),
            PackageInstanceBundleModuleMode::RETURN_BY_FUNCTION_MODE);
}

TEST(LynxMLPageConfigTest, AppliesCSSConfigBeforeParsingStyle) {
  LynxTemplateBundle bundle;
  ASSERT_TRUE(bundle
                  .FromLynxML(R"(
    <!doctype lynx>
    <lynx engine-version="4.0" config='{"enableGridPlacementShorthands":true}'>
      <style>.item { grid-column: 1 / 3; }</style>
      <script thread="main">globalThis.loaded = true;</script>
    </lynx>
  )",
                              "test.lynxml")
                  .empty());
  auto* fragment = bundle.GetCSSStyleManager()->GetSharedCSSFragmentById(0);
  ASSERT_NE(fragment, nullptr);
  ASSERT_NE(fragment->rule_set(), nullptr);
  const auto& rules = fragment->rule_set()->class_rules("item");
  ASSERT_EQ(rules.size(), 1u);
  const auto& styles = rules.front().Rule()->Token()->GetAttributes();
  ASSERT_NE(styles.find(kPropertyIDGridColumnStart), styles.end());
  ASSERT_NE(styles.find(kPropertyIDGridColumnEnd), styles.end());
  EXPECT_EQ(styles.find(kPropertyIDGridColumnStart)->second.AsNumber(), 1);
  EXPECT_EQ(styles.find(kPropertyIDGridColumnEnd)->second.AsNumber(), 3);
}

TEST(LynxMLStyleTest, MergesDeclarationsAtTheSameKeyframeOffset) {
  LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML(R"(
    <!doctype lynx><lynx>
      <style>@keyframes slide {
        0%, 50% { opacity: 0; width: 10px; --keep: a; --color: red; }
        from { opacity: 1; transform: scale(.5); --color: blue; }
      }</style>
      <script thread=main>void 0;</script>
    </lynx>)",
                                 "test.lynxml");
  ASSERT_TRUE(error.empty()) << error;
  auto* fragment = bundle.GetCSSStyleManager()->GetSharedCSSFragmentById(0);
  ASSERT_NE(fragment, nullptr);
  auto* token = fragment->GetKeyframesRule("slide");
  ASSERT_NE(token, nullptr);
  auto& frames = token->GetKeyframesContent();
  auto& start = *frames.at(0);
  auto& middle = *frames.at(0.5f);
  EXPECT_NE(start.find(kPropertyIDWidth), start.end());
  EXPECT_NE(start.find(kPropertyIDTransform), start.end());
  EXPECT_EQ(start.at(kPropertyIDOpacity).AsNumber(), 1);
  EXPECT_EQ(middle.at(kPropertyIDOpacity).AsNumber(), 0);
  EXPECT_EQ(middle.find(kPropertyIDTransform), middle.end());
  auto& custom = token->GetKeyframesCustomPropertyContent();
  ASSERT_NE(custom.at(0)->find("--keep"), custom.at(0)->end());
  EXPECT_EQ(custom.at(0)->at("--color").AsStdString(), "blue");
  EXPECT_EQ(custom.at(0.5f)->at("--color").AsStdString(), "red");
}

TEST(LynxMLStyleTest, AppliesKeyframeShorthandsInDeclarationOrder) {
  auto result = ParseLynxMLStyle(R"(
    @keyframes slide {
      0%, 50% { margin: 1px; }
      from { margin-left: 2px; }
      0% { margin: 3px; }
      50% { margin-left: 4px; }
      to { margin: 5px; margin-left: 6px; margin: 7px; }
    }
  )",
                                 CompileOptions{});
  ASSERT_TRUE(result.success) << result.error;
  auto* token = result.fragment->GetKeyframesRule("slide");
  ASSERT_NE(token, nullptr);
  auto& frames = token->GetKeyframesContent();
  for (auto [offset, left, right] :
       {std::array<float, 3>{0, 3, 3}, {0.5f, 4, 1}, {1, 7, 7}}) {
    SCOPED_TRACE(offset);
    ASSERT_NE(frames.find(offset), frames.end());
    const auto& styles = *frames.at(offset);
    ASSERT_NE(styles.find(kPropertyIDMarginLeft), styles.end());
    ASSERT_NE(styles.find(kPropertyIDMarginRight), styles.end());
    EXPECT_EQ(styles.find(kPropertyIDMarginLeft)->second.AsNumber(), left);
    EXPECT_EQ(styles.find(kPropertyIDMarginRight)->second.AsNumber(), right);
  }
}

}  // namespace
}  // namespace tasm
}  // namespace lynx

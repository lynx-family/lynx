// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/ng/style/rule_set.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/template_bundle/lynx_template_bundle.h"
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

}  // namespace
}  // namespace tasm
}  // namespace lynx

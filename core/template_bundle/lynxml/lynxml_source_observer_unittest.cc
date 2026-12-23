// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <string>

#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/template_bundle/lynx_template_bundle.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace lynxml {
namespace {

TEST(LynxMLSourceObserverTest, BuildsBundleWithReactNoDiffDSL) {
  tasm::LynxTemplateBundle bundle;
  const auto error = bundle.FromLynxML(
      "<!doctype lynx><lynx><script thread=main>void 0;</script></lynx>",
      "test.lynxml");
  ASSERT_TRUE(error.empty()) << error;
  const auto& config = bundle.GetPageConfig();
  ASSERT_NE(config, nullptr);
  EXPECT_EQ(config->GetDSL(), tasm::PackageInstanceDSL::REACT_NODIFF);
}

TEST(LynxMLSourceObserverTest, AcceptsMultipleInlineScriptsPerThread) {
  tasm::LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML(
      "<!doctype lynx><lynx>"
      "<script thread=background></script>"
      "<script thread=background> \t\r\n</script>"
      "<script thread=background>background-one</script>"
      "<script thread=main></script>"
      "<script thread=main>\n  </script>"
      "<script thread=main>\n  main-one\n</script>"
      "<style>.between { width: 2px; }</style>"
      "<script thread=background>background-two</script>"
      "<script thread=main>main-two</script></lynx>",
      "test.lynxml");
  ASSERT_TRUE(error.empty()) << error;
  ASSERT_NE(bundle.GetContextBundle(), nullptr);
  const auto& main =
      static_cast<const lepus::QuickContextBundle&>(*bundle.GetContextBundle())
          .scripts();
  ASSERT_EQ(main.size(), 2u);
  EXPECT_EQ(main[0].source, "\n  main-one\n");
  EXPECT_EQ(main[1].source, "main-two");
  const auto entry =
      bundle.GetJsBundle().GetJsContent(runtime::kAppServiceJSName);
  ASSERT_TRUE(entry.has_value());
  const auto& buffer = entry->get().GetBuffer();
  const std::string wrapped(reinterpret_cast<const char*>(buffer->data()),
                            buffer->size());
  EXPECT_NE(wrapped.find("background-one"), std::string::npos);
  EXPECT_EQ(wrapped.find("background-two"), std::string::npos);
}

TEST(LynxMLSourceObserverTest, RequiresNonEmptyMainScript) {
  for (const char* document :
       {"<!doctype lynx><lynx></lynx>",
        "<!doctype lynx><lynx><script thread=main></script></lynx>",
        "<!doctype lynx><lynx><script thread=main> \t\r\n\f</script></lynx>"}) {
    tasm::LynxTemplateBundle bundle;
    EXPECT_EQ(bundle.FromLynxML(document, "invalid.lynxml"),
              "mainThreadScript must not be empty");
  }
}

TEST(LynxMLSourceObserverTest, PrecompilesMainScriptAndFlattensStyles) {
  tasm::LynxTemplateBundle bundle;
  const std::string source =
      "<!doctype lynx><lynx><style>.card { width: 2px; }</style>"
      "<script thread=main>'\u7b7e\u5230';</script></lynx>";
  auto error = bundle.FromLynxMLWithPrecompile(source, "test.lynxml");
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_EQ(bundle.Size(), source.size());
  auto* context =
      static_cast<lepus::QuickContextBundle*>(bundle.GetContextBundle().get());
  ASSERT_NE(context, nullptr);
  ASSERT_EQ(context->scripts().size(), 1u);
  ASSERT_TRUE(context->scripts().front().IsBytecode());
  EXPECT_FALSE(context->scripts().front().bytecode.empty());
  auto* fragment = bundle.GetCSSStyleManager()->GetSharedCSSFragmentById(0);
  ASSERT_NE(fragment, nullptr);
  EXPECT_TRUE(fragment->is_baked());
}

TEST(LynxMLSourceObserverTest, SkipsInvalidMainScriptWithAndWithoutPrecompile) {
  const std::string source =
      "<!doctype lynx><lynx>"
      "<script thread=main>let count = 40;</script>"
      "<script thread=main>function invalid(</script>"
      "<script thread=main>count + 2;</script></lynx>";
  for (bool precompile : {false, true}) {
    tasm::LynxTemplateBundle bundle;
    auto error = precompile
                     ? bundle.FromLynxMLWithPrecompile(source, "test.lynxml")
                     : bundle.FromLynxML(source, "test.lynxml");
    ASSERT_TRUE(error.empty()) << error;
    const auto* context = static_cast<const lepus::QuickContextBundle*>(
        bundle.GetContextBundle().get());
    ASSERT_NE(context, nullptr);
    if (precompile) {
      const auto& scripts = context->scripts();
      ASSERT_EQ(scripts.size(), 2u);
      EXPECT_TRUE(scripts.front().IsBytecode());
      EXPECT_TRUE(scripts.back().IsBytecode());
      EXPECT_EQ(scripts.back().file_name, "file:///main-thread-3.js");
    }
    lepus::QuickContext vm;
    lepus::Value result;
    ASSERT_TRUE(vm.DeSerialize(*context, false, nullptr));
    ASSERT_TRUE(vm.ExecuteBinaryWithBundle(context, &result));
    EXPECT_EQ(result.Number(), 42);
  }
}

TEST(LynxMLSourceObserverTest, ExecutesMainScriptWithAndWithoutPrecompile) {
  const std::string source =
      "<!doctype lynx><lynx><script thread=main>40 + 2;</script></lynx>";
  for (bool precompile : {false, true}) {
    tasm::LynxTemplateBundle bundle;
    auto error = precompile
                     ? bundle.FromLynxMLWithPrecompile(source, "test.lynxml")
                     : bundle.FromLynxML(source, "test.lynxml");
    ASSERT_TRUE(error.empty()) << error;
    const auto* context = static_cast<const lepus::QuickContextBundle*>(
        bundle.GetContextBundle().get());
    ASSERT_NE(context, nullptr);
    ASSERT_EQ(context->scripts().size(), 1u);
    EXPECT_EQ(context->scripts().front().IsBytecode(), precompile);

    lepus::QuickContext vm;
    lepus::Value result;
    ASSERT_TRUE(vm.DeSerialize(*context, false, nullptr));
    ASSERT_TRUE(vm.ExecuteBinaryWithBundle(context, &result));
    EXPECT_EQ(result.Number(), 42);
  }
}

TEST(LynxMLSourceObserverTest, RejectsRepeatedStyles) {
  tasm::LynxTemplateBundle bundle;
  EXPECT_FALSE(
      bundle
          .FromLynxML("<!doctype lynx><lynx><style></style><style></style>"
                      "<script thread=main>main</script></lynx>",
                      "test.lynxml")
          .empty());
}

TEST(LynxMLSourceObserverTest, RejectsUnsupportedSourceBlockAttributes) {
  const char* sources[] = {
      ("<!doctype lynx><lynx><style scoped>style</style>"
       "<script thread=main>main</script></lynx>"),
      "<!doctype lynx><lynx><script THREAD=main>main</script></lynx>",
      "<!doctype lynx><lynx><script thread=main flag>main</script></lynx>",
  };

  for (const char* source : sources) {
    tasm::LynxTemplateBundle bundle;
    auto error = bundle.FromLynxML(source, "test.lynxml");
    EXPECT_FALSE(error.empty()) << source;
  }
}

TEST(LynxMLSourceObserverTest, RejectsInvalidOrRepeatedThreadAttribute) {
  const char* sources[] = {
      "<!doctype lynx><lynx><script>main</script></lynx>",
      "<!doctype lynx><lynx><script thread=worker>main</script></lynx>",
      "<!doctype lynx><lynx><script thread=main>main</script>"
      "<script thread=worker> \n</script></lynx>",
      ("<!doctype lynx><lynx><script thread=main thread=background>main"
       "</script></lynx>"),
  };

  for (const char* source : sources) {
    tasm::LynxTemplateBundle bundle;
    auto error = bundle.FromLynxML(source, "test.lynxml");
    EXPECT_FALSE(error.empty()) << source;
  }
}

TEST(LynxMLSourceObserverTest, RejectsInvalidMarkupAfterScripts) {
  tasm::LynxTemplateBundle bundle;
  const auto error = bundle.FromLynxML(
      "<!doctype lynx><lynx><script thread=main>main</script>"
      "<script thread=background>background</script></lynx>invalid",
      "invalid.lynxml");
  EXPECT_NE(error.find("unexpected content after '</lynx>'"),
            std::string::npos);
}

TEST(LynxMLSourceObserverTest, PropagatesParserErrors) {
  tasm::LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML("<!doctype lynx><lynx>", "test.lynxml");

  EXPECT_FALSE(error.empty());
  EXPECT_NE(error.find("missing closing tag '</lynx>'"), std::string::npos);
}

}  // namespace
}  // namespace lynxml
}  // namespace lynx

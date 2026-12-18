// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <string>
#include <vector>

#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/runtime/js/js_bundle.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/shell/testing/mock_tasm_delegate.h"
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

TEST(LynxMLSourceObserverTest, CollectsRepeatedScriptsInDocumentOrder) {
  tasm::LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML(
      "<!doctype lynx><lynx>"
      "<script thread=background>background-one</script>"
      "<script thread=main></script>"
      "<script thread=main>main-one</script>"
      "<style>.between { width: 2px; }</style>"
      "<script thread=background></script>"
      "<script thread=background>background-two</script>"
      "<script thread=main>main-two</script></lynx>",
      "test.lynxml");
  ASSERT_TRUE(error.empty()) << error;
  ASSERT_NE(bundle.GetContextBundle(), nullptr);
  const auto& main =
      static_cast<const lepus::QuickContextBundle&>(*bundle.GetContextBundle())
          .sources();
  EXPECT_EQ(main, (std::vector<std::string>{"main-one", "main-two"}));
  const auto& background = bundle.GetJsBundle().GetInlineScripts();
  ASSERT_EQ(background.size(), 2u);
  EXPECT_EQ(bundle.GetJsBundle().GetAllJsFiles().size(), 1u);
  for (size_t i = 0; i < background.size(); ++i) {
    EXPECT_TRUE(background[i].IsSourceCode());
    EXPECT_EQ(background[i].GetSourceLineOffset(), -1);
    const auto& buffer = background[i].GetBuffer();
    const std::string wrapped(reinterpret_cast<const char*>(buffer->data()),
                              buffer->size());
    EXPECT_NE(wrapped.find(i == 0 ? "background-one" : "background-two"),
              std::string::npos);
  }
}

TEST(LynxMLSourceObserverTest, RequiresNonEmptyMainScript) {
  for (const char* document :
       {"<!doctype lynx><lynx></lynx>",
        "<!doctype lynx><lynx><script thread=main></script></lynx>"}) {
    tasm::LynxTemplateBundle bundle;
    EXPECT_EQ(bundle.FromLynxML(document, "invalid.lynxml"),
              "mainThreadScript must not be empty");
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
      ("<!doctype lynx><lynx><script thread=main thread=background>main"
       "</script></lynx>"),
  };

  for (const char* source : sources) {
    tasm::LynxTemplateBundle bundle;
    auto error = bundle.FromLynxML(source, "test.lynxml");
    EXPECT_FALSE(error.empty()) << source;
  }
}

TEST(LynxMLSourceObserverTest, ExecutesMainScriptsInOrderAfterParsing) {
  ::testing::NiceMock<tasm::test::MockTasmDelegate> delegate;
  auto manager = std::make_unique<tasm::ElementManager>(
      std::make_unique<tasm::MockPaintingContext>(), &delegate,
      tasm::LynxEnvConfig(390, 844, 1.f, 1.f));
  tasm::TemplateAssembler assembler(delegate, std::move(manager), &delegate, 0);
  assembler.SetEnableBTSRuntime(false);
  auto options = std::make_shared<tasm::PipelineOptions>();
  assembler.LoadLynxML("inline.lynxml", R"(
    <!doctype lynx><lynx>
    <script thread="main">
      function renderPage() {}
      function processData(data) { return data; }
      let count = 40; // trailing comment</script>
    <script thread="main">globalThis.answer = count + 2;</script>
    <style>.page { opacity: 0.5; }</style></lynx>
  )",
                       nullptr, options);
  auto vm = assembler.FindEntry(tasm::DEFAULT_ENTRY_NAME)->GetVm();
  ASSERT_NE(vm, nullptr);
  lepus::Value result;
  const std::string check = "globalThis.answer";
  ASSERT_TRUE(vm->EvalBuf(check.data(), check.size(), result, "check.js"));
  EXPECT_EQ(result.Number(), 42);
}

TEST(LynxMLSourceObserverTest, RejectsInvalidDocumentBeforeCreatingScripts) {
  tasm::LynxTemplateBundle bundle;
  EXPECT_FALSE(bundle
                   .FromLynxML("<!doctype lynx><lynx><script "
                               "thread=main>globalThis.ran = true;</script>"
                               "<script thread=background>globalThis.ran = "
                               "true;</script><invalid/></lynx>",
                               "invalid.lynxml")
                   .empty());
  EXPECT_EQ(bundle.GetContextBundle(), nullptr);
  EXPECT_TRUE(bundle.GetJsBundle().GetAllJsFiles().empty());
  EXPECT_TRUE(bundle.GetJsBundle().GetInlineScripts().empty());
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

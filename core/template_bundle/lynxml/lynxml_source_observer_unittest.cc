// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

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

TEST(LynxMLSourceObserverTest, CollectsSupportedSourceBlocks) {
  tasm::LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML(
      "<!doctype lynx><lynx engine-version=5.4.2>"
      "<style>.first { width: 1px; }</style>"
      "<script thread=main>main-one</script>"
      "<script thread=background>background-one</script>"
      "</lynx>",
      "test.lynxml");

  ASSERT_TRUE(error.empty()) << error;
  ASSERT_NE(bundle.GetContextBundle(), nullptr);
  EXPECT_EQ(
      static_cast<const lepus::QuickContextBundle&>(*bundle.GetContextBundle())
          .source(),
      "main-one");
  for (const char* document :
       {"<!doctype lynx><lynx></lynx>",
        "<!doctype lynx><lynx><script thread=main></script></lynx>"}) {
    EXPECT_EQ(bundle.FromLynxML(document, "invalid.lynxml"),
              "mainThreadScript must not be empty");
  }
}

TEST(LynxMLSourceObserverTest, RejectsRepeatedSourceBlockTypes) {
  const char* sources[] = {
      ("<!doctype lynx><lynx><style>one</style><style>two</style>"
       "<script thread=main>main</script></lynx>"),
      ("<!doctype lynx><lynx><script thread=main>one</script>"
       "<script thread=main>two</script></lynx>"),
      ("<!doctype lynx><lynx><script thread=main>main</script>"
       "<script thread=background>one</script>"
       "<script thread=background>two</script></lynx>"),
  };

  for (const char* source : sources) {
    tasm::LynxTemplateBundle bundle;
    auto error = bundle.FromLynxML(source, "test.lynxml");
    EXPECT_FALSE(error.empty()) << source;
  }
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

TEST(LynxMLSourceObserverTest, PropagatesParserErrors) {
  tasm::LynxTemplateBundle bundle;
  auto error = bundle.FromLynxML("<!doctype lynx><lynx>", "test.lynxml");

  EXPECT_FALSE(error.empty());
  EXPECT_NE(error.find("missing closing tag '</lynx>'"), std::string::npos);
}

}  // namespace
}  // namespace lynxml
}  // namespace lynx

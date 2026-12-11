// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "style/selector/lynx_css_selector.h"

#include <memory>
#include <utility>

#include "base/include/value/array.h"
#include "core/renderer/css/ng/selector/lynx_css_selector_codec.h"
#include "style/parser/css_tokenizer.h"
#include "style/selector/css_parser_context.h"
#include "style/selector/css_selector_parser.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace css {

namespace {

void ExpectSelectorListsEquivalent(const LynxCSSSelectorList& expected,
                                   const LynxCSSSelectorList& actual) {
  ASSERT_EQ(expected.IsValid(), actual.IsValid());
  ASSERT_EQ(expected.FlattenedSize(), actual.FlattenedSize());
  EXPECT_EQ(expected.SelectorsText(), actual.SelectorsText());
  EXPECT_EQ(expected.CalcSpecificity(), actual.CalcSpecificity());
  EXPECT_EQ(expected.HasOneSelector(), actual.HasOneSelector());

  for (size_t i = 0; i < expected.FlattenedSize(); ++i) {
    const auto& lhs = expected.SelectorAt(i);
    const auto& rhs = actual.SelectorAt(i);
    EXPECT_EQ(lhs.Relation(), rhs.Relation());
    EXPECT_EQ(lhs.Match(), rhs.Match());
    EXPECT_EQ(lhs.GetPseudoType(), rhs.GetPseudoType());
    EXPECT_EQ(lhs.IsLastInSelectorList(), rhs.IsLastInSelectorList());
    EXPECT_EQ(lhs.IsLastInTagHistory(), rhs.IsLastInTagHistory());
    EXPECT_EQ(lhs.IsTagImplicit(), rhs.IsTagImplicit());
    EXPECT_EQ(lhs.Specificity(), rhs.Specificity());
    EXPECT_EQ(lhs.Value(), rhs.Value());
    EXPECT_EQ(lhs.HasExtraData(), rhs.HasExtraData());
    if (lhs.IsAttributeSelector()) {
      EXPECT_EQ(lhs.Attribute(), rhs.Attribute());
      EXPECT_EQ(lhs.AttributeMatch(), rhs.AttributeMatch());
    }
    EXPECT_EQ(lhs.Argument(), rhs.Argument());
    if (lhs.GetPseudoType() == LynxCSSSelector::kPseudoNthChild ||
        lhs.GetPseudoType() == LynxCSSSelector::kPseudoNthLastChild ||
        lhs.GetPseudoType() == LynxCSSSelector::kPseudoNthOfType ||
        lhs.GetPseudoType() == LynxCSSSelector::kPseudoNthLastOfType) {
      EXPECT_EQ(lhs.NthAValue(), rhs.NthAValue());
      EXPECT_EQ(lhs.NthBValue(), rhs.NthBValue());
    }
    ASSERT_EQ(lhs.SelectorList() != nullptr, rhs.SelectorList() != nullptr);
    if (lhs.SelectorList()) {
      ExpectSelectorListsEquivalent(*lhs.SelectorList(), *rhs.SelectorList());
    }
  }
}

}  // namespace

struct LynxSelectorTestCase {
  // The input string to parse as a selector list.
  const char* input;
};

class LynxSelectorTest : public ::testing::TestWithParam<LynxSelectorTestCase> {
};

TEST_P(LynxSelectorTest, Parse) {
  auto param = GetParam();
  SCOPED_TRACE(param.input);

  // Entry point 1: compile directly from selector text.
  auto list = CSSSelectorParser::Compile(param.input, CSSParserContext::Lynx());
  EXPECT_TRUE(list.IsValid());

  // Encode through Core Lepus codec (preserving template binary format).
  auto encoded = EncodeSelectorListToLepus(list);
  ASSERT_TRUE(encoded.IsArray());
  EXPECT_EQ(encoded.Array()->size(), list.FlattenedSize());

  // Entry point 2a: decode through Core Lepus list codec -> FromDecoded.
  auto decoded_list = DecodeSelectorListFromLepus(encoded);
  ExpectSelectorListsEquivalent(list, decoded_list);

  // Entry point 2b: per-item Lepus decode (mirroring LynxBinaryBaseCSSReader)
  // followed by LynxCSSSelectorList::FromDecoded.
  const size_t flattened_size = encoded.Array()->size();
  auto selector_array = std::make_unique<LynxCSSSelector[]>(flattened_size);
  for (size_t i = 0; i < flattened_size; ++i) {
    DecodeSelectorFromLepus(selector_array[i], encoded.Array()->get(i));
  }
  auto reader_decoded = LynxCSSSelectorList::FromDecoded(
      std::move(selector_array), flattened_size);
  ExpectSelectorListsEquivalent(list, reader_decoded);
}

TEST(LynxCSSSelectorCodecTest, PreservesSvgXmlSelectorCaseThroughLepus) {
  auto svg_camel = CSSSelectorParser::Compile(
      "linearGradient[gradientUnits=\"userSpaceOnUse\"] > stop",
      CSSParserContext::SvgXml());
  // cspell:ignore lineargradient gradientunits
  auto svg_lower = CSSSelectorParser::Compile(
      "lineargradient[gradientunits=\"userSpaceOnUse\"] > stop",
      CSSParserContext::SvgXml());
  ASSERT_TRUE(svg_camel.IsValid());
  ASSERT_TRUE(svg_lower.IsValid());

  auto decoded_camel =
      DecodeSelectorListFromLepus(EncodeSelectorListToLepus(svg_camel));
  auto decoded_lower =
      DecodeSelectorListFromLepus(EncodeSelectorListToLepus(svg_lower));

  ExpectSelectorListsEquivalent(svg_camel, decoded_camel);
  ExpectSelectorListsEquivalent(svg_lower, decoded_lower);
  EXPECT_NE(decoded_camel.SelectorsText(), decoded_lower.SelectorsText());
}

static const LynxSelectorTestCase lynx_css_selector_test_data[] = {
    {"div"},
    {":active"},
    {R"CSS(.\[item\])CSS"},
    {".\\[item\\]"},
    {"div.class"},
    {"div:active"},
    {"#list:focus"},
    {"div:hover"},
    {"input::placeholder"},
    {"*::placeholder"},
    {"::selection"},
    {"#text::selection"},
    {"#main"},
    {".a.b.c"},
    {"#main div"},
    {"#main div .a"},
    {"div .a.b"},
    {"view text"},
    {"div *"},
    {"div text *"},
    {"view[flatten=\"false\"]"},
    {"view[flatten=\"false\" i]"},
    {"a[title]"},
    {"li:nth-child(2n+1)"},
    {"div:not(.a, #b)"},
    {"p:lang(en)"},
    {"div > span + p ~ a, #hero.active"},
    {"*"},
};

INSTANTIATE_TEST_SUITE_P(LynxCSSSelectorTest, LynxSelectorTest,
                         testing::ValuesIn(lynx_css_selector_test_data));

}  // namespace css
}  // namespace lynx

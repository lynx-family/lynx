// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// Copyright 2015 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "style/selector/css_selector_parser.h"

#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "style/css_utils.h"
#include "style/parser/css_tokenizer.h"
#include "style/selector/css_parser_context.h"
#include "style/selector/lynx_css_selector_list.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace css {

namespace {

// Clones a flattened selector array without using Lepus, simulating an external
// template/binary decoder reconstructing selector items before handing
// ownership to LynxCSSSelectorList::FromDecoded().
LynxCSSSelector CloneSelector(const LynxCSSSelector& src) {
  LynxCSSSelector dst;
  dst.SetRelation(src.Relation());
  dst.SetMatch(src.Match());
  dst.SetPseudoType(src.GetPseudoType());
  dst.SetLastInSelectorList(src.IsLastInSelectorList());
  dst.SetLastInTagHistory(src.IsLastInTagHistory());
  dst.SetTagImplicit(src.IsTagImplicit());
  dst.UpdateSpecificity(src.Specificity());
  if (const auto* extra = src.ExtraData()) {
    auto cloned_extra =
        std::make_unique<LynxCSSSelectorExtraData>(extra->value_);
    cloned_extra->match_type_ = extra->match_type_;
    cloned_extra->bits_ = extra->bits_;
    cloned_extra->attribute_ = extra->attribute_;
    cloned_extra->argument_ = extra->argument_;
    if (extra->selector_list_ && extra->selector_list_->IsValid()) {
      const auto& nested = *extra->selector_list_;
      std::vector<LynxCSSSelector> nested_items;
      nested_items.reserve(nested.FlattenedSize());
      for (size_t i = 0; i < nested.FlattenedSize(); ++i) {
        nested_items.push_back(CloneSelector(nested.SelectorAt(i)));
      }
      cloned_extra->selector_list_ = std::make_unique<LynxCSSSelectorList>(
          LynxCSSSelectorList::FromDecoded(std::move(nested_items)));
    }
    dst.SetExtraData(std::move(cloned_extra));
  } else {
    dst.SetValue(src.Value());
  }
  return dst;
}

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

typedef struct {
  const char* input;
  const int a;
  const int b;
} ANPlusBTestCase;

struct SelectorTestCase {
  // The input string to parse as a selector list.
  const char* input;

  // The expected serialization of the parsed selector list. If nullptr, then
  // the expected serialization is the same as the input value.
  //
  // For selector list that are expected to fail parsing, use the empty
  // string "".
  const char* expected = nullptr;
};

class SelectorParseTest : public ::testing::TestWithParam<SelectorTestCase> {};

TEST_P(SelectorParseTest, Parse) {
  auto param = GetParam();
  SCOPED_TRACE(param.input);
  CSSParserContext context;
  CSSTokenizer tokenizer(param.input);
  const auto tokens = tokenizer.TokenizeToEOF();
  CSSParserTokenRange range(tokens);
  LynxCSSSelectorVector vector =
      CSSSelectorParser::ParseSelector(range, &context);
  auto list = CSSSelectorParser::AdoptSelectorVector(vector);
  const char* expected = param.expected ? param.expected : param.input;
  EXPECT_EQ(std::string(expected), list.SelectorsText());

  // Verify text compilation entry point matches
  // ParseSelector+AdoptSelectorVector
  auto compiled = CSSSelectorParser::Compile(param.input, context);
  ExpectSelectorListsEquivalent(list, compiled);

  // Verify decoded entry point produces the exact same compiled representation
  if (compiled.IsValid()) {
    std::vector<LynxCSSSelector> decoded_items;
    decoded_items.reserve(compiled.FlattenedSize());
    for (size_t i = 0; i < compiled.FlattenedSize(); ++i) {
      decoded_items.push_back(CloneSelector(compiled.SelectorAt(i)));
    }
    auto from_decoded =
        LynxCSSSelectorList::FromDecoded(std::move(decoded_items));
    ExpectSelectorListsEquivalent(compiled, from_decoded);
  }
}

TEST(CSSSelectorParserTest, SimpleSelector) {
  const char* test_cases[] = {
      "div .a:hover",
  };

  for (auto* test_case : test_cases) {
    SCOPED_TRACE(test_case);

    CSSParserContext context;
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    auto list = CSSSelectorParser::AdoptSelectorVector(vector);
    EXPECT_TRUE(list.IsValid());
    EXPECT_EQ(list.FlattenedSize(), 3u);
  }
}

TEST(CSSSelectorParserTest, ValidANPlusB) {
  ANPlusBTestCase test_cases[] = {
      {"odd", 2, 1},
      {"OdD", 2, 1},
      {"even", 2, 0},
      {"EveN", 2, 0},
      {"0", 0, 0},
      {"8", 0, 8},
      {"+12", 0, 12},
      {"-14", 0, -14},

      {"0n", 0, 0},
      {"16N", 16, 0},
      {"-19n", -19, 0},
      {"+23n", 23, 0},
      {"n", 1, 0},
      {"N", 1, 0},
      {"+n", 1, 0},
      {"-n", -1, 0},
      {"-N", -1, 0},

      {"6n-3", 6, -3},
      {"-26N-33", -26, -33},
      {"n-18", 1, -18},
      {"+N-5", 1, -5},
      {"-n-7", -1, -7},

      {"0n+0", 0, 0},
      {"10n+5", 10, 5},
      {"10N +5", 10, 5},
      {"10n -5", 10, -5},
      {"N+6", 1, 6},
      {"n +6", 1, 6},
      {"+n -7", 1, -7},
      {"-N -8", -1, -8},
      {"-n+9", -1, 9},

      {"33N- 22", 33, -22},
      {"+n- 25", 1, -25},
      {"N- 46", 1, -46},
      {"n- 0", 1, 0},
      {"-N- 951", -1, -951},
      {"-n- 951", -1, -951},

      {"29N + 77", 29, 77},
      {"29n - 77", 29, -77},
      {"+n + 61", 1, 61},
      {"+N - 63", 1, -63},
      {"+n/**/- 48", 1, -48},
      {"-n + 81", -1, 81},
      {"-N - 88", -1, -88},

      {"3091970736n + 1", std::numeric_limits<int>::max(), 1},
      {"-3091970736n + 1", std::numeric_limits<int>::min(), 1},
      // B is calculated as +ve first, then negated.
      {"N- 3091970736", 1, -std::numeric_limits<int>::max()},
      {"N+ 3091970736", 1, std::numeric_limits<int>::max()},
  };

  for (auto test_case : test_cases) {
    SCOPED_TRACE(test_case.input);

    std::pair<int, int> ab;
    CSSTokenizer tokenizer(test_case.input);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    bool passed = CSSSelectorParser::ConsumeANPlusB(range, ab);
    EXPECT_TRUE(passed);
    EXPECT_EQ(test_case.a, ab.first);
    EXPECT_EQ(test_case.b, ab.second);
  }
}

TEST(CSSSelectorParserTest, InvalidANPlusB) {
  // Some of these have token range prefixes which are valid <an+b> and could
  // in theory be valid in consumeANPlusB, but this behaviour isn't needed
  // anywhere and not implemented.
  const char* test_cases[] = {
      " odd",     "+ n",     "3m+4",  "12n--34",  "12n- -34",
      "12n- +34", "23n-+43", "10n 5", "10n + +5", "10n + -5",
  };

  for (auto* test_case : test_cases) {
    SCOPED_TRACE(test_case);

    std::pair<int, int> ab;
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    bool passed = CSSSelectorParser::ConsumeANPlusB(range, ab);
    EXPECT_FALSE(passed);
  }
}

TEST(CSSSelectorParserTest, PseudoElementsInCompoundLists) {
  const char* test_cases[] = {":not(::before)",
                              ":not(::content)",
                              ":host(::before)",
                              ":host(::content)",
                              ":host-context(::before)",
                              ":host-context(::content)",
                              ":-webkit-any(::after, ::before)",
                              ":-webkit-any(::content, span)"};

  CSSParserContext context;

  for (auto* test_case : test_cases) {
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_EQ(vector.size(), 0u);
  }
}

TEST(CSSSelectorParserTest, InvalidSimpleAfterPseudoElementInCompound) {
  const char* test_cases[] = {
      "::before#id",
      "::after:hover",
      ".class::content::before",
      "::shadow.class",
      "::selection:window-inactive::before",
      "::-webkit-volume-slider.class",
      "::before:not(.a)",
      "::shadow:not(::after)",
      "::-webkit-scrollbar:vertical:not(:first-child)",
      "video::-webkit-media-text-track-region-container.scrolling",
      "div ::before.a",
      "::slotted(div):hover",
      "::slotted(div)::slotted(span)",
      "::slotted(div)::before:hover",
      "::slotted(div)::before::slotted(span)",
      "::slotted(*)::first-letter",
      "::slotted(.class)::first-line",
      "::slotted([attr])::-webkit-scrollbar"};

  for (auto* test_case : test_cases) {
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    CSSParserContext context;
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_EQ(vector.size(), 0u);
  }
}

TEST(CSSSelectorParserTest, InvalidPseudoElementInNonRightmostCompound) {
  const char* test_cases[] = {"::-webkit-volume-slider *", "::before *",
                              "::-webkit-scrollbar *", "::cue *",
                              "::selection *"};

  for (auto* test_case : test_cases) {
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    CSSParserContext context;
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_EQ(vector.size(), 0u);
  }
}

TEST(CSSSelectorParserTest, UnexpectedPipe) {
  const char* test_cases[] = {"div | .c", "| div", " | div"};

  CSSParserContext context;

  for (auto* test_case : test_cases) {
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_EQ(vector.size(), 0u);
  }
}

TEST(CSSSelectorParserTest, SerializedUniversal) {
  const char* test_cases[][2] = {
      {"*", "*"},
  };

  CSSParserContext context;

  for (auto** test_case : test_cases) {
    SCOPED_TRACE(test_case[0]);
    CSSTokenizer tokenizer(test_case[0]);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    LynxCSSSelectorList list = CSSSelectorParser::AdoptSelectorVector(vector);
    EXPECT_TRUE(list.IsValid());
    EXPECT_EQ(test_case[1], list.SelectorsText());
  }
}

TEST(CSSSelectorParserTest, AttributeSelectorUniversalInvalid) {
  const char* test_cases[] = {"[*]", "[*|*]"};

  CSSParserContext context;
  for (auto* test_case : test_cases) {
    SCOPED_TRACE(test_case);
    CSSTokenizer tokenizer(test_case);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_EQ(vector.size(), 0u);
  }
}

namespace {

const auto TagLocalName = [](const LynxCSSSelector* selector) {
  return selector->Value();
};

const auto AttributeLocalName = [](const LynxCSSSelector* selector) {
  return selector->Attribute();
};

const auto SelectorValue = [](const LynxCSSSelector* selector) {
  return selector->Value();
};

struct ASCIILowerTestCase {
  const char* input;
  const char16_t* expected;
  std::function<std::string(const LynxCSSSelector*)> getter;
};

}  // namespace

TEST(CSSSelectorParserTest, ASCIILowerHTMLStrict) {
  const ASCIILowerTestCase test_cases[] = {
      {"\\212a bd", u"\u212abd", TagLocalName},
      {"[\\212al-ass]", u"\u212al-ass", AttributeLocalName},
      {".\\212al-ass", u"\u212al-ass", SelectorValue},
      {"#\\212al-ass", u"\u212al-ass", SelectorValue}};

  CSSParserContext context;

  for (auto test_case : test_cases) {
    SCOPED_TRACE(test_case.input);
    CSSTokenizer tokenizer(test_case.input);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    EXPECT_GT(vector.size(), 0u);
    LynxCSSSelectorList list = CSSSelectorParser::AdoptSelectorVector(vector);
    EXPECT_TRUE(list.IsValid());
    const LynxCSSSelector* selector = list.First();
    ASSERT_TRUE(selector);
    EXPECT_EQ(test_case.expected,
              ustring_helper::from_string(test_case.getter(selector)));
  }
}

TEST(CSSSelectorParserTest, ImplicitShadowCrossingCombinators) {
  struct ShadowCombinatorTest {
    const char* input;
    std::vector<std::pair<std::string, LynxCSSSelector::RelationType>>
        expectation;
  };

  const ShadowCombinatorTest test_cases[] = {
      {
          "*::placeholder",
          {
              {"placeholder", LynxCSSSelector::kUAShadow},
              {CSSGlobalStarString(), LynxCSSSelector::kSubSelector},
          },
      },
      {
          "::selection",
          {
              {"selection", LynxCSSSelector::kUAShadow},
              {CSSGlobalStarString(), LynxCSSSelector::kSubSelector},
          },
      },
  };

  CSSParserContext context;

  for (auto test_case : test_cases) {
    SCOPED_TRACE(test_case.input);
    CSSTokenizer tokenizer(test_case.input);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    LynxCSSSelectorList list = CSSSelectorParser::AdoptSelectorVector(vector);
    EXPECT_TRUE(list.IsValid());
    const LynxCSSSelector* selector = list.First();
    for (auto sub_expectation : test_case.expectation) {
      ASSERT_TRUE(selector);
      std::string selector_value = selector->Value();
      EXPECT_EQ(sub_expectation.first, selector_value);
      EXPECT_EQ(sub_expectation.second, selector->Relation());
      selector = selector->TagHistory();
    }
    EXPECT_FALSE(selector);
  }
}

TEST(CSSSelectorParserTest, SvgXmlPreservesLinearGradientCaseWhileLynxFolds) {
  // In SvgXml mode, linearGradient and lineargradient stay distinct.
  auto svg_camel =
      CSSSelectorParser::Compile("linearGradient", CSSParserContext::SvgXml());
  auto svg_lower =
      CSSSelectorParser::Compile("lineargradient", CSSParserContext::SvgXml());
  ASSERT_TRUE(svg_camel.IsValid());
  ASSERT_TRUE(svg_lower.IsValid());
  EXPECT_EQ(svg_camel.First()->Value(), "linearGradient");
  EXPECT_EQ(svg_lower.First()->Value(), "lineargradient");
  EXPECT_NE(svg_camel.First()->Value(), svg_lower.First()->Value());
  EXPECT_EQ(svg_camel.SelectorsText(), "linearGradient");
  EXPECT_EQ(svg_lower.SelectorsText(), "lineargradient");

  // In Lynx mode (and default context), tag names continue to be ASCII
  // lowercased.
  auto lynx_camel =
      CSSSelectorParser::Compile("linearGradient", CSSParserContext::Lynx());
  auto lynx_lower =
      CSSSelectorParser::Compile("lineargradient", CSSParserContext::Lynx());
  auto lynx_default = CSSSelectorParser::Compile("linearGradient");
  ASSERT_TRUE(lynx_camel.IsValid());
  ASSERT_TRUE(lynx_lower.IsValid());
  ASSERT_TRUE(lynx_default.IsValid());
  EXPECT_EQ(lynx_camel.First()->Value(), "lineargradient");
  EXPECT_EQ(lynx_lower.First()->Value(), "lineargradient");
  EXPECT_EQ(lynx_default.First()->Value(), "lineargradient");
  EXPECT_EQ(lynx_camel.SelectorsText(), "lineargradient");
}

TEST(CSSSelectorParserTest, SvgXmlComplexAndAttributeAndNestedSelectors) {
  const std::string selector =
      "svg[viewBox=\"0 0 100 100\"] > defs > linearGradient#MainGrad.Fill "
      ":not(radialGradient[gradientUnits=\"userSpaceOnUse\"])";

  auto svg_list =
      CSSSelectorParser::Compile(selector, CSSParserContext::SvgXml());
  ASSERT_TRUE(svg_list.IsValid());
  EXPECT_EQ(svg_list.SelectorsText(), selector);

  // Verify nested :not(radialGradient[gradientUnits=...]) kept exact case.
  const LynxCSSSelector* nested_not = svg_list.First();
  ASSERT_NE(nested_not, nullptr);
  ASSERT_EQ(nested_not->GetPseudoType(), LynxCSSSelector::kPseudoNot);
  ASSERT_NE(nested_not->SelectorList(), nullptr);
  EXPECT_EQ(nested_not->SelectorList()->SelectorsText(),
            "radialGradient[gradientUnits=\"userSpaceOnUse\"]");
  EXPECT_EQ(nested_not->SelectorList()->First()->Value(), "radialGradient");
  ASSERT_NE(nested_not->SelectorList()->First()->TagHistory(), nullptr);
  EXPECT_EQ(nested_not->SelectorList()->First()->TagHistory()->Attribute(),
            "gradientUnits");

  // In Lynx mode, tags and attribute names fold to lowercase while IDs,
  // classes, and attribute values preserve case.
  auto lynx_list =
      CSSSelectorParser::Compile(selector, CSSParserContext::Lynx());
  ASSERT_TRUE(lynx_list.IsValid());
  // cspell:ignore viewbox lineargradient radialgradient gradientunits
  EXPECT_EQ(
      lynx_list.SelectorsText(),
      "svg[viewbox=\"0 0 100 100\"] > defs > lineargradient#MainGrad.Fill "
      ":not(radialgradient[gradientunits=\"userSpaceOnUse\"])");
}

TEST(CSSSelectorParserTest, FromDecodedValidatesAndComputesSpecificity) {
  // Invalid / malformed decoded inputs must yield invalid lists cleanly.
  EXPECT_FALSE(LynxCSSSelectorList::FromDecoded(nullptr, 0).IsValid());
  EXPECT_FALSE(LynxCSSSelectorList::FromDecoded(nullptr, 2).IsValid());
  EXPECT_FALSE(LynxCSSSelectorList::FromDecoded(std::vector<LynxCSSSelector>{})
                   .IsValid());

  {
    // Missing list terminator on final element.
    auto arr = std::make_unique<LynxCSSSelector[]>(1);
    arr[0].SetMatch(LynxCSSSelector::kClass);
    arr[0].SetValue("foo");
    arr[0].SetLastInTagHistory(true);
    arr[0].SetLastInSelectorList(false);
    EXPECT_FALSE(LynxCSSSelectorList::FromDecoded(std::move(arr), 1).IsValid());
  }

  {
    // Premature list terminator before final element.
    auto arr = std::make_unique<LynxCSSSelector[]>(2);
    arr[0].SetMatch(LynxCSSSelector::kClass);
    arr[0].SetValue("a");
    arr[0].SetLastInTagHistory(true);
    arr[0].SetLastInSelectorList(true);
    arr[1].SetMatch(LynxCSSSelector::kClass);
    arr[1].SetValue("b");
    arr[1].SetLastInTagHistory(true);
    arr[1].SetLastInSelectorList(true);
    EXPECT_FALSE(LynxCSSSelectorList::FromDecoded(std::move(arr), 2).IsValid());
  }

  {
    // Valid decoded list without pre-populated specificity gets specificity
    // computed identically to text compilation.
    auto compiled = CSSSelectorParser::Compile(
        "div#hero.card, linearGradient > stop", CSSParserContext::SvgXml());
    ASSERT_TRUE(compiled.IsValid());
    ASSERT_EQ(compiled.FlattenedSize(), 5u);

    std::vector<LynxCSSSelector> decoded;
    decoded.reserve(compiled.FlattenedSize());
    for (size_t i = 0; i < compiled.FlattenedSize(); ++i) {
      LynxCSSSelector item = CloneSelector(compiled.SelectorAt(i));
      item.UpdateSpecificity(0);
      decoded.push_back(std::move(item));
    }

    auto from_decoded = LynxCSSSelectorList::FromDecoded(std::move(decoded));
    ASSERT_TRUE(from_decoded.IsValid());
    ExpectSelectorListsEquivalent(compiled, from_decoded);
    EXPECT_EQ(from_decoded.First()->Specificity(), 0x010101u);
    const LynxCSSSelector* second =
        LynxCSSSelectorList::Next(*from_decoded.First());
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->Specificity(), 0x000002u);
  }
}

static const SelectorTestCase lynx_css_selector_parser_test_data[] = {
    {"div", "div"},
    {":active", ":active"},
    {R"CSS(.\[item\])CSS", ".[item]"},
    {".\\[item\\]", ".[item]"},
    {"div.class", "div.class"},
    {"div:active", "div:active"},
    {"#list:focus", "#list:focus"},
    {"div:hover", "div:hover"},
    {"input::placeholder", "input::placeholder"},
    {"::selection", "::selection"},
    {"#text::selection", "#text::selection"},
    {"#main", "#main"},
    {".a.b.c", ".a.b.c"},
    {"#main div", "#main div"},
    {"#main div .a", "#main div .a"},
    {"div .a.b", "div .a.b"},
    {"view text", "view text"},
    {"div *", "div *"},
    {"div text *", "div text *"},
    {"div[data-id=\"foo\"]", "div[data-id=\"foo\"]"},
    {"a[title]", "a[title]"},
    {"li:nth-child(2n+1)", "li:nth-child(2n+1)"},
    {"div:not(.hidden, #off)", "div:not(.hidden, #off)"},
    {"*", "*"},
};

INSTANTIATE_TEST_SUITE_P(LynxCSSSelectorParserTest, SelectorParseTest,
                         testing::ValuesIn(lynx_css_selector_parser_test_data));

}  // namespace css
}  // namespace lynx

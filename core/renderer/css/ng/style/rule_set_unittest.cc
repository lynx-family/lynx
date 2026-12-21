// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/style/rule_set.h"

#include <utility>
#include <vector>

#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/ng/invalidation/invalidation_set.h"
#include "core/renderer/css/ng/parser/css_parser_token_range.h"
#include "core/renderer/css/ng/parser/css_tokenizer.h"
#include "core/renderer/css/ng/parser/media_query_parser.h"
#include "core/renderer/css/ng/selector/css_parser_context.h"
#include "core/renderer/css/ng/selector/css_selector_parser.h"
#include "core/renderer/css/ng/style/condition_rule.h"
#include "core/renderer/css/ng/supports/supports_evaluator.h"
#include "core/renderer/tasm/testing/mock_attribute_holder.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace css {

namespace {

uint32_t Version(uint16_t major, uint16_t minor) {
  return SupportsEngineVersionNode::PackVersion(major, minor);
}

fml::RefPtr<const SupportsConditionNode> EngineVersion(uint16_t begin_major,
                                                       uint16_t begin_minor,
                                                       uint16_t end_major,
                                                       uint16_t end_minor) {
  return fml::MakeRefCounted<SupportsEngineVersionNode>(
      Version(begin_major, begin_minor), Version(end_major, end_minor));
}

}  // namespace

struct TestFragment {
  TestFragment() : rule_set_(nullptr) {}
  void AddCSSRules(const std::string& input,
                   fml::RefPtr<tasm::CSSParseToken> token = nullptr) {
    CSSParserContext context;
    CSSTokenizer tokenizer(input);
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    size_t flattened_size = CSSSelectorParser::FlattenedSize(vector);
    auto selector_array = std::make_unique<LynxCSSSelector[]>(flattened_size);
    CSSSelectorParser::AdoptSelectorVector(vector, selector_array.get(),
                                           flattened_size);
    rule_set_.AddStyleRule(fml::MakeRefCounted<StyleRule>(
        std::move(selector_array), std::move(token)));
  }
  RuleSet& GetRuleSet() { return rule_set_; }
  RuleSet rule_set_;
};

TEST(RuleSetTest, HostClassChangeSelectsOnlyDependentTargets) {
  TestFragment fragment;
  fragment.AddCSSRules(":host(.active)");
  fragment.AddCSSRules(":host(.active) .label");
  fragment.AddCSSRules(":host(.other) .icon");
  tasm::MockAttributeHolder label("view"), icon("view");
  label.SetClass("label");
  icon.SetClass("icon");

  DescendantInvalidationSet targets;
  const base::String active("active");
  fragment.GetRuleSet().CollectHostInvalidation(
      {RuleSet::HostMutation::kClass, &active}, targets);
  EXPECT_TRUE(targets.InvalidatesSelf());
  EXPECT_TRUE(targets.InvalidatesElement(label));
  EXPECT_FALSE(targets.InvalidatesElement(icon));
}

TEST(RuleSetTest, UniversalRootSuppliesComponentVariables) {
  for (const char* selector : {":root", "*:root"}) {
    SCOPED_TRACE(selector);
    TestFragment fragment;
    auto token =
        fml::MakeRefCounted<tasm::CSSParseToken>(tasm::CSSParserConfigs{});
    token->style_variables().insert_or_assign("--theme-color", "red");
    fragment.AddCSSRules(selector, token);
    EXPECT_EQ(fragment.GetRuleSet().GetRootToken(), token);
  }
}

TEST(RuleSetTest, NegatedHostAncestorInvalidatesTheOuterSubject) {
  TestFragment fragment;
  fragment.AddCSSRules(".label:not(:host(.active) .label)");
  fragment.AddCSSRules(".row:not(.disabled, :not(:host(.active) .row)) .icon");
  fragment.AddCSSRules(".other:not(:host(.inactive) .other)");
  tasm::MockAttributeHolder label("view"), icon("view"), row("view"),
      other("view");
  label.SetClass("label");
  icon.SetClass("icon");
  row.SetClass("row");
  other.SetClass("other");
  DescendantInvalidationSet targets;
  const base::String active("active");
  fragment.GetRuleSet().CollectHostInvalidation(
      {RuleSet::HostMutation::kClass, &active}, targets);
  EXPECT_TRUE(targets.InvalidatesElement(label));
  EXPECT_TRUE(targets.InvalidatesElement(icon));
  EXPECT_FALSE(targets.InvalidatesElement(row));
  EXPECT_FALSE(targets.InvalidatesElement(other));
  EXPECT_FALSE(targets.InvalidatesSelf());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_Id) {
  TestFragment fragment;

  fragment.AddCSSRules("#main");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("main");
  auto rules = rule_set.id_rules(str);
  ASSERT_EQ(1u, rules.size());
  ASSERT_EQ(str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_Nth) {
  TestFragment fragment;

  fragment.AddCSSRules("view:nth-child(1)");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("view");
  auto rules = rule_set.tag_rules(str);
  ASSERT_EQ(1u, rules.size());
  ASSERT_EQ(str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_Pseudo) {
  TestFragment fragment;

  fragment.AddCSSRules("view:hover");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("view");
  auto rules = rule_set.pseudo_rules();
  ASSERT_EQ(1u, rules.size());
  ASSERT_EQ(str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_ClassAndId) {
  TestFragment fragment;

  fragment.AddCSSRules(".item#main");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("main");
  auto rules = rule_set.id_rules(str);
  ASSERT_EQ(1u, rules.size());
  std::string class_str("item");
  ASSERT_EQ(class_str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_IdAndClass) {
  TestFragment fragment;

  fragment.AddCSSRules("#main.item");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("main");
  auto rules = rule_set.id_rules(str);
  ASSERT_EQ(1u, rules.size());
  ASSERT_EQ(str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_AttrAndId) {
  TestFragment fragment;

  fragment.AddCSSRules("[attr]#main");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("main");
  auto rules = rule_set.id_rules(str);
  ASSERT_EQ(1u, rules.size());
  std::string attr_str("attr");
  ASSERT_EQ(attr_str, rules.front().Selector().Attribute());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_TagAndAttrAndId) {
  TestFragment fragment;

  fragment.AddCSSRules("view[attr]#main");
  RuleSet& rule_set = fragment.GetRuleSet();
  std::string str("main");
  auto rules = rule_set.id_rules(str);
  ASSERT_EQ(1u, rules.size());
  std::string tag_str("view");
  ASSERT_EQ(tag_str, rules.front().Selector().Value());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_TagAndAttr) {
  TestFragment fragment;

  fragment.AddCSSRules("view[attr]");
  RuleSet& rule_set = fragment.GetRuleSet();
  ASSERT_EQ(1u, rule_set.attr_rules("attr").size());
  ASSERT_TRUE(rule_set.tag_rules("view").empty());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_AttrAndClass) {
  TestFragment fragment;

  fragment.AddCSSRules("[attr].item");
  RuleSet& rule_set = fragment.GetRuleSet();
  ASSERT_TRUE(rule_set.attr_rules("attr").empty());
  ASSERT_EQ(1u, rule_set.class_rules("item").size());
}

TEST(RuleSetTest, FindBestRuleSetAndAdd_PlaceholderPseudo) {
  TestFragment fragment;

  fragment.AddCSSRules("::placeholder");
  fragment.AddCSSRules("input::placeholder");
  RuleSet& rule_set = fragment.GetRuleSet();
  auto rules = rule_set.pseudo_rules();
  ASSERT_EQ(2u, rules.size());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_DirectAdjacent) {
  TestFragment fragment;
  fragment.AddCSSRules(".a + .b");
  EXPECT_TRUE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_NoAdjacent) {
  TestFragment fragment;
  fragment.AddCSSRules(".a .b");
  EXPECT_FALSE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_ChildCombinator) {
  TestFragment fragment;
  fragment.AddCSSRules(".a > .b");
  EXPECT_FALSE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_IndirectAdjacent) {
  TestFragment fragment;
  fragment.AddCSSRules(".a ~ .b");
  EXPECT_FALSE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_SimpleSelector) {
  TestFragment fragment;
  fragment.AddCSSRules(".a");
  EXPECT_FALSE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_MixedRules) {
  TestFragment fragment;
  fragment.AddCSSRules(".a .b");
  EXPECT_FALSE(fragment.GetRuleSet().HasAdjacentSiblingRules());
  fragment.AddCSSRules(".c + .d");
  EXPECT_TRUE(fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, HasAdjacentSiblingRules_MergedDeps) {
  TestFragment parent_fragment;
  parent_fragment.AddCSSRules(".a .b");
  EXPECT_FALSE(parent_fragment.GetRuleSet().HasAdjacentSiblingRules());

  TestFragment dep_fragment;
  dep_fragment.AddCSSRules(".c + .d");
  EXPECT_TRUE(dep_fragment.GetRuleSet().HasAdjacentSiblingRules());

  parent_fragment.GetRuleSet().Merge(dep_fragment.GetRuleSet());
  EXPECT_TRUE(parent_fragment.GetRuleSet().HasAdjacentSiblingRules());
}

TEST(RuleSetTest, SupportsConditionWithoutEvaluatorDoesNotPoisonCache) {
  auto condition_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  condition_rule->SetSupportsCondition(EngineVersion(4, 0, 5, 0));

  EXPECT_FALSE(condition_rule->MatchesSupportsCondition(nullptr));

  SupportsEvaluator evaluator(Version(4, 0), {});
  EXPECT_TRUE(condition_rule->MatchesSupportsCondition(&evaluator));
}

TEST(RuleSetTest, SupportsConditionResultIsCached) {
  auto condition_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  condition_rule->SetSupportsCondition(EngineVersion(4, 0, 5, 0));

  SupportsEvaluator matching_evaluator(Version(4, 0), {});
  EXPECT_TRUE(condition_rule->MatchesSupportsCondition(&matching_evaluator));

  SupportsEvaluator non_matching_evaluator(Version(5, 0), {});
  EXPECT_TRUE(
      condition_rule->MatchesSupportsCondition(&non_matching_evaluator));
}

TEST(RuleSetTest, HasMediaQueryRulesIncludesMergedDeps) {
  TestFragment parent_fragment;
  TestFragment dep_fragment;

  auto condition_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  condition_rule->SetMediaQueries(
      MediaQueryParser::ParseMediaQuerySet("(min-width: 100px)"));
  dep_fragment.GetRuleSet().AddConditionRule(std::move(condition_rule));

  EXPECT_FALSE(parent_fragment.GetRuleSet().HasMediaQueryRules());
  parent_fragment.GetRuleSet().Merge(dep_fragment.GetRuleSet());
  EXPECT_TRUE(parent_fragment.GetRuleSet().HasMediaQueryRules());
}

TEST(RuleSetTest, ForEachConditionRuleVisitsDepsBeforeOwnRules) {
  TestFragment parent_fragment;
  TestFragment dep_fragment;

  auto dep_condition_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  dep_condition_rule->SetMediaQueries(
      MediaQueryParser::ParseMediaQuerySet("(min-width: 100px)"));
  dep_fragment.GetRuleSet().AddConditionRule(std::move(dep_condition_rule));

  auto own_condition_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  own_condition_rule->SetMediaQueries(
      MediaQueryParser::ParseMediaQuerySet("(min-width: 200px)"));
  parent_fragment.GetRuleSet().AddConditionRule(std::move(own_condition_rule));

  parent_fragment.GetRuleSet().Merge(dep_fragment.GetRuleSet());

  std::vector<std::string> visited;
  parent_fragment.GetRuleSet().ForEachConditionRule(
      [&visited](const ConditionRule& rule) {
        visited.push_back(rule.MediaQueries()->Serialize());
      });

  ASSERT_EQ(visited.size(), 2U);
  EXPECT_EQ(visited[0], "(min-width: 100px)");
  EXPECT_EQ(visited[1], "(min-width: 200px)");
}

TEST(RuleSetTest, NonHostRuleSetSkipsHostAndMatchesDescendants) {
  TestFragment fragment;
  fragment.AddCSSRules(".active");
  fragment.AddCSSRules(".parent .child");
  fragment.AddCSSRules("::placeholder");
  fragment.AddCSSRules("*");

  const RuleSet& rule_set = fragment.GetRuleSet();
  EXPECT_EQ(rule_set.GetFeatureFlags() &
                (RuleSet::kHasHostRules | RuleSet::kHasHostSelectors |
                 RuleSet::kHasHostDependentRules),
            0U);

  tasm::MockAttributeHolder host("view"), child("view"), placeholder("view");
  host.SetClass("active");
  child.SetParent(&host);
  child.SetClass("child");
  placeholder.SetPseudoElementOwner(&host);
  placeholder.AddPseudoState(tasm::kPseudoStatePlaceHolder);

  base::Vector<MatchedRule> matched;
  unsigned level = 0;
  rule_set.MatchStyles(&host, level, matched, nullptr, nullptr, &host);
  EXPECT_TRUE(matched.empty());

  rule_set.MatchStyles(&placeholder, level, matched, nullptr, nullptr, &host);
  EXPECT_TRUE(matched.empty());

  rule_set.MatchStyles(&child, level, matched, nullptr, nullptr, &host);
  EXPECT_EQ(matched.size(), 1U);  // Only "*" matches; ".parent .child" misses.

  matched.clear();
  rule_set.MatchOwnStyles(&host, 0, matched, &host);
  EXPECT_TRUE(matched.empty());
}

TEST(RuleSetTest, BareHostDescendantSetsHostSelectorsWithoutHostRules) {
  TestFragment fragment;
  fragment.AddCSSRules(":host .child");
  fragment.AddCSSRules(":host > .direct");

  const RuleSet& rule_set = fragment.GetRuleSet();
  EXPECT_TRUE(rule_set.GetFeatureFlags() & RuleSet::kHasHostSelectors);
  EXPECT_FALSE(rule_set.GetFeatureFlags() & RuleSet::kHasHostRules);
  EXPECT_FALSE(rule_set.GetFeatureFlags() & RuleSet::kHasHostDependentRules);

  tasm::MockAttributeHolder host("view"), direct("view"), leaf("view");
  direct.SetParent(&host);
  direct.SetClass("direct");
  leaf.SetParent(&direct);
  leaf.SetClass("child");

  base::Vector<MatchedRule> matched;
  unsigned level = 0;
  rule_set.MatchStyles(&host, level, matched, nullptr, nullptr, &host);
  EXPECT_TRUE(matched.empty());

  rule_set.MatchStyles(&direct, level, matched, nullptr, nullptr, &host);
  EXPECT_EQ(matched.size(), 1U);

  matched.clear();
  rule_set.MatchStyles(&leaf, level, matched, nullptr, nullptr, &host);
  EXPECT_EQ(matched.size(), 1U);

  matched.clear();
  rule_set.MatchStyles(&direct, level, matched, nullptr, nullptr, nullptr);
  EXPECT_TRUE(matched.empty());
}

TEST(RuleSetTest, HostRulesMatchAcrossDepsAndConditionRules) {
  TestFragment root_fragment;
  TestFragment dep_fragment;
  dep_fragment.AddCSSRules(":host");
  dep_fragment.AddCSSRules(":host(.active) .child");
  root_fragment.GetRuleSet().Merge(dep_fragment.GetRuleSet());

  auto media_rule = fml::MakeRefCounted<ConditionRule>(nullptr);
  media_rule->SetMediaQueries(
      MediaQueryParser::ParseMediaQuerySet("(min-width: 100px)"));
  {
    CSSParserContext context;
    CSSTokenizer tokenizer(":host(.active)::placeholder");
    const auto tokens = tokenizer.TokenizeToEOF();
    CSSParserTokenRange range(tokens);
    LynxCSSSelectorVector vector =
        CSSSelectorParser::ParseSelector(range, &context);
    size_t flattened_size = CSSSelectorParser::FlattenedSize(vector);
    auto selector_array = std::make_unique<LynxCSSSelector[]>(flattened_size);
    CSSSelectorParser::AdoptSelectorVector(vector, selector_array.get(),
                                           flattened_size);
    media_rule->AddStyleRule(
        fml::MakeRefCounted<StyleRule>(std::move(selector_array), nullptr));
  }
  root_fragment.GetRuleSet().AddConditionRule(std::move(media_rule));
  root_fragment.AddCSSRules(":not(:host(.other))");
  root_fragment.AddCSSRules(".child:not(:host(.active) .child)");

  const RuleSet& rule_set = root_fragment.GetRuleSet();
  EXPECT_TRUE(rule_set.GetFeatureFlags() & RuleSet::kHasHostRules);
  EXPECT_TRUE(rule_set.GetFeatureFlags() & RuleSet::kHasHostSelectors);
  EXPECT_TRUE(rule_set.GetFeatureFlags() & RuleSet::kHasHostDependentRules);

  tasm::MockAttributeHolder host("view"), child("view"), placeholder("view");
  host.SetClass("active");
  child.SetParent(&host);
  child.SetClass("child");
  placeholder.SetPseudoElementOwner(&host);
  placeholder.AddPseudoState(tasm::kPseudoStatePlaceHolder);

  base::Vector<MatchedRule> matched;
  unsigned level = 0;
  rule_set.MatchStyles(&host, level, matched, nullptr, nullptr, &host);
  EXPECT_EQ(matched.size(), 2U);  // :host and :not(:host(.other))

  matched.clear();
  level = 0;
  rule_set.MatchStyles(&placeholder, level, matched, nullptr, nullptr, &host);
  EXPECT_EQ(matched.size(), 1U);  // :host(.active)::placeholder

  matched.clear();
  level = 0;
  rule_set.MatchStyles(&child, level, matched, nullptr, nullptr, &host);
  // :host(.active) .child and :not(:host(.other)) match; .child:not(...) does
  // not.
  EXPECT_EQ(matched.size(), 2U);

  matched.clear();
  level = 0;
  rule_set.MatchStyles(&host, level, matched, nullptr, nullptr, nullptr);
  EXPECT_EQ(matched.size(), 1U);  // Only :not(:host(.other)) matches document.
}

}  // namespace css
}  // namespace lynx

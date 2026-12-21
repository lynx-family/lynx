// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/style/rule_set.h"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/renderer/css/css_property.h"
#include "core/renderer/css/ng/css_ng_utils.h"
#include "core/renderer/css/ng/invalidation/rule_invalidation_set.h"
#include "core/renderer/css/ng/matcher/selector_matcher.h"
#include "core/renderer/css/ng/media_query/media_query_evaluator.h"
#include "core/renderer/css/ng/media_query/media_query_set.h"
#include "core/renderer/css/ng/style/condition_rule.h"
#include "core/renderer/css/shared_css_fragment.h"

namespace lynx {
namespace css {

RuleSet::RuleSet(tasm::SharedCSSFragment* fragment) : fragment_(fragment) {}

RuleSet::~RuleSet() = default;

void RuleSet::Merge(const RuleSet& rule_set) {
  deps_.push_back(&rule_set);
  feature_flags_ |= rule_set.GetFeatureFlags();
}

enum class MatchMode { kNoHost, kWithHost, kHostPseudo };

template <MatchMode kMode>
static void MatchKey(StyleNode* node, StyleNode* shadow_host,
                     const CompactRuleDataVector& list, unsigned level,
                     base::Vector<MatchedRule>& matched) {
  for (const auto& rule : list) {
    if constexpr (kMode == MatchMode::kHostPseudo) {
      // The synthetic node isn't itself the host. Only e.g. :host::placeholder,
      // not * or ::placeholder in its shadow sheet, may style the host's
      // pseudo.
      if (rule.Selector().Match() != LynxCSSSelector::kPseudoElement ||
          !rule.Selector().CompoundMatchesShadowHost()) {
        continue;
      }
    }
    bool ok;
    if constexpr (kMode == MatchMode::kNoHost) {
      ok = SelectorMatcher::Match(&rule.Selector(), node);
    } else {
      ok = SelectorMatcher::MatchWithShadowHost(&rule.Selector(), node,
                                                shadow_host);
    }
    if (ok) {
      // Avoid copying the RuleData, only used in the local scope
      matched.emplace_back(&rule, level);
    }
  }
}

template <MatchMode kMode>
static void MatchKey(
    StyleNode* node, StyleNode* shadow_host, const std::string& key,
    const std::unordered_map<std::string, CompactRuleDataVector>& map,
    unsigned level, base::Vector<MatchedRule>& matched) {
  if (key.empty()) return;

  auto list = map.find(key);
  if (list != map.end()) {
    MatchKey<kMode>(node, shadow_host, list->second, level, matched);
  }
}

void RuleSet::AddToRuleSet(const std::string& text,
                           const fml::RefPtr<tasm::CSSParseToken>& token) {
  auto selector_array = std::make_unique<LynxCSSSelector[]>(1);
  selector_array[0].SetValue(text);
  selector_array[0].SetMatch(LynxCSSSelector::MatchType::kClass);
  selector_array[0].SetLastInTagHistory(true);
  selector_array[0].SetLastInSelectorList(true);
  AddStyleRule(
      fml::MakeRefCounted<StyleRule>(std::move(selector_array), token));
}

void RuleSet::MatchStyles(StyleNode* node, unsigned& level,
                          base::Vector<MatchedRule>& output,
                          const MediaQueryEvaluator* media_query_evaluator,
                          const SupportsEvaluator* supports_evaluator,
                          StyleNode* shadow_host) const {
  if (!shadow_host) {
    MatchStylesImpl<false>(node, level, output, media_query_evaluator,
                           supports_evaluator, nullptr);
    return;
  }
  if ((node == shadow_host || node->PseudoElementOwner() == shadow_host) &&
      !(feature_flags_ & kHasHostRules)) {
    return;
  }
  if (!(feature_flags_ & kHasHostSelectors)) {
    MatchStylesImpl<false>(node, level, output, media_query_evaluator,
                           supports_evaluator, nullptr);
    return;
  }
  MatchStylesImpl<true>(node, level, output, media_query_evaluator,
                        supports_evaluator, shadow_host);
}

template <bool kWithShadowHost>
void RuleSet::MatchStylesImpl(StyleNode* node, unsigned& level,
                              base::Vector<MatchedRule>& output,
                              const MediaQueryEvaluator* media_query_evaluator,
                              const SupportsEvaluator* supports_evaluator,
                              StyleNode* shadow_host) const {
  for (const auto* dep : deps_) {
    if constexpr (kWithShadowHost) {
      dep->MatchStyles(node, level, output, media_query_evaluator,
                       supports_evaluator, shadow_host);
    } else {
      dep->MatchStylesImpl<false>(node, level, output, media_query_evaluator,
                                  supports_evaluator, nullptr);
    }
  }
  ++level;
  if constexpr (kWithShadowHost) {
    MatchOwnStyles(node, level, output, shadow_host);
  } else {
    MatchOwnStylesImpl<false>(node, level, output, nullptr);
  }
  for (const auto& condition_rule : condition_rules_) {
    // Media query evaluation keeps the legacy fallback: without viewport
    // values, structured media rules still match.
    if (media_query_evaluator && condition_rule->HasStructuredMediaQuery() &&
        !media_query_evaluator->Eval(condition_rule->MediaQueries().get())) {
      continue;
    }
    // @supports should fail closed if the evaluator is absent or returns false.
    if (!condition_rule->MatchesSupportsCondition(supports_evaluator)) {
      continue;
    }
    if constexpr (kWithShadowHost) {
      condition_rule->GetRuleSet().MatchOwnStyles(node, level, output,
                                                  shadow_host);
    } else {
      condition_rule->GetRuleSet().MatchOwnStylesImpl<false>(node, level,
                                                             output, nullptr);
    }
  }
}

void RuleSet::MatchOwnStyles(StyleNode* node, unsigned level,
                             base::Vector<MatchedRule>& output,
                             StyleNode* shadow_host) const {
  if (!shadow_host) {
    MatchOwnStylesImpl<false>(node, level, output, nullptr);
    return;
  }
  const bool is_host = (node == shadow_host);
  const bool host_pseudo =
      !is_host && node->PseudoElementOwner() == shadow_host;
  if (is_host || host_pseudo) {
    if (!(feature_flags_ & kHasHostRules)) return;
    if (is_host) {
      if (!universal_rules_.empty()) {
        MatchKey<MatchMode::kWithHost>(node, shadow_host, universal_rules_,
                                       level, output);
      }
      return;
    }
    if (!universal_rules_.empty()) {
      MatchKey<MatchMode::kHostPseudo>(node, shadow_host, universal_rules_,
                                       level, output);
    }
    if (!pseudo_rules_.empty() &&
        node->GetPseudoState() != tasm::kPseudoStateNone) {
      MatchKey<MatchMode::kHostPseudo>(node, shadow_host, pseudo_rules_, level,
                                       output);
    }
    return;
  }
  if (!(feature_flags_ & kHasHostSelectors)) {
    MatchOwnStylesImpl<false>(node, level, output, nullptr);
    return;
  }
  MatchOwnStylesImpl<true>(node, level, output, shadow_host);
}

template <bool kWithShadowHost>
void RuleSet::MatchOwnStylesImpl(StyleNode* node, unsigned level,
                                 base::Vector<MatchedRule>& output,
                                 StyleNode* shadow_host) const {
  constexpr MatchMode kMode =
      kWithShadowHost ? MatchMode::kWithHost : MatchMode::kNoHost;
  if (!universal_rules_.empty()) {
    MatchKey<kMode>(node, shadow_host, universal_rules_, level, output);
  }
  if (!pseudo_rules_.empty() &&
      node->GetPseudoState() != tasm::kPseudoStateNone) {
    MatchKey<kMode>(node, shadow_host, pseudo_rules_, level, output);
  }
  if (!tag_rules_.empty()) {
    MatchKey<kMode>(node, shadow_host, node->tag().str(), tag_rules_, level,
                    output);
  }
  if (!class_rules_.empty()) {
    for (const auto& c : node->classes()) {
      MatchKey<kMode>(node, shadow_host, c.str(), class_rules_, level, output);
    }
  }
  if (!id_rules_.empty()) {
    MatchKey<kMode>(node, shadow_host, node->idSelector().str(), id_rules_,
                    level, output);
  }
}

void RuleSet::AddHostRuleFeatures(const LynxCSSSelector& selector,
                                  const LynxCSSSelector* outer_subject) {
  // Only the leftmost compound can match the host from inside this scope.
  const auto* compound = &selector;
  const auto* originating_element = outer_subject ? outer_subject : &selector;
  for (auto* simple = &selector; simple; simple = simple->TagHistory()) {
    if (simple->Relation() != LynxCSSSelector::kSubSelector) {
      compound = simple->TagHistory();
      // Pseudo-element style is recomputed on its originating DOM element.
      if (!outer_subject && simple->Relation() == LynxCSSSelector::kUAShadow) {
        originating_element = compound;
      }
    }
    if (simple->GetPseudoType() == LynxCSSSelector::kPseudoNot) {
      for (auto* nested = simple->SelectorListSelector(); nested;
           nested = LynxCSSSelectorList::Next(*nested)) {
        AddHostRuleFeatures(*nested, originating_element);
      }
    }
  }
  if (!compound || (outer_subject && compound == &selector) ||
      compound->Match() != LynxCSSSelector::kPseudoClass ||
      (compound->GetPseudoType() != LynxCSSSelector::kPseudoHost &&
       compound->GetPseudoType() != LynxCSSSelector::kPseudoNot) ||
      !compound->CompoundMatchesShadowHost()) {
    return;
  }
  feature_flags_ |= kHasHostSelectors;
  if (compound == originating_element) feature_flags_ |= kHasHostRules;
  for (auto* simple = compound; simple; simple = simple->TagHistory()) {
    if (simple->SelectorListSelector()) {
      // A bare :host is invariant under host mutations. Functional selectors
      // can depend on classes, IDs, or pseudo-states, including via :not().
      feature_flags_ |= kHasHostDependentRules;
      if (!host_dependencies_) {
        host_dependencies_ = std::make_unique<base::Vector<HostDependency>>();
      }
      host_dependencies_->push_back(
          HostDependency{compound, originating_element});
      return;
    }
  }
}

bool RuleSet::HostMutation::Matches(const LynxCSSSelector& selector) const {
  switch (kind) {
    case kClass:
    case kClassList: {
      if (selector.Match() != LynxCSSSelector::kClass) return false;
      if (kind == kClass) return selector.Value() == names.key->str();
      const auto contains = [&](const tasm::ClassList& list) {
        return std::any_of(list.begin(), list.end(), [&](const auto& name) {
          return name.str() == selector.Value();
        });
      };
      return contains(*classes.previous) != contains(*classes.next);
    }
    case kId:
      return selector.Match() == LynxCSSSelector::kId &&
             (selector.Value() == names.previous->str() ||
              selector.Value() == names.key->str());
    case kPseudo:
      return (selector.GetPseudoType() == LynxCSSSelector::kPseudoActive &&
              (states & tasm::kPseudoStateActive)) ||
             (selector.GetPseudoType() == LynxCSSSelector::kPseudoFocus &&
              (states & tasm::kPseudoStateFocus)) ||
             (selector.GetPseudoType() == LynxCSSSelector::kPseudoHover &&
              (states & tasm::kPseudoStateHover));
  }
  return false;
}

static bool HostCompoundAffected(const LynxCSSSelector& compound,
                                 const RuleSet::HostMutation& changed) {
  for (auto* simple = &compound; simple; simple = simple->TagHistory()) {
    if (changed.Matches(*simple)) return true;
    for (auto* nested = simple->SelectorListSelector(); nested;
         nested = LynxCSSSelectorList::Next(*nested)) {
      if (HostCompoundAffected(*nested, changed)) return true;
    }
  }
  return false;
}

void RuleSet::CollectHostInvalidation(
    const HostMutation& changed, DescendantInvalidationSet& targets) const {
  if (!(feature_flags_ & kHasHostDependentRules)) return;
  if (host_dependencies_) {
    for (const auto& dependency : *host_dependencies_) {
      if (!HostCompoundAffected(*dependency.compound, changed)) continue;
      if (dependency.subject == dependency.compound) {
        targets.SetInvalidatesSelf();
      } else {
        RuleInvalidationSet::AddSubjectFeatures(*dependency.subject, targets);
      }
    }
  }
  for (const auto* dep : deps_) dep->CollectHostInvalidation(changed, targets);
  for (const auto& rule : condition_rules_) {
    rule->GetRuleSet().CollectHostInvalidation(changed, targets);
  }
}

void RuleSet::AddStyleRule(fml::RefPtr<StyleRule> rule, CascadeLayer* layer) {
  if (rule == nullptr) return;

  uint32_t position = rule_count_;
  if (rule->Position() > 0) {
    position = rule->Position();
  }

  for (unsigned selector_index = 0; selector_index != UINT_MAX;
       selector_index = rule->IndexOfNextSelectorAfter(selector_index)) {
    RuleData rule_data(rule, selector_index, position, layer);
    ++rule_count_;
    const auto& selector = rule->SelectorAt(selector_index);
    if (!selector.IsLastInTagHistory() ||
        selector.Match() == LynxCSSSelector::kPseudoClass) {
      AddHostRuleFeatures(selector);
    }
    AddToRuleSetInternal(selector, rule_data);
    if (!fragment_) continue;
    RuleInvalidationSet* set = fragment_->GetRuleInvalidationSet();
    if (!set) continue;
    set->AddSelector(selector);
  }
}

void RuleSet::AddConditionRule(fml::RefPtr<ConditionRule> rule) {
  if (rule == nullptr) return;
  if (rule->HasStructuredMediaQuery()) {
    feature_flags_ |= kHasMediaQuery;
  }
  if (rule->HasStructuredSupportsRules()) {
    feature_flags_ |= kHasSupports;
  }
  feature_flags_ |= rule->GetRuleSet().GetFeatureFlags();
  condition_rules_.emplace_back(std::move(rule));
}

void RuleSet::AddToRuleSet(
    const std::string& key,
    std::unordered_map<std::string, CompactRuleDataVector>& map,
    const RuleData& rule) {
  map[key].push_back(rule);
}

static void ExtractSelector(const LynxCSSSelector* selector, std::string& id,
                            std::string& class_name, std::string& attr_name,
                            std::string& attr_value, std::string& tag_name,
                            LynxCSSSelector::PseudoType& pseudo_type) {
  switch (selector->Match()) {
    case LynxCSSSelector::kId:
      id = selector->Value();
      break;
    case LynxCSSSelector::kClass:
      class_name = selector->Value();
      break;
    case LynxCSSSelector::kTag:
      if (selector->Value() != CSSGlobalStarString())
        tag_name = selector->Value();
      break;
    case LynxCSSSelector::kPseudoClass:
    case LynxCSSSelector::kPseudoElement:
      switch (selector->GetPseudoType()) {
        case LynxCSSSelector::kPseudoActive:
        case LynxCSSSelector::kPseudoFocus:
        case LynxCSSSelector::kPseudoHover:
        case LynxCSSSelector::kPseudoPlaceholder:
        case LynxCSSSelector::kPseudoSelection:
          pseudo_type = selector->GetPseudoType();
          break;
        default:
          break;
      }
      break;
    case LynxCSSSelector::kAttributeExact:
    case LynxCSSSelector::kAttributeSet:
    case LynxCSSSelector::kAttributeHyphen:
    case LynxCSSSelector::kAttributeList:
    case LynxCSSSelector::kAttributeContain:
    case LynxCSSSelector::kAttributeBegin:
    case LynxCSSSelector::kAttributeEnd:
      attr_name = selector->Attribute();
      attr_value = selector->Value();
      break;
    default:
      break;
  }
}

static const LynxCSSSelector* ExtractBestSelector(
    const LynxCSSSelector& selector, std::string& id, std::string& class_name,
    std::string& attr_name, std::string& attr_value, std::string& tag_name,
    LynxCSSSelector::PseudoType& pseudo_type) {
  const LynxCSSSelector* it = &selector;
  for (; it && it->Relation() == LynxCSSSelector::kSubSelector;
       it = it->TagHistory()) {
    ExtractSelector(it, id, class_name, attr_name, attr_value, tag_name,
                    pseudo_type);
  }
  if (it) {
    ExtractSelector(it, id, class_name, attr_name, attr_value, tag_name,
                    pseudo_type);
  }
  return it;
}

bool RuleSet::AddToRuleSetInternal(const LynxCSSSelector& selector,
                                   const RuleData& rule_data) {
  std::string id;
  std::string class_name;
  std::string attr_name;
  std::string attr_value;
  std::string tag_name;
  LynxCSSSelector::PseudoType pseudo_type = LynxCSSSelector::kPseudoUnknown;

  const LynxCSSSelector* best = ExtractBestSelector(
      selector, id, class_name, attr_name, attr_value, tag_name, pseudo_type);
  if (best && best->Relation() == LynxCSSSelector::kDirectAdjacent) {
    has_adjacent_sibling_rules_ = true;
  }

  // Prefer rule sets in order of most likely to apply infrequently.
  if (!id.empty()) {
    AddToRuleSet(id, id_rules_, rule_data);
    return true;
  }

  if (!class_name.empty()) {
    AddToRuleSet(class_name, class_rules_, rule_data);
    return true;
  }

  if (!attr_name.empty()) {
    AddToRuleSet(attr_name, attr_rules_, rule_data);
    return true;
  }

  if (pseudo_type != LynxCSSSelector::kPseudoUnknown) {
    feature_flags_ |= kHasPseudoRules;
    pseudo_rules_.push_back(rule_data);
    return true;
  }

  if (!tag_name.empty()) {
    AddToRuleSet(tag_name, tag_rules_, rule_data);
    return true;
  }

  universal_rules_.push_back(rule_data);
  return false;
}

fml::RefPtr<tasm::CSSParseToken> RuleSet::GetRootToken() {
  auto iter = std::find_if(universal_rules_.begin(), universal_rules_.end(),
                           [](const RuleData& rd) {
                             return rd.Selector().GetPseudoType() ==
                                    LynxCSSSelector::PseudoType::kPseudoRoot;
                           });
  if (iter != universal_rules_.end()) {
    return iter->Rule()->Token();
  }
  return nullptr;
}

}  // namespace css
}  // namespace lynx

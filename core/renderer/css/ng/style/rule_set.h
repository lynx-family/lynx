// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_CSS_NG_STYLE_RULE_SET_H_
#define CORE_RENDERER_CSS_NG_STYLE_RULE_SET_H_

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/include/fml/memory/ref_counted.h"
#include "base/include/vector.h"
#include "core/base/lynx_export.h"
#include "core/renderer/css/ng/style/rule_data.h"
#include "core/renderer/css/style_node.h"

namespace lynx {

namespace tasm {
class CSSParseToken;
class SharedCSSFragment;
}  // namespace tasm

namespace css {

class ConditionRule;
class DescendantInvalidationSet;
class MediaQueryEvaluator;
class RuleInvalidationSet;
class SupportsEvaluator;

struct MatchedRule {
  MatchedRule(const RuleData* rule_data, unsigned index)
      : rule_data_(rule_data) {
    position_ = (static_cast<uint64_t>(index) << RuleData::kPositionBits) +
                rule_data_->Position();
  }

  const RuleData* Data() const { return rule_data_; }
  uint64_t Position() const { return position_; }
  unsigned Specificity() const { return rule_data_->Specificity(); }
  uint16_t LayerOrder() const { return layer_order_; }
  void SetLayerOrder(uint16_t order) { layer_order_ = order; }

 private:
  const RuleData* rule_data_;
  uint64_t position_;
  uint16_t layer_order_ = CascadeLayer::kImplicitOuterLayerOrder;
};

using CompactRuleDataVector = base::InlineVector<RuleData, 2>;

class RuleSet {
 public:
  explicit RuleSet(tasm::SharedCSSFragment* fragment);
  ~RuleSet();

  void MatchStyles(StyleNode* node, unsigned& level,
                   base::Vector<MatchedRule>& output,
                   const MediaQueryEvaluator* media_query_evaluator,
                   const SupportsEvaluator* supports_evaluator,
                   StyleNode* shadow_host = nullptr) const;

  LYNX_EXPORT_FOR_DEVTOOL void MatchOwnStyles(
      StyleNode* node, unsigned level, base::Vector<MatchedRule>& output,
      StyleNode* shadow_host = nullptr) const;

  void AddToRuleSet(const std::string& text,
                    const fml::RefPtr<tasm::CSSParseToken>& token);

  void Merge(const RuleSet& rule_set);

  void AddStyleRule(fml::RefPtr<StyleRule> rule, CascadeLayer* layer = nullptr);

  void AddConditionRule(fml::RefPtr<ConditionRule> rule);

  fml::RefPtr<tasm::CSSParseToken> GetRootToken();

  const auto& id_rules(const std::string& key) { return id_rules_[key]; }

  const auto& class_rules(const std::string& key) { return class_rules_[key]; }

  const auto& attr_rules(const std::string& key) { return attr_rules_[key]; }

  const auto& tag_rules(const std::string& key) { return tag_rules_[key]; }

  const auto& pseudo_rules() { return pseudo_rules_; }

  const auto& universal_rules() { return universal_rules_; }

  bool HasAdjacentSiblingRules() const {
    if (has_adjacent_sibling_rules_) return true;
    for (const auto* dep : deps_) {
      if (dep->HasAdjacentSiblingRules()) return true;
    }
    return false;
  }

  bool HasCascadeLayers() const {
    return GetFeatureFlags() & kHasCascadeLayers;
  }

  // True when this rule set (or any merged dep) contains at least one
  // ConditionRule carrying a parsed @media query set. Callers can use this
  // as an O(1) gate to decide whether constructing a MediaQueryEvaluator is
  // worthwhile before invoking MatchStyles.
  bool HasMediaQueryRules() const { return GetFeatureFlags() & kHasMediaQuery; }

  bool HasSupportsRules() const { return GetFeatureFlags() & kHasSupports; }

  enum FeatureFlags : uint8_t {
    kNoFeatures = 0,
    kHasCascadeLayers = 1 << 0,
    kHasMediaQuery = 1 << 1,
    kHasSupports = 1 << 2,
    kHasPseudoRules = 1 << 3,
    kHasHostRules = 1 << 4,
    kHasHostDependentRules = 1 << 5,
    kHasHostSelectors = 1 << 6,
  };

  void AddFeatureFlag(FeatureFlags feature_flag) {
    feature_flags_ |= feature_flag;
  }

  uint8_t GetFeatureFlags() const { return feature_flags_; }

  struct HostMutation {
    enum Kind { kClass, kClassList, kId, kPseudo };
    HostMutation(Kind kind, const base::String* key,
                 const base::String* previous = nullptr)
        : kind(kind), names{key, previous} {}
    HostMutation(const tasm::ClassList& previous, const tasm::ClassList& next)
        : kind(kClassList), classes{&previous, &next} {}
    explicit HostMutation(tasm::PseudoState states)
        : kind(kPseudo), states(states) {}

    bool Matches(const LynxCSSSelector&) const;

   private:
    Kind kind;
    union {
      struct {
        const base::String* key;
        const base::String* previous;
      } names;
      struct {
        const tasm::ClassList* previous;
        const tasm::ClassList* next;
      } classes;
      tasm::PseudoState states;
    };
  };
  void CollectHostInvalidation(const HostMutation& changed,
                               DescendantInvalidationSet& targets) const;

  template <typename ForEachConditionalRuleVisitor>
  void ForEachConditionRule(ForEachConditionalRuleVisitor&& visitor) const {
    for (const auto* dep : deps_) {
      dep->ForEachConditionRule(visitor);
    }
    for (const auto& rule : condition_rules_) {
      if (rule) {
        visitor(*rule);
      }
    }
  }

  // A style rule can be indexed by several selector maps. Expose each rule
  // once for consumers that need to serialize the decoded rule tree.
  template <typename ForEachStyleRuleVisitor>
  void ForEachStyleRule(ForEachStyleRuleVisitor&& visitor) const {
    for (const auto* dep : deps_) {
      dep->ForEachStyleRule(visitor);
    }

    std::unordered_set<const StyleRule*> visited;
    auto visit = [&visitor, &visited](const CompactRuleDataVector& rules) {
      for (const auto& rule_data : rules) {
        const auto* rule = rule_data.Rule();
        if (rule != nullptr && visited.insert(rule).second) {
          visitor(*rule, rule_data.Layer());
        }
      }
    };

    for (const auto& entry : id_rules_) {
      visit(entry.second);
    }
    for (const auto& entry : class_rules_) {
      visit(entry.second);
    }
    for (const auto& entry : attr_rules_) {
      visit(entry.second);
    }
    for (const auto& entry : tag_rules_) {
      visit(entry.second);
    }
    visit(pseudo_rules_);
    visit(universal_rules_);
  }

  const std::vector<const RuleSet*>& deps() const { return deps_; }
  tasm::SharedCSSFragment* fragment() const { return fragment_; }

 private:
  template <bool kWithShadowHost>
  void MatchStylesImpl(StyleNode* node, unsigned& level,
                       base::Vector<MatchedRule>& output,
                       const MediaQueryEvaluator* media_query_evaluator,
                       const SupportsEvaluator* supports_evaluator,
                       StyleNode* shadow_host) const;
  template <bool kWithShadowHost>
  void MatchOwnStylesImpl(StyleNode* node, unsigned level,
                          base::Vector<MatchedRule>& output,
                          StyleNode* shadow_host) const;

  void AddHostRuleFeatures(const LynxCSSSelector& selector,
                           const LynxCSSSelector* outer_subject = nullptr);
  struct HostDependency {
    const LynxCSSSelector* compound;
    const LynxCSSSelector* subject;
  };

  bool AddToRuleSetInternal(const LynxCSSSelector& component,
                            const RuleData& rule);

  static void AddToRuleSet(
      const std::string& key,
      std::unordered_map<std::string, CompactRuleDataVector>& map,
      const RuleData& rule);

  std::unordered_map<std::string, CompactRuleDataVector> id_rules_;
  std::unordered_map<std::string, CompactRuleDataVector> class_rules_;
  std::unordered_map<std::string, CompactRuleDataVector> attr_rules_;
  std::unordered_map<std::string, CompactRuleDataVector> tag_rules_;
  CompactRuleDataVector pseudo_rules_;
  CompactRuleDataVector universal_rules_;

  std::vector<const RuleSet*> deps_;
  base::Vector<fml::RefPtr<ConditionRule>> condition_rules_;
  tasm::SharedCSSFragment* fragment_ = nullptr;
  unsigned rule_count_ = 0;
  bool has_adjacent_sibling_rules_ = false;
  uint8_t feature_flags_ = kNoFeatures;
  std::unique_ptr<base::Vector<HostDependency>> host_dependencies_;
};

}  // namespace css
}  // namespace lynx

#endif  // CORE_RENDERER_CSS_NG_STYLE_RULE_SET_H_

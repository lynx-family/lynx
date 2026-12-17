// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_CSS_NG_MATCHER_SELECTOR_MATCHER_H_
#define CORE_RENDERER_CSS_NG_MATCHER_SELECTOR_MATCHER_H_

#include <limits>

#include "core/renderer/css/ng/selector/lynx_css_selector.h"
#include "core/renderer/css/style_node.h"

namespace lynx {
namespace css {

class SelectorMatcher {
 public:
  SelectorMatcher() = default;

  SelectorMatcher(const SelectorMatcher&) = delete;
  SelectorMatcher& operator=(const SelectorMatcher&) = delete;

  struct SelectorMatchingContext {
   public:
    explicit SelectorMatchingContext(StyleNode* holder) : holder(holder) {}
    const LynxCSSSelector* selector = nullptr;
    StyleNode* holder = nullptr;
  };

  bool Match(const SelectorMatchingContext& context) const;
  // The host of the rule's shadow tree, not the target's nearest ancestor.
  bool Match(const SelectorMatchingContext& context,
             StyleNode* shadow_host) const;

 private:
  enum MatchResult {
    kMatches,
    kFailsLocally,
    kFailsAllSiblings,
    kFailsCompletely
  };

  static StyleNode* Parent(const SelectorMatchingContext& context,
                           StyleNode* shadow_host);

  static bool MatchSimple(const SelectorMatchingContext& context,
                          StyleNode* shadow_host, bool matching_host_argument);

  static MatchResult MatchSelector(const SelectorMatchingContext& context,
                                   StyleNode* shadow_host,
                                   bool matching_host_argument);
  static MatchResult MatchForSubSelector(const SelectorMatchingContext& context,
                                         StyleNode* shadow_host,
                                         bool matching_host_argument);
  static MatchResult MatchForRelation(const SelectorMatchingContext& context,
                                      StyleNode* shadow_host,
                                      bool matching_host_argument);
  static bool MatchPseudoClass(const SelectorMatchingContext& context,
                               StyleNode* shadow_host,
                               bool matching_host_argument);
  static bool MatchPseudoElement(const SelectorMatchingContext& context);
  static bool MatchPseudoNot(const SelectorMatchingContext& context,
                             StyleNode* shadow_host,
                             bool matching_host_argument);
};
}  // namespace css
}  // namespace lynx

#endif  // CORE_RENDERER_CSS_NG_MATCHER_SELECTOR_MATCHER_H_

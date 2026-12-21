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
    // The host of the rule's shadow tree, not the target's nearest ancestor.
    StyleNode* shadow_host = nullptr;
    bool matching_host_argument = false;
  };

  static bool Match(const LynxCSSSelector* selector, StyleNode* holder);
  static bool MatchWithShadowHost(const LynxCSSSelector* selector,
                                  StyleNode* holder, StyleNode* shadow_host);

  bool Match(const SelectorMatchingContext& context) const;
};
}  // namespace css
}  // namespace lynx

#endif  // CORE_RENDERER_CSS_NG_MATCHER_SELECTOR_MATCHER_H_

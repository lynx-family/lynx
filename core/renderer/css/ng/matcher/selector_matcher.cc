// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/matcher/selector_matcher.h"

#include <type_traits>

#include "core/renderer/css/ng/css_ng_utils.h"
#include "core/renderer/css/ng/selector/lynx_css_selector_list.h"

namespace lynx {
namespace css {

namespace {

enum MatchResult {
  kMatches,
  kFailsLocally,
  kFailsAllSiblings,
  kFailsCompletely
};

struct NoShadowHost {};

struct ShadowHostState {
  StyleNode* shadow_host;
  bool matching_host_argument;
};

template <bool kWithShadowHost>
using HostState =
    std::conditional_t<kWithShadowHost, ShadowHostState, NoShadowHost>;

template <bool kWithShadowHost>
inline StyleNode* Parent(StyleNode* holder, HostState<kWithShadowHost> host) {
  if constexpr (kWithShadowHost) {
    if (holder == host.shadow_host) return nullptr;
    auto* parent = holder->SelectorMatchingParent();
    if (!parent && holder->HolderParent() == host.shadow_host) {
      return host.shadow_host;
    }
    return parent;
  } else {
    return holder->SelectorMatchingParent();
  }
}

bool MatchPseudoElement(const LynxCSSSelector* selector, StyleNode* holder) {
  switch (selector->GetPseudoType()) {
    case LynxCSSSelector::PseudoType::kPseudoPlaceholder:
      return holder->HasPseudoState(tasm::kPseudoStatePlaceHolder);
    case LynxCSSSelector::PseudoType::kPseudoSelection:
      return holder->HasPseudoState(tasm::kPseudoStateSelection);
    default:
      return false;
  }
}

template <bool kWithShadowHost>
MatchResult MatchSelector(const LynxCSSSelector* selector, StyleNode* holder,
                          HostState<kWithShadowHost> host);

template <bool kWithShadowHost>
bool MatchPseudoNot(const LynxCSSSelector* selector, StyleNode* holder,
                    HostState<kWithShadowHost> host) {
  DCHECK(selector->SelectorList());
  for (const LynxCSSSelector* sub = selector->SelectorList()->First(); sub;
       sub = LynxCSSSelectorList::Next(*sub)) {
    if (MatchSelector<kWithShadowHost>(sub, holder, host) == kMatches) {
      return false;
    }
  }
  return true;
}

template <bool kWithShadowHost>
bool MatchPseudoClass(const LynxCSSSelector* selector, StyleNode* holder,
                      HostState<kWithShadowHost> host) {
  switch (selector->GetPseudoType()) {
    case LynxCSSSelector::kPseudoHost: {
      if constexpr (kWithShadowHost) {
        if (holder != host.shadow_host) return false;
        auto* argument = selector->SelectorListSelector();
        if (!argument) return true;
        return MatchSelector<true>(argument, holder,
                                   ShadowHostState{host.shadow_host, true}) ==
               kMatches;
      } else {
        return false;
      }
    }
    case LynxCSSSelector::kPseudoNot:
      return MatchPseudoNot<kWithShadowHost>(selector, holder, host);
    case LynxCSSSelector::kPseudoHover:
      return holder->HasPseudoState(tasm::kPseudoStateHover);
    case LynxCSSSelector::kPseudoActive:
      return holder->HasPseudoState(tasm::kPseudoStateActive);
    case LynxCSSSelector::kPseudoFocus:
      return holder->HasPseudoState(tasm::kPseudoStateFocus);
    case LynxCSSSelector::kPseudoRoot:
      return holder->tag().str() == "page" && !holder->HolderParent();
    case LynxCSSSelector::kPseudoUnknown:
    default:
      return false;
  }
}

template <bool kWithShadowHost>
bool MatchSimple(const LynxCSSSelector* selector, StyleNode* holder,
                 HostState<kWithShadowHost> host) {
  DCHECK(holder);
  DCHECK(selector);
  switch (selector->Match()) {
    case LynxCSSSelector::kTag:
      return selector->Value() == CSSGlobalStarString() ||
             holder->ContainsTagSelector(selector->Value());
    case LynxCSSSelector::kClass:
      return holder->ContainsClassSelector(selector->Value());
    case LynxCSSSelector::kId:
      return holder->ContainsIdSelector(selector->Value());
    case LynxCSSSelector::kPseudoClass:
      return MatchPseudoClass<kWithShadowHost>(selector, holder, host);
    case LynxCSSSelector::kPseudoElement:
      return MatchPseudoElement(selector, holder);
    default:
      return false;
  }
}

template <bool kWithShadowHost>
MatchResult MatchForRelation(const LynxCSSSelector* selector, StyleNode* holder,
                             HostState<kWithShadowHost> host) {
  if constexpr (kWithShadowHost) {
    if (host.matching_host_argument) return kFailsCompletely;
  }
  const LynxCSSSelector* next_selector = selector->TagHistory();
  DCHECK(next_selector);
  const HostState<kWithShadowHost> next_host = [&]() {
    if constexpr (kWithShadowHost) {
      return ShadowHostState{host.shadow_host, false};
    } else {
      return NoShadowHost{};
    }
  }();

  switch (selector->Relation()) {
    case LynxCSSSelector::kDescendant: {
      for (StyleNode* parent = Parent<kWithShadowHost>(holder, host); parent;
           parent = Parent<kWithShadowHost>(parent, host)) {
        MatchResult match =
            MatchSelector<kWithShadowHost>(next_selector, parent, next_host);
        if (match == kMatches || match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsCompletely;
    }
    case LynxCSSSelector::kChild: {
      StyleNode* parent = Parent<kWithShadowHost>(holder, host);
      return parent ? MatchSelector<kWithShadowHost>(next_selector, parent,
                                                     next_host)
                    : kFailsCompletely;
    }
    case LynxCSSSelector::kDirectAdjacent: {
      StyleNode* prev = holder->PreviousSibling();
      return prev ? MatchSelector<kWithShadowHost>(next_selector, prev,
                                                   next_host)
                  : kFailsAllSiblings;
    }
    case LynxCSSSelector::kIndirectAdjacent: {
      for (StyleNode* prev = holder->PreviousSibling(); prev;
           prev = prev->PreviousSibling()) {
        MatchResult match =
            MatchSelector<kWithShadowHost>(next_selector, prev, next_host);
        if (match == kMatches || match == kFailsAllSiblings ||
            match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsAllSiblings;
    }
    case LynxCSSSelector::kUAShadow: {
      StyleNode* owner = holder->PseudoElementOwner();
      return owner ? MatchSelector<kWithShadowHost>(next_selector, owner,
                                                    next_host)
                   : kFailsCompletely;
    }
    case LynxCSSSelector::kSubSelector:
    default:
      return kFailsCompletely;
  }
}

template <bool kWithShadowHost>
MatchResult MatchSelector(const LynxCSSSelector* selector, StyleNode* holder,
                          HostState<kWithShadowHost> host) {
  if constexpr (kWithShadowHost) {
    if (holder == host.shadow_host && !host.matching_host_argument &&
        !selector->CompoundMatchesShadowHost()) {
      return kFailsLocally;
    }
  }
  while (true) {
    if (!MatchSimple<kWithShadowHost>(selector, holder, host)) {
      return kFailsLocally;
    }
    if (selector->IsLastInTagHistory()) {
      return kMatches;
    }
    if (selector->Relation() != LynxCSSSelector::kSubSelector) {
      return MatchForRelation<kWithShadowHost>(selector, holder, host);
    }
    selector = selector->TagHistory();
  }
}

}  // namespace

bool SelectorMatcher::Match(const LynxCSSSelector* selector,
                            StyleNode* holder) {
  return MatchSelector<false>(selector, holder, NoShadowHost{}) == kMatches;
}

bool SelectorMatcher::MatchWithShadowHost(const LynxCSSSelector* selector,
                                          StyleNode* holder,
                                          StyleNode* shadow_host) {
  return shadow_host ? MatchSelector<true>(
                           selector, holder,
                           ShadowHostState{shadow_host, false}) == kMatches
                     : MatchSelector<false>(selector, holder, NoShadowHost{}) ==
                           kMatches;
}

bool SelectorMatcher::Match(const SelectorMatchingContext& context) const {
  return context.shadow_host
             ? MatchSelector<true>(
                   context.selector, context.holder,
                   ShadowHostState{context.shadow_host,
                                   context.matching_host_argument}) == kMatches
             : MatchSelector<false>(context.selector, context.holder,
                                    NoShadowHost{}) == kMatches;
}

}  // namespace css
}  // namespace lynx

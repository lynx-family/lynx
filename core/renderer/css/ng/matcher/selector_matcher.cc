// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/matcher/selector_matcher.h"

#include "core/renderer/css/ng/css_ng_utils.h"
#include "core/renderer/css/ng/selector/lynx_css_selector_list.h"

namespace lynx {
namespace css {

StyleNode* SelectorMatcher::Parent(const SelectorMatchingContext& context,
                                   StyleNode* shadow_host) {
  if (UNLIKELY(shadow_host != nullptr)) {
    if (context.holder == shadow_host) return nullptr;
    auto* parent = context.holder->SelectorMatchingParent();
    if (!parent && context.holder->HolderParent() == shadow_host) {
      return shadow_host;
    }
    return parent;
  }
  return context.holder->SelectorMatchingParent();
}

bool SelectorMatcher::Match(const SelectorMatchingContext& context) const {
  return MatchSelector(context, nullptr, false) == kMatches;
}

bool SelectorMatcher::Match(const SelectorMatchingContext& context,
                            StyleNode* shadow_host) const {
  return MatchSelector(context, shadow_host, false) == kMatches;
}

SelectorMatcher::MatchResult SelectorMatcher::MatchSelector(
    const SelectorMatchingContext& context, StyleNode* shadow_host,
    bool matching_host_argument) {
  if (UNLIKELY(shadow_host != nullptr) && context.holder == shadow_host &&
      !matching_host_argument &&
      !context.selector->CompoundMatchesShadowHost()) {
    return kFailsLocally;
  }
  if (!MatchSimple(context, shadow_host, matching_host_argument)) {
    return kFailsLocally;
  }
  if (context.selector->IsLastInTagHistory()) {
    return kMatches;
  }

  MatchResult match;
  if (context.selector->Relation() != LynxCSSSelector::kSubSelector) {
    match = MatchForRelation(context, shadow_host, matching_host_argument);
  } else {
    match = MatchForSubSelector(context, shadow_host, matching_host_argument);
  }
  return match;
}

static inline SelectorMatcher::SelectorMatchingContext NextContext(
    const SelectorMatcher::SelectorMatchingContext& context) {
  SelectorMatcher::SelectorMatchingContext next_context(context);
  DCHECK(context.selector->TagHistory());
  next_context.selector = context.selector->TagHistory();
  return next_context;
}

SelectorMatcher::MatchResult SelectorMatcher::MatchForSubSelector(
    const SelectorMatchingContext& context, StyleNode* shadow_host,
    bool matching_host_argument) {
  SelectorMatchingContext next_context = NextContext(context);
  return MatchSelector(next_context, shadow_host, matching_host_argument);
}

SelectorMatcher::MatchResult SelectorMatcher::MatchForRelation(
    const SelectorMatchingContext& context, StyleNode* shadow_host,
    bool matching_host_argument) {
  if (UNLIKELY(matching_host_argument)) return kFailsCompletely;
  SelectorMatchingContext next_context = NextContext(context);
  LynxCSSSelector::RelationType relation = context.selector->Relation();

  switch (relation) {
    case LynxCSSSelector::kDescendant: {
      for (next_context.holder = Parent(next_context, shadow_host);
           next_context.holder;
           next_context.holder = Parent(next_context, shadow_host)) {
        MatchResult match =
            MatchSelector(next_context, shadow_host, matching_host_argument);
        if (match == kMatches || match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsCompletely;
    }
    case LynxCSSSelector::kChild: {
      next_context.holder = Parent(next_context, shadow_host);
      if (!next_context.holder) {
        return kFailsCompletely;
      }
      return MatchSelector(next_context, shadow_host, matching_host_argument);
    }
    case LynxCSSSelector::kDirectAdjacent: {
      next_context.holder = context.holder->PreviousSibling();
      if (!next_context.holder) {
        return kFailsAllSiblings;
      }
      return MatchSelector(next_context, shadow_host, matching_host_argument);
    }
    case LynxCSSSelector::kIndirectAdjacent: {
      next_context.holder = context.holder->PreviousSibling();
      for (; next_context.holder;
           next_context.holder = next_context.holder->PreviousSibling()) {
        MatchResult match =
            MatchSelector(next_context, shadow_host, matching_host_argument);
        if (match == kMatches || match == kFailsAllSiblings ||
            match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsAllSiblings;
    }
    case LynxCSSSelector::kUAShadow: {
      next_context.holder = context.holder->PseudoElementOwner();
      return next_context.holder ? MatchSelector(next_context, shadow_host,
                                                 matching_host_argument)
                                 : kFailsCompletely;
    }
    case LynxCSSSelector::kSubSelector:
    default:
      break;
  }
  return kFailsCompletely;
}

bool SelectorMatcher::MatchSimple(const SelectorMatchingContext& context,
                                  StyleNode* shadow_host,
                                  bool matching_host_argument) {
  DCHECK(context.holder);
  auto& element = *context.holder;
  DCHECK(context.selector);
  const LynxCSSSelector& selector = *context.selector;

  switch (selector.Match()) {
    case LynxCSSSelector::kTag:
      return selector.Value() == CSSGlobalStarString() ||
             element.ContainsTagSelector(selector.Value());
    case LynxCSSSelector::kClass:
      return element.ContainsClassSelector(selector.Value());
    case LynxCSSSelector::kId:
      return element.ContainsIdSelector(selector.Value());
    case LynxCSSSelector::kPseudoClass:
      return MatchPseudoClass(context, shadow_host, matching_host_argument);
    case LynxCSSSelector::kPseudoElement:
      return MatchPseudoElement(context);
    default:
      return false;
  }
}

bool SelectorMatcher::MatchPseudoNot(const SelectorMatchingContext& context,
                                     StyleNode* shadow_host,
                                     bool matching_host_argument) {
  StyleNode* const holder = context.holder;
  const LynxCSSSelector& selector = *context.selector;
  DCHECK(selector.SelectorList());
  SelectorMatchingContext sub_context(holder);
  for (sub_context.selector = selector.SelectorList()->First();
       sub_context.selector; sub_context.selector = LynxCSSSelectorList::Next(
                                 *sub_context.selector)) {
    if (MatchSelector(sub_context, shadow_host, matching_host_argument) ==
        kMatches) {
      return false;
    }
  }
  return true;
}

bool SelectorMatcher::MatchPseudoClass(const SelectorMatchingContext& context,
                                       StyleNode* shadow_host,
                                       bool matching_host_argument) {
  StyleNode* const holder = context.holder;
  auto& element = *holder;
  const LynxCSSSelector& selector = *context.selector;

  switch (selector.GetPseudoType()) {
    case LynxCSSSelector::kPseudoHost: {
      if (&element != shadow_host) return false;
      auto* argument = selector.SelectorListSelector();
      if (!argument) return true;
      SelectorMatchingContext nested(holder);
      nested.selector = argument;
      return MatchSelector(nested, shadow_host, true) == kMatches;
    }
    case LynxCSSSelector::kPseudoNot:
      return MatchPseudoNot(context, shadow_host, matching_host_argument);
    case LynxCSSSelector::kPseudoHover:
      return element.HasPseudoState(tasm::kPseudoStateHover);
    case LynxCSSSelector::kPseudoActive:
      return element.HasPseudoState(tasm::kPseudoStateActive);
    case LynxCSSSelector::kPseudoFocus:
      return element.HasPseudoState(tasm::kPseudoStateFocus);
    case LynxCSSSelector::kPseudoRoot:
      return element.tag().str() == "page" && !element.HolderParent();
    case LynxCSSSelector::kPseudoUnknown:
    default:
      break;
  }
  return false;
}

bool SelectorMatcher::MatchPseudoElement(
    const SelectorMatchingContext& context) {
  auto& holder = *context.holder;
  const LynxCSSSelector& selector = *context.selector;

  switch (selector.GetPseudoType()) {
    case LynxCSSSelector::PseudoType::kPseudoPlaceholder:
      return holder.HasPseudoState(tasm::kPseudoStatePlaceHolder);
    case LynxCSSSelector::PseudoType::kPseudoSelection:
      return holder.HasPseudoState(tasm::kPseudoStateSelection);
    default:
      break;
  }
  return false;
}
}  // namespace css
}  // namespace lynx

// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/matcher/selector_matcher.h"

#include "core/renderer/css/ng/css_ng_utils.h"
#include "core/renderer/css/ng/selector/lynx_css_selector_list.h"

namespace lynx {
namespace css {

namespace {

struct ShadowScope {
  StyleNode* shadow_host;
  bool matching_host_argument;
};

// With no shadow host, the same traversal compiles without host checks.
struct DocumentScope {
  static constexpr StyleNode* shadow_host = nullptr;
  static constexpr bool matching_host_argument = false;
};

template <typename Scope>
StyleNode* Parent(StyleNode* holder, Scope scope) {
  if (scope.shadow_host && holder == scope.shadow_host) return nullptr;
  auto* parent = holder->SelectorMatchingParent();
  if (!parent && scope.shadow_host &&
      holder->HolderParent() == scope.shadow_host) {
    return scope.shadow_host;
  }
  return parent;
}

}  // namespace

bool SelectorMatcher::Match(const SelectorMatchingContext& context) const {
  MatchTarget target{context.selector, context.holder};
  if (context.shadow_host) {
    ShadowScope scope{context.shadow_host, context.matching_host_argument};
    return MatchSelector(target, scope) == kMatches;
  }
  return MatchSelector(target, DocumentScope{}) == kMatches;
}

template <typename Scope>
SelectorMatcher::MatchResult SelectorMatcher::MatchSelector(MatchTarget context,
                                                            Scope scope) {
  if (scope.shadow_host && context.holder == scope.shadow_host &&
      !scope.matching_host_argument &&
      !context.selector->CompoundMatchesShadowHost()) {
    return kFailsLocally;
  }
  while (MatchSimple(context, scope)) {
    if (context.selector->IsLastInTagHistory()) return kMatches;
    if (context.selector->Relation() != LynxCSSSelector::kSubSelector) {
      return MatchForRelation(context, scope);
    }
    context.selector = context.selector->TagHistory();
  }
  return kFailsLocally;
}

template <typename Scope>
SelectorMatcher::MatchResult SelectorMatcher::MatchForRelation(
    MatchTarget context, Scope scope) {
  if (scope.matching_host_argument) return kFailsCompletely;
  MatchTarget next_context{context.selector->TagHistory(), context.holder};
  DCHECK(next_context.selector);
  LynxCSSSelector::RelationType relation = context.selector->Relation();

  switch (relation) {
    case LynxCSSSelector::kDescendant: {
      for (next_context.holder = Parent(next_context.holder, scope);
           next_context.holder;
           next_context.holder = Parent(next_context.holder, scope)) {
        MatchResult match = MatchSelector(next_context, scope);
        if (match == kMatches || match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsCompletely;
    }
    case LynxCSSSelector::kChild: {
      next_context.holder = Parent(next_context.holder, scope);
      if (!next_context.holder) {
        return kFailsCompletely;
      }
      return MatchSelector(next_context, scope);
    }
    case LynxCSSSelector::kDirectAdjacent: {
      next_context.holder = context.holder->PreviousSibling();
      if (!next_context.holder) {
        return kFailsAllSiblings;
      }
      return MatchSelector(next_context, scope);
    }
    case LynxCSSSelector::kIndirectAdjacent: {
      next_context.holder = context.holder->PreviousSibling();
      for (; next_context.holder;
           next_context.holder = next_context.holder->PreviousSibling()) {
        MatchResult match = MatchSelector(next_context, scope);
        if (match == kMatches || match == kFailsAllSiblings ||
            match == kFailsCompletely) {
          return match;
        }
      }
      return kFailsAllSiblings;
    }
    case LynxCSSSelector::kUAShadow: {
      next_context.holder = context.holder->PseudoElementOwner();
      return next_context.holder ? MatchSelector(next_context, scope)
                                 : kFailsCompletely;
    }
    case LynxCSSSelector::kSubSelector:
    default:
      break;
  }
  return kFailsCompletely;
}

template <typename Scope>
bool SelectorMatcher::MatchSimple(MatchTarget context, Scope scope) {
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
      return MatchPseudoClass(context, scope);
    case LynxCSSSelector::kPseudoElement:
      return MatchPseudoElement(context);
    default:
      return false;
  }
}

template <typename Scope>
bool SelectorMatcher::MatchPseudoNot(MatchTarget context, Scope scope) {
  const LynxCSSSelector& selector = *context.selector;
  DCHECK(selector.SelectorList());
  for (auto* sub = selector.SelectorList()->First(); sub;
       sub = LynxCSSSelectorList::Next(*sub)) {
    if (MatchSelector({sub, context.holder}, scope) == kMatches) {
      return false;
    }
  }
  return true;
}

template <typename Scope>
bool SelectorMatcher::MatchPseudoClass(MatchTarget context, Scope scope) {
  auto& element = *context.holder;
  const LynxCSSSelector& selector = *context.selector;

  switch (selector.GetPseudoType()) {
    case LynxCSSSelector::kPseudoHost: {
      if (!scope.shadow_host || &element != scope.shadow_host) return false;
      auto* argument = selector.SelectorListSelector();
      if (!argument) return true;
      return MatchSelector({argument, &element}, ShadowScope{&element, true}) ==
             kMatches;
    }
    case LynxCSSSelector::kPseudoNot:
      return MatchPseudoNot(context, scope);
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

bool SelectorMatcher::MatchPseudoElement(MatchTarget context) {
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

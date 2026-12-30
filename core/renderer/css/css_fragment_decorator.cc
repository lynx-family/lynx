// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/css_fragment_decorator.h"

#include <utility>

#include "base/include/no_destructor.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/css/ng/style/cascade_layer_map.h"
#include "core/renderer/css/shared_css_fragment.h"
#include "core/renderer/css/style_sheet_scope.h"
#include "core/renderer/dom/element_manager.h"

namespace lynx {
namespace tasm {

CSSFragmentDecorator::CSSFragmentDecorator(CSSFragment* intrinsic_style_sheets)
    : CSSFragmentDecorator(intrinsic_style_sheets, nullptr) {}

CSSFragmentDecorator::CSSFragmentDecorator(CSSFragment* intrinsic_style_sheets,
                                           ElementManager* element_manager)
    : intrinsic_style_sheets_(intrinsic_style_sheets),
      element_manager_(element_manager),
      style_scope_(element_manager ? &element_manager->document_style_scope()
                                   : nullptr) {
  if (intrinsic_style_sheets) {
    enable_css_lazy_import_ = intrinsic_style_sheets->GetEnableCSSLazyImport();
  }
}

CSSFragmentDecorator::CSSFragmentDecorator(css::StyleSheetScope& style_scope)
    : style_scope_(&style_scope) {}

CSSFragmentDecorator::~CSSFragmentDecorator() = default;

template <typename Func>
void CSSFragmentDecorator::ForEachAdoptedFragment(Func&& func,
                                                  bool reverse) const {
  if (style_scope_) {
    style_scope_->ForEachFragment(std::forward<Func>(func), reverse);
  }
}

const CSSParserTokenMap& CSSFragmentDecorator::pseudo_map() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<CSSParserTokenMap> fake_pseudo{};
    return *fake_pseudo;
  }
  return intrinsic_style_sheets_->pseudo_map();
}

const CSSParserTokenMap& CSSFragmentDecorator::child_pseudo_map() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<CSSParserTokenMap> fake_child_pseudo{};
    return *fake_child_pseudo;
  }
  return intrinsic_style_sheets_->child_pseudo_map();
}

const PseudoNotStyle& CSSFragmentDecorator::pseudo_not_style() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<PseudoNotStyle> fake_pseudo_not_style{};
    return *fake_pseudo_not_style;
  }
  return intrinsic_style_sheets_->pseudo_not_style();
}

const CSSParserTokenMap& CSSFragmentDecorator::css() {
  // TODO(wangyifei.20010605): only for unittest, don't use it please, I will
  // remove it later.
  if (intrinsic_style_sheets_ &&
      intrinsic_style_sheets_->enable_css_selector()) {
    for (auto& ext_css : external_css_) {
      intrinsic_style_sheets_->rule_set()->AddToRuleSet(ext_css.first,
                                                        ext_css.second);
    }
  }
  if (!external_css_.empty()) {
    return external_css_;
  } else if (intrinsic_style_sheets_) {
    return intrinsic_style_sheets_->css();
  }
  return external_css_;
}

const CSSParserTokenMap& CSSFragmentDecorator::cascade_map() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<CSSParserTokenMap> fake_cascade{};
    return *fake_cascade;
  }
  return intrinsic_style_sheets_->cascade_map();
}

const CSSKeyframesTokenMap& CSSFragmentDecorator::GetKeyframesRuleMap() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<CSSKeyframesTokenMap> fake_keyframes{};
    return *fake_keyframes;
  }
  return intrinsic_style_sheets_->GetKeyframesRuleMap();
}

css::RuleSet* CSSFragmentDecorator::rule_set() {
  if (!intrinsic_style_sheets_) {
    return nullptr;
  }
  return intrinsic_style_sheets_->rule_set();
}

const CSSFontFaceRuleMap& CSSFragmentDecorator::GetFontFaceRuleMap() {
  if (!intrinsic_style_sheets_) {
    static base::NoDestructor<CSSFontFaceRuleMap> fake_fontfaces{};
    return *fake_fontfaces;
  }
  return intrinsic_style_sheets_->GetFontFaceRuleMap();
}

bool CSSFragmentDecorator::HasCSSStyle() {
  if (has_css_style_.has_value()) {
    return has_css_style_.value_or(false);
  }
  if (enable_css_lazy_import_) {
    if (!external_css_.empty() ||
        (intrinsic_style_sheets_ && intrinsic_style_sheets_->HasCSSStyle())) {
      has_css_style_ = true;
      return true;
    }
    has_css_style_ = false;
    return false;
  } else {
    has_css_style_ = !css().empty();
    return !css().empty();
  }
}

CSSParseToken* CSSFragmentDecorator::GetCSSStyle(const std::string& key) {
  if (intrinsic_style_sheets_ &&
      intrinsic_style_sheets_->enable_css_selector()) {
    for (auto& ext_css : external_css_) {
      intrinsic_style_sheets_->rule_set()->AddToRuleSet(ext_css.first,
                                                        ext_css.second);
    }
  }
  if (!external_css_.empty()) {
    auto it = external_css_.find(key);
    if (it != external_css_.end()) {
      return it->second.get();
    }
  }
  if (intrinsic_style_sheets_) {
    return intrinsic_style_sheets_->GetCSSStyle(key);
  }
  return nullptr;
}

const std::vector<std::shared_ptr<CSSFontFaceRule>>&
CSSFragmentDecorator::GetFontFaceRule(const std::string& key) {
  const std::vector<std::shared_ptr<CSSFontFaceRule>>* result = nullptr;
  ForEachAdoptedFragment(
      [&](CSSFragment& fragment) {
        const auto& faces = fragment.GetFontFaceRule(key);
        if (faces.empty()) return true;
        result = &faces;
        return false;
      },
      true);
  if (result) return *result;
  return intrinsic_style_sheets_ ? intrinsic_style_sheets_->GetFontFaceRule(key)
                                 : GetDefaultFontFaceList();
}

fml::RefPtr<CSSParseToken> CSSFragmentDecorator::GetSharedCSSStyle(
    const std::string& key) {
  if (intrinsic_style_sheets_ &&
      intrinsic_style_sheets_->enable_css_selector()) {
    for (auto& ext_css : external_css_) {
      intrinsic_style_sheets_->rule_set()->AddToRuleSet(ext_css.first,
                                                        ext_css.second);
    }
  }
  if (!external_css_.empty()) {
    auto it = external_css_.find(key);
    if (it != external_css_.end()) {
      return it->second;
    }
  }
  if (intrinsic_style_sheets_) {
    return intrinsic_style_sheets_->GetSharedCSSStyle(key);
  }
  return nullptr;
}

void CSSFragmentDecorator::AddExternalStyle(const std::string& key,
                                            fml::RefPtr<CSSParseToken> value) {
  // A new independent attribute map is needed for each component instance, as
  // multiple external tokens may merge to become the new token.
  if (external_css_.find(key) == external_css_.end()) {
    external_css_[key] = std::move(value);
    return;
  }

  auto& target = external_css_[key];
  for (auto it : value->GetAttributes()) {
    target->SetAttribute(it.first, it.second);
  }
  // Resolve raw_attributes and mark target token is already parsed.
  target->GetAttributes();
}

bool CSSFragmentDecorator::HasPseudoNotStyle() {
  if (intrinsic_style_sheets_) {
    return intrinsic_style_sheets_->HasPseudoNotStyle();
  }
  return false;
}

void CSSFragmentDecorator::InitPseudoNotStyle() {
  if (intrinsic_style_sheets_) {
    intrinsic_style_sheets_->InitPseudoNotStyle();
  }
}

#define GET_PARSER_TOKEN_STYLE(name)                         \
  CSSParseToken* CSSFragmentDecorator::Get##name##Style(     \
      const std::string& key) {                              \
    if (intrinsic_style_sheets_) {                           \
      return intrinsic_style_sheets_->Get##name##Style(key); \
    }                                                        \
    return nullptr;                                          \
  }

GET_PARSER_TOKEN_STYLE(Pseudo)
GET_PARSER_TOKEN_STYLE(Cascade)
GET_PARSER_TOKEN_STYLE(Id)
GET_PARSER_TOKEN_STYLE(Tag)
GET_PARSER_TOKEN_STYLE(Universal)
#undef GET_PARSER_TOKEN_STYLE

bool CSSFragmentDecorator::enable_css_selector() {
  // A shadow tree has no intrinsic component sheet to select the matcher.
  if (style_scope_ && style_scope_->IsShadowScope()) return true;
  return intrinsic_style_sheets_
             ? intrinsic_style_sheets_->enable_css_selector()
             : HasInAdopted([](CSSFragment&) { return true; });
}

bool CSSFragmentDecorator::enable_css_invalidation() {
  return intrinsic_style_sheets_
             ? intrinsic_style_sheets_->enable_css_invalidation()
             : HasInAdopted(
                   [](CSSFragment& f) { return f.enable_css_invalidation(); });
}

bool CSSFragmentDecorator::enable_css_rule() {
  return intrinsic_style_sheets_ && intrinsic_style_sheets_->enable_css_rule();
}

template <typename Predicate>
bool CSSFragmentDecorator::HasInAdopted(Predicate pred) {
  bool found = false;
  ForEachAdoptedFragment([&found, &pred](CSSFragment& fragment) {
    if (fragment.enable_css_selector() && pred(fragment)) {
      found = true;
      return false;
    }
    return true;
  });
  return found;
}

bool CSSFragmentDecorator::HasIntrinsicFontFacesResolved() const {
  if (intrinsic_style_sheets_ && element_manager_) {
    return element_manager_->HasIntrinsicFontFacesResolved(
        intrinsic_style_sheets_);
  }
  return CSSFragment::HasFontFacesResolved();
}

void CSSFragmentDecorator::MarkFontFacesResolved(bool resolved) {
  CSSFragment::MarkFontFacesResolved(resolved);
  // Note: do NOT mark the shared intrinsic_style_sheets_ directly here.
  // Multiple LynxViews/ComponentElements may share the same intrinsic
  // SharedCSSFragment (e.g. predecoded template data), while each one has its
  // own CSSFragmentDecorator. Instead, record the resolved state in the
  // per-LynxView ElementManager so that multiple decorators within the same
  // view sharing the same intrinsic fragment avoid duplicate work, while
  // different LynxViews remain isolated.
  if (intrinsic_style_sheets_ && element_manager_) {
    element_manager_->MarkIntrinsicFontFacesResolved(intrinsic_style_sheets_,
                                                     resolved);
  }
  if (style_scope_) {
    style_scope_->ForEachSheet([resolved](const auto& sheet) {
      if (sheet && sheet->fragment_) {
        sheet->MarkFontFacesResolved(resolved);
      }
      return true;
    });
  }
}

bool CSSFragmentDecorator::HasAdjacentSiblingRules() {
  if (CSSFragment::HasAdjacentSiblingRules()) {
    return true;
  }
  return HasInAdopted([](CSSFragment& f) {
    return f.rule_set() && f.rule_set()->HasAdjacentSiblingRules();
  });
}

css::StyleNode* CSSFragmentDecorator::SelectorScopeHost() const {
  return style_scope_ ? style_scope_->host() : nullptr;
}

uint8_t CSSFragmentDecorator::GetFeatureFlags() {
  uint8_t flags = CSSFragment::GetFeatureFlags();
  if (style_scope_) {
    flags |= style_scope_->GetFeatureFlags();
  }
  return flags;
}

CSSKeyframesToken* CSSFragmentDecorator::GetKeyframesRule(
    const base::String& key) {
  CSSKeyframesToken* result = nullptr;
  ForEachAdoptedFragment(
      [&result, &key](CSSFragment& fragment) {
        if (auto* token = fragment.GetKeyframesRule(key)) {
          result = token;
          return false;
        }
        return true;
      },
      true);
  if (result) {
    return result;
  }
  if (intrinsic_style_sheets_) {
    return intrinsic_style_sheets_->GetKeyframesRule(key);
  }
  return nullptr;
}

void CSSFragmentDecorator::ForEachKeyframesMap(
    ForEachKeyframesMapVisitor visitor, void* cb_data) {
  struct Ctx {
    ForEachKeyframesMapVisitor visitor;
    void* cb_data;
  };
  Ctx ctx{visitor, cb_data};
  ForEachAdoptedFragment(
      [&ctx](CSSFragment& fragment) {
        ctx.visitor(fragment.GetKeyframesRuleMap(), ctx.cb_data);
        return true;
      },
      true);
  if (intrinsic_style_sheets_) {
    visitor(intrinsic_style_sheets_->GetKeyframesRuleMap(), cb_data);
  }
}

void CSSFragmentDecorator::ForEachUnresolvedFontFaceMap(
    ForEachFontFaceMapVisitor visitor, void* cb_data) {
  if (style_scope_) {
    style_scope_->ForEachSheet([visitor, cb_data](const auto& sheet) {
      if (sheet && sheet->fragment_ && !sheet->HasFontFacesResolved()) {
        visitor(sheet->fragment_->GetFontFaceRuleMap(), cb_data);
      }
      return true;
    });
  }
  // Use the per-LynxView ElementManager tracking when available, otherwise fall
  // back to this decorator's own flag. The intrinsic fragment may be shared
  // across LynxViews, so its own flag must not be used for the skip decision.
  if (intrinsic_style_sheets_ && !HasIntrinsicFontFacesResolved()) {
    visitor(intrinsic_style_sheets_->GetFontFaceRuleMap(), cb_data);
  }
}

void CSSFragmentDecorator::ForEachRuleSet(ForEachRuleSetVisitor visitor,
                                          void* cb_data) {
  if (intrinsic_style_sheets_ && intrinsic_style_sheets_->rule_set()) {
    visitor(intrinsic_style_sheets_->rule_set(), cb_data);
  }
  struct Ctx {
    ForEachRuleSetVisitor visitor;
    void* cb_data;
  };
  Ctx ctx{visitor, cb_data};
  ForEachAdoptedFragment([&ctx](CSSFragment& fragment) {
    if (fragment.enable_css_selector()) {
      if (auto* rs = fragment.rule_set()) {
        ctx.visitor(rs, ctx.cb_data);
      }
    }
    return true;
  });
}

std::shared_ptr<const css::CascadeLayerMap>
CSSFragmentDecorator::GetCascadeLayerMap() {
  if (!style_scope_) {
    return nullptr;
  }
  return style_scope_->GetCascadeLayerMap(intrinsic_style_sheets_);
}

void CSSFragmentDecorator::CollectInvalidationSetsForId(
    css::InvalidationLists& lists, const std::string& id) {
  if (intrinsic_style_sheets_) {
    intrinsic_style_sheets_->CollectInvalidationSetsForId(lists, id);
  }
  ForEachAdoptedFragment([&lists, &id](CSSFragment& fragment) {
    fragment.CollectInvalidationSetsForId(lists, id);
    return true;
  });
}

void CSSFragmentDecorator::CollectInvalidationSetsForClass(
    css::InvalidationLists& lists, const std::string& class_name) {
  if (intrinsic_style_sheets_) {
    intrinsic_style_sheets_->CollectInvalidationSetsForClass(lists, class_name);
  }
  ForEachAdoptedFragment([&lists, &class_name](CSSFragment& fragment) {
    fragment.CollectInvalidationSetsForClass(lists, class_name);
    return true;
  });
}

void CSSFragmentDecorator::CollectInvalidationSetsForPseudoClass(
    css::InvalidationLists& lists, css::LynxCSSSelector::PseudoType pseudo) {
  if (intrinsic_style_sheets_) {
    intrinsic_style_sheets_->CollectInvalidationSetsForPseudoClass(lists,
                                                                   pseudo);
  }
  ForEachAdoptedFragment([&lists, pseudo](CSSFragment& fragment) {
    fragment.CollectInvalidationSetsForPseudoClass(lists, pseudo);
    return true;
  });
}

}  // namespace tasm
}  // namespace lynx

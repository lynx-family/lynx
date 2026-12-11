// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "style/selector/lynx_css_selector.h"

#include <limits>
#include <memory>
#include <utility>

#include "style/css_utils.h"
#include "style/selector/lynx_css_selector_list.h"

namespace lynx {
namespace css {

namespace {
constexpr unsigned kIdSpecificity = 0x010000;
constexpr unsigned kClassSpecificity = 0x000100;
constexpr unsigned kTagSpecificity = 0x000001;
}  // namespace

void LynxCSSSelector::CreateExtraData() {
  if (has_extra_data_) return;
  extra_data_ = std::make_unique<LynxCSSSelectorExtraData>(value_);
  value_.clear();
  has_extra_data_ = true;
}

void LynxCSSSelector::SetExtraData(
    std::unique_ptr<LynxCSSSelectorExtraData> extra_data) {
  extra_data_ = std::move(extra_data);
  has_extra_data_ = (extra_data_ != nullptr);
  if (has_extra_data_) {
    value_.clear();
  }
}

void LynxCSSSelector::SetAttribute(const std::string& value,
                                   AttributeMatchType match_type) {
  CreateExtraData();
  extra_data_->attribute_ = value;
  extra_data_->match_type_ = LynxCSSSelectorExtraData::MatchType::kAttr;
  extra_data_->bits_.attr_.attribute_match_ = match_type;
  extra_data_->bits_.attr_.is_case_sensitive_attribute_ = true;
}

void LynxCSSSelector::SetArgument(const std::string& value) {
  CreateExtraData();
  extra_data_->argument_ = value;
}

void LynxCSSSelector::SetSelectorList(
    std::unique_ptr<LynxCSSSelectorList> selector_list) {
  CreateExtraData();
  extra_data_->selector_list_ = std::move(selector_list);
}

void LynxCSSSelector::SetNth(int a, int b) {
  CreateExtraData();
  extra_data_->match_type_ = LynxCSSSelectorExtraData::MatchType::kNth;
  extra_data_->bits_.nth_.a_ = a;
  extra_data_->bits_.nth_.b_ = b;
}

bool LynxCSSSelector::MatchNth(unsigned count) const {
  DCHECK(has_extra_data_);
  return extra_data_->MatchNth(count);
}

const std::string& LynxCSSSelector::Argument() const {
  return has_extra_data_ ? extra_data_->argument_ : CSSGlobalEmptyString();
}

const LynxCSSSelector* LynxCSSSelector::SelectorListSelector() const {
  if (has_extra_data_ && extra_data_->selector_list_) {
    return extra_data_->selector_list_->First();
  } else {
    return nullptr;
  }
}

void LynxCSSSelector::UpdatePseudoType(PseudoType pseudo_type) {
  DCHECK(match_ == kPseudoClass || match_ == kPseudoElement);
  SetPseudoType(pseudo_type);

  switch (GetPseudoType()) {
    case kPseudoAfter:
    case kPseudoBefore:
    case kPseudoFirstLetter:
    case kPseudoFirstLine:
      if (match_ == kPseudoClass) match_ = kPseudoElement;
      [[fallthrough]];
    // For pseudo elements
    case kPseudoPlaceholder:
    case kPseudoSelection:
      if (match_ != kPseudoElement) pseudo_type_ = kPseudoUnknown;
      break;
    // For pseudo classes
    case kPseudoActive:
    case kPseudoChecked:
    case kPseudoDefault:
    case kPseudoDir:
    case kPseudoDisabled:
    case kPseudoEmpty:
    case kPseudoEnabled:
    case kPseudoFirstChild:
    case kPseudoFirstOfType:
    case kPseudoFocus:
    case kPseudoHas:
    case kPseudoHover:
    case kPseudoIs:
    case kPseudoLang:
    case kPseudoLastChild:
    case kPseudoLastOfType:
    case kPseudoLink:
    case kPseudoNot:
    case kPseudoNthChild:
    case kPseudoNthLastChild:
    case kPseudoNthLastOfType:
    case kPseudoNthOfType:
    case kPseudoOnlyChild:
    case kPseudoOnlyOfType:
    case kPseudoRoot:
    case kPseudoState:
    case kPseudoUnknown:
    case kPseudoVisited:
    case kPseudoWhere:
      if (match_ != kPseudoClass) pseudo_type_ = kPseudoUnknown;
      break;
    default:
      pseudo_type_ = kPseudoUnknown;
      break;
  }
}

unsigned LynxCSSSelector::CalcSpecificity() const {
  // make sure the result doesn't overflow
  static const unsigned kIdMask = 0xff0000;
  static const unsigned kClassMask = 0x00ff00;
  static const unsigned kElementMask = 0x0000ff;

  unsigned total = 0;
  unsigned temp = 0;

  for (const LynxCSSSelector* selector = this; selector;
       selector = selector->TagHistory()) {
    temp = total + selector->CalcSpecificityForSimple();
    // Clamp each component to its max in the case of overflow.
    if ((temp & kIdMask) < (total & kIdMask))
      total |= kIdMask;
    else if ((temp & kClassMask) < (total & kClassMask))
      total |= kClassMask;
    else if ((temp & kElementMask) < (total & kElementMask))
      total |= kElementMask;
    else
      total = temp;
  }
  return total;
}

unsigned LynxCSSSelector::CalcSpecificityForSimple() const {
  switch (Match()) {
    case kId:
      return kIdSpecificity;
    case kPseudoClass:
      switch (GetPseudoType()) {
        case kPseudoWhere:
          return 0;
        case kPseudoNot:
          DCHECK(SelectorList());
          [[fallthrough]];
        case kPseudoIs:
          return SelectorList() ? SelectorList()->CalcSpecificity() : 0;
        case kPseudoHas:
          return SelectorList() ? SelectorList()->CalcSpecificity() : 0;
        default:
          break;
      }
      return kClassSpecificity;
    case kPseudoElement:
      return kClassSpecificity;
    case kClass:
    case kAttributeExact:
    case kAttributeSet:
    case kAttributeList:
    case kAttributeHyphen:
    case kAttributeContain:
    case kAttributeBegin:
    case kAttributeEnd:
      return kClassSpecificity;
    case kTag:
      if (Value() == CSSGlobalEmptyString()) return 0;
      return kTagSpecificity;
    case kUnknown:
      return 0;
  }
  NOTREACHED();
  return 0;
}

const LynxCSSSelector* LynxCSSSelector::SerializeCompound(
    std::string& result) const {
  if (Match() == kTag && !tag_is_implicit_) {
    result += Value();
  }

  for (const LynxCSSSelector* selector = this; selector;
       selector = selector->TagHistory()) {
    if (selector->Match() == kId) {
      result.push_back('#');
      result += selector->Value();
    } else if (selector->Match() == kClass) {
      result.push_back('.');
      result += selector->Value();
    } else if (selector->Match() == kPseudoClass) {
      result.push_back(':');
      result += selector->Value();
    } else if (selector->Match() == kPseudoElement) {
      result += "::";
      result += selector->Value();
    } else if (selector->IsAttributeSelector()) {
      result.push_back('[');
      result += selector->Attribute();
      switch (selector->Match()) {
        case kAttributeExact:
          result += "=\"";
          break;
        case kAttributeSet:
          break;
        case kAttributeHyphen:
          result += "|=\"";
          break;
        case kAttributeList:
          result += "~=\"";
          break;
        case kAttributeContain:
          result += "*=\"";
          break;
        case kAttributeBegin:
          result += "^=\"";
          break;
        case kAttributeEnd:
          result += "$=\"";
          break;
        default:
          break;
      }
      if (selector->Match() != kAttributeSet) {
        for (char character : selector->Value()) {
          if (character == '\\' || character == '\"') {
            result.push_back('\\');
          }
          result.push_back(character);
        }
        result.push_back('\"');
        if (selector->AttributeMatch() ==
            AttributeMatchType::kCaseInsensitive) {
          result += " i";
        } else if (selector->AttributeMatch() ==
                   AttributeMatchType::kCaseSensitiveAlways) {
          result += " s";
        }
      }
      result.push_back(']');
    }

    if (selector->SelectorList()) {
      result.push_back('(');
      const LynxCSSSelector* first_selector = selector->SelectorList()->First();
      for (const LynxCSSSelector* sub_selector = first_selector; sub_selector;
           sub_selector = LynxCSSSelectorList::Next(*sub_selector)) {
        if (sub_selector != first_selector) result += ", ";
        result += sub_selector->ToString();
      }
      result.push_back(')');
    } else if (selector->Match() == kPseudoClass &&
               selector->GetPseudoType() != kPseudoUnknown) {
      if (selector->GetPseudoType() == kPseudoNthChild ||
          selector->GetPseudoType() == kPseudoNthLastChild ||
          selector->GetPseudoType() == kPseudoNthOfType ||
          selector->GetPseudoType() == kPseudoNthLastOfType) {
        result.push_back('(');
        const int a = selector->NthAValue();
        const int b = selector->NthBValue();
        if (a == 0) {
          result += std::to_string(b);
        } else if (a == 1) {
          result.push_back('n');
        } else if (a == -1) {
          result += "-n";
        } else {
          result += std::to_string(a);
          result.push_back('n');
        }
        if (b > 0 && a != 0) {
          result += "+";
          result += std::to_string(b);
        } else if (b < 0 && a != 0) {
          result += std::to_string(b);
        }
        result.push_back(')');
      } else if (!selector->Argument().empty()) {
        result.push_back('(');
        result += selector->Argument();
        result.push_back(')');
      }
    }

    if (selector->Relation() != kSubSelector) return selector;
  }
  return nullptr;
}

std::string LynxCSSSelector::ToString() const {
  std::string result;
  for (const LynxCSSSelector* compound = this; compound;
       compound = compound->TagHistory()) {
    std::string compound_result;
    compound = compound->SerializeCompound(compound_result);
    if (!compound) return compound_result + result;

    DCHECK(compound->Relation() != kSubSelector);
    switch (compound->Relation()) {
      case kDescendant:
        result = " " + compound_result + result;
        break;
      case kChild:
        result = " > " + compound_result + result;
        break;
      case kDirectAdjacent:
        result = " + " + compound_result + result;
        break;
      case kIndirectAdjacent:
        result = " ~ " + compound_result + result;
        break;
      case kSubSelector:
        NOTREACHED();
        break;
      case kUAShadow:
        result = compound_result + result;
        break;
      default:
        break;
    }
  }
  return result;
}

}  // namespace css
}  // namespace lynx

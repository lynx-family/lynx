// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/attribute_holder.h"

#include <algorithm>

#include "base/include/no_destructor.h"
#include "base/include/value/table.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/selector/matching/attribute_selector_matching.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/dom/vdom/radon/radon_node.h"
#include "core/renderer/utils/value_utils.h"

namespace lynx {
namespace tasm {

const EventMap& AttributeHolder::EventBundle::DefaultEmptyEventMap() {
  static base::NoDestructor<EventMap> kEmptyEventMap;
  return *kEmptyEventMap.get();
}

const CSSVariableMap&
AttributeHolder::CSSVariableBundle::DefaultEmptyCSSVariableMap() {
  static base::NoDestructor<CSSVariableMap> kEmptyCSSVariableMap;
  return *kEmptyCSSVariableMap.get();
}

const CSSValueMap&
AttributeHolder::CSSVariableBundle::DefaultEmptyCSSValueMap() {
  static base::NoDestructor<CSSValueMap> kEmptyCSSValueMap;
  return *kEmptyCSSValueMap.get();
}

const GestureMap& AttributeHolder::DefaultEmptyGestureMap() {
  static base::NoDestructor<GestureMap> kEmptyGestureMap;
  return *kEmptyGestureMap.get();
}

const DataMap& AttributeHolder::DefaultEmptyDataMap() {
  static base::NoDestructor<DataMap> kEmptyDataMap;
  return *kEmptyDataMap.get();
}

void AttributeHolder::OnStyleChange() {
  if (radon_node_ptr_) {
    radon_node_ptr_->OnStyleChange();
  }
}

void AttributeHolder::OnPseudoStateChanged(PseudoState prev, PseudoState curr) {
  if (radon_node_ptr_) {
    radon_node_ptr_->OnPseudoStateChanged(prev, curr);
  }
}

void AttributeHolder::PresetInlineStyleMapCapacity(size_t count) {
  inline_styles_.reserve(std::max(count, kCSSStyleMapFuzzyAllocationSize));
}

bool AttributeHolder::ContainsIdSelector(const std::string& selector) const {
  return idSelector().str() == selector;
}

bool AttributeHolder::ContainsClassSelector(const std::string& selector) const {
  for (const auto& c : classes()) {
    if (c.str() == selector) {
      return true;
    }
  }
  return false;
}

bool AttributeHolder::ContainsTagSelector(const std::string& selector) const {
  return tag().str() == selector;
}

css::StyleSheetScope* AttributeHolder::ShadowStyleScope() const {
  return element_ ? element_->ShadowStyleScope() : nullptr;
}

std::optional<std::string> AttributeHolder::SelectorAttributeValue(
    const std::string& name) const {
  if (name == "id" && HasID()) return idSelector().str();
  if (name == "class" && HasClass()) {
    std::string value;
    for (const auto& token : classes()) {
      if (!value.empty()) value += ' ';
      value += token.str();
    }
    return value;
  }
  auto attr = attributes().find(name);
  if (attr != attributes().end()) return attr->second.ToString();
  if (name.compare(0, 5, "data-") == 0) {
    auto data = dataset().find(name.substr(5));
    if (data != dataset().end()) return data->second.ToString();
  }
  return std::nullopt;
}

// "[attribute]" or "[attribute=value]"
bool AttributeHolder::ContainsAttributeSelector(
    const std::string& selector) const {
  return AttributeSelectorMatching::Matches(selector, *this);
}

bool AttributeHolder::ContainsSelector(const std::string& selector) const {
  if (selector.empty()) {
    return false;
  }

  for (auto begin = selector.cbegin(); begin != selector.cend();) {
    char type = *begin;
    auto end = std::find_if(std::next(begin), selector.cend(), [type](char c) {
      if (type == '[') {
        return c == ']';
      } else {
        return c == '#' || c == '.' || c == '[';
      }
    });
    if (type == '[' && end != selector.cend()) {
      ++end;
    }
    bool skip_first_char = type == '#' || type == '.';
    std::string single_selector;
    std::copy(std::next(begin, skip_first_char), end,
              std::back_inserter(single_selector));

    bool result;
    switch (type) {
      case '#': {
        result = ContainsIdSelector(single_selector);
        break;
      }
      case '.': {
        result = ContainsClassSelector(single_selector);
        break;
      }
      case '[': {
        result = ContainsAttributeSelector(single_selector);
        break;
      }
      default: {
        result = ContainsTagSelector(single_selector);
        break;
      }
    }

    if (!result) {
      return false;
    }
    begin = end;
  }

  return true;
}

void AttributeHolder::UpdateCSSVariableFromSetProperty(
    const base::String& key, const base::String& value) {
  UpdateCSSInlineVariables(key, value);
  OnStyleChange();
}

void AttributeHolder::UpdateCSSVariable(CSSVariableMap new_matched_vars,
                                        CSSVariableMap* changed_css_vars) {
  auto& current_map = css_variables_->css_variables_;
  if (changed_css_vars != nullptr) {
    // First, find removed variables by checking current against new
    for (const auto& [key, value] : current_map) {
      if (new_matched_vars.find(key) == new_matched_vars.end()) {
        // Variable no longer matched - track removal with empty value
        changed_css_vars->insert_or_assign(key, base::String());
      }
    }
    // Then, apply updates/additions from new_matched_vars
    for (const auto& [key, value] : new_matched_vars) {
      auto it = current_map.find(key);
      if (it == current_map.end() || !it->second.IsEqual(value)) {
        changed_css_vars->insert_or_assign(key, value);
      }
    }
  }
  // Replace current_map with new_matched_vars (handles both update and removal)
  current_map = std::move(new_matched_vars);
}

void AttributeHolder::UpdateVariableOverrides(
    base::LinearFlatSet<base::String> keys, CSSVariableMap* changed_css_vars) {
  if (keys.empty() && (!css_variables_.has_value() ||
                       css_variables_->override_inline_variables_.empty()))
    return;
  auto& vars = *css_variables_;
  if (changed_css_vars) {
    // A priority-only change can unmask an inline value even when the sheet's
    // value is unchanged. Report the new winner to inherited consumers.
    for (const auto& [name, value] : vars.css_variables_from_js_) {
      const bool matched_wins = keys.count(name);
      if (matched_wins !=
          static_cast<bool>(vars.override_inline_variables_.count(name))) {
        changed_css_vars->insert_or_assign(
            name,
            matched_wins ? vars.css_variables_.find(name)->second : value);
      }
    }
  }
  vars.override_inline_variables_ = std::move(keys);
}

void AttributeHolder::MergeWithCSSVariables(
    lepus::Value& css_variable_updated) {
  if (css_variables_.has_value() && css_variable_updated.IsTable()) {
    // in most cases, node does not has its own variables, clone only if needed.
    if (!(css_variables_->css_variables_from_js_.empty() &&
          css_variables_->css_variables_.empty())) {
      css_variable_updated = lepus::Value::Clone(css_variable_updated);
    }
    auto& css_variable_updated_table = *css_variable_updated.Table();
    for (auto& pair : css_variable_updated_table) {
      auto it = css_variables_->css_variables_from_js_.find(pair.first);
      if (it != css_variables_->css_variables_from_js_.end() &&
          !MatchedVariableOverridesInline(pair.first)) {
        pair.second.SetString(it->second);
        continue;
      }

      it = css_variables_->css_variables_.find(pair.first);
      if (it != css_variables_->css_variables_.end()) {
        pair.second.SetString(it->second);
      }
    }
  }
};

base::String AttributeHolder::GetCSSVariableValue(
    const base::String& key) const {
  const AttributeHolder* base = this;
  while (base != nullptr) {
    if (base->css_variables_.has_value()) {
      auto it = base->css_variables_->css_variables_from_js_.find(key);
      if (it != base->css_variables_->css_variables_from_js_.end() &&
          !base->MatchedVariableOverridesInline(key)) {
        return it->second;
      }
      it = base->css_variables_->css_variables_.find(key);
      if (it != base->css_variables_->css_variables_.end()) {
        return it->second;
      }
    }
    base = static_cast<AttributeHolder*>(base->HolderParent());
  }
  return base::String();
}

const CustomPropertiesMap* AttributeHolder::GetCustomProperties() const {
  return element_->GetInheritedProperty().custom_properties_;
}

void AttributeHolder::Reset() {
  classes_.clear();
  inline_styles_.clear();
  attributes_.clear();
  data_set_.reset();
  events_.reset();
  // TODO, if reset these members, some unittests fail.
  // css_variables_.reset();
  // gesture_detectors_.reset();
  id_selector_ = base::String();
  OnStyleChange();
}

void AttributeHolder::SetDataSet(const lepus::Value& data_set) {
  ForEachLepusValue(data_set,
                    [this](const lepus::Value& key, const lepus::Value& val) {
                      (*data_set_)[key.String()] = val;
                    });
}

void AttributeHolder::RemoveEvent(const base::String& name,
                                  const base::String& type) {
  if (!events_.has_value()) {
    return;
  }
  if (type == kGlobalBind) {
    events_->global_bind_events_.erase(name);
  } else {
    events_->static_events_.erase(name);
  }
}

void AttributeHolder::RemoveAllEvents() { events_.reset(); }

css::StyleNode* AttributeHolder::SelectorMatchingParent() const {
  if (!element_ || (element_ && element_->IsRadonArch())) {  // Radon mode
    if (!GetRemoveDescendantSelectorScope() && IsComponent()) {
      // Descendant selector only works in current component scope
      return nullptr;
    }
    return HolderParent();
  }
  auto* parent = element_->ParentForCSSSelectors();
  if (!parent) {
    return nullptr;
  }
  // Document sheets retain Lynx's optional component selector boundary.
  if (element_->is_component() && !element_->GetStyleScopeHost() &&
      !element_->element_manager()->GetRemoveDescendantSelectorScope()) {
    return nullptr;
  }
  return parent->data_model();
}

// RadonNode override this method, so only work in fiber mode
// TODO(wangyifei.20010605): Use a delegate class rather than 'radon_node_ptr'.
css::StyleNode* AttributeHolder::HolderParent() const {
  if (radon_node_ptr_) {
    return radon_node_ptr_->HolderParent();
  } else {
    if (!element_ || !element_->parent()) {
      return nullptr;
    }
    return element_->parent()->data_model();
  }
}

css::StyleNode* AttributeHolder::NextSibling() const {
  if (radon_node_ptr_) {
    return radon_node_ptr_->NextSibling();
  }
  if (!element_) {
    return nullptr;
  }
  if (auto* sibling = element_->next_sibling()) {
    return sibling->data_model();
  }
  return nullptr;
}

css::StyleNode* AttributeHolder::PreviousSibling() const {
  if (radon_node_ptr_) {
    return radon_node_ptr_->PreviousSibling();
  }
  if (!element_) {
    return nullptr;
  }
  if (auto* sibling = element_->previous_sibling()) {
    return sibling->data_model();
  }
  return nullptr;
}

CSSFragment* AttributeHolder::ParentStyleSheet() const {
  if (radon_node_ptr_) {
    return radon_node_ptr_->ParentStyleSheet();
  }
  return nullptr;
}

bool AttributeHolder::GetRemoveCSSScopeEnabled() const {
  if (radon_node_ptr_) {
    radon_node_ptr_->GetRemoveCSSScopeEnabled();
  }
  return false;
}
bool AttributeHolder::GetCascadePseudoEnabled() const {
  if (radon_node_ptr_) {
    radon_node_ptr_->GetCascadePseudoEnabled();
  }
  return false;
}
bool AttributeHolder::GetRemoveDescendantSelectorScope() const {
  if (radon_node_ptr_) {
    radon_node_ptr_->GetRemoveDescendantSelectorScope();
  }
  return true;
}

bool AttributeHolder::IsComponent() const {
  if (radon_node_ptr_) {
    radon_node_ptr_->IsComponent();
  }
  return false;
}

size_t AttributeHolder::ChildCount() const {
  if (!element_) {
    return 0;
  }
  return element_->GetChildCount();
}

void AttributeHolder::UpdateInlineStyleChangedVars(
    CSSVariableMap* changed_css_vars) {
  // Here, css_variables_from_js_ has been updated according to the inline
  // style, and changed_css_vars contains the data of css_variables_from_js_
  // before the update. In this function, we need to filter out the css
  // variables that have actually changed and store them in changed_css_vars.
  if (!changed_css_vars) {
    return;
  }
  if (!css_variables_.has_value()) {
    for (auto& [name, value] : *changed_css_vars) {
      value = base::String();
    }
    return;
  }

  for (const auto& [name, value] : css_variables_->css_variables_from_js_) {
    if (auto it = changed_css_vars->find(name); it != changed_css_vars->end()) {
      if (it->second == value) {
        // The value has not changed, remove it from changed_css_vars.
        changed_css_vars->erase(it);
      } else {
        // The value has changed, update it in changed_css_vars.
        it->second = value;
      }
    } else {
      // The value has been added, add it to changed_css_vars.
      changed_css_vars->insert({name, value});
    }
  }
  for (auto& [name, value] : *changed_css_vars) {
    if (auto it = css_variables_->css_variables_from_js_.find(name);
        it == css_variables_->css_variables_from_js_.end()) {
      // The value has been removed, remove it from changed_css_vars.
      value = base::String();
    }
  }
}

}  // namespace tasm
}  // namespace lynx

// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/style_resolver.h"

#include <array>
#include <utility>

#include "base/include/algorithm.h"
#include "base/include/log/logging.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/css_property_bitset.h"
#include "core/renderer/css/css_sheet.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/css_value.h"
#include "core/renderer/css/dynamic_direction_styles_manager.h"
#include "core/renderer/css/layout_property.h"
#include "core/renderer/css/ng/matcher/selector_matcher.h"
#include "core/renderer/css/ng/media_query/media_query_evaluator.h"
#include "core/renderer/css/ng/media_query/media_values.h"
#include "core/renderer/css/ng/style/cascade_layer_map.h"
#include "core/renderer/css/ng/supports/supports_evaluator.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/simple_styling/style_object.h"
#include "core/services/feature_count/global_feature_counter.h"

namespace lynx {
namespace tasm {

namespace {
inline std::string MergeCSSSelector(const std::string& lhs,
                                    const std::string& rhs) {
  return lhs + rhs;
}

inline std::string GetClassSelectorRule(const base::String& clazz) {
  return "." + clazz.str();
}

inline std::string GetClassSelectorRule(const std::string& clazz) {
  return "." + clazz;
}

inline std::string GetIDSelectorRule(const base::String& value) {
  return "#" + value.str();
}

inline std::string GetIDSelectorRule(const std::string& value) {
  return "#" + value;
}

void ApplyResolvedFontSize(Element* element, starlight::ComputedCSSStyle& style,
                           const CSSValue& value, bool mark_changed) {
  const auto current_font_size = style.GetFontSize();
  const auto root_font_size = style.GetRootFontSize();
  base::flex_optional<float> result;
  if (!value.IsEmpty()) {
    auto* em = element->element_manager();
    const auto& env_config = em->GetLynxEnvConfig();
    const auto unify_vw_vh_behavior =
        em->GetDynamicCSSConfigs().unify_vw_vh_behavior_;
    result = starlight::CSSStyleUtils::ResolveFontSize(
        value, env_config, unify_vw_vh_behavior, current_font_size,
        root_font_size, em->GetCSSParserConfigs());
  } else {
    result = current_font_size;
  }

  if (result.has_value()) {
    style.SetResolvedValue(kPropertyIDFontSize,
                           CSSValue(*result, CSSValuePattern::NUMBER));
    style.SetFontSize(*result, element->is_page() ? *result : root_font_size);
    if (!element->EnableLayoutInElementMode() ||
        element->IsShadowNodeCustom()) {
      style.SetValue(kPropertyIDFontSize,
                     CSSValue(*result, CSSValuePattern::NUMBER));
    }
    if (mark_changed) {
      style.MarkChanged(kPropertyIDFontSize);
    }
  } else {
    style.RemoveResolvedValue(kPropertyIDFontSize);
  }
}

void ReplayInheritedStyleSideEffects(Element* element,
                                     starlight::ComputedCSSStyle& style,
                                     const StyleMap& explicit_style_map) {
  if (!element->IsCSSInheritanceEnabled()) {
    return;
  }
  const bool is_first_render = element->IsNewlyCreated();
  const auto& inherited_resolved_values = style.GetResolvedValues();
  if (inherited_resolved_values.empty()) {
    return;
  }
  const auto explicit_style_ids = CSSIDBitset::FromKeys(explicit_style_map);

  for (const auto& [id, value] : inherited_resolved_values) {
    if (!element->IsInheritable(id) || explicit_style_ids.Has(id)) {
      continue;
    }

    if (id == kPropertyIDFontSize) {
      ApplyResolvedFontSize(element, style, value, is_first_render);
      continue;
    }

    if (!element->ShouldWritePropertyToComputedStyle(id) ||
        element->IsInheritable(id)) {
      style.SetResolvedValue(id, value);
    }

    if (!element->ShouldWritePropertyToComputedStyle(id)) {
      continue;
    }

    style.SetValue(id, value);
    if (is_first_render) {
      style.MarkChanged(id);
    }
  }
}

bool HasPseudoRules(CSSFragment* containing, CSSFragment* host_fragment) {
  return (containing && (containing->enable_css_selector()
                             ? containing->HasPseudoRules()
                             : !containing->pseudo_map().empty())) ||
         (host_fragment && host_fragment->HasPseudoRules());
}

void AppendMatchedStyle(const StyleMap& styles,
                        StyleResolver::MatchedVector<const StyleMap*>& maps) {
  if (!styles.empty()) maps.emplace_back(&styles);
}

void ApplyComputedStyleValue(Element* element,
                             starlight::ComputedCSSStyle& style,
                             CSSPropertyID id, const CSSValue& value) {
  if (id == kPropertyIDFontSize) {
    ApplyResolvedFontSize(element, style, value, false);
    return;
  }

  if (element->IsInheritable(id) ||
      !element->ShouldWritePropertyToComputedStyle(id)) {
    style.SetResolvedValue(id, value);
  }

  if (!element->ShouldWritePropertyToComputedStyle(id)) {
    return;
  }

  style.SetValue(id, value);
}

void NormalizeTextAlignForDirection(Element* element,
                                    starlight::ComputedCSSStyle& style) {
  if (element == nullptr) {
    return;
  }
  if (!element->is_text() && !element->NeedProcessDirection()) {
    return;
  }

  const auto direction = style.GetDirection();
  if (direction == starlight::DirectionType::kNormal) {
    return;
  }

  CSSValue text_align_value(starlight::TextAlignType::kStart);
  if (const auto& text_attributes = style.GetTextAttributes();
      text_attributes.has_value()) {
    text_align_value = CSSValue(text_attributes->text_align);
  }

  const auto resolved_text_align =
      ResolveTextAlign(kPropertyIDTextAlign, text_align_value, direction);
  ApplyComputedStyleValue(element, style, resolved_text_align.first,
                          resolved_text_align.second);
}

void InsertStyleWithLogicalPropertyResolved(Element* element,
                                            starlight::ComputedCSSStyle& style,
                                            CSSPropertyID key,
                                            const CSSValue& value,
                                            StyleMap& result) {
  auto direction_mapping = element->CheckDirectionMapping(key);
  bool is_direction_aware_property =
      direction_mapping.ltr_property_ != kPropertyStart ||
      direction_mapping.rtl_property_ != kPropertyStart;
  if (is_direction_aware_property) {
    auto current_direction = style.GetDirection();
    bool use_rtl_value =
        (IsRTL(current_direction) && direction_mapping.is_logic_) ||
        IsLynxRTL(current_direction);
    auto physical_id = use_rtl_value ? direction_mapping.rtl_property_
                                     : direction_mapping.ltr_property_;
    result.insert_or_assign(physical_id, value);
    return;
  }

  result.insert_or_assign(key, value);
}
}  // namespace

thread_local StyleResolver::MatchedVector<const StyleMap*>
    StyleResolver::matched_style_map;
thread_local StyleResolver::MatchedVector<const StyleMap*>
    StyleResolver::matched_important_style_map;
thread_local StyleResolver::MatchedVector<const StyleMap*>
    StyleResolver::matched_host_important_style_map;
thread_local size_t StyleResolver::matched_host_normal_count_ = 0;
thread_local StyleResolver::MatchedVector<const CSSVariableMap*>
    StyleResolver::matched_variable_map;
thread_local StyleResolver::MatchedVector<const CSSVariableMap*>
    StyleResolver::matched_important_variables;
thread_local StyleResolver::MatchedVector<const CSSVariableMap*>
    StyleResolver::matched_host_important_variables;

Element* StyleResolver::element() const {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
  return reinterpret_cast<Element*>(
      reinterpret_cast<uintptr_t>(this) -
      offsetof(Element, style_resolver_));  // NOLINT
#pragma GCC diagnostic pop
}

/**
 * @brief Handle the case where an old style object is removed.
 *
 * @param old_ptr Pointer to the old style object array.
 */
static void HandleRemovedStyleObject(style::StyleObject**& old_ptr,
                                     style::SimpleStyleNode* element) {
  if (old_ptr && *old_ptr) {
    (*old_ptr)->ResetStylesInElement(element);
    ++old_ptr;
  }
}

/**
 * @brief Handle the case where a new style object is added.
 *
 * @param new_ptr Pointer to the new style object array.
 */
static void HandleAddedStyleObject(style::StyleObject**& new_ptr,
                                   style::SimpleStyleNode* element) {
  if (new_ptr && *new_ptr) {
    (*new_ptr)->FromBinary();
    (*new_ptr)->BindToElement(element);
    element->UpdateSimpleStyles((*new_ptr)->Properties());
    ++new_ptr;
  }
}

/**
 * @brief Check if a style object exists in the remaining part of the old array.
 *
 * @param old_ptr Pointer to the old style object array.
 * @param new_obj Pointer to the new style object.
 * @return true if the new object is found in the old array later, false
 * otherwise.
 */
static bool IsNewObjectInOldArrayLater(style::StyleObject** old_ptr,
                                       style::StyleObject* new_obj) {
  style::StyleObject** temp_old_ptr = old_ptr;
  while (temp_old_ptr && *temp_old_ptr) {
    if (*temp_old_ptr == new_obj) {
      return true;
    }
    ++temp_old_ptr;
  }
  return false;
}

static bool HasStyleObjects(style::StyleObject** style_objects) {
  return style_objects != nullptr && *style_objects != nullptr;
}

static bool HasStyleObject(style::StyleObject* style_object) {
  return style_object != nullptr;
}

static tasm::StyleMap ResolveStyleObjectProperties(
    style::StyleObject** style_objects) {
  tasm::StyleMap resolved_property;
  if (!HasStyleObjects(style_objects)) {
    return resolved_property;
  }

  for (auto** it = style_objects; *it; ++it) {
    (*it)->FromBinary();
    resolved_property.merge((*it)->Properties());
  }
  return resolved_property;
}

static tasm::StyleMap ResolveDynamicStyleObjectProperties(
    style::StyleObject* style_object) {
  tasm::StyleMap resolved_property;
  if (!HasStyleObject(style_object)) {
    return resolved_property;
  }

  style_object->FromBinary();
  for (const auto& [property_id, value] : style_object->Properties()) {
    if (!value.IsEmpty()) {
      resolved_property.insert_or_assign(property_id, value);
      continue;
    }

    // Non-empty shorthand values have already been expanded during parse. An
    // empty value reaches here only as a dynamic reset tombstone, so shorthand
    // ids must be expanded now to keep the resolved dynamic map canonical.
    size_t count = 0;
    if (const auto* property_ids =
            CSSProperty::GetExpandedLonghands(property_id, &count);
        property_ids != nullptr) {
      for (size_t index = 0; index < count; ++index) {
        resolved_property.insert_or_assign(property_ids[index], CSSValue());
      }
      continue;
    }

    resolved_property.insert_or_assign(property_id, CSSValue());
  }
  return resolved_property;
}

static bool ContainsResolvedProperty(const tasm::StyleMap& static_styles,
                                     const tasm::StyleMap& dynamic_styles,
                                     tasm::CSSPropertyID property_id) {
  return dynamic_styles.contains(property_id) ||
         static_styles.contains(property_id);
}

static void ResetRemovedEffectiveProperties(
    const tasm::StyleMap& old_static_styles,
    const tasm::StyleMap* old_dynamic_styles,
    const tasm::StyleMap& new_static_styles,
    const tasm::StyleMap& new_dynamic_styles, style::SimpleStyleNode* target) {
  // Handle static reset(to default value)
  for (const auto& [property_id, value] : old_static_styles) {
    if (!ContainsResolvedProperty(new_static_styles, new_dynamic_styles,
                                  property_id)) {
      target->ResetSimpleStyle(property_id);
    }
  }

  if (!old_dynamic_styles) {
    return;
  }
  // Handle dynamic reset(to default value)
  for (const auto& [property_id, value] : *old_dynamic_styles) {
    // Skip reset again because we have done this.
    if (old_static_styles.contains(property_id)) {
      continue;
    }
    if (!ContainsResolvedProperty(new_static_styles, new_dynamic_styles,
                                  property_id)) {
      target->ResetSimpleStyle(property_id);
    }
  }
}

static void ResetRemovedDynamicProperties(
    const tasm::StyleMap* old_dynamic_styles,
    const tasm::StyleMap& new_dynamic_styles,
    const tasm::StyleMap& base_static_styles, style::SimpleStyleNode* target) {
  if (!old_dynamic_styles) {
    return;
  }

  for (const auto& [property_id, value] : *old_dynamic_styles) {
    if (new_dynamic_styles.contains(property_id)) {
      continue;
    }

    // Check if we need to reset dynamic value to base value or default value.
    const auto it = base_static_styles.find(property_id);
    if (it != base_static_styles.end()) {
      target->ResetSimpleStyle(property_id, it->second);
    } else {
      target->ResetSimpleStyle(property_id);
    }
  }
}

void StyleResolver::ResolveStyleObjects(style::StyleObject** old_ptr,
                                        style::StyleObject** new_ptr,
                                        style::SimpleStyleNode* target) {
  // Continue as long as there are elements in either the old or new list
  while ((old_ptr && *old_ptr) || (new_ptr && *new_ptr)) {
    // Case 1: New list is exhausted, so remaining old styles are removed.
    if (!new_ptr || !(*new_ptr)) {
      HandleRemovedStyleObject(old_ptr, target);
      // Case 2: Old list is exhausted, so remaining new styles are added.
    } else if (!old_ptr || !(*old_ptr)) {
      HandleAddedStyleObject(new_ptr, target);
      // Case 3: Both lists have elements, and they are the same.
    } else if (*old_ptr == *new_ptr) {
      // Elements match, move both pointers
      ++old_ptr;
      ++new_ptr;
      // Case 4: Both lists have elements, but they are different.
    } else {
      // Check if the current new style object exists later in the old list.
      // If it does, it means the current old style object was removed.
      if (IsNewObjectInOldArrayLater(old_ptr, *new_ptr)) {
        HandleRemovedStyleObject(old_ptr, target);
        // Otherwise, the current new style object is a new addition.
      } else {
        while ((*old_ptr) != nullptr) {
          HandleRemovedStyleObject(old_ptr, target);
        }
        HandleAddedStyleObject(new_ptr, target);
      }
    }
  }
}

void StyleResolver::ResolveStyleObjectsBasedOnExistingMap(
    const tasm::StyleMap& old_dcl_style, style::StyleObject** new_ptr,
    style::SimpleStyleNode* target) {
  // Early return if no new style objects and no existing styles
  if (!new_ptr && old_dcl_style.empty()) {
    return;
  }

  // Reserve space to avoid reallocations - estimate based on old + new
  // properties
  tasm::StyleMap resolved_property;
  const size_t estimated_size = old_dcl_style.size() + (new_ptr ? 8 : 0);
  resolved_property.reserve(estimated_size);

  // Merge all properties from new style objects
  if (new_ptr) {
    for (auto** it = new_ptr; *it; ++it) {
      (*it)->FromBinary();
      resolved_property.merge((*it)->Properties());
    }
  }

  // Update target only if we have resolved properties
  if (!resolved_property.empty()) {
    // Update to new style object.
    // Reset any properties from old_dcl_style that don't exist in the new
    // styles
    for (const auto& [property_id, value] : old_dcl_style) {
      if (!resolved_property.contains(property_id)) {
        target->ResetSimpleStyle(property_id);
      }
    }

    target->UpdateSimpleStyles(std::move(resolved_property));

  } else {
    // Reset every styles, since the new styleObject array is empty.
    for (const auto& [property_id, value] : old_dcl_style) {
      target->ResetSimpleStyle(property_id);
    }
    // Keep this empty update so the reset-only path still goes through the
    // normal flush/prop-bundle tail in UpdateSimpleStyles(...).
    target->UpdateSimpleStyles(tasm::StyleMap{});
  }
}

void StyleResolver::ResolveStyleObjectsBasedOnExistingMap(
    const tasm::StyleMap& old_static_style, style::StyleObject** new_static_ptr,
    const tasm::StyleMap* old_dynamic_style,
    style::StyleObject* new_dynamic_obj, bool static_dirty, bool dynamic_dirty,
    style::SimpleStyleNode* target) {
  const bool has_dynamic_layer =
      (old_dynamic_style != nullptr && !old_dynamic_style->empty()) ||
      HasStyleObject(new_dynamic_obj);

  if (static_dirty && !dynamic_dirty && !has_dynamic_layer) {
    // Exact old fast path: no dynamic layer exists, so keep the historical
    // static-only behavior untouched.
    ResolveStyleObjectsBasedOnExistingMap(old_static_style, new_static_ptr,
                                          target);
    return;
  }

  if (static_dirty) {
    // Static changed => resolve both layers. Dynamic may be unchanged, but it
    // still needs to be re-applied on top of the new static/base result.
    tasm::StyleMap new_static_styles =
        ResolveStyleObjectProperties(new_static_ptr);
    tasm::StyleMap new_dynamic_styles =
        ResolveDynamicStyleObjectProperties(new_dynamic_obj);

    if (!dynamic_dirty && new_dynamic_styles.empty() && old_dynamic_style &&
        !old_dynamic_style->empty()) {
      // No new dynamic style change, old_dynamic_style == new_dynamic_styles
      new_dynamic_styles = *old_dynamic_style;
    }

    ResetRemovedEffectiveProperties(old_static_style, old_dynamic_style,
                                    new_static_styles, new_dynamic_styles,
                                    target);
    target->UpdateStaticAndDynamicSimpleStyles(std::move(new_static_styles),
                                               std::move(new_dynamic_styles));
    return;
  }

  if (!dynamic_dirty) {
    return;
  }

  // Static is unchanged here, so only resolve/diff the dynamic layer and let
  // removals fall back to the committed static/base map.
  tasm::StyleMap new_dynamic_styles =
      ResolveDynamicStyleObjectProperties(new_dynamic_obj);
  if ((old_dynamic_style == nullptr || old_dynamic_style->empty()) &&
      new_dynamic_styles.empty()) {
    return;
  }
  if (old_dynamic_style != nullptr &&
      *old_dynamic_style == new_dynamic_styles) {
    return;
  }
  ResetRemovedDynamicProperties(old_dynamic_style, new_dynamic_styles,
                                old_static_style, target);
  target->UpdateDynamicSimpleStyles(std::move(new_dynamic_styles));
}

ElementManager* StyleResolver::manager() const {
  return element()->element_manager();
}

static bool DeclaresAnimationName(const StyleMap& map) {
  // var() can defer expansion of the animation shorthand until substitution.
  return map.contains(kPropertyIDAnimationName) ||
         map.contains(kPropertyIDAnimation);
}

StyleResolver::HostAnimationNamePriority
StyleResolver::GetHostAnimationNamePriority() const {
  const auto declares_name = [](const StyleMap* map) {
    return DeclaresAnimationName(*map);
  };
  if (std::any_of(matched_host_important_style_map.begin(),
                  matched_host_important_style_map.end(), declares_name)) {
    return HostAnimationNamePriority::kImportant;
  }
  // Normal declarations from the attached tree precede the containing tree.
  const auto boundary = matched_style_map.begin() + matched_host_normal_count_;
  if (std::any_of(matched_style_map.begin(), boundary, declares_name) &&
      std::none_of(boundary, matched_style_map.end(), declares_name) &&
      std::none_of(matched_important_style_map.begin(),
                   matched_important_style_map.end(), declares_name)) {
    return HostAnimationNamePriority::kNormal;
  }
  return HostAnimationNamePriority::kNone;
}

void StyleResolver::ResolveStyle(StyleMap& result, CSSFragment* fragment,
                                 CSSVariableMap* changed_css_vars) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CSS_PATCH_RESOLVE_STYLE);

  Element* element_ = element();

  if (element_->data_model() == nullptr) {
    LOGE("StyleResolver::ResolveStyle failed since data_model is null.");
    return;
  }

  if (!element_->WillResolveStyle(result, changed_css_vars)) {
    return;
  }

  StyleMap important_result;

  CollectRulesFromScopes(element_->data_model(), fragment,
                         element_->GetHostRuleFragment());
  const auto host_priority = element_->HasShadowRoot()
                                 ? GetHostAnimationNamePriority()
                                 : HostAnimationNamePriority::kNone;

  DidCollectMatchedRules(element_->data_model(), result, important_result,
                         changed_css_vars, element_->CountInlineStyles());

  HandleCSSVariables(result);
  HandleCSSVariables(important_result);

  // Inline styles may contain CSS variables that are not present in the other
  // styles. We need to re-resolve CSS variables if they are present in inline
  // styles.
  StyleMap important_inline_styles;
  bool from_host = host_priority == HostAnimationNamePriority::kImportant;
  bool has_inline_vars;
  if (host_priority == HostAnimationNamePriority::kNormal) {
    // Use the parsed declarations: an invalid inline animation must not
    // change the tree of an otherwise winning host reference.
    StyleMap inline_styles;
    has_inline_vars =
        element_->MergeInlineStyles(inline_styles, important_inline_styles);
    from_host = !DeclaresAnimationName(inline_styles) &&
                !DeclaresAnimationName(important_inline_styles);
    result.merge(inline_styles);
  } else {
    has_inline_vars =
        element_->MergeInlineStyles(result, important_inline_styles);
  }
  if (element_->HasShadowRoot()) {
    const auto* attributes = element_->PeekCommittedStylesFromAttributes();
    element_->SetAnimationNameFromHostRule(
        from_host && (!attributes || !DeclaresAnimationName(*attributes)));
  }
  if (has_inline_vars) HandleCSSVariables(result);
  if (!matched_host_important_style_map.empty() || has_inline_vars) {
    MergeHostImportantStyles(important_inline_styles);
    HandleCSSVariables(important_inline_styles);
  }
  if (!important_inline_styles.empty()) {
    important_result.merge(important_inline_styles);
  }
  if (!important_result.empty()) {
    result.merge(important_result);
  }
}

void StyleResolver::HandlePseudoElement(CSSFragment* fragment) {
  Element* element_ = element();
  if (!element_->pseudo_elements_.has_value() &&
      !HasPseudoRules(fragment, element()->GetHostRuleFragment())) {
    return;
  }
  if (element_->HasTextSelection() && !element_->is_inline_element()) {
    ResolvePseudoElement(kPseudoStateSelection, fragment, element_,
                         kCSSSelectorSelection);
  }
  if (element_->HasPlaceHolder()) {
    ResolvePseudoElement(kPseudoStatePlaceHolder, fragment, element_,
                         kCSSSelectorPlaceholder);
  }
}

namespace {
struct PseudoElementDescriptor {
  PseudoState state;
  const char* selector;
  bool (*predicate)(Element*);
};
}  // namespace

void StyleResolver::ResolvePseudoElementsForNewPipeline(CSSFragment* fragment) {
  Element* current_element = element();
  if (!current_element->pseudo_elements_.has_value() &&
      !HasPseudoRules(fragment, element()->GetHostRuleFragment())) {
    return;
  }

  static constexpr std::array<PseudoElementDescriptor, 2>
      kPseudoElementRegistry = {{
          {kPseudoStateSelection, kCSSSelectorSelection,
           [](Element* element) {
             return element->HasTextSelection() &&
                    !element->is_inline_element();
           }},
          {kPseudoStatePlaceHolder, kCSSSelectorPlaceholder,
           [](Element* element) { return element->HasPlaceHolder(); }},
      }};
  for (const auto& descriptor : kPseudoElementRegistry) {
    if (descriptor.predicate && descriptor.predicate(current_element)) {
      ResolvePseudoElement(descriptor.state, fragment, current_element,
                           descriptor.selector);
    }
  }
}

void StyleResolver::ResolvePseudoElement(PseudoState pseudo_state,
                                         CSSFragment* fragment,
                                         Element* element,
                                         const char* pseudo_selector) {
  StyleMap result;
  StyleMap important_result;
  auto* host_fragment = element->GetHostRuleFragment();
  bool use_ng = fragment && fragment->enable_css_selector();
  if (use_ng || host_fragment) {
    AttributeHolder attribute_holder;
    attribute_holder.AddPseudoState(pseudo_state);
    attribute_holder.SetPseudoElementOwner(element->data_model());
    CollectRulesFromScopes(&attribute_holder, use_ng ? fragment : nullptr,
                           host_fragment);
    // A pseudo match must not replace the originating element's variable map;
    // its children (including shadow children) still inherit from that element.
    DidCollectMatchedRules(&attribute_holder, result, important_result);
    MergeHostImportantStyles(important_result);
  }
  if (fragment && !use_ng) {
    ParsePseudoCSSTokensForFiber(element, fragment, pseudo_selector, result);
    // Note: old pseudo token path doesn't have important_attributes_ yet.
  }

  if (!result.empty()) {
    HandleCSSVariables(result);
  }
  if (!important_result.empty()) {
    HandleCSSVariables(important_result);
  }
  result.merge(important_result);
  element->PrepareOrUpdatePseudoElement(pseudo_state, result);
}

template <typename Visitor>
void StyleResolver::ForEachImportantVariable(const AttributeHolder& holder,
                                             Visitor&& visitor) {
  for (const auto* vars : matched_important_variables) {
    for (const auto& [name, value] : *vars) {
      visitor(name, value, !holder.IsInlineVariableImportant(name));
    }
  }
  // Inner important declarations outrank even an inline important declaration.
  for (const auto* vars : matched_host_important_variables) {
    for (const auto& [name, value] : *vars) visitor(name, value, true);
  }
}

void StyleResolver::DidCollectMatchedRules(AttributeHolder* holder,
                                           StyleMap& result,
                                           StyleMap& important_result,
                                           CSSVariableMap* changed_css_vars,
                                           size_t base_reserving_size) {
  {
    auto& tls_matched_style_map = matched_style_map;
    auto& tls_matched_important_style_map = matched_important_style_map;

    size_t normal_reserve = base_reserving_size;
    size_t important_reserve = 0;
    for (auto matched_style_ptr : tls_matched_style_map) {
      normal_reserve += matched_style_ptr->size();
    }
    for (auto matched_style_ptr : tls_matched_important_style_map) {
      important_reserve += matched_style_ptr->size();
    }

    result.reserve(normal_reserve);
    important_result.reserve(important_reserve);

    for (auto matched_style_ptr : tls_matched_style_map) {
      result.merge(*matched_style_ptr);
    }
    tls_matched_style_map.clear();

    for (auto matched_style_ptr : tls_matched_important_style_map) {
      important_result.merge(*matched_style_ptr);
    }
    tls_matched_important_style_map.clear();
  }

  {
    auto& tls_matched_variable_map = matched_variable_map;
    // Early return if both matched_variable_map and holder's css_variable_map
    // are empty, no difference check is needed.
    if (tls_matched_variable_map.empty() &&
        holder->css_variables_map().empty()) {
      holder->UpdateVariableOverrides({}, changed_css_vars);
      return;
    }

    base::LinearFlatSet<base::String> overrides;
    auto cascade = [&](auto&& apply) {
      for (const auto* vars : tls_matched_variable_map) {
        for (const auto& [name, value] : *vars) apply(name, value);
      }
      ForEachImportantVariable(*holder, [&](const auto& name, const auto& value,
                                            bool overrides_inline) {
        apply(name, value);
        if (overrides_inline) overrides.insert(name);
      });
    };

    // When CSSInlineVariables is enabled, use bulk update for better
    // performance and proper invalidation handling.
    if (element()->IsCSSInlineVariablesEnabled() ||
        element()->needs_style_sheet_variable_diff_) {
      // Merge all matched CSS variables into a single map
      // and let AttributeHolder handle the diff computation.
      size_t reserve_count = 0;
      for (auto variable_ptr : tls_matched_variable_map) {
        reserve_count += variable_ptr->size();
      }
      CSSVariableMap merged_vars;
      merged_vars.reserve(reserve_count);
      cascade([&](const auto& key, const auto& value) {
        merged_vars.insert_or_assign(key, value);
      });
      holder->UpdateCSSVariable(std::move(merged_vars), changed_css_vars);
    } else {
      // Legacy path: update variables one at a time
      // Note: Removal handling is only properly supported in the new bulk
      // update path with CSSInlineVariablesEnabled(). Legacy mode will be
      // deprecated.
      cascade([&](const auto& key, const auto& value) {
        holder->UpdateCSSVariable(key, value, changed_css_vars);
      });
    }
    holder->UpdateVariableOverrides(std::move(overrides), changed_css_vars);
    tls_matched_variable_map.clear();
    matched_important_variables.clear();
    matched_host_important_variables.clear();
  }
}

void StyleResolver::HandleCSSVariables(StyleMap& styles) {
  Element* element_ = element();
  if (element_->data_model() == nullptr) {
    LOGE("StyleResolver::HandleCSSVariables failed since data_model is null.");
    return;
  }

  CSSVariableHandler handler(true);
  bool has_css_variable_in_style_map = false;
  bool is_css_inline_variables_enabled =
      element_->IsCSSInlineVariablesEnabled();
  if (element_->is_greedy_parallel_flush()) {
    has_css_variable_in_style_map = handler.HasCSSVariableInStyleMap(styles);
    if (has_css_variable_in_style_map ||
        (is_css_inline_variables_enabled &&
         handler.HasCSSVariableInHolder(element_->data_model()))) {
      // mark need refresh style in parallel flush with css variables in
      // StyleMap
      element_->MarkRefreshCSSStyles();
    }
  } else {
    // Runtime edits can introduce parsed var() references even when the
    // bundle uses legacy variables. Those references still need the inherited
    // custom property map for substitution.
    bool needs_variable_resolution = false;
    if (!is_css_inline_variables_enabled) {
      for (const auto& entry : styles) {
        if (entry.second.NeedsVariableResolution()) {
          needs_variable_resolution = true;
          break;
        }
      }
    }
    if (is_css_inline_variables_enabled || needs_variable_resolution) {
      element_->CollectCustomProperties(element_->data_model());
    }

    has_css_variable_in_style_map = handler.HandleCSSVariables(
        styles, element_->data_model(), GetCSSParserConfigs());
  }

  if (has_css_variable_in_style_map || is_css_inline_variables_enabled) {
    element_->element_manager()->SetRequireCSSVariables(true);
  }
}

void StyleResolver::MergeHostImportantStyles(StyleMap& result) {
  for (auto* map : matched_host_important_style_map) result.merge(*map);
  matched_host_important_style_map.clear();
}

void StyleResolver::ImportantDeclarations::Append(CSSParseToken& token) {
  AppendMatchedStyle(token.GetImportantAttributes(), styles);
  if (const auto* vars = token.GetImportantStyleVariables()) {
    variables.emplace_back(vars);
  }
}

void StyleResolver::MergeToken(CSSParseToken* token,
                               ImportantDeclarations important) {
  if (!token) {
    return;
  }
  AppendMatchedStyle(token->GetAttributes(), matched_style_map);
  important.Append(*token);
  SetCSSVariableToNode(token->GetStyleVariables());
}

void StyleResolver::SetCSSVariableToNode(const CSSVariableMap& matched) {
  if (matched.empty()) {
    return;
  }
  matched_variable_map.emplace_back(&matched);
}

static bool CompareRules(const css::MatchedRule& matched_rule1,
                         const css::MatchedRule& matched_rule2) {
  if (matched_rule1.LayerOrder() != matched_rule2.LayerOrder())
    return matched_rule1.LayerOrder() < matched_rule2.LayerOrder();

  unsigned specificity1 = matched_rule1.Specificity();
  unsigned specificity2 = matched_rule2.Specificity();
  if (specificity1 != specificity2) return specificity1 < specificity2;

  return matched_rule1.Position() < matched_rule2.Position();
}

bool StyleResolver::FragmentsHasMediaQueries(CSSFragment* style_sheet) {
  return style_sheet && style_sheet->HasMediaQueryRules();
}

uint8_t StyleResolver::GetFeatureFlags(CSSFragment* style_sheet) {
  if (!style_sheet) return css::RuleSet::kNoFeatures;
  return style_sheet->GetFeatureFlags();
}

StyleResolver::MatchedVector<css::MatchedRule> StyleResolver::GetCSSMatchedRule(
    AttributeHolder* node, CSSFragment* style_sheet,
    const css::MediaQueryEvaluator* media_query_evaluator,
    const css::SupportsEvaluator* supports_evaluator) {
  MatchedVector<css::MatchedRule> matched_rules;
  unsigned level = 0;
  if (style_sheet) {
    struct Ctx {
      AttributeHolder* node;
      unsigned* level;
      MatchedVector<css::MatchedRule>* matched_rules;
      const css::MediaQueryEvaluator* media_query_evaluator;
      const css::SupportsEvaluator* supports_evaluator;
      css::StyleNode* scope_host;
    };
    Ctx ctx{node,
            &level,
            &matched_rules,
            media_query_evaluator,
            supports_evaluator,
            style_sheet->SelectorScopeHost()};
    style_sheet->ForEachRuleSet(
        [](css::RuleSet* rule_set, void* cb_data) {
          auto* c = static_cast<Ctx*>(cb_data);
          rule_set->MatchStyles(c->node, *c->level, *c->matched_rules,
                                c->media_query_evaluator, c->supports_evaluator,
                                c->scope_host);
        },
        &ctx);

    // Cascade layers are rare; skip the whole layer-order pass unless this
    // stylesheet (or an adopted one) actually declares @layer. The cached
    // HasCascadeLayers() gate is O(1), so the no-layer path avoids scanning
    // matched rules and adopted stylesheets.
    if (style_sheet->HasCascadeLayers()) {
      // Skip when no matched rule belongs to an explicit layer
      std::shared_ptr<const css::CascadeLayerMap> layer_map;
      bool layer_map_queried = false;
      for (auto& rule : matched_rules) {
        if (auto* layer = rule.Data()->Layer()) {
          if (!layer_map_queried) {
            layer_map = style_sheet->GetCascadeLayerMap();
            layer_map_queried = true;
          }
          if (layer_map) {
            rule.SetLayerOrder(layer_map->GetLayerOrder(layer));
          }
        }
      }
    }
  }

  base::InsertionSort(matched_rules.data(), matched_rules.size(), CompareRules);
  return matched_rules;
}

std::unique_ptr<css::MediaQueryEvaluator>
StyleResolver::BuildMediaQueryEvaluator(ElementManager* element_manager,
                                        Element* owning_element) {
  css::MediaValues values;
  if (element_manager) {
    const auto& env_config = element_manager->GetLynxEnvConfig();
    float width = env_config.ViewportWidth().IsDefinite()
                      ? env_config.ViewportWidth().ToFloat()
                      : env_config.ScreenWidth();
    float height = env_config.ViewportHeight().IsDefinite()
                       ? env_config.ViewportHeight().ToFloat()
                       : env_config.ScreenHeight();
    float layout_unit = env_config.LayoutsUnitPerPx();
    if (layout_unit == 0) {
      layout_unit = 1.f;
    }
    width /= layout_unit;
    height /= layout_unit;
    values = css::MediaValues::WithViewport(width, height,
                                            env_config.DevicePixelRatio());
    values.SetPreferredColorScheme(env_config.PreferredColorScheme());
    if (Element* root = element_manager->root()) {
      values.SetRootFontSize(root->GetFontSize() / layout_unit);
    }
    if (owning_element) {
      values.SetFontSize(owning_element->GetFontSize() / layout_unit);
    }
  }
  return std::make_unique<css::MediaQueryEvaluator>(values);
}

void StyleResolver::GetCSSStyleNew(AttributeHolder* node,
                                   CSSFragment* style_sheet,
                                   ImportantDeclarations important) {
  const uint8_t flags = GetFeatureFlags(style_sheet);
  std::unique_ptr<css::MediaQueryEvaluator> media_query_evaluator;
  if (flags & css::RuleSet::kHasMediaQuery) {
    media_query_evaluator = BuildMediaQueryEvaluator(manager(), element());
  }
  std::unique_ptr<css::SupportsEvaluator> supports_evaluator;
  if (flags & css::RuleSet::kHasSupports) {
    supports_evaluator =
        std::make_unique<css::SupportsEvaluator>(GetCSSParserConfigs());
  }
  auto matched_rules = GetCSSMatchedRule(
      node, style_sheet, media_query_evaluator.get(), supports_evaluator.get());

  if (!matched_rules.empty() &&
      matched_rules[0].LayerOrder() !=
          css::CascadeLayer::kImplicitOuterLayerOrder) {
    // Merge normal declarations forward (winner sorts last). !important only
    // reverses the layer dimension, handled by the grouped traversal below.
    for (const auto& matched : matched_rules) {
      if (matched.Data()->Rule()->Token() != nullptr) {
        auto* token = matched.Data()->Rule()->Token().get();
        AppendMatchedStyle(token->GetAttributes(), matched_style_map);
        SetCSSVariableToNode(token->GetStyleVariables());
      }
    }
    // !important reverses layer priority but keeps specificity/source order.
    // Equal-layer rules are contiguous (CompareRules sorts by layer first), so
    // walk layer groups back-to-front, each group front-to-back.
    for (auto group_end = matched_rules.end();
         group_end != matched_rules.begin();) {
      auto group_begin = group_end - 1;
      const auto layer_order = group_begin->LayerOrder();
      while (group_begin != matched_rules.begin() &&
             (group_begin - 1)->LayerOrder() == layer_order) {
        --group_begin;
      }
      for (auto it = group_begin; it != group_end; ++it) {
        if (it->Data()->Rule()->Token() != nullptr) {
          auto* token = it->Data()->Rule()->Token().get();
          important.Append(*token);
        }
      }
      group_end = group_begin;
    }
  } else {
    for (const auto& matched : matched_rules) {
      if (matched.Data()->Rule()->Token() != nullptr) {
        auto* token = matched.Data()->Rule()->Token().get();
        MergeToken(token, important);
      }
    }
  }
}

/**
   Preset Global :not() Styles
 */
void StyleResolver::PreSetGlobalPseudoNotCSS(
    CSSSheet::SheetType type, const std::string& rule,
    const std::unordered_map<int, PseudoClassStyleMap>& pseudo_not_global_map,
    CSSFragment* style_sheet, AttributeHolder* node) {
  // Determine if global :not() styles exist
  if (pseudo_not_global_map.size() > 0) {
    PseudoClassStyleMap pseudo_not_global;

    auto it = pseudo_not_global_map.find(type);
    if (it != pseudo_not_global_map.end()) {
      pseudo_not_global = it->second;
    }

    const CSSParserTokenMap& pseudo = style_sheet->pseudo_map();
    for (auto& it : pseudo_not_global) {
      bool is_need_use_pseudo_not_style = false;

      if (type == CSSSheet::CLASS_SELECT) {
        const auto& class_vector = node->classes();

        if (class_vector.size() == 0) {
          // If an element has no class, directly preset the content of the
          // global :not() class selector
          is_need_use_pseudo_not_style = true;
        } else {
          // when the scope of global :not() is class, iterate through classes
          // to check for target class match
          bool is_match_class = false;
          for (const auto& cls : class_vector) {
            const auto class_name = GetClassSelectorRule(cls);
            if (class_name == it.second.scope) {
              is_match_class = true;
              break;
            }
          }
          is_need_use_pseudo_not_style = !is_match_class;
        }
      } else {
        // when the scope of global :not() is tag/id selector, determine whether
        // to apply global :not() styles
        if (it.second.scope != rule || rule.empty()) {
          is_need_use_pseudo_not_style = true;
        }
      }

      if (is_need_use_pseudo_not_style) {
        auto it_pseudo_not = pseudo.find(it.first);
        if (it_pseudo_not != pseudo.end()) {
          MergeToken(it_pseudo_not->second.get());
        }
      }
    }
  }
}

void StyleResolver::ApplyPseudoNotCSSStyle(
    AttributeHolder* node, const PseudoClassStyleMap& pseudo_not_map,
    CSSFragment* style_sheet, const std::string& selector_key) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CSS_PATCH_APPLY_PSEUDO_NOT_STYLE);
  for (const auto& it : pseudo_not_map) {
    const auto& pseudo_key = it.second.selector_key;
    if (selector_key == pseudo_key ||
        GetClassSelectorRule(selector_key) == pseudo_key ||
        GetIDSelectorRule(selector_key) == pseudo_key) {
      bool is_need_use_pseudo_not_style = false;
      if (it.second.scope_type == CSSSheet::NAME_SELECT) {
        if (it.second.scope != node->tag().str()) {
          is_need_use_pseudo_not_style = true;
        }
      } else if (it.second.scope_type == CSSSheet::CLASS_SELECT) {
        const auto& class_vector = node->classes();
        if (class_vector.size() == 0) {
          // When a node has no class and the scope of :not() is a class
          // selector, styles need to be applied.
          is_need_use_pseudo_not_style = true;
        }
        // Handle the case of .class1:not(.class2)
        bool is_match_class = false;
        for (const auto& cls : class_vector) {
          const auto class_name = GetClassSelectorRule(cls);
          if (class_name == it.second.scope && class_name != pseudo_key) {
            is_match_class = true;
            break;
          }
        }

        is_need_use_pseudo_not_style = !is_match_class;
      } else if (it.second.scope_type == CSSSheet::ID_SELECT) {
        if (it.second.scope != GetIDSelectorRule(node->idSelector())) {
          is_need_use_pseudo_not_style = true;
        }
      }

      if (is_need_use_pseudo_not_style) {
        std::string full_pseudo_key = it.first;
        auto it_pseudo_not = style_sheet->pseudo_map().find(full_pseudo_key);
        if (it_pseudo_not != style_sheet->pseudo_map().end()) {
          MergeToken(it_pseudo_not->second.get());
        }
      }
    }
  }
}

void StyleResolver::ApplyPseudoClassChildSelectorStyle(
    Element* current_node, CSSFragment* style_sheet,
    const std::string& selector_key) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              CSS_PATCH_APPLY_PSEUDO_CLASS_CHILD_SELECTOR_STYLE);
  if (current_node->IsFiberArch()) {
    // child selector is only supported in RadonArch.
    return;
  }
  const CSSParserTokenMap& child_pseudo = style_sheet->child_pseudo_map();
  if (child_pseudo.empty()) {
    return;
  }
  Element* parent = nullptr;
  parent = current_node->parent();
  if (!parent) {
    return;
  }
  ElementManager* manager_ = manager();
  for (const auto& it : child_pseudo) {
    if (it.second && it.second->IsPseudoStyleToken() &&
        it.first.compare(0, selector_key.size(), selector_key) == 0) {
      if (it.first.find(kCSSSelectorFirstChild) != std::string::npos) {
        if (current_node == parent->first_child()) {
          report::GlobalFeatureCounter::Count(
              report::LynxFeature::CPP_ENABLE_PSEUDO_CHILD_CSS,
              manager_->GetInstanceId());
          MergeToken(it.second.get());
        }
      }
      if (it.first.find(kCSSSelectorLastChild) != std::string::npos) {
        if (current_node == parent->last_child()) {
          report::GlobalFeatureCounter::Count(
              report::LynxFeature::CPP_ENABLE_PSEUDO_CHILD_CSS,
              manager_->GetInstanceId());
          MergeToken(it.second.get());
        }
      }
    }
  }
}

/*
 * Matching Algorithm:
 *    1. Based on the key, determine if there are any CSS properties.
 *    2. Match the parent node of the node according to the CSS sheet from right
 *       to left, and check if the node's class meets the conditions. For
 *       example: .a .text_hello {"font-size":"10px"} the CSS style exists in
 *       the map as .text_hello. First, find text_hello, then check if the
 *       parent node is a. If it satisfies the condition, return the CSS style.
 *       The selectors are stored as a linked list in css_parse_token within
 *       sheets_.
 */
void StyleResolver::GetCSSByRule(CSSSheet::SheetType type,
                                 CSSFragment* style_sheet,
                                 AttributeHolder* node,
                                 const std::string& rule) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CSS_PATCH_GET_CSS_BY_RULE,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("rule", rule);
              });
  CSSParseToken* token;
  switch (type) {
    case CSSSheet::ID_SELECT:
      token = style_sheet->GetIdStyle(rule);
      break;
    case CSSSheet::NAME_SELECT:
      token = style_sheet->GetTagStyle(rule);
      break;
    case CSSSheet::ALL_SELECT:
      token = style_sheet->GetUniversalStyle(rule);
      break;
    case CSSSheet::PLACEHOLDER_SELECT:
    case CSSSheet::FIRST_CHILD_SELECT:
    case CSSSheet::LAST_CHILD_SELECT:
    case CSSSheet::PSEUDO_FOCUS_SELECT:
    case CSSSheet::SELECTION_SELECT:
    case CSSSheet::PSEUDO_ACTIVE_SELECT:
    case CSSSheet::PSEUDO_HOVER_SELECT:
      token = style_sheet->GetPseudoStyle(rule);
      break;
    default:
      token = style_sheet->GetCSSStyle(rule);
  }

  MergeToken(token);

  if ((type == CSSSheet::CLASS_SELECT || type == CSSSheet::ID_SELECT) &&
      style_sheet->HasCascadeStyle()) {
    ApplyCascadeStyles(style_sheet, node, rule);
  }
}

void StyleResolver::MergeHigherCascadeStyles(
    const std::string& current_selector, const std::string& parent_selector,
    AttributeHolder* node, CSSFragment* style_sheet) {
  std::string integrated_selector =
      MergeCSSSelector(current_selector, parent_selector);
  CSSParseToken* token_parent =
      style_sheet->GetCascadeStyle(integrated_selector);
  MergeToken(token_parent);
}

void StyleResolver::ApplyCascadeStyles(CSSFragment* style_sheet,
                                       AttributeHolder* node,
                                       const std::string& rule) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CSS_PATCH_APPLY_CASCADE_STYLES);
  if (node == nullptr) {
    return;
  }
  const AttributeHolder* node_parent =
      static_cast<AttributeHolder*>(node->HolderParent());
  while (node_parent != nullptr) {
    for (const auto& cls : node_parent->classes()) {
      MergeHigherCascadeStyles(rule, GetClassSelectorRule(cls), node,
                               style_sheet);
      // Support for nested focus pseudo class. This is a naive implementation
      // and should be replaced in the future.
      if (node->GetCascadePseudoEnabled() &&
          node_parent->HasPseudoState(kPseudoStateFocus)) {
        MergeHigherCascadeStyles(rule, GetClassSelectorRule(cls) + ":focus",
                                 node, style_sheet);
      }
    }
    // Current is component and has scope, end the loop
    if (!node_parent->GetRemoveDescendantSelectorScope() &&
        node_parent->IsComponent()) {
      break;
    }
    node_parent = static_cast<AttributeHolder*>(node_parent->HolderParent());
  }

  node_parent = static_cast<AttributeHolder*>(node->HolderParent());
  while (node_parent != nullptr) {
    const base::String& id_node = node_parent->idSelector();
    if (!id_node.empty()) {
      const std::string rule_id_selector = GetIDSelectorRule(id_node);
      MergeHigherCascadeStyles(rule, rule_id_selector, node, style_sheet);
      if (node->GetCascadePseudoEnabled() &&
          node_parent->HasPseudoState(kPseudoStateFocus)) {
        MergeHigherCascadeStyles(rule, rule_id_selector + ":focus", node,
                                 style_sheet);
      }
    }
    // Current is component and has scope, end the loop
    if (!node_parent->GetRemoveDescendantSelectorScope() &&
        node_parent->IsComponent()) {
      break;
    }
    node_parent = static_cast<AttributeHolder*>(node_parent->HolderParent());
  }
}

void StyleResolver::GetPseudoClassStyle(PseudoClassType pseudo_type,
                                        CSSFragment* style_sheet,
                                        AttributeHolder* node) {
  std::string pseudo_class_name;
  switch (pseudo_type) {
    case PseudoClassType::kFocus:
      pseudo_class_name = ":focus";
      break;
    case PseudoClassType::kHover:
      pseudo_class_name = ":hover";
      break;
    case PseudoClassType::kActive:
      pseudo_class_name = ":active";
      break;
    default:
      return;
  }

  GetCSSByRule(CSSSheet::PSEUDO_FOCUS_SELECT, style_sheet, node,
               pseudo_class_name);

  GetCSSByRule(CSSSheet::PSEUDO_FOCUS_SELECT, style_sheet, node,
               std::string("*") + pseudo_class_name);

  const base::String& tag_node = node->tag();
  if (!tag_node.empty()) {
    GetCSSByRule(CSSSheet::PSEUDO_FOCUS_SELECT, style_sheet, node,
                 tag_node.str() + pseudo_class_name);
  }

  for (const auto& cls : node->classes()) {
    const auto rule_class_selector = GetClassSelectorRule(cls);
    GetCSSByRule(CSSSheet::PSEUDO_FOCUS_SELECT, style_sheet, node,
                 rule_class_selector + pseudo_class_name);
  }

  if (!node->idSelector().empty()) {
    auto rule_name = GetIDSelectorRule(node->idSelector()) + pseudo_class_name;
    GetCSSByRule(CSSSheet::PSEUDO_FOCUS_SELECT, style_sheet, node, rule_name);
  }
}

void StyleResolver::GetCSSStyleForFiber(Element* node,
                                        CSSFragment* style_sheet) {
  ElementManager* manager_ = manager();
  style_sheet->InitPseudoNotStyle();
  // If has_pseudo_not_style means the pseudo_not_style is not empty
  const auto has_pseudo_not_style = style_sheet->HasPseudoNotStyle();
  auto* holder = node->data_model();
  if (style_sheet->HasCSSStyle()) {
    // process "*" first
    CSSParseToken* token = style_sheet->GetCSSStyle("*");
    if (token) {
      MergeToken(token);
    }

    // Start by processing the tag selectors first
    const base::String& tag_node = holder->tag();
    if (!tag_node.empty()) {
      const std::string& rule_tag_selector = tag_node.str();
      if (has_pseudo_not_style) {
        PreSetGlobalPseudoNotCSS(
            CSSSheet::NAME_SELECT, rule_tag_selector,
            style_sheet->pseudo_not_style().pseudo_not_global_map, style_sheet,
            holder);
      }
      token = style_sheet->GetCSSStyle(rule_tag_selector);
      if (token) {
        MergeToken(token);
      }
      if (has_pseudo_not_style) {
        report::GlobalFeatureCounter::Count(
            report::LynxFeature::CPP_ENABLE_PSEUDO_NOT_CSS,
            manager_->GetInstanceId());
        ApplyPseudoNotCSSStyle(
            holder, style_sheet->pseudo_not_style().pseudo_not_for_tag,
            style_sheet, rule_tag_selector);
      }
      ApplyPseudoClassChildSelectorStyle(node, style_sheet, rule_tag_selector);
    }

    // Class selectors
    if (has_pseudo_not_style) {
      PreSetGlobalPseudoNotCSS(
          CSSSheet::CLASS_SELECT, "",
          style_sheet->pseudo_not_style().pseudo_not_global_map, style_sheet,
          holder);
    }
    for (const auto& cls : holder->classes()) {
      const std::string rule_class_selector = GetClassSelectorRule(cls);
      token = style_sheet->GetCSSStyle(rule_class_selector);
      if (token) {
        MergeToken(token);
      }
      ApplyCascadeStylesForFiber(style_sheet, node, rule_class_selector);
      if (has_pseudo_not_style) {
        report::GlobalFeatureCounter::Count(
            report::LynxFeature::CPP_ENABLE_PSEUDO_NOT_CSS,
            manager_->GetInstanceId());
        ApplyPseudoNotCSSStyle(
            holder, style_sheet->pseudo_not_style().pseudo_not_for_class,
            style_sheet, rule_class_selector);
      }
      ApplyPseudoClassChildSelectorStyle(node, style_sheet,
                                         rule_class_selector);
    }

    // handle pseudo state
    if (holder->HasPseudoState(kPseudoStateFocus)) {
      GetPseudoClassStyle(PseudoClassType::kFocus, style_sheet, holder);
    }

    if (holder->HasPseudoState(kPseudoStateHover)) {
      GetPseudoClassStyle(PseudoClassType::kHover, style_sheet, holder);
    }

    if (holder->HasPseudoState(kPseudoStateActive)) {
      GetPseudoClassStyle(PseudoClassType::kActive, style_sheet, holder);
    }

    // ID selector
    const base::String& id_node = holder->idSelector();
    if (!id_node.empty()) {
      const std::string rule_id_selector = GetIDSelectorRule(id_node);
      if (has_pseudo_not_style) {
        PreSetGlobalPseudoNotCSS(
            CSSSheet::ID_SELECT, rule_id_selector,
            style_sheet->pseudo_not_style().pseudo_not_global_map, style_sheet,
            holder);
      }
      token = style_sheet->GetCSSStyle(rule_id_selector);
      if (token) {
        MergeToken(token);
      }
      ApplyCascadeStylesForFiber(style_sheet, node, rule_id_selector);
      if (has_pseudo_not_style) {
        report::GlobalFeatureCounter::Count(
            report::LynxFeature::CPP_ENABLE_PSEUDO_NOT_CSS,
            manager_->GetInstanceId());
        ApplyPseudoNotCSSStyle(
            holder, style_sheet->pseudo_not_style().pseudo_not_for_id,
            style_sheet, rule_id_selector);
      }
      ApplyPseudoClassChildSelectorStyle(node, style_sheet, rule_id_selector);
    } else if (has_pseudo_not_style) {
      // if the node doesn't contains the id selector, then try to apply the id
      // selector form global :not() selector
      PreSetGlobalPseudoNotCSS(
          CSSSheet::ID_SELECT, "",
          style_sheet->pseudo_not_style().pseudo_not_global_map, style_sheet,
          holder);
    }
  }
}

void StyleResolver::ApplyCascadeStylesForFiber(CSSFragment* style_sheet,
                                               Element* node,
                                               const std::string& rule) {
  // for descendant selector, we just find the parent class in current
  // component scope!
  if (style_sheet->HasCascadeStyle()) {
    for (auto* node_parent = node->ParentForCSSSelectors(); node_parent;
         node_parent = node_parent->ParentForCSSSelectors()) {
      // TTML: all the element in the same scope
      // React:  decided by react runtime
      if (node->GetStyleScopeHost() || node->IsInSameCSSScope(node_parent) ||
          node->element_manager()->GetRemoveDescendantSelectorScope()) {
        // class descendant selector
        for (const auto& clazz : node_parent->data_model()->classes()) {
          MergeHigherCascadeStylesForFiber(rule, GetClassSelectorRule(clazz),
                                           node->data_model(), style_sheet);

          // NOTE: Support for nested focus pseudo class. This is a naive
          // implementation and should be replaced in the future.
          if (node->element_manager()->GetEnableCascadePseudo() &&
              node_parent->data_model()->HasPseudoState(kPseudoStateFocus)) {
            MergeHigherCascadeStylesForFiber(
                rule, GetClassSelectorRule(clazz) + ":focus",
                node->data_model(), style_sheet);
          }
        }
        // id descendant selector
        const auto& id_selector = node_parent->data_model()->idSelector();
        if (!id_selector.empty()) {
          const std::string rule_id_selector = GetIDSelectorRule(id_selector);
          MergeHigherCascadeStylesForFiber(rule, rule_id_selector,
                                           node->data_model(), style_sheet);

          // NOTE: Support for nested focus pseudo class. This is a naive
          // implementation and should be replaced in the future.
          if (node->element_manager()->GetEnableCascadePseudo() &&
              node_parent->data_model()->HasPseudoState(kPseudoStateFocus)) {
            MergeHigherCascadeStylesForFiber(rule, rule_id_selector + ":focus",
                                             node->data_model(), style_sheet);
          }
        }
      }
      if (node_parent->is_component() && !node->GetStyleScopeHost() &&
          !node->element_manager()->GetRemoveDescendantSelectorScope()) {
        // descendant selector only works in current component scope!
        break;
      }
    }
  }
}

void StyleResolver::MergeHigherCascadeStylesForFiber(
    const std::string& current_selector, const std::string& parent_selector,
    AttributeHolder* node, CSSFragment* style_sheet) {
  std::string integrated_selector =
      MergeCSSSelector(current_selector, parent_selector);
  CSSParseToken* token_parent =
      style_sheet->GetCascadeStyle(integrated_selector);
  MergeToken(token_parent);
}

const tasm::CSSParserConfigs& StyleResolver::GetCSSParserConfigs() {
  ElementManager* manager_ = manager();
  if (manager_) {
    return manager_->GetCSSParserConfigs();
  }
  static base::NoDestructor<tasm::CSSParserConfigs> kDefaultCSSConfigs;
  return *kDefaultCSSConfigs;
}

void StyleResolver::ParsePlaceHolderTokens(PseudoPlaceHolderStyles& result,
                                           const StyleMap& map) {
  for (const auto& i : map) {
    auto id = i.first;
    auto& value = i.second;
    if (id == kPropertyIDColor) {
      result.color_ = value;
    } else if (id == kPropertyIDFontSize) {
      result.font_size_ = value;
    } else if (id == kPropertyIDFontWeight) {
      result.font_weight_ = value;
    } else if (id == kPropertyIDFontFamily) {
      result.font_family_ = value;
    } else {
      UnitHandler::CSSWarning(false,
                              GetCSSParserConfigs().enable_css_strict_mode,
                              "placeholder only support color && font-size");
    }
  }
}

PseudoPlaceHolderStyles StyleResolver::ParsePlaceHolderTokens(
    const InlineTokenVector& tokens) {
  PseudoPlaceHolderStyles result;

  for (const auto& token : tokens) {
    auto& map = token->GetAttributes();
    ParsePlaceHolderTokens(result, map);
  }
  return result;
}

StyleResolver::InlineTokenVector StyleResolver::ParsePseudoCSSTokens(
    AttributeHolder* node, const char* selector) {
  InlineTokenVector tokens;

  CSSFragment* fragment = node->ParentStyleSheet();
  if (!fragment) return tokens;

  const base::String& tag_node = node->tag();
  // Global  ::xxx
  {
    auto token = fragment->GetPseudoStyle(selector);
    if (token) {
      tokens.emplace_back(token);
    }
  }

  // tag selector  tag::xxx
  if (!tag_node.empty()) {
    std::string rule = tag_node.str() + selector;
    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      tokens.emplace_back(token);
    }
  }

  // class selector  .class::xxx
  auto const& class_list = node->classes();
  for (auto const& clazz : class_list) {
    std::string rule = kCSSSelectorClass + clazz.str() + selector;

    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      tokens.emplace_back(token);
    }
  }

  // id selector #id::xxx
  auto const& id = node->idSelector();
  if (!id.empty()) {
    std::string rule = kCSSSelectorID + id.str() + selector;
    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      tokens.emplace_back(token);
    }
  }

  return tokens;
}

void StyleResolver::ParsePseudoCSSTokensForFiber(Element* element,
                                                 CSSFragment* fragment,
                                                 const char* selector,
                                                 StyleMap& map) {
  if (!fragment) {
    return;
  }

  const base::String& tag_node = element->GetTag();
  // Global  ::xxx
  {
    auto token = fragment->GetPseudoStyle(selector);
    if (token) {
      map.merge(token->GetAttributes());
    }
  }

  // tag selector  tag::xxx
  if (!tag_node.empty()) {
    std::string rule = tag_node.str() + selector;
    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      map.merge(token->GetAttributes());
    }
  }

  // class selector  .class::xxx
  auto const& class_list = element->classes();
  for (auto const& clazz : class_list) {
    std::string rule = kCSSSelectorClass + clazz.str() + selector;
    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      map.merge(token->GetAttributes());
    }
  }

  // id selector #id::xxx
  auto const& id = element->GetIdSelector();
  if (!id.empty()) {
    std::string rule = kCSSSelectorID + id.str() + selector;
    auto token = fragment->GetPseudoStyle(rule);
    if (token) {
      map.merge(token->GetAttributes());
    }
  }
}

std::unique_ptr<starlight::ComputedCSSStyle>
StyleResolver::CreateInitialComputedStyle(
    const starlight::ComputedCSSStyle* parent_style,
    const starlight::ComputedCSSStyle* previous_style) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              STYLE_RESOLVER_CREATE_INITIAL_COMPUTED_STYLE);
  auto* element_manager = manager();
  auto style = std::make_unique<starlight::ComputedCSSStyle>(
      *element_manager->platform_computed_css());
  PrepareInitialComputedStyle(*style, parent_style, previous_style);
  return style;
}

void StyleResolver::PrepareInitialComputedStyle(
    starlight::ComputedCSSStyle& style,
    const starlight::ComputedCSSStyle* parent_style,
    const starlight::ComputedCSSStyle* previous_style) {
  if (previous_style != &style) {
    InitializeStyleShell(style, previous_style);
    InheritParentStyle(style, parent_style);
    if (previous_style != nullptr) {
      style.default_overflow_visible_ =
          previous_style->default_overflow_visible_;
      // Modifier parent data survives CSS recomputation without inheritance.
      style.GetLayoutComputedStyle()->SetComposeWeightFill(
          previous_style->GetConstLayoutComputedStyle()
              ->GetComposeWeightFill());
    }
    style.ResetOverflow();
  } else {
    // This path is only used for the first screen. The caller passes in a
    // brand new shell, so we only need to inherit parent style.
    InheritParentStyle(style, parent_style);
  }

  // Sync root font size from live page root for non-page elements.
  // Descendants must resolve rem against the live page root font-size,
  // not against a potentially stale parent snapshot.
  if (!element()->is_page()) {
    style.SetFontSize(style.GetFontSize(), element()->GetCurrentRootFontSize());
  }
}

void StyleResolver::ResolveBaseStyleInPlace(
    starlight::ComputedCSSStyle& style,
    const starlight::ComputedCSSStyle* parent_style,
    const starlight::ComputedCSSStyle* previous_computed_style,
    StyleMap* resolved_style_map, CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_RESOLVE_BASE_STYLE);
  auto* current_element = element();
  PrepareInitialComputedStyle(style, parent_style, previous_computed_style);

  CSSFragment* style_sheet = current_element->GetRelatedCSSFragment();
  CollectMatchedRules(style_sheet);

  StyleMap style_map;
  AnalyzeMatchedResult(style, style_map, current_element->CountInlineStyles(),
                       nullptr, nullptr, variable_dependent_ids);

  ApplyResolvedStyleMap(style, style_map, nullptr, nullptr,
                        variable_dependent_ids);

  if (resolved_style_map != nullptr) {
    *resolved_style_map = std::move(style_map);
  }
}

std::unique_ptr<starlight::ComputedCSSStyle> StyleResolver::ResolveBaseStyle(
    const starlight::ComputedCSSStyle* parent_style,
    const starlight::ComputedCSSStyle* previous_computed_style,
    StyleMap* resolved_style_map, CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_RESOLVE_BASE_STYLE);
  auto* current_element = element();
  auto style =
      CreateInitialComputedStyle(parent_style, previous_computed_style);

  CSSFragment* style_sheet = current_element->GetRelatedCSSFragment();
  CollectMatchedRules(style_sheet);

  StyleMap style_map;
  AnalyzeMatchedResult(*style, style_map, current_element->CountInlineStyles(),
                       nullptr, nullptr, variable_dependent_ids);

  ApplyResolvedStyleMap(*style, style_map, nullptr, nullptr,
                        variable_dependent_ids);

  if (resolved_style_map != nullptr) {
    *resolved_style_map = std::move(style_map);
  }
  return style;
}

std::unique_ptr<starlight::ComputedCSSStyle>
StyleResolver::RebuildFinalStyleFromParent(
    const starlight::ComputedCSSStyle* parent_style,
    const starlight::ComputedCSSStyle* previous_style,
    const CustomPropertiesMap* sampled_custom_property_overrides,
    const StyleMap* sampled_property_overrides, StyleMap* resolved_style_map,
    CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              STYLE_RESOLVER_REBUILD_FINAL_STYLE_FROM_PARENT);
  auto* current_element = element();
  auto style = CreateInitialComputedStyle(parent_style, previous_style);

  CSSFragment* style_sheet = current_element->GetRelatedCSSFragment();
  CollectMatchedRules(style_sheet);

  StyleMap style_map;
  AnalyzeMatchedResult(*style, style_map, current_element->CountInlineStyles(),
                       sampled_custom_property_overrides,
                       sampled_property_overrides, variable_dependent_ids);

  ApplyResolvedStyleMap(*style, style_map, sampled_custom_property_overrides,
                        sampled_property_overrides, variable_dependent_ids);

  if (resolved_style_map != nullptr) {
    *resolved_style_map = std::move(style_map);
  }

  return style;
}

std::unique_ptr<starlight::ComputedCSSStyle>
StyleResolver::BuildFinalStyleFromBaseFastPath(
    const starlight::ComputedCSSStyle& base_style,
    const StyleMap* sampled_property_overrides, StyleMap* resolved_style_map,
    CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              STYLE_RESOLVER_BUILD_FINAL_STYLE_FROM_BASE_FAST_PATH);
  auto style = CreateInitialComputedStyle(nullptr, &base_style);
  style->CopyFrom(base_style);

  if (sampled_property_overrides == nullptr ||
      sampled_property_overrides->empty()) {
    return style;
  }

  if (resolved_style_map != nullptr) {
    resolved_style_map->reserve(resolved_style_map->size() +
                                sampled_property_overrides->size());
  }
  for (const auto& [key, value] : *sampled_property_overrides) {
    if (resolved_style_map != nullptr) {
      resolved_style_map->insert_or_assign(key, value);
    }
    if (value.IsVariable() && variable_dependent_ids != nullptr) {
      variable_dependent_ids->Set(key);
    }
  }

  ApplyHighPriorityProperties(*style, *sampled_property_overrides);
  ApplyStandardProperties(*style, *sampled_property_overrides);
  return style;
}

void StyleResolver::InitializeStyleShell(
    starlight::ComputedCSSStyle& shell_style,
    const starlight::ComputedCSSStyle* previous_style) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_INITIALIZE_STYLE_SHELL);
  auto* element_manager = manager();
  const auto& env_config = element_manager->GetLynxEnvConfig();
  shell_style.SetEnableZIndex(element_manager->GetEnableZIndex());
  shell_style.SetScreenWidth(env_config.ScreenWidth());
  shell_style.SetViewportHeight(env_config.ViewportHeight());
  shell_style.SetViewportWidth(env_config.ViewportWidth());
  shell_style.SetCssAlignLegacyWithW3c(
      element_manager->GetLayoutConfigs().css_align_with_legacy_w3c_);
  shell_style.SetFontScaleOnlyEffectiveOnSp(env_config.FontScaleSpOnly());
  shell_style.SetFontScale(env_config.FontScale());
  shell_style.SetFontSize(env_config.PageDefaultFontSize(),
                          env_config.PageDefaultFontSize());
  shell_style.SetLayoutUnit(env_config.PhysicalPixelsPerLayoutUnit(),
                            env_config.LayoutsUnitPerPx());
  shell_style.SetCSSParserConfigs(element_manager->GetCSSParserConfigs());
}

void StyleResolver::InheritParentStyle(
    starlight::ComputedCSSStyle& computed_style,
    const starlight::ComputedCSSStyle* parent_style) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_INHERIT_PARENT_STYLE);
  if (parent_style) {
    const auto inherited_font_size =
        element()->IsCSSInheritanceEnabled()
            ? parent_style->GetFontSize()
            : manager()->GetLynxEnvConfig().PageDefaultFontSize();
    computed_style.SetFontSize(inherited_font_size,
                               parent_style->GetRootFontSize());
    computed_style.InheritCustomPropertiesFrom(*parent_style);

    if (!element()->IsCSSInheritanceEnabled()) {
      return;
    }

    const auto& configs = manager()->GetDynamicCSSConfigs();
    const auto* inheritable_props =
        configs.custom_inherit_list_.empty()
            ? &DynamicCSSStylesManager::GetInheritableProps()
            : &configs.custom_inherit_list_;
    computed_style.InheritNormalPropertiesFrom(*parent_style,
                                               *inheritable_props);
    computed_style.InheritResolvedValuesFrom(*parent_style, *inheritable_props);
  }
}

void StyleResolver::CollectMatchedRules(CSSFragment* style_sheet) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_COLLECT_MATCHED_RULES);
  auto* current_element = element();
  // Reuse the legacy TLS vectors and keep them alive through the new-pipeline
  // analysis pass. They are cleared after cascading-affecting properties are
  // fully applied.
  matched_style_map.clear();
  matched_important_style_map.clear();
  matched_host_important_style_map.clear();
  matched_important_variables.clear();
  matched_host_important_variables.clear();
  matched_variable_map.clear();

  CollectRulesFromScopes(current_element->data_model(), style_sheet,
                         current_element->GetHostRuleFragment());
}

void StyleResolver::CollectRulesFromScopes(AttributeHolder* node,
                                           CSSFragment* containing,
                                           CSSFragment* host_fragment) {
  // Encapsulation order precedes specificity and layers. Host declarations
  // come first for normal properties, but after even inline !important for
  // important properties. Each scope sorts its own rules independently.
  if (host_fragment) {
    GetCSSStyleNew(
        node, host_fragment,
        {matched_host_important_style_map, matched_host_important_variables});
  }
  matched_host_normal_count_ = host_fragment ? matched_style_map.size() : 0;
  if (containing) {
    if (containing->enable_css_selector()) {
      GetCSSStyleNew(
          node, containing,
          {matched_important_style_map, matched_important_variables});
    } else {
      GetCSSStyleForFiber(element(), containing);
    }
  }
}

void StyleResolver::AnalyzeMatchedResult(
    starlight::ComputedCSSStyle& new_style, StyleMap& result,
    size_t base_reserving_size,
    const CustomPropertiesMap* custom_property_overrides,
    const StyleMap* property_overrides, CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_ANALYZE_MATCHED_RESULT);
  result.clear();
  if (variable_dependent_ids != nullptr) {
    variable_dependent_ids->Reset();
  }

  NewPipelineCollectedStyleInputs inputs;
  CollectStaticStyleInputs(new_style, inputs, base_reserving_size);
  FinalizeCustomProperties(new_style, inputs, custom_property_overrides,
                           property_overrides);
  ResolveCollectedStyleInputs(new_style, inputs, result, property_overrides,
                              variable_dependent_ids);
}

void StyleResolver::CollectStaticStyleInputs(
    starlight::ComputedCSSStyle& new_style,
    NewPipelineCollectedStyleInputs& inputs, size_t base_reserving_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_COLLECT_STATIC_STYLE_INPUTS);
  auto* current_element = element();
  current_element->ProcessFullRawInlineStyle(nullptr);

  if (current_element->has_extreme_parsed_styles_) {
    auto& extreme_styles = *current_element->extreme_parsed_styles_;
    inputs.matched_styles.reserve(extreme_styles.size());
    for (const auto& [key, value] : extreme_styles) {
      InsertStyleWithLogicalPropertyResolved(current_element, new_style, key,
                                             value, inputs.matched_styles);
    }
    if (!current_element->only_selector_extreme_parsed_styles_) {
      CollectHolderCustomProperties(new_style);
      return;
    }
    CollectInlineSpecifiedStyles(new_style, inputs.inline_styles, false);
    CollectInlineSpecifiedStyles(new_style, inputs.inline_important_styles,
                                 true);
    CollectAttributeSpecifiedStyles(new_style, inputs.attribute_styles);
    CollectInlineCustomProperties(new_style);
    CollectHolderCustomProperties(new_style);
    return;
  }

  CollectMatchedSpecifiedStyles(new_style, inputs.matched_styles,
                                base_reserving_size, matched_style_map);
  CollectMatchedSpecifiedStyles(new_style, inputs.matched_important_styles, 0,
                                matched_important_style_map);
  CollectMatchedCustomProperties(new_style);
  CollectInlineSpecifiedStyles(new_style, inputs.inline_styles, false);
  CollectInlineSpecifiedStyles(new_style, inputs.inline_important_styles, true);
  CollectAttributeSpecifiedStyles(new_style, inputs.attribute_styles);
  if (current_element->HasShadowRoot()) {
    const auto host_priority = GetHostAnimationNamePriority();
    current_element->SetAnimationNameFromHostRule(
        !DeclaresAnimationName(inputs.attribute_styles) &&
        (host_priority == HostAnimationNamePriority::kImportant ||
         (host_priority == HostAnimationNamePriority::kNormal &&
          !DeclaresAnimationName(inputs.inline_styles) &&
          !DeclaresAnimationName(inputs.inline_important_styles))));
  }
  if (!matched_host_important_style_map.empty()) {
    CollectMatchedSpecifiedStyles(new_style, inputs.inline_important_styles,
                                  inputs.inline_important_styles.size(),
                                  matched_host_important_style_map);
  }
  CollectInlineCustomProperties(new_style);
  CollectHolderCustomProperties(new_style);
  if (!matched_important_variables.empty() ||
      !matched_host_important_variables.empty()) {
    const auto& configs = manager()->GetCSSParserConfigs();
    ForEachImportantVariable(
        *current_element->data_model(),
        [&](const auto& name, const auto& value, bool overrides_inline) {
          if (overrides_inline) {
            CSSStringParser parser{
                value.c_str(), static_cast<uint32_t>(value.length()), configs};
            new_style.SetCustomProperty(name, parser.ParseVariable());
          }
        });
  }
}

void StyleResolver::FinalizeCustomProperties(
    starlight::ComputedCSSStyle& new_style,
    const NewPipelineCollectedStyleInputs& inputs,
    const CustomPropertiesMap* custom_property_overrides,
    const StyleMap* property_overrides) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_FINALIZE_CUSTOM_PROPERTIES);
  auto* current_element = element();
  auto* element_manager = manager();
  if (custom_property_overrides != nullptr) {
    for (const auto& [key, value] : *custom_property_overrides) {
      new_style.SetCustomProperty(key, value);
    }
  }
  new_style.FinalizeCustomProperties();

  CSSVariableHandler handler;
  if (current_element->IsCSSInlineVariablesEnabled() ||
      new_style.GetCustomProperties() ||
      handler.HasCSSVariableInAnyStyleMap(
          {&inputs.matched_styles, &inputs.inline_styles,
           &inputs.attribute_styles, &inputs.inline_important_styles,
           &inputs.matched_important_styles, property_overrides})) {
    element_manager->SetRequireCSSVariables(true);
  }
}

void StyleResolver::ResolveCollectedStyleInputs(
    const starlight::ComputedCSSStyle& new_style,
    NewPipelineCollectedStyleInputs& inputs, StyleMap& result,
    const StyleMap* property_overrides, CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              STYLE_RESOLVER_RESOLVE_COLLECTED_STYLE_INPUTS);
  result.reserve(
      inputs.matched_styles.size() + inputs.inline_styles.size() +
      inputs.matched_important_styles.size() +
      inputs.inline_important_styles.size() + inputs.attribute_styles.size() +
      (property_overrides != nullptr ? property_overrides->size() : 0));
  ResolveSpecifiedStyleMap(new_style, inputs.matched_styles, result,
                           variable_dependent_ids);
  ResolveSpecifiedStyleMap(new_style, inputs.inline_styles, result,
                           variable_dependent_ids);
  ResolveSpecifiedStyleMap(new_style, inputs.matched_important_styles, result,
                           variable_dependent_ids);
  ResolveSpecifiedStyleMap(new_style, inputs.inline_important_styles, result,
                           variable_dependent_ids);
  ResolveSpecifiedStyleMap(new_style, inputs.attribute_styles, result,
                           variable_dependent_ids);
  if (property_overrides != nullptr) {
    for (const auto& [key, value] : *property_overrides) {
      result.insert_or_assign(key, value);
      if (value.IsVariable() && variable_dependent_ids != nullptr) {
        variable_dependent_ids->Set(key);
      }
    }
  }
}

void StyleResolver::CollectMatchedSpecifiedStyles(
    starlight::ComputedCSSStyle& new_style, StyleMap& result,
    size_t base_reserving_size,
    const MatchedVector<const StyleMap*>& matched_style_maps) {
  auto* current_element = element();

  for (auto matched_style_ptr : matched_style_maps) {
    base_reserving_size += matched_style_ptr->size();
  }
  result.reserve(base_reserving_size);

  for (auto matched_style_ptr : matched_style_maps) {
    for (const auto& [key, value] : *matched_style_ptr) {
      InsertStyleWithLogicalPropertyResolved(current_element, new_style, key,
                                             value, result);
    }
  }
}

void StyleResolver::CollectInlineSpecifiedStyles(
    starlight::ComputedCSSStyle& new_style, StyleMap& result, bool important) {
  auto* current_element = element();
  const auto& raw_inline_styles =
      important ? current_element->GetCurrentRawImportantInlineStyles()
                : current_element->GetCurrentRawInlineStyles();
  if (!raw_inline_styles || raw_inline_styles->empty()) {
    return;
  }

  const auto& configs = manager()->GetCSSParserConfigs();
  const bool css_inline_enabled =
      current_element->IsCSSInlineVariablesEnabled();
  StyleMap inline_parsed_styles;
  inline_parsed_styles.reserve(raw_inline_styles->size());
  for (const auto& [key, value] : *raw_inline_styles) {
    if (css_inline_enabled) {
      base::String style_str = value.String();
      CSSStringParser parser{style_str.c_str(),
                             static_cast<uint32_t>(style_str.length()),
                             configs};
      CSSValue css_value = parser.ParseVariable();
      if (parser.HasMetVarToken()) {
        inline_parsed_styles.insert_or_assign(key, std::move(css_value));
        continue;
      }
    }

    UnitHandler::Process(key, value, inline_parsed_styles, configs);
  }

  for (const auto& [key, value] : inline_parsed_styles) {
    InsertStyleWithLogicalPropertyResolved(current_element, new_style, key,
                                           value, result);
  }
}

void StyleResolver::CollectAttributeSpecifiedStyles(
    starlight::ComputedCSSStyle& new_style, StyleMap& result) {
  auto* current_element = element();
  const auto* committed_attribute_styles =
      current_element->PeekCommittedStylesFromAttributes();
  if (committed_attribute_styles == nullptr) {
    return;
  }

  result.reserve(committed_attribute_styles->size());
  for (const auto& [key, value] : *committed_attribute_styles) {
    InsertStyleWithLogicalPropertyResolved(current_element, new_style, key,
                                           value, result);
  }
}

void StyleResolver::CollectMatchedCustomProperties(
    starlight::ComputedCSSStyle& new_style) {
  auto& tls_matched_variable_map = matched_variable_map;
  if (tls_matched_variable_map.empty()) {
    return;
  }

  const auto& configs = manager()->GetCSSParserConfigs();
  for (auto variable_ptr : tls_matched_variable_map) {
    for (const auto& [key, value] : *variable_ptr) {
      CSSStringParser parser{value.c_str(),
                             static_cast<uint32_t>(value.length()), configs};
      new_style.SetCustomProperty(key, parser.ParseVariable());
    }
  }
}

void StyleResolver::CollectInlineCustomProperties(
    starlight::ComputedCSSStyle& new_style) {
  auto* current_element = element();
  if (!current_element->IsCSSInlineVariablesEnabled()) {
    return;
  }

  const auto& inline_custom_properties =
      current_element->GetCurrentRawInlineCustomProperties();
  if (!inline_custom_properties.has_value() ||
      inline_custom_properties->empty()) {
    return;
  }

  const auto& configs = manager()->GetCSSParserConfigs();
  for (const auto& [key, value] : *inline_custom_properties) {
    CSSStringParser parser{value.c_str(), static_cast<uint32_t>(value.length()),
                           configs};
    new_style.SetCustomProperty(key, parser.ParseVariable());
  }
}

void StyleResolver::CollectHolderCustomProperties(
    starlight::ComputedCSSStyle& new_style) {
  auto* holder = element()->data_model();
  if (holder == nullptr) {
    return;
  }

  // TODO(zhouzhitao): Split holder-side persistent runtime custom
  // properties from selector-matched custom properties. The latter should come
  // from this resolve pass's matched_variable_map; reusing css_variables_map()
  // here can reapply stale selector variables when a rule no longer matches or
  // a declaration is removed.
  auto& matched_custom_properties = holder->css_variables_map();
  auto& inline_custom_properties = holder->GetCSSInlineVariables();
  if (matched_custom_properties.empty() && inline_custom_properties.empty()) {
    return;
  }

  const auto& configs = manager()->GetCSSParserConfigs();
  auto apply_custom_properties = [&new_style,
                                  &configs](const auto& properties) {
    for (const auto& [key, value] : properties) {
      CSSStringParser parser{value.c_str(),
                             static_cast<uint32_t>(value.length()), configs};
      new_style.SetCustomProperty(key, parser.ParseVariable());
    }
  };

  // Holder-backed matched variables include prepared :root declarations and
  // other selector-derived values that must participate in new-pipeline
  // inheritance before inline/runtime overrides are applied.
  apply_custom_properties(matched_custom_properties);
  apply_custom_properties(inline_custom_properties);
}

void StyleResolver::ResolveSpecifiedStyleMap(
    const starlight::ComputedCSSStyle& new_style, StyleMap& source,
    StyleMap& result, CSSIDBitset* variable_dependent_ids) {
  static const CustomPropertiesMap empty_custom_properties;
  const auto* custom_properties = new_style.GetCustomProperties();
  if (custom_properties == nullptr) {
    custom_properties = &empty_custom_properties;
  }
  auto* current_element = element();
  const auto& configs = manager()->GetCSSParserConfigs();
  auto* holder = current_element->data_model();
  CSSVariableHandler handler(true);

  const auto handle_custom_property_func =
      [holder](const base::String& name, const base::String& resolved_value) {
        if (holder != nullptr) {
          holder->AddCSSVariableRelated(name, resolved_value);
        }
      };

  for (auto& [id, value] : source) {
    if (!value.IsVariable()) {
      result.insert_or_assign(id, std::move(value));
      continue;
    }

    StyleMap resolved_variable_values;
    handler.ResolveCSSVariables(id, value, resolved_variable_values,
                                custom_properties, configs,
                                handle_custom_property_func);
    for (auto& [resolved_id, resolved_value] : resolved_variable_values) {
      result.insert_or_assign(resolved_id, std::move(resolved_value));
      if (variable_dependent_ids != nullptr) {
        variable_dependent_ids->Set(resolved_id);
      }
    }
  }
}

void StyleResolver::ApplyCascadingAffectingProperties(
    starlight::ComputedCSSStyle& style, StyleMap& map,
    const CustomPropertiesMap* custom_property_overrides,
    const StyleMap* property_overrides, CSSIDBitset* variable_dependent_ids) {
  auto* current_element = element();
  const bool has_matched_rules = !matched_style_map.empty() ||
                                 !matched_variable_map.empty() ||
                                 !matched_important_style_map.empty() ||
                                 !matched_host_important_style_map.empty();
  const auto& important_inline_styles =
      current_element->GetCurrentRawImportantInlineStyles();
  const bool has_reanalyzable_inputs =
      has_matched_rules || current_element->has_extreme_parsed_styles_ ||
      current_element->CountInlineStyles() > 0 ||
      (important_inline_styles.has_value() &&
       !important_inline_styles->empty());
  auto it = map.find(kPropertyIDDirection);
  if (it != map.end()) {
    auto direction =
        static_cast<starlight::DirectionType>(it->second.GetNumber());
    if (direction != style.GetDirection()) {
      // Keep inherited custom properties and inherited resolved values on
      // `style` because the second pass still needs them to resolve var()
      // references correctly.
      ApplyComputedStyleValue(current_element, style, kPropertyIDDirection,
                              it->second);
      if (has_reanalyzable_inputs) {
        AnalyzeMatchedResult(style, map, current_element->CountInlineStyles(),
                             custom_property_overrides, property_overrides,
                             variable_dependent_ids);
      }
    }
  }

  // Clear matched rule caches only after cascading-affecting properties are
  // fully applied, because direction changes may retrigger
  // AnalyzeMatchedResult.
  if (has_matched_rules) {
    matched_style_map.clear();
    matched_important_style_map.clear();
    matched_host_important_style_map.clear();
    matched_important_variables.clear();
    matched_host_important_variables.clear();
    matched_variable_map.clear();
  }
}

void StyleResolver::ApplyHighPriorityProperties(
    starlight::ComputedCSSStyle& style, const StyleMap& style_map) {
  auto it = style_map.find(kPropertyIDFontSize);
  if (it != style_map.end()) {
    ApplyResolvedFontSize(element(), style, it->second, false);
  }
}

void StyleResolver::ApplyStandardProperties(starlight::ComputedCSSStyle& style,
                                            const StyleMap& style_map) {
  for (const auto& [key, value] : style_map) {
    if (key == kPropertyIDDirection || key == kPropertyIDFontSize) {
      continue;
    }
    ApplyComputedStyleValue(element(), style, key, value);
  }

  NormalizeTextAlignForDirection(element(), style);
}

void StyleResolver::ApplyResolvedStyleMap(
    starlight::ComputedCSSStyle& style, StyleMap& style_map,
    const CustomPropertiesMap* custom_property_overrides,
    const StyleMap* property_overrides, CSSIDBitset* variable_dependent_ids) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, STYLE_RESOLVER_APPLY_RESOLVED_STYLE_MAP);
  auto* current_element = element();
  if (style_map.empty()) {
    ReplayInheritedStyleSideEffects(current_element, style, style_map);
    NormalizeTextAlignForDirection(current_element, style);
    return;
  }
  ApplyCascadingAffectingProperties(style, style_map, custom_property_overrides,
                                    property_overrides, variable_dependent_ids);
  ReplayInheritedStyleSideEffects(current_element, style, style_map);
  ApplyHighPriorityProperties(style, style_map);
  ApplyStandardProperties(style, style_map);
}
}  // namespace tasm
}  // namespace lynx

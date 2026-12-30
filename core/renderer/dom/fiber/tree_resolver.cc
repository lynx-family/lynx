// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fiber/tree_resolver.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/string/string_utils.h"
#include "core/base/thread/once_task.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/component_element.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/none_element.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/tree_resolver.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/events/events.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/services/timing_handler/timing_constants_deprecated.h"

namespace lynx {
namespace tasm {

namespace {

constexpr const char* kElementStyle = "style";
constexpr const char* kElementId = "id";
constexpr std::string_view kBindEventPrefix = "bind";
constexpr std::string_view kCatchEventPrefix = "catch";
constexpr std::string_view kCaptureBindEventPrefix = "capture-bind";
constexpr std::string_view kCaptureCatchEventPrefix = "capture-catch";
constexpr std::string_view kGlobalBindEventPrefix = "global-bind";
constexpr std::string_view kDataAttributePrefix = "data-";
// Element Template dynamic/spread attributes intentionally parse native event
// prefixes that can appear in runtime input. Non-event main-thread:* keys fall
// through to normal attribute handling.
constexpr std::string_view kMainThreadEventPrefix = "main-thread:";
constexpr char kGestureValue[] = "value";
constexpr char kGestureType[] = "type";
constexpr char kGestureId[] = "id";
constexpr char kGestureRelations[] = "relationMap";
constexpr char kHasReactGesture[] = "has-react-gesture";
constexpr char kHasReactRef[] = "has-react-ref";

enum class TemplateAttributeApplyMode {
  kAll,
  kNonEventOnly,
  kEventOnly,
};

bool StartsWith(std::string_view value, std::string_view prefix) {
  return value.size() >= prefix.size() &&
         value.compare(0, prefix.size(), prefix) == 0;
}

bool ParseTemplateEventAttribute(std::string_view key, base::String* type,
                                 base::String* name) {
  if (StartsWith(key, kMainThreadEventPrefix)) {
    key.remove_prefix(kMainThreadEventPrefix.size());
  }

  auto parse_with_prefix = [key, type, name](std::string_view prefix,
                                             const char* event_type) {
    if (!StartsWith(key, prefix) || key.size() <= prefix.size()) {
      return false;
    }
    auto event_name = key.substr(prefix.size());
    *type = base::String(event_type);
    *name = base::String(event_name.data(), event_name.size());
    return true;
  };

  if (parse_with_prefix(kCaptureCatchEventPrefix, kEventCaptureCatch) ||
      parse_with_prefix(kCaptureBindEventPrefix, kEventCaptureBind) ||
      parse_with_prefix(kGlobalBindEventPrefix, kEventGlobalBind) ||
      parse_with_prefix(kCatchEventPrefix, kEventCatchEvent) ||
      parse_with_prefix(kBindEventPrefix, kEventBindEvent)) {
    return true;
  }

  return false;
}

bool ParseTemplateDataAttribute(std::string_view key, base::String* name) {
  if (!StartsWith(key, kDataAttributePrefix) ||
      key.size() <= kDataAttributePrefix.size()) {
    return false;
  }

  auto data_name = key.substr(kDataAttributePrefix.size());
  *name = base::String(data_name.data(), data_name.size());
  return true;
}

void RegisterSlotTarget(base::Vector<fml::RefPtr<Element>>* targets,
                        int32_t slot_index,
                        const fml::RefPtr<Element>& element) {
  if (targets == nullptr || slot_index < 0 || element == nullptr) {
    return;
  }
  auto target_index = static_cast<size_t>(slot_index);
  if (targets->size() <= target_index) {
    targets->resize(target_index + 1);
  }
  auto& target = (*targets)[target_index];
  DCHECK(target == nullptr || target.get() == element.get());
  if (target == nullptr) {
    target = element;
  }
}

void RegisterElementSlotMountPoint(base::Vector<ElementSlotMountPoint>* targets,
                                   int32_t slot_index,
                                   const fml::RefPtr<Element>& parent,
                                   const fml::RefPtr<Element>& ref_node) {
  if (targets == nullptr || slot_index < 0 || parent == nullptr) {
    return;
  }
  auto target_index = static_cast<size_t>(slot_index);
  if (targets->size() <= target_index) {
    targets->resize(target_index + 1);
  }
  auto& target = (*targets)[target_index];
  DCHECK(target.parent_ == nullptr || target.parent_.get() == parent.get());
  DCHECK(target.ref_node_ == nullptr || ref_node == nullptr ||
         target.ref_node_.get() == ref_node.get());
  if (target.parent_ == nullptr) {
    target.parent_ = parent;
    target.ref_node_ = ref_node;
  }
}

// TODO(songshourui.null): Unify this class application path with Render
// Functions when both paths can share the same attribute setter.
void ApplyTemplateClassAttribute(Element* element, const lepus::Value& value) {
  ClassList old_classes = element->ReleaseClasses();
  element->RemoveAllClass();
  if (value.IsString()) {
    ClassList classes;
    base::SplitString(value.String().str(), ' ', true,
                      [&classes](const char* s, size_t length, int index) {
                        classes.emplace_back(s, length);
                        return true;
                      });
    if (!classes.empty()) {
      element->SetClasses(std::move(classes));
    }
  }
  element->OnClassChanged(old_classes, element->classes());
}

// TODO(songshourui.null): Unify this style application path with Render
// Functions when both paths can share the same attribute setter.
void ApplyTemplateStyleAttribute(Element* element, const lepus::Value& value) {
  element->RemoveAllInlineStyles();
  element->RemoveAllImportantInlineStyles();
  if (element->IsCSSInlineVariablesEnabled()) {
    element->data_model()->MoveAndClearCSSInlineVariables(nullptr);
  }
  if (value.IsString()) {
    element->SetRawInlineStyles(base::String(value.String()));
    return;
  }
  if (!value.IsObject()) {
    return;
  }

  tasm::ForEachLepusValue(value, [element](const lepus::Value& key,
                                           const lepus::Value& item_value) {
    auto key_string_view = key.StringView();
    if (CSSProperty::IsCustomProperty(
            key_string_view.data(),
            static_cast<uint32_t>(key_string_view.length()))) {
      if (element->IsCSSInlineVariablesEnabled()) {
        element->data_model()->UpdateCSSInlineVariables(
            key.String(), item_value.IsString()
                              ? item_value.String()
                              : base::String(item_value.ToString()));
      }
      return;
    }
    auto id =
        CSSProperty::GetPropertyID(base::CamelCaseToDashCase(key_string_view));
    if (CSSProperty::IsPropertyValid(id)) {
      element->SetStyle(id, item_value);
    }
  });
}

// TODO(songshourui.null): Unify this dispatch with Render Functions
// SetAttribute once it supports special attributes through the shared setter.
bool ApplySpecialTemplateAttribute(Element* element, const base::String& key,
                                   const lepus::Value& value) {
  if (key == kElementClass) {
    ApplyTemplateClassAttribute(element, value);
    return true;
  }
  if (key == kElementStyle) {
    ApplyTemplateStyleAttribute(element, value);
    return true;
  }
  if (key == kElementId) {
    element->SetIdSelector(value.IsString() ? value.String() : base::String());
    return true;
  }

  if (key == kElementAttrCSSID) {
    element->SetCSSID(value.IsNumber() ? static_cast<int32_t>(value.Number())
                                       : kInvalidCssId);
    return true;
  }
  return false;
}

bool ApplyTemplateEventAttribute(Element* element, const base::String& key,
                                 const lepus::Value& value) {
  base::String event_type;
  base::String event_name;
  if (!ParseTemplateEventAttribute(key.string_view(), &event_type,
                                   &event_name)) {
    return false;
  }

  if (StartsWith(key.string_view(), kMainThreadEventPrefix) &&
      value.IsEmpty()) {
    const auto& events = event_type == kEventGlobalBind
                             ? element->global_bind_event_map()
                             : element->event_map();
    const auto handler = events.find(event_name);
    // Native callables use the ordinary event map and its removal path.
    // Worklets clear only the MTS context, preserving the BTS channel.
    if (handler == events.end() ||
        !handler->second->lepus_function().IsCallable()) {
      BASE_STATIC_STRING_DECL(kCallbackType, "type");
      BASE_STATIC_STRING_DECL(kCallbackValue, "value");
      auto worklet = lepus::Dictionary::Create();
      worklet->SetValue(kCallbackType, kWorklet);
      worklet->SetValue(kCallbackValue);
      element->FiberAddEvent(event_type, event_name,
                             lepus::Value(std::move(worklet)),
                             DEFAULT_ENTRY_NAME);
      return true;
    }
  }
  // Element Template is only used by RL3, whose template event handlers are
  // always registered under the default entry context.
  element->FiberAddEvent(event_type, event_name, value, DEFAULT_ENTRY_NAME);
  return true;
}

struct JSEventBinding {
  base::String type;
  base::String name;
  base::String callback;
};

void SyncJSEventListenersAfterAttach(Element* element) {
  auto* manager = element->element_manager();
  if (manager == nullptr || !manager->EnableEventHandleRefactor()) {
    return;
  }

  std::vector<JSEventBinding> event_bindings;
  auto collect_event_bindings = [&event_bindings](const auto& events) {
    for (const auto& event : events) {
      const auto* handler = event.second.get();
      if (!handler->is_js_event() || handler->is_piper_event()) {
        continue;
      }
      event_bindings.push_back(
          {handler->type(), handler->name(), handler->function()});
    }
  };
  collect_event_bindings(element->data_model()->static_events());
  collect_event_bindings(element->data_model()->global_bind_events());

  for (const auto& event : event_bindings) {
    element->FiberAddEvent(event.type, event.name, lepus::Value(event.callback),
                           DEFAULT_ENTRY_NAME);
  }
}

bool ApplyTemplateDataAttribute(Element* element, const base::String& key,
                                const lepus::Value& value) {
  base::String data_name;
  if (!ParseTemplateDataAttribute(key.string_view(), &data_name)) {
    return false;
  }

  // Element Template receives raw RL3 attribute-array keys at runtime. Match
  // __AddDataset semantics: strip only "data-" and keep kebab-case unchanged.
  element->AddDataset(data_name, value);
  return true;
}

bool RemoveTemplateDataAttribute(Element* element, const base::String& key) {
  base::String data_name;
  if (!ParseTemplateDataAttribute(key.string_view(), &data_name)) {
    return false;
  }

  element->RemoveDataset(data_name);
  return true;
}

void ApplyTemplateAttributeValue(Element* element, const base::String& key,
                                 const lepus::Value& value,
                                 TemplateAttributeApplyMode mode) {
  if (TreeResolver::IsTemplateGestureAttribute(key)) {
    return;
  }
  if (TreeResolver::IsTemplateEventAttribute(key)) {
    if (mode == TemplateAttributeApplyMode::kNonEventOnly) {
      return;
    }
    ApplyTemplateEventAttribute(element, key, value);
    return;
  }
  if (mode == TemplateAttributeApplyMode::kEventOnly) {
    return;
  }
  if (ApplySpecialTemplateAttribute(element, key, value)) {
    return;
  }
  if (ApplyTemplateDataAttribute(element, key, value)) {
    return;
  }
  element->SetAttribute(key, value);
}

bool IsTemplateGestureDescriptor(const lepus::Value& value) {
  if (!value.IsObject()) {
    return false;
  }
  const auto type = value.GetProperty(BASE_STATIC_STRING(kGestureType));
  return type.IsString() && type.String().IsEqual("gesture");
}

lepus::Value GetTemplateGestures(const lepus::Value& value) {
  return IsTemplateGestureDescriptor(value)
             ? value.GetProperty(BASE_STATIC_STRING(kGestureValue))
             : lepus::Value();
}

void ApplyTemplateGestureAttribute(Element* element, const lepus::Value& value,
                                   const lepus::Value& previous_value,
                                   bool gesture_slot_updated) {
  const auto gestures = GetTemplateGestures(value);
  if (gestures.GetLength() != 0) {
    element->SetAttribute(BASE_STATIC_STRING(kHasReactGesture),
                          lepus::Value(true));
  }
  // Keep active recognizers and callback state when an ordinary slot update
  // leaves the gesture slot unchanged.
  if (!gesture_slot_updated) {
    return;
  }
  std::vector<uint32_t> next_ids;
  auto* runtime = element->element_manager()->GetDefaultEntryRuntime();
  for (uint32_t index = 0; index < static_cast<uint32_t>(gestures.GetLength());
       ++index) {
    const auto gesture = gestures.GetProperty(index);
    const auto id = static_cast<uint32_t>(
        gesture.GetProperty(BASE_STATIC_STRING(kGestureId)).Number());
    next_ids.emplace_back(id);
    const auto type = static_cast<GestureType>(
        gesture.GetProperty(BASE_STATIC_STRING(kGestureType)).Number());
    GestureDetectorImpl next(
        id, type, gesture,
        gesture.GetProperty(BASE_STATIC_STRING(kGestureRelations)), runtime);
    const auto& callbacks = next.gesture_callbacks();
    const auto existing = element->gesture_map().find(id);
    if (existing != element->gesture_map().end()) {
      auto& detector = *existing->second;
      const auto& old_callbacks = detector.gesture_callbacks();
      if (detector.gesture_type() == type &&
          detector.gesture_config_in_lepus_value().IsEqual(
              next.gesture_config_in_lepus_value()) &&
          detector.relation_map() == next.relation_map() &&
          old_callbacks.size() == callbacks.size() &&
          std::equal(old_callbacks.begin(), old_callbacks.end(),
                     callbacks.begin(),
                     [](const auto& old_callback, const auto& callback) {
                       return old_callback.name_ == callback.name_;
                     })) {
        // Callback contexts are read from the C++ detector on every event.
        // Updating them does not require resetting active platform recognizers.
        detector.SetGestureCallbacks(std::move(next));
        continue;
      }
    }
    element->SetGestureDetector(id, std::move(next));
  }
  if (IsTemplateGestureDescriptor(previous_value)) {
    const auto previous_gestures =
        previous_value.GetProperty(BASE_STATIC_STRING(kGestureValue));
    if (gestures.GetLength() == 0 && previous_gestures.GetLength() != 0) {
      element->SetAttribute(BASE_STATIC_STRING(kHasReactGesture),
                            lepus::Value());
    }
    for (uint32_t index = 0;
         index < static_cast<uint32_t>(previous_gestures.GetLength());
         ++index) {
      const auto id =
          static_cast<uint32_t>(previous_gestures.GetProperty(index)
                                    .GetProperty(BASE_STATIC_STRING(kGestureId))
                                    .Number());
      if (std::find(next_ids.begin(), next_ids.end(), id) == next_ids.end()) {
        element->RemoveGestureDetector(id);
      }
    }
  }
}

lepus::Value ResolveAttributeSlotValue(const lepus::Value& attribute_slots,
                                       uint32_t slot_index) {
  if (!attribute_slots.IsArrayOrJSArray() ||
      slot_index >= static_cast<uint32_t>(attribute_slots.GetLength())) {
    return lepus::Value();
  }
  return attribute_slots.GetProperty(slot_index);
}

bool IsOrdinaryTemplateAttribute(const base::String& key) {
  return !TreeResolver::IsTemplateEventAttribute(key) &&
         !TreeResolver::IsTemplateGestureAttribute(key);
}

struct ResolvedTemplateAttribute {
  // The value supplied by this declaration. The caller selects the effective
  // declaration before comparing values.
  lepus::Value value;
  // The declaration's position in AttributeArray. Dynamic and spread
  // declarations read from attribute_slots using their slot_index_.
  uint32_t binding_index;
};

using ResolvedSpreadAttributeMap =
    std::unordered_map<base::String, ResolvedTemplateAttribute>;

/*
 * Collect attributes from the spread bindings in one set of attribute_slots.
 * Event and gesture keys are handled separately.
 *   <view data-a="static-a" data-b={b} {...extraA} {...extraB} />
 *   attribute_slots =
 *   [
 *     "dynamic-b",
 *     {"data-a": "spread-a", "data-b": "spread-b", "data-c": null},
 *     {"data-b": "spread-b-2", "data-d": "spread-d"}
 *   ]
 *
 * spread_binding_index_array() contains [2, 3]. Declaration 2 reads extraA
 * from slot 1 and adds data-a, data-b, and data-c. Declaration 3 reads extraB
 * from slot 2, replaces data-b, and adds data-d.
 *
 * Each entry maps a key to {value, spread declaration index}.
 *   data-a -> {"spread-a", 2}
 *   data-b -> {"spread-b-2", 3}
 *   data-c -> {null, 2}
 *   data-d -> {"spread-d", 3}
 *
 * Explicit null values are retained. The caller looks up named declarations,
 * such as static data-a and dynamic data-b, and compares their declaration
 * indices with the spread indices to select the effective values.
 */
ResolvedSpreadAttributeMap ResolveSpreadAttributes(
    const TemplateAttributes& template_attributes,
    const lepus::Value& attribute_slots) {
  ResolvedSpreadAttributeMap resolved_spread_attr_map;
  for (uint32_t spread_binding_index :
       template_attributes.spread_binding_index_array()) {
    const auto& spread_attribute = template_attributes[spread_binding_index];
    const auto spread_value = ResolveAttributeSlotValue(
        attribute_slots, spread_attribute.slot_index_);
    if (!spread_value.IsObject()) {
      continue;
    }
    tasm::ForEachLepusValue(
        spread_value, [&resolved_spread_attr_map, spread_binding_index](
                          const auto& key, const auto& value) {
          const auto name = key.String();
          if (IsOrdinaryTemplateAttribute(name)) {
            resolved_spread_attr_map.insert_or_assign(
                name, ResolvedTemplateAttribute{value, spread_binding_index});
          }
        });
  }
  return resolved_spread_attr_map;
}

struct ResolvedTemplateGesture {
  bool has_binding = false;
  lepus::Value value;
  std::optional<uint32_t> winning_slot_index;
};

/*
 * Resolve the effective main-thread:gesture in declaration order. A dynamic
 * gesture reads its slot directly. A spread participates only when it contains
 * the gesture key. The last matching declaration wins.
 *
 * has_binding records whether a binding was found, including explicit null.
 * value holds the winning binding's original value. winning_slot_index holds
 * its slot_index_ so the caller can detect a change to the winning slot.
 *
 *   <view data-scope="target" main-thread:gesture={gestureA} {...extra} />
 * The dynamic declaration at index 1 reads slot 0. The spread at index 2
 * reads slot 1. A and B are gesture descriptors whose value fields contain
 * arrays of detectors.
 *   A = {type: "gesture", value: [{id: 1, type: 3, ...}]}
 *   B = {type: "gesture", value: [{id: 2, type: 3, ...}]}
 *
 * With previous_attribute_slots = [A, {"main-thread:gesture": B}], the spread
 * overrides A and the result is {has_binding: true, value: B,
 * winning_slot_index: 1}.
 *
 * With attribute_slots = [A, {}], the missing spread key reveals A. The result
 * is {has_binding: true, value: A, winning_slot_index: 0}.
 *
 * An explicit {"main-thread:gesture": null} still overrides A and yields
 * {has_binding: true, value: null, winning_slot_index: 1}.
 */
ResolvedTemplateGesture ResolveEffectiveTemplateGesture(
    const TemplateAttributes& template_attributes,
    const lepus::Value& attribute_slots) {
  ResolvedTemplateGesture resolved;
  for (const auto& attr : template_attributes) {
    if (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC &&
        TreeResolver::IsTemplateGestureAttribute(attr.key_)) {
      resolved.has_binding = true;
      resolved.value =
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_);
      resolved.winning_slot_index = attr.slot_index_;
      continue;
    }
    if (attr.type_ == ATTRIBUTE_BINDING_TYPE_SPREAD) {
      const auto spread_value =
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_);
      const auto& gesture_key = BASE_STATIC_STRING(kMainThreadGesture);
      if (spread_value.Contains(gesture_key)) {
        resolved.has_binding = true;
        resolved.value = spread_value.GetProperty(gesture_key);
        resolved.winning_slot_index = attr.slot_index_;
      }
    }
  }
  return resolved;
}

void ClearPreviousTemplateSpreadAttributes(
    Element* element, const TemplateAttributes& template_attributes,
    const lepus::Value& previous_attribute_slots,
    TemplateAttributeApplyMode mode,
    const std::function<bool(const base::String&)>&
        should_skip_spread_cleanup) {
  if (!previous_attribute_slots.IsArrayOrJSArray()) {
    return;
  }

  for (const auto& attr : template_attributes) {
    if (attr.type_ != ATTRIBUTE_BINDING_TYPE_SPREAD) {
      continue;
    }
    auto previous_value =
        ResolveAttributeSlotValue(previous_attribute_slots, attr.slot_index_);
    if (!previous_value.IsObject()) {
      continue;
    }
    tasm::ForEachLepusValue(
        previous_value, [element, mode, &should_skip_spread_cleanup](
                            const auto& key, const auto&) {
          const auto name = key.String();
          if (should_skip_spread_cleanup(name)) {
            return;
          }
          if (mode != TemplateAttributeApplyMode::kEventOnly &&
              RemoveTemplateDataAttribute(element, name)) {
            return;
          }
          // Current declarations can reapply cleared keys in declaration
          // order. Remove data-* above because AddDataset preserves empty
          // values.
          ApplyTemplateAttributeValue(element, name, lepus::Value(), mode);
        });
  }
}

bool ShouldDiffDirectTemplateAttribute(const base::String& key) {
  // Events, gestures, and the keys below use their regular application paths.
  return IsOrdinaryTemplateAttribute(key) && !key.IsEqual(kElementClass) &&
         !key.IsEqual(kElementStyle) && !key.IsEqual(kElementId) &&
         !key.IsEqual(kElementAttrCSSID) && !key.IsEqual(timing::kTimingFlag);
}

/*
 * When can_direct_diff() is true, process dynamic attributes in declaration
 * order. Static attributes were applied during materialization. For dynamic
 * attributes eligible for comparison, read both slot values at slot_index_
 * and skip the attribute if they match. Pass events and special attributes
 * such as id directly to ApplyTemplateAttributeValue, which honors mode.
 *
 * Consider this update in kAll mode.
 *   <view data-a="static-a" data-b={b} data-c={c} id={id} />
 *   previous_attribute_slots = ["same-b", "old-c", "item"]
 *   attribute_slots          = ["same-b", "new-c", "item"]
 *
 *   Declaration 0 (static) is skipped. data-a retains "static-a".
 *   Declaration 1 (dynamic) compares slot 0 and skips unchanged data-b.
 *   Declaration 2 (dynamic) compares slot 1 and applies "new-c" to data-c.
 *   Declaration 3 (dynamic) reads slot 2 and applies id in declaration order,
 *   even when its value is unchanged.
 */
void DiffAndApplyTemplateAttributesDirectly(
    Element* element, const TemplateAttributes& template_attributes,
    const lepus::Value& previous_attribute_slots,
    const lepus::Value& attribute_slots, TemplateAttributeApplyMode mode) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              TREE_RESOLVER_APPLY_DIRECT_TEMPLATE_ATTRIBUTES);
  for (const auto& attr : template_attributes) {
    if (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC) {
      const auto& value =
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_);
      if (ShouldDiffDirectTemplateAttribute(attr.key_)) {
        const auto previous_value = ResolveAttributeSlotValue(
            previous_attribute_slots, attr.slot_index_);
        if (previous_value == value) {
          continue;
        }
      }
      ApplyTemplateAttributeValue(element, attr.key_, value, mode);
    }
  }
}

bool IsTemplateFlattenConstraintKey(const base::String& key,
                                    const lepus::Value& value,
                                    bool enable_auto_non_flatten,
                                    bool enable_fragment_layer_render) {
  return Element::CheckNonFlattenKey(key, enable_auto_non_flatten) ||
         (!enable_fragment_layer_render &&
          Element::CheckNonFlattenKeyAndValue(key, value)) ||
         Element::CheckClipRadius(key, value) ||
         (key.IsEqual(kHasReactRef) && value.IsBool() && value.Bool());
}

/*
 * <view flatten={true} clip-radius={true} {...extra} />
 * With extra = {"clip-radius": false}, the spread value replaces the earlier
 * true during the merge. Identify relevant attributes by key for merging and
 * ordering. IsTemplateFlattenConstraintKey checks the merged value to decide
 * whether to write flatten=false.
 */
bool MayAffectTemplateFlatten(const base::String& key,
                              bool enable_auto_non_flatten,
                              bool enable_fragment_layer_render) {
  return key.IsEqual(kHasReactRef) ||
         Element::CheckNonFlattenKey(key, enable_auto_non_flatten) ||
         key.IsEqual("clip-radius") ||
         (!enable_fragment_layer_render &&
          (key.IsEqual("exposure-scene") || key.IsEqual("exposure-id")));
}

/*
 * Compute the flatten value to apply for one attribute snapshot.
 * template_attributes preserves declaration order. Static values come from
 * the declarations. Dynamic and spread values come from attribute_slots.
 * Later declarations override earlier values for the same key. Check the
 * merged keys and values against the native rules and configuration.
 * Preserve empty values during the merge so key-only constraints still apply.
 *
 * <view flatten={allow} {...extra} />
 * Here flatten reads slot 0, the spread reads slot 1, and has_gesture is false.
 * [true, {name: "anchor", flatten: true}] still has name, so it yields false.
 * [true, {name: null}] still contains the name key, so the result is false.
 * [true, {"hardware-layer": true}] yields false only with AutoNonFlatten on.
 * [true, {"clip-radius": false}] yields true with CLIP_RADIUS_FLATTEN off.
 * [true, {}] restores the true value from slot 0.
 * [true, {flatten: null}] overrides slot 0 with null and yields an empty value.
 *
 * An active gesture or a direct main-thread:ref declaration yields false.
 * If no constraint applies, return the merged flatten value, or lepus::Value()
 * when it is missing or explicitly empty. The caller compares the previous
 * and current results to decide whether to write flatten.
 */
lepus::Value ResolveTemplateFlatten(
    const TemplateAttributes& template_attributes,
    const lepus::Value& attribute_slots, bool enable_auto_non_flatten,
    bool enable_fragment_layer_render, bool has_gesture = false) {
  // Direct main-thread refs stay in the framework, so their Native slots are
  // empty even when a ref is bound. Keep the declared target non-flattened.
  if (has_gesture || template_attributes.has_main_thread_ref()) {
    return lepus::Value(false);
  }
  const auto& key_flatten = BASE_STATIC_STRING(kFlatten);
  base::LinearFlatMap<base::String, lepus::Value> flatten_related_attrs;
  const auto collect_flatten_related_attr = [&](const base::String& key,
                                                const lepus::Value& value) {
    if (key == key_flatten ||
        MayAffectTemplateFlatten(key, enable_auto_non_flatten,
                                 enable_fragment_layer_render)) {
      flatten_related_attrs.insert_or_assign(key, value);
    }
  };
  for (const auto& attr : template_attributes) {
    if (attr.type_ == ATTRIBUTE_BINDING_TYPE_SPREAD) {
      const auto spread =
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_);
      if (spread.IsObject()) {
        tasm::ForEachLepusValue(
            spread, [&](const auto& key, const auto& spread_value) {
              collect_flatten_related_attr(key.String(), spread_value);
            });
      }
    } else if (attr.type_ == ATTRIBUTE_BINDING_TYPE_STATIC) {
      collect_flatten_related_attr(attr.key_, attr.value_);
    } else if (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC) {
      collect_flatten_related_attr(
          attr.key_,
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_));
    }
  }
  for (const auto& [key, value] : flatten_related_attrs) {
    if (key != key_flatten &&
        IsTemplateFlattenConstraintKey(key, value, enable_auto_non_flatten,
                                       enable_fragment_layer_render)) {
      return lepus::Value(false);
    }
  }
  const auto flatten_it = flatten_related_attrs.find(key_flatten);
  return flatten_it != flatten_related_attrs.end() &&
                 !flatten_it->second.IsEmpty()
             ? flatten_it->second
             : lepus::Value();
}

void ApplyTemplateFlatten(Element* element,
                          const lepus::Value* previous_attribute_slots,
                          const lepus::Value& attribute_slots,
                          TemplateAttributeApplyMode mode,
                          const ResolvedTemplateGesture& previous_gesture,
                          const ResolvedTemplateGesture& current_gesture,
                          bool enable_auto_non_flatten,
                          bool enable_fragment_layer_render) {
  const bool has_gesture =
      GetTemplateGestures(current_gesture.value).GetLength() != 0;
  if (mode == TemplateAttributeApplyMode::kEventOnly && !has_gesture) {
    return;
  }
  const auto& template_attributes = *element->template_attributes();

  // Resolve the previous flatten value.
  lepus::Value previous_flatten;
  if (previous_attribute_slots != nullptr) {
    const bool previous_has_gesture =
        GetTemplateGestures(previous_gesture.value).GetLength() != 0;
    previous_flatten = ResolveTemplateFlatten(
        template_attributes, *previous_attribute_slots, enable_auto_non_flatten,
        enable_fragment_layer_render, previous_has_gesture);
  }

  // Resolve the current flatten value.
  const auto current_flatten = ResolveTemplateFlatten(
      template_attributes, attribute_slots, enable_auto_non_flatten,
      enable_fragment_layer_render, has_gesture);

  if (previous_flatten != current_flatten) {
    // For <view flatten={true} {...{name: "anchor"}} />, queue flatten=false
    // before name so Native consumes flatten first.
    ApplyTemplateAttributeValue(element, BASE_STATIC_STRING(kFlatten),
                                current_flatten,
                                TemplateAttributeApplyMode::kAll);
  }
}

void ApplyTemplateAttributesToElementInternal(
    Element* element, const lepus::Value* previous_attribute_slots,
    const lepus::Value& attribute_slots, TemplateAttributeApplyMode mode,
    std::optional<uint32_t> updated_slot_index = std::nullopt,
    std::optional<TemplateFlattenOptions> flatten_options = std::nullopt) {
  if (element == nullptr || !element->HasTemplateAttributes()) {
    return;
  }

  const auto& template_attributes = element->template_attributes();
  const bool has_previous_attribute_slots = previous_attribute_slots != nullptr;
  DCHECK(!has_previous_attribute_slots ||
         mode != TemplateAttributeApplyMode::kEventOnly);

  ResolvedTemplateGesture current_gesture;
  ResolvedTemplateGesture previous_gesture;
  if (mode != TemplateAttributeApplyMode::kNonEventOnly) {
    current_gesture =
        ResolveEffectiveTemplateGesture(*template_attributes, attribute_slots);
    if (has_previous_attribute_slots) {
      previous_gesture = ResolveEffectiveTemplateGesture(
          *template_attributes, *previous_attribute_slots);
    }
  }

  if (!flatten_options) {
    flatten_options =
        TemplateFlattenOptions::FromElementManager(element->element_manager());
  }
  const bool enable_auto_non_flatten = flatten_options->enable_auto_non_flatten;
  const bool enable_fragment_layer_render =
      flatten_options->enable_fragment_layer_render;
  ApplyTemplateFlatten(element, previous_attribute_slots, attribute_slots, mode,
                       previous_gesture, current_gesture,
                       enable_auto_non_flatten, enable_fragment_layer_render);

  // With one direct declaration per key, each key has a fixed static value or
  // dynamic slot. Compare dynamic values in declaration order.
  if (has_previous_attribute_slots && template_attributes->can_direct_diff()) {
    DiffAndApplyTemplateAttributesDirectly(element, *template_attributes,
                                           *previous_attribute_slots,
                                           attribute_slots, mode);
    return;
  }

  const auto& flatten_key = BASE_STATIC_STRING(kFlatten);
  const auto& named_binding_index_map =
      template_attributes->named_binding_index_map();
  const auto has_named_binding = [&named_binding_index_map,
                                  has_previous_attribute_slots](
                                     const base::String& key) {
    return has_previous_attribute_slots &&
           named_binding_index_map.find(key) != named_binding_index_map.end();
  };

  const auto current_spread_attr_map =
      ResolveSpreadAttributes(*template_attributes, attribute_slots);
  ResolvedSpreadAttributeMap previous_spread_attr_map;
  if (has_previous_attribute_slots) {
    previous_spread_attr_map = ResolveSpreadAttributes(
        *template_attributes, *previous_attribute_slots);
  }

  // The diff below decides whether to remove, write, or skip eligible keys.
  const auto should_diff_key = [&](const base::String& key) {
    return has_previous_attribute_slots && key != flatten_key &&
           ShouldDiffDirectTemplateAttribute(key);
  };

  if (has_previous_attribute_slots) {
    const auto should_skip_spread_cleanup = [&](const base::String& key) {
      return key == flatten_key || should_diff_key(key);
    };
    // Reset old spread keys such as class and id first. The attribute loop
    // reapplies those keys if the current slots still supply them.
    ClearPreviousTemplateSpreadAttributes(element, *template_attributes,
                                          *previous_attribute_slots, mode,
                                          should_skip_spread_cleanup);
  }

  for (const auto& entry : previous_spread_attr_map) {
    const auto& key = entry.first;
    if (!should_diff_key(key) || has_named_binding(key) ||
        current_spread_attr_map.find(key) != current_spread_attr_map.end()) {
      // The cleanup above handles old keys excluded from diffing, except
      // flatten. Keys still supplied by a declaration are resolved below.
      continue;
    }
    /*
     * <view data-a="fixed" {...extra} />
     * previous_attribute_slots =
     *   [{
     *     "data-a": "from-spread",
     *     "data-b": "old-b",
     *     "data-c": "old-c",
     *     "accessibility-hint": "old hint",
     *     id: "old-id",
     *   }]
     * attribute_slots =
     *   [{
     *     "data-b": null,
     *   }]
     * In kAll mode, old spread cleanup has already cleared id. The update
     * below restores data-a to "fixed" and writes an explicit null for data-b.
     * Neither current source supplies data-c or accessibility-hint, so remove
     * the dataset entry and reset the attribute with an empty value.
     */
    if (!RemoveTemplateDataAttribute(element, key)) {
      ApplyTemplateAttributeValue(element, key, lepus::Value(), mode);
    }
  }

  const auto resolve_attribute =
      [&named_binding_index_map, &template_attributes](
          const base::String& key, const lepus::Value& current_attribute_slots,
          const ResolvedSpreadAttributeMap& current_spread_attr_map)
      -> std::optional<ResolvedTemplateAttribute> {
    const auto named_binding_index_it = named_binding_index_map.find(key);
    const auto spread_attr_it = current_spread_attr_map.find(key);
    // A spread wins if it supplies the key and follows the last static or
    // dynamic declaration for that key, or if there is no such declaration.
    if (spread_attr_it != current_spread_attr_map.end() &&
        (named_binding_index_it == named_binding_index_map.end() ||
         spread_attr_it->second.binding_index >
             named_binding_index_it->second)) {
      return spread_attr_it->second;
    }
    // Otherwise, use the last static or dynamic declaration for this key.
    if (named_binding_index_it != named_binding_index_map.end()) {
      // Read from the declaration for static attributes or from the snapshot's
      // slot for dynamic attributes.
      const auto& attr = (*template_attributes)[named_binding_index_it->second];
      if (attr.type_ == ATTRIBUTE_BINDING_TYPE_STATIC) {
        return ResolvedTemplateAttribute{attr.value_,
                                         named_binding_index_it->second};
      } else if (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC) {
        return ResolvedTemplateAttribute{
            ResolveAttributeSlotValue(current_attribute_slots,
                                      attr.slot_index_),
            named_binding_index_it->second};
      }
    }
    // No declaration supplies this key in the current snapshot.
    return std::nullopt;
  };

  const auto apply_attribute = [&](const base::String& key,
                                   const lepus::Value& value,
                                   uint32_t binding_index) {
    // Skip the raw flatten value. ApplyTemplateFlatten handles the effective
    // value.
    if (key == flatten_key) {
      return;
    }

    const bool compare_previous_value = should_diff_key(key);

    // Find the effective declaration before comparing or writing the value.
    std::optional<ResolvedTemplateAttribute> current_attr;
    if (compare_previous_value ||
        MayAffectTemplateFlatten(key, enable_auto_non_flatten,
                                 enable_fragment_layer_render)) {
      // Resolve the declaration that affects flatten on the first render
      // even without previous slots. In <view name="old" {...{name: null}} />,
      // the spread overrides the static name. If both values were queued,
      // Native would consume "old" before resetting name.
      current_attr =
          resolve_attribute(key, attribute_slots, current_spread_attr_map);
    }

    // binding_index identifies the declaration being visited. Skip it if a
    // later declaration overrides it.
    if (current_attr && current_attr->binding_index != binding_index) {
      return;
    }

    // Resolve the previous value in declaration order too. Skip the write
    // when the effective values match.
    if (compare_previous_value && current_attr) {
      const auto previous_attr = resolve_attribute(
          key, *previous_attribute_slots, previous_spread_attr_map);
      if (previous_attr && previous_attr->value == current_attr->value) {
        return;
      }
    }

    ApplyTemplateAttributeValue(element, key, value, mode);
  };

  /*
   * <view data-a="static-a" data-b={b} {...extra} />
   * previous_attribute_slots =
   *   [
   *     "dynamic-b",
   *     {"data-a": "spread-a", "data-b": "spread-b", "data-c": null}
   *   ]
   * attribute_slots =
   *   [
   *     "dynamic-b",
   *     {"data-b": "spread-b", "data-d": null}
   *   ]
   *
   * Declaration 0 restores data-a to "static-a". Declaration 1 reads
   * "dynamic-b" from slot 0, but declaration 2 supplies the effective data-b,
   * so declaration 1 is skipped. The effective data-b still equals "spread-b",
   * so it is left as is. data-d is new and is written as a null dataset entry.
   * The cleanup above removed the old data-c.
   */
  bool has_applied_spread = false;
  for (uint32_t binding_index = 0; binding_index < template_attributes->size();
       ++binding_index) {
    const auto& attr = (*template_attributes)[binding_index];
    if (attr.type_ == ATTRIBUTE_BINDING_TYPE_STATIC) {
      if (has_applied_spread || has_previous_attribute_slots ||
          MayAffectTemplateFlatten(attr.key_, enable_auto_non_flatten,
                                   enable_fragment_layer_render)) {
        // 1. On the first render, let a static declaration after a spread
        //    take precedence, as in <view {...extra} data-a="fixed" />.
        // 2. On update, restore a static value when a spread stops overriding
        //    it. In <view data-a="fixed" {...extra} />, extra changes from
        //    {"data-a": "from-spread"} to {}.
        // 3. On the first render, apply static attributes deferred during
        //    materialization.
        apply_attribute(attr.key_, attr.value_, binding_index);
      }
    } else if (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC) {
      if (TreeResolver::IsTemplateGestureAttribute(attr.key_)) {
        continue;
      }
      apply_attribute(
          attr.key_,
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_),
          binding_index);
    } else if (attr.type_ == ATTRIBUTE_BINDING_TYPE_SPREAD) {
      const auto spread_value =
          ResolveAttributeSlotValue(attribute_slots, attr.slot_index_);
      if (spread_value.IsObject()) {
        tasm::ForEachLepusValue(
            spread_value, [binding_index, &apply_attribute](const auto& key,
                                                            const auto& value) {
              apply_attribute(key.String(), value, binding_index);
            });
      }
      has_applied_spread = true;
    }
  }

  if (current_gesture.has_binding || previous_gesture.has_binding) {
    const bool gesture_slot_updated =
        !updated_slot_index.has_value() ||
        current_gesture.winning_slot_index !=
            previous_gesture.winning_slot_index ||
        (current_gesture.winning_slot_index.has_value() &&
         *current_gesture.winning_slot_index == *updated_slot_index);
    ApplyTemplateGestureAttribute(element, current_gesture.value,
                                  previous_gesture.value, gesture_slot_updated);
  }
}

}  // namespace

TemplateFlattenOptions TemplateFlattenOptions::FromElementManager(
    const ElementManager* element_manager) {
  return {element_manager && element_manager->GetEnableAutoNonFlatten(),
          element_manager && element_manager->IsFragmentLayerRenderModeOn()};
}

bool TreeResolver::IsTemplateEventAttribute(const base::String& key) {
  base::String event_type;
  base::String event_name;
  return ParseTemplateEventAttribute(key.string_view(), &event_type,
                                     &event_name);
}

// Gesture callbacks need the attached element's MTS runtime. Like events,
// direct gesture slots are applied after detached template preparation.
bool TreeResolver::IsTemplateGestureAttribute(const base::String& key) {
  return key.IsEqual(BASE_STATIC_STRING(kMainThreadGesture));
}

void TreeResolver::ApplyTemplateAttributesToElement(
    Element* element, const lepus::Value& attribute_slots) {
  ApplyTemplateAttributesToElementInternal(element, nullptr, attribute_slots,
                                           TemplateAttributeApplyMode::kAll);
}

void TreeResolver::ApplyTemplateAttributesToElement(
    Element* element, const lepus::Value& previous_attribute_slots,
    const lepus::Value& attribute_slots,
    std::optional<uint32_t> updated_slot_index) {
  ApplyTemplateAttributesToElementInternal(
      element, &previous_attribute_slots, attribute_slots,
      TemplateAttributeApplyMode::kAll, updated_slot_index);
}

void TreeResolver::ApplyTemplateNonEventAttributesToElement(
    Element* element, const lepus::Value& attribute_slots,
    TemplateFlattenOptions flatten_options) {
  ApplyTemplateAttributesToElementInternal(
      element, nullptr, attribute_slots,
      TemplateAttributeApplyMode::kNonEventOnly, std::nullopt, flatten_options);
}

void TreeResolver::ApplyTemplateNonEventAttributesToElement(
    Element* element, const lepus::Value& previous_attribute_slots,
    const lepus::Value& attribute_slots,
    TemplateFlattenOptions flatten_options) {
  ApplyTemplateAttributesToElementInternal(
      element, &previous_attribute_slots, attribute_slots,
      TemplateAttributeApplyMode::kNonEventOnly, std::nullopt, flatten_options);
}

void TreeResolver::ApplyTemplateEventAttributesToElement(
    Element* element, const lepus::Value& attribute_slots) {
  ApplyTemplateAttributesToElementInternal(
      element, nullptr, attribute_slots,
      TemplateAttributeApplyMode::kEventOnly);
}

void TreeResolver::ApplyStaticTemplateEventAttributesToElement(
    Element* element) {
  if (element == nullptr || !element->HasTemplateAttributes()) {
    return;
  }

  for (const auto& attr : *element->template_attributes()) {
    if (attr.type_ != ATTRIBUTE_BINDING_TYPE_STATIC) {
      continue;
    }
    ApplyTemplateEventAttribute(element, attr.key_, attr.value_);
  }
}

void TreeResolver::NotifyNodeInserted(Element* insertion_point, Element* node) {
  // If the insertion_point IsDetached, no nedd to call NotifyNodeInserted
  // recursively.
  if (insertion_point->IsDetached()) {
    return;
  }

  node->InsertedInto(insertion_point);

  for (const auto& child : node->children()) {
    NotifyNodeInserted(insertion_point, child.get());
  }
}

void TreeResolver::NotifyNodeRemoved(Element* insertion_point, Element* node) {
  // If the insertion_point IsDetached, no nedd to call NotifyNodeRemoved
  // recursively.
  if (insertion_point->IsDetached()) {
    return;
  }

  node->RemovedFrom(insertion_point);

  for (const auto& child : node->children()) {
    if (child->is_raw_text()) {
      continue;
    }
    NotifyNodeRemoved(insertion_point, child.get());
  }
}

Element* TreeResolver::FindFirstChildOrSiblingAsRefNode(Element* ref) {
  return ref ? ref->FindFirstNonWrapperChildOrSibling() : nullptr;
}

void TreeResolver::AttachChildToTargetParentForWrapper(Element* parent,
                                                       Element* child,
                                                       Element* ref_node) {
  // ref is null, find the first none-wrapper ancestor's next sibling as ref!
  auto* temp_parent = parent;

  if (ref_node && ref_node->is_wrapper()) {
    // this API always return null or non-wrapper ref_node
    ref_node = FindFirstChildOrSiblingAsRefNode(ref_node);
  }
  DCHECK(!ref_node || !ref_node->is_wrapper());

  while (!ref_node && temp_parent && temp_parent->is_wrapper()) {
    ref_node = temp_parent->next_render_sibling();

    if (ref_node && ref_node->EnableLayoutInElementMode()) {
      // If ref_node is virtual in element-mode, try to find the next
      // non-virtual sibling (virtual nodes are not inserted into the layout
      // tree for unknown reasons).
      ref_node = ref_node->FindFirstNonVirtualRenderSibling();
    }

    if (ref_node && ref_node->is_wrapper()) {
      // try to find the wrapper's first non-wrapper child as ref
      ref_node = FindFirstChildOrSiblingAsRefNode(ref_node);
    }

    if (ref_node && !ref_node->is_wrapper()) {
      // break when found any non-wrapper ref_node
      break;
    }

    temp_parent = temp_parent->render_parent();
  }

  Element* real_parent = parent->FindFirstNonWrapperRenderAncestor();

  AttachChildToTargetContainerRecursive(real_parent, child, ref_node);
}

std::pair<Element*, int> TreeResolver::FindParentForChildForWrapper(
    Element* parent, Element* child, Element* ref_node) {
  Element* node = parent;

  if (!ref_node && !parent->is_wrapper()) {
    // ref is null & parent is none-wrapper, layout_index:-1 is to append the
    // end
    return {parent, -1};
  }

  int in_wrapper_index = 0;
  if (!ref_node && parent->is_wrapper()) {
    // append to wrapper, use parent as ref and then add self layout index in
    // parent
    in_wrapper_index = GetLayoutIndexForChildForWrapper(parent, child);
    ref_node = parent;
  }

  int layout_index = GetLayoutIndexForChildForWrapper(node, ref_node);

  if (layout_index == -1) {
    return {nullptr, layout_index};
  }
  while (node->is_wrapper()) {
    auto* p = node->render_parent();
    if (!p) {
      return {nullptr, -1};
    }
    layout_index += static_cast<int>(GetLayoutIndexForChildForWrapper(p, node));
    node = p;
  }
  return {node, layout_index + in_wrapper_index};
}

int TreeResolver::GetLayoutIndexForChildForWrapper(Element* parent,
                                                   Element* child) {
  int index = 0;
  bool found = false;
  for (const auto& it : parent->children()) {
    auto* current = it.get();
    if (child == current) {
      found = true;
      break;
    }
    index +=
        (current->is_wrapper() ? GetLayoutChildrenCountForWrapper(current) : 1);
  }
  if (!found) {
    LOGI("fiber element can not found for wrapper:" + parent->GetTag().str());
    // index:-1 means the child id was not a child of parent id
    return -1;
  }
  return index;
}

size_t TreeResolver::GetLayoutChildrenCountForWrapper(Element* node) {
  size_t ret = 0;
  for (const auto& current : node->children()) {
    auto* current_element = current.get();
    if (current_element->is_wrapper()) {
      ret += GetLayoutChildrenCountForWrapper(current_element);
    } else {
      ret++;
    }
  }
  return ret;
}

void TreeResolver::AttachChildToTargetContainerRecursive(Element* parent,
                                                         Element* child,
                                                         Element* ref) {
  // in the mapped layout node tree, insert the wrapper node in front of its
  // first child real parent:
  // [node0,node1,[wrapper,wrapper-child0,wrapper-child1],node3....]

  DCHECK(!ref || !ref->is_wrapper());
  if (!child->is_wrapper()) {
    parent->InsertLayoutNode(child, ref);
    return;
  }

  // wrapper node should add subtree to parent recursively.
  auto* grand = child->first_render_child();
  while (grand) {
    AttachChildToTargetContainerRecursive(parent, grand, ref);
    grand = grand->next_render_sibling();
  }
}

Element* TreeResolver::FindTheRealParent(Element* node) {
  return node ? node->FindFirstNonWrapperRenderAncestor() : nullptr;
}

// for layout node
void TreeResolver::RemoveChildRecursively(Element* parent, Element* child) {
  if (!child->is_wrapper()) {
    parent->RemoveLayoutNode(child);
  } else {
    auto* grand = child->first_render_child();
    while (grand) {
      RemoveChildRecursively(parent, grand);
      grand = grand->next_render_sibling();
    }
  }
}

void TreeResolver::RemoveFromParentForWrapperChild(Element* parent,
                                                   Element* child) {
  Element* real_parent = FindTheRealParent(parent);
  if (real_parent->is_wrapper()) {
    LOGE(
        "[WrapperElement] parent maybe detached from the view tree, can not "
        "find real parent!");
    return;
  }

  RemoveChildRecursively(real_parent, child);
}

fml::RefPtr<lepus::Dictionary> TreeResolver::GetTemplateParts(
    const fml::RefPtr<Element>& template_element) {
  DCHECK(template_element->IsTemplateElement());
  auto parts_map = lepus::Dictionary::Create();
  for (const auto& c : template_element->children()) {
    GetPartsRecursively(c, parts_map);
  }
  return parts_map;
}

fml::RefPtr<Element> TreeResolver::CloneElements(
    const fml::RefPtr<Element>& root,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager,
    bool clone_resolved_props, CloningDepth cloning_depth) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_CLONE_ELEMENTS);

  fml::RefPtr<Element> res = root->CloneElement(clone_resolved_props);
  res->AttachToElementManager(root->element_manager(), style_manager, false);

  if (cloning_depth == CloningDepth::kSingle) {
    return res;
  }

  // construct children
  for (const auto& c : root->children()) {
    if (cloning_depth == CloningDepth::kTemplateScope &&
        c->IsTemplateElement()) {
      continue;
    }
    res->InsertNode(
        CloneElements(c, style_manager, clone_resolved_props, cloning_depth));
  }

  return res;
}

base::Vector<fml::RefPtr<Element>> TreeResolver::FromTemplateInfo(
    const ElementTemplateInfo& info) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_FROM_TEMPLATE_INFO);
  base::Vector<fml::RefPtr<Element>> res;
  for (const auto& element_info : info.elements_) {
    auto element_node = FromElementInfo(-1, element_info);
    element_node->MarkTemplateElement();
    res.emplace_back(std::move(element_node));
  }
  return res;
}

GeneratedElementsResult TreeResolver::GenerateElementsFromTemplateInfo(
    const ElementTemplateInfo& info, TemplateFlattenOptions flatten_options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_FROM_TEMPLATE_INFO);
  GeneratedElementsResult generated;
  if (info.elements_.empty()) {
    return generated;
  }
  DCHECK_EQ(info.elements_.size(), 1u);
  generated.result_ =
      FromElementInfo(-1, info.elements_.front(), &generated, flatten_options);
  if (generated.result_ != nullptr) {
    generated.result_->MarkTemplateElement();
  }
  return generated;
}

void TreeResolver::InitElementTree(
    fml::RefPtr<Element>& element, int64_t pid, ElementManager* manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager) {
  element->ApplyFunctionRecursive([manager, style_manager](Element* e) {
    e->AttachToElementManager(manager, style_manager, false);
    SyncJSEventListenersAfterAttach(e);
  });
  element->SetParentComponentUniqueIdRecursively(pid);
}

lepus::Value TreeResolver::InitElementTree(
    base::Vector<fml::RefPtr<Element>>&& elements, int64_t pid,
    ElementManager* manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_INIT_ELEMENT_TREE);
  auto ary = lepus::CArray::Create();
  for (auto& element : elements) {
    element->ApplyFunctionRecursive([manager, style_manager](Element* e) {
      e->AttachToElementManager(manager, style_manager, false);
      SyncJSEventListenersAfterAttach(e);
    });
    element->SetParentComponentUniqueIdRecursively(pid);
    ary->emplace_back(element);
  }
  return lepus::Value(ary);
}

fml::RefPtr<Element> TreeResolver::CloneElementRecursively(
    const Element* element, bool clone_resolved_props) {
  fml::RefPtr<Element> res = element->CloneElement(clone_resolved_props);

  // construct children
  for (const auto& c : element->children()) {
    res->InsertNode(CloneElementRecursively(c.get(), clone_resolved_props));
  }

  return res;
}

void TreeResolver::AttachRootToElementManager(
    const fml::RefPtr<Element>& root, ElementManager* element_manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager,
    bool keep_element_id) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_ATTACH_TO_ELEMENT_MANAGER);

  TreeResolver::AttachToElementManagerRecursively(
      *root, element_manager, style_manager, keep_element_id);
  element_manager->FiberAttachToInspectorRecursively(root.get());
}

void TreeResolver::AttachToElementManagerRecursively(
    Element& element, ElementManager* manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager,
    bool keep_element_id) {
  element.AttachToElementManager(manager, style_manager, keep_element_id);

  for (auto& child : element.children()) {
    AttachToElementManagerRecursively(*child, manager, style_manager,
                                      keep_element_id);
  }
}

void TreeResolver::GetPartsRecursively(
    const fml::RefPtr<Element>& root,
    fml::RefPtr<lepus::Dictionary>& parts_map) {
  if (root->IsPartElement()) {
    parts_map->SetValue(root->GetPartID(), root);
  }
  if (root->IsTemplateElement()) {
    return;
  }
  for (const auto& c : root->children()) {
    GetPartsRecursively(c, parts_map);
  }
}

fml::RefPtr<Element> TreeResolver::FromElementInfo(
    int64_t parent_component_id, const ElementInfo& info,
    GeneratedElementsResult* generated,
    TemplateFlattenOptions flatten_options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_FROM_ELEMENT_INFO);
  fml::RefPtr<Element> res =
      ElementManager::StaticCreateFiberElement(info.tag_enum_, info.tag_);
  if (info.attributes_ != nullptr) {
    // Keep a shared read-only copy of the template attribute descriptors on
    // the runtime element so later flush steps can rebuild all template attrs.
    res->SetTemplateAttributes(info.attributes_);
  }

  if (generated != nullptr && info.tag_enum_ == ELEMENT_SLOT) {
    return nullptr;
  }

  if (res->is_component()) {
    auto* component = static_cast<ComponentElement*>(res.get());
    component->set_component_id(info.component_id_);
    component->set_component_name(info.component_name_);
    component->set_component_path(info.component_path_);
    component->SetCSSID(info.css_id_);
  }
  if (res->is_page()) {
    auto* page = static_cast<PageElement*>(res.get());
    page->set_component_id(info.component_id_);
    page->SetCSSID(info.css_id_);
  }

  if (info.tag_enum_ != ELEMENT_PAGE && parent_component_id > 0) {
    res->SetParentComponentUniqueIdForFiber(parent_component_id);
  }

  // set id selector
  if (!info.id_selector_.empty()) {
    res->SetIdSelector(info.id_selector_);
  }

  // set class selector
  for (const auto& class_name : info.class_selector_) {
    res->SetClass(class_name);
  }

  // set inline style
  for (const auto& pair : info.inline_styles_) {
    res->SetStyle(static_cast<CSSPropertyID>(pair.first),
                  lepus::Value(pair.second));
  }

  // set js event
  for (const auto& event : info.events_) {
    res->SetJSEventHandler(event.name_, event.type_, event.value_);
  }

  // set parsed style
  if (info.has_parser_style_) {
    res->SetParsedStyles(*info.parsed_styles_, info.config_);
  }

  // set attributes
  for (const auto& pair : info.attrs_) {
    res->SetAttribute(pair.first, pair.second);
  }

  if (info.attributes_ != nullptr) {
    const bool enable_auto_non_flatten =
        flatten_options.enable_auto_non_flatten;
    const bool enable_fragment_layer_render =
        flatten_options.enable_fragment_layer_render;
    const bool has_attribute_slots = info.attributes_->has_attribute_slots();
    if (generated != nullptr && !has_attribute_slots) {
      // <view name="anchor" /> has no attribute slots. Apply flatten before
      // queuing name.
      const auto flatten = ResolveTemplateFlatten(
          *info.attributes_, lepus::Value(), enable_auto_non_flatten,
          enable_fragment_layer_render);
      if (!flatten.IsEmpty()) {
        ApplyTemplateAttributeValue(res.get(), BASE_STATIC_STRING(kFlatten),
                                    flatten, TemplateAttributeApplyMode::kAll);
      }
    }
    bool has_static_template_event = false;
    for (const auto& attr : *info.attributes_) {
      if (attr.type_ == ATTRIBUTE_BINDING_TYPE_STATIC) {
        // 1. <view flatten="false" /> has no attribute slots. The resolved
        //    flatten was applied above. Skip the original declaration.
        // 2. <view flatten={true} name="old" {...extra} /> has attribute slots.
        //    Defer static flatten and name during materialization. On the
        //    first slot application, resolve and apply flatten from the full
        //    attribute set, then apply the effective name.
        if (generated != nullptr &&
            (attr.key_.IsEqual(kFlatten) ||
             (has_attribute_slots &&
              MayAffectTemplateFlatten(attr.key_, enable_auto_non_flatten,
                                       enable_fragment_layer_render)))) {
          continue;
        }
        if (generated != nullptr &&
            TreeResolver::IsTemplateEventAttribute(attr.key_)) {
          has_static_template_event = true;
        }
        ApplyTemplateAttributeValue(res.get(), attr.key_, attr.value_,
                                    TemplateAttributeApplyMode::kAll);
        continue;
      }
      if (generated != nullptr &&
          (attr.type_ == ATTRIBUTE_BINDING_TYPE_DYNAMIC ||
           attr.type_ == ATTRIBUTE_BINDING_TYPE_SPREAD)) {
        // Record the element for each slot so initial application and later
        // slot updates can find it.
        RegisterSlotTarget(&generated->attribute_slot_targets_,
                           static_cast<int32_t>(attr.slot_index_), res);
        if (attr.type_ == ATTRIBUTE_BINDING_TYPE_SPREAD ||
            TreeResolver::IsTemplateEventAttribute(attr.key_) ||
            TreeResolver::IsTemplateGestureAttribute(attr.key_)) {
          RegisterSlotTarget(&generated->event_attribute_slot_targets_,
                             static_cast<int32_t>(attr.slot_index_), res);
        }
      }
    }
    if (has_static_template_event) {
      generated->static_event_targets_.emplace_back(res);
    }
  }

  // set dataset
  if (!info.data_set_.IsEmpty()) {
    res->SetDataset(info.data_set_);
  }

  // construct children
  if (info.tag_enum_ == ELEMENT_COMPONENT || info.tag_enum_ == ELEMENT_PAGE) {
    parent_component_id = res->impl_id();
  }

  auto it = info.children_.begin();
  while (it != info.children_.end()) {
    base::Vector<int32_t> pending_slot_indices;
    while (it != info.children_.end() && it->tag_enum_ == ELEMENT_SLOT) {
      pending_slot_indices.push_back(it->slot_index_);
      ++it;
    }

    fml::RefPtr<Element> materialized_child = nullptr;
    if (it != info.children_.end()) {
      materialized_child =
          FromElementInfo(parent_component_id, *it, generated, flatten_options);
      ++it;
    }

    if (generated != nullptr) {
      for (auto slot_index : pending_slot_indices) {
        RegisterElementSlotMountPoint(&generated->element_slot_targets_,
                                      slot_index, res, materialized_child);
      }
    }

    if (materialized_child != nullptr) {
      res->InsertNode(materialized_child);
    }
  }

  if (info.css_id_ != kInvalidCssId) {
    res->SetCSSID(info.css_id_);
  }

  // consume builtin attributes
  if (!info.builtin_attrs_.empty()) {
    for (const auto& [key, value] : info.builtin_attrs_) {
      res->SetBuiltinAttribute(key, value);
    }
  }

  if (info.config_.IsTable()) {
    if (info.config_.GetProperty(BASE_STATIC_STRING(kIsAsyncFlushRoot))
            .IsTrue()) {
      res->MarkAsyncFlushRoot(true);
    }
    res->SetConfig(lepus::Value::ShallowCopy(info.config_));
  }

  return res;
}

// TODO(ZHOUZHITA0): Merge with greedy threaded element resolution later
void TreeResolver::TraverseDom(Element* root, uint32_t work_unit_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_TRAVERSE_DOM);
  if (!root->flush_required()) {
    return;
  }
  std::list<Element*> discovered;
  discovered.emplace_back(root);
  root->ApplyFunctionRecursive([](Element* element) {
    if (element->ShouldResolveStyle()) {
      element->PrepareSelfForThreadedElementResolution();
    }
  });
  std::list<ParallelFlushReturn> engine_thread_tasks =
      TreeResolver::StyleTrees(discovered, work_unit_size);
  for (auto& reduce_task : engine_thread_tasks) {
    reduce_task();
  }
}

std::list<ParallelFlushReturn> TreeResolver::StyleTrees(
    std::list<Element*>& discovered, uint32_t work_unit_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_STYLE_TREES);
  auto element_manager = discovered.front()->element_manager();
  auto optional_engine_thread_id = element_manager->GetCurrentEngineThreadId();
  auto is_engine_thread =
      optional_engine_thread_id.has_value() &&
      *optional_engine_thread_id == std::this_thread::get_id();
  auto local_queue_size =
      is_engine_thread ? kLocalQueueSizeInMainThread : kLocalQueueSizeInWorker;
  uint32_t node_remaining_at_current_depth =
      static_cast<uint32_t>(discovered.size());
  std::list<ParallelFlushReturn> resolve_returns;
  while (!discovered.empty()) {
    auto* target = discovered.front();
    discovered.pop_front();

    // FIXME(zhouzhitao): Level order traversing is not compatible with async
    // resolving api right now.
    if (target->ShouldResolveStyle()) {
      target->UpdateResolveStatus(Element::AsyncResolveStatus::kResolving);
      target->MarkParallelFlushFlag(Element::kFlagLevelOrderParallel);
      resolve_returns.emplace_back(target->PrepareForCreateOrUpdate());
      // Pending invokes run on the Engine thread after the create/update ops.
      DCHECK((target->dirty() &
              ~(Element::kDirtyTreeMask | Element::kDirtyReAttachContainer |
                Element::kDirtyInvoke)) == 0);
    }

    target->InvalidateChildrenIfNeeded();
    for (auto& child : target->children()) {
      auto* element_child = child.get();
      if (target->NeedPropagateInheritedDirtyFlag(true)) {
        element_child->MarkDirtyLite(Element::kDirtyPropagateInherited);
      }
      if (element_child->flush_required()) {
        discovered.emplace_back(element_child);
      }
    }

    node_remaining_at_current_depth--;
    uint32_t discovered_children = static_cast<uint32_t>(discovered.size()) -
                                   node_remaining_at_current_depth;
    if (discovered_children >= work_unit_size &&
        discovered.size() >= local_queue_size + work_unit_size) {
      // could use shared_ptr to avoid copy
      uint32_t kept_work = node_remaining_at_current_depth > local_queue_size
                               ? node_remaining_at_current_depth
                               : local_queue_size;
      std::list<Element*> distribute_work_list;
      auto split_point = discovered.begin();
      std::advance(split_point, kept_work);

      distribute_work_list.splice(distribute_work_list.end(), discovered,
                                  split_point, discovered.end());
      TreeResolver::DistributeStyleTreesTask(std::move(distribute_work_list),
                                             work_unit_size);
    }

    if (node_remaining_at_current_depth == 0) {
      node_remaining_at_current_depth =
          static_cast<uint32_t>(discovered.size());
    }
  }
  return resolve_returns;
}

void TreeResolver::DistributeStyleTreesTask(std::list<Element*> discovered,
                                            uint32_t work_unit_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TREE_RESOLVER_DISTRIBUTE_STYLE_TREES_TASK);
  auto element_manager = discovered.front()->element_manager();
  while (!discovered.empty()) {
    size_t transfer_count =
        std::min(static_cast<size_t>(work_unit_size), discovered.size());
    auto end_iter = discovered.begin();
    std::advance(end_iter, transfer_count);

    std::list<Element*> work_slice;
    work_slice.splice(work_slice.end(), discovered, discovered.begin(),
                      end_iter);

    element_manager->IncrementLevelOrderResolveTaskCounter();
    TreeResolver::DistributeOneChunkStyleTreesTask(std::move(work_slice),
                                                   work_unit_size);
  }
}

void TreeResolver::DistributeOneChunkStyleTreesTask(
    std::list<Element*> discovered, uint32_t work_unit_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              TREE_RESOLVER_DISTRIBUTE_ONE_CHUNK_STYLE_TREES_TASK);
  auto element_manager = discovered.front()->element_manager();
  std::promise<std::list<ParallelFlushReturn>> promise;
  std::future<std::list<ParallelFlushReturn>> future = promise.get_future();

  auto task_info_ptr =
      fml::MakeRefCounted<base::OnceTask<std::list<ParallelFlushReturn>>>(
          [promise = std::move(promise), discovered = std::move(discovered),
           work_unit_size]() mutable {
            auto element_manager = discovered.front()->element_manager();
            auto style_trees_result =
                TreeResolver::StyleTrees(discovered, work_unit_size);
            element_manager->DecrementLevelOrderResolveTaskCounter();
            promise.set_value(std::move(style_trees_result));
          },
          std::move(future));

  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [task_info_ptr]() { task_info_ptr->Run(); },
      base::ConcurrentTaskType::HIGH_PRIORITY);
  element_manager->EnqueueLevelOrderTask(std::move(task_info_ptr));
}

}  // namespace tasm
}  // namespace lynx

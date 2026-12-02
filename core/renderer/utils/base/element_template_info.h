// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RENDERER_UTILS_BASE_ELEMENT_TEMPLATE_INFO_H_
#define CORE_RENDERER_UTILS_BASE_ELEMENT_TEMPLATE_INFO_H_

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/include/value/base_value.h"
#include "base/include/vector.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/dom/element_property.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/template_bundle/template_codec/template_binary.h"

namespace lynx {
namespace tasm {

// Event Info
struct ElementEventInfo {
  // event type
  base::String type_;
  // event name
  base::String name_;
  // event value
  base::String value_;
};

struct Attribute {
  // attribute type
  AttributeBindingType type_;
  // key
  base::String key_;
  // value
  lepus::Value value_;
  // Index into attribute_slots for dynamic and spread bindings.
  // Static bindings read value_ directly.
  uint32_t slot_index_;
};

class TemplateAttributes {
 public:
  using AttributeArray = base::InlineVector<Attribute, 6>;

  explicit TemplateAttributes(AttributeArray&& attribute_array)
      : attribute_array_(std::move(attribute_array)),
        can_direct_diff_(ComputeSupportsDirectDiff()) {}

  explicit TemplateAttributes(std::initializer_list<Attribute> attribute_array)
      : TemplateAttributes(AttributeArray(attribute_array)) {}

  AttributeArray::const_iterator begin() const {
    return attribute_array_.begin();
  }

  AttributeArray::const_iterator end() const { return attribute_array_.end(); }

  size_t size() const { return attribute_array_.size(); }

  const Attribute& operator[](size_t index) const {
    return attribute_array_[index];
  }

  bool can_direct_diff() const { return can_direct_diff_; }

 private:
  bool ComputeSupportsDirectDiff() const {
    // Compute eligibility once when the template descriptor is decoded or
    // created. All elements using the descriptor share the result.
    std::unordered_set<base::String> keys;
    for (const auto& attribute : attribute_array_) {
      // Spread keys are known only at runtime. Flatten and gestures need the
      // existing application order to replay attributes that depend on the
      // flatten state.
      if ((attribute.type_ != ATTRIBUTE_BINDING_TYPE_STATIC &&
           attribute.type_ != ATTRIBUTE_BINDING_TYPE_DYNAMIC) ||
          attribute.key_.IsEqual(BASE_STATIC_STRING(kFlatten)) ||
          attribute.key_.IsEqual(BASE_STATIC_STRING(kMainThreadGesture))) {
        return false;
      }
      // Duplicate keys require resolving overrides in declaration order.
      // Distinct keys can still share a slot. A single declaration needs no
      // set insertion.
      if (attribute_array_.size() > 1 && !keys.insert(attribute.key_).second) {
        return false;
      }
    }
    return true;
  }

 private:
  AttributeArray attribute_array_;
  bool can_direct_diff_{false};
};

using SharedTemplateAttributes = std::shared_ptr<const TemplateAttributes>;

// Element Info
struct ElementInfo {
  // Make ElementInfo move only
  ElementInfo() = default;
  ElementInfo(const ElementInfo&) = delete;
  ElementInfo& operator=(const ElementInfo&) = delete;
  ElementInfo(ElementInfo&&) = default;
  ElementInfo& operator=(ElementInfo&&) = default;

  bool is_component_{false};

  // If the element is built-in type, the tag_enum_ will not be
  // ElementBuiltInTagEnum::ELEMENT_OTHER.
  ElementBuiltInTagEnum tag_enum_{ElementBuiltInTagEnum::ELEMENT_OTHER};

  // Element's tag selector
  base::String tag_;
  // Element's id selector
  base::String id_selector_;
  // Element's class selector
  std::vector<base::String> class_selector_;
  // Element's inline style
  std::unordered_map<CSSPropertyID, base::String> inline_styles_;
  // Element's builtin attribute
  std::unordered_map<ElementBuiltInAttributeEnum, lepus::Value> builtin_attrs_;
  // Element's attribute
  std::unordered_map<base::String, lepus::Value> attrs_;
  // Element's dataset
  lepus::Value data_set_{};
  // Element's events
  std::vector<ElementEventInfo> events_;

  // Flag used to mark whether there is a parsed style
  bool has_parser_style_{false};
  base::String parser_style_key_;
  std::shared_ptr<ParsedStyles> parsed_styles_{};

  // Element's children info
  std::vector<ElementInfo> children_;

  // config
  lepus::Value config_{};

  // component name
  base::String component_name_;
  // component path
  base::String component_path_;
  // component id
  base::String component_id_;
  // css id
  int32_t css_id_{kInvalidCssId};

  SharedTemplateAttributes attributes_;
  bool has_dynamic_template_attributes_{false};

  base::InlineVector<int32_t, 6> index_;

  int32_t slot_index_{-1};
};

struct ElementTemplateInfo {
  // Make ElementTemplateInfo move only
  ElementTemplateInfo() = default;
  ElementTemplateInfo(const ElementTemplateInfo&) = delete;
  ElementTemplateInfo& operator=(const ElementTemplateInfo&) = delete;
  ElementTemplateInfo(ElementTemplateInfo&&) = default;
  ElementTemplateInfo& operator=(ElementTemplateInfo&&) = default;

  bool exist_{false};
  std::string key_;
  std::vector<ElementInfo> elements_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UTILS_BASE_ELEMENT_TEMPLATE_INFO_H_

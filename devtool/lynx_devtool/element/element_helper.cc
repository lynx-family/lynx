// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/element/element_helper.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>

#include "base/include/log/logging.h"
#include "base/include/string/string_utils.h"
#include "core/inspector/style_sheet.h"
#include "core/public/pipeline_option.h"
#include "core/renderer/css/css_fragment.h"
#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/ng/media_query/media_query_evaluator.h"
#include "core/renderer/css/ng/style/cascade_layer_map.h"
#include "core/renderer/css/ng/supports/supports_evaluator.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/style_resolver.h"
#include "devtool/lynx_devtool/agent/inspector_util.h"
#include "devtool/lynx_devtool/element/helper_util.h"
#include "devtool/lynx_devtool/element/inspector_css_helper.h"

namespace lynx {
namespace devtool {

const char* kLynxLocalUrl = "file:///Lynx.html";
const char* kLynxSecurityOrigin = "file://core";
const char* kLynxMimeType = "text/html";
const char* kPaddingCurlyBrackets = " {";

bool IsAnimationNameLegal(lynx::tasm::Element* ptr, std::string name) {
  Element* style = ElementInspector::StyleRoot(ptr);
  CHECK_NULL_AND_LOG_RETURN_VALUE(style, "style is null", false);
  const auto& animations = ElementInspector::GetAnimationMap(style);
  return animations.find(name) != animations.end();
}

bool IsAnimationValueLegal(lynx::tasm::Element* ptr,
                           std::string animation_value) {
  static constexpr const char* kKeys[] = {"animation-name",
                                          "animation-duration",
                                          "animation-timing-function",
                                          "animation-delay",
                                          "animation-iteration-count",
                                          "animation-direction",
                                          "animation-fill-mode",
                                          "animation-play-state"};
  const auto parts = base::SplitToStringViews(animation_value);
  if (parts.empty() || parts.size() > std::size(kKeys) ||
      !IsAnimationNameLegal(ptr, std::string(parts.front()))) {
    return false;
  }
  for (size_t i = 1; i < parts.size(); ++i) {
    if (!InspectorCSSHelper::IsAnimationLegal(kKeys[i],
                                              std::string(parts[i]))) {
      return false;
    }
  }
  return true;
}

Element* ElementHelper::GetPreviousNode(Element* ptr) {
  CHECK_NULL_AND_LOG_RETURN_VALUE(ptr, "ptr is null", nullptr);
  Element* parent = ptr->parent();
  CHECK_NULL_AND_LOG_RETURN_VALUE(parent, "parent is null", nullptr);

  auto children = parent->GetChildren();
  for (auto iter = children.begin(); iter != children.end(); ++iter) {
    if ((*iter) == ptr) {
      if (iter != children.begin()) {
        return (*(--iter));
      }
      break;
    }
  }
  return nullptr;
}

namespace {

constexpr char kClassSeparators[] = " \t\n\r\f";

Json::Value StyleSheetHeader(int owner, bool is_inline, int end_line,
                             int length) {
  Json::Value header(Json::objectValue);
  header["styleSheetId"] = std::to_string(owner);
  header["ownerNode"] = owner;
  header["sourceURL"] = is_inline ? kLynxLocalUrl : "";
  header["origin"] = is_inline ? "regular" : "inspector";
  header["isInline"] = is_inline;
  if (is_inline) header["isMutable"] = true;
  header["title"] = "";
  header["disabled"] = false;
  header["startLine"] = 0;
  header["startColumn"] = 0;
  header["endLine"] = end_line;
  header["endColumn"] = 0;
  header["length"] = length;
  return header;
}

Json::Value InvalidRuleText() {
  Json::Value result(Json::objectValue);
  result["error"] = "Invalid CSS rule text";
  return result;
}

Range SelectorSourceRange(std::string_view text, int line, int column) {
  Range result{line, line, column, column};
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\r' || c == '\n') {
      if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
      ++result.end_line_;
      result.end_column_ = 0;
    } else if (base::IsUtf8Start(c)) {
      // DevTools columns count UTF-16 code units in the source text.
      result.end_column_ += base::InlineUTF8SequenceLength(c) == 4 ? 2 : 1;
    }
  }
  return result;
}

Json::Value BuildLayerData(const css::CascadeLayer* layer,
                           unsigned int& layer_count) {
  Json::Value data(Json::ValueType::objectValue);
  data["name"] = layer->GetName();
  data["order"] = layer->GetOrder();
  ++layer_count;

  const auto& sub_layers = layer->GetDirectSubLayers();
  if (!sub_layers.empty()) {
    Json::Value children(Json::ValueType::arrayValue);
    for (const auto& child : sub_layers) {
      children.append(BuildLayerData(child.get(), layer_count));
    }
    data["subLayers"] = std::move(children);
  }
  return data;
}

bool HasCSSVariableTokenForDevtool(
    std::string_view value, const lynx::tasm::CSSParserConfigs& configs) {
  lynx::tasm::CSSStringParser parser{
      value.data(), static_cast<uint32_t>(value.length()), configs};
  parser.ParseVariable();
  return parser.HasMetVarToken();
}

bool IsCustomCSSProperty(const CSSPropertyDetail& property) {
  return tasm::CSSProperty::IsCustomProperty(property.name_.data(),
                                             property.name_.size());
}

bool ShouldApplyCSSProperty(const CSSPropertyDetail& property, bool custom,
                            const tasm::CSSParserConfigs& configs) {
  return !property.disabled_ &&
         (property.parsed_ok_ || property.important_ || custom ||
          HasCSSVariableTokenForDevtool(property.value_, configs));
}

std::string ClassAttributeText(const std::vector<std::string>& classes) {
  std::string text;
  for (size_t i = 0; i < classes.size(); ++i) {
    if (i != 0) text += ' ';
    const auto& name = classes[i];
    text.append(name, !name.empty() && name.front() == '.' ? 1 : 0);
  }
  return text;
}

void AppendOrderedAttributes(
    Json::Value& attributes, const std::vector<std::string>& names,
    const std::unordered_map<std::string, std::string>& values) {
  for (const auto& name : names) {
    auto it = values.find(name);
    if (it != values.end()) {
      attributes.append(name);
      attributes.append(it->second);
    }
  }
}

void AppendElementContent(std::string& output, Element* element, int depth) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  const auto* inspector = element->inspector_attribute();
  CHECK_NULL_AND_LOG_RETURN(inspector, "inspector_attribute is null");
  const std::string indent(std::max(depth, 0), '\t');
  output.append(indent).append("<").append(inspector->local_name_);
  auto append_attribute = [&](std::string_view name, const std::string& value) {
    output += ' ';
    output.append(name).append("=\"");
    for (const char c : value) {
      switch (c) {
        case '&':
          output += "&amp;";
          break;
        case '"':
          output += "&quot;";
          break;
        case '<':
          output += "&lt;";
          break;
        case '>':
          output += "&gt;";
          break;
        default:
          output += c;
      }
    }
    output += '"';
  };
  if (!inspector->class_order_.empty()) {
    append_attribute("class", ClassAttributeText(inspector->class_order_));
  }
  if (!inspector->selector_id_.empty()) {
    append_attribute("id", inspector->selector_id_);
  }
  if (!inspector->inline_style_sheet_.property_order_.empty()) {
    append_attribute("style", inspector->inline_style_sheet_.css_text_);
  }
  for (const auto& name : inspector->attr_order_) {
    auto it = inspector->attr_map_.find(name);
    if (it != inspector->attr_map_.end()) append_attribute(name, it->second);
  }
  output += ">\n";
  for (Element* child : element->GetChildren()) {
    AppendElementContent(output, child, depth + 1);
  }
  output.append(indent)
      .append("</")
      .append(inspector->local_name_)
      .append(">\n");
}

void SetDocumentChildren(Json::Value& res, Element* ptr, int depth) {
  res["childNodeCount"] = static_cast<int>(ptr->GetChildren().size());
  if (depth == 0) {
    return;
  }

  int next_depth = depth == -1 ? -1 : depth - 1;
  res["children"] = Json::Value(Json::ValueType::arrayValue);
  for (Element* child : ptr->GetChildren()) {
    res["children"].append(
        ElementHelper::GetDocumentBodyFromNode(child, next_depth));
  }
}

bool IsNewStylingPipelineEnabled(Element* element) {
  return element != nullptr && element->element_manager() != nullptr &&
         element->element_manager()->EnableNewStylingPipeline();
}

void FlushFiberStyleMutation(Element* element) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  if (element->parent() != nullptr) {
    element->FlushActionsAsRoot();
    return;
  }
  if (element->element_manager() == nullptr ||
      element->element_manager()->root() != element) {
    return;
  }

  auto options = std::make_shared<lynx::tasm::PipelineOptions>();
  element->element_manager()->OnPatchFinish(options, element);
}

Element* GetFlushRootForStyleMutation(Element* element,
                                      Element* preferred_root) {
  if (preferred_root) {
    return preferred_root;
  }
  if (element && element->element_manager()) {
    return element->element_manager()->root();
  }
  return element;
}

void SyncAttributeSourceForNewPipeline(Element* element,
                                       const std::string& name,
                                       const std::string& value) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  if (name == "class") {
    if (value.empty()) {
      element->RemoveAllClass();
      return;
    }
    lynx::tasm::ClassList classes;
    for (auto name : base::SplitToStringViews(value, kClassSeparators)) {
      classes.emplace_back(name.data(), static_cast<uint32_t>(name.size()));
    }
    element->SetClasses(std::move(classes));
  } else if (name == "id") {
    element->SetIdSelector(lynx::base::String(
        value.c_str(), static_cast<uint32_t>(value.length())));
  } else {
    // Generic attributes are synced as attributes only. Attribute-selector
    // rematching is outside the current new-pipeline devtool bridge scope.
    element->SetAttribute(
        lynx::base::String(name.c_str(), static_cast<uint32_t>(name.length())),
        lynx::lepus::Value(value));
    element->MarkStyleDirty(false);
  }
}

void SyncInlineStyleSourceForNewPipeline(
    Element* element, const InspectorStyleSheet& style_sheet) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  auto* element_manager = element->element_manager();
  CHECK_NULL_AND_LOG_RETURN(element_manager, "element_manager is null");
  const auto& configs = element_manager->GetCSSParserConfigs();
  element->RemoveAllInlineStyles();
  element->RemoveAllImportantInlineStyles();
  if (element->data_model() != nullptr) {
    element->data_model()->MoveAndClearCSSInlineVariables(nullptr);
  }

  std::string filtered_css_text;
  for (const auto* entry : GetOrderedCSSProperties(style_sheet)) {
    const auto& property = entry->second;
    const bool custom = IsCustomCSSProperty(property);
    if (!ShouldApplyCSSProperty(property, custom, configs)) continue;
    filtered_css_text.append(property.name_)
        .append(":")
        .append(property.value_);
    filtered_css_text += property.important_ && !custom ? " !important;" : ";";
  }
  if (!filtered_css_text.empty()) {
    element->SetRawInlineStyles(
        lynx::base::String(filtered_css_text.c_str(),
                           static_cast<uint32_t>(filtered_css_text.length())));
    element->ProcessFullRawInlineStyle(nullptr);
  }
  element->MarkStyleDirty();
}

void AddPropertyDetailToStyleSources(Element* element,
                                     const CSSPropertyDetail& property,
                                     lynx::tasm::StyleMap& parsed_styles,
                                     lynx::tasm::StyleMap& important_styles,
                                     lynx::tasm::CSSVariableMap& css_vars) {
  const auto& value = property.value_;
  const bool important = property.important_;
  const bool is_custom_property = IsCustomCSSProperty(property);

  auto* element_manager = element->element_manager();
  CHECK_NULL_AND_LOG_RETURN(element_manager, "element_manager is null");
  const auto& configs = element_manager->GetCSSParserConfigs();
  if (!ShouldApplyCSSProperty(property, is_custom_property, configs)) return;
  const auto& name = property.name_;
  auto id = lynx::tasm::CSSProperty::GetPropertyID(name);
  if (lynx::tasm::CSSProperty::IsPropertyValid(id)) {
    auto value_string = lynx::base::String(
        value.c_str(), static_cast<uint32_t>(value.length()));
    auto& target_styles = important ? important_styles : parsed_styles;
    if (!lynx::tasm::UnitHandler::Process(id, lynx::lepus::Value(value_string),
                                          target_styles, configs)) {
      lynx::tasm::CSSStringParser parser{
          value.c_str(), static_cast<uint32_t>(value.length()), configs};
      auto css_value = parser.ParseVariable();
      if (parser.HasMetVarToken()) {
        target_styles.insert_or_assign(id, std::move(css_value));
      }
    }
  } else if (is_custom_property) {
    css_vars.insert_or_assign(
        lynx::base::String(name.c_str(), static_cast<uint32_t>(name.length())),
        lynx::base::String(value.c_str(),
                           static_cast<uint32_t>(value.length())));
  }
}

void SyncSelectorStyleTokenForDevTool(
    Element* element, const fml::RefPtr<lynx::tasm::CSSParseToken>& token,
    const InspectorStyleSheet& style_sheet) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  CHECK_NULL_AND_LOG_RETURN(token.get(), "token is null");

  lynx::tasm::StyleMap parsed_styles;
  lynx::tasm::StyleMap important_styles;
  lynx::tasm::CSSVariableMap css_vars;
  for (const auto* entry : GetOrderedCSSProperties(style_sheet)) {
    AddPropertyDetailToStyleSources(element, entry->second, parsed_styles,
                                    important_styles, css_vars);
  }
  token->SetAttributes(std::move(parsed_styles));
  token->SetImportantAttributes(std::move(important_styles));
  token->SetStyleVariables(std::move(css_vars));
}

void CollectCustomPropertiesForLegacyPipeline(
    const InspectorStyleSheet& style_sheet,
    lynx::tasm::CSSVariableMap& normal_variables,
    lynx::tasm::CSSVariableMap& important_variables) {
  auto collect_property = [&](const CSSPropertyDetail& property) {
    if (property.disabled_ || !property.parsed_ok_ ||
        !lynx::tasm::CSSProperty::IsCustomProperty(
            property.name_.c_str(),
            static_cast<uint32_t>(property.name_.length()))) {
      return;
    }

    const std::string& value = property.value_;
    const bool important = property.important_;
    auto& variables = important ? important_variables : normal_variables;
    variables.insert_or_assign(
        lynx::base::String(property.name_.c_str(),
                           static_cast<uint32_t>(property.name_.length())),
        lynx::base::String(value.c_str(),
                           static_cast<uint32_t>(value.length())));
  };

  for (const auto* entry : GetOrderedCSSProperties(style_sheet)) {
    collect_property(entry->second);
  }
}

void CollectCustomPropertiesForLegacyElement(
    Element* element, lynx::tasm::CSSVariableMap& normal_variables,
    lynx::tasm::CSSVariableMap& important_variables) {
  auto collect = [&](const std::string& selector) {
    if (!selector.empty()) {
      CollectCustomPropertiesForLegacyPipeline(
          ElementInspector::GetStyleSheetByName(element, selector),
          normal_variables, important_variables);
    }
  };
  auto collect_cascade = [&](const std::string& selector) {
    if (!ElementInspector::IsStyleRootHasCascadeStyle(element)) {
      return;
    }
    for (Element* parent = element->parent(); parent != nullptr;
         parent = parent->parent()) {
      for (const auto& parent_class : ElementInspector::ClassOrder(parent)) {
        collect(selector + parent_class);
      }
    }
    for (Element* parent = element->parent(); parent != nullptr;
         parent = parent->parent()) {
      collect(selector + ElementInspector::SelectorId(parent));
    }
  };

  collect("*");
  collect(ElementInspector::SelectorTag(element));
  for (const auto& class_name : ElementInspector::ClassOrder(element)) {
    collect(class_name);
    collect_cascade(class_name);
  }
  const auto id = ElementInspector::SelectorId(element);
  collect(id);
  if (!id.empty()) {
    collect_cascade(id);
  }
}

lynx::tasm::CSSVariableMap CollectMatchedCustomPropertiesForDevTool(
    Element* element) {
  CHECK_NULL_AND_LOG_RETURN_VALUE(element, "element is null", {});
  auto* holder = element->data_model();
  CHECK_NULL_AND_LOG_RETURN_VALUE(holder, "data_model is null", {});

  lynx::tasm::CSSVariableMap normal_variables;
  if (IsNewStylingPipelineEnabled(element)) {
    auto* style_sheet = element->GetRelatedCSSFragment();
    auto media_evaluator = lynx::tasm::StyleResolver::BuildMediaQueryEvaluator(
        element->element_manager(), element);
    auto supports_evaluator = std::make_unique<lynx::css::SupportsEvaluator>(
        element->element_manager()->GetCSSParserConfigs());
    auto matched_rules = lynx::tasm::StyleResolver::GetCSSMatchedRule(
        holder, style_sheet, media_evaluator.get(), supports_evaluator.get());
    for (const auto& matched : matched_rules) {
      auto token = matched.Data()->Rule()->Token();
      if (token == nullptr) {
        continue;
      }
      for (const auto& [name, value] : token->GetStyleVariables()) {
        normal_variables.insert_or_assign(name, value);
      }
    }
    return normal_variables;
  }

  lynx::tasm::CSSVariableMap important_variables;
  if (ElementInspector::IsEnableCSSSelector(element)) {
    for (const auto& style_sheet :
         ElementInspector::GetMatchedStyleSheet(element)) {
      CollectCustomPropertiesForLegacyPipeline(style_sheet, normal_variables,
                                               important_variables);
    }
  } else {
    CollectCustomPropertiesForLegacyElement(element, normal_variables,
                                            important_variables);
  }
  for (auto& [name, value] : important_variables) {
    normal_variables.insert_or_assign(name, std::move(value));
  }

  return normal_variables;
}

void SyncMatchedCustomPropertiesForDevTool(Element* element) {
  CHECK_NULL_AND_LOG_RETURN(element, "element is null");
  element->UpdateMatchedCSSVariablesForDevTool(
      CollectMatchedCustomPropertiesForDevTool(element));
}

fml::RefPtr<lynx::tasm::CSSParseToken> ResolveMatchedSourceTokenForDevTool(
    const std::vector<Element*>& elements, const std::string& selector,
    unsigned position,
    const fml::RefPtr<lynx::tasm::CSSParseToken>& cached_token) {
  std::vector<fml::RefPtr<lynx::tasm::CSSParseToken>> matched_tokens;
  std::vector<fml::RefPtr<lynx::tasm::CSSParseToken>> position_tokens;
  std::vector<fml::RefPtr<lynx::tasm::CSSParseToken>>
      cached_fragment_position_tokens;
  auto record_unique = [](auto& tokens, const auto& token) {
    const bool already_recorded = std::any_of(
        tokens.begin(), tokens.end(), [&token](const auto& candidate) {
          return candidate.get() == token.get();
        });
    if (!already_recorded) {
      tokens.push_back(token);
    }
  };
  for (Element* element : elements) {
    auto* fragment = element->GetRelatedCSSFragment();
    const auto fragment_cached_token =
        fragment == nullptr ? nullptr : fragment->GetSharedCSSStyle(selector);
    const bool belongs_to_cached_fragment =
        cached_token != nullptr && fragment_cached_token != nullptr &&
        fragment_cached_token.get() == cached_token.get();
    auto media_evaluator = lynx::tasm::StyleResolver::BuildMediaQueryEvaluator(
        element->element_manager(), element);
    auto supports_evaluator = std::make_unique<lynx::css::SupportsEvaluator>(
        element->element_manager()->GetCSSParserConfigs());
    auto matched_rules = lynx::tasm::StyleResolver::GetCSSMatchedRule(
        element->data_model(), element->GetRelatedCSSFragment(),
        media_evaluator.get(), supports_evaluator.get());
    for (const auto& matched : matched_rules) {
      auto token = matched.Data()->Rule()->Token();
      if (token == nullptr ||
          matched.Data()->Selector().ToString() != selector) {
        continue;
      }
      if (cached_token != nullptr && token.get() == cached_token.get()) {
        return cached_token;
      }
      if (matched.Position() == position) {
        record_unique(position_tokens, token);
        if (belongs_to_cached_fragment) {
          record_unique(cached_fragment_position_tokens, token);
        }
      }
      record_unique(matched_tokens, token);
    }
  }
  if (cached_fragment_position_tokens.size() == 1) {
    return cached_fragment_position_tokens.front();
  }
  if (position_tokens.size() == 1) {
    return position_tokens.front();
  }
  if (matched_tokens.size() == 1) {
    return matched_tokens.front();
  }

  std::vector<fml::RefPtr<lynx::tasm::CSSParseToken>> shared_tokens;
  for (Element* element : elements) {
    auto* fragment = element->GetRelatedCSSFragment();
    if (fragment == nullptr) {
      continue;
    }
    auto token = fragment->GetSharedCSSStyle(selector);
    if (token == nullptr) {
      continue;
    }
    if (cached_token != nullptr && token.get() == cached_token.get()) {
      return cached_token;
    }
    record_unique(shared_tokens, token);
  }
  return shared_tokens.size() == 1 ? shared_tokens.front() : cached_token;
}

}  // namespace

Json::Value ElementHelper::GetDocumentBodyFromNode(Element* ptr, int depth) {
  Json::Value res = Json::Value(Json::ValueType::objectValue);

  CHECK_NULL_AND_LOG_RETURN_VALUE(ptr, "ptr is null", res);

  auto set_node_func = [depth](Json::Value& res, Element* ptr) {
    SetJsonValueOfNode(ptr, res);
    SetDocumentChildren(res, ptr, depth);
  };

  Element* comp_ptr =
      ElementInspector::GetParentComponentElementFromDataModel(ptr);

  if (comp_ptr && ElementInspector::IsNeedEraseId(comp_ptr)) {
    // when the element tree is nested component tree like as below
    // fake component
    //    --> fake component
    //          -->fake component
    //               -->  true element
    // Then after we have finished constructing the subtree with the child
    // element of the bottom-most component as the root node, we need to
    // continuously loop upwards until we find a node that is not a
    // fake component element
    set_node_func(res, ptr);

    Json::Value current_res = res;
    Element* comp_ptr =
        ElementInspector::GetParentComponentElementFromDataModel(ptr);
    while (true) {
      Json::Value comp = Json::Value(Json::ValueType::objectValue);
      set_node_func(comp, comp_ptr);
      comp["childNodeCount"] = 1;
      comp["children"].append(current_res);

      comp_ptr =
          ElementInspector::GetParentComponentElementFromDataModel(comp_ptr);
      if (!comp_ptr || !ElementInspector::IsNeedEraseId(comp_ptr)) {
        return comp;
      }
      current_res = std::move(comp);
    }
  } else if (ElementInspector::Type(ptr) == InspectorElementType::COMPONENT) {
    set_node_func(res, ptr);
    if (ElementInspector::SelectorTag(ptr) == "page") {
      Json::Value doc = Json::Value(Json::ValueType::objectValue);
      set_node_func(doc, ElementInspector::DocElement(ptr));
      doc["childNodeCount"] = 1;
      doc["children"].append(res);
      return doc;
    }
  } else {
    set_node_func(res, ptr);
  }
  return res;
}

void ElementHelper::SetJsonValueOfNode(Element* ptr, Json::Value& value) {
  CHECK_NULL_AND_LOG_RETURN(ptr, "ptr is null");

  value["backendNodeId"] = ElementInspector::NodeId(ptr);
  value["nodeId"] = ElementInspector::NodeId(ptr);
  value["nodeType"] = ElementInspector::NodeType(ptr);
  value["localName"] = ElementInspector::LocalName(ptr);
  value["nodeName"] = ElementInspector::NodeName(ptr);
  value["nodeValue"] = ElementInspector::NodeValue(ptr);

  Element* parent = ptr->parent();
  if (parent != nullptr) {
    value["parentId"] = ElementInspector::NodeId(parent);
  }

  const auto* inspector = ptr->inspector_attribute();
  CHECK_NULL_AND_LOG_RETURN(inspector, "inspector_attribute is null");
  auto& attributes = value["attributes"];
  attributes = Json::arrayValue;
  AppendOrderedAttributes(attributes, inspector->attr_order_,
                          inspector->attr_map_);
  AppendOrderedAttributes(attributes, inspector->data_order_,
                          inspector->data_map_);
  AppendOrderedAttributes(attributes, inspector->event_order_,
                          inspector->event_map_);
  if (!inspector->class_order_.empty()) {
    attributes.append("class");
    attributes.append(ClassAttributeText(inspector->class_order_));
  }
  if (!inspector->inline_style_sheet_.css_properties_.empty()) {
    attributes.append("style");
    attributes.append(inspector->inline_style_sheet_.css_text_);
  }
  if (ElementInspector::IsNeedEraseId(ptr)) {
    attributes.append("fake-element");
    attributes.append("true");
  }
  if (inspector->wrapper_component_) {
    attributes.append("wrapper-component");
    attributes.append("true");
  }
  if (!inspector->slot_name_.empty()) {
    attributes.append("slot");
    attributes.append(inspector->slot_name_);
  }
  if (!inspector->parent_component_name_.empty()) {
    attributes.append("parent-component");
    attributes.append(inspector->parent_component_name_);
  }
}

Json::Value ElementHelper::GetMatchedStylesForNode(Element* ptr) {
  Json::Value result(Json::ValueType::objectValue);
  if (!ptr || ptr->IsDetached() || !ElementInspector::HasDataModel(ptr)) {
    result["error"] = "Node is not an Element";
    return result;
  }

  // Fiber elements may not have initialized their style root yet.
  if (ptr->inspector_attribute() != nullptr &&
      ptr->inspector_attribute()->style_root_ == nullptr) {
    ElementInspector::InitStyleRootWithElement(ptr);
  }
  result["cssKeyframesRules"] = GetKeyframesRulesForNode(ptr);
  result["pseudoElements"] = Json::Value(Json::ValueType::arrayValue);
  result["inlineStyle"] = GetInlineStyleOfNode(ptr);
  result["matchedCSSRules"] = GetMatchedCSSRulesOfNode(ptr);
  if (ElementInspector::IsEnableCSSInheritance(ptr)) {
    result["inherited"] = GetInheritedCSSRulesOfNode(ptr);
  }
  return result;
}

Json::Value ElementHelper::GetLayersForNode(Element* ptr) {
  Json::Value result(Json::ValueType::objectValue);
  if (!ptr || ptr->IsDetached()) {
    result["error"] = "Node is not an Element";
    return result;
  }

  Json::Value root_layer(Json::ValueType::objectValue);
  root_layer["name"] = "implicit outer layer";
  root_layer["order"] = 0;

  auto* style_sheet = ptr->GetRelatedCSSFragment();
  if (style_sheet != nullptr && style_sheet->HasCascadeLayers()) {
    auto layer_map = style_sheet->GetCascadeLayerMap();
    const css::CascadeLayer* root =
        layer_map != nullptr ? layer_map->GetRootLayer() : nullptr;
    if (root != nullptr) {
      unsigned int layer_count = 0;
      Json::Value sub_layers(Json::ValueType::arrayValue);
      for (const auto& child : root->GetDirectSubLayers()) {
        sub_layers.append(BuildLayerData(child.get(), layer_count));
      }
      root_layer["order"] = layer_count;
      if (!sub_layers.empty()) {
        root_layer["subLayers"] = std::move(sub_layers);
      }
    }
  }

  result["rootLayer"] = std::move(root_layer);
  return result;
}

void ElementHelper::FillKeyFramesRule(
    Element* ptr,
    const std::unordered_multimap<std::string, CSSPropertyDetail>& css_property,
    Json::Value& content, std::set<std::string>& animation_name_set,
    const std::string& key) {
  auto range = css_property.equal_range(key);
  for (auto it = range.first; it != range.second; ++it) {
    auto field = range.first->second;
    if (field.parsed_ok_ && !field.disabled_) {
      std::vector<std::string> anim_names =
          GetAnimationNames(field.value_, key == "animation");
      for (std::string& anim_name : anim_names) {
        std::pair<bool, Json::Value> pair = GetKeyframesRule(anim_name, ptr);
        if (!pair.first) continue;
        Json::Value keyframes_rule = pair.second;
        std::string name = keyframes_rule["animationName"]["text"].asString();
        if (animation_name_set.find(name) == animation_name_set.end()) {
          content.append(keyframes_rule);
          animation_name_set.insert(name);
        }
      }
    }
  }
}

void ElementHelper::FillKeyFramesRuleByStyleSheet(
    Element* ptr, const InspectorStyleSheet& style_sheet, Json::Value& content,
    std::set<std::string>& animation_name_set) {
  const auto& css_property = style_sheet.css_properties_;
  if (css_property.find("animation-name") != css_property.end()) {
    FillKeyFramesRule(ptr, css_property, content, animation_name_set,
                      "animation-name");
  } else if (css_property.find("animation") != css_property.end()) {
    FillKeyFramesRule(ptr, css_property, content, animation_name_set,
                      "animation");
  }
}

Json::Value ElementHelper::GetKeyframesRulesForNode(Element* ptr) {
  Json::Value content(Json::ValueType::arrayValue);
  CHECK_NULL_AND_LOG_RETURN_VALUE(ptr, "ptr is null", content);
  std::vector<std::string> class_vec = ElementInspector::ClassOrder(ptr);
  std::set<std::string> animation_name_set;

  if (ElementInspector::IsEnableCSSSelector(ptr)) {
    const std::vector<lynx::devtool::InspectorStyleSheet>& match_rules =
        ElementInspector::GetMatchedStyleSheet(ptr);
    for (const InspectorStyleSheet& match : match_rules) {
      FillKeyFramesRuleByStyleSheet(ptr, match, content, animation_name_set);
    }
  } else {
    for (std::string cls : class_vec) {
      const InspectorStyleSheet& style_sheet =
          ElementInspector::GetStyleSheetByName(ptr, cls);
      FillKeyFramesRuleByStyleSheet(ptr, style_sheet, content,
                                    animation_name_set);
    }
  }
  const InspectorStyleSheet& inline_stylesheet =
      ElementInspector::GetInlineStyleSheet(ptr);
  FillKeyFramesRuleByStyleSheet(ptr, inline_stylesheet, content,
                                animation_name_set);

  return content;
}

std::pair<bool, Json::Value> ElementHelper::GetKeyframesRule(
    const std::string& name, Element* ptr) {
  Json::Value keyframes_rule(Json::ValueType::objectValue);

  keyframes_rule["animationName"] = Json::Value(Json::ValueType::objectValue);
  keyframes_rule["keyframes"] = Json::Value(Json::ValueType::arrayValue);
  keyframes_rule["animationName"]["text"] = name;

  Element* style = ElementInspector::StyleRoot(ptr);
  CHECK_NULL_AND_LOG_RETURN_VALUE(style, "style is null",
                                  std::make_pair(false, keyframes_rule));

  auto animation = ElementInspector::GetAnimationKeyframeByName(ptr, name);
  if (animation.empty()) {
    return std::make_pair(false, keyframes_rule);
  }

  for (const auto& part : animation) {
    Json::Value keyframe = Json::Value(Json::ValueType::objectValue);
    keyframe["keyText"] = Json::Value(Json::ValueType::objectValue);
    keyframe["keyText"]["text"] = part.key_text_;
    keyframe["origin"] = part.style_.origin_;
    keyframe["style"] = Json::Value(Json::ValueType::objectValue);
    keyframe["style"]["styleSheetId"] = part.style_.style_sheet_id_;
    keyframe["style"]["cssProperties"] =
        Json::Value(Json::ValueType::arrayValue);
    for (const auto& prop : part.style_.property_order_) {
      Json::Value property = Json::Value(Json::ValueType::objectValue);
      property["name"] = prop;
      auto it = part.style_.css_properties_.find(prop);
      if (it != part.style_.css_properties_.end()) {
        property["value"] = it->second.value_;
      }
      keyframe["style"]["cssProperties"].append(property);
    }
    keyframe["style"]["shorthandEntries"] =
        Json::Value(Json::ValueType::arrayValue);
    for (const auto& entry : part.style_.shorthand_entries_) {
      Json::Value shorthand_entry = Json::Value(Json::ValueType::objectValue);
      shorthand_entry["name"] = entry.first;
      shorthand_entry["value"] = entry.second.value_;
      keyframe["style"]["shorthandEntries"].append(shorthand_entry);
    }
    keyframes_rule["keyframes"].append(keyframe);
  }
  return std::make_pair(true, keyframes_rule);
}

Json::Value ElementHelper::GetInlineStylesForNode(Element* ptr) {
  Json::Value result(Json::ValueType::objectValue);
  if (!ptr || ptr->IsDetached()) {
    result["error"] = "Node is not an Element";
    return result;
  }
  result["inlineStyle"] = GetInlineStyleOfNode(ptr);
  return result;
}

Json::Value ElementHelper::GetInlineStyleOfNode(Element* ptr) {
  Json::Value result(Json::ValueType::objectValue);
  if (!ptr) {
    result["error"] = "Node is not an Element";
    return result;
  }

  const auto& sheet = ElementInspector::GetInlineStyleSheet(ptr);
  if (sheet.empty) return result;
  return BuildCSSStyle(sheet, CSSStyleFormat::kMatchedOrInline);
}

Json::Value ElementHelper::GetBackGroundColorsOfNode(Element* ptr) {
  Json::Value result(Json::ValueType::objectValue);
  if (!ptr || ptr->IsDetached() || !ElementInspector::HasDataModel(ptr)) {
    result["error"] = "Node is not an Element";
    return result;
  }

  auto dict = ElementInspector::GetDefaultCss();
  if (ElementInspector::IsEnableCSSSelector(ptr)) {
    const std::vector<InspectorStyleSheet>& match_rules =
        ElementInspector::GetMatchedStyleSheet(ptr);
    for (const InspectorStyleSheet& match : match_rules) {
      ReplaceDefaultComputedStyle(
          dict, ElementInspector::ResolveStyleSheetForComputedStyle(ptr, match)
                    .css_properties_);
    }
  } else {
    auto replace_rule = [ptr, &dict](const InspectorStyleSheet& style_sheet) {
      ReplaceDefaultComputedStyle(
          dict,
          ElementInspector::ResolveStyleSheetForComputedStyle(ptr, style_sheet)
              .css_properties_);
    };
    replace_rule(ElementInspector::GetStyleSheetByName(ptr, "*"));
    replace_rule(ElementInspector::GetStyleSheetByName(ptr, "body *"));
    for (size_t i = 0; i < ElementInspector::ClassOrder(ptr).size(); ++i) {
      replace_rule(ElementInspector::GetStyleSheetByName(
          ptr, ElementInspector::ClassOrder(ptr)[i]));
    }
    replace_rule(ElementInspector::GetStyleSheetByName(
        ptr, ElementInspector::SelectorTag(ptr)));
    replace_rule(ElementInspector::GetStyleSheetByName(
        ptr, ElementInspector::SelectorId(ptr)));
  }
  ReplaceDefaultComputedStyle(
      dict, ElementInspector::GetInlineStyleSheet(ptr).css_properties_);
  result["backgroundColors"] = Json::Value(Json::ValueType::arrayValue);
  result["backgroundColors"].append(dict.at("background-color"));
  result["computedFontSize"] = dict.at("font-size");
  result["computedFontWeight"] = dict.at("font-weight");
  return result;
}

Json::Value ElementHelper::GetMatchedCSSRulesOfNode(Element* ptr) {
  Json::Value res(Json::ValueType::arrayValue);
  if (!ptr || !ElementInspector::HasDataModel(ptr)) {
    return res;
  }

  if (ElementInspector::IsEnableCSSSelector(ptr)) {
    const std::vector<lynx::devtool::InspectorStyleSheet>& match_styles =
        ElementInspector::GetMatchedStyleSheet(ptr);

    for (const InspectorStyleSheet& matched : match_styles) {
      MergeCSSStyle(res, matched, true);
    }
  } else {
    MergeCSSStyle(res, ElementInspector::GetStyleSheetByName(ptr, "*"), false);
    MergeCSSStyle(res,
                  ElementInspector::GetStyleSheetByName(
                      ptr, ElementInspector::SelectorTag(ptr)),
                  false);
    ApplyPseudoChildStyle(ptr, res, ElementInspector::SelectorTag(ptr));

    for (const std::string& name : ElementInspector::ClassOrder(ptr)) {
      MergeCSSStyle(res, ElementInspector::GetStyleSheetByName(ptr, name),
                    false);
      ApplyCascadeStyles(ptr, res, name);
      ApplyPseudoChildStyle(ptr, res, name);
      ApplyPseudoCascadeStyles(ptr, res, name);
    }
    if (!ElementInspector::SelectorId(ptr).empty()) {
      MergeCSSStyle(res,
                    ElementInspector::GetStyleSheetByName(
                        ptr, ElementInspector::SelectorId(ptr)),
                    false);
      ApplyCascadeStyles(ptr, res, ElementInspector::SelectorId(ptr));
      ApplyPseudoChildStyle(ptr, res, ElementInspector::SelectorId(ptr));
      ApplyPseudoCascadeStyles(ptr, res, ElementInspector::SelectorId(ptr));
    }
  }
  return res;
}

void ElementHelper::ApplyCascadeStyles(Element* ptr, Json::Value& result,
                                       const std::string& rule) {
  if (ElementInspector::IsStyleRootHasCascadeStyle(ptr)) {
    Element* parent = ptr->parent();
    while (parent) {
      for (const std::string& parent_rule :
           ElementInspector::ClassOrder(parent)) {
        InspectorStyleSheet style_sheet =
            ElementInspector::GetStyleSheetByName(ptr, rule + parent_rule);
        if (!style_sheet.empty) MergeCSSStyle(result, style_sheet, false);
      }
      parent = parent->parent();
    }

    parent = ptr->parent();
    while (parent) {
      if (!ElementInspector::SelectorId(parent).empty()) {
        InspectorStyleSheet style_sheet = ElementInspector::GetStyleSheetByName(
            ptr, rule + ElementInspector::SelectorId(parent));
        if (!style_sheet.empty) MergeCSSStyle(result, style_sheet, false);
      }
      parent = parent->parent();
    }
  }
}

void ElementHelper::ApplyPseudoCascadeStyles(Element* ptr, Json::Value& result,
                                             const std::string& rule) {
  if (ElementInspector::IsStyleRootHasCascadeStyle(ptr)) {
    Element* parent = ptr->parent();
    while (parent) {
      for (const std::string& parent_rule :
           ElementInspector::ClassOrder(parent)) {
        ApplyPseudoChildStyle(ptr, result, rule + parent_rule);
      }
      parent = parent->parent();
    }

    parent = ptr->parent();
    while (parent) {
      if (!ElementInspector::SelectorId(parent).empty()) {
        ApplyPseudoChildStyle(ptr, result,
                              rule + ElementInspector::SelectorId(parent));
      }
      parent = parent->parent();
    }
  }
}

std::string ElementHelper::GetPseudoChildNameForStyle(
    const std::string& rule, const std::string& pseudo_child) {
  std::string pseudo_style;
  size_t dot_index = rule.find_last_of(".");
  size_t id_index = rule.find_last_of("#");

  if (dot_index != std::string::npos && dot_index != 0) {
    std::string child_name = rule.substr(0, dot_index);
    std::string parent_name = rule.substr(dot_index);
    pseudo_style = child_name + pseudo_child + parent_name;
  } else if (id_index != std::string::npos && id_index != 0) {
    std::string child_name = rule.substr(0, id_index);
    std::string parent_name = rule.substr(id_index);
    pseudo_style = child_name + pseudo_child + parent_name;
  } else {
    pseudo_style = rule + pseudo_child;
  }
  return pseudo_style;
}

void ElementHelper::ApplyPseudoChildStyle(Element* ptr, Json::Value& result,
                                          const std::string& rule) {
  CHECK_NULL_AND_LOG_RETURN(ptr, "ptr is null");
  auto* parent = ptr->parent();
  CHECK_NULL_AND_LOG_RETURN(parent, "ptr->parent() is null");

  if (ptr == parent->GetChildAt(0)) {
    InspectorStyleSheet style_sheet = ElementInspector::GetStyleSheetByName(
        ptr, GetPseudoChildNameForStyle(rule, ":first-child"));
    if (!style_sheet.empty) MergeCSSStyle(result, style_sheet, false);
  }
  if (ptr == parent->GetChildAt(ptr->GetChildCount() - 1)) {
    InspectorStyleSheet style_sheet = ElementInspector::GetStyleSheetByName(
        ptr, GetPseudoChildNameForStyle(rule, ":last-child"));
    if (!style_sheet.empty) MergeCSSStyle(result, style_sheet, false);
  }
}

Json::Value ElementHelper::GetStyleSheetText(
    Element* ptr, const std::string& style_sheet_id) {
  Json::Value content;
  std::string text;
  if (ElementInspector::Type(ptr) != InspectorElementType::DOCUMENT) {
    Element* style_root = ElementInspector::StyleRoot(ptr);
    if (style_root != nullptr) {
      std::unordered_multimap<std::string, InspectorStyleSheet>& map =
          ElementInspector::GetStyleSheetMap(style_root);
      text += !map.empty() ? "\n" : "";
      for (const auto& item : map) {
        const InspectorStyleSheet& cur_style_sheet = item.second;
        text += cur_style_sheet.style_name_ + kPaddingCurlyBrackets +
                cur_style_sheet.css_text_ + "}\n";
      }
    }
  } else {
    // element type is document
    Element* document_ptr = ptr;
    const auto& css_rules = ElementInspector::GetCssRules(document_ptr);
    for (const InspectorCSSRule& css_rule : css_rules) {
      text += css_rule.style_.style_name_ + kPaddingCurlyBrackets +
              css_rule.style_.css_text_ + "}\n";
    }
  }
  content["text"] = text;
  return content;
}

Json::Value ElementHelper::GetInheritedCSSRulesOfNode(Element* ptr) {
  Json::Value res(Json::ValueType::arrayValue);
  CHECK_NULL_AND_LOG_RETURN_VALUE(ptr, "ptr is null", res);
  Json::Value content(Json::ValueType::objectValue);
  Element* parent_ptr = ptr->parent();
  while (parent_ptr != nullptr) {
    if (ElementInspector::HasDataModel(parent_ptr)) {
      content["inlineStyle"] = GetInlineStyleOfNode(parent_ptr);
      content["matchedCSSRules"] = GetMatchedCSSRulesOfNode(parent_ptr);
      res.append(content);
    }
    parent_ptr = parent_ptr->parent();
  }
  return res;
}

Json::Value ElementHelper::GetAttributesImpl(Element* ptr) {
  Json::Value attrs_array(Json::ValueType::arrayValue);
  AppendOrderedAttributes(attrs_array, ElementInspector::AttrOrder(ptr),
                          ElementInspector::AttrMap(ptr));
  if (!ElementInspector::ClassOrder(ptr).empty()) {
    attrs_array.append(Json::Value("class"));
    attrs_array.append(ElementHelper::GetAttributesAsTextOfNode(ptr, "class"));
  }
  if (!ElementInspector::GetInlineStyleSheet(ptr).css_text_.empty()) {
    attrs_array.append(Json::Value("style"));
    attrs_array.append(ElementHelper::GetAttributesAsTextOfNode(ptr, "style"));
  }
  return attrs_array;
}

Json::Value ElementHelper::GetAttributesAsTextOfNode(Element* ptr,
                                                     const std::string& name) {
  if (name == "class")
    return ClassAttributeText(ElementInspector::ClassOrder(ptr));
  if (name == "style")
    return ElementInspector::GetInlineStyleSheet(ptr).css_text_;
  if (name == "id") return ElementInspector::SelectorId(ptr);
  const auto& attributes = ElementInspector::AttrMap(ptr);
  const auto it = attributes.find(name);
  return it == attributes.end() ? Json::Value("") : Json::Value(it->second);
}

Json::Value ElementHelper::GetStyleSheetAsText(
    const InspectorStyleSheet& style_sheet) {
  Json::Value content(Json::objectValue);
  content["styles"].append(
      BuildCSSStyle(style_sheet, CSSStyleFormat::kStyleText));
  return content;
}

Json::Value ElementHelper::GetStyleSheetAsTextOfNode(
    Element* ptr, const std::string& style_sheet_id, const Range& range) {
  Json::Value content;
  if (ElementInspector::Type(ptr) == InspectorElementType::STYLEVALUE) {
    Element* style_root = ElementInspector::StyleRoot(ptr);
    if (style_root != nullptr) {
      std::unordered_multimap<std::string, InspectorStyleSheet>& map =
          ElementInspector::GetStyleSheetMap(style_root);
      for (const auto& item : map) {
        const InspectorStyleSheet& cur_style_sheet = item.second;
        if (cur_style_sheet.style_value_range_.start_line_ ==
            range.start_line_) {
          content = GetStyleSheetAsText(cur_style_sheet);
          break;
        }
      }
    }
  } else if (ElementInspector::Type(ptr) == InspectorElementType::DOCUMENT) {
    Element* document_root = ptr;
    auto& css_rules = ElementInspector::GetCssRules(document_root);
    for (const InspectorCSSRule& css_rule : css_rules) {
      const InspectorStyleSheet& cur_style_sheet = css_rule.style_;
      if (cur_style_sheet.style_value_range_.start_line_ == range.start_line_) {
        content = GetStyleSheetAsText(cur_style_sheet);
        break;
      }
    }
  } else {
    content = GetStyleSheetAsText(ElementInspector::GetInlineStyleSheet(ptr));
  }
  return content;
}

void ElementHelper::SetInlineStyleTexts(Element* ptr, const std::string& text,
                                        const Range& range, Element* root) {
  SetInlineStyleSheet(
      ptr,
      StyleTextParser(ptr, text, ElementInspector::GetInlineStyleSheet(ptr)),
      root);
}

void ElementHelper::SetInlineStyleSheet(Element* ptr,
                                        const InspectorStyleSheet& style_sheet,
                                        Element* root) {
  ElementInspector::SetInlineStyleSheet(ptr, style_sheet);
  if (IsNewStylingPipelineEnabled(ptr)) {
    SyncInlineStyleSourceForNewPipeline(ptr, style_sheet);
    Element* flush_root = GetFlushRootForStyleMutation(ptr, root);
    FlushFiberStyleMutation(flush_root);
    return;
  }
  ElementInspector::Flush(ptr);
}

void ElementHelper::SetSelectorStyleTexts(Element* root, Element* ptr,
                                          const std::string& text,
                                          const Range& range) {
  CHECK_NULL_AND_LOG_RETURN(ptr, "ptr is null");
  Element* style_root = ElementInspector::StyleRoot(ptr);
  CHECK_NULL_AND_LOG_RETURN(style_root, "style_root is null");
  std::unordered_multimap<std::string, InspectorStyleSheet>& map =
      ElementInspector::GetStyleSheetMap(style_root);
  for (auto iter = map.begin(); iter != map.end(); ++iter) {
    const auto& selector_name = iter->first;
    const InspectorStyleSheet& cur_style_sheet = iter->second;
    if (cur_style_sheet.style_value_range_.start_line_ == range.start_line_) {
      InspectorStyleSheet modified_style_sheet =
          StyleTextParser(ptr, text, cur_style_sheet);
      const bool enable_new_styling_pipeline = IsNewStylingPipelineEnabled(ptr);
      std::vector<Element*> ptr_vec =
          ElementInspector::SelectElementAll(root, selector_name);
      auto source_token = ElementInspector::GetStyleSheetSourceToken(
          style_root, cur_style_sheet);
      source_token = ResolveMatchedSourceTokenForDevTool(
          ptr_vec, selector_name, cur_style_sheet.position_, source_token);
      if (enable_new_styling_pipeline || source_token != nullptr) {
        ElementInspector::EraseStyleSheetSourceToken(style_root,
                                                     cur_style_sheet);
        iter->second = modified_style_sheet;
        if (source_token != nullptr) {
          SyncSelectorStyleTokenForDevTool(root ? root : ptr, source_token,
                                           modified_style_sheet);
          ElementInspector::RecordStyleSheetSourceToken(
              style_root, modified_style_sheet, source_token);
        } else {
          LOGE("new pipeline devtool selector edit has no source token: "
               << selector_name);
        }
        for (Element* temp_ptr : ptr_vec) {
          SyncMatchedCustomPropertiesForDevTool(temp_ptr);
          temp_ptr->MarkStyleDirty(true);
        }
        Element* flush_root =
            GetFlushRootForStyleMutation(root ? root : ptr, nullptr);
        FlushFiberStyleMutation(flush_root);
      } else {
        ElementInspector::SetStyleSheetByName(ptr, selector_name,
                                              modified_style_sheet);
        ptr_vec = ElementInspector::SelectElementAll(root ? root : ptr,
                                                     selector_name);
        CSSVariableSnapshot variable_snapshot;
        variable_snapshot.reserve(ptr_vec.size());
        for (Element* temp_ptr : ptr_vec) {
          auto variables = CollectMatchedCustomPropertiesForDevTool(temp_ptr);
          variable_snapshot.insert_or_assign(temp_ptr->data_model(),
                                             std::move(variables));
        }
        for (Element* temp_ptr : ptr_vec) {
          temp_ptr->UpdateMatchedCSSVariablesForDevTool(
              variable_snapshot.at(temp_ptr->data_model()));
        }
        for (Element* temp_ptr : ptr_vec) {
          ElementInspector::Flush(temp_ptr, &variable_snapshot);
        }
        for (Element* temp_ptr : ptr_vec) {
          temp_ptr->UpdateMatchedCSSVariablesForDevTool(
              variable_snapshot.at(temp_ptr->data_model()));
        }
        FlushFiberStyleMutation(GetFlushRootForStyleMutation(root, nullptr));
      }
      break;
    }
  }
}

bool ElementHelper::GetElementPtrMatchingForCascadedStyleSheet(
    std::vector<lynx::tasm::Element*>& res, lynx::tasm::Element* root,
    const std::string& name, const std::string& style_sheet_name) {
  CHECK_NULL_AND_LOG_RETURN_VALUE(root, "root is null", false);
  Element* parent = root->parent();
  while (parent) {
    for (const std::string& parent_name :
         ElementInspector::ClassOrder(parent)) {
      if (style_sheet_name == name + parent_name) {
        res.push_back(root);
        return true;
      }
    }
    parent = parent->parent();
  }

  parent = root->parent();
  while (parent) {
    if (!ElementInspector::SelectorId(parent).empty()) {
      if (style_sheet_name == name + ElementInspector::SelectorId(parent)) {
        res.push_back(root);
        return true;
      }
    }
    parent = parent->parent();
  }
  return false;
}

void ElementHelper::GetElementPtrMatchingStyleSheet(
    std::vector<Element*>& res, Element* root,
    const std::string& style_sheet_name) {
  CHECK_NULL_AND_LOG_RETURN(root, "root is null");
  if (style_sheet_name.empty()) return;
  if (style_sheet_name == "*" ||
      style_sheet_name == ElementInspector::SelectorId(root) ||
      style_sheet_name == ElementInspector::SelectorTag(root)) {
    res.push_back(root);
  } else {
    for (const std::string& name : ElementInspector::ClassOrder(root)) {
      if (style_sheet_name == name) {
        res.push_back(root);
        break;
      } else {
        bool found = GetElementPtrMatchingForCascadedStyleSheet(
            res, root, name, style_sheet_name);
        if (found) break;
      }
    }
    if (!ElementInspector::SelectorId(root).empty())
      GetElementPtrMatchingForCascadedStyleSheet(
          res, root, ElementInspector::SelectorId(root), style_sheet_name);
  }
  if (!root->GetChildren().empty()) {
    for (Element* child : root->GetChildren()) {
      GetElementPtrMatchingStyleSheet(res, child, style_sheet_name);
    }
  }
}

void ElementHelper::SetStyleTexts(Element* root, Element* ptr,
                                  const std::string& text, const Range& range) {
  if (ElementInspector::Type(ptr) == InspectorElementType::STYLEVALUE) {
    SetSelectorStyleTexts(root, ptr, text, range);
  } else {
    SetInlineStyleTexts(ptr, text, range, root);
  }
}

void ElementHelper::SetAttributes(Element* ptr, const std::string& name,
                                  const std::string& text) {
  if (name == "style") {
    SetInlineStyleTexts(ptr, text, Range());
    return;
  }

  // Step 1: Update inspector_attribute (both pipelines need this).
  if (name == "class") {
    std::vector<std::string> classes;
    for (auto part : base::SplitToStringViews(text, kClassSeparators)) {
      classes.emplace_back("." + std::string(part));
    }
    ElementInspector::SetClassOrder(ptr, classes);
  } else if (name == "id") {
    ElementInspector::SetSelectorId(ptr, "#" + text);
  } else {
    ElementInspector::UpdateAttr(ptr, name, text);
  }

  // Step 2: Sync to engine and flush.
  if (IsNewStylingPipelineEnabled(ptr)) {
    SyncAttributeSourceForNewPipeline(ptr, name, text);
    FlushFiberStyleMutation(GetFlushRootForStyleMutation(ptr, nullptr));
    return;
  }

  ElementInspector::Flush(ptr, nullptr, name);
}

void ElementHelper::RemoveAttributes(Element* ptr, const std::string& name) {
  if (name == "style") {
    InspectorStyleSheet sheet = ElementInspector::GetInlineStyleSheet(ptr);
    sheet.css_text_.clear();
    sheet.css_properties_.clear();
    sheet.shorthand_entries_.clear();
    sheet.property_order_.clear();
    sheet.style_value_range_ = sheet.style_name_range_;
    SetInlineStyleSheet(ptr, sheet);
    return;
  }

  // Step 1: Update inspector_attribute (both pipelines need this).
  if (name == "class") {
    ElementInspector::SetClassOrder(ptr, std::vector<std::string>());
  } else if (name == "id") {
    ElementInspector::SetSelectorId(ptr, "");
  } else if (ElementInspector::AttrMap(ptr).erase(name)) {
    auto& order = ElementInspector::AttrOrder(ptr);
    order.erase(std::remove(order.begin(), order.end(), name), order.end());
  }

  // Step 2: Sync to engine and flush.
  if (IsNewStylingPipelineEnabled(ptr)) {
    if (name == "class") {
      ptr->RemoveAllClass();
    } else if (name == "id") {
      ptr->SetIdSelector(lynx::base::String());
    } else {
      // Generic attributes are synced as attributes only. Attribute-selector
      // rematching is outside the current new-pipeline devtool bridge scope.
      ptr->SetAttribute(lynx::base::String(
                            name.c_str(), static_cast<uint32_t>(name.length())),
                        lynx::lepus::Value());
      ptr->MarkStyleDirty(false);
    }
    FlushFiberStyleMutation(GetFlushRootForStyleMutation(ptr, nullptr));
    return;
  }

  ElementInspector::Flush(ptr);
}

void ElementHelper::SetOuterHTML(Element* manager, int indexId,
                                 std::string html) {}

std::vector<Json::Value> ElementHelper::SetAttributesAsText(Element* ptr,
                                                            std::string name,
                                                            std::string text) {
  std::vector<Json::Value> events;
  if (!ptr || !ptr->inspector_attribute()) return events;
  const size_t equals = text.find('=');
  const std::string new_name = StripSpace(text.substr(0, equals));
  if (new_name.empty() && equals != std::string::npos) return events;
  std::string value =
      equals == std::string::npos ? "" : text.substr(equals + 1);
  if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
    value = value.substr(1, value.size() - 2);
  }

  const int node_id = ElementInspector::NodeId(ptr);
  if (!name.empty() && new_name != name) {
    RemoveAttributes(ptr, name);
    auto& removed = events.emplace_back();
    removed["method"] = "DOM.attributeRemoved";
    removed["params"]["nodeId"] = node_id;
    removed["params"]["name"] = name;
  }
  if (!new_name.empty()) {
    SetAttributes(ptr, new_name, value);
    auto& modified = events.emplace_back();
    modified["method"] = "DOM.attributeModified";
    modified["params"]["nodeId"] = node_id;
    modified["params"]["name"] = new_name;
    modified["params"]["value"] = GetAttributesAsTextOfNode(ptr, new_name);
  }
  if (name == "style" || new_name == "style") {
    auto& changed = events.emplace_back();
    changed["method"] = "CSS.styleSheetChanged";
    changed["params"]["styleSheetId"] =
        ElementInspector::GetInlineStyleSheet(ptr).style_sheet_id_;
  }
  return events;
}

std::string ElementHelper::GetElementContent(Element* ptr, int num) {
  std::string result;
  AppendElementContent(result, ptr, num);
  return result;
}

std::string ElementHelper::GetStyleNodeText(Element* ptr) {
  return ElementInspector::NodeValue(ptr);
}

Json::Value ElementHelper::GetStyleSheetHeader(Element* ptr) {
  Json::Value header(Json::ValueType::objectValue);
  CHECK_NULL_AND_LOG_RETURN_VALUE(ptr, "ptr is null", header);
  Element* style_root = ElementInspector::StyleRoot(ptr);
  CHECK_NULL_AND_LOG_RETURN_VALUE(style_root, "style root is null", header);
  const auto& map = ElementInspector::GetStyleSheetMap(style_root);
  int length = 0;
  for (const auto& item : map) {
    length +=
        item.second.style_name_.length() + item.second.css_text_.length() + 4;
  }
  return StyleSheetHeader(ElementInspector::NodeId(style_root), true,
                          static_cast<int>(map.size() + 2), length);
}

InspectorStyleSheet ElementHelper::GetInlineStyleTexts(Element* ptr) {
  return ElementInspector::GetInlineStyleSheet(ptr);
}

Json::Value ElementHelper::CreateStyleSheet(Element* ptr) {
  return StyleSheetHeader(ElementInspector::NodeId(ptr), false, 0, 0);
}

Json::Value ElementHelper::AddRule(Element* ptr,
                                   const std::string& style_sheet_id,
                                   const std::string& rule_text,
                                   const Range& range) {
  constexpr std::string_view kEmptyBlock = " {}";
  std::string_view remaining(rule_text);
  if (!ptr || !ptr->inspector_attribute() ||
      ElementInspector::Type(ptr) != InspectorElementType::DOCUMENT ||
      !base::EndsWith(remaining, kEmptyBlock)) {
    return InvalidRuleText();
  }
  remaining.remove_suffix(kEmptyBlock.size());
  auto& rules = ElementInspector::GetCssRules(ptr);
  const int line =
      rules.empty() ? 0 : rules.back().style_.style_value_range_.end_line_ + 1;
  Range position{line, line, 0, 0};
  InspectorCSSRule added{};
  auto& list = added.selector_list_;
  Json::Value selectors(Json::arrayValue);
  for (;;) {
    const size_t comma = remaining.find(',');
    std::string name = StripSpace(std::string(remaining.substr(0, comma)));
    if (name.empty()) return InvalidRuleText();
    if (!list.text_.empty()) {
      list.text_ += ", ";
      position.end_column_ += 2;
    }
    position =
        SelectorSourceRange(name, position.end_line_, position.end_column_);
    list.text_ += name;
    Json::Value selector(Json::objectValue);
    selector["text"] = name;
    selector["range"] = CSSRangeToJson(position);
    selectors.append(std::move(selector));
    list.selectors_[name] = position;
    list.selectors_order_.push_back(std::move(name));
    if (comma == std::string_view::npos) break;
    remaining.remove_prefix(comma + 1);
  }

  added.origin_ = "inspector";
  added.style_sheet_id_ = style_sheet_id;
  auto& sheet = added.style_;
  sheet.style_sheet_id_ = style_sheet_id;
  sheet.style_name_ = list.text_;
  sheet.style_name_range_ = {line, position.end_line_, 0, position.end_column_};
  const int body_column = position.end_column_ + 2;  // After the opening " {".
  sheet.style_value_range_ = {position.end_line_, position.end_line_,
                              body_column, body_column};

  Json::Value result(Json::objectValue);
  auto& rule = result["rule"];
  rule["media"] = Json::arrayValue;
  rule["origin"] = added.origin_;
  rule["styleSheetId"] = style_sheet_id;
  rule["selectorList"]["text"] = list.text_;
  rule["selectorList"]["selectors"] = std::move(selectors);
  rule["style"] = BuildCSSStyle(sheet, CSSStyleFormat::kMatchedOrInline);
  rules.push_back(std::move(added));
  return result;
}

int ElementHelper::QuerySelector(Element* ptr, const std::string& selector) {
  std::vector<Element*> element_arr =
      ElementInspector::SelectElementAll(ptr, selector);
  return !element_arr.empty() ? ElementInspector::NodeId((*element_arr.begin()))
                              : -1;
}

Json::Value ElementHelper::QuerySelectorAll(Element* ptr,
                                            const std::string& selector) {
  Json::Value res(Json::ValueType::arrayValue);
  std::vector<Element*> element_arr =
      ElementInspector::SelectElementAll(ptr, selector);
  for (Element* element : element_arr) {
    res.append(ElementInspector::NodeId(element));
  }
  return res;
}

std::string ElementHelper::GetProperties(Element* ptr) {
  return ptr ? ElementInspector::GetComponentProperties(ptr) : "";
}

std::string ElementHelper::GetData(Element* ptr) {
  return ptr ? ElementInspector::GetComponentData(ptr) : "";
}

std::string ElementHelper::GetComponentId(Element* ptr) {
  return ptr ? ElementInspector::GetComponentId(ptr) : "-1";
}

void ElementHelper::PerformSearchFromNode(Element* ptr, std::string& query,
                                          std::vector<int>& results) {
  CHECK_NULL_AND_LOG_RETURN(ptr, "ptr is null");
  bool match = false;
  if (ElementInspector::LocalName(ptr).find(query) != std::string::npos) {
    results.push_back(ElementInspector::NodeId(ptr));
    match = true;
  }
  if (!match && !ElementInspector::ClassOrder(ptr).empty()) {
    for (const std::string& className : ElementInspector::ClassOrder(ptr)) {
      if (className.find(query) != std::string::npos) {
        results.push_back(ElementInspector::NodeId(ptr));
        match = true;
        break;
      }
    }
  }
  if (!match && !ElementInspector::AttrMap(ptr).empty()) {
    for (auto iter = ElementInspector::AttrMap(ptr).begin();
         iter != ElementInspector::AttrMap(ptr).end(); ++iter) {
      if (iter->first.find(query) != std::string::npos ||
          iter->second.find(query) != std::string::npos) {
        results.push_back(ElementInspector::NodeId(ptr));
        break;
      }
    }
  }
  if (!ptr->GetChildren().empty()) {
    for (Element* child_ptr : ptr->GetChildren()) {
      PerformSearchFromNode(child_ptr, query, results);
    }
  }
}

}  // namespace devtool
}  // namespace lynx

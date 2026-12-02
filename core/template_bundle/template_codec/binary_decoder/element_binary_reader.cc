// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/template_bundle/template_codec/binary_decoder/element_binary_reader.h"

#include <sys/types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/value/base_string.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/list_element.h"
#include "core/renderer/dom/fiber/none_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/utils/base/element_template_info.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/template_bundle/template_codec/binary_decoder/binary_decoder_trace_event_def.h"
#include "core/template_bundle/template_codec/template_binary.h"

namespace lynx {
namespace tasm {

namespace {
const base::static_string::GenericCache& GetEventStringType(
    EventTypeEnum type) {
  using EventTypeEnumNameArray =
      std::array<base::static_string::GenericCache,
                 static_cast<size_t>(EventTypeEnum::kMax) + 1>;
  // The reason using std::call_once is that GenericCache is not copy
  // constructible and `NoDestructor<EventTypeEnumNameArray> xx{{}}`
  // won't compile
  static EventTypeEnumNameArray* kEnumNameArray;
  static std::once_flag init_flag;
  std::call_once(init_flag, []() {
    kEnumNameArray = new EventTypeEnumNameArray{
        kEventBindEvent,    kEventCatchEvent, kEventCaptureBind,
        kEventCaptureCatch, kEventGlobalBind, ""};
  });

  if (type < EventTypeEnum::kMax) {
    return (*kEnumNameArray)[static_cast<int>(type)];
  } else {
    return (*kEnumNameArray)[static_cast<int>(
        EventTypeEnum::kMax)];  // Empty string.
  }
};
}  // namespace

ElementBinaryReader::ElementBinaryReader(
    std::unique_ptr<lepus::InputStream> stream,
    const std::shared_ptr<std::vector<base::String>>& string_list,
    const tasm::CompileOptions& options,
    const OrderedStringKeyRouter& element_templates_router,
    const StringKeyRouter& string_key_parsed_styles_router)
    : ElementBinaryReader(std::move(stream)) {
  SetStringList(string_list);
  compile_options_ = options;
  element_templates_router_ = element_templates_router;
  string_key_parsed_styles_router_ = string_key_parsed_styles_router;
}

ElementBinaryReader::ElementBinaryReader(
    std::unique_ptr<lepus::InputStream> stream,
    const tasm::StringListVec& string_list,
    const ElementBinaryReader& shared_state)
    : LynxBinaryBaseCSSReader(std::move(stream), string_list),
      shared_element_templates_router_(
          &shared_state.element_templates_router()),
      shared_parsed_styles_router_(&shared_state.parsed_styles_router()) {
  compile_options_ = shared_state.compile_options_;
  enable_css_font_face_extension_ =
      shared_state.enable_css_font_face_extension_;
  enable_css_variable_ = shared_state.enable_css_variable_;
  enable_css_parser_ = shared_state.enable_css_parser_;
  enable_css_variable_multi_default_value_ =
      shared_state.enable_css_variable_multi_default_value_;
  // Keep decoding flags aligned with TemplateBinaryReader::CopyForAsyncDecode()
  // (used by CreateRecycler()), which intentionally leaves
  // enable_css_inline_variables_ false so lazy-decoded element templates
  // preserve legacy defaultValue fallback semantics instead of eagerly calling
  // CSSValue::ToVarReference().
  decode_string_directly_ = shared_state.decode_string_directly_;
}

// These are the APIs used for decoding data and return elements:
fml::RefPtr<Element> ElementBinaryReader::DecodeSingleTemplate(
    ElementManager* manager, TemplateAssembler* tasm) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_SINGLE_TEMPLATE);
  // 1. Decode Element
  fml::RefPtr<Element> element;
  // Because DecodeSingleTemplate always starts decoding from the page node, and
  // the parent component id of the page node is always its own impl id, we pass
  // an unavailable default value of -1 here.
  if (DecodeElementRecursively(element, manager, tasm, -1)) {
    return element;
  }
  return nullptr;
}

bool ElementBinaryReader::DecodeElementRecursively(
    fml::RefPtr<Element>& element, ElementManager* manager,
    TemplateAssembler* tasm, int64_t parent_component_id) {
  // 1. Decode children section offset
  DECODE_U32(children_section_offset);
  children_section_offset += Offset();

  // 2. Decode construction info and tag info then construct element.
  {
    DECODE_U8(section_type_val);
    ElementSectionEnum section_type =
        static_cast<ElementSectionEnum>(section_type_val);

    // 2.1 Try to decode construction info section
    // Construction info section is optional.
    if (section_type == ElementSectionEnum::ELEMENT_CONSTRUCTION_INFO) {
      if (!DecodeConstructionInfoSection()) {
        return false;
      }
      // Decode the next section type, it should be element tag section.
      DECODE_U8(section_type_val);
      section_type = static_cast<ElementSectionEnum>(section_type_val);
    }

    // 2.2 Decode element tag section and construct element.
    if (section_type == ElementSectionEnum::ELEMENT_TAG_ENUM ||
        section_type == ElementSectionEnum::ELEMENT_TAG_STR) {
      if (!ConstructElement(section_type, element, manager, tasm,
                            parent_component_id)) {
        return false;
      }
    } else {
      return false;
    }

    if (element->is_component() || element->is_page()) {
      parent_component_id = element->impl_id();
    }
  }

  // 3. Decode the other section
  bool done = false;
  while (!done) {
    DECODE_U8(section_type);
    switch (static_cast<ElementSectionEnum>(section_type)) {
      case ElementSectionEnum::ELEMENT_BUILTIN_ATTRIBUTE:
        if (!DecodeBuiltinAttributesSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_ID_SELECTOR:
        if (!DecodeIDSelectorSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_STYLES:
        if (!DecodeInlineStylesSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_CLASS:
        if (!DecodeClassesSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_EVENTS:
        if (!DecodeEventsSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_PIPER_EVENTS:
        if (!DecodePiperEventsSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_ATTRIBUTES:
        if (!DecodeAttributesSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_DATA_SET:
        if (!DecodeDatasetSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_PARSED_STYLES_KEY: {
        // For the single template mode, the parsed styles of all elements will
        // not be collected and encoded separately. Instead, the parsed styles
        // of each element will be encoded in place, so the code will never
        // reach this point.
        DECODE_STDSTR(key);
        break;
      }

      case ElementSectionEnum::ELEMENT_PARSED_STYLES:
        if (!DecodeParsedStylesSection(element)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_CHILDREN:
        if (!DecodeElementChildrenSection(element, manager, tasm,
                                          parent_component_id)) {
          return false;
        }
        // Children section is the last section, we need to break out this while
        // loop.
        done = true;
        break;

      default:
        // This implies that we've encountered an unrecognizable section.
        // Therefore, we skip these unrecognizable sections and directly seek to
        // the last section: the children section.
        Seek(children_section_offset);
        break;
    }
  }
  EXEC_EXPR_FOR_INSPECTOR(manager->OnElementNodeSetForInspector(element.get()));
  return true;
}

bool ElementBinaryReader::DecodeBuiltinAttributesSection(
    fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_BUILTIN_ATTR_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_VALUE(value);
    element->SetBuiltinAttribute(static_cast<ElementBuiltInAttributeEnum>(key),
                                 std::move(value));
  }
  return true;
}

bool ElementBinaryReader::DecodeIDSelectorSection(
    fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_ID_SELECTOR_SECTION);
  DECODE_STR(id_selector);
  element->SetIdSelector(std::move(id_selector));
  return true;
}

bool ElementBinaryReader::DecodeInlineStylesSection(
    fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_INLINE_STYLES_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_VALUE(style);
    element->SetStyle(static_cast<CSSPropertyID>(key), std::move(style));
  }
  return true;
}

bool ElementBinaryReader::DecodeClassesSection(fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_CLASSES_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR(cls);
    element->SetClass(std::move(cls));
  }
  return true;
}

bool ElementBinaryReader::DecodeEventsSection(fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_BINARY_READER_DECODE_EVENTS_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_U8(type_enum);
    DECODE_STR(name);
    DECODE_STR(callback);
    const auto& type =
        GetEventStringType(static_cast<EventTypeEnum>(type_enum));
    if (type.str().empty()) {
      return false;
    }
    element->FiberAddEvent(type, name, lepus::Value(callback),
                           DEFAULT_ENTRY_NAME);
  }
  return true;
}

bool ElementBinaryReader::DecodePiperEventsSection(
    fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_PIPER_EVENTS_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_U8(type_enum);
    DECODE_STR(name);
    DECODE_VALUE(value);

    const auto& type =
        GetEventStringType(static_cast<EventTypeEnum>(type_enum));
    if (type.str().empty()) {
      return false;
    }

    std::vector<std::pair<base::String, lepus::Value>> piper_event_content;
    tasm::ForEachLepusValue(
        value, [&piper_event_content](const lepus::Value& key,
                                      const lepus::Value& value) {
          auto data = value.Table();
          piper_event_content.push_back(
              {data->GetValue(BASE_STATIC_STRING(
                                  PiperEventContent::kPiperFunctionName))
                   .String(),
               data->GetValue(
                   BASE_STATIC_STRING(PiperEventContent::kPiperFuncArgs))});
        });

    element->FiberAddPiperEvent(type, name, std::move(piper_event_content));
  }

  return true;
}

bool ElementBinaryReader::DecodeAttributesSection(
    fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_BINARY_READER_DECODE_ATTR_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR(key);
    DECODE_VALUE(value);
    element->SetAttribute(std::move(key), std::move(value));
  }
  return true;
}

bool ElementBinaryReader::DecodeDatasetSection(fml::RefPtr<Element>& element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_DATASET_SECTION);
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR(key);
    DECODE_VALUE(value);
    element->AddDataset(std::move(key), std::move(value));
  }
  return true;
}

bool ElementBinaryReader::DecodeParsedStylesSection(
    fml::RefPtr<Element>& element) {
  StyleMap parsed_styles;
  CSSVariableMap css_var;
  if (!DecodeParsedStylesSectionInternal(parsed_styles, css_var)) {
    return false;
  }
  element->SetParsedStyles(std::move(parsed_styles), std::move(css_var));
  return true;
}

bool ElementBinaryReader::DecodeElementChildrenSection(
    fml::RefPtr<Element>& element, ElementManager* manager,
    TemplateAssembler* tasm, int64_t parent_component_id) {
  DECODE_COMPACT_U32(size);
  for (size_t i = 0; i < size; ++i) {
    fml::RefPtr<Element> child;
    if (!DecodeElementRecursively(child, manager, tasm, parent_component_id)) {
      return false;
    }
    element->InsertNode(child);
  }
  return true;
}

bool ElementBinaryReader::ConstructElement(ElementSectionEnum section_type,
                                           fml::RefPtr<Element>& element,
                                           ElementManager* manager,
                                           TemplateAssembler* tasm,
                                           int64_t parent_component_id) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_BINARY_READER_CONSTRUCT_ELEMENT);
  if (section_type == ElementSectionEnum::ELEMENT_TAG_ENUM) {
    DECODE_U8(tag_enum);
    ElementBuiltInTagEnum tag = static_cast<ElementBuiltInTagEnum>(tag_enum);
    if (tag == ELEMENT_EMPTY) {
      NOTREACHED();
    }
    element = manager->CreateFiberElement(tag);
    if (element->is_component() || element->is_page()) {
      element->set_style_sheet_manager(
          tasm->style_sheet_manager(DEFAULT_ENTRY_NAME));
    }
    if (element->is_list()) {
      static_cast<ListElement*>(element.get())->set_tasm(tasm);
    }
    // Since the page element sets its parent component ID to its own impl ID at
    // the time of construction, there is no need to set it again here.
    if (tag != ELEMENT_PAGE) {
      element->SetParentComponentUniqueIdForFiber(parent_component_id);
    }
  } else if (static_cast<ElementSectionEnum>(section_type) ==
             ElementSectionEnum::ELEMENT_TAG_STR) {
    DECODE_STR(str_tag);
    element = manager->CreateFiberNode(str_tag);
    element->SetParentComponentUniqueIdForFiber(parent_component_id);
  }

  EXEC_EXPR_FOR_INSPECTOR(manager->PrepareNodeForInspector(element.get()));
  EXEC_EXPR_FOR_INSPECTOR(
      manager->CheckAndProcessSlotForInspector(element.get()));
  EXEC_EXPR_FOR_INSPECTOR(
      manager->OnElementNodeAddedForInspector(element.get()));
  return true;
}

std::unique_ptr<ElementBinaryReader>
ElementBinaryReader::DeriveElementBinaryReader() {
  return std::make_unique<ElementBinaryReader>(
      stream_->DeriveInputStream(), GetStringList(), compile_options_,
      element_templates_router(), parsed_styles_router());
}

// These are the APIs used for decoding data and return element infos:
// Lazy decode. Only decode templates router. The
// decoding of the template waits until it is actually needed.
bool ElementBinaryReader::DecodeElementTemplatesRouter() {
  // Decode templates router
  if (!DecodeOrderedStringKeyRouter(element_templates_router_)) {
    return false;
  }
  return true;
}

// Lazy decode. Only decode parsed styles router. The
// decoding of the styles waits until it is actually needed.
bool ElementBinaryReader::DecodeParsedStylesRouter() {
  // Decode parsed styles router
  if (!DecodeStringKeyRouter(string_key_parsed_styles_router_)) {
    return false;
  }
  return true;
}

std::shared_ptr<ElementTemplateInfo>
ElementBinaryReader::DecodeTemplatesInfoWithKey(const std::string& key) {
  // 1. Get templates offset info and seek to the start position of template
  // info.
  const auto& router = element_templates_router();
  const auto& iter = router.start_offsets_.find(key);
  if (iter == router.start_offsets_.end()) {
    auto info = std::make_shared<ElementTemplateInfo>();
    info->key_ = key;
    return info;
  }
  return DecodeTemplatesInfoAtOffset(key,
                                     router.descriptor_offset_ + iter->second);
}

std::shared_ptr<ElementTemplateInfo>
ElementBinaryReader::DecodeTemplatesInfoAtOffset(const std::string& key,
                                                 uint32_t start) {
  std::shared_ptr<ElementTemplateInfo> info =
      std::make_shared<ElementTemplateInfo>();
  info->key_ = key;
  stream_->Seek(start);

  // 2. Decode templates
  DecodeTemplates(*info);

  return info;
}

bool ElementBinaryReader::DecodeTemplates(ElementTemplateInfo& info) {
  // 1. Decode array size
  DECODE_COMPACT_U32(size);
  info.elements_.reserve(size);
  for (uint32_t index = 0; index < size; ++index) {
    if (!DecodeElementRecursively(info.elements_.emplace_back())) {
      return false;
    }
  }
  info.exist_ = true;
  return true;
}

bool ElementBinaryReader::DecodeElementRecursively(ElementInfo& info) {
  // 1. Decode children section offset
  DECODE_U32(children_section_offset);
  children_section_offset += Offset();

  // 2. Decode all sections
  bool done = false;
  while (!done) {
    DECODE_U8(section_type);
    switch (static_cast<ElementSectionEnum>(section_type)) {
      case ElementSectionEnum::ELEMENT_CONSTRUCTION_INFO:
        if (!DecodeConstructionInfoSection()) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_TAG_ENUM:
        if (!DecodeEnumTagSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_TAG_STR:
        if (!DecodeStrTagSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_BUILTIN_ATTRIBUTE:
        if (!DecodeBuiltinAttributesSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_ATTRIBUTE_ARRAY:
        if (!DecodeAttributesArraySection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_SLOT_INDEX:
        if (!DecodeSlotElementIndexSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_ID_SELECTOR:
        if (!DecodeIDSelectorSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_STYLES:
        if (!DecodeInlineStylesSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_CLASS:
        if (!DecodeClassesSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_EVENTS:
        if (!DecodeEventsSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_ATTRIBUTES:
        if (!DecodeAttributesSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_DATA_SET:
        if (!DecodeDatasetSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_PARSED_STYLES_KEY:
        if (!DecodeParsedStyleStringKeySection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_PARSED_STYLES:
        if (!DecodeParsedStylesSection(info)) {
          return false;
        }
        break;

      case ElementSectionEnum::ELEMENT_CHILDREN:
        if (!DecodeElementChildrenSection(info)) {
          return false;
        }
        // Children section is the last section, we need to break out this while
        // loop.
        done = true;
        break;

      default:
        // This implies that we've encountered an unrecognizable section.
        // Therefore, we skip these unrecognizable sections and directly seek to
        // the last section: the children section.
        Seek(children_section_offset);
        break;
    }
  }
  return true;
}

bool ElementBinaryReader::DecodeBuiltinAttributesSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  info.builtin_attrs_.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_VALUE_INTO(
        info.builtin_attrs_[static_cast<ElementBuiltInAttributeEnum>(key)]);
  }
  return true;
}

bool ElementBinaryReader::DecodeAttributesArraySection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  TemplateAttributes::AttributeArray attributes;
  attributes.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    Attribute attr;
    DECODE_COMPACT_U32(type);
    attr.type_ = static_cast<AttributeBindingType>(type);

    DECODE_STR_INTO(attr.key_);

    if (attr.type_ == AttributeBindingType::ATTRIBUTE_BINDING_TYPE_STATIC) {
      DECODE_VALUE_INTO(attr.value_);
    } else {
      // Dynamic and spread entries point back to the corresponding attribute
      // slot in the template invocation payload.
      info.has_dynamic_template_attributes_ = true;
      DECODE_COMPACT_U32(index);
      attr.slot_index_ = static_cast<int32_t>(index);
      info.index_.emplace_back(attr.slot_index_);
    }

    attributes.emplace_back(std::move(attr));
  }
  info.attributes_ =
      std::make_shared<const TemplateAttributes>(std::move(attributes));
  return true;
}

bool ElementBinaryReader::DecodeSlotElementIndexSection(ElementInfo& info) {
  // Slot placeholders carry the mount-point index instead of resolving it from
  // tree position at runtime.
  DECODE_COMPACT_U32(index);
  info.slot_index_ = static_cast<int32_t>(index);
  return true;
}

bool ElementBinaryReader::DecodeIDSelectorSection(ElementInfo& info) {
  DECODE_STR_INTO(info.id_selector_);
  return true;
}

bool ElementBinaryReader::DecodeInlineStylesSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  info.inline_styles_.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_VALUE(style);
    if (style.IsString()) {
      info.inline_styles_.emplace(static_cast<CSSPropertyID>(key),
                                  style.String());
    }
  }
  return true;
}

bool ElementBinaryReader::DecodeClassesSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  info.class_selector_.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR_INTO(info.class_selector_.emplace_back());
  }
  return true;
}

bool ElementBinaryReader::DecodeEventsSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  info.events_.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_U8(type);
    ElementEventInfo event_info;
    DECODE_STR_INTO(event_info.name_);
    DECODE_STR_INTO(event_info.value_);
    const auto& event_string =
        GetEventStringType(static_cast<EventTypeEnum>(type));
    if (event_string.str().empty()) {
      return false;
    }
    event_info.type_ = event_string;
    info.events_.emplace_back(std::move(event_info));
  }
  return true;
}

bool ElementBinaryReader::DecodeAttributesSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  info.attrs_.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR(key);
    DECODE_VALUE_INTO(info.attrs_[std::move(key)]);
  }
  return true;
}

bool ElementBinaryReader::DecodeDatasetSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  auto table = lepus::Dictionary::Create();
  table->reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_STR(key);
    DECODE_VALUE_INTO(
        lepus::Dictionary::Unsafe::SetValueUniqueKey(*table, std::move(key)));
  }
  info.data_set_ = lepus::Value(table);
  return true;
}

bool ElementBinaryReader::DecodeParsedStylesSection(ElementInfo& info) {
  StyleMap parsed_styles;
  CSSVariableMap css_var;
  if (!DecodeParsedStylesSectionInternal(parsed_styles, css_var)) {
    return false;
  }
  info.parsed_styles_ = std::make_shared<ParsedStyles>(std::move(parsed_styles),
                                                       std::move(css_var));
  return true;
}

bool ElementBinaryReader::DecodeElementChildrenSection(ElementInfo& info) {
  DECODE_COMPACT_U32(size);
  for (size_t i = 0; i < size; ++i) {
    if (!DecodeElementRecursively(info.children_.emplace_back())) {
      return false;
    }
  }
  return true;
}

bool ElementBinaryReader::DecodeParsedStyleStringKeySection(ElementInfo& info) {
  // 1. Decode parsed styles key.
  DECODE_STDSTR(key);
  info.parsed_styles_ = GetParsedStyles(key);
  return true;
}

bool ElementBinaryReader::DecodeEnumTagSection(ElementInfo& info) {
  DECODE_U8(tag_enum);
  info.tag_enum_ = static_cast<ElementBuiltInTagEnum>(tag_enum);
  return true;
}

bool ElementBinaryReader::DecodeStrTagSection(ElementInfo& info) {
  DECODE_STR_INTO(info.tag_);
  return true;
}

// Common methods
bool ElementBinaryReader::DecodeParsedStylesSectionInternal(
    StyleMap& style_map, CSSVariableMap& css_var_map) {
  // 1. Decode parsed styles
  DECODE_COMPACT_U32(parsed_style_size);
  style_map.reserve(parsed_style_size);
  for (uint32_t i = 0; i < parsed_style_size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_CSS_VALUE_INTO(style_map[static_cast<CSSPropertyID>(key)]);
  }
  // 2. Decode css variable
  DECODE_COMPACT_U32(css_var_size);
  css_var_map.reserve(css_var_size);
  for (uint32_t i = 0; i < css_var_size; ++i) {
    DECODE_STR(key);
    DECODE_STR_INTO(css_var_map[std::move(key)]);
  }
  return true;
}

bool ElementBinaryReader::DecodeStringKeyRouter(StringKeyRouter& router) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_STRING_KEY_ROUTER);
  DECODE_COMPACT_U32(size);
  router.start_offsets_.reserve(size);
  for (size_t i = 0; i < size; ++i) {
    DECODE_STDSTR(key);
    DECODE_COMPACT_U32(start);
    router.start_offsets_.emplace(std::move(key), start);
  }
  router.descriptor_offset_ = static_cast<uint32_t>(stream_->offset());

  return true;
}

bool ElementBinaryReader::DecodeOrderedStringKeyRouter(
    OrderedStringKeyRouter& router) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_BINARY_READER_DECODE_ORDERED_STRING_KEY_ROUTER);
  DECODE_COMPACT_U32(size);
  router.Reserve(size);
  for (size_t i = 0; i < size; ++i) {
    DECODE_STDSTR(key);
    DECODE_COMPACT_U32(start);
    router.InsertOrAssign(std::move(key), start);
  }
  router.descriptor_offset_ = static_cast<uint32_t>(stream_->offset());

  return true;
}

bool ElementBinaryReader::DecodeConstructionInfoSection() {
  DECODE_COMPACT_U32(size);
  for (uint32_t i = 0; i < size; ++i) {
    DECODE_COMPACT_U32(key);
    DECODE_VALUE(value);
    // The construction info section is optional, and the current encoding stage
    // does not encode the construction info section. To ensure that future
    // encoded outputs with a construction info section can be correctly decoded
    // by the current SDK, the current SDK needs to implement the corresponding
    // decoding logic, but it does not need to consume the decoded results.
  }
  return true;
}

const std::shared_ptr<ParsedStyles>& ElementBinaryReader::GetParsedStyles(
    const std::string& key) {
  const auto& cache_iter = parsed_styles_cache_.find(key);
  if (cache_iter != parsed_styles_cache_.end()) {
    return cache_iter->second;
  }

  // Cache miss, try to decode parsed styles.
  std::shared_ptr<ParsedStyles> parsed_styles =
      std::make_shared<ParsedStyles>();
  const auto& router = parsed_styles_router();
  const auto& iter = router.start_offsets_.find(key);
  if (iter != router.start_offsets_.end()) {
    uint32_t temp_offset = static_cast<uint32_t>(Offset());
    Seek(router.descriptor_offset_ + iter->second);
    DecodeParsedStylesSectionInternal(parsed_styles->first,
                                      parsed_styles->second);
    Seek(temp_offset);
  } else {
    LOGE("Can not find the parsed styles with key: " << key);
  }
  auto res = parsed_styles_cache_.emplace(key, std::move(parsed_styles));
  return res.first->second;
}

}  // namespace tasm
}  // namespace lynx

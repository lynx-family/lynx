// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_TEMPLATE_BUNDLE_TEMPLATE_CODEC_BINARY_DECODER_LYNX_BINARY_BASE_CSS_READER_H_
#define CORE_TEMPLATE_BUNDLE_TEMPLATE_CODEC_BINARY_DECODER_LYNX_BINARY_BASE_CSS_READER_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/renderer/css/css_value.h"
#include "core/renderer/css/shared_css_fragment.h"
#include "core/renderer/simple_styling/style_object_decoder.h"
#include "core/runtime/lepus/base_binary_reader.h"
#include "core/template_bundle/template_codec/template_binary.h"

namespace lynx {
namespace tasm {

#define DECODE_CSS_VALUE(name) \
  tasm::CSSValue name;         \
  ERROR_UNLESS(DecodeCSSValue(&name))

#define DECODE_CSS_VALUE_INTO(value) ERROR_UNLESS(DecodeCSSValue(&(value)))

class CSSParseToken;
class CSSSheet;
struct CSSRoute;
struct StyleObjectRoute;

class LynxBinaryBaseCSSReader : public lepus::BaseBinaryReader,
                                public style::StyleObjectDecoder {
 public:
  LynxBinaryBaseCSSReader(std::unique_ptr<lepus::InputStream> stream)
      : lepus::BaseBinaryReader(std::move(stream)){};
  LynxBinaryBaseCSSReader(std::unique_ptr<lepus::InputStream> stream,
                          tasm::StringListVec string_list)
      : lepus::BaseBinaryReader(std::move(stream), std::move(string_list)) {}

  ~LynxBinaryBaseCSSReader() override = default;

  LynxBinaryBaseCSSReader(const LynxBinaryBaseCSSReader&) = delete;
  LynxBinaryBaseCSSReader& operator=(const LynxBinaryBaseCSSReader&) = delete;

  LynxBinaryBaseCSSReader(LynxBinaryBaseCSSReader&&) = default;
  LynxBinaryBaseCSSReader& operator=(LynxBinaryBaseCSSReader&&) = default;

  static bool EnableCssVariable(const CompileOptions& options);
  static bool EnableCssParser(const CompileOptions& options);
  static bool EnableCssVariableMultiDefaultValue(const CompileOptions& options);

  // Standalone CSS sections carry their own strings and use the consuming
  // page's inline variable setting.
  static std::shared_ptr<SharedCSSFragment> DecodeCustomSectionStyleSheet(
      const lepus::Value& content, const CompileOptions& options,
      bool enable_inline_variables, bool enable_pre_process_attributes);

  bool DecodeStyleObject(StyleMap& attr, const CSSRange& range) override;

  bool DecodeUtf8Str(base::String& result) override;
  bool DecodeUtf8Str(std::string* result) override;
  bool DecodeUtf8Str(lynx_value& result) override;

 protected:
  // Utils for decode css.
  bool DecodeCSSRoute(CSSRoute& css_router);
  bool DecodeCSSFragment(SharedCSSFragment* fragment, size_t descriptor_end);
  bool DecodeCSSParseToken(CSSParseToken*);
  bool DecodeCSSKeyframesToken(CSSKeyframesToken*);
  bool DecodeCSSSheet(CSSSheet* parent, CSSSheet* sheet);
  bool DecodeCSSAttributes(CSSParseToken* token);
  bool DecodeCSSAttributes(StyleMap&, RawStyleMap&, const CSSParserConfigs&);
  bool DecodeCSSKeyframesCustomProperty(CustomPropertiesMap&);
  bool DecodeCSSStyleVariables(CSSVariableMap& style_variables);
  bool DecodeCSSKeyframesMap(CSSKeyframesContent*, CSSRawKeyframesContent*,
                             const CSSParserConfigs&);
  bool DecodeCSSKeyframesCustomPropertyContent(
      CSSKeyframesCustomPropertyContent*);
  bool DecodeCSSFontFaceToken(CSSFontFaceRule* token);
  bool DecodeCSSSelector(css::LynxCSSSelector* selector);

  bool DecodeCSSRules(SharedCSSFragment* fragment);
  bool DecodeCSSStyleRule(SharedCSSFragment* fragment,
                          const CSSParserConfigs& parser_config);
  bool DecodeStyleRuleData(SharedCSSFragment* fragment,
                           const CSSParserConfigs& parser_config,
                           fml::RefPtr<css::StyleRule>* out_rule);
  bool DecodeCSSConditionRule(SharedCSSFragment* fragment,
                              const CSSParserConfigs& parser_config,
                              uint8_t rule_type);
  bool DecodeConditionRuleData(SharedCSSFragment* fragment,
                               const CSSParserConfigs& parser_config,
                               uint8_t rule_type,
                               fml::RefPtr<css::ConditionRule>* out_rule,
                               css::CascadeLayer* layer = nullptr);
  bool DecodeCSSKeyframesRule(SharedCSSFragment* fragment,
                              const CSSParserConfigs& parser_config);
  bool DecodeKeyframesRuleData(const CSSParserConfigs& parser_config,
                               base::String* out_name,
                               fml::RefPtr<CSSKeyframesToken>* out_token);
  bool DecodeCSSFontFaceRule(SharedCSSFragment* fragment);
  bool DecodeFontFaceRuleData(
      std::string* out_family,
      std::vector<std::shared_ptr<CSSFontFaceRule>>* out_tokens);

  bool DecodeCSSLayerRule(SharedCSSFragment* fragment,
                          const CSSParserConfigs& parser_config,
                          uint8_t rule_type,
                          css::CascadeLayer* parent_layer = nullptr);

  bool DecodeCSSValue(tasm::CSSValue*);
  bool DecodeCSSValue(tasm::CSSValue* result, bool enable_css_parser,
                      bool enable_css_variable,
                      bool enable_css_variable_multi_default_value);

  bool GetEnableNewImportRule();

  bool DecodeStyleObjectRoute(StyleObjectRoute& style_object_route);
  bool DecodeCSSAttributes(StyleMap& attr, uint32_t size);

 protected:
  Range css_section_range_;
  Range style_objects_section_range_;

  bool enable_css_font_face_extension_{false};
  bool enable_css_variable_{false};
  bool enable_css_parser_{false};
  bool enable_css_variable_multi_default_value_{false};
  std::string absetting_disable_css_lazy_decode_;
  bool enable_pre_process_attributes_{false};
  bool enable_css_inline_variables_{false};
  bool decode_string_directly_{false};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_TEMPLATE_BUNDLE_TEMPLATE_CODEC_BINARY_DECODER_LYNX_BINARY_BASE_CSS_READER_H_

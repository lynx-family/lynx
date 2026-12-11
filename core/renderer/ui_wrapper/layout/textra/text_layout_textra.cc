// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/layout/textra/text_layout_textra.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/string/string_utils.h"
#include "base/include/string/unicode_decode_utils.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/text_attributes.h"
#include "core/renderer/dom/attribute_holder.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/text_props.h"
#include "core/renderer/starlight/types/layout_constraints.h"
#include "core/renderer/ui_wrapper/layout/textra/text_layout_api.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx {
namespace tasm {

namespace {

// TODO(linxiaosong): TextLayoutAPI is created by platform TextService, so the
// ideal final shape is to route destruction through the same service boundary.
// For now Textra performs the final destroy to keep teardown ordering correct:
// ParagraphBuilder/Paragraph state must be released before the API goes away.
void DestroyTextLayoutAPI(text::TextLayoutAPI* api) { delete api; }

// Resolve center lengths before passing the cloned payload to TextService.
void ComputeRadialGradientCenter(const lepus::Value& gradient_data,
                                 const CssMeasureContext& context,
                                 const CSSParserConfigs& configs) {
  auto shape = gradient_data.Array()->get(0).Array();
  for (size_t index : {2u, 4u}) {
    auto pattern = shape->get(index).Number();
    if (pattern >= static_cast<int>(starlight::BackgroundPositionType::kTop))
      continue;
    const auto length = starlight::CSSStyleUtils::ToLength(
                            CSSValue(shape->get(index + 1),
                                     static_cast<CSSValuePattern>(pattern)),
                            context, configs)
                            .first;
    if (length.IsUnit()) {
      shape->set(index,
                 lepus::Value(static_cast<int>(CSSValuePattern::NUMBER)));
      shape->set(index + 1, lepus::Value(length.GetRawValue()));
    }
  }
}

std::vector<float> AutoFontSizePresetSizesToVector(
    const base::InlineVector<float, 6>& preset_sizes) {
  return {preset_sizes.begin(), preset_sizes.end()};
}

std::vector<text::AutoFontSizeLineRange> AutoFontSizeLineRangesToVector(
    const std::vector<starlight::AutoFontSizeLineRange>& line_ranges) {
  std::vector<text::AutoFontSizeLineRange> result;
  result.reserve(line_ranges.size());
  for (const auto& range : line_ranges) {
    result.push_back(
        {range.start_line, range.end_line, range.min_size, range.max_size});
  }
  return result;
}

uint32_t GetTextEventTargetMask(const base::String& event_name) {
  const auto& name = event_name.str();
  if (name == "tap") {
    return text::kTextEventTargetTap;
  }
  if (name == "click") {
    return text::kTextEventTargetClick;
  }
  if (name == "longpress") {
    return text::kTextEventTargetLongPress;
  }
  if (name == "touchstart") {
    return text::kTextEventTargetTouchStart;
  }
  if (name == "touchmove") {
    return text::kTextEventTargetTouchMove;
  }
  if (name == "touchend") {
    return text::kTextEventTargetTouchEnd;
  }
  if (name == "touchcancel") {
    return text::kTextEventTargetTouchCancel;
  }
  return 0;
}

void AppendTextEventTargetMask(const EventMap& event_map, uint32_t& mask) {
  for (const auto& event : event_map) {
    mask |= GetTextEventTargetMask(event.first);
  }
}

text::EventTargetInfo BuildTextEventTargetInfo(Element* element,
                                               bool is_inline_view) {
  text::EventTargetInfo target;
  if (!element) {
    return target;
  }
  target.sign = element->impl_id();
  target.is_inline_view = is_inline_view;
  AppendTextEventTargetMask(element->event_map(), target.event_mask);
  AppendTextEventTargetMask(element->lepus_event_map(), target.event_mask);
  AppendTextEventTargetMask(element->global_bind_event_map(),
                            target.event_mask);
  return target;
}

bool PushEventTargetIfNeeded(text::ParagraphBuilder* paragraph_builder,
                             Element* element) {
  auto event_target = BuildTextEventTargetInfo(element, false);
  if (!event_target.IsValid()) {
    return false;
  }
  paragraph_builder->PushEventTarget(event_target);
  return true;
}

bool IsInlineTruncationElement(Element* element) {
  if (element == nullptr) {
    return false;
  }
  const auto& tag = element->GetTag();
  return tag.IsEqual("inline-truncation") || tag.IsEqual("x-inline-truncation");
}

bool IsInlineTextElement(Element* element) {
  if (element == nullptr) {
    return false;
  }
  const auto& tag = element->GetTag();
  return tag.IsEqual("inline-text") || tag.IsEqual("x-inline-text");
}

CSSIDBitset CreateTextStylePropertyBits(Element* element) {
  CSSIDBitset property_bits;
  if (element == nullptr) {
    return property_bits;
  }
  for (const auto& style : element->GetParsedStylesMap()) {
    property_bits.Set(style.first);
  }
  return property_bits;
}

base::String GetRawTextContent(Element* element) {
  if (element == nullptr) {
    return base::String();
  }
  auto* data_model = element->data_model();
  if (data_model == nullptr) {
    return base::String();
  }
  BASE_STATIC_STRING_DECL(kTextAttr, "text");
  auto& attributes = data_model->attributes();
  auto it = attributes.find(kTextAttr);
  if (it == attributes.end()) {
    return base::String();
  }
  return it->second.String();
}

// Inline descendants require region layout even when they add no text run.
int CountPlainTextRuns(Element* element, int count) {
  for (auto* child = element->first_render_child(); child;
       child = child->next_render_sibling()) {
    if (child->is_raw_text()) {
      count += !static_cast<RawTextElement*>(child)->content().empty();
    } else if (child->GetTag().IsEqual(RawTextElement::kRawTextTag)) {
      count += !GetRawTextContent(child).empty();
    } else if (child->is_text() || IsInlineTextElement(child) ||
               IsInlineTruncationElement(child) || child->is_image() ||
               child->is_view()) {
      return 2;
    } else if (child->is_wrapper()) {
      count = CountPlainTextRuns(child, count);
    }
    if (count > 1) return 2;
  }
  return count;
}

std::string DecodeTextContent(const base::String& text) {
  return base::UnicodeDecodeUtils::Decode(
      std::string_view(text.c_str(), text.length()));
}

class TextraInlineView : public text::InlineView {
 public:
  explicit TextraInlineView(Element* child) : child_(child) {}
  ~TextraInlineView() override = default;
  text::MeasureResult Measure(const text::MeasureParams& params) override {
    auto* slnode = child_->slnode();
    if (slnode == nullptr) {
      return {};
    }

    starlight::Constraints constraints;
    constraints[starlight::kHorizontal] = starlight::OneSideConstraint(
        params.width, static_cast<SLMeasureMode>(params.width_mode));
    constraints[starlight::kVertical] = starlight::OneSideConstraint(
        params.height, static_cast<SLMeasureMode>(params.height_mode));

    FloatSize size = slnode->UpdateMeasureByPlatform(constraints, true);
    return {size.width_, size.height_, size.baseline_};
  }
  void Align(float x, float y) override {
    if (truncation_ != nullptr && truncation_->slnode() != nullptr) {
      truncation_->slnode()->MarkDirty();
    }
    auto* slnode = child_->slnode();
    if (slnode == nullptr) {
      return;
    }
    slnode->AlignmentByPlatform(y, x);
  }

  void HideView() override {
    auto* slnode = child_->slnode();
    if (slnode == nullptr) {
      return;
    }
    slnode->LayoutDisplayNone();
  }

  void SetTruncation(Element* truncation) { truncation_ = truncation; }

 private:
  Element* child_{nullptr};
  Element* truncation_{nullptr};
};

class TextraParagraphListener : public text::ParagraphListener {
 public:
  explicit TextraParagraphListener(Element* element) : element_(element) {}
  ~TextraParagraphListener() override = default;
  void MarkParagraphDirty() override {
    if (element_) {
      element_->MarkLayoutDirty();
    }
  }

 private:
  Element* element_;
};

}  // namespace

TextLayoutTextra::TextLayoutTextra(intptr_t api)
    : api_(reinterpret_cast<text::TextLayoutAPI*>(api)) {}

TextLayoutTextra::~TextLayoutTextra() {
  if (!api_) {
    return;
  }

  if (paragraph_builder_ != nullptr) {
    api_->DestroyParagraphBuilder(paragraph_builder_);
    paragraph_builder_ = nullptr;
  }

  while (!paragraphs_.empty()) {
    DestroyParagraph(paragraphs_.begin()->first);
  }

  paragraph_listeners_.clear();
  // Destroy the API only after all paragraph-related state is gone.
  DestroyTextLayoutAPI(api_);
  api_ = nullptr;
}

void TextLayoutTextra::ApplyTextStyle(TextElement* text_element) {
  ApplyTextStyle(static_cast<Element*>(text_element),
                 text_element->property_bits());
}

void TextLayoutTextra::ApplyTextStyle(Element* element,
                                      const CSSIDBitset& property_bits) {
  if (element == nullptr || paragraph_builder_ == nullptr) {
    return;
  }
  auto* computed_css_style = element->computed_css_style();
  if (computed_css_style == nullptr) {
    return;
  }

  // process font-size by default
  float font_size = static_cast<float>(computed_css_style->GetFontSize());
  paragraph_builder_->SetTextStyle(kTextPropFontSize, &(font_size),
                                   sizeof(float));

  const auto& background_data = computed_css_style->GetBackgroundData();
  if (background_data && element->is_inline_element()) {
    int color = static_cast<int>(background_data->color);
    paragraph_builder_->SetTextStyle(kTextPropBackGroundColor, &(color),
                                     sizeof(int));
  }

  auto& text_attributes = computed_css_style->GetTextAttributes();
  if (text_attributes.has_value()) {
    for (CSSPropertyID id : property_bits) {
      switch (id) {
        case kPropertyIDFontWeight: {
          int fontWeight = static_cast<int>(text_attributes->font_weight);
          paragraph_builder_->SetTextStyle(kTextPropFontWeight, &(fontWeight),
                                           sizeof(int));
          break;
        }
        case kPropertyIDColor: {
          if (text_attributes->text_gradient.has_value() &&
              text_attributes->text_gradient->IsArray()) {
            auto gradient =
                lepus::Value::Clone(*text_attributes->text_gradient);
            if (gradient.Array()->size() < 2 ||
                !gradient.Array()->get(0).IsNumber() ||
                !gradient.Array()->get(1).IsArray()) {
              break;
            }
            auto type = static_cast<starlight::BackgroundImageType>(
                gradient.Array()->get(0).Number());
            auto data = gradient.Array()->get(1);
            TextPropertyKeyID key = kTextPropEnd;
            switch (type) {
              case starlight::BackgroundImageType::kLinearGradient:
                key = kPropColorLinearGradient;
                break;
              case starlight::BackgroundImageType::kRadialGradient:
                if (data.Array()->size() < 3 ||
                    !data.Array()->get(0).IsArray() ||
                    data.Array()->get(0).Array()->size() < 6) {
                  break;
                }
                if (data.Array()->get(0).Array()->get(1).Number() ==
                        static_cast<int>(
                            starlight::RadialGradientSizeType::kLength) &&
                    data.Array()->get(0).Array()->size() < 10) {
                  break;
                }
                starlight::CSSStyleUtils::ComputeRadialGradient(
                    data, computed_css_style->GetMeasureContext(),
                    element->element_manager()->GetCSSParserConfigs());
                ComputeRadialGradientCenter(
                    data, computed_css_style->GetMeasureContext(),
                    element->element_manager()->GetCSSParserConfigs());
                key = kPropColorRadialGradient;
                break;
              case starlight::BackgroundImageType::kConicGradient:
                if (data.Array()->size() < 4 ||
                    !data.Array()->get(1).IsArray() ||
                    data.Array()->get(1).Array()->size() < 4) {
                  break;
                }
                starlight::CSSStyleUtils::ComputeConicGradient(
                    data, computed_css_style->GetMeasureContext(),
                    element->element_manager()->GetCSSParserConfigs());
                key = kPropColorConicGradient;
                break;
              default:
                break;
            }
            if (key != kTextPropEnd) {
              pub::ValueImplLepus payload(std::move(data));
              paragraph_builder_->SetTextStyle(
                  key, static_cast<pub::Value*>(&payload), sizeof(pub::Value*));
            }
          } else {
            int color = static_cast<int>(
                text_attributes->color.has_value()
                    ? *text_attributes->color
                    : starlight::DefaultColor::DEFAULT_TEXT_COLOR);
            paragraph_builder_->SetTextStyle(kTextPropColor, &(color),
                                             sizeof(int));
          }
          break;
        }
        case kPropertyIDTextShadow: {
          // TODO: text shadow
          break;
        }
        case kPropertyIDFontStyle: {
          int font_style = static_cast<int>(text_attributes->font_style);
          paragraph_builder_->SetTextStyle(kTextPropFontStyle, &(font_style),
                                           sizeof(int));
          break;
        }
        case kPropertyIDFontFeatureSettings: {
          const auto& settings = text_attributes->font_feature_settings;
          // A removed declaration inherits the current run style. An explicit
          // normal has an empty array and clears the inherited features.
          if (!settings) break;
          std::vector<text::FontFeature> features;
          features.reserve(settings->size() / 2);
          for (size_t i = 0; i + 1 < settings->size(); i += 2) {
            const auto& tag = settings->get(i).StdString();
            const auto value = settings->get(i + 1).Int32();
            if (tag.size() != 4 || value < 0) continue;
            auto existing = std::find_if(
                features.begin(), features.end(), [&](const auto& feature) {
                  return std::memcmp(feature.tag, tag.data(), 4) == 0;
                });
            if (existing != features.end()) {
              existing->value = value;
            } else {
              auto& feature = features.emplace_back();
              std::memcpy(feature.tag, tag.data(), sizeof(feature.tag));
              feature.value = value;
            }
          }
          paragraph_builder_->SetTextStyle(
              kTextPropFontFeatureSettings, features.data(),
              features.size() * sizeof(text::FontFeature));
          break;
        }
        case kPropertyIDFontVariationSettings: {
          std::string settings;
          const auto& axes = text_attributes->font_variation_settings;
          for (size_t i = 0; axes && i + 1 < axes->size(); i += 2) {
            if (!settings.empty()) {
              settings += ",";
            }
            settings += "'" + axes->get(i).String().str() + "' " +
                        base::StringConvertHelper::DoubleToString(
                            axes->get(i + 1).Number());
          }
          paragraph_builder_->SetTextStyle(kTextPropFontVariationSettings,
                                           settings.data(), settings.size());
          break;
        }
        case kPropertyIDFontFamily: {
          auto family = text_attributes->font_family;
          paragraph_builder_->SetTextStyle(kTextPropFontFamily,
                                           const_cast<char*>(family.c_str()),
                                           family.length());
          EnsureParagraphListener(element);
          break;
        }
        case kPropertyIDLetterSpacing: {
          float letter_spacing = text_attributes->letter_spacing;
          paragraph_builder_->SetTextStyle(kTextPropLetterSpacing,
                                           &(letter_spacing), sizeof(float));
          break;
        }
        case kPropertyIDWordBreak: {
          int word_break = static_cast<int>(text_attributes->word_break);
          paragraph_builder_->SetTextStyle(kTextPropWordBreak, &word_break,
                                           sizeof(int));
          break;
        }
        case kPropertyIDTextDecoration: {
          //[type,style,color]
          int decoration[3] = {0};

          if (text_attributes->underline_decoration) {
            decoration[0] = 1;  // 1 indicate is underline
          }
          if (text_attributes->line_through_decoration) {
            decoration[0] = 2;
          }

          decoration[1] =
              static_cast<int>(text_attributes->text_decoration_style);

          if (text_attributes->text_decoration_color.has_value() &&
              text_attributes->text_decoration_color != 0) {
            decoration[2] =
                static_cast<int>(*text_attributes->text_decoration_color);
          }
          paragraph_builder_->SetTextStyle(kTextPropTextDecoration,
                                           &(decoration), sizeof(int) * 3);
          if (text_attributes->text_decoration_thickness.has_value()) {
            float thickness = *text_attributes->text_decoration_thickness;
            paragraph_builder_->SetTextStyle(kTextPropTextDecorationThickness,
                                             &(thickness), sizeof(float));
          }
          break;
        }
        case kPropertyIDTextDecorationThickness: {
          float thickness =
              text_attributes->text_decoration_thickness.value_or(0.f);
          paragraph_builder_->SetTextStyle(kTextPropTextDecorationThickness,
                                           &(thickness), sizeof(float));
          break;
        }
        case kPropertyIDXTextDecorationWidth: {
          float width = text_attributes->text_decoration_width.value_or(0.f);
          paragraph_builder_->SetTextStyle(kTextPropTextDecorationWidth,
                                           &(width), sizeof(float));
          break;
        }
        case kPropertyIDXTextDecorationGap: {
          float gap = text_attributes->text_decoration_gap.value_or(0.f);
          paragraph_builder_->SetTextStyle(kTextPropTextDecorationGap, &(gap),
                                           sizeof(float));
          break;
        }
        default:
          break;
      }
    }
  }
}

void TextLayoutTextra::ApplyParagraphStyle(TextElement* text_element) {
  const CSSIDBitset& props_set = text_element->property_bits();
  TextProps* text_props = text_element->text_props();
  auto* computed_css_style = text_element->computed_css_style();
  const auto& text_attributes = computed_css_style->GetTextAttributes();
  if (text_attributes.has_value() &&
      text_attributes->white_space == starlight::WhiteSpaceType::kNowrap &&
      text_attributes->text_overflow == starlight::TextOverflowType::kClip &&
      !text_element->HasTextSelection() &&
      CountPlainTextRuns(text_element, !text_element->content().empty()) == 1) {
    bool single_line = true;
    paragraph_builder_->SetParagraphStyle(kTextPropSingleLineLayout,
                                          &single_line, sizeof(single_line));
  }
  if (text_props) {
    if (text_props->text_max_line) {
      auto text_max_line = *text_props->text_max_line;
      paragraph_builder_->SetParagraphStyle(kTextPropTextMaxLine,
                                            &(text_max_line), sizeof(int));
    }
    auto& rules = text_props->punctuation_trim_rules;
    if (!rules.empty()) {
      paragraph_builder_->SetParagraphStyle(
          kTextPropPunctuationTrimRule, rules.data(),
          rules.size() * sizeof(PunctuationTrimRule));
    }
    if (text_props->line_height_alignment) {
      uint32_t alignment = *text_props->line_height_alignment;
      paragraph_builder_->SetParagraphStyle(kTextPropLineHeightAlignment,
                                            &alignment, sizeof(alignment));
    }
    if (text_props->line_height_trim) {
      uint32_t trim = *text_props->line_height_trim;
      paragraph_builder_->SetParagraphStyle(kTextPropLineHeightTrim, &trim,
                                            sizeof(trim));
    }
    if (text_props->line_height_mode) {
      uint32_t mode = *text_props->line_height_mode;
      paragraph_builder_->SetParagraphStyle(kTextPropLineHeightMode, &mode,
                                            sizeof(mode));
    }
  }
  if (props_set.Has(kPropertyIDTextOverflow)) {
    auto text_overflow = static_cast<int>(text_attributes->text_overflow);
    paragraph_builder_->SetParagraphStyle(kTextPropTextOverflow,
                                          &(text_overflow), sizeof(int));
  }
  if (props_set.Has(kPropertyIDLineHeight)) {
    // Match the undefined-value boundary of the legacy iOS text path.
    constexpr float kUndefinedLineHeightThreshold = 1e9f;
    float line_height = text_attributes->computed_line_height;
    if (line_height >= 0 && line_height < kUndefinedLineHeightThreshold) {
      paragraph_builder_->SetParagraphStyle(kTextPropLineHeight, &(line_height),
                                            sizeof(float));
    }
  }
  if (props_set.Has(kPropertyIDWhiteSpace)) {
    auto white_space = static_cast<int>(text_attributes->white_space);
    paragraph_builder_->SetParagraphStyle(kTextPropWhiteSpace, &(white_space),
                                          sizeof(int));
  }
  if (props_set.Has(kPropertyIDTextAlign)) {
    auto text_align = static_cast<int>(text_attributes->text_align);
    paragraph_builder_->SetParagraphStyle(kTextPropTextAlign, &(text_align),
                                          sizeof(int));
  }
  if (props_set.Has(kPropertyIDTextSpacingTrim)) {
    auto text_spacing_trim =
        static_cast<int>(text_attributes->text_spacing_trim);
    paragraph_builder_->SetParagraphStyle(kTextPropTextSpacingTrim,
                                          &text_spacing_trim, sizeof(int));
  }
  if (props_set.Has(kPropertyIDXAutoFontSize)) {
    text::AutoFontSize auto_font_size{
        text_attributes->is_auto_font_size,
        text_attributes->auto_font_size_min_size,
        text_attributes->auto_font_size_max_size,
        text_attributes->auto_font_size_step_granularity};
    paragraph_builder_->SetParagraphStyle(
        kTextPropAutoFontSize, &(auto_font_size), sizeof(text::AutoFontSize));
  }
  if (props_set.Has(kPropertyIDXAutoFontSizePresetSizes)) {
    auto preset_sizes = text_attributes->auto_font_size_preset_sizes
                            ? AutoFontSizePresetSizesToVector(
                                  *text_attributes->auto_font_size_preset_sizes)
                            : std::vector<float>();
    paragraph_builder_->SetParagraphStyle(kTextPropAutoFontSizePresetSizes,
                                          preset_sizes.data(),
                                          preset_sizes.size() * sizeof(float));
  }
  if (props_set.Has(kPropertyIDXAutoFontSizeLineRanges)) {
    auto line_ranges = text_attributes->auto_font_size_line_ranges
                           ? AutoFontSizeLineRangesToVector(
                                 *text_attributes->auto_font_size_line_ranges)
                           : std::vector<text::AutoFontSizeLineRange>();
    paragraph_builder_->SetParagraphStyle(
        kTextPropAutoFontSizeLineRanges, line_ranges.data(),
        line_ranges.size() * sizeof(text::AutoFontSizeLineRange));
  }
}

void TextLayoutTextra::BuildParagraphRecursively(Element* element,
                                                 bool& has_inline_view) {
  if (element->is_text()) {
    // no raw-text case
    TextElement* text_element = static_cast<TextElement*>(element);
    ApplyTextStyle(text_element);
    if (!element->is_inline_element()) {
      // The paragraph element is the outermost text element, so its style is
      // the default style of the paragraph.
      paragraph_builder_->SetParagraphDefaultStyle();
    }
    auto element_content = text_element->content();
    if (!element_content.empty()) {
      std::string decoded_content = DecodeTextContent(element_content);
      paragraph_builder_->AddText(decoded_content.c_str(),
                                  decoded_content.length());
      text_position_ += static_cast<int32_t>(
          base::SizeOfUtf8(decoded_content.c_str(), decoded_content.length()));
    }
  } else if (IsInlineTextElement(element)) {
    ApplyTextStyle(element, CreateTextStylePropertyBits(element));
  }

  for (auto* child = element->first_render_child(); child;
       child = child->next_render_sibling()) {
    ProcessChildStyleAndProps(child, has_inline_view);
  }
}

void TextLayoutTextra::HandleInlineImageProps(Element* element) {
  text::ImageProps props{};
  auto* image_element = static_cast<ImageElement*>(element);
  float width = starlight::NLengthToFakeLayoutUnit(
                    image_element->slnode()->GetCSSStyle()->GetWidth())
                    .ClampIndefiniteToZero()
                    .ToFloat();
  float height = starlight::NLengthToFakeLayoutUnit(
                     image_element->slnode()->GetCSSStyle()->GetHeight())
                     .ClampIndefiniteToZero()
                     .ToFloat();
  props.width = width;
  props.height = height;
  int margin_left = static_cast<int>(
      starlight::NLengthToFakeLayoutUnit(
          image_element->slnode()->GetCSSStyle()->GetMarginLeft())
          .ClampIndefiniteToZero()
          .ToFloat());
  int margin_top = static_cast<int>(
      starlight::NLengthToFakeLayoutUnit(
          image_element->slnode()->GetCSSStyle()->GetMarginTop())
          .ClampIndefiniteToZero()
          .ToFloat());
  int margin_right = static_cast<int>(
      starlight::NLengthToFakeLayoutUnit(
          image_element->slnode()->GetCSSStyle()->GetMarginRight())
          .ClampIndefiniteToZero()
          .ToFloat());
  int margin_bottom = static_cast<int>(
      starlight::NLengthToFakeLayoutUnit(
          image_element->slnode()->GetCSSStyle()->GetMarginBottom())
          .ClampIndefiniteToZero()
          .ToFloat());
  props.margin_left = margin_left;
  props.margin_top = margin_top;
  props.margin_right = margin_right;
  props.margin_bottom = margin_bottom;

  auto computed_css_style = image_element->computed_css_style();
  if (computed_css_style->HasBorderRadius()) {
    // only support: left,top,right,bottom border-radius for such mode
    const auto resolve_length =
        [](const starlight::NLength& length) -> std::pair<float, int> {
      float value = .0f;
      int type = 0;
      if (length.NumericLength().ContainsPercentage()) {
        value = static_cast<float>(length.NumericLength().GetPercentagePart() /
                                   100.f);
        type = static_cast<int>(starlight::PlatformLengthUnit::PERCENTAGE);
      } else if (length.NumericLength().ContainsFixedValue()) {
        value = static_cast<float>(length.NumericLength().GetFixedPart());
        type = static_cast<int>(starlight::PlatformLengthUnit::NUMBER);
      }
      return {value, type};
    };
    const auto top_left =
        resolve_length(computed_css_style->GetSimpleBorderTopLeftRadius());
    const auto& top_right =
        resolve_length(computed_css_style->GetSimpleBorderTopLeftRadius());
    const auto& bottom_left =
        resolve_length(computed_css_style->GetSimpleBorderTopLeftRadius());
    const auto& bottom_right =
        resolve_length(computed_css_style->GetSimpleBorderTopLeftRadius());
    props.radius.top_left = top_left.first;
    props.radius.top_left_type = top_left.second;
    props.radius.top_right = top_right.first;
    props.radius.top_right_type = top_right.second;
    props.radius.bottom_left = bottom_left.first;
    props.radius.bottom_left_type = bottom_left.second;
    props.radius.bottom_right = bottom_right.first;
    props.radius.bottom_right_type = bottom_right.second;
  }

  const auto& text_attributes =
      image_element->computed_css_style()->GetTextAttributes();
  if (text_attributes.has_value() &&
      text_attributes->vertical_align !=
          starlight::DefaultComputedStyle::DEFAULT_VERTICAL_ALIGN) {
    text::VerticalAlign align;
    align.vertical_align = static_cast<int>(text_attributes->vertical_align);
    align.vertical_align_length = text_attributes->vertical_align_length;
    paragraph_builder_->SetPlaceHolderStyle(kTextPropVerticalAlign, &align,
                                            sizeof(text::VerticalAlign));
  }

  paragraph_builder_->SetPlaceHolderStyle(kPropImageProps, &props,
                                          sizeof(text::ImageProps));
  paragraph_builder_->AddImage(image_element->src().c_str(),
                               image_element->src().length());
}

void TextLayoutTextra::HandleInlineViewProps(Element* element) {
  auto* child = element;
  auto inline_view = std::make_unique<TextraInlineView>(child);
  if (building_inline_truncation_) {
    inline_view->SetTruncation(truncation_);
  }
  const auto& text_attributes =
      child->computed_css_style()->GetTextAttributes();
  if (text_attributes.has_value() &&
      text_attributes->vertical_align !=
          starlight::DefaultComputedStyle::DEFAULT_VERTICAL_ALIGN) {
    text::VerticalAlign vertical_align;
    vertical_align.vertical_align =
        static_cast<int>(text_attributes->vertical_align);
    vertical_align.vertical_align_length =
        text_attributes->vertical_align_length;
    paragraph_builder_->SetPlaceHolderStyle(
        kTextPropVerticalAlign, &vertical_align, sizeof(text::VerticalAlign));
  }
  paragraph_builder_->AddInlineView(std::move(inline_view));
}

void TextLayoutTextra::ProcessChildStyleAndProps(Element* element,
                                                 bool& has_inline_view) {
  auto* child = element;
  if (!building_inline_truncation_ && IsInlineTruncationElement(child)) {
    // TODO: Implement separate truncation indexing and hit testing later.
    const int32_t start = text_position_;
    BuildInlineTruncation(child, has_inline_view);
    RecordTextEventTargetRange(child, start, text_position_);
    return;
  }

  if (child->is_raw_text()) {
    RawTextElement* rawText = static_cast<RawTextElement*>(child);
    std::string decoded_content = DecodeTextContent(rawText->content());
    paragraph_builder_->AddText(decoded_content.c_str(),
                                decoded_content.length());
    text_position_ += static_cast<int32_t>(
        base::SizeOfUtf8(decoded_content.c_str(), decoded_content.length()));
  } else if (child->GetTag().IsEqual(RawTextElement::kRawTextTag)) {
    auto content = GetRawTextContent(child);
    std::string decoded_content = DecodeTextContent(content);
    paragraph_builder_->AddText(decoded_content.c_str(),
                                decoded_content.length());
    text_position_ += static_cast<int32_t>(
        base::SizeOfUtf8(decoded_content.c_str(), decoded_content.length()));
  } else if (child->is_text() || IsInlineTextElement(child)) {
    // inline text
    const int32_t start = text_position_;
    paragraph_builder_->PushTextStyle();
    bool pushed_event_target =
        PushEventTargetIfNeeded(paragraph_builder_, child);
    BuildParagraphRecursively(child, has_inline_view);
    if (pushed_event_target) {
      paragraph_builder_->PopEventTarget();
    }
    paragraph_builder_->PopTextStyle();
    RecordTextEventTargetRange(child, start, text_position_);

  } else if (child->is_image() || child->is_view()) {
    const int32_t start = text_position_;
    paragraph_builder_->PushTextStyle();
    if (child->is_view() || !child->is_virtual()) {
      // On iOS TextService, inline images stay as standalone image nodes.
      // Treat them like inline views here so Textra measure/alignment drives
      // the platform image node instead of using the generic AddImage
      // placeholder path.
      paragraph_builder_->PushEventTarget(
          BuildTextEventTargetInfo(child, true));
      HandleInlineViewProps(child);
      paragraph_builder_->PopEventTarget();
      has_inline_view = true;
    } else {
      bool pushed_event_target =
          PushEventTargetIfNeeded(paragraph_builder_, child);
      HandleInlineImageProps(child);
      if (pushed_event_target) {
        paragraph_builder_->PopEventTarget();
      }
    }
    paragraph_builder_->PopTextStyle();
    ++text_position_;
    if (child->is_image() && child->is_virtual()) {
      RecordTextEventTargetRange(child, start, text_position_);
    }
  } else if (child->is_wrapper()) {
    for (auto* wrap_child = child->first_render_child(); wrap_child;
         wrap_child = wrap_child->next_render_sibling()) {
      ProcessChildStyleAndProps(wrap_child, has_inline_view);
    }
  }
}

void TextLayoutTextra::RecordTextEventTargetRange(Element* element,
                                                  int32_t start, int32_t end) {
  if (!element->EnableFragmentLayerRender() || start >= end ||
      !element->HasEventListener("tap")) {
    return;
  }
  building_event_target_ranges_.push_back({element->impl_id(), start, end});
}

void TextLayoutTextra::BuildInlineTruncation(Element* element,
                                             bool& has_inline_view) {
  if (paragraph_builder_ == nullptr || element == nullptr) {
    return;
  }

  bool previous_building_inline_truncation = building_inline_truncation_;
  building_inline_truncation_ = true;
  auto* previous_truncation = truncation_;
  truncation_ = element;
  paragraph_builder_->StartInlineTruncation();

  paragraph_builder_->PushTextStyle();
  ApplyTextStyle(element, CreateTextStylePropertyBits(element));
  paragraph_builder_->SetParagraphDefaultStyle();

  bool pushed_truncation_event_target =
      PushEventTargetIfNeeded(paragraph_builder_, element);

  bool truncation_has_inline_view = false;
  for (auto* child = element->first_render_child(); child;
       child = child->next_render_sibling()) {
    ProcessChildStyleAndProps(child, truncation_has_inline_view);
  }
  has_inline_view = has_inline_view || truncation_has_inline_view;
  // Inline truncation is virtual in the layout tree; keep it dirty so Fiber
  // traversal can reach the inline views measured by the truncation paragraph.
  if (element->slnode() != nullptr) {
    element->slnode()->MarkDirty();
  }

  if (pushed_truncation_event_target) {
    paragraph_builder_->PopEventTarget();
  }
  paragraph_builder_->PopTextStyle();
  paragraph_builder_->EndInlineTruncation();
  building_inline_truncation_ = previous_building_inline_truncation;
  truncation_ = previous_truncation;
}

LayoutResult TextLayoutTextra::Measure(Element* element, float width,
                                       int width_mode, float height,
                                       int height_mode) {
  return MeasureInternal(element, width, width_mode, height, height_mode,
                         /*publish_text_bundle=*/true)
      .value_or(LayoutResult{});
}

std::optional<LayoutResult> TextLayoutTextra::MeasureDetached(Element* element,
                                                              float width,
                                                              int width_mode,
                                                              float height,
                                                              int height_mode) {
  // Detached measurement only reports the size. The measured element never
  // reaches OnUpdateLayout(), so the platform renderer would never take over
  // a Page. DestroyDetached() releases only the Paragraph and listener without
  // touching the platform's published drawing resources.
  return MeasureInternal(element, width, width_mode, height, height_mode,
                         /*publish_text_bundle=*/false);
}

std::optional<LayoutResult> TextLayoutTextra::MeasureInternal(
    Element* element, float width, int width_mode, float height,
    int height_mode, bool publish_text_bundle) {
  if (!api_ || !element || !element->is_text()) {
    return std::nullopt;
  }
  auto paragraph_iter = paragraphs_.find(element->impl_id());
  if (paragraph_iter == paragraphs_.end() || !paragraph_iter->second) {
    return std::nullopt;
  }
  auto* paragraph = paragraph_iter->second;
  text::MeasureParams measure_param = {
      width, static_cast<text::LayoutMode>(width_mode), height,
      static_cast<text::LayoutMode>(height_mode)};
  text::MeasureResult result =
      api_->MeasureParagraph(paragraph, std::move(measure_param));

  if (publish_text_bundle) {
    // update text bundle
    auto* text_element = static_cast<TextElement*>(element);
    text::Page* page = api_->GetPage(paragraph);
    intptr_t bundle = reinterpret_cast<intptr_t>(page);
    if (element->EnableFragmentLayerRender()) {
      text_element->SetTextBundle(bundle);
    } else if (auto* manager = element->element_manager();
               manager && manager->painting_context()) {
      manager->painting_context()->impl()->UpdateTextBundle(element->impl_id(),
                                                            bundle);
    }
  }

  return LayoutResult{result.width, result.height, result.baseline};
}

void TextLayoutTextra::Align(Element* element) {
  auto paragraph_iter = paragraphs_.find(element->impl_id());
  if (paragraph_iter == paragraphs_.end()) {
    return;
  }
  auto* paragraph = paragraph_iter->second;
  api_->AlignParagraph(paragraph, 0, 0);
}

void TextLayoutTextra::EnsureParagraphListener(Element* element) {
  if (!element || !paragraph_builder_) {
    return;
  }

  int32_t id = element->impl_id();
  auto it = paragraph_listeners_.find(id);
  text::ParagraphListener* listener = nullptr;
  if (it == paragraph_listeners_.end()) {
    auto new_listener = std::make_unique<TextraParagraphListener>(element);
    listener = new_listener.get();
    paragraph_listeners_.emplace(id, std::move(new_listener));
  } else {
    listener = it->second.get();
  }

  paragraph_builder_->SetParagraphListener(listener);
}

void TextLayoutTextra::DispatchLayoutBefore(Element* element) {
  if (!api_ || !element || !element->is_text()) {
    return;
  }
  auto* text_element = static_cast<TextElement*>(element);
  if (!text_element->computed_css_style()) {
    DestroyParagraph(element->impl_id());
    ClearTextEventTargetRanges(element);
    return;
  }

  text_position_ = 0;
  building_event_target_ranges_.clear();

  // create a new ParagraphBuilder
  paragraph_builder_ = api_->CreateParagraphBuilder();
  if (!paragraph_builder_) {
    DestroyParagraph(element->impl_id());
    ClearTextEventTargetRanges(element);
    return;
  }

  // Apply paragraph element's styles & props
  ApplyParagraphStyle(text_element);

  // Apply inline element's styles
  paragraph_builder_->PushTextStyle();
  bool pushed_event_target =
      PushEventTargetIfNeeded(paragraph_builder_, text_element);
  bool has_inline_view = false;
  BuildParagraphRecursively(text_element, has_inline_view);
  if (pushed_event_target) {
    paragraph_builder_->PopEventTarget();
  }
  paragraph_builder_->PopTextStyle();
  text_element->set_need_layout_children(has_inline_view);

  auto paragraph = paragraph_builder_->BuildParagraph();
  api_->DestroyParagraphBuilder(paragraph_builder_);
  paragraph_builder_ = nullptr;
  if (!paragraph) {
    DestroyParagraph(element->impl_id());
    ClearTextEventTargetRanges(element);
    return;
  }
  auto it_para = paragraphs_.find(element->impl_id());
  if (it_para != paragraphs_.end()) {
    api_->DestroyParagraph(it_para->second);
    it_para->second = paragraph;
  } else {
    paragraphs_.emplace(element->impl_id(), paragraph);
  }

  const int32_t id = element->impl_id();
  auto reported = std::find(reported_event_target_range_ids_.begin(),
                            reported_event_target_range_ids_.end(), id);
  if (!element->EnableFragmentLayerRender()) {
    if (reported != reported_event_target_range_ids_.end()) {
      reported_event_target_range_ids_.erase(reported);
    }
    return;
  }

  if (building_event_target_ranges_.empty()) {
    if (reported == reported_event_target_range_ids_.end()) {
      return;
    }
    reported_event_target_range_ids_.erase(reported);
  } else if (reported == reported_event_target_range_ids_.end()) {
    reported_event_target_range_ids_.push_back(id);
  }

  if (auto* manager = element->element_manager();
      manager && manager->painting_context()) {
    manager->painting_context()
        ->impl()
        ->CastToNativeCtx()
        ->UpdateTextEventTargetRanges(id,
                                      std::move(building_event_target_ranges_));
  }
}

void TextLayoutTextra::Destroy(Element* element) {
  if (!element) {
    return;
  }
  ClearTextEventTargetRanges(element);
  if (!element->EnableFragmentLayerRender()) {
    if (auto* manager = element->element_manager();
        manager && manager->painting_context()) {
      manager->painting_context()->impl()->DestroyTextBundle(
          element->impl_id());
    }
  }

  DestroyDetached(element);
}

void TextLayoutTextra::DestroyDetached(Element* element) {
  if (!element) {
    return;
  }
  DestroyParagraph(element->impl_id());
  paragraph_listeners_.erase(element->impl_id());
}

void TextLayoutTextra::ClearTextEventTargetRanges(Element* element) {
  const int32_t id = element->impl_id();
  auto reported = std::find(reported_event_target_range_ids_.begin(),
                            reported_event_target_range_ids_.end(), id);
  if (reported == reported_event_target_range_ids_.end()) {
    return;
  }
  reported_event_target_range_ids_.erase(reported);
  if (auto* manager = element->element_manager();
      manager && manager->painting_context()) {
    manager->painting_context()
        ->impl()
        ->CastToNativeCtx()
        ->UpdateTextEventTargetRanges(id, {});
  }
}

void TextLayoutTextra::DestroyParagraph(int32_t id) {
  auto it_para = paragraphs_.find(id);
  if (it_para == paragraphs_.end()) {
    return;
  }

  api_->DestroyParagraph(it_para->second);
  paragraphs_.erase(it_para);
}

}  // namespace tasm
}  // namespace lynx

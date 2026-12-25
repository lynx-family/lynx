// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/layout/ios/text_layout_darwin.h"
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/string/unicode_decode_utils.h"
#include "core/renderer/css/text_attributes.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/ui_wrapper/common/ios/prop_bundle_darwin.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"

#import <Lynx/LynxBaseTextShadowNode.h>
#import <Lynx/LynxConverter+UI.h>
#import <Lynx/LynxServiceTextProtocol.h>
#import <Lynx/LynxTextRenderer.h>
#import <Lynx/LynxTextUtils.h>

// FontFaceManager holds weak observers. Keep the observer alive exactly as long
// as the paragraph that used the fallback font, including its inline runs.
@interface LynxFontObservingTextBundle : LynxAttributedTextBundle <LynxFontFaceObserver> {
 @public
  __weak UIView<LUIBodyView>* rootView;
  fml::WeakPtr<lynx::tasm::Element> paragraph;
}
@end

@implementation LynxFontObservingTextBundle
- (void)onFontFaceLoad {
  auto target = paragraph;
  [rootView runOnTasmThread:^{
    if (target && !target->IsDetached()) {
      target->MarkLayoutDirty();
    }
  }];
}
@end

namespace lynx {
namespace tasm {
namespace {

NSAttributedStringKey const kLynxInlineTextEventTargetSignKey = @"LynxInlineTextEventTargetSignKey";

bool IsInlineTruncation(Element* element) { return element->GetTag().IsEqual("inline-truncation"); }

base::String GetRawTextContent(Element* element) {
  auto* data_model = element->data_model();
  if (data_model == nullptr) {
    return base::String();
  }
  BASE_STATIC_STRING_DECL(kTextAttr, "text");
  const auto& attributes = data_model->attributes();
  auto it = attributes.find(kTextAttr);
  if (it == attributes.end() || !it->second.IsString()) {
    return base::String();
  }
  return it->second.String();
}

NSArray<NSNumber*>* AutoFontSizePresetSizesToNSArray(
    const base::InlineVector<float, 6>& preset_sizes) {
  NSMutableArray<NSNumber*>* result = [NSMutableArray arrayWithCapacity:preset_sizes.size()];
  for (float size : preset_sizes) {
    [result addObject:@(size)];
  }
  return result;
}

NSArray<NSArray<NSNumber*>*>* AutoFontSizeLineRangesToNSArray(
    const std::vector<starlight::AutoFontSizeLineRange>& line_ranges) {
  NSMutableArray<NSArray<NSNumber*>*>* result =
      [NSMutableArray arrayWithCapacity:line_ranges.size()];
  for (const auto& range : line_ranges) {
    [result addObject:@[
      @(range.start_line), @(range.end_line), @(range.min_size), @(range.max_size)
    ]];
  }
  return result;
}

NSAttributedString* MakeAttributedText(const base::String& text,
                                       NSDictionary<NSAttributedStringKey, id>* attributes,
                                       bool* previous_space) {
  const std::string_view input(text.c_str(), text.length());
  const auto decoded_text = previous_space
                                ? base::UnicodeDecodeUtils::DecodeWithSpaceCollapse(
                                      input, base::UnicodeDecodeProperty::kDefault, *previous_space)
                                : base::UnicodeDecodeUtils::Decode(input);
  NSString* content = [NSString stringWithUTF8String:decoded_text.c_str()];
  return [[NSAttributedString alloc] initWithString:content attributes:attributes];
}

}  // namespace

void TextLayoutDarwin::Destroy(Element* element) {
  if (element != nullptr) {
    if (prepared_detached_id_ == element->impl_id()) {
      prepared_detached_id_.reset();
    }
    truncation_event_ranges_.erase(element->impl_id());
    [_textRenderManager releaseTextRender:element->impl_id()];
  }
}

LayoutResult TextLayoutDarwin::Measure(Element* element, float width, int width_mode, float height,
                                       int height_mode) {
  return MeasureInternal(element, width, width_mode, height, height_mode).value_or(LayoutResult{});
}

std::optional<LayoutResult> TextLayoutDarwin::MeasureDetached(Element* element, float width,
                                                              int width_mode, float height,
                                                              int height_mode) {
  if (element == nullptr || prepared_detached_id_ != element->impl_id()) {
    return std::nullopt;
  }
  return MeasureInternal(element, width, width_mode, height, height_mode);
}

std::optional<LayoutResult> TextLayoutDarwin::MeasureInternal(Element* element, float width,
                                                              int width_mode, float height,
                                                              int height_mode) {
  if (element == nullptr || !element->is_text() || _textRenderManager == nil) {
    return std::nullopt;
  }
  TextElement* text_element = static_cast<TextElement*>(element);
  // TODO(renzhongyue): Return text layout metadata through the measurement
  // result and let TextElement own result updates. Pass line-info collection
  // as a measurement option instead of reading Element's event bindings here.
  text_element->ClearTextLineLayoutInfo();
  NSMutableDictionary* childrenLayoutResultDic = nil;
  if (text_element->need_layout_children()) {
    starlight::Constraints constraints;
    constraints[starlight::kHorizontal] =
        starlight::OneSideConstraint(width, static_cast<SLMeasureMode>(width_mode));
    constraints[starlight::kVertical] =
        starlight::OneSideConstraint(height, static_cast<SLMeasureMode>(height_mode));
    childrenLayoutResultDic = [[NSMutableDictionary alloc] init];
    MeasureChildrenRecursively(element, constraints, true, childrenLayoutResultDic);
  }

  LynxMeasureMode widthMode = (LynxMeasureMode)width_mode;
  LynxMeasureMode heightMode = (LynxMeasureMode)height_mode;
  MeasureResult result = [_textRenderManager measureTextWithSign:element->impl_id()
                                                           width:width
                                                       widthMode:widthMode
                                                          height:height
                                                      heightMode:heightMode
                                                 childrenSizeDic:childrenLayoutResultDic];
  LynxTextRenderer* renderer = [_textRenderManager takeTextRender:element->impl_id()];
  if (renderer == nil) {
    return std::nullopt;
  }
  if (auto it = truncation_event_ranges_.find(element->impl_id());
      it != truncation_event_ranges_.end()) {
    std::vector<PlatformTextEventTargetRange> ranges;
    if (renderer.truncationToken.length && renderer.ellipsisCount > 0) {
      // TextKit replaced the body suffix with the authored token.
      const auto cut =
          static_cast<int32_t>(renderer.textStorage.length - renderer.truncationToken.length);
      for (auto range : it->second.token) {
        ranges.push_back({range.sign, cut + range.start, cut + range.end});
      }
      for (auto range : it->second.body) {
        if (range.start < cut)
          ranges.push_back({range.sign, range.start, std::min(range.end, cut)});
      }
    } else {
      ranges = it->second.body;
    }
    element->element_manager()
        ->painting_context()
        ->impl()
        ->CastToNativeCtx()
        ->UpdateTextEventTargetRanges(element->impl_id(), std::move(ranges));
  }
  if (text_element->HasLayoutEvent()) {
    NSDictionary* layoutInfo =
        [LynxTextUtils computeLayoutEventInfoWithRenderer:renderer
                                         attributedString:renderer.attrStr
                                               maxLineNum:renderer.layoutSpec.maxLineNum];
    if (layoutInfo) {
      NSArray<NSDictionary*>* lines = layoutInfo[@"lines"];
      const int line_count = static_cast<int>(lines.count);
      auto line_infos = std::make_unique<TextLineInfo[]>(line_count);
      for (int i = 0; i < line_count; ++i) {
        NSDictionary* line = lines[i];
        line_infos[i] = {
            [line[@"start"] intValue], [line[@"end"] intValue], [line[@"ellipsisCount"] intValue]};
      }
      text_element->SetTextLineLayoutInfo(std::move(line_infos), line_count);
      NSDictionary* size = layoutInfo[@"size"];
      text_element->SetTextLayoutEventSize(
          FloatSize([size[@"width"] floatValue], [size[@"height"] floatValue]));
    }
  }
  return LayoutResult{(float)result.size.width, (float)result.size.height, (float)result.baseline};
}

void TextLayoutDarwin::MeasureChildrenRecursively(Element* element,
                                                  const starlight::Constraints& constraints,
                                                  bool final_measure,
                                                  NSMutableDictionary* childrenLayoutResultDic) {
  for (auto* child = element->first_render_child(); child; child = child->next_render_sibling()) {
    if (child->is_text() || child->is_wrapper() || IsInlineTruncation(child)) {
      MeasureChildrenRecursively(child, constraints, final_measure, childrenLayoutResultDic);
    } else if (child->is_view() || child->is_image()) {
      FloatSize size = child->slnode()->UpdateMeasureByPlatform(constraints, final_measure);
      [childrenLayoutResultDic setObject:@[ @(size.width_), @(size.height_), @(size.baseline_) ]
                                  forKey:@(child->impl_id())];
    }
  }
}

void TextLayoutDarwin::Align(Element* element) {
  NSDictionary* offsetDic = [_textRenderManager getInlineElementOffsetDic:element->impl_id()];
  AlignChildrenRecursively(element, offsetDic);
}

void TextLayoutDarwin::AlignChildrenRecursively(Element* element, NSDictionary* offsetDic) {
  for (auto* child = element->first_render_child(); child; child = child->next_render_sibling()) {
    if (child->is_text() || child->is_wrapper() || IsInlineTruncation(child)) {
      AlignChildrenRecursively(child, offsetDic);
    } else if (child->is_view() || child->is_image()) {
      id value = [offsetDic objectForKey:@(child->impl_id())];
      if (value) {
        CGPoint offset = [value CGPointValue];
        child->slnode()->AlignmentByPlatform(offset.y, offset.x);
      } else {
        child->slnode()->LayoutDisplayNone();
      }
    }
  }
}

void TextLayoutDarwin::DispatchLayoutBefore(Element* element) {
  if (element == nullptr || !element->is_text()) {
    return;
  }
  const bool is_detached_root =
      !element->parent() && !element->render_parent() && element->IsDetached();
  if (is_detached_root) {
    prepared_detached_id_.reset();
  }
  if (_textRenderManager == nil) {
    return;
  }
  TextElement* text_element = static_cast<TextElement*>(element);
  LynxTextStyle* textStyle = [[LynxTextStyle alloc] init];
  if (textStyle == nil) {
    return;
  }
  ApplyTextStyle(text_element, textStyle);

  LynxFontObservingTextBundle* observer = nil;
  if (textStyle.fontFamilyName || text_element->has_inline_child()) {
    observer = [LynxFontObservingTextBundle new];
    if (!observer) return;
    observer->rootView = _fontFaceContext.rootView;
    observer->paragraph = element->WeakFromThis();
  }
  LynxAttributedTextBundle* textBundle = observer ?: [LynxAttributedTextBundle new];
  if (textBundle == nil) {
    return;
  }
  HandleParagraphStyle(text_element, textStyle, textBundle);

  NSDictionary<NSAttributedStringKey, id>* baseAttributes =
      [textStyle toAttributesWithFontFaceContext:_fontFaceContext withFontFaceObserver:observer];

  NSMutableAttributedString* attributedString = [[NSMutableAttributedString alloc] init];
  NSAttributedString* truncationString = nil;
  NSMutableSet* inlineElementSigns = [[NSMutableSet alloc] init];
  if (attributedString == nil || inlineElementSigns == nil) {
    return;
  }
  Boolean hasViewOrImage = NO;
  EventRanges ranges;
  bool previous_space = false;
  [attributedString beginEditing];
  GenerateAttributedString(
      attributedString, element, baseAttributes, inlineElementSigns, &hasViewOrImage,
      &truncationString, ranges,
      textBundle.whiteSpace == LynxWhiteSpaceCollapse ? &previous_space : nullptr, observer);
  // Apply NSParagraphStyle to entire attributed string to prevent line-height from not working.
  NSParagraphStyle* paragraphStyle = [textStyle genParagraphStyle];
  if (paragraphStyle != nil && attributedString.length > 0) {
    [attributedString addAttribute:NSParagraphStyleAttributeName
                             value:paragraphStyle
                             range:NSMakeRange(0, attributedString.length)];
  }
  [attributedString endEditing];
  textStyle.truncationAttributedStr = truncationString;
  text_element->set_need_layout_children(hasViewOrImage);

  textBundle.attributedString = attributedString;
  textBundle.inlineElementSigns = inlineElementSigns;
  textBundle.textStyle = textStyle;
  [_textRenderManager putAttributedTextBundle:element->impl_id() textBundle:textBundle];
  if (is_detached_root) {
    prepared_detached_id_ = element->impl_id();
  }
  truncation_event_ranges_.erase(element->impl_id());
  if (element->EnableFragmentLayerRender() && !is_detached_root) {
    if (auto* manager = element->element_manager(); manager && manager->painting_context()) {
      if (truncationString.length && (!ranges.body.empty() || !ranges.token.empty())) {
        truncation_event_ranges_.emplace(element->impl_id(), std::move(ranges));
      } else {
        manager->painting_context()->impl()->CastToNativeCtx()->UpdateTextEventTargetRanges(
            element->impl_id(), std::move(ranges.body));
      }
    }
  }
}

void TextLayoutDarwin::HandleParagraphStyle(TextElement* text_element, LynxTextStyle* textStyle,
                                            LynxAttributedTextBundle* textBundle) {
  const CSSIDBitset& props_set = text_element->property_bits();
  TextProps* text_props = text_element->text_props();
  auto computed_css_style = text_element->computed_css_style();
  const auto& text_attributes = computed_css_style->GetTextAttributes();
  if (text_props) {
    if (text_props->text_max_line) {
      textBundle.maxLineNum = *text_props->text_max_line;
    }
  }
  if (props_set.Has(kPropertyIDTextOverflow)) {
    textBundle.textOverflow = static_cast<LynxTextOverflowType>(text_attributes->text_overflow);
  }
  if (props_set.Has(kPropertyIDLineHeight)) {
    constexpr float kLineHeightNormalSentinelThreshold = 10E8;
    float line_height = text_attributes->computed_line_height;
    textStyle.lineHeight =
        (line_height < kLineHeightNormalSentinelThreshold && line_height >= 0) ? line_height : NAN;
  }
  if (props_set.Has(kPropertyIDWhiteSpace)) {
    textBundle.whiteSpace = static_cast<LynxWhiteSpaceType>(text_attributes->white_space);
  }
  if (props_set.Has(kPropertyIDTextAlign)) {
    auto value = static_cast<LynxTextAlignType>(text_attributes->text_align);
    switch (value) {
      case LynxTextAlignLeft:
        textStyle.textAlignment = NSTextAlignmentLeft;
        break;
      case LynxTextAlignRight:
        textStyle.textAlignment = NSTextAlignmentRight;
        break;
      case LynxTextAlignCenter:
        textStyle.textAlignment = NSTextAlignmentCenter;
        break;
      case LynxTextAlignJustify:
        textStyle.textAlignment = NSTextAlignmentJustified;
        break;
      case LynxTextAlignStart:
      default:
        textStyle.textAlignment = NSTextAlignmentNatural;
        break;
    }
  }
  if (props_set.Has(kPropertyIDXAutoFontSize)) {
    textStyle.isAutoFontSize = text_attributes->is_auto_font_size;
    textStyle.autoFontSizeMinSize = text_attributes->auto_font_size_min_size;
    textStyle.autoFontSizeMaxSize = text_attributes->auto_font_size_max_size;
    textStyle.autoFontSizeStepGranularity = text_attributes->auto_font_size_step_granularity;
  }
  if (props_set.Has(kPropertyIDXAutoFontSizePresetSizes)) {
    textStyle.autoFontSizePresetSizes =
        text_attributes->auto_font_size_preset_sizes
            ? AutoFontSizePresetSizesToNSArray(*text_attributes->auto_font_size_preset_sizes)
            : nil;
  }
  if (props_set.Has(kPropertyIDXAutoFontSizeLineRanges)) {
    textStyle.autoFontSizeLineRanges =
        text_attributes->auto_font_size_line_ranges
            ? AutoFontSizeLineRangesToNSArray(*text_attributes->auto_font_size_line_ranges)
            : nil;
  }
}

void TextLayoutDarwin::GenerateAttributedString(
    NSMutableAttributedString* attributedString, Element* element,
    NSDictionary<NSAttributedStringKey, id>* baseAttributes, NSMutableSet* inlineElementSigns,
    Boolean* hasViewOrImage, NSAttributedString* __strong* truncationString, EventRanges& ranges,
    bool* previous_space, id<LynxFontFaceObserver> observer) {
  const NSUInteger start = attributedString.length;
  const bool clickable = element->is_inline_element() && element->HasEventListener("tap");
  const bool collect_range = clickable && element->EnableFragmentLayerRender();
  NSAttributedString* previousToken = collect_range && truncationString ? *truncationString : nil;
  if (clickable) {
    // Inherit the outer target until a nested clickable text overrides it.
    NSMutableDictionary* attributes = [baseAttributes mutableCopy];
    attributes[kLynxInlineTextEventTargetSignKey] = @(element->impl_id());
    baseAttributes = attributes;
  }
  // handle no raw-text
  if (element->is_text()) {
    TextElement* text_element = static_cast<TextElement*>(element);
    auto element_content = text_element->content();
    if (!element_content.empty()) {
      [attributedString appendAttributedString:MakeAttributedText(element_content, baseAttributes,
                                                                  previous_space)];
    }
  }
  for (auto* child = element->first_render_child(); child; child = child->next_render_sibling()) {
    ProcessChildAttribute(attributedString, child, baseAttributes, inlineElementSigns,
                          hasViewOrImage, truncationString, ranges, previous_space, observer);
  }
  if (collect_range) {
    // Post-order gives nested targets priority at the same glyph.
    if (attributedString.length > start) {
      auto& output = truncationString ? ranges.body : ranges.token;
      output.push_back({element->impl_id(), static_cast<int32_t>(start),
                        static_cast<int32_t>(attributedString.length)});
    }
    if (truncationString && *truncationString != previousToken && (*truncationString).length) {
      // A clickable ancestor of the marker also covers the displayed token.
      ranges.token.push_back(
          {element->impl_id(), 0, static_cast<int32_t>((*truncationString).length)});
    }
  }
}

void TextLayoutDarwin::ProcessChildAttribute(
    NSMutableAttributedString* attributedString, Element* child,
    NSDictionary<NSAttributedStringKey, id>* baseAttributes, NSMutableSet* inlineElementSigns,
    Boolean* hasViewOrImage, NSAttributedString* __strong* truncationString, EventRanges& ranges,
    bool* previous_space, id<LynxFontFaceObserver> observer) {
  if (IsInlineTruncation(child)) {
    if (truncationString == nullptr) return;
    NSMutableAttributedString* token = [[NSMutableAttributedString alloc] init];
    // The token builds its own UIFont, including traits resolved by CSS inheritance.
    CSSIDBitset property_bits({kPropertyIDFontSize, kPropertyIDFontWeight, kPropertyIDFontStyle});
    const auto& text_attributes = child->computed_css_style()->GetTextAttributes();
    if (text_attributes && !text_attributes->font_family.empty()) {
      property_bits.Set(kPropertyIDFontFamily);
    }
    for (const auto& style : child->GetParsedStylesMap()) {
      property_bits.Set(style.first);
    }
    LynxTextStyle* tokenStyle = [[LynxTextStyle alloc] init];
    ApplyTextStyle(child, property_bits, tokenStyle);
    NSMutableDictionary* attributes = [baseAttributes mutableCopy];
    [attributes
        addEntriesFromDictionary:[tokenStyle toAttributesWithFontFaceContext:_fontFaceContext
                                                        withFontFaceObserver:observer]];
    ranges.token.clear();
    bool token_previous_space = false;
    GenerateAttributedString(token, child, attributes, inlineElementSigns, hasViewOrImage, nullptr,
                             ranges, previous_space ? &token_previous_space : nullptr, observer);
    *truncationString = [token copy];
  } else if (child->is_raw_text()) {
    RawTextElement* rawText = static_cast<RawTextElement*>(child);
    [attributedString appendAttributedString:MakeAttributedText(rawText->content(), baseAttributes,
                                                                previous_space)];
  } else if (child->GetTag().IsEqual(RawTextElement::kRawTextTag)) {
    [attributedString appendAttributedString:MakeAttributedText(GetRawTextContent(child),
                                                                baseAttributes, previous_space)];
  } else if (child->is_text()) {
    // inline text
    TextElement* textElement = static_cast<TextElement*>(child);
    LynxTextStyle* inlineTextStyle = [[LynxTextStyle alloc] init];
    ApplyTextStyle(textElement, inlineTextStyle);

    NSMutableDictionary<NSAttributedStringKey, id>* textAttributes =
        [NSMutableDictionary dictionaryWithDictionary:baseAttributes];
    NSDictionary<NSAttributedStringKey, id>* attributes =
        [inlineTextStyle toAttributesWithFontFaceContext:_fontFaceContext
                                    withFontFaceObserver:observer];
    [textAttributes addEntriesFromDictionary:attributes];

    // TextKit stores stroke width as a percentage of the font size. Keep
    // inherited strokes the same absolute width when the inline font changes.
    NSNumber* inheritedWidth = baseAttributes[NSStrokeWidthAttributeName];
    if (inheritedWidth && baseAttributes[NSStrokeColorAttributeName] &&
        !attributes[NSStrokeWidthAttributeName]) {
      const CGFloat parentSize = [baseAttributes[NSFontAttributeName] pointSize];
      const CGFloat size = [textAttributes[NSFontAttributeName] pointSize];
      if (parentSize > 0 && size > 0 && parentSize != size) {
        textAttributes[NSStrokeWidthAttributeName] =
            @(inheritedWidth.doubleValue * parentSize / size);
      }
    }

    GenerateAttributedString(attributedString, textElement, textAttributes, inlineElementSigns,
                             hasViewOrImage, truncationString, ranges, previous_space, observer);
  } else if (child->is_image() || child->is_view()) {
    *hasViewOrImage = YES;
    LynxTextAttachment* textAttachment = [[LynxTextAttachment alloc] init];
    textAttachment.sign = child->impl_id();
    const auto& text_attributes = child->computed_css_style()->GetTextAttributes();
    textAttachment.verticalAlign =
        text_attributes.has_value()
            ? static_cast<LynxVerticalAlign>(text_attributes->vertical_align)
            : LynxVerticalAlignDefault;
    textAttachment.verticalAlignLength =
        text_attributes.has_value() ? text_attributes->vertical_align_length : 0.f;

    [inlineElementSigns addObject:@(textAttachment.sign)];
    NSMutableAttributedString* inlineElementAttributedString =
        [[NSMutableAttributedString alloc] init];
    [inlineElementAttributedString
        appendAttributedString:[NSAttributedString attributedStringWithAttachment:textAttachment]];
    [inlineElementAttributedString
        addAttributes:baseAttributes
                range:NSMakeRange(0, inlineElementAttributedString.length)];

    [attributedString appendAttributedString:inlineElementAttributedString];
    if (previous_space) *previous_space = false;
  } else if (child->is_wrapper()) {
    for (auto* wrap_child = child->first_render_child(); wrap_child;
         wrap_child = wrap_child->next_render_sibling()) {
      ProcessChildAttribute(attributedString, wrap_child, baseAttributes, inlineElementSigns,
                            hasViewOrImage, truncationString, ranges, previous_space, observer);
    }
  }
}

void TextLayoutDarwin::ApplyTextStyle(TextElement* text_element, LynxTextStyle* textStyle) {
  ApplyTextStyle(text_element, text_element->property_bits(), textStyle);
}

void TextLayoutDarwin::ApplyTextStyle(Element* text_element, const CSSIDBitset& property_bits,
                                      LynxTextStyle* textStyle) {
  auto& text_attributes = text_element->computed_css_style()->GetTextAttributes();
  if (text_attributes.has_value()) {
    for (CSSPropertyID id : property_bits) {
      switch (id) {
        case kPropertyIDFontSize:
          textStyle.fontSize =
              static_cast<float>(text_element->computed_css_style()->GetFontSize());
          break;
        case kPropertyIDFontWeight:
          textStyle.fontWeight =
              [LynxTextUtils convertLynxFontWeight:static_cast<int>(text_attributes->font_weight)];
          break;
        case kPropertyIDColor:
          if (text_attributes->text_gradient.has_value() &&
              text_attributes->text_gradient->IsArray()) {
            textStyle.foregroundColor = [UIColor blackColor];
            text_attributes->ProcessRadialGradientIfNeeded(
                text_element->computed_css_style()->GetMeasureContext(),
                text_element->element_manager()->GetCSSParserConfigs());
            const auto& gradient_array = *(text_attributes->text_gradient)->Array();

            if (gradient_array.size() < 2 || !gradient_array.get(1).IsArray()) {
              textStyle.textGradient = nil;
            } else {
              // FIXME(linxs): workaround to use prop_bundle to convert the NSArray!
              auto prop_bundle =
                  text_element->element_manager()->GetPropBundleCreator()->CreatePropBundle(false);
              prop_bundle->SetProps("color", pub::ValueImplLepus(*text_attributes->text_gradient));
              NSArray* value = (NSArray*)(static_cast<tasm::PropBundleDarwin*>(prop_bundle.get())
                                              ->dictionary()[@"color"]);
              [LynxTextUtils setLynxTextGradient:textStyle withGradient:value];
            }
          } else {
            textStyle.textGradient = nil;
            textStyle.foregroundColor = [LynxConverter
                toUIColor:@(static_cast<int>(text_attributes->color.has_value()
                                                 ? *text_attributes->color
                                                 : starlight::DefaultColor::DEFAULT_TEXT_COLOR))];
          }
          break;
        case kPropertyIDFontStyle:
          textStyle.fontStyle = static_cast<LynxFontStyleType>(text_attributes->font_style);
          break;
        case kPropertyIDFontFamily:
          textStyle.fontFamilyName =
              [NSString stringWithUTF8String:(text_attributes->font_family.c_str())];
          break;
        case kPropertyIDLetterSpacing:
          textStyle.letterSpacing = text_attributes->letter_spacing;
          break;
        case kPropertyIDWordBreak:
          textStyle.wordBreak = static_cast<LynxWordBreakType>(text_attributes->word_break);
          break;
        case kPropertyIDTextStrokeWidth:
        case kPropertyIDTextStrokeColor:
          if (id == kPropertyIDTextStrokeColor && property_bits.Has(kPropertyIDTextStrokeWidth)) {
            break;
          }
          textStyle.textStrokeWidth = MAX(0.f, text_attributes->text_stroke_width);
          textStyle.textStrokeColor =
              [LynxConverter toUIColor:@(text_attributes->TextStrokeColor())];
          break;
        case kPropertyIDTextShadow: {
          const auto shadow = text_attributes->FirstTextShadow();
          NSShadow* textShadow = [[NSShadow alloc] init];
          textShadow.shadowOffset = CGSizeMake(shadow.h_offset, shadow.v_offset);
          textShadow.shadowBlurRadius = shadow.blur;
          textShadow.shadowColor = [LynxConverter toUIColor:@(shadow.color)];
          textStyle.textShadow = textShadow;
          break;
        }
        case kPropertyIDTextDecoration:
          if (text_attributes->underline_decoration) {
            textStyle.underLine = NSUnderlineStyleAttributeName;
          }
          if (text_attributes->line_through_decoration) {
            textStyle.lineThrough = NSStrikethroughStyleAttributeName;
          }
          textStyle.textDecorationStyle = [LynxTextUtils
              convertLynxTextDecorationStyle:static_cast<int>(
                                                 text_attributes->text_decoration_style)];

          if (text_attributes->text_decoration_color.has_value() &&
              text_attributes->text_decoration_color != 0) {
            textStyle.textDecorationColor = [LynxConverter
                toUIColor:@(static_cast<int>(*text_attributes->text_decoration_color))];
          }
          break;
        default:
          break;
      }
    }
  }
}

}  // namespace tasm
}  // namespace lynx

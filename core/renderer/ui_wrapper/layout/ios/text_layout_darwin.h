// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_LAYOUT_IOS_TEXT_LAYOUT_DARWIN_H_
#define CORE_RENDERER_UI_WRAPPER_LAYOUT_IOS_TEXT_LAYOUT_DARWIN_H_

#import <Foundation/Foundation.h>
#import <Lynx/LynxFontFaceManager.h>
#import <Lynx/LynxTextRenderManager.h>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/public/text_layout_impl.h"
#include "core/renderer/css/css_property_bitset.h"
#include "core/renderer/dom/fragment/event/platform_text_event_target.h"
#include "core/renderer/starlight/types/layout_constraints.h"

namespace lynx {
namespace tasm {

class TextElement;

class TextLayoutDarwin : public TextLayoutImpl {
 public:
  explicit TextLayoutDarwin(LynxTextRenderManager* textRenderManager,
                            LynxFontFaceContext* fontFaceContext)
      : _textRenderManager(textRenderManager), _fontFaceContext(fontFaceContext) {}

  ~TextLayoutDarwin() override = default;

  LayoutResult Measure(Element* element, float width, int width_mode, float height,
                       int height_mode) override;

  std::optional<LayoutResult> MeasureDetached(Element* element, float width, int width_mode,
                                              float height, int height_mode) override;

  void Align(Element* element) override;

  void DispatchLayoutBefore(Element* element) override;

  void Destroy(Element* element) override;

 private:
  std::optional<LayoutResult> MeasureInternal(Element* element, float width, int width_mode,
                                              float height, int height_mode);

  static void ApplyTextStyle(TextElement* text_element, LynxTextStyle* textStyle);
  static void ApplyTextStyle(Element* element, const CSSIDBitset& property_bits,
                             LynxTextStyle* textStyle);
  static void HandleParagraphStyle(TextElement* text_element, LynxTextStyle* textStyle,
                                   LynxAttributedTextBundle* textBundle);
  struct EventRanges {
    std::vector<PlatformTextEventTargetRange> body;
    std::vector<PlatformTextEventTargetRange> token;
  };
  void GenerateAttributedString(NSMutableAttributedString* attributedString, Element* element,
                                NSDictionary<NSAttributedStringKey, id>* baseAttributes,
                                NSMutableSet* inlineElementSigns, Boolean* hasViewOrImage,
                                NSAttributedString* __strong* truncationString, EventRanges& ranges,
                                bool* previous_space, id<LynxFontFaceObserver> observer);
  void ProcessChildAttribute(NSMutableAttributedString* attributedString, Element* element,
                             NSDictionary<NSAttributedStringKey, id>* baseAttributes,
                             NSMutableSet* inlineElementSigns, Boolean* hasViewOrImage,
                             NSAttributedString* __strong* truncationString, EventRanges& ranges,
                             bool* previous_space, id<LynxFontFaceObserver> observer);
  void MeasureChildrenRecursively(Element* element, const starlight::Constraints& constraints,
                                  bool final_measure, NSMutableDictionary* layoutResultDic);

  void AlignChildrenRecursively(Element* element, NSDictionary* offsetDic);

  std::unordered_map<int32_t, EventRanges> truncation_event_ranges_;
  std::optional<int32_t> prepared_detached_id_;
  LynxTextRenderManager* _textRenderManager;
  LynxFontFaceContext* _fontFaceContext;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_LAYOUT_IOS_TEXT_LAYOUT_DARWIN_H_

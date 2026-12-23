// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxBaseTextShadowNode.h>
#import <Lynx/LynxBaselineShiftLayoutManager.h>
#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxTextLayoutManager.h>
#import <Lynx/LynxTextRenderer.h>
#import <Lynx/LynxTextRendererCache.h>
#import <Lynx/LynxTextShadowNode.h>
#import <Lynx/LynxTextUtils.h>
#import <Lynx/LynxTraceEvent.h>
#import <Lynx/LynxTraceEventWrapper.h>
#import "LynxTraceEventDef.h"
#import "base/include/compiler_specific.h"

static NSAttributedStringKey const kLynxInlineTextEventTargetSignKey =
    @"LynxInlineTextEventTargetSignKey";

static BOOL layoutManagerIsTruncated(NSLayoutManager *layoutManager) {
  NSTextContainer *container = layoutManager.textContainers.firstObject;
  NSUInteger numberOfGlyphs = [layoutManager numberOfGlyphs];
  __block NSRange truncatedRange;
  __block NSUInteger maxRange = NSMaxRange([layoutManager glyphRangeForTextContainer:container]);
  [layoutManager enumerateLineFragmentsForGlyphRange:NSMakeRange(0, numberOfGlyphs)
                                          usingBlock:^(CGRect rect, CGRect usedRect,
                                                       NSTextContainer *_Nonnull textContainer,
                                                       NSRange glyphRange, BOOL *_Nonnull stop) {
                                            truncatedRange = [layoutManager
                                                truncatedGlyphRangeInLineFragmentForGlyphAtIndex:
                                                    glyphRange.location];
                                            if (truncatedRange.location != NSNotFound) {
                                              maxRange = truncatedRange.location;
                                              *stop = YES;
                                            }
                                          }];
  return numberOfGlyphs > maxRange;
}

@implementation LynxTextAttachmentInfo

- (instancetype)initWithSign:(NSInteger)sign andFrame:(CGRect)frame {
  self = [super init];

  if (self) {
    _sign = sign;
    _frame = frame;
    _nativeAttachment = NO;
  }

  return self;
}

@end

@implementation LynxTextRenderer {
  CGSize _calculatedSize;
  CGSize _textSize;
  CGFloat _offsetX;
  CGFloat _maxFontSize;
  NSLayoutManager *_layoutManager;
  NSTextStorage *_textStorage;
  NSTextContainer *_textContainer;
  CGRect _textBoundingRect;
}

- (instancetype)initWithAttributedString:(NSAttributedString *)attrStr
                              layoutSpec:(LynxLayoutSpec *)spec {
  LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER, TEXT_RENDERER_INIT);
  if (self = [super init]) {
    _attrStr = attrStr;
    if (spec.textStyle.truncationAttributedStr.length > 0 && _attrStr.length > 0) {
      NSMutableAttributedString *truncationString =
          [spec.textStyle.truncationAttributedStr mutableCopy];
      id paragraphStyle = [_attrStr attribute:NSParagraphStyleAttributeName
                                      atIndex:0
                               effectiveRange:NULL];
      if (paragraphStyle) {
        [truncationString addAttribute:NSParagraphStyleAttributeName
                                 value:paragraphStyle
                                 range:NSMakeRange(0, truncationString.length)];
      }
      _truncationToken = truncationString;
    }
    _layoutSpec = spec;
    if (spec.verticalAlign != LynxVerticalAlignDefault) {
      _layoutManager =
          [[LynxBaselineShiftLayoutManager alloc] initWithVerticalAlign:spec.verticalAlign];
    } else {
      _layoutManager = [[LynxTextLayoutManager alloc] init];
    }
    _layoutManager.usesFontLeading = NO;
    _layoutManager.delegate = spec.layoutManagerDelegate;
    _textStorage = [[NSTextStorage alloc] initWithAttributedString:_attrStr];
    [_textStorage addLayoutManager:_layoutManager];
    _offsetX = 0.f;
    _maxFontSize = 0.f;
  }
  LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)
  return self;
}

- (void)dealloc {
  for (NSLayoutManager *manager in [_textStorage layoutManagers]) {
    [_textStorage removeLayoutManager:manager];
  }
}

- (void)ensureTextRenderLayout {
  LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER, TEXT_RENDERER_LAYOUT);

  _ellipsisCount = 0;
  // Adjust the overall line height spec.heightMode when the height of the text component is less
  // than the sum of the line heights.
  CGFloat modified_spec_height = _layoutSpec.height;
  if (!isnan(_layoutSpec.textStyle.lineHeight) &&
      _layoutSpec.heightMode != LynxMeasureModeIndefinite &&
      (_layoutSpec.textOverflow == LynxTextOverflowClip || !_layoutSpec.enableTextRefactor)) {
    // add 0.5 to spec.textStyle.lineHeight to ensure modified_spec_height is high enough for
    // system to draw all lines.
    // add more 0.5 to spec.textStyle.lineHeight for iOS9 to ensure modified_spec_height is high
    // enough for system to draw all lines.
    if (@available(iOS 10.0, *)) {
      modified_spec_height = ceil(_layoutSpec.height / _layoutSpec.textStyle.lineHeight) *
                             ceil(_layoutSpec.textStyle.lineHeight + 0.5);
    } else {
      modified_spec_height = ceil(_layoutSpec.height / _layoutSpec.textStyle.lineHeight) *
                             ceil(_layoutSpec.textStyle.lineHeight + 1);
    }
  }

  CGFloat w = _layoutSpec.widthMode == LynxMeasureModeIndefinite ? CGFLOAT_MAX : _layoutSpec.width;
  CGFloat h =
      _layoutSpec.heightMode == LynxMeasureModeIndefinite ? CGFLOAT_MAX : modified_spec_height;

  // text overflow for Y axis
  if (_layoutSpec.overflow == LynxOverflowY || _layoutSpec.overflow == LynxOverflowXY) {
    h = CGFLOAT_MAX;
  }
  // give no width limit when whiteSpace is LynxWhiteSpaceNowrap
  if (_layoutSpec.whiteSpace == LynxWhiteSpaceNowrap &&
      _layoutSpec.textOverflow != LynxTextOverflowEllipsis) {
    w = CGFLOAT_MAX;
  }
  CGSize inputSize = (CGSize){
      w,
      h,
  };

  LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER, TEXT_RENDERER_ENSURE_LAYOUT);
  if (!_textContainer) {
    _textContainer = [self createTextContainerWithSize:inputSize spec:_layoutSpec];
    [_layoutManager addTextContainer:_textContainer];
  }
  _textContainer.size = inputSize;

  __block CGFloat skewWidth = 0.f, fontSize = 0.f;
  [_attrStr enumerateAttribute:NSFontAttributeName
                       inRange:NSMakeRange(0, _attrStr.length)
                       options:NSAttributedStringEnumerationLongestEffectiveRangeNotRequired
                    usingBlock:^(UIFont *font, NSRange range, BOOL *_Nonnull stop) {
                      fontSize = MAX(fontSize, font.pointSize);
                      // A hack way to detect if this font is fake apply italic with skew
                      // transform
                      if ([font.fontDescriptor.fontAttributes
                              objectForKey:@"NSCTFontMatrixAttribute"] == nil) {
                        return;
                      }

                      // fake italic use -0.25 skew
                      skewWidth = MAX(skewWidth, font.xHeight * 0.25);
                    }];
  _maxFontSize = fontSize;

  NSUInteger optimizedLineLimit = 0;
  if (_layoutSpec.enableTextNonContiguousLayout) {
    _layoutManager.allowsNonContiguousLayout = YES;
    if (_layoutSpec.maxTextLength != LynxNumberNotSet) {
      [_layoutManager ensureLayoutForGlyphRange:NSMakeRange(0, _layoutSpec.maxTextLength)];
    } else {
      if ([LynxEnv.sharedInstance enableTextContainerOpt]) {
        optimizedLineLimit = _textContainer.maximumNumberOfLines;
        LLogInfo(@"LynxTextRender enableTextContainerOpt textLength:%lu, w:%f, "
                 @"h:%f,maxLineNum:%ld,lineHeight:%f,direction:%ld,fontWeight:%f,fontStyle:%ld,"
                 @"fontFamily:%@,letterSpacing:%f",
                 (unsigned long)(_textStorage.length), w, h, (long)_layoutSpec.maxLineNum,
                 _layoutSpec.textStyle.lineHeight, (long)(_layoutSpec.textStyle.direction),
                 _layoutSpec.textStyle.fontWeight, (long)(_layoutSpec.textStyle.fontStyle),
                 _layoutSpec.textStyle.fontFamilyName, _layoutSpec.textStyle.letterSpacing);
        [_layoutManager ensureLayoutForTextContainer:_textContainer];
      } else {
        // FIXME(linxs:) We will delete these when enableTextContainerOpt is enabled by default.
        if (_layoutSpec.maxLineNum > 0) {
          h = _layoutSpec.maxLineNum * (MAX(_layoutSpec.textStyle.lineHeight, _maxFontSize * 1.5));
        }
        if (_layoutSpec.widthMode != LynxMeasureModeDefinite) {
          w = MAXFLOAT;
        }
        if (_layoutSpec.heightMode != LynxMeasureModeDefinite) {
          h = MAXFLOAT;
        }
        LLogInfo(@"LynxTextRender textLength:%lu, w:%f, "
                 @"h:%f,maxLineNum:%ld,lineHeight:%f,direction:%ld,fontWeight:%f,fontStyle:%ld,"
                 @"fontFamily:%@,letterSpacing:%f",
                 (unsigned long)(_textStorage.length), w, h, (long)_layoutSpec.maxLineNum,
                 _layoutSpec.textStyle.lineHeight, (long)(_layoutSpec.textStyle.direction),
                 _layoutSpec.textStyle.fontWeight, (long)(_layoutSpec.textStyle.fontStyle),
                 _layoutSpec.textStyle.fontFamilyName, _layoutSpec.textStyle.letterSpacing);

        [_layoutManager ensureLayoutForBoundingRect:CGRectMake(0, 0, w, h)
                                    inTextContainer:_textContainer];
      }
    }
  } else {
    [_layoutManager ensureLayoutForTextContainer:_textContainer];
  }
  [self workaroundEllipsisError];
  _calculatedSize = [_layoutManager usedRectForTextContainer:_textContainer].size;

  [self handleInlineTruncation];

  [self handleAutoSize];
  LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)

  // if text size is smaller than width, need layout once again for text-align
  NSTextAlignment physicalAlignment = _layoutSpec.textStyle.usedParagraphTextAlignment;
  if (_layoutSpec.whiteSpace == LynxWhiteSpaceNowrap &&
      _layoutSpec.widthMode == LynxMeasureModeDefinite &&
      physicalAlignment != NSTextAlignmentLeft && _calculatedSize.width < _layoutSpec.width) {
    [self relayoutTextWithContainerSize:CGSizeMake(_layoutSpec.width, _calculatedSize.height)];
  }

  // TODO(yxping): When handling non-natural text positions, the TextContainer needs to be
  // reallocated space to ensure text alignment works within the given space. This logic can be
  // placed in the layout phase's layoutDidFinish phase for re-measurement, rather than re-measuring
  // during the measure process. Currently, it is temporarily placed here mainly because the custom
  // layout's measure and layout phase logic need optimization. This needs to be moved to the layout
  // phase in the future.
  if (physicalAlignment != NSTextAlignmentLeft &&
      ((_layoutSpec.widthMode == LynxMeasureModeAtMost &&
        _calculatedSize.width < _layoutSpec.width) ||
       (_layoutSpec.widthMode == LynxMeasureModeIndefinite))) {
    [self relayoutTextWithContainerSize:CGSizeMake(_calculatedSize.width, _calculatedSize.height)];
  } else if (_layoutSpec.widthMode == LynxMeasureModeAtMost ||
             _layoutSpec.widthMode == LynxMeasureModeIndefinite) {
    CGPoint p = [_layoutManager usedRectForTextContainer:_textContainer].origin;
    if (p.x != 0.0) {
      _calculatedSize.width += p.x;
    }
  }
  if (_layoutSpec.enableTailColorConvert) {
    [self overrideTruncatedAttrIfNeed];
  }

  // TextKit can include an extra line after a trailing break. Keep it only if the
  // visible lines have not already reached the limit.
  if (optimizedLineLimit > 0) {
    CGRect extra = _layoutManager.extraLineFragmentUsedRect;
    if (extra.size.height > 0 && extra.origin.y > 0) {
      CGFloat lastLineBottom = 0;
      NSInteger lines = [self countVisibleLinesWithLastGlyphRange:NULL
                                                   lastLineBottom:&lastLineBottom];
      if ((NSUInteger)lines >= optimizedLineLimit) {
        _calculatedSize.height = MIN(_calculatedSize.height, lastLineBottom);
      }
    }
  }
  _textSize = CGSizeMake(_calculatedSize.width, _calculatedSize.height);
  // recalucate height according to mode in case of overflow
  if (_layoutSpec.overflow != LynxNoOverflow) {
    if (_calculatedSize.height != modified_spec_height) {
      if (_layoutSpec.heightMode == LynxMeasureModeDefinite ||
          (_layoutSpec.heightMode == LynxMeasureModeAtMost &&
           _calculatedSize.height > modified_spec_height)) {
        _calculatedSize.height = modified_spec_height;
      }
    }
  }

  if (_layoutSpec.widthMode == LynxMeasureModeAtMost && layoutManagerIsTruncated(_layoutManager) &&
      physicalAlignment == NSTextAlignmentCenter) {
    // issue: #2129
    // if textline is truncated by layout manager, the width of final boundary is a litter smaller
    // than parent's width. This will cause text in render result not center in textview boundary.
    // to make the render right, need to do translate on x-axis
    if (_calculatedSize.width < _layoutSpec.width) {
      // only center alignment need to do offset
      _offsetX = (_layoutSpec.width - _calculatedSize.width) / 2.0f;
    }
    _calculatedSize.width = MAX(_calculatedSize.width, _layoutSpec.width);
  }

  [self handleEllipsisDirectionAndNewline:_layoutSpec];
  _calculatedSize.width += skewWidth;

  self.baseline = ((LineSpacingAdaptation *)_layoutManager.delegate).baseline;
  NSRange glyphRange = [_layoutManager glyphRangeForTextContainer:_textContainer];
  _textBoundingRect = [_layoutManager boundingRectForGlyphRange:glyphRange
                                                inTextContainer:_textContainer];
  _textBoundingRect.size.width = MAX(_maxFontSize, _calculatedSize.width);

  LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)
}

- (void)relayoutTextWithContainerSize:(CGSize)size {
  // Work around an iOS 27.3 TextKit bug that can throw NSRangeException when resizing a
  // tail-truncating container with expanded glyphs and combining marks. Remove this workaround
  // once Apple fixes the bug and we no longer support affected OS versions.
  BOOL detach = NO;
  if (@available(iOS 27.3, *)) {
    detach =
        [LynxEnv.sharedInstance enableTextContainerResizeFix] &&
        _textContainer.lineBreakMode == NSLineBreakByTruncatingTail &&
        !CGSizeEqualToSize(_textContainer.size, size) &&
        _layoutManager.numberOfGlyphs > _textStorage.length &&
        [_textStorage.string rangeOfCharacterFromSet:NSCharacterSet.nonBaseCharacterSet].location !=
            NSNotFound;
  }
  if (detach) {
    [_textStorage removeLayoutManager:_layoutManager];
  }
  _textContainer.size = size;
  if (detach) {
    [_textStorage addLayoutManager:_layoutManager];
  }
  [_layoutManager ensureLayoutForTextContainer:_textContainer];
  _calculatedSize = [_layoutManager usedRectForTextContainer:_textContainer].size;
}

- (void)handleAutoSize {
  if (!self.layoutSpec.textStyle.isAutoFontSize ||
      self.layoutSpec.widthMode == LynxMeasureModeIndefinite || _attrStr.length == 0) {
    return;
  }

  NSRange textRange = NSMakeRange(0, _textStorage.length);
  NSDictionary<NSAttributedStringKey, id> *attr = [_textStorage attributesAtIndex:0
                                                                   effectiveRange:nil];
  UIFont *font = attr[NSFontAttributeName];
  CGFloat currentFontSize = [font pointSize];
  // Keep a snapshot of the original font size so we can revert when the configured range has no
  // feasible solution (RFC: "property is not effective").
  CGFloat originalFontSize = currentFontSize;
  NSArray *lineRanges = self.layoutSpec.textStyle.autoFontSizeLineRanges;
  NSArray *matchedRange = [self resolveAutoFontSizeLineRange:[self numberOfVisibleLines]];
  if (lineRanges.count > 0 && matchedRange == nil) {
    return;
  }
  NSArray *presetSizes = self.layoutSpec.textStyle.autoFontSizePresetSizes;
  CGFloat minSize = self.layoutSpec.textStyle.autoFontSizeMinSize;
  CGFloat maxSize = self.layoutSpec.textStyle.autoFontSizeMaxSize;
  CGFloat step = self.layoutSpec.textStyle.autoFontSizeStepGranularity;
  NSInteger startLine = 0;
  NSInteger endLine = 0;
  if (matchedRange != nil && matchedRange.count >= 4) {
    presetSizes = nil;
    startLine = [matchedRange[0] integerValue];
    endLine = [matchedRange[1] integerValue];
    minSize = [matchedRange[2] floatValue];
    maxSize = [matchedRange[3] floatValue];
  }

  if (maxSize > 0.f && minSize > maxSize) {
    CGFloat t = minSize;
    minSize = maxSize;
    maxSize = t;
  }

  BOOL hasLineRangeConstraint = (matchedRange != nil && matchedRange.count >= 4);

  // Preserve legacy behavior: when lineHeight itself can't fit into a fixed height container,
  // do not autoshrink, otherwise text will look smaller but still visually clipped.
  if ([self isTextContentOverflow] && !isnan(self.layoutSpec.textStyle.lineHeight) &&
      self.layoutSpec.heightMode != LynxMeasureModeIndefinite &&
      self.layoutSpec.textStyle.lineHeight > self.layoutSpec.height &&
      !layoutManagerIsTruncated(_layoutManager)) {
    return;
  }

  // Track the last font size that satisfies BOTH:
  // - text is not overflow/truncated
  // - if line-range is enabled, the resulting line count stays within [startLine, endLine]
  CGFloat lastValidFontSize = -1.f;
  NSInteger initialLines = [self numberOfVisibleLines];
  if (![self isTextContentOverflow] &&
      (!hasLineRangeConstraint || (initialLines >= startLine && initialLines <= endLine))) {
    lastValidFontSize = currentFontSize;
  }

  // Phase 1 (shrink): keep shrinking until it fits, OR (for line-range) until lineCount <= endLine.
  while ([self isTextContentOverflow] ||
         (hasLineRangeConstraint && [self numberOfVisibleLines] > endLine)) {
    CGFloat smallerFontSize = [self findSmallerFontSize:currentFontSize
                                            presetSizes:presetSizes
                                                minSize:minSize
                                                   step:step];
    if (smallerFontSize < 0) {
      break;
    }
    [self ensureLayoutWithFontSize:smallerFontSize textRange:textRange];
    currentFontSize = smallerFontSize;
    NSInteger lines = [self numberOfVisibleLines];
    if (![self isTextContentOverflow] &&
        (!hasLineRangeConstraint || (lines >= startLine && lines <= endLine))) {
      lastValidFontSize = currentFontSize;
    }
  }

  // If shrinking still can't make text fit:
  // - Without line-range: keep the best-effort result (usually minSize), preserving legacy
  //   auto-font-size behavior.
  // - With line-range: treat it as "no feasible solution in the configured range" and revert.
  if ([self isTextContentOverflow]) {
    if (hasLineRangeConstraint) {
      if (lastValidFontSize >= 0) {
        [self ensureLayoutWithFontSize:lastValidFontSize textRange:textRange];
      } else {
        [self ensureLayoutWithFontSize:originalFontSize textRange:textRange];
      }
    }
    return;
  }
  if (hasLineRangeConstraint && [self numberOfVisibleLines] > endLine) {
    if (lastValidFontSize >= 0) {
      [self ensureLayoutWithFontSize:lastValidFontSize textRange:textRange];
    } else {
      [self ensureLayoutWithFontSize:originalFontSize textRange:textRange];
    }
    return;
  }

  // Phase 2 (grow): try to increase font size to find the largest valid one within the range.
  // If we become invalid (overflow or lineCount > endLine), revert to lastValidFontSize.
  while (true) {
    CGFloat largerFontSize = [self findLargerFontSize:currentFontSize
                                          presetSizes:presetSizes
                                              maxSize:maxSize
                                                 step:step];
    if (largerFontSize < 0) {
      break;
    }
    [self ensureLayoutWithFontSize:largerFontSize textRange:textRange];
    if ([self isTextContentOverflow] ||
        (hasLineRangeConstraint && [self numberOfVisibleLines] > endLine)) {
      if (lastValidFontSize >= 0) {
        [self ensureLayoutWithFontSize:lastValidFontSize textRange:textRange];
      } else {
        [self ensureLayoutWithFontSize:originalFontSize textRange:textRange];
      }
      break;
    }
    currentFontSize = largerFontSize;
    if (!hasLineRangeConstraint || [self numberOfVisibleLines] >= startLine) {
      lastValidFontSize = currentFontSize;
    }
  }

  // For strict line-range semantics: if we never found a valid font size that stays within the
  // selected line-range, treat the property as ineffective and revert.
  if (hasLineRangeConstraint && lastValidFontSize < 0) {
    [self ensureLayoutWithFontSize:originalFontSize textRange:textRange];
  }
}

- (void)ensureLayoutWithFontSize:(CGFloat)fontSize textRange:(NSRange)textRange {
  [_textStorage enumerateAttribute:NSFontAttributeName
                           inRange:textRange
                           options:NSAttributedStringEnumerationLongestEffectiveRangeNotRequired
                        usingBlock:^(UIFont *font, NSRange range, BOOL *_Nonnull stop) {
                          UIFont *anotherFont = [font fontWithSize:fontSize];
                          [_textStorage addAttribute:NSFontAttributeName
                                               value:anotherFont
                                               range:range];
                        }];
  [_layoutManager ensureLayoutForTextContainer:_textContainer];
  _calculatedSize = [_layoutManager usedRectForTextContainer:_textContainer].size;
}

- (CGFloat)findLargerFontSize:(CGFloat)currentFontSize
                  presetSizes:(NSArray *)presetSizes
                      maxSize:(CGFloat)maxSize
                         step:(CGFloat)step {
  NSArray *fontSizes = presetSizes;
  if (fontSizes != nil) {
    for (NSUInteger i = 0; i < fontSizes.count; i++) {
      CGFloat fontSize = [fontSizes[i] floatValue];
      if (fontSize > currentFontSize) {
        return fontSize;
      }
    }
  } else {
    CGFloat largerFontSize = currentFontSize + step;
    if (largerFontSize <= maxSize) {
      return largerFontSize;
    }
  }

  return -1.f;
}

- (CGFloat)findSmallerFontSize:(CGFloat)currentFontSize
                   presetSizes:(NSArray *)presetSizes
                       minSize:(CGFloat)minSize
                          step:(CGFloat)step {
  NSArray *fontSizes = presetSizes;
  if (fontSizes != nil) {
    for (NSInteger i = fontSizes.count - 1; i >= 0; i--) {
      CGFloat fontSize = [fontSizes[i] floatValue];
      if (fontSize < currentFontSize) {
        return fontSize;
      }
    }
  } else {
    CGFloat smallerFontSize = currentFontSize - step;
    if (smallerFontSize >= minSize) {
      return smallerFontSize;
    }
  }

  return -1.f;
}

- (NSArray *)resolveAutoFontSizeLineRange:(NSInteger)lineCount {
  NSArray *lineRanges = self.layoutSpec.textStyle.autoFontSizeLineRanges;
  if (lineCount <= 0 || lineRanges.count == 0) {
    return nil;
  }
  for (NSUInteger i = 0; i < lineRanges.count; i++) {
    if (![lineRanges[i] isKindOfClass:[NSArray class]]) {
      continue;
    }
    NSArray *range = lineRanges[i];
    if (range.count < 4) {
      continue;
    }
    NSInteger startLine = [range[0] integerValue];
    NSInteger endLine = [range[1] integerValue];
    if (startLine <= 0 || endLine < startLine) {
      continue;
    }
    if (lineCount >= startLine && lineCount <= endLine) {
      return range;
    }
  }
  return nil;
}

- (BOOL)isTextContentOverflow {
  return _calculatedSize.width > self.layoutSpec.width ||
         (self.layoutSpec.heightMode != LynxMeasureModeIndefinite &&
          _calculatedSize.height > self.layoutSpec.height) ||
         layoutManagerIsTruncated(_layoutManager);
}

- (void)genSubSpan {
  __block NSMutableArray<LynxEventTargetSpan *> *subSpan = [NSMutableArray new];
  NSAttributedString *attrStr = [self.textStorage copy];

  [attrStr
      enumerateAttribute:LynxInlineTextShadowNodeSignKey
                 inRange:NSMakeRange(0, attrStr.length)
                 options:NSAttributedStringEnumerationLongestEffectiveRangeNotRequired
              usingBlock:^(LynxShadowNode *node, NSRange range, BOOL *_Nonnull stop) {
                if (!node) {
                  return;
                }
                // split range by newline, don't need the rect of newline
                NSString *str = [attrStr.string substringWithRange:range];
                NSMutableArray *ranges = [NSMutableArray array];
                NSRange newlineRange =
                    [str rangeOfCharacterFromSet:[NSCharacterSet newlineCharacterSet]];
                if (newlineRange.location == NSNotFound) {
                  [ranges addObject:[NSValue valueWithRange:range]];
                } else {
                  NSRange lastNewlineRange = NSMakeRange(0, 0);
                  while (newlineRange.location != NSNotFound) {
                    NSRange remainRange =
                        NSMakeRange(newlineRange.location + newlineRange.length,
                                    range.length - newlineRange.location - newlineRange.length);
                    [ranges addObject:[NSValue
                                          valueWithRange:NSMakeRange(range.location +
                                                                         lastNewlineRange.location +
                                                                         lastNewlineRange.length,
                                                                     newlineRange.location -
                                                                         lastNewlineRange.location -
                                                                         lastNewlineRange.length)]];
                    lastNewlineRange = newlineRange;
                    newlineRange = [str rangeOfCharacterFromSet:[NSCharacterSet newlineCharacterSet]
                                                        options:NSRegularExpressionSearch
                                                          range:remainRange];
                  }
                  [ranges
                      addObject:[NSValue
                                    valueWithRange:NSMakeRange(
                                                       range.location + lastNewlineRange.location +
                                                           lastNewlineRange.length,
                                                       range.length - lastNewlineRange.location -
                                                           lastNewlineRange.length)]];
                }

                for (NSUInteger i = 0; i < [ranges count]; i++) {
                  NSRange characterRange = [ranges[i] rangeValue];
                  if (characterRange.length == 0) {
                    continue;
                  }
                  // If noncontiguous layout is not enabled, this method forces the generation of
                  // glyphs for all characters up to and including the end of the specified range.
                  NSRange glyphRange = [_layoutManager glyphRangeForCharacterRange:characterRange
                                                              actualCharacterRange:NULL];
                  // since text can be breaked by NSLayoutManager for newline
                  // here we need to fetch precise sub range rect
                  [_layoutManager
                      enumerateEnclosingRectsForGlyphRange:glyphRange
                                  withinSelectedGlyphRange:NSMakeRange(NSNotFound, 0)
                                           inTextContainer:_textContainer
                                                usingBlock:^(CGRect rect, BOOL *_Nonnull stop) {
                                                  [subSpan addObject:[[LynxEventTargetSpan alloc]
                                                                         initWithShadowNode:node
                                                                                      frame:rect]];
                                                }];
                }
              }];

  if ([subSpan count] > 0) {
    _subSpan = subSpan;
  }
}

- (nullable NSNumber *)inlineTextEventTargetAtPoint:(CGPoint)point {
  if (_textStorage.length == 0 || _layoutManager.numberOfGlyphs == 0) {
    return nil;
  }
  CGPoint textPoint = CGPointMake(point.x - _offsetX, point.y);
  NSUInteger glyphIndex = [_layoutManager glyphIndexForPoint:textPoint
                                             inTextContainer:_textContainer];
  if (!NSLocationInRange(glyphIndex, [self visibleGlyphRange])) {
    return nil;
  }
  CGRect rect = [_layoutManager boundingRectForGlyphRange:NSMakeRange(glyphIndex, 1)
                                          inTextContainer:_textContainer];
  // TextKit returns the nearest glyph even when the point is outside the text.
  if (!CGRectContainsPoint(rect, textPoint)) {
    return nil;
  }
  NSUInteger index = [_layoutManager characterIndexForGlyphAtIndex:glyphIndex];
  if (index >= _textStorage.length || [_textStorage attribute:NSAttachmentAttributeName
                                                      atIndex:index
                                               effectiveRange:NULL] != nil) {
    // Inline images and views must reach the native child hit test, even when
    // their placeholder inherits a clickable outer text's attributes.
    return nil;
  }
  return [_textStorage attribute:kLynxInlineTextEventTargetSignKey
                         atIndex:index
                  effectiveRange:NULL];
}

- (NSInteger)numberOfVisibleLines {
  return [self countVisibleLinesWithLastGlyphRange:NULL lastLineBottom:NULL];
}

- (NSInteger)countVisibleLinesWithLastGlyphRange:(NSRange *_Nullable)lastLine
                                  lastLineBottom:(CGFloat *_Nullable)lastLineBottom {
  BOOL heightIsLimited = _layoutSpec.heightMode != LynxMeasureModeIndefinite;
  __block NSInteger count = 0;
  __block CGFloat height = 0;
  [_layoutManager enumerateLineFragmentsForGlyphRange:[self visibleGlyphRange]
                                           usingBlock:^(CGRect rect, CGRect usedRect,
                                                        NSTextContainer *container, NSRange glyphs,
                                                        BOOL *stop) {
                                             height += rect.size.height;
                                             *stop = heightIsLimited &&
                                                     height > self->_layoutSpec.height;
                                             // Keep the first line even when it is taller than the
                                             // available height.
                                             if (!*stop || count == 0) {
                                               ++count;
                                               if (lastLine) {
                                                 *lastLine = glyphs;
                                               }
                                               if (lastLineBottom) {
                                                 *lastLineBottom = CGRectGetMaxY(usedRect);
                                               }
                                             }
                                           }];
  return count;
}

- (NSRange)visibleGlyphRange {
  return [self.layoutManager glyphRangeForTextContainer:_textContainer];
}

- (CGFloat)truncationTokenWidth {
  NS_VALID_UNTIL_END_OF_SCOPE NSTextStorage *storage =
      [[NSTextStorage alloc] initWithAttributedString:_truncationToken];
  LynxTextLayoutManager *layoutManager = [LynxTextLayoutManager new];
  layoutManager.usesFontLeading = NO;
  [storage addLayoutManager:layoutManager];
  NSTextContainer *container =
      [self createTextContainerWithSize:CGSizeMake(CGFLOAT_MAX, CGFLOAT_MAX) spec:_layoutSpec];
  [layoutManager addTextContainer:container];
  [layoutManager ensureLayoutForTextContainer:container];
  return [layoutManager usedRectForTextContainer:container].size.width;
}

- (void)handleInlineTruncation {
  if (_textStorage.length == 0 || _truncationToken.length == 0) {
    return;
  }

  NSRange lastLineGlyphs;
  if ([self countVisibleLinesWithLastGlyphRange:&lastLineGlyphs lastLineBottom:NULL] > 0 &&
      [self truncateLineIfNeeded:lastLineGlyphs]) {
    return;
  }
}

- (BOOL)isTruncatedBeforeAppendingToken {
  if (_textContainer.lineBreakMode != NSLineBreakByClipping) {
    return layoutManagerIsTruncated(_layoutManager);
  }

  // Clipping can include the entire paragraph in the last fragment and cap its used width.
  // Tail truncation exposes the overflow at the same size, including a partially clipped glyph.
  _textContainer.lineBreakMode = NSLineBreakByTruncatingTail;
  BOOL truncated = layoutManagerIsTruncated(_layoutManager);
  _textContainer.lineBreakMode = NSLineBreakByClipping;
  [_layoutManager ensureLayoutForTextContainer:_textContainer];
  return truncated;
}

- (BOOL)truncateLineIfNeeded:(NSRange)lastLineGlyphs {
  NSUInteger originalLength = _textStorage.length;
  NSRange lastLine = [_layoutManager characterRangeForGlyphRange:lastLineGlyphs
                                                actualGlyphRange:NULL];
  if (NSMaxRange(lastLine) >= originalLength && _calculatedSize.width <= _layoutSpec.width &&
      ![self isTruncatedBeforeAppendingToken]) {
    return NO;
  }
  CGFloat remainingWidth = _layoutSpec.width - [self truncationTokenWidth];
  if (remainingWidth < 0) {
    return NO;
  }
  NSUInteger truncationPositionIndex = [self truncationIndexForLastLine:lastLine
                                                         availableWidth:remainingWidth];

  NSUInteger lineStart = lastLine.location;
  NSCharacterSet *nonWhitespace = NSCharacterSet.whitespaceAndNewlineCharacterSet.invertedSet;
  while (YES) {
    NSRange prefix = NSMakeRange(lineStart, truncationPositionIndex - lineStart);
    NSRange lastCharacter = [_textStorage.string rangeOfCharacterFromSet:nonWhitespace
                                                                 options:NSBackwardsSearch
                                                                   range:prefix];
    truncationPositionIndex =
        lastCharacter.location == NSNotFound ? lineStart : NSMaxRange(lastCharacter);
    [self ensureTextRenderLayoutAfterTruncated:truncationPositionIndex];
    if (truncationPositionIndex == lineStart ||
        ![self isTextOverflowAfterTruncated:lastLineGlyphs.location]) {
      break;
    }
    truncationPositionIndex =
        [_textStorage.string rangeOfComposedCharacterSequenceAtIndex:truncationPositionIndex - 1]
            .location;
  }

  _ellipsisCount = originalLength - truncationPositionIndex;
  return YES;
}

- (NSUInteger)truncationIndexForLastLine:(NSRange)lastLine availableWidth:(CGFloat)availableWidth {
  if (availableWidth <= 0) {
    return lastLine.location;
  }

  NSMutableParagraphStyle *style = [[_textStorage attribute:NSParagraphStyleAttributeName
                                                    atIndex:lastLine.location
                                             effectiveRange:NULL] mutableCopy]
                                       ?: [NSMutableParagraphStyle new];
  style.lineBreakMode = NSLineBreakByCharWrapping;
  if (style.firstLineHeadIndent != style.headIndent) {
    NSUInteger paragraphStart;
    [_textStorage.string getParagraphStart:&paragraphStart
                                       end:NULL
                               contentsEnd:NULL
                                  forRange:NSMakeRange(lastLine.location, 0)];
    if (paragraphStart != lastLine.location) {
      style.firstLineHeadIndent = style.headIndent;
    }
  }

  // Shape just the first line in a vertically unbounded container, including any attachments.
  NSTextStorage *lineStorage = [NSTextStorage new];
  NSLayoutManager *layoutManager = [NSLayoutManager new];
  layoutManager.usesFontLeading = NO;
  NSTextContainer *container =
      [[NSTextContainer alloc] initWithSize:CGSizeMake(availableWidth, CGFLOAT_MAX)];
  container.lineFragmentPadding = 0;
  [lineStorage addLayoutManager:layoutManager];
  [layoutManager addTextContainer:container];

  // Start with the word-wrapped line and one extra character. Double the sample only if it fits.
  NSUInteger start = lastLine.location;
  NSUInteger chunkLength = lastLine.length + 1;
  while (start < _textStorage.length) {
    NSUInteger lastIndex = start + MIN(chunkLength, _textStorage.length - start) - 1;
    NSUInteger end =
        NSMaxRange([_textStorage.string rangeOfComposedCharacterSequenceAtIndex:lastIndex]);
    NSRange chunk = NSMakeRange(start, end - start);
    NSUInteger offset = lineStorage.length;
    [lineStorage beginEditing];
    [lineStorage appendAttributedString:[_textStorage attributedSubstringFromRange:chunk]];
    [lineStorage addAttribute:NSParagraphStyleAttributeName
                        value:style
                        range:NSMakeRange(offset, chunk.length)];
    [lineStorage endEditing];

    NSRange glyphs;
    [layoutManager lineFragmentRectForGlyphAtIndex:0 effectiveRange:&glyphs];
    NSUInteger count = NSMaxRange([layoutManager characterRangeForGlyphRange:glyphs
                                                            actualGlyphRange:NULL]);
    NSUInteger firstLength = [lineStorage.string rangeOfComposedCharacterSequenceAtIndex:0].length;
    NSRange firstGlyphs = [layoutManager glyphRangeForCharacterRange:NSMakeRange(0, firstLength)
                                                actualCharacterRange:NULL];
    CGRect firstClusterBounding = [layoutManager boundingRectForGlyphRange:firstGlyphs
                                                           inTextContainer:container];
    // TextKit can place an over-wide composed character cluster on the first line. If that
    // cluster fills the available width, there is no room for any visible character before the
    // truncation token.
    if (firstClusterBounding.size.width >= availableWidth - 0.001f) {
      return lastLine.location;
    }
    if (count < lineStorage.length) {
      return lastLine.location +
             [lineStorage.string rangeOfComposedCharacterSequenceAtIndex:count].location;
    }
    start = end;
    chunkLength = lineStorage.length;
  }
  return start;
}

- (BOOL)isTextOverflowAfterTruncated:(NSInteger)lastLineStartIndex {
  NSRange lastLineGlyphRange;
  CGRect usedRect = [_layoutManager lineFragmentUsedRectForGlyphAtIndex:lastLineStartIndex
                                                         effectiveRange:&lastLineGlyphRange];
  NSRange characterRange = [_layoutManager characterRangeForGlyphRange:lastLineGlyphRange
                                                      actualGlyphRange:NULL];
  return NSMaxRange(characterRange) < _textStorage.length ||
         (_layoutSpec.widthMode != LynxMeasureModeIndefinite &&
          usedRect.size.width > _layoutSpec.width);
}

- (void)ensureTextRenderLayoutAfterTruncated:(NSUInteger)truncationPositionIndex {
  NSUInteger length = _textStorage.length;
  if (truncationPositionIndex >= length) {
    return;
  }

  NSRange tail = NSMakeRange(truncationPositionIndex, length - truncationPositionIndex);
  [_layoutManager invalidateDisplayForCharacterRange:tail];
  [_textStorage beginEditing];
  [_textStorage replaceCharactersInRange:tail withAttributedString:_truncationToken];
  if (self.layoutTruncationBlock) {
    self.layoutTruncationBlock(_textStorage);
  }
  [_textStorage endEditing];

  [_layoutManager ensureLayoutForTextContainer:_textContainer];
  _calculatedSize = [_layoutManager usedRectForTextContainer:_textContainer].size;
}

/**
 * This method is designed to work around an ellipsis error in text layout.
 * In versions above iOS 18, text omission may cause an exception, which is manifested as only one
 * character and ellipsis displayed in the last line of text. This issue is related to the text
 * content and text width limit, and it is likely to be triggered when the omission position is a
 * full-width symbol. The method only executes its logic on iOS 18.0 and above.
 */
- (void)workaroundEllipsisError {
  if (@available(iOS 18.0, *)) {
    if (_layoutSpec.textOverflow != LynxTextOverflowEllipsis ||
        _layoutSpec.widthMode == LynxMeasureModeIndefinite) {
      return;
    }
    NSRange truncatedRange = [_layoutManager
        truncatedGlyphRangeInLineFragmentForGlyphAtIndex:_layoutManager.numberOfGlyphs - 1];
    if (truncatedRange.location == NSNotFound) {
      return;
    }

    __block NSRange lastLineGlyphRange = NSMakeRange(0, 0);
    [_layoutManager
        enumerateLineFragmentsForGlyphRange:NSMakeRange(0, _layoutManager.numberOfGlyphs)
                                 usingBlock:^(CGRect rect, CGRect usedRect,
                                              NSTextContainer *_Nonnull textContainer,
                                              NSRange glyphRange, BOOL *_Nonnull stop) {
                                   lastLineGlyphRange = glyphRange;
                                 }];
    // Check if the truncated glyph is at the expected position in the last line.
    // In case of an exception, only one glyph and ellipsis will be displayed on the last line.
    if (truncatedRange.location != lastLineGlyphRange.location + 1) {
      return;
    }
    CGPoint truncatedGlyphPoint = [_layoutManager locationForGlyphAtIndex:truncatedRange.location];
    CGPoint lastLineStartPoint =
        [_layoutManager locationForGlyphAtIndex:lastLineGlyphRange.location];
    if (fabs(truncatedGlyphPoint.x - lastLineStartPoint.x) * 3 > _layoutSpec.width) {
      return;
    }
    // Append the space attributed string to the text storage.
    // This may change the text layout and potentially fix the ellipsis issue.
    NSAttributedString *spaceString = [[NSAttributedString alloc] initWithString:@" "];
    [_textStorage appendAttributedString:spaceString];
    [_layoutManager ensureLayoutForTextContainer:_textContainer];
  }
}

- (void)handleEllipsisDirectionAndNewline:(LynxLayoutSpec *)spec {
  if (spec.textOverflow != LynxTextOverflowEllipsis || _truncationToken.length > 0) {
    return;
  }

  __block NSUInteger truncatedLocation = NSNotFound;
  if (spec.textStyle.direction != NSWritingDirectionNatural) {
    [_layoutManager
        enumerateLineFragmentsForGlyphRange:NSMakeRange(0, _layoutManager.textStorage.length)
                                 usingBlock:^(CGRect rect, CGRect usedRect,
                                              NSTextContainer *_Nonnull textContainer,
                                              NSRange glyphRange, BOOL *_Nonnull stop) {
                                   NSRange truncatedRange = [self->_layoutManager
                                       truncatedGlyphRangeInLineFragmentForGlyphAtIndex:
                                           glyphRange.location];
                                   if (truncatedRange.location != NSNotFound) {
                                     truncatedLocation = truncatedRange.location;
                                     *stop = YES;
                                   }
                                 }];
  }
  NSRange truncatedGlyphRange;
  if (truncatedLocation != NSNotFound) {
    truncatedGlyphRange =
        [_layoutManager truncatedGlyphRangeInLineFragmentForGlyphAtIndex:(truncatedLocation)];
  } else {
    NSRange visibleRange = [self visibleGlyphRange];
    NSUInteger glyphLength = [_layoutManager numberOfGlyphs];
    truncatedGlyphRange =
        NSMakeRange(visibleRange.location + visibleRange.length, glyphLength - visibleRange.length);
  }

  if (truncatedGlyphRange.location != NSNotFound && truncatedGlyphRange.length != 0) {
    NSRange truncatedCharacterRange =
        [_layoutManager characterRangeForGlyphRange:truncatedGlyphRange actualGlyphRange:NULL];
    // handle newline at the end of last line.
    if (truncatedCharacterRange.location > 0) {
      NSRange newlineRange = [[[_textStorage
          attributedSubstringFromRange:NSMakeRange(truncatedCharacterRange.location - 1, 1)] string]
          rangeOfCharacterFromSet:[NSCharacterSet newlineCharacterSet]];
      if (newlineRange.location != NSNotFound) {
        truncatedCharacterRange.location--;
        truncatedCharacterRange.length++;
      }
    }
    _ellipsisCount = truncatedCharacterRange.length;
    [_textStorage
        replaceCharactersInRange:truncatedCharacterRange
                      withString:[LynxTextUtils
                                     getEllpsisStringAccordingToWritingDirection:spec.textStyle
                                                                                     .direction]];
    [_layoutManager ensureLayoutForTextContainer:_textContainer];
  }
}

- (void)overrideTruncatedAttrIfNeed {
  [_layoutManager
      enumerateLineFragmentsForGlyphRange:NSMakeRange(0, _layoutManager.textStorage.length)
                               usingBlock:^(CGRect rect, CGRect usedRect,
                                            NSTextContainer *_Nonnull textContainer,
                                            NSRange glyphRange, BOOL *_Nonnull stop) {
                                 NSRange truncatedRange = [self->_layoutManager
                                     truncatedGlyphRangeInLineFragmentForGlyphAtIndex:
                                         glyphRange.location];
                                 if (truncatedRange.length == 0) {
                                   // no truncated on this line
                                   return;
                                 }
                                 truncatedRange = [self->_layoutManager
                                     characterRangeForGlyphRange:truncatedRange
                                                actualGlyphRange:NULL];

                                 NSDictionary<NSAttributedStringKey, id> *attr =
                                     [self->_layoutManager.textStorage
                                         attributesAtIndex:truncatedRange.location
                                            effectiveRange:nil];
                                 NSDictionary *baseAttr =
                                     [self->_layoutManager.textStorage attributesAtIndex:0
                                                                          effectiveRange:nil];
                                 NSMutableDictionary *overrideAttr =
                                     [NSMutableDictionary dictionaryWithDictionary:attr];
                                 overrideAttr[NSForegroundColorAttributeName] =
                                     baseAttr[NSForegroundColorAttributeName];

                                 [self->_layoutManager.textStorage
                                     setAttributes:overrideAttr
                                             range:NSMakeRange(
                                                       truncatedRange.location,
                                                       self->_layoutManager.textStorage.length -
                                                           truncatedRange.location)];

                                 *stop = YES;
                               }];
}

- (CGSize)size {
  return _calculatedSize;
}

- (CGFloat)textContentOffsetX {
  return _offsetX;
}

- (CGSize)textsize {
  return _textSize;
}

- (CGRect)textBoundingRect {
  return _textBoundingRect;
}

- (NSLayoutManager *)layoutManager {
  return _layoutManager;
}

- (NSTextStorage *)textStorage {
  return _textStorage;
}

- (void)drawTextRect:(CGRect)bounds padding:(UIEdgeInsets)padding border:(UIEdgeInsets)border {
  NSTextContainer *textContainer = _layoutManager.textContainers.firstObject;
  NSRange glyphRange = [_layoutManager glyphRangeForTextContainer:textContainer];
  CGPoint origin = bounds.origin;
  origin.x += (padding.left + border.left);
  origin.y += (padding.top + border.top);
  // issue: #2129
  // do a little translate on x-axis to make text content render at center
  origin.x += _offsetX;
  if ([_layoutManager isKindOfClass:[LynxTextLayoutManager class]]) {
    LynxTextLayoutManager *temp = (LynxTextLayoutManager *)_layoutManager;
    temp.glyphCount = 0;
    temp.preEndPosition = CGPointZero;
    temp.preDrawableRange = NSMakeRange(0, 0);
  }
  [_layoutManager drawBackgroundForGlyphRange:glyphRange atPoint:origin];
  [_layoutManager drawGlyphsForGlyphRange:glyphRange atPoint:origin];
}

- (void)drawRect:(CGRect)bounds padding:(UIEdgeInsets)padding border:(UIEdgeInsets)border {
  if ([_layoutManager isKindOfClass:[LynxTextLayoutManager class]]) {
    ((LynxTextLayoutManager *)_layoutManager).isGradientOpt = _isGradientOpt;
    [(id)_layoutManager
        setTextBoundingRectSize:CGSizeMake(
                                    MAX(_calculatedSize.width, _textBoundingRect.size.width),
                                    MAX(_calculatedSize.height, _textBoundingRect.size.height))];
  }

  [self drawTextRect:bounds padding:padding border:border];
}

- (void)setOverflowOffset:(CGPoint)offset {
  if ([_layoutManager isKindOfClass:[LynxTextLayoutManager class]]) {
    [(id)_layoutManager setOverflowOffset:offset];
  }
}

- (NSTextContainer *)createTextContainerWithSize:(CGSize)inputSize spec:(LynxLayoutSpec *)spec {
  NSTextContainer *textContainer = [[NSTextContainer alloc] initWithSize:inputSize];
  // lineFragmentPadding default is 5.0
  textContainer.lineFragmentPadding = 0;
  // ellipsis mode
  if (spec.textOverflow == LynxTextOverflowEllipsis) {
    textContainer.lineBreakMode = NSLineBreakByTruncatingTail;
  } else {
    if (spec.enableNewClipMode) {
      textContainer.lineBreakMode = NSLineBreakByWordWrapping;
    } else {
      textContainer.lineBreakMode = NSLineBreakByClipping;
    }
  }
  // max-line 0 means no limits
  if (spec.whiteSpace == LynxWhiteSpaceNowrap) {
    textContainer.maximumNumberOfLines = 1;
  } else if (spec.maxLineNum != LynxNumberNotSet) {
    textContainer.maximumNumberOfLines = spec.maxLineNum;
  } else {
    textContainer.maximumNumberOfLines = 0;
  }
  return textContainer;
}

@end

// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// cSpell:ignore liga slnt

#import <CoreText/CoreText.h>
#import <Lynx/LynxBaseTextShadowNode.h>
#import <Lynx/LynxFontFaceManager.h>
#import <Lynx/LynxInlineTextShadowNode.h>
#import <Lynx/LynxInlineTruncationShadowNode.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxTextRenderManager.h>
#import <Lynx/LynxTextRenderer.h>
#import <Lynx/LynxTextShadowNode.h>
#import <Lynx/LynxTextUtils.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxUIText.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>

@interface LynxFontFaceManager (FontFeatureSettingsTesting)
+ (NSArray *)getFontFeatureAttribute:(NSArray *)fontFeatureSettings;
+ (NSDictionary *)getFontVariationAttribute:(NSArray *)fontVariationSettings
                          fontOpticalSizing:(BOOL)fontOpticalSizing
                                   fontSize:(CGFloat)fontSize;
@end

@interface LynxTextRenderer (LynxInlineEventTarget)
- (nullable NSNumber *)inlineTextEventTargetAtPoint:(CGPoint)point;
@end

@interface LynxTextRendererUnitTest : XCTestCase {
  LynxTextRenderer *textRender;
}

@end
@implementation LynxTextRendererUnitTest

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
  NSString *str = @"This is test text.\nUse render function to get text width and height.";
  NSDictionary *attributesDic = @{
    NSFontAttributeName : [UIFont systemFontOfSize:25],
    NSForegroundColorAttributeName : [UIColor redColor],
  };
  NSMutableAttributedString *mutableAttributeStr =
      [[NSMutableAttributedString alloc] initWithString:str attributes:attributesDic];
  [mutableAttributeStr addAttribute:LynxInlineTextShadowNodeSignKey
                              value:[[LynxBaseTextShadowNode alloc] initWithSign:1 tagName:@"text"]
                              range:NSMakeRange(0, mutableAttributeStr.length)];
  LynxTextStyle *textStyle = [LynxTextStyle new];
  textStyle.fontSize = 25;
  LynxLayoutSpec *spec = [[LynxLayoutSpec alloc] initWithWidth:100.f
                                                        height:100.f
                                                     widthMode:LynxMeasureModeDefinite
                                                    heightMode:LynxMeasureModeIndefinite
                                                  textOverflow:LynxTextOverflowEllipsis
                                                      overflow:LynxNoOverflow
                                                    whiteSpace:LynxWhiteSpaceNormal
                                                    maxLineNum:NAN
                                                 maxTextLength:NAN
                                                     textStyle:textStyle
                                        enableTailColorConvert:FALSE];
  textRender = [[LynxTextRenderer alloc] initWithAttributedString:mutableAttributeStr
                                                       layoutSpec:spec];
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
  textRender = NULL;
}

- (void)testOpenTypeFontFeaturesPreserveTagsAndValues {
  NSArray *settings = @[ @"liga", @0, @"kern", @1, @"cv01", @2, @"ss20", @1 ];
  // UIKit resolves supported features and can replace tags with AAT selectors.
  // Check the complete CSS input before that platform-specific normalization.
  NSArray *features = [LynxFontFaceManager getFontFeatureAttribute:settings];
  XCTAssertEqual(features.count, 4u);
  for (NSUInteger i = 0; i < features.count; ++i) {
    XCTAssertEqualObjects(features[i][(__bridge NSString *)kCTFontOpenTypeFeatureTag],
                          settings[2 * i]);
    XCTAssertEqualObjects(features[i][(__bridge NSString *)kCTFontOpenTypeFeatureValue],
                          settings[2 * i + 1]);
  }
}

- (void)testOpenTypeFontFeaturesIgnoreMalformedPairs {
  // cSpell:ignore liga
  NSArray *features = [LynxFontFaceManager getFontFeatureAttribute:@[
    @42, @1, @"liga", NSNull.null, @"kern", @-1, @"cv01", @2, @"unpaired"
  ]];
  XCTAssertEqual(features.count, 1u);
  XCTAssertEqualObjects(features[0][(__bridge NSString *)kCTFontOpenTypeFeatureTag], @"cv01");
  XCTAssertEqualObjects(features[0][(__bridge NSString *)kCTFontOpenTypeFeatureValue], @2);
}

- (void)testFontVariationSettingsAcceptStringAxes {
  NSDictionary *axes =
      [LynxFontFaceManager getFontVariationAttribute:@[ @"wght", @750, @"slnt", @(-2.5) ]
                                   fontOpticalSizing:NO
                                            fontSize:32];
  XCTAssertEqualObjects(axes[@(0x77676874)], @750);     // wght
  XCTAssertEqualObjects(axes[@(0x736c6e74)], @(-2.5));  // slnt
}

- (void)testFontVariationSettingsSkipInvalidPairsAndKeepOpticalSizing {
  NSArray *settings = @[
    @42, @1, @"bad", @2, @"wght", NSNull.null, @"slnt", @(NAN), @"wdth", @85, @"opsz", @11,
    @"wgh\n", @400, @"unpaired"
  ];
  NSDictionary *axes = [LynxFontFaceManager getFontVariationAttribute:settings
                                                    fontOpticalSizing:YES
                                                             fontSize:24];
  XCTAssertEqual(axes.count, 2u);
  XCTAssertEqualObjects(axes[@(0x77647468)], @85);  // wdth
  XCTAssertEqualObjects(axes[@(0x6f70737a)], @24);  // opsz
}

- (void)testFontVariationSettingsRequireStringTagsAndFiniteNumericValues {
  NSArray *settings = @[
    @"1234", @125, @"1234", @250, @1234, @900, @"wdth", @"85", @"wght", @(INFINITY), @"slnt",
    @(-INFINITY), @"wgh\u00e9", @400
  ];
  NSDictionary *axes = [LynxFontFaceManager getFontVariationAttribute:settings
                                                    fontOpticalSizing:NO
                                                             fontSize:24];
  XCTAssertEqualObjects(axes, (@{@(0x31323334) : @250}));
}

- (void)testFontVariationSettingsReachCoreText {
  UIFont *baseFont = [UIFont systemFontOfSize:24];
  NSNumber *weightKey = @(0x77676874);
  NSNumber *opticalSizeKey = @(0x6f70737a);
  NSArray *supportedAxes = CFBridgingRelease(CTFontCopyVariationAxes((__bridge CTFontRef)baseFont));
  NSArray *axisKeys =
      [supportedAxes valueForKey:(__bridge NSString *)kCTFontVariationAxisIdentifierKey];
  XCTSkipUnless([axisKeys containsObject:weightKey] && [axisKeys containsObject:opticalSizeKey],
                @"The system font must support both weight and optical size.");

  NSString *weightTag = [NSString stringWithUTF8String:"wght"];
  UIFont *light = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                          fontVariationSettings:@[ weightTag, @300, @"opsz", @17 ]
                                            fontFeatureSettings:nil
                                              fontOpticalSizing:NO];
  UIFont *heavy = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                          fontVariationSettings:@[ weightTag, @750, @"opsz", @17 ]
                                            fontFeatureSettings:nil
                                              fontOpticalSizing:YES];
  XCTAssertNotNil(light);
  XCTAssertNotNil(heavy);
  if (!light || !heavy) return;
  NSDictionary *lightAxes = CFBridgingRelease(CTFontCopyVariation((__bridge CTFontRef)light));
  NSDictionary *heavyAxes = CFBridgingRelease(CTFontCopyVariation((__bridge CTFontRef)heavy));
  XCTAssertEqualObjects(lightAxes[weightKey], @300);
  XCTAssertEqualObjects(heavyAxes[weightKey], @750);
  XCTAssertEqualObjects(lightAxes[opticalSizeKey], @17);
  XCTAssertEqualObjects(heavyAxes[opticalSizeKey], @(baseFont.pointSize));
  XCTAssertEqual(heavy.pointSize, baseFont.pointSize);
}

- (void)testFontVariationSettingsDoNotMutateTheBaseFontOnReset {
  UIFont *baseFont = [UIFont systemFontOfSize:24];
  NSDictionary *originalAxes = CFBridgingRelease(CTFontCopyVariation((__bridge CTFontRef)baseFont));
  UIFont *varied = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                           fontVariationSettings:@[ @"wght", @750 ]
                                             fontFeatureSettings:nil
                                               fontOpticalSizing:NO];
  XCTAssertNotNil(varied);
  UIFont *reset = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                          fontVariationSettings:nil
                                            fontFeatureSettings:nil
                                              fontOpticalSizing:NO];
  XCTAssertEqual(reset, baseFont);
  XCTAssertEqualObjects(CFBridgingRelease(CTFontCopyVariation((__bridge CTFontRef)baseFont)),
                        originalAxes);
}

- (void)testOpenTypeFontFeaturesPreserveSystemFontAndTraits {
  for (UIFont *baseFont in @[ [UIFont systemFontOfSize:25], [UIFont boldSystemFontOfSize:25] ]) {
    UIFont *font = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                           fontVariationSettings:nil
                                             fontFeatureSettings:@[ @"tnum", @1 ]
                                               fontOpticalSizing:NO];
    XCTAssertEqualObjects(font.fontName, baseFont.fontName);
    XCTAssertEqualObjects(font.familyName, baseFont.familyName);
    XCTAssertEqual(font.pointSize, baseFont.pointSize);
    XCTAssertEqual(font.fontDescriptor.symbolicTraits, baseFont.fontDescriptor.symbolicTraits);

    NSDictionary *attributes = @{NSFontAttributeName : font};
    XCTAssertEqualWithAccuracy([@"1111" sizeWithAttributes:attributes].width,
                               [@"0000" sizeWithAttributes:attributes].width, 0.01);
  }
}

- (void)testOpenTypeFontFeaturesResetToBaseFont {
  UIFont *baseFont = [UIFont systemFontOfSize:25];
  UIFont *font = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                         fontVariationSettings:nil
                                           fontFeatureSettings:nil
                                             fontOpticalSizing:NO];
  XCTAssertEqual(font, baseFont);
  font = [LynxFontFaceManager generateFontWithBaseFont:baseFont
                                 fontVariationSettings:nil
                                   fontFeatureSettings:@[]
                                     fontOpticalSizing:NO];
  XCTAssertEqualObjects(font.fontName, baseFont.fontName);
  XCTAssertEqual(font.pointSize, baseFont.pointSize);
  XCTAssertEqual([LynxFontFaceManager getFontFeatureAttribute:@[]].count, 0u);
}

- (void)testReleaseTextRenderIsPerSignAndIdempotent {
  LynxTextRenderManager *manager = [LynxTextRenderManager new];
  LynxAttributedTextBundle *first = [LynxAttributedTextBundle new];
  LynxAttributedTextBundle *second = [LynxAttributedTextBundle new];
  [manager putAttributedTextBundle:11 textBundle:first];
  [manager putAttributedTextBundle:22 textBundle:second];
  NSMutableDictionary *renderers = [manager valueForKey:@"textRenderDic"];
  NSMutableDictionary *bundles = [manager valueForKey:@"attributedTextBundleDic"];
  renderers[@11] = textRender;
  renderers[@22] = textRender;

  [manager releaseTextRender:11];
  [manager releaseTextRender:11];
  XCTAssertNil([manager takeTextRender:11]);
  XCTAssertNil(bundles[@11]);
  XCTAssertEqual([manager takeTextRender:22], textRender);
  XCTAssertEqual(bundles[@22], second);

  // A subsequent paragraph for the same sign is independent of the released one.
  [manager putAttributedTextBundle:11 textBundle:first];
  renderers[@11] = textRender;
  XCTAssertEqual(bundles[@11], first);
  [manager releaseTextRender:11];
  XCTAssertNil(bundles[@11]);
  XCTAssertEqual(bundles[@22], second);
}

- (void)testRelayoutWithExpandedGlyphsAndTailTruncation {
  // Thai letters mixed with Devanagari viramas can produce extra glyphs during truncation.
  NSString *text = @"\u0E01\u0E01\u094D\u0E01\u094D\u0E01\u094D\u0E01\u094D\u0E01";
  NSMutableParagraphStyle *paragraph = [NSMutableParagraphStyle new];
  paragraph.alignment = NSTextAlignmentCenter;
  paragraph.minimumLineHeight = paragraph.maximumLineHeight = 25.666666f;
  NSAttributedString *attributedText = [[NSAttributedString alloc]
      initWithString:text
          attributes:@{
            NSFontAttributeName : [UIFont fontWithName:@"PingFangSC-Regular" size:14],
            NSParagraphStyleAttributeName : paragraph,
            NSKernAttributeName : @0
          }];
  LynxTextStyle *style = [LynxTextStyle new];
  style.textAlignment = NSTextAlignmentCenter;
  for (NSNumber *mode in @[ @(LynxMeasureModeDefinite), @(LynxMeasureModeAtMost) ]) {
    LynxLayoutSpec *spec = [[LynxLayoutSpec alloc] initWithWidth:75.093330f
                                                          height:25.813334f
                                                       widthMode:mode.integerValue
                                                      heightMode:LynxMeasureModeDefinite
                                                    textOverflow:LynxTextOverflowEllipsis
                                                        overflow:LynxNoOverflow
                                                      whiteSpace:LynxWhiteSpaceNowrap
                                                      maxLineNum:-1
                                                   maxTextLength:-1
                                                       textStyle:style
                                          enableTailColorConvert:NO];
    LynxTextRenderer *renderer = [[LynxTextRenderer alloc] initWithAttributedString:attributedText
                                                                         layoutSpec:spec];
    NSLayoutManager *manager = renderer.layoutManager;
    XCTAssertNoThrow([renderer ensureTextRenderLayout]);
    XCTAssertEqual(renderer.layoutManager, manager);
    XCTAssertEqual(manager.textStorage, renderer.textStorage);
    XCTAssertEqual(manager.textContainers.count, 1u);
    XCTAssertGreaterThan(renderer.size.width, 0);
    XCTAssertGreaterThan(renderer.size.height, 0);
  }
}

- (void)testInlineEventTargetsWithoutShadowNodes {
  NSAttributedStringKey key = @"LynxInlineTextEventTargetSignKey";
  NSTextStorage *storage = textRender.textStorage;
  [storage removeAttribute:LynxInlineTextShadowNodeSignKey range:NSMakeRange(0, storage.length)];
  [storage addAttribute:key value:@101 range:NSMakeRange(0, 17)];
  [storage addAttribute:key value:@102 range:NSMakeRange(5, 2)];
  [textRender ensureTextRenderLayout];

  NSLayoutManager *layout = textRender.layoutManager;
  NSTextContainer *container = layout.textContainers.firstObject;
  for (NSNumber *index in @[ @0, @5 ]) {
    NSRange glyphs = [layout glyphRangeForCharacterRange:NSMakeRange(index.unsignedIntegerValue, 1)
                                    actualCharacterRange:NULL];
    CGRect rect = [layout boundingRectForGlyphRange:glyphs inTextContainer:container];
    CGPoint point =
        CGPointMake(CGRectGetMidX(rect) + textRender.textContentOffsetX, CGRectGetMidY(rect));
    XCTAssertEqualObjects([textRender inlineTextEventTargetAtPoint:point],
                          index.integerValue == 0 ? @101 : @102);
    [storage removeAttribute:key range:NSMakeRange(index.unsignedIntegerValue, 1)];
    XCTAssertNil([textRender inlineTextEventTargetAtPoint:point]);
  }
  XCTAssertNil([textRender inlineTextEventTargetAtPoint:CGPointMake(-100, -100)]);
}

- (void)testInlineAttachmentDoesNotHitInheritedTextTarget {
  NSTextAttachment *attachment = [NSTextAttachment new];
  attachment.bounds = CGRectMake(0, 0, 24, 24);
  NSMutableAttributedString *text = [[NSMutableAttributedString alloc] initWithString:@"A"];
  [text appendAttributedString:[NSAttributedString attributedStringWithAttachment:attachment]];
  [text appendAttributedString:[[NSAttributedString alloc] initWithString:@"B"]];
  [text addAttributes:@{
    NSFontAttributeName : [UIFont systemFontOfSize:25],
    @"LynxInlineTextEventTargetSignKey" : @101
  }
                range:NSMakeRange(0, text.length)];
  [textRender.textStorage setAttributedString:text];
  [textRender ensureTextRenderLayout];

  NSLayoutManager *layout = textRender.layoutManager;
  for (NSUInteger index = 0; index < 3; ++index) {
    NSRange glyphs = [layout glyphRangeForCharacterRange:NSMakeRange(index, 1)
                                    actualCharacterRange:NULL];
    CGRect rect = [layout boundingRectForGlyphRange:glyphs
                                    inTextContainer:layout.textContainers.firstObject];
    CGPoint point =
        CGPointMake(CGRectGetMidX(rect) + textRender.textContentOffsetX, CGRectGetMidY(rect));
    NSNumber *target = [textRender inlineTextEventTargetAtPoint:point];
    if (index == 1) {
      XCTAssertNil(target);
    } else {
      XCTAssertEqualObjects(target, @101);
    }
  }
}

- (void)disable_testGenSubSpan {
  // This is an example of a functional test case.
  // Use XCTAssert and related functions to verify your tests produce the correct results.
  [textRender genSubSpan];
  // generate four rect, the width of the second and the fourth rect is smaller than width
  // constraint
  XCTAssertTrue(textRender.subSpan.count == 4);
  // subSpan[0] is the first line, contains point (10, 10)
  XCTAssertTrue([textRender.subSpan[0] containsPoint:CGPointMake(10, 10)]);
  // subSpan[1] is the second line, the end of line is newline, doesn't contain point (99, 50)
  XCTAssertFalse([textRender.subSpan[1] containsPoint:CGPointMake(99, 50)]);
  // subSpan[3] is the last line, the end of line is blank, doesn't contain point (99,
  // textRender.size.height-10)
  XCTAssertFalse(
      [textRender.subSpan[3] containsPoint:CGPointMake(99, textRender.size.height - 10)]);
}

- (void)testInheritedTextStrokePreservesAbsoluteWidthWhenFontSizeChanges {
  CGFloat parentFontSize = 14;
  CGFloat childFontSize = 70;
  CGFloat strokeWidth = 2;
  NSDictionary<NSAttributedStringKey, id> *parentAttributes = @{
    NSFontAttributeName : [UIFont systemFontOfSize:parentFontSize],
    NSStrokeColorAttributeName : UIColor.whiteColor,
    NSStrokeWidthAttributeName : @(-strokeWidth / parentFontSize * 100),
  };

  LynxBaseTextShadowNode *child = [[LynxBaseTextShadowNode alloc] initWithSign:2 tagName:@"text"];
  child.text = @"3";
  child.textStyle.fontSize = childFontSize;
  [child layoutDidStart];

  NSAttributedString *result = [child generateAttributedString:parentAttributes
                                             withTextMaxLength:LynxNumberNotSet
                                                 withDirection:NSWritingDirectionNatural];
  NSNumber *resolvedStrokeWidth = [result attribute:NSStrokeWidthAttributeName
                                            atIndex:0
                                     effectiveRange:NULL];
  XCTAssertEqualWithAccuracy(resolvedStrokeWidth.doubleValue, -strokeWidth / childFontSize * 100,
                             0.0001);
}

- (void)setWhiteSpace:(NSNumber *)value forNode:(LynxBaseTextShadowNode *)node {
  [LynxPropsProcessor updateProp:value withKey:@"white-space" forShadowNode:node];
}

- (LynxBaseTextShadowNode *)textNode:(NSString *)text sign:(NSInteger)sign {
  LynxBaseTextShadowNode *node = [[LynxBaseTextShadowNode alloc] initWithSign:sign tagName:@"text"];
  node.text = text;
  [node layoutDidStart];
  return node;
}

- (NSAttributedString *)generatedText:(LynxBaseTextShadowNode *)node maxLength:(NSInteger)length {
  return [node generateAttributedString:nil
                      withTextMaxLength:length
                          withDirection:NSWritingDirectionNatural];
}

- (void)testSpaceCollapseDisabledPreservesWhitespace {
  NSString *text = @"one  \t\r\ntwo";
  LynxBaseTextShadowNode *node = [self textNode:text sign:1];
  XCTAssertEqualObjects([self generatedText:node maxLength:LynxNumberNotSet].string, text);
}

- (void)testSpaceCollapsePreservesSpecialSpacesAndEmoji {
  LynxBaseTextShadowNode *node = [self textNode:@"  one\t \r\n two\f  😀 &nbsp;&nbsp;\u2003\u2003  "
                                           sign:1];
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:node];
  XCTAssertEqualObjects([self generatedText:node maxLength:LynxNumberNotSet].string,
                        @" one two 😀 \u00a0\u00a0\u2003\u2003 ");
  node.text = @"new   text";
  XCTAssertEqualObjects([self generatedText:node maxLength:LynxNumberNotSet].string, @"new text");
  [self setWhiteSpace:@(LynxWhiteSpaceNormal) forNode:node];
  XCTAssertEqualObjects([self generatedText:node maxLength:LynxNumberNotSet].string, @"new   text");
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:node];
  [self setWhiteSpace:nil forNode:node];
  XCTAssertEqualObjects([self generatedText:node maxLength:LynxNumberNotSet].string, @"new   text");
}

- (void)testSpaceCollapseIsScopedToTextNode {
  LynxBaseTextShadowNode *enabled = [self textNode:@"one  two" sign:1];
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:enabled];
  LynxBaseTextShadowNode *sibling = [self textNode:@"one  two" sign:2];
  XCTAssertEqualObjects([self generatedText:enabled maxLength:LynxNumberNotSet].string, @"one two");
  XCTAssertEqualObjects([self generatedText:sibling maxLength:LynxNumberNotSet].string,
                        @"one  two");
}

- (void)testOnlyParagraphControlsSpaceCollapse {
  LynxTextShadowNode *root = [[LynxTextShadowNode alloc] initWithSign:1 tagName:@"text"];
  [root layoutDidStart];
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:root];
  [root insertChild:[self textNode:@"one " sign:2] atIndex:0];
  LynxInlineTextShadowNode *inlineNode =
      [[LynxInlineTextShadowNode alloc] initWithSign:3 tagName:@"inline-text"];
  inlineNode.text = @"  raw";
  [inlineNode layoutDidStart];
  [root insertChild:inlineNode atIndex:1];
  [root insertChild:[self textNode:@" \t two" sign:4] atIndex:2];

  [self setWhiteSpace:@(LynxWhiteSpaceNormal) forNode:inlineNode];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one raw two");
  [self setWhiteSpace:@(LynxWhiteSpaceNowrap) forNode:inlineNode];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one raw two");
  [self setWhiteSpace:nil forNode:inlineNode];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one raw two");
  [self setWhiteSpace:@(LynxWhiteSpaceNormal) forNode:root];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one   raw \t two");
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:inlineNode];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one   raw \t two");
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:root];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one raw two");
  [self setWhiteSpace:nil forNode:root];
  XCTAssertEqualObjects([self generatedText:root maxLength:LynxNumberNotSet].string,
                        @"one   raw \t two");
}

- (void)testSpaceCollapseAcrossInlineNodesPreservesAttributes {
  LynxBaseTextShadowNode *root = [self textNode:nil sign:1];
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:root];
  [root insertChild:[self textNode:@"one \t" sign:2] atIndex:0];
  [root insertChild:[self textNode:@"\r\n  " sign:3] atIndex:1];
  LynxBaseTextShadowNode *inlineNode = [self textNode:@" \t two" sign:4];
  [root insertChild:inlineNode atIndex:2];
  NSAttributedString *text = [self generatedText:root maxLength:LynxNumberNotSet];
  XCTAssertEqualObjects(text.string, @"one two");
  NSRange range;
  XCTAssertEqualObjects(
      [text attribute:LynxInlineTextShadowNodeSignKey atIndex:4 effectiveRange:&range], inlineNode);
  XCTAssertTrue(NSEqualRanges(range, NSMakeRange(4, 3)));
  // The removed spaces must not consume the text length budget.
  XCTAssertEqualObjects([self generatedText:root maxLength:7].string, @"one two");
}

- (void)testSpaceCollapseKeepsInlineAttachmentAndTruncationSeparate {
  LynxBaseTextShadowNode *root = [self textNode:nil sign:1];
  [self setWhiteSpace:@(LynxWhiteSpaceCollapse) forNode:root];
  [root insertChild:[self textNode:@"one  " sign:2] atIndex:0];
  LynxShadowNode *attachment = [[LynxShadowNode alloc] initWithSign:3 tagName:@"view"];
  [root insertChild:attachment atIndex:1];
  LynxInlineTruncationShadowNode *truncation =
      [[LynxInlineTruncationShadowNode alloc] initWithSign:4 tagName:@"inline-truncation"];
  truncation.text = @" \t more";
  [truncation layoutDidStart];
  [root insertChild:truncation atIndex:2];
  [root insertChild:[self textNode:@" \t two" sign:5] atIndex:3];
  NSAttributedString *text = [self generatedText:root maxLength:LynxNumberNotSet];
  XCTAssertEqualObjects(text.string, @"one \ufffc two");
  XCTAssertNotNil([text attribute:NSAttachmentAttributeName atIndex:4 effectiveRange:NULL]);
  XCTAssertEqualObjects(root.textStyle.truncationAttributedStr.string, @" more");
}

- (LynxTextRenderManager *)measuredTextManager:(NSString *)text {
  LynxTextRenderManager *manager = [LynxTextRenderManager new];
  LynxAttributedTextBundle *bundle = [LynxAttributedTextBundle new];
  bundle.textStyle = [LynxTextStyle new];
  bundle.maxLineNum = -1;
  bundle.attributedString = [[NSAttributedString alloc]
      initWithString:text
          attributes:@{NSFontAttributeName : [UIFont systemFontOfSize:20]}];
  [manager putAttributedTextBundle:1 textBundle:bundle];
  [self measureTextManager:manager width:100];
  return manager;
}

- (void)measureTextManager:(LynxTextRenderManager *)manager width:(CGFloat)width {
  [manager measureTextWithSign:1
                         width:width
                     widthMode:LynxMeasureModeDefinite
                        height:1000
                    heightMode:LynxMeasureModeIndefinite
               childrenSizeDic:nil];
}

- (void)testFrameUpdateInstallsRendererWithoutPreparingLayoutEvent {
  LynxTextRenderManager *manager = [self measuredTextManager:@"text"];
  LynxTextRenderer *renderer = [manager takeTextRender:1];
  id owner = OCMClassMock(LynxUIOwner.class);
  OCMStub([owner isLayoutInElementModeOn]).andReturn(YES);
  OCMStub([owner textRenderManager]).andReturn(manager);
  id context = OCMClassMock(LynxUIContext.class);
  OCMStub([context uiOwner]).andReturn(owner);
  OCMReject([context lynxContext]);
  id utils = OCMClassMock(LynxTextUtils.class);
  OCMReject(ClassMethod([utils computeLayoutEventInfoWithRenderer:[OCMArg any]
                                                 attributedString:[OCMArg any]
                                                       maxLineNum:-1]));
  LynxUIText *text = [[LynxUIText alloc] initWithView:[LynxTextView new]];
  text.context = context;
  text.sign = 1;
  [text setRawEvents:[NSSet setWithObject:@"layout(bindEvent)"] andLepusRawEvents:[NSSet set]];
  XCTAssertNil(text.renderer);
  for (NSUInteger i = 0; i < 3; i++) {
    [text updateFrame:CGRectMake(i, 0, 100, 100)
                withPadding:UIEdgeInsetsZero
                     border:UIEdgeInsetsZero
                     margin:UIEdgeInsetsZero
        withLayoutAnimation:NO];
    XCTAssertEqual(text.renderer, renderer);
    XCTAssertEqual(text.view.textRenderer, renderer);
  }
  [utils stopMocking];
  [context stopMocking];
  [owner stopMocking];
}

@end

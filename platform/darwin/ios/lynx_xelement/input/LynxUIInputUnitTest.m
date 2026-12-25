// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxUIMethodProcessor.h>
#import <XCTest/XCTest.h>
#import <XElement/LynxUIInput.h>
#import <XElement/LynxUITextArea.h>

@interface LynxUIInputUnitTest : XCTestCase
@end

@interface LynxUIInputEventRecorder : LynxUIInput
@property(nonatomic, strong, readonly) NSMutableArray<NSDictionary *> *events;
@property(nonatomic, assign) BOOL simulateComposition;
@end

@implementation LynxUIInputEventRecorder

- (instancetype)init {
  if (self = [super init]) {
    _events = [NSMutableArray array];
  }
  return self;
}

- (void)emitEvent:(NSString *)name detail:(NSDictionary *)detail {
  NSMutableDictionary *event = [detail mutableCopy];
  event[@"name"] = name;
  [self.events addObject:event];
}

- (BOOL)isComposing {
  return self.simulateComposition || [super isComposing];
}

@end

@interface LynxUITextAreaEventRecorder : LynxUITextArea
@property(nonatomic, strong) NSMutableArray<NSDictionary *> *inputs;
@property(nonatomic, assign) NSUInteger lineEvents;
@property(nonatomic, copy) void (^beforeInput)(void);
@end

@implementation LynxUITextAreaEventRecorder

- (void)emitEvent:(NSString *)name detail:(NSDictionary *)detail {
  if ([name isEqualToString:@"beforeinput"] && self.beforeInput) {
    self.beforeInput();
  } else if ([name isEqualToString:@"input"]) {
    [self.inputs addObject:detail];
  } else if ([name isEqualToString:@"line"]) {
    self.lineEvents++;
  }
}

@end

@interface LynxUIInputMovingSelection : LynxUIInputEventRecorder
@end

@implementation LynxUIInputMovingSelection

- (BOOL)setTextValue:(NSString *)value {
  BOOL applied = [super setTextValue:value];
  // Model the implicit caret movement of a focused field in a hostless test.
  [self setCollapsedSelectionForInput:self.view offset:[self getText].length];
  return applied;
}

@end

@interface LynxUIInputReentrantSelection : LynxUIInputEventRecorder
@end

@implementation LynxUIInputReentrantSelection

- (void)setCollapsedSelectionForInput:(id<UITextInput>)input offset:(NSInteger)offset {
  // UIKit can ask about inserting the current text while the caret is moving.
  NSString *text = [self getText];
  [self inputView:input shouldChangeCharactersInRange:NSMakeRange(text.length, 0)
      replacementString:text];
  [super setCollapsedSelectionForInput:input offset:offset];
}

@end

@implementation LynxUIInputUnitTest

- (void)assertColor:(UIColor *)color
               red:(CGFloat)expectedRed
             green:(CGFloat)expectedGreen
              blue:(CGFloat)expectedBlue
             alpha:(CGFloat)expectedAlpha {
  CGFloat red = 0, green = 0, blue = 0, alpha = 0;
  XCTAssertTrue([color getRed:&red green:&green blue:&blue alpha:&alpha]);
  XCTAssertEqualWithAccuracy(red, expectedRed, 0.001);
  XCTAssertEqualWithAccuracy(green, expectedGreen, 0.001);
  XCTAssertEqualWithAccuracy(blue, expectedBlue, 0.001);
  XCTAssertEqualWithAccuracy(alpha, expectedAlpha, 0.001);
}

- (LynxUIInput *)inputWithPlaceholder {
  LynxUIInput *input = [LynxUIInput new];
  [LynxPropsProcessor updateProp:@"Name" withKey:@"placeholder" forUI:input];
  return input;
}

- (UIColor *)placeholderColor:(LynxUIInput *)input {
  [input propsDidUpdate];
  return [input.view.attributedPlaceholder attribute:NSForegroundColorAttributeName
                                           atIndex:0
                                    effectiveRange:NULL];
}

- (void)testPlaceholderColorAcceptsLiteralString {
  LynxUIInput *input = [self inputWithPlaceholder];
  [LynxPropsProcessor updateProp:@"#999999" withKey:@"placeholder-color" forUI:input];
  [self assertColor:[self placeholderColor:input] red:0.6 green:0.6 blue:0.6 alpha:1.0];
}

- (void)testTextColorAcceptsRGBAString {
  LynxUIInput *input = [LynxUIInput new];
  [LynxPropsProcessor updateProp:@"#33669980" withKey:@"color" forUI:input];
  [input propsDidUpdate];
  [self assertColor:input.view.defaultTextAttributes[NSForegroundColorAttributeName]
                red:0.2
              green:0.4
               blue:0.6
              alpha:128.0 / 255.0];
}

- (void)testPlaceholderAliasPreservesStringAndResolvedARGBValues {
  LynxUIInput *input = [self inputWithPlaceholder];
  [LynxPropsProcessor updateProp:@"#336699" withKey:@"-x-placeholder-color" forUI:input];
  [self assertColor:[self placeholderColor:input] red:0.2 green:0.4 blue:0.6 alpha:1.0];

  // CSS colors, including resolved variables, reach the native prop setter as numeric ARGB.
  [LynxPropsProcessor updateProp:@(0x80336699) withKey:@"-x-placeholder-color" forUI:input];
  [self assertColor:[self placeholderColor:input]
                red:0.2
              green:0.4
               blue:0.6
              alpha:128.0 / 255.0];
}

- (void)testExistingUIColorIsPreservedForTextAndPlaceholder {
  LynxUIInput *input = [self inputWithPlaceholder];
  UIColor *color = [UIColor colorWithRed:0.2 green:0.4 blue:0.6 alpha:0.5];
  [LynxPropsProcessor updateProp:color withKey:@"color" forUI:input];
  XCTAssertTrue(input.inputAttrs[NSForegroundColorAttributeName] == color);

  [LynxPropsProcessor updateProp:color withKey:@"placeholder-color" forUI:input];
  XCTAssertTrue(input.placeholderAttrs[NSForegroundColorAttributeName] == color);

  [LynxPropsProcessor updateProp:color withKey:@"-x-placeholder-color" forUI:input];
  XCTAssertTrue(input.placeholderAttrs[NSForegroundColorAttributeName] == color);
}

- (void)testPlaceholderColorResetRestoresDefault {
  LynxUIInput *input = [self inputWithPlaceholder];
  [LynxPropsProcessor updateProp:@"#999999" withKey:@"placeholder-color" forUI:input];
  [LynxPropsProcessor updateProp:[NSNull null] withKey:@"placeholder-color" forUI:input];
  [self assertColor:[self placeholderColor:input] red:0.235 green:0.263 blue:0.235 alpha:0.3];
}

- (void)setValue:(NSDictionary *)params onInput:(LynxUIBaseInput *)input {
  __block int callbackCode = -1;
  [LynxUIMethodProcessor invokeMethod:@"setValue"
                           withParams:params
                           withResult:^(int code, id _Nullable data) {
                             callbackCode = code;
                           }
                                forUI:input];
  XCTAssertEqual(callbackCode, kUIMethodSuccess);
}

- (void)testSetValueEmitsInputBeforeSelection {
  LynxUIInputEventRecorder *input = [LynxUIInputMovingSelection new];
  [self setValue:@{@"value" : @"hello"} onInput:input];
  XCTAssertEqualObjects([input.events valueForKey:@"name"], (@[ @"input", @"selection" ]));
  XCTAssertEqualObjects(input.events.firstObject[@"value"], @"hello");
  XCTAssertEqualObjects(input.events.lastObject[@"selectionStart"], @5);
  XCTAssertEqualObjects(input.events.lastObject[@"selectionEnd"], @5);

  [input.events removeAllObjects];
  [self setValue:@{@"value" : @"hello"} onInput:input];
  XCTAssertEqual(input.events.count, 0u);
}

- (void)testSetValuePreservesSelectionUntilCursorIsSpecified {
  for (LynxUIBaseInput *input in @[ [LynxUIInputMovingSelection new], [LynxUITextArea new] ]) {
    input.view.frame = CGRectMake(0, 0, 200, 100);
    [self setValue:@{@"value" : @"abcd"} onInput:input];
    id<UITextInput> view = input.view;
    UITextPosition *start = [view positionFromPosition:view.beginningOfDocument offset:1];
    UITextPosition *end = [view positionFromPosition:view.beginningOfDocument offset:3];
    view.selectedTextRange = [view textRangeFromPosition:start toPosition:end];

    [self setValue:@{@"value" : @"abcd"} onInput:input];
    XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument toPosition:view.selectedTextRange.start], 1);
    XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument toPosition:view.selectedTextRange.end], 3);

    [self setValue:@{@"value" : @"abcd", @"cursor" : @1} onInput:input];
    XCTAssertTrue(view.selectedTextRange.isEmpty);
    XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument toPosition:view.selectedTextRange.start], 1);
  }
}

- (void)testSetValueWithCursorDoesNotReapplyText {
  LynxUIInputEventRecorder *input = [LynxUIInputReentrantSelection new];
  input.maxLength = 4;
  [self setValue:@{@"value" : @"abc", @"cursor" : @1} onInput:input];
  XCTAssertEqualObjects([input getText], @"abc");
  XCTAssertEqualObjects([input.events valueForKey:@"name"], (@[ @"input", @"selection" ]));
  XCTAssertEqualObjects(input.events.firstObject[@"value"], @"abc");
  XCTAssertEqualObjects(input.events.lastObject[@"selectionStart"], @1);
  XCTAssertEqualObjects(input.events.lastObject[@"selectionEnd"], @1);
}

- (void)testSetValueReportsOnlyChangedText {
  for (NSNumber *enabled in @[ @YES, @NO ]) {
    LynxUIInputEventRecorder *input = [LynxUIInputEventRecorder new];
    input.sendComposingInputEvent = enabled.boolValue;
    [LynxPropsProcessor updateProp:@"a" withKey:@"default-value" forUI:input];
    XCTAssertEqual(input.events.count, 0u);
    for (NSString *value in @[ @"a", @"b", @"b", @"", @"" ]) {
      BOOL changed = ![[input getText] isEqualToString:value];
      [input.events removeAllObjects];
      [self setValue:@{@"value" : value} onInput:input];
      [input inputViewDidChange:input.view];
      NSPredicate *predicate = [NSPredicate predicateWithFormat:@"name == 'input'"];
      NSArray *events = [input.events filteredArrayUsingPredicate:predicate];
      XCTAssertEqual(events.count, changed ? 1u : 0u);
      if (changed) {
        XCTAssertEqualObjects(events.firstObject[@"value"], value);
        XCTAssertEqualObjects(events.firstObject[@"source"], @"programmatic");
      }
    }
  }
}

- (void)testSetValueFiltersReplacementWhileComposing {
  LynxUIInputEventRecorder *input = [LynxUIInputEventRecorder new];
  [LynxPropsProcessor updateProp:@"[0-9]" withKey:@"input-filter" forUI:input];
  input.simulateComposition = YES;
  [self setValue:@{@"value" : @"a12"} onInput:input];
  XCTAssertEqualObjects([input getText], @"12");
  XCTAssertEqualObjects(input.events.firstObject[@"value"], @"12");
  [input.events removeAllObjects];
  [self setValue:@{@"value" : @"b12", @"cursor" : @1} onInput:input];
  XCTAssertEqualObjects([input.events valueForKey:@"name"], (@[ @"selection" ]));
}

- (void)testSetValueClearsPendingPaste {
  LynxUIInputEventRecorder *input = [LynxUIInputEventRecorder new];
  [input.view setValue:@YES forKey:@"pasting"];
  [self setValue:@{@"value" : @"x"} onInput:input];
  XCTAssertEqualObjects(input.events.firstObject[@"inputType"], @"normal");
  XCTAssertEqualObjects(input.events.firstObject[@"source"], @"programmatic");
}

- (void)testTextAreaPreservesLineEventsAndFiltersBeforeComparingValues {
  LynxUITextAreaEventRecorder *area = [LynxUITextAreaEventRecorder new];
  area.inputs = [NSMutableArray array];
  area.view.frame = CGRectMake(0, 0, 200, 100);
  area.maxLength = 3;
  [self setValue:@{@"value" : @"a\nb"} onInput:area];
  [self setValue:@{@"value" : @"a\nbc", @"cursor" : @1} onInput:area];
  XCTAssertEqual(area.inputs.count, 1u);
  XCTAssertEqualObjects(area.inputs.firstObject[@"source"], @"programmatic");
  XCTAssertEqualObjects(area.inputs.firstObject[@"value"], @"a\nb");
  XCTAssertGreaterThan(area.lineEvents, 0u);
  [self setValue:@{@"value" : @""} onInput:area];
  [self setValue:@{@"value" : @""} onInput:area];
  XCTAssertEqual(area.inputs.count, 2u);
  XCTAssertEqualObjects(area.inputs.lastObject[@"value"], @"");
}

- (LynxUITextAreaEventRecorder *)twoLineTextArea {
  LynxUITextAreaEventRecorder *area = [LynxUITextAreaEventRecorder new];
  area.inputs = [NSMutableArray array];
  [LynxPropsProcessor updateProp:@2 withKey:@"maxlines" forUI:area];
  [area propsDidUpdate];
  area.view.frame = CGRectMake(0, 0, 200, 100);
  return area;
}

- (void)testTextAreaSetValueTrimsOverflowBeforeTheLineBreak {
  XCTSkipIf(NSProcessInfo.processInfo.operatingSystemVersion.majorVersion < 16,
            @"Earlier versions reject the whole edit instead of trimming.");
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];

  [self setValue:@{@"value" : @"a\nb"} onInput:area];
  for (NSString *value in @[ @"a\nb\nc", @"a\nb\n" ]) {
    [self setValue:@{@"value" : value, @"cursor" : @(value.length)} onInput:area];
    XCTAssertEqualObjects([area getText], @"a\nb");
    XCTAssertEqual(area.inputs.count, 1u);
    XCTAssertEqual(area.view.selectedRange.location, 3u);
    XCTAssertTrue([area.view.delegate textView:area.view
                      shouldChangeTextInRange:NSMakeRange(3, 0)
                              replacementText:@"d"]);
  }
}

- (void)testTextAreaSetValueKeepsAllowedEmptyLine {
  XCTSkipIf(NSProcessInfo.processInfo.operatingSystemVersion.majorVersion < 16,
            @"Earlier versions reject the whole edit instead of trimming.");
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];

  [self setValue:@{@"value" : @"a\n\nc", @"cursor" : @1} onInput:area];
  XCTAssertEqualObjects([area getText], @"a\n");
  XCTAssertEqual(area.view.selectedRange.location, 1u);
  XCTAssertEqual(area.inputs.count, 1u);
  XCTAssertEqualObjects(area.inputs.firstObject[@"value"], @"a\n");
  XCTAssertEqualObjects(area.inputs.firstObject[@"source"], @"programmatic");
}

- (void)testBeforeInputCanReplaceTextBeforeLineCheck {
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];
  [self setValue:@{@"value" : @"abc", @"cursor" : @3} onInput:area];
  __weak LynxUITextAreaEventRecorder *weakArea = area;
  area.beforeInput = ^{
    [self setValue:@{@"value" : @""} onInput:weakArea];
  };
  XCTAssertFalse([area.view.delegate textView:area.view
                     shouldChangeTextInRange:NSMakeRange(3, 0)
                             replacementText:@"\n"]);
  XCTAssertEqualObjects(area.getText, @"");
}

- (void)testPastedNewlineDoesNotConfirm {
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];
  [LynxPropsProcessor updateProp:@"done" withKey:@"confirm-type" forUI:area];
  [LynxPropsProcessor updateProp:@YES withKey:@"confirm-enter" forUI:area];
  [area.view setValue:@YES forKey:@"pasting"];
  XCTAssertTrue([area.view.delegate textView:area.view
                    shouldChangeTextInRange:NSMakeRange(0, 0)
                            replacementText:@"\n"]);
}

- (void)testNumericPasteFiltersBeforeLengthLimit {
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];
  [LynxPropsProcessor updateProp:@"number" withKey:@"type" forUI:area];
  area.maxLength = 3;
  [self setValue:@{@"value" : @"123"} onInput:area];
  for (NSString *paste in @[ @"xyz", @"x4" ]) {
    [area.view setValue:@YES forKey:@"pasting"];
    XCTAssertFalse([area.view.delegate textView:area.view
                       shouldChangeTextInRange:NSMakeRange(1, 1)
                               replacementText:paste]);
    XCTAssertEqualObjects(area.getText, [paste isEqualToString:@"xyz"] ? @"123" : @"143");
  }
}

- (void)testFilteredPasteKeepsCaretAfterAcceptedCharacters {
  LynxUIInputEventRecorder *field = [LynxUIInputEventRecorder new];
  LynxUITextAreaEventRecorder *area = [LynxUITextAreaEventRecorder new];
  area.inputs = [NSMutableArray array];
  area.view.frame = CGRectMake(0, 0, 200, 100);
  for (LynxUIBaseInput *control in @[ field, area ]) {
    [LynxPropsProcessor updateProp:@"[0-9]" withKey:@"input-filter" forUI:control];
    [self setValue:@{@"value" : @"14", @"cursor" : @1} onInput:control];
    [control.view setValue:@YES forKey:@"pasting"];
    XCTAssertFalse([control inputView:control.view
        shouldChangeCharactersInRange:NSMakeRange(1, 0)
                    replacementString:@"a23"]);
    XCTAssertEqualObjects([control getText], @"1234");

    [self setValue:@{@"value" : @"1234"} onInput:control];
    // UIKit may restore the pre-paste caret after the delegate returns.
    [control setCollapsedSelectionForInput:control.view offset:1];
    XCTestExpectation *done = [self expectationWithDescription:@"paste caret"];
    dispatch_async(dispatch_get_main_queue(), ^{
      id<UITextInput> view = control.view;
      XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument
                                  toPosition:view.selectedTextRange.start], 3);
      [done fulfill];
    });
  }
  [self waitForExpectationsWithTimeout:1 handler:nil];
  NSPredicate *paste = [NSPredicate predicateWithFormat:@"source == 'paste'"];
  for (NSArray *events in @[ field.events, area.inputs ]) {
    NSArray *pastes = [events filteredArrayUsingPredicate:paste];
    XCTAssertEqual(pastes.count, 1u);
    XCTAssertEqualObjects(pastes.firstObject[@"value"], @"1234");
  }
}

- (void)testNewSelectionTakesPrecedenceOverPendingPasteCaret {
  for (NSString *value in @[ @"1234", @"56789", @"" ]) {
    for (LynxUIBaseInput *control in @[ [LynxUIInputEventRecorder new], [self twoLineTextArea] ]) {
      [LynxPropsProcessor updateProp:@"[0-9]" withKey:@"input-filter" forUI:control];
      [self setValue:@{@"value" : @"14", @"cursor" : @1} onInput:control];
      [control.view setValue:@YES forKey:@"pasting"];
      XCTAssertFalse([control inputView:control.view
          shouldChangeCharactersInRange:NSMakeRange(1, 0)
                      replacementString:@"a23"]);
      if (value.length) {
        [self setValue:@{@"value" : value, @"cursor" : @1} onInput:control];
      } else {
        [LynxUIMethodProcessor invokeMethod:@"setSelectionRange"
                                 withParams:@{@"selectionStart" : @1, @"selectionEnd" : @2}
                                 withResult:^(int code, id data) { XCTAssertEqual(code, kUIMethodSuccess); }
                                      forUI:control];
      }
      XCTestExpectation *done = [self expectationWithDescription:@"new selection"];
      dispatch_async(dispatch_get_main_queue(), ^{
        id<UITextInput> view = control.view;
        XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument
                                    toPosition:view.selectedTextRange.start], 1);
        XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument
                                    toPosition:view.selectedTextRange.end], value.length ? 1 : 2);
        [done fulfill];
      });
    }
  }
  [self waitForExpectationsWithTimeout:1 handler:nil];
}

- (void)testRejectedPasteDoesNotDeleteSelection {
  for (NSString *paste in @[ @"xyz", @"\U0001F600" ]) {
    for (LynxUIBaseInput *control in @[ [LynxUIInputEventRecorder new], [self twoLineTextArea] ]) {
      control.maxLength = 3;
      if ([paste isEqualToString:@"xyz"]) {
        [LynxPropsProcessor updateProp:@"[0-9]" withKey:@"input-filter" forUI:control];
      }
      [self setValue:@{@"value" : @"123"} onInput:control];
      [control.view setValue:@YES forKey:@"pasting"];
      XCTAssertFalse([control inputView:control.view
          shouldChangeCharactersInRange:NSMakeRange(1, 1)
                      replacementString:paste]);
      XCTAssertEqualObjects([control getText], @"123");
      XCTAssertEqualObjects([control.view valueForKey:@"pasting"], @NO);
      XCTestExpectation *done = [self expectationWithDescription:@"preserved selection"];
      dispatch_async(dispatch_get_main_queue(), ^{
        id<UITextInput> view = control.view;
        XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument
                                    toPosition:view.selectedTextRange.start], 1);
        XCTAssertEqual([view offsetFromPosition:view.beginningOfDocument
                                    toPosition:view.selectedTextRange.end], 2);
        XCTAssertTrue([control inputView:view shouldChangeCharactersInRange:NSMakeRange(1, 1)
                       replacementString:@""]);
        [done fulfill];
      });
    }
  }
  [self waitForExpectationsWithTimeout:1 handler:nil];
}

- (void)testTextAreaPasteDoesNotInsertExtraSpaces {
  if (@available(iOS 11.0, *)) {
    XCTAssertEqual([self twoLineTextArea].view.smartInsertDeleteType, UITextSmartInsertDeleteTypeNo);
  }
}

- (void)testTextAreaPasteCountsOnlyUnreplacedLines {
  LynxUITextAreaEventRecorder *area = [self twoLineTextArea];
  [self setValue:@{@"value" : @"a\nbc"} onInput:area];
  [area.view setValue:@YES forKey:@"pasting"];
  XCTAssertFalse([area.view.delegate textView:area.view
                      shouldChangeTextInRange:NSMakeRange(1, 2)
                              replacementText:@"x\ny\nz"]);
  XCTAssertEqualObjects([area getText], @"ax\nyc");
  XCTAssertEqualObjects(area.inputs.lastObject[@"source"], @"paste");
  XCTAssertEqual(area.view.selectedRange.location, 4u);
}

- (void)testPasteDoesNotChangeSourceOfNextEdit {
  LynxUIInputEventRecorder *input = [LynxUIInputEventRecorder new];
  [input.view setValue:@YES forKey:@"pasting"];
  input.view.text = @"a";
  [input inputViewDidChange:input.view];
  input.view.text = @"ab";
  [input inputViewDidChange:input.view];
  NSArray *inputs = [input.events filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"name == 'input'"]];
  XCTAssertEqualObjects([inputs valueForKey:@"source"], (@[ @"paste", @"user" ]));
  XCTAssertEqualObjects([inputs valueForKey:@"inputType"], (@[ @"paste", @"normal" ]));
}

@end

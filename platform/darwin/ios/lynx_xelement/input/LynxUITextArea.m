// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <XElement/LynxUITextArea.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxNativeLayoutNode.h>

static NSInteger gTextareaLightTag = 23333;
static CGFloat kLynxTextAreaEpsilonThreshold = 1.0f;
static NSInteger kLynxTextAreaOutOfMaxlines = -1;

@interface LynxTextViewLite : UITextView

@property(nonatomic, assign) BOOL pasting;

@end

@implementation LynxTextViewLite

- (void)paste:(id)sender {
  self.pasting = YES;
  [super paste:sender];
}

@end

@interface LynxUIBaseInput (TextAreaEditing)
- (BOOL)shouldSuppressInputEvent;
- (void)finishSetValueWithCursor:(NSInteger)cursor;
- (void)reapplySelectionForInput:(id<UITextInput>)input range:(NSRange)range;
@end

@implementation LynxUITextAreaShadowNode

@end

@interface LynxUITextArea () <UITextViewDelegate>
@property (nonatomic, assign) CGFloat preHeight;
@property (nonatomic, strong) NSString *lastValue;
@property (nonatomic, assign) NSInteger maxlines;
@property (nonatomic, strong) UITextView *placeholderView;

@end

@implementation LynxUITextArea

- (instancetype)init {
  if (self = [super init]) {
    _preHeight = -1.0;
    _maxlines = NSIntegerMax;
  }
  return self;
}

- (UITextView *)createView {
  LynxTextViewLite* textView = [[LynxTextViewLite alloc] init];
  textView.autoresizesSubviews = NO;
  textView.clipsToBounds = YES;
  textView.delegate = self;
  textView.secureTextEntry = NO;
  // UIKit can prepend a space to a paste and consume the last maxlength slot.
  if (@available(iOS 11.0, *)) {
    textView.smartInsertDeleteType = UITextSmartInsertDeleteTypeNo;
  }
  textView.backgroundColor = [UIColor clearColor];
  // Default value is 5.0. UITextView(UIScrollView) did not set it to 0.
  textView.textContainer.lineFragmentPadding = 0;

  textView.tag = gTextareaLightTag++;

  textView.showsVerticalScrollIndicator = NO;

  kLynxTextAreaEpsilonThreshold = UIScreen.mainScreen.scale;

  [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onWillShowKeyboard:) name:UIKeyboardWillShowNotification object:nil];
  [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onWillHideKeyboard:) name:UIKeyboardWillHideNotification object:nil];

  return textView;
}

LYNX_PROP_SETTER("maxlines", setMaxLines, NSInteger) {
  self.view.textContainer.maximumNumberOfLines = MAX(value, 0);
  self.maxlines = value > 0 ? value : NSIntegerMax;
}

LYNX_PROP_SETTER("enable-scroll-bar", setEnableScrollBar, BOOL) {
  self.view.showsVerticalScrollIndicator = value;
}

LYNX_PROP_SETTER("bounces", setBounces, BOOL) {
  self.view.bounces = value;
}

LYNX_PROP_SETTER("show-soft-input-on-focus", setShowSoftInputOnFocus, BOOL) {
  self.view.inputView = value ? nil : [[UIView alloc] initWithFrame:CGRectMake(0, 0, 1, 1)];
  self.view.inputAccessoryView = value ? nil : [[UIView alloc] initWithFrame:CGRectMake(0, 0, 1, 1)];
  if (!value) {
    if (@available(iOS 9.0, *)) {
      UITextInputAssistantItem *item = self.view.inputAssistantItem;
      item.leadingBarButtonGroups = @[];
      item.trailingBarButtonGroups = @[];
    }
  }
}

- (void)updateFrame:(CGRect)frame withPadding:(UIEdgeInsets)padding border:(UIEdgeInsets)border margin:(UIEdgeInsets)margin withLayoutAnimation:(BOOL)with {
  [super updateFrame:frame withPadding:padding border:border margin:margin withLayoutAnimation:with];
  self.view.textContainerInset = self.padding;
  self.placeholderView.textContainerInset = self.padding;
  self.placeholderView.frame = CGRectMake(0, 0, frame.size.width, frame.size.height);
}

- (void)propsDidUpdate {
  [super propsDidUpdate];
  if (self.view.textStorage.length > 0) {
    [self.view.textStorage addAttributes:self.inputAttrs range:NSMakeRange(0, self.view.textStorage.length)];
  }
  self.view.typingAttributes = self.inputAttrs;
  if (self.placeholder.length) {
    if (!_placeholderView) {
      UITextView* textView = [[UITextView alloc] init];
      textView.autoresizesSubviews = NO;
      textView.clipsToBounds = YES;
      textView.secureTextEntry = NO;
      textView.backgroundColor = [UIColor clearColor];
      textView.textContainer.lineFragmentPadding = 0;
      _placeholderView = textView;
      _placeholderView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
      _placeholderView.userInteractionEnabled = NO;
      _placeholderView.editable = NO;
      [self.view addSubview:_placeholderView];
    }
    _placeholderView.typingAttributes = self.placeholderAttrs;
    _placeholderView.text = self.placeholder;
    _placeholderView.hidden = self.view.text.length != 0;
  } else {
    [_placeholderView removeFromSuperview];
    _placeholderView = nil;
  }
}

- (void)layoutDidFinished {
  [super layoutDidFinished];
  __weak __typeof(self) weakSelf = self;
  
  dispatch_async(dispatch_get_main_queue(), ^{
    [weakSelf updateUISize];
    [weakSelf triggerLayoutIfNeeded];
  });
}

- (void)didReplaceTextForSetValue {
  if (CGRectGetWidth(self.view.frame) == 0 || CGRectGetHeight(self.view.frame) == 0) {
    [self updateUISize];
    [self triggerLayoutIfNeeded];
  }
  [self textViewDidChange:self.view];
}

- (void)finishSetValueWithCursor:(NSInteger)cursor {
  [super finishSetValueWithCursor:cursor];
  if (cursor >= 0 && self.view.selectedRange.location != NSNotFound) {
    [self.view scrollRangeToVisible:self.view.selectedRange];
  }
}

- (NSString *)getText {
  return self.view.attributedText.string ? : (self.view.text ? : @"");
}

- (void)didApplyDefaultValueFromProp {
  self.lastValue = [self getText];
}

- (NSAttributedString *)getAttributedString {
  return self.view.attributedText;
}

- (UITextPosition *)trimToMaxlines:(UITextView*)textView {
  
  CGRect firstRect = [textView firstRectForRange:[textView textRangeFromPosition:textView.beginningOfDocument toPosition:textView.beginningOfDocument]];
  
  UITextPosition *pos = textView.endOfDocument;
  while ([self calcLines:textView
               firstRect:firstRect
                lastRect:[textView firstRectForRange:[textView textRangeFromPosition:pos toPosition:pos]]] == kLynxTextAreaOutOfMaxlines) {
    UITextPosition * newPos = [textView positionFromPosition:pos offset:-1];
    if (newPos != nil) {
      pos = newPos;
    } else {
      pos = textView.beginningOfDocument;
      break;
    }
  }
  
  // UIKit can report the last visible position one character early at a soft wrap.
  // Advancing over a line break would reintroduce the first disallowed line.
  NSInteger offset = [textView offsetFromPosition:textView.beginningOfDocument toPosition:pos];
  NSString *text = textView.textStorage.string;
  if (offset > 0 && offset < text.length &&
      ![NSCharacterSet.newlineCharacterSet characterIsMember:[text characterAtIndex:offset]]) {
    pos = [textView positionFromPosition:pos offset:1];
  }
  
  return pos;
}

- (NSInteger)calcLines:(UITextView*)textView firstRect:(CGRect)firstRect lastRect:(CGRect)lastRect {
  
  NSInteger line = 1;
  
  if (lastRect.origin.y == INFINITY) {
    // out of max lines
    line = -1;
  } else if (firstRect.origin.y == lastRect.origin.y) {
    // at first line
    line = 1;
  } else {
    // setValue may run before propsDidUpdate has initialized the font.
    CGFloat lineHeight = self.inputParagraphStyle.minimumLineHeight ?:
        self.font.lineHeight + self.inputParagraphStyle.lineSpacing;
    if (lineHeight <= 0) {
      lineHeight = [UIFont systemFontOfSize:UIFont.systemFontSize].lineHeight;
    }
    CGFloat lineHeightEnumerator = firstRect.origin.y;
    // TODO(xiamengfei.moonface): [ResizableWindowScale] Check whether this should use window or physical screen metrics.
    while (lastRect.origin.y - lineHeightEnumerator > 1.0 / UIScreen.mainScreen.scale) {
      line++;
      lineHeightEnumerator += lineHeight;
    }
  }
  
  if (line > self.maxlines) {
    // For iOS 15, lastRect may be incorrect
    line = kLynxTextAreaOutOfMaxlines;
  }
  
  return line;
  
}

// An empty line after a trailing newline can have the same caret rect as the
// preceding line. Enforce explicit breaks independently of UIKit's soft wraps.
static NSString *TextWithinLineLimit(NSString *text, NSInteger maxLines) {
  NSUInteger start = 0;
  for (NSInteger line = 1; line <= maxLines && start < text.length; line++) {
    NSUInteger end, contentsEnd;
    [text getLineStart:NULL end:&end contentsEnd:&contentsEnd forRange:NSMakeRange(start, 0)];
    if (line == maxLines && contentsEnd < end) {
      return [text substringToIndex:contentsEnd];
    }
    start = end;
  }
  return text;
}

- (NSString *)limitReplacement:(NSString *)replacement inRange:(NSRange)range {
  if (self.maxlines == NSIntegerMax ||
      [replacement rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location == NSNotFound) {
    return replacement;
  }
  // Replaced line breaks no longer consume the line budget. Keep the suffix
  // outside the selection intact when only a prefix of the paste fits.
  NSString *remaining = [[self getText] stringByReplacingCharactersInRange:range withString:@""];
  NSInteger used = 1;
  for (NSUInteger i = 0; i < remaining.length;) {
    NSUInteger end, contentsEnd;
    [remaining getLineStart:NULL end:&end contentsEnd:&contentsEnd forRange:NSMakeRange(i, 0)];
    used += contentsEnd < end;
    i = end;
  }
  return TextWithinLineLimit(replacement, MAX(1, self.maxlines - used + 1));
}

- (void)textViewDidChange:(UITextView*)textView {
  // Filtering may replace the text. Measure and report the resulting value.
  [self inputViewDidChange:textView];
  NSInteger systemVersion = [[UIDevice currentDevice] systemVersion].integerValue;
  BOOL trimmed = NO;
  if (systemVersion >= 16 && [self shouldSuppressInputEvent] && self.maxlines != NSIntegerMax) {
    NSString *text = textView.textStorage.string;
    NSString *limited = TextWithinLineLimit(text, self.maxlines);
    if (limited.length < text.length) {
      textView.text = limited;
      trimmed = YES;
    }
  }
  self.placeholderView.hidden = textView.text.length != 0;
  self.placeholderView.frame = CGRectMake(0, 0, self.view.frame.size.width, self.view.frame.size.height);

  if (textView.text.length == 0) {
    textView.contentSize = CGSizeMake(self.view.frame.size.width, self.view.frame.size.height);
    textView.contentOffset = CGPointMake(0, 0);
  }
  
  CGRect firstRect = [textView firstRectForRange:[textView textRangeFromPosition:textView.beginningOfDocument toPosition:textView.beginningOfDocument]];
  CGRect lastRect = [textView firstRectForRange:[textView textRangeFromPosition:textView.endOfDocument toPosition:textView.endOfDocument]];

  if (systemVersion < 16) {
    // For iOS 15, the the calculation of endOfDocument is not correct, use contentSize instead
    UITextPosition *lastPosition = [textView positionFromPosition:textView.endOfDocument offset:-1];
    if (lastPosition) {
      lastRect.origin.y = textView.contentSize.height - firstRect.size.height;
    } else {
      lastRect = firstRect;
    }
  }
  
  if (trimmed || lastRect.origin.y != _preHeight) {
    
    NSInteger line = [self calcLines:textView firstRect:firstRect lastRect:lastRect];
    
    
    [self emitEvent:@"line" detail:@{
      @"line" : @(trimmed ? kLynxTextAreaOutOfMaxlines : line)
    }];
        
    if (line == kLynxTextAreaOutOfMaxlines) {
      if (systemVersion < 16) {
        // For iOS 15, forbid this input
        textView.text = self.lastValue;
        textView.selectedTextRange = [textView textRangeFromPosition:textView.endOfDocument toPosition:textView.endOfDocument];
        lastRect.origin.y = _preHeight;
      } else {
        // Try to trim to maxlines
        UITextPosition *pos = [self trimToMaxlines:textView];
        if ([textView comparePosition:pos toPosition:textView.endOfDocument] != NSOrderedSame) {
          UITextRange *filteredRange = [textView textRangeFromPosition:textView.beginningOfDocument toPosition:pos];
          NSString *filteredText = [textView textInRange:filteredRange];
          textView.text = filteredText;
          // Adjust UI
          [textView scrollRangeToVisible:NSMakeRange(filteredText.length, 0)];
          // An explicit setValue applies its own caret after trimming.
          if (![self shouldSuppressInputEvent]) {
            [self reapplySelectionForInput:textView range:NSMakeRange(filteredText.length, 0)];
          }
          lastRect = [textView firstRectForRange:[textView textRangeFromPosition:textView.endOfDocument toPosition:textView.endOfDocument]];
        }
      }
    }
    [self updateUISize];
    [self triggerLayoutIfNeeded];
    _preHeight = lastRect.origin.y;
  }
  [self sendInputEvent];

  self.lastValue = [self getText];

}

- (void)textViewDidBeginEditing:(UITextView *)textView {
  [self inputViewDidBeginEditing:textView];
  if (textView.text.length == 0) {
    textView.contentSize = CGSizeMake(self.view.frame.size.width, self.view.frame.size.height);
    textView.contentOffset = CGPointMake(0, 0);
  }
}

- (void)textViewDidEndEditing:(UITextView *)textView {
  [self inputViewDidEndEditing:textView];
}

- (void)textViewDidChangeSelection:(UITextView *)textView {
  if ([self shouldSuppressInputEvent]) {
    return;
  }
  [self emitEvent:@"selection" detail:@{
    @"selectionStart": @(self.view.selectedTextRange ? [self.view offsetFromPosition:self.view.beginningOfDocument toPosition:self.view.selectedTextRange.start] : -1),
    @"selectionEnd": @(self.view.selectedTextRange  ? [self.view offsetFromPosition:self.view.beginningOfDocument toPosition:self.view.selectedTextRange.end] : -1),
  }];
}

- (BOOL)inputViewDidChange:(id<UITextInput>)input {
  if (![self inputView:input checkInputValidity:[self getText]]) {
    return NO;
  }
    
  return YES;
}

- (void)didApplyOverflowReplacementForInput:(id<UITextInput>)input {
  [self textViewDidChange:(UITextView *)input];
}

- (BOOL)textView:(UITextView *)textView shouldChangeTextInRange:(NSRange)range replacementText:(NSString *)text {
  if ([text isEqualToString:@"\n"] && textView.returnKeyType != UIReturnKeyDefault &&
      !((LynxTextViewLite *)textView).pasting) {
    return [self inputViewShouldReturn:textView];
  }

  return [self inputView:textView shouldChangeCharactersInRange:range replacementString:text];
}

- (void)inputWillBeFilteredFrom:(NSString *)source to:(NSString *)dest {
  self.view.text = dest;
}

- (NSValue *)getContentSize {
  return @(self.view.contentSize);
}

- (CGSize)adjustViewSize:(CGSize)viewSize {
  if (self.placeholder.length) {
    CGFloat width = self.placeholderView.bounds.size.width ? : self.context.screenMetrics.screenSize.width;
    CGSize placeholderSize = [self.placeholderView sizeThatFits:CGSizeMake(width, CGFLOAT_MAX)];
    viewSize.width = MAX(viewSize.width, placeholderSize.width);
    viewSize.height = MAX(viewSize.height, placeholderSize.height);
  }
  return viewSize;
}


@end

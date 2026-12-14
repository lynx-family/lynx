// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxAnimationTransformRotation.h>
#import <Lynx/LynxBaseGestureHandler.h>
#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxGestureDetectorDarwin.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxTransitionAnimationManager.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUI+Private.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIView.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import <malloc/malloc.h>
#include <objc/runtime.h>
#import "LynxGestureArenaManager.h"
#import "LynxUI+Gesture.h"
#import "LynxUIUnitTestUtils.h"
#import "platform/darwin/ios/lynx/animation/LynxUIKitTranslationAnimation+Private.h"

@implementation LynxUI (Test)
- (UIView *)createView {
  return nil;
}
@end

@interface LynxUIContext (NewStickyUnitTest)
- (void)setEnableNewSticky:(BOOL)enable;
@end

@interface LynxUIUnitTest : XCTestCase
@end

static LynxTypedKeyframesProvider const TranslationKeyframes = ^(LynxUI *ui) {
  LynxKeyframeParsedData *data = [LynxKeyframeParsedData new];
  NSValue *start = [NSValue valueWithCATransform3D:CATransform3DMakeTranslation(20, 10, 0)];
  NSValue *end = [NSValue valueWithCATransform3D:CATransform3DMakeTranslation(120, 50, 0)];
  data.keyframeValues[@"transform"] = [@[ start, end ] mutableCopy];
  data.keyframeTimes[@"transform"] = [@[ @0, @1 ] mutableCopy];
  data.beginStyles[@"transform"] = start;
  data.endStyles[@"transform"] = end;
  return data;
};

static BOOL (^const TranslationExecutorIsCurrent)(void) = ^BOOL {
  return YES;
};

static LynxUI *MakeTranslationUI(UIWindow *window) {
  UIView *view = [[UIView alloc] initWithFrame:window.bounds];
  [window addSubview:view];
  view.transform = CGAffineTransformMakeTranslation(12, 4);
  LynxUI *ui = [[LynxUI alloc] initWithView:view];
  [ui prepareKeyframeManager];
  return ui;
}

static LynxAnimationInfo *TranslationInfo(NSTimeInterval duration, CAMediaTimingFillMode fill) {
  LynxAnimationInfo *info = [[LynxAnimationInfo alloc] initWithName:@"explicit-translation"];
  info.duration = duration;
  info.iterationCount = 1;
  info.fillMode = fill;
  info.playState = LynxAnimationPlayStateRunning;
  return info;
}

static void ApplyTranslation(LynxUI *ui, LynxAnimationInfo *info,
                             LynxPlatformAnimationPlayback *playback, uint32_t generation) {
  [ui.animationManager applyAnimationInfo:info
                        keyframesProvider:generation == 1 ? TranslationKeyframes : nil
                           reuseKeyframes:info != nil && generation > 1
                              animationID:1
                               generation:generation
                                   cancel:info == nil
                                   detach:NO
                                 playback:playback];
}

@implementation LynxUIUnitTest

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testAccessibilityIdAndLegacyAlias {
  for (NSString *key in @[ @"accessibility-id", @"ios-platform-accessibility-id" ]) {
    UIView *view = [UIView new];
    LynxUI *ui = [[LynxUI alloc] initWithView:view];
    view.accessibilityLabel = @"Log in";
    for (NSString *identifier in @[ @"login", @"replacement" ]) {
      [LynxPropsProcessor updateProp:identifier withKey:key forUI:ui];
      [ui onNodeReadyForUIOwner];
      XCTAssertEqualObjects(view.accessibilityIdentifier, identifier, @"%@", key);
    }
    [LynxPropsProcessor updateProp:nil withKey:key forUI:ui];
    [ui onNodeReadyForUIOwner];
    XCTAssertEqual(view.accessibilityIdentifier.length, 0u, @"%@", key);
    XCTAssertEqualObjects(view.accessibilityLabel, @"Log in", @"%@", key);
  }
}

- (void)testIsVisible {
  LynxUI *ui = OCMPartialMock([[LynxUI alloc] initWithView:nil]);
  XCTAssertFalse([ui isVisible]);

  UIView *view = OCMClassMock([UIView class]);
  CGRect rect = CGRectZero;
  ui = OCMPartialMock([[LynxUI alloc] initWithView:view]);
  OCMExpect([view isHidden]).andReturn(NO);
  OCMExpect([view alpha]).andReturn(1);
  OCMExpect([view frame]).andReturn(rect);
  OCMExpect([view clipsToBounds]).andReturn(NO);
  OCMExpect([view window]).andReturn(OCMClassMock([UIWindow class]));

  XCTAssertTrue([ui isVisible]);
  OCMVerifyAll(ui);
}

- (void)testLegacyTransformTransitionInstallsFrameRateOnGroupAndChildren {
  if (@available(iOS 15.0, tvOS 15.0, *)) {
    __attribute__((objc_precise_lifetime)) LynxUIContext *context = [[LynxUIContext alloc] init];
    LynxUI *ui = [[LynxUI alloc] initWithView:[UIView new]];
    ui.context = context;
    LynxTransitionAnimationManager *manager =
        [[LynxTransitionAnimationManager alloc] initWithLynxUI:ui];
    [manager assembleTransitions:@[
      @[ @(TRANSITION_TRANSFORM), @10000, @(LynxTimingFunctionLinear), @0, @0, @0, @0, @0, @0 ]
    ]];
    CATransform3D target = CATransform3DMakeTranslation(80, 0, 0);
    for (NSNumber *high in @[ @YES, @NO ]) {
      context.prefersHighFrameRateForPlatformAnimations = high.boolValue;
      [manager performTransitionAnimationsWithTransform:target
                                 transformWithoutRotate:target
                               transformWithoutRotateXY:target
                                               rotation:[LynxAnimationTransformRotation new]
                                               callback:^(BOOL finished){
                                               }];
      [manager applyTransitionAnimation];

      CAAnimationGroup *group =
          (CAAnimationGroup *)[ui.view.layer animationForKey:@"transition-transform"];
      XCTAssertTrue([group isKindOfClass:[CAAnimationGroup class]]);
      XCTAssertGreaterThan(group.animations.count, 0u);
      CAFrameRateRange expected =
          high.boolValue ? CAFrameRateRangeMake(120, 120, 120) : CAFrameRateRangeDefault;
      XCTAssertTrue(CAFrameRateRangeIsEqualToRange(group.preferredFrameRateRange, expected));
      for (CAAnimation *child in group.animations) {
        XCTAssertTrue(CAFrameRateRangeIsEqualToRange(child.preferredFrameRateRange, expected));
      }
    }
  }
}

- (void)testRoutedUIKitTranslationPausesAndRestoresTransformOnCancel {
  __attribute__((objc_precise_lifetime)) UIWindow *window =
      [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  window.hidden = NO;
  LynxUI *ui = MakeTranslationUI(window);
  [LynxPropsProcessor updateProp:@[ @0.25, @(LynxPlatformLengthUnitPercentage) ]
                         withKey:@"transform-origin"
                           forUI:ui];
  [ui onNodeReadyForUIOwner];
  ui.view.transform = CGAffineTransformMakeTranslation(12, 4);
  LynxAnimationInfo *running = TranslationInfo(10, kCAFillModeRemoved);
  LynxAnimationInfo *paused = [running copy];
  paused.playState = LynxAnimationPlayStatePaused;
  LynxPlatformAnimationPlayback *playback = [LynxPlatformAnimationPlayback new];
  playback.useUIKit = YES;
  __block NSTimeInterval elapsed = 2.5;
  playback.currentTime = ^{
    return elapsed;
  };
  playback.isCurrentExecutor = TranslationExecutorIsCurrent;
  XCTestExpectation *started = [self expectationWithDescription:@"UIKit animation starts"];
  __block CFTimeInterval nativeStart = 0;
  __block NSUInteger cancels = 0;
  playback.claimEvent = ^BOOL(NSString *event) {
    cancels += [event isEqualToString:@"animationcancel"];
    if ([event isEqualToString:@"animationstart"]) {
      BOOL firstStart = nativeStart == 0;
      nativeStart = CACurrentMediaTime();
      if (firstStart) {
        [started fulfill];
      }
      return firstStart;
    }
    return YES;
  };
  ApplyTranslation(ui, paused, playback, 1);
  XCTAssertEqualWithAccuracy(ui.view.transform.tx, 45, 0.001);
  ApplyTranslation(ui, running, playback, 2);
  [self waitForExpectationsWithTimeout:2 handler:nil];
  elapsed = 5;
  ApplyTranslation(ui, paused, playback, 3);
  [ui updateFrame:CGRectMake(0, 0, 120, 100)
              withPadding:UIEdgeInsetsZero
                   border:UIEdgeInsetsZero
      withLayoutAnimation:NO];
  [ui onNodeReadyForUIOwner];
  XCTAssertEqualWithAccuracy(ui.view.transform.tx, 70, 0.001);
  const CFTimeInterval initialStart = nativeStart;
  NSPredicate *continuesFromPause =
      [NSPredicate predicateWithBlock:^BOOL(UIView *view, NSDictionary *bindings) {
        CALayer *presentation = view.layer.presentationLayer;
        if (nativeStart == initialStart || presentation == nil) {
          return NO;
        }
        double x = presentation.transform.m41;
        double expected = 70 + (CACurrentMediaTime() - nativeStart) * 10;
        return x > 70.1 && x < 120 && fabs(x - expected) < 4;
      }];
  XCTestExpectation *resumed = [self expectationForPredicate:continuesFromPause
                                         evaluatedWithObject:ui.view
                                                     handler:nil];
  ApplyTranslation(ui, running, playback, 4);
  [self waitForExpectations:@[ resumed ] timeout:2];
  ApplyTranslation(ui, paused, playback, 5);
  [ui.animationManager resetAnimation];
  XCTAssertEqualWithAccuracy(ui.view.transform.tx, 12, 0.001);
  XCTAssertEqual(cancels, 0u);
  [ui.animationManager restartAnimation];
  XCTAssertEqualWithAccuracy(ui.view.transform.tx, 70, 0.001);
  [ui.animationManager resetAnimation];
  ApplyTranslation(ui, nil, nil, 5);
  XCTAssertEqualWithAccuracy(ui.view.transform.tx, 12, 0.001);
  XCTAssertEqualWithAccuracy(ui.view.transform.ty, 4, 0.001);
  XCTAssertEqual(cancels, 1u);
  window.hidden = YES;
}

- (void)testRoutedUIKitTranslationFinishesOnceAndAppliesFill {
  UIWindow *window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  window.hidden = NO;
  for (CAMediaTimingFillMode fill in @[ kCAFillModeRemoved, kCAFillModeForwards ]) {
    LynxUI *ui = MakeTranslationUI(window);
    LynxPlatformAnimationPlayback *playback = [LynxPlatformAnimationPlayback new];
    playback.useUIKit = YES;
    CFTimeInterval begin = CACurrentMediaTime();
    playback.currentTime = ^{
      return CACurrentMediaTime() - begin;
    };
    playback.isCurrentExecutor = TranslationExecutorIsCurrent;
    XCTestExpectation *finished = [self expectationWithDescription:@"UIKit animation ends"];
    __block NSUInteger starts = 0;
    playback.claimEvent = ^BOOL(NSString *event) {
      starts += [event isEqualToString:@"animationstart"];
      if ([event isEqualToString:@"animationend"]) {
        [finished fulfill];
      }
      return YES;
    };
    ApplyTranslation(ui, TranslationInfo(0.08, fill), playback, 1);
    [self waitForExpectationsWithTimeout:2 handler:nil];
    [ui.animationManager notifyAnimationUpdated];
    XCTAssertEqual(starts, 1u);
    const BOOL forwards = [fill isEqualToString:kCAFillModeForwards];
    XCTAssertEqualWithAccuracy(ui.view.transform.tx, forwards ? 120 : 12, 0.001);
    [ui.animationManager resetAnimation];
    XCTAssertEqualWithAccuracy(ui.view.transform.tx, 12, 0.001);
  }
  window.hidden = YES;
}

- (void)testRoutedUIKitTranslationYieldsToAnotherTransform {
  UIWindow *window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  window.hidden = NO;
  for (NSNumber *offset in @[ @YES, @NO ]) {
    LynxUI *ui = MakeTranslationUI(window);
    LynxPlatformAnimationPlayback *playback = [LynxPlatformAnimationPlayback new];
    playback.useUIKit = YES;
    CFTimeInterval begin = CACurrentMediaTime();
    playback.currentTime = ^{
      return CACurrentMediaTime() - begin;
    };
    playback.isCurrentExecutor = TranslationExecutorIsCurrent;
    XCTestExpectation *started = [self expectationWithDescription:@"UIKit translation starts"];
    XCTestExpectation *canceled = [self expectationWithDescription:@"UIKit translation cancels"];
    playback.claimEvent = ^BOOL(NSString *event) {
      if ([event isEqualToString:@"animationstart"]) {
        [started fulfill];
      } else if ([event isEqualToString:@"animationcancel"]) {
        [canceled fulfill];
      } else {
        XCTFail(@"Unexpected event %@ after transform takeover", event);
      }
      return YES;
    };
    ApplyTranslation(ui, TranslationInfo(0.5, kCAFillModeForwards), playback, 1);
    [self waitForExpectations:@[ started ] timeout:2];
    if (offset.boolValue) {
      [LynxPropsProcessor updateProp:@[ @(LynxBasicShapeTypePath), @"M0 0 L100 0" ]
                             withKey:@"offset-path"
                               forUI:ui];
      [LynxPropsProcessor updateProp:@45 withKey:@"offset-rotate" forUI:ui];
      [ui onNodeReadyForUIOwner];
    } else {
      CATransform3D rotation = CATransform3DMakeRotation(M_PI_4, 0, 0, 1);
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      ui.view.layer.transform = rotation;
      [CATransaction commit];
    }
    [self waitForExpectations:@[ canceled ] timeout:2];
    [ui.animationManager detachFromUI];
    [ui.animationManager attachToUI:ui];
    ApplyTranslation(ui, nil, nil, 1);
    XCTAssertFalse([ui.animationManager hasAnimationRunning]);
    XCTAssertEqualWithAccuracy(ui.view.layer.transform.m12, sin(M_PI_4), 0.001);
  }
  window.hidden = YES;
}

- (void)testCopy {
  LynxUIView *parent = [[LynxUIView alloc] initWithView:nil];
  [parent updateFrame:CGRectMake(0, 0, 100, 100)
              withPadding:UIEdgeInsetsZero
                   border:UIEdgeInsetsZero
      withLayoutAnimation:NO];
  [LynxPropsProcessor updateProp:UIColor.redColor withKey:@"background-color" forUI:parent];

  LynxUIView *child = [[LynxUIView alloc] initWithView:nil];
  [child updateFrame:CGRectMake(0, 0, 50, 50)
              withPadding:UIEdgeInsetsZero
                   border:UIEdgeInsetsZero
      withLayoutAnimation:NO];
  [LynxPropsProcessor updateProp:UIColor.greenColor withKey:@"background-color" forUI:child];

  [parent insertChild:child atIndex:0];

  [parent propsDidUpdate];
  [child propsDidUpdate];
  [parent onNodeReadyForUIOwner];
  [child onNodeReadyForUIOwner];

  LynxUIView *copy = [parent copy];

  XCTAssert([copy isKindOfClass:LynxUIView.class]);
  XCTAssert(copy.frame.size.width == 100);
  XCTAssert(copy.frame.size.height == 100);
  XCTAssert(copy.backgroundManager.backgroundColor == parent.backgroundManager.backgroundColor);

  LynxUIView *copyChild = parent.children.firstObject;

  XCTAssert([copyChild isKindOfClass:LynxUIView.class]);
  XCTAssert(copyChild.frame.size.width == 50);
  XCTAssert(copyChild.frame.size.height == 50);
  XCTAssert(copyChild.backgroundManager.backgroundColor == child.backgroundManager.backgroundColor);
}

- (void)testGestureInterfaces {
  LynxUIView *ui = [[LynxUIView alloc] initWithView:nil];

  [ui setGestureDetectorState:1 state:LynxGestureStateActive];
  [ui setGestureDetectorState:1 state:LynxGestureStateFail];
  [ui setGestureDetectorState:1 state:LynxGestureStateEnd];

  [ui onGestureScrollBy:CGPointMake(10, 10)];
  XCTAssertTrue([ui canConsumeGesture:CGPointMake(10, 10)]);
  XCTAssertTrue([ui getGestureArenaMemberId] == 0);
  XCTAssertTrue([ui getMemberScrollX] == 0.0f);
  XCTAssertTrue([ui getMemberScrollY] == 0.0f);
  XCTAssertTrue([ui getGestureDetectorMap].count == 0);
  XCTAssertTrue([ui getGestureHandlers].count == 0);
}

- (void)testConsumeGestureUsesNativeInterceptionWithoutUnifiedArena {
  LynxUIView *ui = [[LynxUIView alloc] initWithView:nil];
  LynxUIContext *context =
      [[LynxUIContext alloc] initWithScreenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  [context setEnableUnifiedGestureHandler:YES];
  ui.context = context;
  LynxGestureDetectorDarwin *detector =
      [[LynxGestureDetectorDarwin alloc] initWithGestureID:1
                                               gestureType:LynxGestureTypeNative
                                      gestureCallbackNames:@[]
                                               relationMap:@{}];
  [ui setGestureDetectors:[NSSet setWithObject:detector]];
  UIGestureRecognizer *recognizer = ui.view.gestureRecognizers.firstObject;
  XCTAssertNotNil(recognizer);
  XCTAssertFalse([recognizer.delegate gestureRecognizerShouldBegin:recognizer]);

  [ui consumeGesture:1 params:@{@"inner" : @NO, @"consume" : @YES}];

  XCTAssertTrue([recognizer.delegate gestureRecognizerShouldBegin:recognizer]);
}

- (void)testGestureDetectorsRefreshHandlersWithoutCancellingAndSupportClearing {
  LynxUIView *ui = [[LynxUIView alloc] initWithView:nil];
  LynxUIMockContext *mockContext = [LynxUIUnitTestUtils initUIMockContextWithUI:ui];
  [mockContext.mockUIContext setEnableNewGesture:YES];
  LynxUIOwner *uiOwner = OCMClassMock([LynxUIOwner class]);
  LynxGestureArenaManager *manager = OCMPartialMock([[LynxGestureArenaManager alloc] init]);
  mockContext.mockUIContext.uiOwner = uiOwner;
  OCMStub([uiOwner gestureArenaManager]).andReturn(manager);

  LynxGestureDetectorDarwin *firstDetector =
      [[LynxGestureDetectorDarwin alloc] initWithGestureID:1
                                               gestureType:LynxGestureTypeLongPress
                                      gestureCallbackNames:@[ @"onStart" ]
                                               relationMap:@{}];
  NSDictionary *firstDetectorMap = @{@1 : firstDetector};
  OCMExpect([manager registerGestureDetectors:1 detectorMap:firstDetectorMap]);
  [ui setGestureDetectors:[NSSet setWithObject:firstDetector]];

  LynxBaseGestureHandler *firstHandler = [ui getGestureHandlers].allValues.firstObject;
  XCTAssertEqual(firstHandler.gestureDetector.gestureID, 1);
  [firstHandler activate];

  LynxGestureDetectorDarwin *secondDetector =
      [[LynxGestureDetectorDarwin alloc] initWithGestureID:2
                                               gestureType:LynxGestureTypeLongPress
                                      gestureCallbackNames:@[ @"onStart" ]
                                               relationMap:@{}];
  NSDictionary *secondDetectorMap = @{@2 : secondDetector};
  OCMExpect([manager unregisterGestureDetectors:1 detectorMap:firstDetectorMap]);
  OCMExpect([manager registerGestureDetectors:1 detectorMap:secondDetectorMap]);
  [ui setGestureDetectors:[NSSet setWithObject:secondDetector]];

  XCTAssertEqual(firstHandler.status, LynxGestureHandlerStateActive);
  LynxBaseGestureHandler *secondHandler = [ui getGestureHandlers].allValues.firstObject;
  XCTAssertEqual(secondHandler.gestureDetector.gestureID, 2);
  [secondHandler activate];

  OCMExpect([manager unregisterGestureDetectors:1 detectorMap:secondDetectorMap]);
  OCMExpect([manager removeMember:ui detectorMap:@{}]);
  [ui setGestureDetectors:[NSSet set]];

  XCTAssertEqual([ui getGestureDetectorMap].count, 0);
  XCTAssertEqual([ui getGestureHandlers].count, 0);
  XCTAssertEqual([ui getGestureArenaMemberId], 0);
  OCMVerifyAll(manager);
}

void printAllIvarDetails(Class cls) {
  unsigned int ivarCount = 0;
  Ivar *ivars = class_copyIvarList(cls, &ivarCount);

  // Print the table header
  printf("| %-20s | %-10s | %-10s | %-10s |\n", "Ivar Name", "Type", "Size (bytes)", "Offset");
  printf("|%21s|%11s|%11s|%10s|\n", "---------------------", "----------", "----------",
         "----------");

  for (unsigned int i = 0; i < ivarCount; i++) {
    Ivar ivar = ivars[i];
    const char *ivarName = ivar_getName(ivar);
    const char *ivarType = ivar_getTypeEncoding(ivar);
    ptrdiff_t ivarOffset = ivar_getOffset(ivar);

    NSUInteger size;
    NSUInteger alignment;
    NSGetSizeAndAlignment(ivarType, &size, &alignment);

    printf("| %-20s | %-10s | %-10lu | %-10td |\n", ivarName, ivarType, (unsigned long)size,
           ivarOffset);
  }

  free(ivars);
}

- (void)testMemoryPadding {
  LynxUI *ui = [[LynxUI alloc] init];
  unsigned long original_size = class_getInstanceSize([ui class]);
  unsigned long padding_size = malloc_size((__bridge const void *)(ui));
  printf(@"Size of %@: %zd", NSStringFromClass([ui class]), original_size);
  printf(@"Size of %@: %zd", @"malloc size", padding_size);

  if (padding_size - original_size >= 100) {
    printAllIvarDetails([ui class]);
    XCTFail("LynxUI size is beyond bar causing memory padding, wasting memory usage. Please check "
            "its ivar to reduce it size under bar.");
  }
}

- (void)testNewStickyCalculateTranslateClampsToParentRange {
  LynxUIView *sticky = [[LynxUIView alloc] init];
  LynxUIMockContext *mockContext = [LynxUIUnitTestUtils initUIMockContextWithUI:sticky];
  [mockContext.mockUIContext setEnableNewSticky:YES];
  [sticky updateFrame:CGRectMake(0, 100, 50, 40)
              withPadding:UIEdgeInsetsZero
                   border:UIEdgeInsetsZero
      withLayoutAnimation:NO];

  [sticky updateSticky:@[ @0, @10, @0, @0, @100, @200, @0, @100, @0, @50 ]];
  // The 10-field payload includes parent size and relative offsets to the scroller.
  // Parent bottom clamps the translation to 110 instead of using the larger self-only range.
  [sticky calculateStickyTranslateWithOffset:250 isVertical:YES scrollerSize:200 maxOffset:300];

  XCTAssertEqualWithAccuracy(sticky.backgroundManager.postTranslate.y, 110.f, 0.001f);
}

- (void)testNewStickyInvalidPayloadClearsStickyStateAndTranslate {
  LynxUIView *sticky = [[LynxUIView alloc] init];
  LynxUIMockContext *mockContext = [LynxUIUnitTestUtils initUIMockContextWithUI:sticky];
  [mockContext.mockUIContext setEnableNewSticky:YES];
  [sticky updateFrame:CGRectMake(0, 100, 50, 40)
              withPadding:UIEdgeInsetsZero
                   border:UIEdgeInsetsZero
      withLayoutAnimation:NO];

  // 1. First apply a valid 10-field payload, then pass 4-field sticky info.
  // The new sticky path should clear stale sticky state and postTranslate.
  [sticky updateSticky:@[ @0, @10, @0, @0, @(-1), @(-1), @0, @100, @0, @0 ]];
  [sticky calculateStickyTranslateWithOffset:150 isVertical:YES scrollerSize:200 maxOffset:300];
  XCTAssertEqualWithAccuracy(sticky.backgroundManager.postTranslate.y, 60.f, 0.001f);

  [sticky updateSticky:@[ @0, @10, @0, @0 ]];

  XCTAssertNil(sticky.sticky);
  XCTAssertTrue(CGPointEqualToPoint(sticky.backgroundManager.postTranslate, CGPointZero));

  // 2. Apply a valid 10-field payload, then pass nil sticky info.
  // The new sticky path should clear stale sticky state and postTranslate.
  [sticky updateSticky:@[ @0, @10, @0, @0, @(-1), @(-1), @0, @100, @0, @0 ]];
  [sticky calculateStickyTranslateWithOffset:150 isVertical:YES scrollerSize:200 maxOffset:300];
  XCTAssertEqualWithAccuracy(sticky.backgroundManager.postTranslate.y, 60.f, 0.001f);

  [sticky updateSticky:nil];

  XCTAssertNil(sticky.sticky);
  XCTAssertTrue(CGPointEqualToPoint(sticky.backgroundManager.postTranslate, CGPointZero));
}

@end

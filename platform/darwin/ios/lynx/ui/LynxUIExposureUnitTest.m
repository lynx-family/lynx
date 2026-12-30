// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxUIExposureUnitTest.h"
#import <Lynx/LynxEngineProxy.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUIScroller.h>
#import <Lynx/LynxUITransfer.h>
#import <Lynx/LynxUIView.h>

@interface LynxUIExposure (TransferTest)
- (BOOL)uiInWindow:(LynxUI *)ui;
@end

@implementation LynxUIExposureUnitTest

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testStopExposure {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  NSMutableSet<LynxUIExposureDetail *> *set = OCMClassMock([NSMutableSet class]);
  mockExposure.uiInWindowMapBefore = set;

  [mockExposure stopExposure:@{@"sendEvent" : @NO}];
  OCMVerify([mockExposure removeFromRunLoop]);
  OCMVerify(never(), [mockExposure sendEvent:[OCMArg any] eventName:@"disexposure"]);
  OCMVerify(never(), [set removeAllObjects]);

  [mockExposure stopExposure:@{@"sendEvent" : @YES}];
  OCMVerify(times(2), [mockExposure removeFromRunLoop]);
  OCMVerify([mockExposure sendEvent:[OCMArg any] eventName:@"disexposure"]);
  OCMVerify([set removeAllObjects]);
}

- (void)testResumeExposure {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  NSMutableDictionary<NSString *, LynxUIExposureDetail *> *map =
      OCMPartialMock([NSMutableDictionary dictionary]);
  mockExposure.exposedLynxUIMap = map;
  OCMStub([map count]).andReturn(2);
  [mockExposure resumeExposure];
  OCMVerify([mockExposure addExposureToRunLoop]);
}

- (void)testAddExposureToRunLoop {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  NSMutableDictionary<NSString *, LynxUIExposureDetail *> *map =
      OCMPartialMock([NSMutableDictionary dictionary]);
  mockExposure.exposedLynxUIMap = map;
  OCMStub([map count]).andReturn(2);
  [mockExposure stopExposure:@{@"sendEvent" : @YES}];
  [mockExposure addExposureToRunLoop];
  XCTAssertNil(mockExposure.displayLink);
  [mockExposure resumeExposure];
  XCTAssertNotNil(mockExposure.displayLink);
}

- (void)testDisableExposureDetection {
  LynxUIExposure *exposure = [[LynxUIExposure alloc] init];
  [exposure setEnableExposureDetection:NO];

  LynxUI *ui = [[LynxUI alloc] init];
  ui.sign = 1;
  ui.exposureID = @"1";
  [exposure addLynxUI:ui withUniqueIdentifier:nil extraData:nil useOptions:nil];
  [exposure addExposureToRunLoop];

  XCTAssertEqual(exposure.exposedLynxUIMap.count, 0);
  XCTAssertNil(exposure.displayLink);
}

- (void)testAddLynxUI {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  NSMutableDictionary<NSString *, LynxUIExposureDetail *> *map =
      OCMPartialMock([NSMutableDictionary dictionary]);
  mockExposure.exposedLynxUIMap = map;
  LynxUIContext *mockCtx = OCMPartialMock([[LynxUIContext alloc] init]);
  mockCtx.uiExposure = mockExposure;

  LynxUI *ui = [[LynxUI alloc] init];
  [ui setRawEvents:[NSSet setWithArray:@[ @"uiappear(bindEvent)" ]] andLepusRawEvents:nil];
  ui.sign = 1;
  ui.context = mockCtx;
  [LynxPropsProcessor updateProp:@"1" withKey:@"exposure-id" forUI:ui];
  [ui propsDidUpdate];
  [ui performSelector:@selector(onNodeReadyForUIOwner)];

  // Add LynxUI, for global event and custom event
  OCMVerify([mockExposure addExposureToRunLoop]);
  XCTAssertTrue([map count] == 2);
}

- (void)testRemoveLynxUI {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  NSMutableDictionary<NSString *, LynxUIExposureDetail *> *map =
      OCMPartialMock([NSMutableDictionary dictionary]);
  mockExposure.exposedLynxUIMap = map;
  LynxUIContext *mockCtx = OCMPartialMock([[LynxUIContext alloc] init]);
  mockCtx.uiExposure = mockExposure;

  LynxUI *ui = [[LynxUI alloc] init];
  [ui setRawEvents:[NSSet setWithArray:@[ @"uiappear(bindEvent)" ]] andLepusRawEvents:nil];
  ui.sign = 1;
  ui.context = mockCtx;
  [LynxPropsProcessor updateProp:@"1" withKey:@"exposure-id" forUI:ui];
  [ui propsDidUpdate];
  [ui performSelector:@selector(onNodeReadyForUIOwner)];

  // Remove LynxUI, for global event and custom event
  [mockCtx removeUIFromExposedMap:ui withUniqueIdentifier:nil];
  OCMVerify(times(2), [mockExposure removeFromRunLoop]);
  XCTAssertTrue([map count] == 0);
}

- (void)testUIAppearNotifiesNativeEventObserver {
  LynxEngineProxy *engineProxy = OCMClassMock([LynxEngineProxy class]);
  LynxEventEmitter *emitter = [[LynxEventEmitter alloc] initWithLynxEngineProxy:engineProxy];
  id observer = OCMProtocolMock(@protocol(LynxEventObserver));
  [emitter addObserver:observer];
  [emitter addObserver:observer];

  LynxUIExposure *exposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  OCMStub([exposure addExposureToRunLoop]);
  LynxUIContext *context = OCMPartialMock([[LynxUIContext alloc] init]);
  context.uiExposure = exposure;
  OCMStub([context eventEmitter]).andReturn(emitter);
  LynxUI *ui = [[LynxUI alloc] init];
  ui.sign = 42;
  ui.context = context;
  [ui setRawEvents:[NSSet setWithArray:@[ @"uiappear(bindEvent)" ]] andLepusRawEvents:[NSSet set]];
  [context addUIToExposedMap:ui];
  XCTAssertEqual(exposure.exposedLynxUIMap.count, 1);

  NSMutableSet *details = [NSMutableSet setWithArray:exposure.exposedLynxUIMap.allValues];
  [exposure sendEvent:details eventName:@"exposure"];
  OCMVerify(times(1), [engineProxy sendCustomEvent:[OCMArg any]]);
  OCMVerify(times(1), [observer onLynxEvent:LynxEventTypeCustomEvent
                                      event:[OCMArg checkWithBlock:^BOOL(LynxCustomEvent *event) {
                                        return [event.eventName isEqualToString:@"uiappear"] &&
                                               event.targetSign == 42 &&
                                               event.params[@"timestamp"] != nil;
                                      }]]);

  [emitter removeObserver:observer];
  [exposure sendEvent:details eventName:@"exposure"];
  OCMVerify(times(2), [engineProxy sendCustomEvent:[OCMArg any]]);
  OCMVerify(times(1), [observer onLynxEvent:LynxEventTypeCustomEvent event:[OCMArg any]]);
  [context removeUIFromExposedMap:ui];
}

- (void)testUIDisappearDispatchesOncePerViewportExit {
  LynxEngineProxy *engineProxy = OCMClassMock([LynxEngineProxy class]);
  LynxEventEmitter *emitter = [[LynxEventEmitter alloc] initWithLynxEngineProxy:engineProxy];
  NSMutableArray<LynxCustomEvent *> *events = [NSMutableArray array];
  OCMStub([engineProxy sendCustomEvent:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    __unsafe_unretained LynxCustomEvent *event;
    [invocation getArgument:&event atIndex:2];
    [events addObject:event];
  });

  CGRect viewport = CGRectMake(0, 0, 100, 100);
  CGRect screen = CGRectMake(0, 0, 100, 200);
  __attribute__((objc_precise_lifetime)) LynxRootUI *root = OCMClassMock([LynxRootUI class]);
  OCMStub([root getBoundingClientRectToScreen]).andReturn(viewport);
  LynxUIExposure *exposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  exposure.rootUI = root;
  // Drive exposure scans explicitly so their count does not depend on display refresh timing.
  OCMStub([exposure addExposureToRunLoop]);
  LynxUIContext *context = OCMPartialMock([[LynxUIContext alloc] init]);
  context.uiExposure = exposure;
  OCMStub([context eventEmitter]).andReturn(emitter);

  LynxUIView *ui = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  // Supply the mounted state without relying on a simulator key window.
  OCMStub([ui isVisible]).andReturn(YES);
  ui.sign = 42;
  ui.context = context;
  ui.frame = CGRectMake(10, 10, 20, 20);
  ui.exposureID = @"item";
  ui.exposureScene = @"list";
  [ui setRawEvents:[NSSet setWithArray:@[ @"uiappear(bindEvent)", @"uidisappear(bindEvent)" ]]
      andLepusRawEvents:[NSSet set]];
  CGRect outsideViewport = CGRectOffset(ui.frame, 0, CGRectGetHeight(viewport));
  __block CGRect targetRect = outsideViewport;
  OCMStub([ui getBoundingClientRectToScreen]).andDo(^(NSInvocation *invocation) {
    [invocation setReturnValue:&targetRect];
  });
  OCMStub([exposure borderOfExposureScreen:ui]).andReturn(screen);
  [context addUIToExposedMap:ui];

  [exposure exposureHandler:nil];
  XCTAssertEqual(events.count, 0u);
  targetRect = ui.frame;
  [exposure exposureHandler:nil];
  XCTAssertEqual(events.count, 1u);
  targetRect = outsideViewport;
  [exposure exposureHandler:nil];
  [exposure exposureHandler:nil];
  XCTAssertEqual(events.count, 2u);

  targetRect = ui.frame;
  [exposure exposureHandler:nil];
  targetRect = outsideViewport;
  [exposure exposureHandler:nil];
  XCTAssertEqualObjects([events valueForKey:@"eventName"],
                        (@[ @"uiappear", @"uidisappear", @"uiappear", @"uidisappear" ]));
  for (LynxCustomEvent *event in events) {
    XCTAssertEqual(event.targetSign, 42);
    XCTAssertEqualObjects(event.paramsName, @"detail");
    XCTAssertEqualObjects(event.params[@"exposure-id"], @"item");
    XCTAssertEqualObjects(event.params[@"exposure-scene"], @"list");
  }
  [context removeUIFromExposedMap:ui];
}

- (void)testEventObserverCanRemoveItselfDuringLayoutCallback {
  LynxEngineProxy *engineProxy = OCMClassMock([LynxEngineProxy class]);
  LynxEventEmitter *emitter = [[LynxEventEmitter alloc] initWithLynxEngineProxy:engineProxy];
  id observer = OCMProtocolMock(@protocol(LynxEventObserver));
  id remainingObserver = OCMProtocolMock(@protocol(LynxEventObserver));
  __weak LynxEventEmitter *weakEmitter = emitter;
  __weak id weakObserver = observer;
  OCMStub([observer onLynxEvent:LynxEventTypeLayoutEvent event:[OCMArg isNil]])
      .andDo(^(NSInvocation *invocation) {
        [weakEmitter removeObserver:weakObserver];
      });
  [emitter addObserver:observer];
  [emitter addObserver:remainingObserver];

  [emitter dispatchLayoutEvent];
  [emitter dispatchLayoutEvent];
  OCMVerify(times(1), [observer onLynxEvent:LynxEventTypeLayoutEvent event:[OCMArg isNil]]);
  OCMVerify(times(2), [remainingObserver onLynxEvent:LynxEventTypeLayoutEvent
                                               event:[OCMArg isNil]]);
}

- (void)testInterceptedUIAppearDoesNotNotifyEventObservers {
  LynxEngineProxy *engineProxy = OCMClassMock([LynxEngineProxy class]);
  LynxEventEmitter *emitter = [[LynxEventEmitter alloc] initWithLynxEngineProxy:engineProxy];
  id observer = OCMProtocolMock(@protocol(LynxEventObserver));
  [emitter addObserver:observer];
  [emitter setEventReporterBlock:^BOOL(LynxEvent *event) {
    return YES;
  }];

  LynxCustomEvent *event = [[LynxCustomEvent alloc] initWithName:@"uiappear" targetSign:42];
  [emitter sendCustomEvent:event];
  OCMVerify(never(), [engineProxy sendCustomEvent:[OCMArg any]]);
  OCMVerify(never(), [observer onLynxEvent:LynxEventTypeCustomEvent event:[OCMArg any]]);
}

- (void)testOverlayExposure {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  LynxRootUI *mockRoot =
      OCMPartialMock([[LynxRootUI alloc] initWithLynxView:(LynxView *)[UIView new]]);
  OCMStub([mockRoot isVisible]).andReturn(YES);
  OCMStub([mockRoot getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 400, 300, 100));
  mockExposure.rootUI = mockRoot;
  LynxUIView *mockOverlay = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  OCMStub([mockOverlay isVisible]).andReturn(YES);
  OCMExpect([mockOverlay isOverlay]).andReturn(NO);
  LynxUIView *mockUI = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  OCMStub([mockUI isVisible]).andReturn(YES);
  LynxUIView *mockExposeTarget = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  mockExposeTarget.exposureID = @"1";
  OCMStub([mockExposeTarget isVisible]).andReturn(YES);
  OCMStub([mockExposeTarget getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 0, 300, 50));
  OCMStub([mockExposure borderOfExposureScreen:mockExposeTarget])
      .andReturn(CGRectMake(0, 0, 300, 500));

  [mockRoot insertChild:mockOverlay atIndex:0];
  [mockOverlay insertChild:mockUI atIndex:0];
  [mockUI insertChild:mockExposeTarget atIndex:0];

  mockExposeTarget.frame = CGRectMake(0, 0, 300, 50);
  [mockExposure addLynxUI:mockExposeTarget withUniqueIdentifier:nil extraData:nil useOptions:nil];
  [mockExposure stopExposure:@{@"sendEvent" : @YES}];
  mockExposure.isStopExposure = NO;

  [mockExposure exposureHandler:nil];
  XCTAssertTrue(mockExposure.uiInWindowMapBefore.count == 0);
  OCMExpect([mockOverlay isOverlay]).andReturn(YES);
  [mockExposure exposureHandler:nil];
  XCTAssertTrue(mockExposure.uiInWindowMapBefore.count == 1);
  OCMVerifyAll(mockOverlay);
}

- (void)testTransferExposureUsesWrapperWhenPageAndHostMove {
  UIWindow *window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 400, 600)];
  UIView *page = [[UIView alloc] initWithFrame:CGRectMake(10, 20, 200, 150)];
  [window addSubview:page];
  LynxRootUI *root = [[LynxRootUI alloc] initWithLynxView:(LynxView *)page];
  LynxUIContext *context = [LynxUIContext new];
  context.rootUI = root;
  root.context = context;
  LynxUITransfer *transfer = [LynxUITransfer new];
  transfer.context = context;
  [root insertChild:transfer atIndex:0];
  UIView *wrapper = transfer.touchEventSourceView;
  [window addSubview:wrapper];
  LynxUIView *child = [[LynxUIView alloc] initWithView:[UIView new]];
  child.context = context;
  [transfer insertChild:child atIndex:0];
  CGRect local = CGRectMake(10, 15, 80, 60);
  child.frame = local;
  child.view.frame = local;
  LynxUIExposure *exposure = OCMPartialMock([LynxUIExposure new]);
  exposure.rootUI = root;
  OCMStub([exposure borderOfExposureScreen:child]).andReturn(window.bounds);
  for (NSNumber *offset in @[ @0, @50 ]) {
    page.frame = CGRectMake(10, 20 - offset.doubleValue * 10, 200, 150);
    wrapper.frame = CGRectMake(40, 100 - offset.doubleValue, 200, 100);
    XCTAssertTrue([exposure uiInWindow:child]);
  }
  child.view.frame = CGRectOffset(local, 0, 100);
  XCTAssertFalse([exposure uiInWindow:child]);
  [(id)exposure stopMocking];
}

- (void)testClipExposure {
  LynxUIExposure *mockExposure = OCMPartialMock([[LynxUIExposure alloc] init]);
  LynxRootUI *mockRoot =
      OCMPartialMock([[LynxRootUI alloc] initWithLynxView:(LynxView *)[UIView new]]);
  OCMStub([mockRoot isVisible]).andReturn(YES);
  OCMStub([mockRoot getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 0, 300, 500));
  mockExposure.rootUI = mockRoot;
  LynxUIView *mockScrollUI =
      OCMPartialMock([[LynxUIScroller alloc] initWithView:[UIScrollView new]]);
  OCMStub([mockScrollUI isVisible]).andReturn(YES);
  OCMStub([mockScrollUI getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 0, 300, 100));
  LynxUIView *mockClipUI = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  OCMStub([mockClipUI isVisible]).andReturn(YES);
  mockClipUI.enableExposureUIClip = kLynxEventPropEnable;
  OCMStub([mockClipUI getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 150, 300, 100));
  LynxUIView *mockExposeTarget = OCMPartialMock([[LynxUIView alloc] initWithView:[UIView new]]);
  mockExposeTarget.exposureID = @"1";
  OCMStub([mockExposeTarget isVisible]).andReturn(YES);
  OCMStub([mockExposeTarget getBoundingClientRectToScreen]).andReturn(CGRectMake(0, 300, 300, 50));
  OCMStub([mockExposure borderOfExposureScreen:mockExposeTarget])
      .andReturn(CGRectMake(0, 0, 300, 500));

  [mockRoot insertChild:mockScrollUI atIndex:0];
  [mockScrollUI insertChild:mockClipUI atIndex:0];
  [mockClipUI insertChild:mockExposeTarget atIndex:0];

  mockExposeTarget.frame = CGRectMake(0, 150, 300, 50);
  [mockExposure addLynxUI:mockExposeTarget withUniqueIdentifier:nil extraData:nil useOptions:nil];
  [mockExposure stopExposure:@{@"sendEvent" : @YES}];
  mockExposure.isStopExposure = NO;

  [mockExposure exposureHandler:nil];
  XCTAssertTrue(mockExposure.uiInWindowMapBefore.count == 0);
  mockScrollUI.enableExposureUIClip = kLynxEventPropDisable;
  [mockExposure exposureHandler:nil];
  XCTAssertTrue(mockExposure.uiInWindowMapBefore.count == 0);
  mockClipUI.enableExposureUIClip = kLynxEventPropDisable;
  [mockExposure exposureHandler:nil];
  XCTAssertTrue(mockExposure.uiInWindowMapBefore.count == 1);
}

@end

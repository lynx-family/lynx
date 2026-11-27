// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxComponentRegistry.h>
#import <Lynx/LynxContext+Private.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxMemoryRecord.h>
#import <Lynx/LynxShadowNodeOwner.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxUIView.h>
#import <Lynx/LynxView.h>
#import <Lynx/LynxWeakProxy.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import "LynxUIContext+Internal.h"

#import "LynxUI+Private.h"
#import "LynxUIOwner+Private.h"
#import "LynxUnifiedGestureArena.h"

@interface LynxExternalMemoryRecordingContext : LynxContext
@property(nonatomic) NSUInteger reportCount;
@property(nonatomic, strong) XCTestExpectation *reportExpectation;
@end

@implementation LynxExternalMemoryRecordingContext

- (void)reportExternalMemoryWithTotalSize:(int64_t)totalSize garbageSize:(int64_t)garbageSize {
  (void)totalSize;
  (void)garbageSize;
  self.reportCount += 1;
  [self.reportExpectation fulfill];
}

@end

@interface LynxUIOwner (ExternalMemoryUnitTest)
@property(nonatomic, readonly) NSSet<NSNumber *> *externalMemoryReportCandidateIds;
@end

@interface LynxUIOwnerUnitTest : XCTestCase
@property(nonatomic, strong) LynxUIOwner *uiOwner;
@end

@implementation LynxUIOwnerUnitTest

- (void)testMemoryUsageDeduplicatesSharedOwnersWithoutReadSideEffects {
  id firstOwner = [NSMutableString stringWithString:@"shared-owner"];
  id secondOwner = [NSMutableString stringWithString:@"shared-owner"];
  NSMutableDictionary<NSNumber *, LynxUI *> *holder = [NSMutableDictionary new];
  __block int64_t sharedBytes = 100;
  for (int index = 1; index <= 3; ++index) {
    id ui = OCMClassMock([LynxUI class]);
    OCMStub([ui tagName]).andReturn(index == 3 ? @"surface-other" : @"surface");
    id sharedOwner = index == 3 ? secondOwner : firstOwner;
    OCMStub([ui memoryUsageBytesWithSharedOwners:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
      NSHashTable *__unsafe_unretained sharedOwners = nil;
      [invocation getArgument:&sharedOwners atIndex:2];
      int64_t bytes = index * 10;
      if (![sharedOwners containsObject:sharedOwner]) {
        [sharedOwners addObject:sharedOwner];
        bytes += index == 3 ? 200 : sharedBytes;
      }
      [invocation setReturnValue:&bytes];
    });
    OCMStub([ui memoryUsageDetail]).andReturn(@{@"source" : @"test"});
    holder[@(index)] = ui;
  }
  id ordinary = OCMPartialMock([LynxUI new]);
  OCMStub([ordinary tagName]).andReturn(@"ordinary");
  OCMStub([ordinary memoryUsageBytes]).andReturn((int64_t)40);
  holder[@4] = ordinary;
  NSHashTable *sharedOwners =
      [NSHashTable hashTableWithOptions:NSPointerFunctionsStrongMemory |
                                        NSPointerFunctionsObjectPointerPersonality];
  [sharedOwners addObject:firstOwner];
  XCTAssertEqual([ordinary memoryUsageBytesWithSharedOwners:sharedOwners], 40);
  XCTAssertEqual(sharedOwners.count, 1U);

  [self.uiOwner setValue:holder forKey:@"uiHolder"];
  NSDictionary<NSString *, LynxMemoryRecord *> *records = [self.uiOwner getMemoryUsage];
  XCTAssertEqual(records[@"surface"].sizeBytes, 130);
  XCTAssertEqual(records[@"surface"].instanceCount, 2);
  XCTAssertEqualObjects(records[@"surface"].detail[@"source"], @"test");
  XCTAssertEqual(records[@"surface-other"].sizeBytes, 230);
  XCTAssertEqual(records[@"ordinary"].sizeBytes, 40);
  XCTAssertEqual([self.uiOwner getMemoryUsage][@"surface"].sizeBytes, 130);

  id alias = OCMClassMock([LynxUI class]);
  OCMStub([alias tagName]).andReturn(@"surface-alias");
  OCMStub([alias memoryUsageBytesWithSharedOwners:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    NSHashTable *__unsafe_unretained owners = nil;
    [invocation getArgument:&owners atIndex:2];
    int64_t bytes = 20;
    if (![owners containsObject:firstOwner]) {
      [owners addObject:firstOwner];
      bytes += sharedBytes;
    }
    [invocation setReturnValue:&bytes];
  });
  holder[@2] = alias;
  sharedBytes = 150;
  records = [self.uiOwner getMemoryUsage];
  XCTAssertEqual(records[@"surface"].sizeBytes + records[@"surface-alias"].sizeBytes, 180);
  XCTAssertEqual(records[@"surface"].instanceCount, 1);
  XCTAssertEqual(records[@"surface-alias"].instanceCount, 1);

  [holder removeObjectsForKeys:@[ @1, @2, @3 ]];
  records = [self.uiOwner getMemoryUsage];
  XCTAssertEqual(records.count, 1U);
  XCTAssertNil(records[@"surface"]);
  XCTAssertNil(records[@"surface-alias"]);
  XCTAssertNil(records[@"surface-other"]);
  XCTAssertEqual(records[@"ordinary"].sizeBytes, 40);
  // A diagnostic read cannot consume removal state needed by the reporter.
  XCTAssertEqual([self.uiOwner getMemoryUsage].count, records.count);
  XCTAssertEqual([self.uiOwner getMemoryUsage][@"ordinary"].sizeBytes, 40);
  [holder removeAllObjects];
  XCTAssertEqual([self.uiOwner getMemoryUsage].count, 0U);
  XCTAssertEqual([self.uiOwner getMemoryUsage].count, 0U);
}

- (void)setUp {
  self.uiOwner = [[LynxUIOwner alloc] init];
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testGetTagInfo {
  [LynxEnv sharedInstance];

  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:nil
                                          componentRegistry:[LynxComponentScopeRegistry new]
                                              screenMetrics:nil];

  XCTAssert([self.uiOwner getTagInfo:@"list"] == LynxShadowNodeTypeCommon);
  XCTAssert([self.uiOwner getTagInfo:@"text"] == LynxShadowNodeTypeCustom);
  XCTAssert([self.uiOwner getTagInfo:@"view"] == LynxShadowNodeTypeCommon);
  XCTAssert([self.uiOwner getTagInfo:@"raw-text"] == LynxShadowNodeTypeCustom |
            LynxShadowNodeTypeVirtual);
  XCTAssert([self.uiOwner getTagInfo:@"inline-text"] == LynxShadowNodeTypeCustom |
            LynxShadowNodeTypeVirtual);
  XCTAssert([self.uiOwner getTagInfo:@"xxxx"] == 0);
}

- (void)createNamedViewWithSign:(NSInteger)sign {
  [self.uiOwner createUIWithSign:sign
                         tagName:@"view"
                        eventSet:[NSSet set]
                   lepusEventSet:[NSSet set]
                           props:@{@"name" : @"replacement-target"}
                       nodeIndex:0
              gestureDetectorSet:[NSSet set]];
}

- (void)prepareNamedViewOwner {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                          componentRegistry:registry
                                              screenMetrics:nil];
}

- (void)testRecyclingOldNodePreservesSameNameReplacement {
  [self prepareNamedViewOwner];
  [self createNamedViewWithSign:1];
  [self createNamedViewWithSign:2];
  LynxUI *replacement = [self.uiOwner findUIBySign:2];
  XCTAssertNotNil(replacement.view);
  XCTAssertEqual([self.uiOwner weakLynxUIWithName:@"replacement-target"].target, replacement);

  [self.uiOwner recycleNode:1];
  XCTAssertNil([self.uiOwner findUIBySign:1]);
  XCTAssertEqual([self.uiOwner findUIBySign:2], replacement);
  XCTAssertEqual([self.uiOwner weakLynxUIWithName:@"replacement-target"].target, replacement);

  [self.uiOwner recycleNode:2];
  XCTAssertNil([self.uiOwner weakLynxUIWithName:@"replacement-target"]);
}

- (void)testCleanupOfOldCreatedNodePreservesSameNameReplacement {
  [self prepareNamedViewOwner];
  [self createNamedViewWithSign:1];
  [self createNamedViewWithSign:2];
  LynxUI *replacement = [self.uiOwner findUIBySign:2];
  [self.uiOwner cleanupCreatedUIWithSign:1];
  XCTAssertNil([self.uiOwner findUIBySign:1]);
  XCTAssertEqual([self.uiOwner weakLynxUIWithName:@"replacement-target"].target, replacement);
}

- (void)testRecyclingBeforeCreatingSameNameReplacement {
  [self prepareNamedViewOwner];
  [self createNamedViewWithSign:1];
  [self.uiOwner recycleNode:1];
  XCTAssertNil([self.uiOwner weakLynxUIWithName:@"replacement-target"]);
  [self createNamedViewWithSign:2];
  XCTAssertEqual([self.uiOwner weakLynxUIWithName:@"replacement-target"].target,
                 [self.uiOwner findUIBySign:2]);
}

- (void)testExternalMemoryRemovedNodeCandidatesTrackDetachedLifetime {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                          componentRegistry:registry
                                              screenMetrics:nil];
  [self.uiOwner createUIWithSign:1
                         tagName:@"page"
                        eventSet:[NSSet set]
                   lepusEventSet:[NSSet set]
                           props:@{}
                       nodeIndex:0
              gestureDetectorSet:[NSSet set]];
  [self.uiOwner createUIWithSign:2
                         tagName:@"view"
                        eventSet:[NSSet set]
                   lepusEventSet:[NSSet set]
                           props:@{}
                       nodeIndex:0
              gestureDetectorSet:[NSSet set]];
  [self.uiOwner createUIWithSign:3
                         tagName:@"view"
                        eventSet:[NSSet set]
                   lepusEventSet:[NSSet set]
                           props:@{}
                       nodeIndex:0
              gestureDetectorSet:[NSSet set]];

  LynxUI *root = [self.uiOwner findUIBySign:1];
  LynxUI *parent = [self.uiOwner findUIBySign:2];
  LynxUI *child = [self.uiOwner findUIBySign:3];

  [self.uiOwner insertNode:2 toParent:1 atIndex:0];
  [self.uiOwner insertNode:3 toParent:2 atIndex:0];
  [self.uiOwner cacheRemovedUIId:2];
  [self.uiOwner onNodeRemoved:2];
  LynxExternalMemorySnapshot attached = [self.uiOwner getExternalMemorySnapshot];
  XCTAssertEqual(attached.garbageSize, 0);

  [self.uiOwner detachNode:2];
  [self.uiOwner cacheRemovedUIId:2];
  [self.uiOwner cacheRemovedUIId:2];
  [self.uiOwner cacheRemovedUIId:3];
  [self.uiOwner onNodeRemoved:2];
  [self.uiOwner onNodeRemoved:3];
  LynxExternalMemorySnapshot detached = [self.uiOwner getExternalMemorySnapshot];
  XCTAssertEqual(detached.totalSize, attached.totalSize);
  XCTAssertEqual(detached.garbageSize, [parent memoryUsageBytes] + [child memoryUsageBytes]);
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 2U);
  XCTAssertEqual([self.uiOwner getExternalMemorySnapshot].garbageSize, detached.garbageSize);

  [self.uiOwner insertNode:2 toParent:1 atIndex:0];
  XCTAssertEqual([self.uiOwner getExternalMemorySnapshot].garbageSize, 0);
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 2U);

  [self.uiOwner detachNode:2];
  [self.uiOwner cacheRemovedUIId:2];
  [self.uiOwner cacheRemovedUIId:3];
  [self.uiOwner onNodeRemoved:2];
  [self.uiOwner recycleNode:3];
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 1U);
  [self.uiOwner recycleNode:2];
  XCTAssertNil([self.uiOwner findUIBySign:2]);
  XCTAssertNil([self.uiOwner findUIBySign:3]);
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 0U);
  LynxExternalMemorySnapshot destroyed = [self.uiOwner getExternalMemorySnapshot];
  XCTAssertEqual(destroyed.totalSize, [root memoryUsageBytes]);
  XCTAssertEqual(destroyed.garbageSize, 0);
}

- (void)testExternalMemorySnapshotPrunesMissingCandidates {
  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:nil
                                          componentRegistry:[LynxComponentScopeRegistry new]
                                              screenMetrics:nil];
  [self.uiOwner cacheRemovedUIId:404];
  [self.uiOwner cacheRemovedUIId:405];
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 2U);

  LynxExternalMemorySnapshot snapshot = [self.uiOwner getExternalMemorySnapshot];
  XCTAssertEqual(snapshot.totalSize, 0);
  XCTAssertEqual(snapshot.garbageSize, 0);
  XCTAssertEqual(self.uiOwner.externalMemoryReportCandidateIds.count, 0U);
}

- (void)testExternalMemoryReportRequestIsCoalesced {
  LynxExternalMemoryRecordingContext *context = [LynxExternalMemoryRecordingContext new];
  context.reportExpectation = [self expectationWithDescription:@"external memory report"];
  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:nil
                                          componentRegistry:[LynxComponentScopeRegistry new]
                                              screenMetrics:nil];
  self.uiOwner.uiContext.lynxContext = context;

  [self.uiOwner requestExternalMemoryReport:0];
  [self.uiOwner requestExternalMemoryReport:0];

  [self waitForExpectations:@[ context.reportExpectation ] timeout:1];
  XCTAssertEqual(context.reportCount, 1U);
}

- (void)testExternalMemoryReportSkipsDestroyedContext {
  LynxExternalMemoryRecordingContext *context = [LynxExternalMemoryRecordingContext new];
  context.hasLynxViewDestroyed = YES;
  context.reportExpectation = [self expectationWithDescription:@"no external memory report"];
  context.reportExpectation.inverted = YES;
  self.uiOwner = [[LynxUIOwner alloc] initWithContainerView:nil
                                          componentRegistry:[LynxComponentScopeRegistry new]
                                              screenMetrics:nil];
  self.uiOwner.uiContext.lynxContext = context;

  [self.uiOwner requestExternalMemoryReport:0];

  [self waitForExpectations:@[ context.reportExpectation ] timeout:0.1];
  XCTAssertEqual(context.reportCount, 0U);
}

- (void)testInitialPositionChangeListenerRegistration {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  LynxUIOwner *owner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                                componentRegistry:registry
                                                    screenMetrics:nil];
  id rectCache = OCMStrictClassMock([NSMapTable class]);
  [owner setValue:rectCache forKey:@"lastPositionChangeRects"];
  NSSet<NSString *> *responseChainEvents = [NSSet setWithObject:@"positionchange(bindEvent)"];
  NSSet<NSString *> *globalBindEvents = [NSSet setWithObject:@"positionchange(global-bindEvent)"];

  [owner createUIWithSign:1
                  tagName:@"view"
                 eventSet:responseChainEvents
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];
  [owner createUIWithSign:2
                  tagName:@"view"
                 eventSet:globalBindEvents
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];
  [owner createUIWithSign:3
                  tagName:@"view"
                 eventSet:nil
            lepusEventSet:[NSSet setWithObject:@"positionchange(catchEvent)"]
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];
  [owner createUIWithSign:4
                  tagName:@"view"
                 eventSet:nil
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];

  NSSet<NSNumber *> *listeners = [owner valueForKey:@"positionChangeListeners"];
  XCTAssertTrue([listeners containsObject:@1]);
  XCTAssertFalse([listeners containsObject:@2]);
  XCTAssertTrue([listeners containsObject:@3]);
  XCTAssertFalse([listeners containsObject:@4]);
}

- (void)testResolvedClassCreationRegistersPositionChangeListener {
  LynxUIOwner *owner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                                componentRegistry:nil
                                                    screenMetrics:nil];
  id rectCache = OCMStrictClassMock([NSMapTable class]);
  [owner setValue:rectCache forKey:@"lastPositionChangeRects"];

  [owner createUISyncWithSign:1
                      tagName:@"view"
                        clazz:[LynxUIView class]
               supportedState:LynxSupportedTag
                     eventSet:[NSSet setWithObject:@"positionchange(bindEvent)"]
                lepusEventSet:nil
                        props:nil
                    nodeIndex:0
           gestureDetectorSet:nil];

  [owner createUISyncWithSign:2
                      tagName:@"view"
                        clazz:[LynxUIView class]
               supportedState:LynxSupportedTag
                     eventSet:nil
                lepusEventSet:nil
                        props:nil
                    nodeIndex:0
           gestureDetectorSet:nil];

  NSSet<NSNumber *> *listeners = [owner valueForKey:@"positionChangeListeners"];
  XCTAssertTrue([listeners containsObject:@1]);
  XCTAssertFalse([listeners containsObject:@2]);
}

- (void)testPositionChangeListenerUpdateRemovesDynamicUnbind {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  LynxUIOwner *owner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                                componentRegistry:registry
                                                    screenMetrics:nil];
  [owner createUIWithSign:1
                  tagName:@"view"
                 eventSet:[NSSet setWithObject:@"positionchange(bindEvent)"]
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];

  LynxUI *ui = [owner findUIBySign:1];
  NSMapTable<LynxUI *, NSValue *> *rectCache = [owner valueForKey:@"lastPositionChangeRects"];
  [rectCache setObject:[NSValue valueWithCGRect:CGRectMake(1, 2, 3, 4)] forKey:ui];
  XCTAssertNotNil([owner valueForKey:@"positionChangeObserver"]);

  [owner updateUIWithSign:1
                    props:nil
                 eventSet:[NSSet set]
            lepusEventSet:nil
       gestureDetectorSet:nil];

  NSSet<NSNumber *> *listeners = [owner valueForKey:@"positionChangeListeners"];
  XCTAssertFalse([listeners containsObject:@1]);
  XCTAssertNil([rectCache objectForKey:ui]);
  XCTAssertNil([owner valueForKey:@"positionChangeObserver"]);
  XCTAssertFalse([[owner valueForKey:@"positionChangeDispatchPending"] boolValue]);
}

- (void)testUnregisteredPositionChangeListenerSkipsCleanup {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  LynxUIOwner *owner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                                componentRegistry:registry
                                                    screenMetrics:nil];
  [owner createUIWithSign:1
                  tagName:@"view"
                 eventSet:nil
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];
  id rectCache = OCMStrictClassMock([NSMapTable class]);
  [owner setValue:rectCache forKey:@"lastPositionChangeRects"];

  [owner updateUIWithSign:1
                    props:nil
                 eventSet:[NSSet setWithObject:@"positionchange(global-bindEvent)"]
            lepusEventSet:nil
       gestureDetectorSet:nil];
  [owner recycleNode:1];

  XCTAssertEqual([[owner valueForKey:@"positionChangeListeners"] count], 0U);
  XCTAssertNil([owner valueForKey:@"positionChangeObserver"]);
  XCTAssertNil([owner findUIBySign:1]);
}

- (void)testRecycledPositionChangeListenerClearsRectCache {
  LynxComponentScopeRegistry *registry = [LynxComponentScopeRegistry new];
  [LynxComponentScopeRegistry registerBuiltInBehaviors:registry];
  LynxUIOwner *owner = [[LynxUIOwner alloc] initWithContainerView:[LynxView new]
                                                componentRegistry:registry
                                                    screenMetrics:nil];
  [owner createUIWithSign:1
                  tagName:@"view"
                 eventSet:[NSSet setWithObject:@"positionchange(bindEvent)"]
            lepusEventSet:nil
                    props:nil
                nodeIndex:0
       gestureDetectorSet:nil];
  LynxUI *ui = [owner findUIBySign:1];
  NSMapTable<LynxUI *, NSValue *> *rectCache = [owner valueForKey:@"lastPositionChangeRects"];
  [rectCache setObject:[NSValue valueWithCGRect:CGRectMake(1, 2, 3, 4)] forKey:ui];

  [owner recycleNode:1];

  XCTAssertNil([owner findUIBySign:1]);
  XCTAssertNil([rectCache objectForKey:ui]);
  XCTAssertEqual([[owner valueForKey:@"positionChangeListeners"] count], 0U);
  XCTAssertNil([owner valueForKey:@"positionChangeObserver"]);
  XCTAssertFalse([[owner valueForKey:@"positionChangeDispatchPending"] boolValue]);
}

- (void)testResetAllowsGestureHandlerImplementationReselectionForNextPage {
  self.uiOwner =
      [[LynxUIOwner alloc] initWithContainerView:nil
                               componentRegistry:[LynxComponentScopeRegistry new]
                                   screenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  LynxUIContext *uiContext = self.uiOwner.uiContext;

  [uiContext setEnableUnifiedGestureHandler:YES];
  [uiContext setEnableUnifiedGestureHandler:NO];
  [self.uiOwner initNewGestureInUIThread:YES
             enableUnifiedGestureHandler:uiContext.enableUnifiedGestureHandler];
  XCTAssertTrue(uiContext.enableUnifiedGestureHandler);
  XCTAssertNotNil(self.uiOwner.unifiedGestureArena);
  XCTAssertNil(self.uiOwner.gestureArenaManager);

  [self.uiOwner reset];
  [uiContext setEnableUnifiedGestureHandler:NO];
  [uiContext setEnableUnifiedGestureHandler:YES];
  [self.uiOwner initNewGestureInUIThread:YES
             enableUnifiedGestureHandler:uiContext.enableUnifiedGestureHandler];
  XCTAssertFalse(uiContext.enableUnifiedGestureHandler);
  XCTAssertNil(self.uiOwner.unifiedGestureArena);
  XCTAssertNotNil(self.uiOwner.gestureArenaManager);
}

@end

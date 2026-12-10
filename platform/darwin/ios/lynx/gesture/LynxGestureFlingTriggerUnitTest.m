// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <XCTest/XCTest.h>
#import "LynxGestureFlingTrigger.h"

static const CGFloat kTestDecelerationRate = 0.998f;
static const CGFloat kDistanceTolerance = 0.0001;

typedef void (^FlingCallback)(LynxGestureFlingTrigger *);

static NSTimeInterval FlingDuration(CGFloat velocity) {
  CGFloat coefficient = 1000.0 * log(kTestDecelerationRate);
  CGFloat threshold = 0.5 / UIScreen.mainScreen.scale;
  return log(-coefficient * threshold / fabs(velocity)) / coefficient;
}

static CGFloat FlingDistance(CGFloat velocity, NSTimeInterval elapsed) {
  CGFloat coefficient = 1000.0 * log(kTestDecelerationRate);
  return expm1(coefficient * elapsed) / coefficient * velocity;
}

@interface LynxGestureFlingTrigger (UnitTest)

@property(readonly, nonatomic, strong) CADisplayLink *displayLink;

- (void)tick:(CADisplayLink *)displayLink;

@end

@interface LynxGestureFlingTriggerWithTestClock : LynxGestureFlingTrigger

@property(nonatomic, assign) NSTimeInterval mediaTime;

- (void)tickAtTime:(NSTimeInterval)mediaTime;

@end

@implementation LynxGestureFlingTriggerWithTestClock

- (NSTimeInterval)currentMediaTime {
  return self.mediaTime;
}

- (void)tickAtTime:(NSTimeInterval)mediaTime {
  self.mediaTime = mediaTime;
  [self tick:self.displayLink];
}

@end

@interface LynxGestureFlingTriggerUnitTest : XCTestCase

@property(nonatomic, strong) LynxGestureFlingTrigger *trigger;
@property(nonatomic, strong) NSMutableArray<NSNumber *> *flingStates;
@property(nonatomic, copy) FlingCallback flingCallback;

@end

@implementation LynxGestureFlingTriggerUnitTest

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
  _trigger = [[LynxGestureFlingTrigger alloc] initWithTarget:self action:@selector(handleFling:)];
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testFlingState {
  XCTAssertFalse([_trigger startWithVelocity:CGPointMake(0, 0)]);
  XCTAssertTrue([_trigger startWithVelocity:CGPointMake(200, 0)]);
  XCTAssertTrue([_trigger startWithVelocity:CGPointMake(200, 200)]);

  XCTAssertTrue([_trigger startWithVelocity:CGPointMake(301, 200)]);

  XCTAssertTrue(_trigger.state == LynxGestureFlingTriggerStateStart);

  [_trigger tick:_trigger.displayLink];

  XCTAssertTrue(_trigger.state == LynxGestureFlingTriggerStateUpdate);

  [_trigger stop];

  [_trigger reset];
  XCTAssertTrue(_trigger.state == LynxGestureFlingTriggerStateEnd);
}

- (void)testDistanceAndCompletionAt60HzAnd120Hz {
  LynxGestureFlingTriggerWithTestClock *trigger60Hz = [self makeTriggerWithTestClock];
  LynxGestureFlingTriggerWithTestClock *trigger120Hz = [self makeTriggerWithTestClock];
  CGPoint velocity = CGPointMake(200, 400);
  NSTimeInterval startTime = trigger60Hz.mediaTime;
  NSTimeInterval duration = MAX(FlingDuration(velocity.x), FlingDuration(velocity.y));
  NSInteger finishFrame60Hz = (NSInteger)ceil(duration * 60);
  NSInteger finishFrame120Hz = (NSInteger)ceil(duration * 120);
  XCTAssertTrue([trigger60Hz startWithVelocity:velocity]);
  XCTAssertTrue([trigger120Hz startWithVelocity:velocity]);

  for (NSInteger frame = 1; frame <= finishFrame60Hz * 2; ++frame) {
    NSTimeInterval time = startTime + frame / 120.0;
    if (frame <= finishFrame120Hz) {
      [trigger120Hz tickAtTime:time];
      XCTAssertEqual(trigger120Hz.isFinished, frame == finishFrame120Hz, @"120 Hz frame %ld",
                     (long)frame);
    }
    if (frame % 2 == 0) {
      [trigger60Hz tickAtTime:time];
      XCTAssertEqual(trigger60Hz.isFinished, frame / 2 == finishFrame60Hz, @"60 Hz frame %ld",
                     (long)(frame / 2));
      XCTAssertEqualWithAccuracy(trigger60Hz.distance.x, trigger120Hz.distance.x,
                                 kDistanceTolerance);
      XCTAssertEqualWithAccuracy(trigger60Hz.distance.y, trigger120Hz.distance.y,
                                 kDistanceTolerance);
    }
  }
}

- (void)testTickWithZeroElapsedTime {
  LynxGestureFlingTriggerWithTestClock *trigger = [self makeTriggerWithTestClock];
  _flingStates = [NSMutableArray array];
  XCTAssertTrue([trigger startWithVelocity:CGPointMake(200, 400)]);

  [trigger tickAtTime:trigger.mediaTime];

  [self assertCallbacksThroughState:LynxGestureFlingTriggerStateUpdate];
  XCTAssertEqual(trigger.state, LynxGestureFlingTriggerStateUpdate);
  XCTAssertTrue(CGPointEqualToPoint(trigger.distance, CGPointZero));
  XCTAssertFalse(trigger.isFinished);
}

- (void)testNegativeVelocityWithInactiveAxis {
  LynxGestureFlingTriggerWithTestClock *trigger = [self makeTriggerWithTestClock];
  CGPoint velocity = CGPointMake(0, -200);
  NSTimeInterval elapsed = 0.25;
  XCTAssertTrue([trigger startWithVelocity:velocity]);

  [trigger tickAtTime:trigger.mediaTime + elapsed];

  XCTAssertEqual(trigger.distance.x, 0.0);
  XCTAssertLessThan(trigger.distance.y, 0.0);
  XCTAssertEqualWithAccuracy(trigger.distance.y, FlingDistance(velocity.y, elapsed),
                             kDistanceTolerance);
}

- (void)testTickPastDurationUpdatesFinalDistanceBeforeEnd {
  LynxGestureFlingTriggerWithTestClock *trigger = [self makeTriggerWithTestClock];
  CGPoint velocity = CGPointMake(200, -400);
  NSTimeInterval durationX = FlingDuration(velocity.x);
  NSTimeInterval durationY = FlingDuration(velocity.y);
  _flingStates = [NSMutableArray array];
  __block CGPoint distanceAtUpdate = CGPointZero;
  _flingCallback = ^(LynxGestureFlingTrigger *sender) {
    if (sender.state == LynxGestureFlingTriggerStateUpdate) {
      distanceAtUpdate = sender.distance;
    }
  };
  XCTAssertTrue([trigger startWithVelocity:velocity]);

  [trigger tickAtTime:trigger.mediaTime + MAX(durationX, durationY) + 1.0];

  [self assertCallbacksThroughState:LynxGestureFlingTriggerStateEnd];
  XCTAssertEqualWithAccuracy(distanceAtUpdate.x, FlingDistance(velocity.x, durationX),
                             kDistanceTolerance);
  XCTAssertEqualWithAccuracy(distanceAtUpdate.y, FlingDistance(velocity.y, durationY),
                             kDistanceTolerance);
  XCTAssertTrue(CGPointEqualToPoint(trigger.lastDistance, distanceAtUpdate));
  XCTAssertTrue(trigger.isFinished);
}

- (void)testStopInStartOrUpdateCancelsTick {
  for (NSNumber *state in
       @[ @(LynxGestureFlingTriggerStateStart), @(LynxGestureFlingTriggerStateUpdate) ]) {
    LynxGestureFlingTrigger *trigger = [self
        tickWithCallback:^(LynxGestureFlingTrigger *sender) {
          [sender stop];
        }
                 atState:state.unsignedIntegerValue];
    [self assertCallbacksThroughState:state.unsignedIntegerValue];
    XCTAssertTrue(trigger.isFinished);
    XCTAssertEqual(trigger.state, state.unsignedIntegerValue);
    XCTAssertTrue(CGPointEqualToPoint(trigger.lastDistance, CGPointZero));
  }
}

- (void)testResetInStartOrUpdateCancelsTick {
  for (NSNumber *state in
       @[ @(LynxGestureFlingTriggerStateStart), @(LynxGestureFlingTriggerStateUpdate) ]) {
    LynxGestureFlingTrigger *trigger = [self
        tickWithCallback:^(LynxGestureFlingTrigger *sender) {
          [sender reset];
        }
                 atState:state.unsignedIntegerValue];
    [self assertCallbacksThroughState:state.unsignedIntegerValue];
    XCTAssertTrue(trigger.isFinished);
    XCTAssertEqual(trigger.state, LynxGestureFlingTriggerStateEnd);
    XCTAssertTrue(CGPointEqualToPoint(trigger.distance, CGPointZero));
    XCTAssertTrue(CGPointEqualToPoint(trigger.lastDistance, CGPointZero));
  }
}

- (void)testRestartInStartUpdateOrEndLeavesReplacementActive {
  CGPoint replacementVelocity = CGPointMake(0, -300);
  for (NSNumber *state in @[
         @(LynxGestureFlingTriggerStateStart), @(LynxGestureFlingTriggerStateUpdate),
         @(LynxGestureFlingTriggerStateEnd)
       ]) {
    __block BOOL didRestart = NO;
    LynxGestureFlingTrigger *trigger = [self
        tickWithCallback:^(LynxGestureFlingTrigger *sender) {
          didRestart = [sender startWithVelocity:replacementVelocity];
        }
                 atState:state.unsignedIntegerValue];
    [self assertCallbacksThroughState:state.unsignedIntegerValue];
    XCTAssertTrue(didRestart);
    XCTAssertFalse(trigger.isFinished);
    XCTAssertEqual(trigger.state, LynxGestureFlingTriggerStateStart);
    XCTAssertTrue(CGPointEqualToPoint(trigger.velocity, replacementVelocity));
    XCTAssertTrue(CGPointEqualToPoint(trigger.distance, CGPointZero));
    XCTAssertTrue(CGPointEqualToPoint(trigger.lastDistance, CGPointZero));
  }
}

- (void)testBelowThresholdRestartInUpdateLeavesFlingUntouched {
  LynxGestureFlingTriggerWithTestClock *trigger = [self makeTriggerWithTestClock];
  CGPoint velocity = CGPointMake(200, 0);
  NSTimeInterval elapsed = 0.25;
  XCTAssertTrue([trigger startWithVelocity:velocity]);
  [trigger tickAtTime:trigger.mediaTime];

  _flingStates = [NSMutableArray array];
  __block BOOL didRestart = YES;
  _flingCallback = ^(LynxGestureFlingTrigger *sender) {
    didRestart = [sender startWithVelocity:CGPointMake(49, -49)];
  };
  [trigger tickAtTime:trigger.mediaTime + elapsed];
  _flingCallback = nil;

  XCTAssertEqualObjects(_flingStates, (@[ @(LynxGestureFlingTriggerStateUpdate) ]));
  XCTAssertFalse(didRestart);
  XCTAssertFalse(trigger.isFinished);
  XCTAssertEqual(trigger.state, LynxGestureFlingTriggerStateUpdate);
  XCTAssertTrue(CGPointEqualToPoint(trigger.velocity, velocity));
  XCTAssertEqualWithAccuracy(trigger.distance.x, FlingDistance(velocity.x, elapsed),
                             kDistanceTolerance);
  XCTAssertTrue(CGPointEqualToPoint(trigger.distance, trigger.lastDistance));
}

- (LynxGestureFlingTriggerWithTestClock *)makeTriggerWithTestClock {
  LynxGestureFlingTriggerWithTestClock *trigger =
      [[LynxGestureFlingTriggerWithTestClock alloc] initWithTarget:self
                                                            action:@selector(handleFling:)];
  trigger.mediaTime = 100.0;
  return trigger;
}

- (LynxGestureFlingTrigger *)tickWithCallback:(FlingCallback)callback
                                      atState:(LynxGestureFlingTriggerState)callbackState {
  LynxGestureFlingTriggerWithTestClock *trigger = [self makeTriggerWithTestClock];
  _flingStates = [NSMutableArray array];
  _flingCallback = ^(LynxGestureFlingTrigger *sender) {
    if (sender.state == callbackState) {
      callback(sender);
    }
  };
  CGPoint velocity = CGPointMake(200, 0);
  XCTAssertTrue([trigger startWithVelocity:velocity]);
  // Drive a tick that could emit every remaining callback if it is allowed to continue.
  [trigger tickAtTime:trigger.mediaTime + FlingDuration(velocity.x) + 1.0];
  _flingCallback = nil;
  return trigger;
}

- (void)assertCallbacksThroughState:(LynxGestureFlingTriggerState)state {
  NSArray<NSNumber *> *states = @[
    @(LynxGestureFlingTriggerStateStart), @(LynxGestureFlingTriggerStateUpdate),
    @(LynxGestureFlingTriggerStateEnd)
  ];
  NSUInteger count = [states indexOfObject:@(state)] + 1;
  XCTAssertEqualObjects(_flingStates, [states subarrayWithRange:NSMakeRange(0, count)]);
}

- (void)handleFling:(LynxGestureFlingTrigger *)sender {
  [_flingStates addObject:@(sender.state)];
  if (_flingCallback) {
    _flingCallback(sender);
  }
}

@end

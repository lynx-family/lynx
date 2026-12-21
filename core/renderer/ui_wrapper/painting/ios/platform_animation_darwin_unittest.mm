// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxAnimationDelegate.h>
#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxConverter+Transform.h>
#import <Lynx/LynxEventEmitter.h>
#import <Lynx/LynxPlatformAnimation.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxTransitionAnimationManager.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUI+Private.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <Lynx/LynxUIContext.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>

#include "core/renderer/ui_wrapper/painting/ios/platform_animation_darwin.h"

namespace {
using namespace lynx;
using EventState = gfx::AnimationPlaybackState::EventState;
NSString* const kAnimationName = @"TestAnimation";

gfx::PlatformAnimationCommand OpacityCommand(uint32_t generation = 1, long duration = 10000,
                                             int iterations = 1, float from = 0.2f,
                                             float to = 0.8f) {
  gfx::PlatformAnimationCommand command;
  command.animation_id = 1;
  command.generation = generation;
  command.name = kAnimationName.UTF8String;
  command.type = generation == 1 ? gfx::PlatformAnimationCommandType::kHandoff
                                 : gfx::PlatformAnimationCommandType::kUpdate;
  command.animation_data.duration = duration;
  command.animation_data.iteration_count = iterations;
  command.animation_data.fill_mode = gfx::AnimationFillModeType::kForwards;
  gfx::PlatformAnimationProperty property;
  property.property = gfx::AnimationPropertyType::kOpacity;
  for (int i = 0; i < 2; ++i) {
    auto keyframe = gfx::FloatKeyframe::Create(lynx::fml::TimeDelta::FromSeconds(i));
    keyframe->SetValue(i == 0 ? from : to);
    property.keyframes.push_back(std::move(keyframe));
  }
  command.properties.push_back(std::move(property));
  return command;
}

gfx::PlatformAnimationCommand TransformCommand(const gfx::TransformOperations& from,
                                               const gfx::TransformOperations& to) {
  auto command = OpacityCommand();
  auto& property = command.properties.front();
  property.property = gfx::AnimationPropertyType::kTransform;
  property.keyframes.clear();
  for (int i = 0; i < 2; ++i) {
    auto keyframe = gfx::TransformKeyframe::Create(lynx::fml::TimeDelta::FromSeconds(i));
    keyframe->SetResolvedValue(i == 0 ? from : to);
    property.keyframes.push_back(std::move(keyframe));
  }
  return command;
}

auto RotationFrame(int ms, float degrees, std::unique_ptr<gfx::TimingFunction> timing = nullptr) {
  auto frame =
      gfx::TransformKeyframe::Create(lynx::fml::TimeDelta::FromMilliseconds(ms), std::move(timing));
  gfx::TransformOperations ops;
  ops.AppendRotate(gfx::TransformOperation::kRotateX, degrees);
  frame->SetResolvedValue(std::move(ops));
  return frame;
}

CGPoint ControlPoint(CAMediaTimingFunction* timing, NSUInteger index) {
  float values[2] = {};
  [timing getControlPointAtIndex:index values:values];
  return CGPointMake(values[0], values[1]);
}

void Apply(LynxUI* ui, gfx::PlatformAnimationCommand command) {
  auto commands = lynx::fml::MakeRefCounted<gfx::PlatformAnimationCommandBatch>();
  commands->push_back(std::move(command));
  tasm::ApplyPlatformAnimationCommands(ui, commands);
}

void ApplyTransformTransition(LynxUI* ui, const gfx::TransformOperations& from,
                              const gfx::TransformOperations& to, uint32_t generation = 1) {
  auto command = TransformCommand(from, to);
  command.kind = gfx::AnimationKind::kTransition;
  command.type = generation == 1 ? gfx::PlatformAnimationCommandType::kHandoff
                                 : gfx::PlatformAnimationCommandType::kUpdate;
  command.generation = generation;
  Apply(ui, std::move(command));
}

using Snapshot = gfx::PlatformTransitionSnapshot;
lynx::fml::RefPtr<Snapshot> DetachTransition(
    LynxUI* ui, uint32_t generation, Snapshot::Capture capture = Snapshot::Capture::kPresentation) {
  auto snapshot = lynx::fml::MakeRefCounted<Snapshot>(capture);
  gfx::PlatformAnimationCommand command;
  command.kind = gfx::AnimationKind::kTransition;
  command.type = gfx::PlatformAnimationCommandType::kDetach;
  command.animation_id = 1;
  command.generation = generation;
  command.transition_snapshot = snapshot;
  Apply(ui, std::move(command));
  return snapshot;
}

id HasElapsedTime(NSTimeInterval elapsedTime) {
  return [OCMArg checkWithBlock:^BOOL(NSDictionary* params) {
    return [params[@"elapsedTime"] isEqual:@(elapsedTime)];
  }];
}
}  // namespace

// Keep CAAnimation copies, but deliver callbacks explicitly so Core Animation
// cannot finish animations while the test drains the main queue.
@interface ManuallyDrivenAnimationLayer : CALayer
@property(nonatomic, strong) NSMutableDictionary<NSString*, CAAnimation*>* storedAnimations;
@property(nonatomic, strong) ManuallyDrivenAnimationLayer* displayedLayer;
@end
@implementation ManuallyDrivenAnimationLayer
- (instancetype)presentationLayer {
  return _displayedLayer;
}
- (void)addAnimation:(CAAnimation*)animation forKey:(NSString*)key {
  if (_storedAnimations == nil) {
    _storedAnimations = [NSMutableDictionary new];
  }
  _storedAnimations[key] = [animation copy];
}
- (CAAnimation*)animationForKey:(NSString*)key {
  return [_storedAnimations[key] copy];
}
- (NSArray<NSString*>*)animationKeys {
  return _storedAnimations.allKeys;
}
- (void)removeAnimationForKey:(NSString*)key {
  [_storedAnimations removeObjectForKey:key];
}
- (void)removeAllAnimations {
  [_storedAnimations removeAllObjects];
}
@end

@interface ManuallyDrivenAnimationView : UIView
@end
@implementation ManuallyDrivenAnimationView
+ (Class)layerClass {
  return [ManuallyDrivenAnimationLayer class];
}
@end

@interface PlatformAnimationDarwinTest : XCTestCase
@property(nonatomic, strong) LynxUI* ui;
@property(nonatomic, strong) id events;
@end

@implementation PlatformAnimationDarwinTest
- (void)setUp {
  [super setUp];
  self.ui = [[LynxUI alloc]
      initWithView:[[ManuallyDrivenAnimationView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)]];
  self.ui.updatedFrame = self.ui.view.bounds;
  self.ui.view.layer.opacity = 0.4;
  self.events = OCMClassMock([LynxAnimationDelegate class]);
}

- (void)tearDown {
  [self.ui.animationManager endAllAnimation];
  [self.events stopMocking];
  self.ui = nil;
  self.events = nil;
  [super tearDown];
}

- (CAKeyframeAnimation*)animationForKeyPath:(NSString*)keyPath {
  return (CAKeyframeAnimation*)[self.ui.view.layer
      animationForKey:[keyPath stringByAppendingString:kAnimationName]];
}

- (void)drainMainQueue {
  XCTestExpectation* expectation = [self expectationWithDescription:@"animation completion"];
  dispatch_async(dispatch_get_main_queue(), ^{
    [expectation fulfill];
  });
  [self waitForExpectations:@[ expectation ] timeout:1];
}

- (void)testKeyframeTimingFollowsTrackAndDirection {
  using Direction = gfx::AnimationDirectionType;
  using Ease = gfx::CubicBezierTimingFunction::EaseType;
  for (auto direction : {Direction::kNormal, Direction::kReverse, Direction::kAlternate,
                         Direction::kAlternateReverse}) {
    const bool reverse =
        direction == Direction::kReverse || direction == Direction::kAlternateReverse;
    auto command = OpacityCommand(1, 10000, 2);
    command.animation_data.direction = direction;
    auto opacity = gfx::FloatKeyframe::Create(
        lynx::fml::TimeDelta::Zero(), gfx::CubicBezierTimingFunction::CreatePreset(Ease::EASE_IN));
    opacity->SetValue(0.2f);
    command.properties.front().keyframes.front() = std::move(opacity);

    auto& rotation = command.properties.emplace_back();
    rotation.property = gfx::AnimationPropertyType::kTransform;
    rotation.keyframes.push_back(
        RotationFrame(0, 0, gfx::CubicBezierTimingFunction::Create(0.2, 0.1, 0.4, 0.8)));
    rotation.keyframes.push_back(RotationFrame(250, 30));
    rotation.keyframes.push_back(RotationFrame(1000, 90));
    Apply(self.ui, std::move(command));

    CAKeyframeAnimation* alpha = [self animationForKeyPath:@"opacity"];
    XCTAssertEqual(alpha.timingFunctions.count, 0u);
    XCTAssertEqualWithAccuracy(ControlPoint(alpha.timingFunction, 2).x, reverse ? 0.58 : 1.0, 1e-6);
    for (NSString* key in @[ @"transform", @"transform.rotation.x" ]) {
      CAKeyframeAnimation* track = [self animationForKeyPath:key];
      XCTAssertEqual(track.autoreverses, direction == Direction::kAlternate ||
                                             direction == Direction::kAlternateReverse);
      XCTAssertEqualObjects(track.keyTimes, (@[ @0, @(reverse ? 0.75 : 0.25), @1 ]));
      XCTAssertEqual(track.timingFunctions.count, 2u);
      CAMediaTimingFunction* curvedSegment =
          reverse ? track.timingFunctions.lastObject : track.timingFunctions.firstObject;
      const CGPoint control = ControlPoint(curvedSegment, 1);
      XCTAssertEqualWithAccuracy(control.x, reverse ? 0.6 : 0.2, 1e-6);
      XCTAssertEqualWithAccuracy(control.y, reverse ? 0.2 : 0.1, 1e-6);
    }
    [self.ui.animationManager endAllAnimation];
  }
}

- (void)testSingleIntervalEasesTheEntireSubdividedRotationTrack {
  auto command = OpacityCommand();
  auto& rotation = command.properties.emplace_back();
  rotation.property = gfx::AnimationPropertyType::kTransform;
  rotation.keyframes.push_back(
      RotationFrame(0, 0, gfx::CubicBezierTimingFunction::Create(0.42, 0, 1, 1)));
  rotation.keyframes.push_back(RotationFrame(1000, 360));
  Apply(self.ui, std::move(command));
  CAKeyframeAnimation* track = [self animationForKeyPath:@"transform.rotation.x"];
  XCTAssertGreaterThan(track.keyTimes.count, 2u);
  XCTAssertEqual(track.timingFunctions.count, 0u);
  XCTAssertEqualWithAccuracy(ControlPoint(track.timingFunction, 1).x, 0.42, 1e-6);
}

- (void)testPausedHandoffUsesLogicalTimeAndDetachPreservesStyle {
  auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
      lynx::fml::TimeDelta::FromSeconds(3), true, EventState::kStarted);
  auto command = OpacityCommand(1, 10000, -1);
  command.playback = playback;
  command.executor = playback->ChangeExecutor();
  command.animation_data.delay = 1000;
  command.animation_data.play_state = gfx::AnimationPlayStateType::kPaused;
  command.animation_data.direction = gfx::AnimationDirectionType::kReverse;
  auto& timing = command.animation_data.timing_func;
  timing.timing_func = gfx::TimingFunctionType::kCubicBezier;
  timing.x1 = 0.42f;
  timing.x2 = timing.y2 = 1.0f;
  auto resume = OpacityCommand(2);
  resume.animation_data = command.animation_data;
  resume.animation_data.play_state = gfx::AnimationPlayStateType::kRunning;
  resume.properties.clear();
  resume.reuse_keyframes = true;
  resume.playback = playback;
  resume.executor = command.executor;
  OCMReject([self.events sendAnimationEvent:self.ui
                                  eventName:[OCMArg any]
                                eventParams:[OCMArg any]]);
  Apply(self.ui, std::move(command));
  CAKeyframeAnimation* native = [self animationForKeyPath:@"opacity"];
  XCTAssertNotNil(native);
  XCTAssertEqual(native.repeatCount, 1e9f);
  XCTAssertEqual(native.speed, 0);
  XCTAssertEqualWithAccuracy(native.timeOffset, 2, 0.001);
  XCTAssertEqualWithAccuracy([native.values.firstObject doubleValue], 0.8, 0.001);
  float controlPoint[2];
  [native.timingFunction getControlPointAtIndex:1 values:controlPoint];
  XCTAssertEqualWithAccuracy(controlPoint[0], 0, 0.001);
  XCTAssertEqualWithAccuracy(controlPoint[1], 0, 0.001);
  [native.timingFunction getControlPointAtIndex:2 values:controlPoint];
  XCTAssertEqualWithAccuracy(controlPoint[0], 0.58, 0.001);
  XCTAssertEqualWithAccuracy(controlPoint[1], 1, 0.001);
  [native.delegate animationDidStop:native finished:NO];
  XCTAssertNotNil([self animationForKeyPath:@"opacity"]);

  playback->SetPaused(false);
  Apply(self.ui, std::move(resume));
  CAKeyframeAnimation* resumed = [self animationForKeyPath:@"opacity"];
  XCTAssertEqual(resumed.speed, 1);
  XCTAssertEqual(resumed.timingFunction, native.timingFunction);
  playback->ChangeExecutor();
  // A stale callback can arrive before the detach command reaches the UI.
  [resumed.delegate animationDidStop:resumed finished:YES];
  XCTAssertNotNil([self animationForKeyPath:@"opacity"]);
  self.ui.view.layer.opacity = 0.65;
  auto detach = OpacityCommand(3);
  detach.type = gfx::PlatformAnimationCommandType::kDetach;
  Apply(self.ui, std::move(detach));
  XCTAssertNil([self animationForKeyPath:@"opacity"]);
  XCTAssertEqualWithAccuracy(self.ui.view.layer.opacity, 0.65, 0.001);
  XCTAssertTrue(playback->event_state() == EventState::kStarted);
}

- (void)testCompletedHandoffRestoresFillEvenWhenPaused {
  OCMReject([self.events sendAnimationEvent:self.ui
                                  eventName:[OCMArg any]
                                eventParams:[OCMArg any]]);
  for (long duration : {10000L, 0L}) {
    auto command = OpacityCommand(1, duration);
    command.animation_id = duration + 1;
    command.playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        lynx::fml::TimeDelta::FromSeconds(12), true, EventState::kFinished);
    command.executor = command.playback->ChangeExecutor();
    command.animation_data.play_state = gfx::AnimationPlayStateType::kPaused;
    command.animation_data.direction = gfx::AnimationDirectionType::kReverse;
    Apply(self.ui, std::move(command));
    XCTAssertEqualWithAccuracy(self.ui.view.layer.opacity, 0.2, 0.001);
    XCTAssertEqual(self.ui.view.layer.animationKeys.count, 0u);
    XCTAssertFalse([self.ui.animationManager hasAnimationRunning]);
  }
}

- (void)testStaleCompletionIsIgnoredAndRemovalClaimsCancel {
  auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
      lynx::fml::TimeDelta::FromSeconds(3), true, EventState::kStarted);
  const auto executor = playback->ChangeExecutor();
  auto command = OpacityCommand();
  command.playback = playback;
  command.executor = executor;
  Apply(self.ui, std::move(command));
  CAAnimation* previous = [self animationForKeyPath:@"opacity"];
  auto update = OpacityCommand(2, 20000);
  update.reuse_keyframes = true;
  update.properties.clear();
  update.playback = playback;
  update.executor = executor;
  update.animation_data.delay = 1000;
  Apply(self.ui, std::move(update));
  [previous.delegate animationDidStop:previous finished:YES];
  XCTAssertTrue([self.ui.animationManager hasAnimationRunning]);
  XCTAssertEqual([self animationForKeyPath:@"opacity"].duration, 20);

  self.ui.animationManager.autoResumeAnimation = NO;
  OCMExpect([self.events sendAnimationEvent:self.ui
                                  eventName:@"animationcancel"
                                eventParams:HasElapsedTime(2.0)]);
  auto cancel = OpacityCommand(2, 20000);
  cancel.type = gfx::PlatformAnimationCommandType::kCancel;
  cancel.playback = playback;
  cancel.executor = executor;
  Apply(self.ui, std::move(cancel));
  OCMVerifyAll(self.events);
  XCTAssertTrue(playback->event_state() == EventState::kCanceled);
  XCTAssertNil([self animationForKeyPath:@"opacity"]);
}

- (void)testLegacyTransitionForcedStopReportsActiveTime {
  auto* manager = [[LynxTransitionAnimationManager alloc] initWithLynxUI:self.ui];
  CALayer* layer = self.ui.view.layer;
  layer.speed = 0;
  layer.timeOffset = 10;
  // Configure a two-second opacity transition with a 250ms delay.
  [manager assembleTransitions:@[ @[ @(OPACITY), @2000, @0, @0, @0, @0, @0, @0, @250 ] ]];
  [manager performTransitionAnimationsWithOpacity:0.8
                                         callback:^(BOOL finished) {
                                           XCTAssertFalse(finished);
                                         }];
  [manager applyTransitionAnimation];
  CAAnimation* animation = [layer animationForKey:@"transition-opacity"];
  XCTAssertNotNil(animation);
  layer.timeOffset = animation.beginTime + 0.75;
  OCMExpect([self.events sendAnimationEvent:self.ui
                                  eventName:@"transitionend"
                                eventParams:HasElapsedTime(0.75)]);
  [manager removeTransitionAnimation:OPACITY];
  OCMVerifyAll(self.events);
}

- (void)testInstantEffectsApplyFillAndSendEvents {
  using Fill = gfx::AnimationFillModeType;
  const struct {
    long duration;
    int iterations;
    Fill fill;
    float expected;
  } cases[] = {
      {0, 1, Fill::kForwards, 0.8f}, {0, 1, Fill::kNone, 0.4f}, {10000, 0, Fill::kForwards, 0.2f}};
  uint64_t animation_id = 0;
  for (const auto& test : cases) {
    self.ui.view.layer.opacity = 0.4;
    auto command = OpacityCommand(1, test.duration, test.iterations);
    command.animation_id = ++animation_id;
    command.animation_data.fill_mode = test.fill;
    OCMExpect([self.events sendAnimationEvent:self.ui
                                    eventName:@"animationstart"
                                  eventParams:[OCMArg any]]);
    OCMExpect([self.events sendAnimationEvent:self.ui
                                    eventName:@"animationend"
                                  eventParams:[OCMArg any]]);
    Apply(self.ui, std::move(command));
    [self drainMainQueue];
    XCTAssertEqualWithAccuracy(self.ui.view.layer.opacity, test.expected, 0.001);
    XCTAssertFalse([self.ui.animationManager hasAnimationRunning]);
    XCTAssertEqual(self.ui.view.layer.animationKeys.count, 0u);
    OCMVerifyAll(self.events);
  }
}

- (void)testRoutedStartWaitsForDelay {
  for (long duration : {0L, 10000L}) {
    auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        lynx::fml::TimeDelta::Zero(), true, EventState::kNotStarted);
    const auto executor = playback->ChangeExecutor();
    auto apply = [&](uint32_t generation) {
      auto command = OpacityCommand(generation, duration);
      command.animation_data.delay = 5000;
      command.playback = playback;
      command.executor = executor;
      Apply(self.ui, std::move(command));
    };
    apply(1);
    [self drainMainQueue];
    XCTAssertTrue(playback->event_state() == EventState::kNotStarted);
    playback->SetCurrentTime(lynx::fml::TimeDelta::FromSeconds(5));
    apply(2);
    if (duration) {
      CAAnimation* current = [self animationForKeyPath:@"opacity"];
      [current.delegate animationDidStart:current];
    }
    XCTAssertTrue(playback->event_state() ==
                  (duration ? EventState::kStarted : EventState::kFinished));
    [self.ui.animationManager endAllAnimation];
  }
}

- (void)testResizeRebuildsPercentageTransforms {
  gfx::TransformOperations operations;
  operations.AppendTranslate({25.f, gfx::LengthUnit::kPercent}, {0.f, gfx::LengthUnit::kNumber},
                             {0.f, gfx::LengthUnit::kNumber});
  Apply(self.ui, TransformCommand({}, operations));
  CATransform3D transform =
      [[self animationForKeyPath:@"transform"].values.lastObject CATransform3DValue];
  XCTAssertEqualWithAccuracy(transform.m41, 25, 0.001);

  self.ui.updatedFrame = CGRectMake(0, 0, 200, 100);
  auto update = TransformCommand({}, operations);
  update.generation = 2;
  update.type = gfx::PlatformAnimationCommandType::kUpdate;
  update.reuse_keyframes = true;
  update.properties.clear();
  Apply(self.ui, std::move(update));
  transform = [[self animationForKeyPath:@"transform"].values.lastObject CATransform3DValue];
  XCTAssertEqualWithAccuracy(transform.m41, 50, 0.001);

  self.ui.updatedFrame = CGRectMake(0, 0, 300, 100);
  [self.ui.animationManager notifyAnimationUpdated];
  transform = [[self animationForKeyPath:@"transform"].values.lastObject CATransform3DValue];
  XCTAssertEqualWithAccuracy(transform.m41, 75, 0.001);
}

- (void)testUIKitTranslationCommandValidatesAndRunsOnNativeView {
  UIWindow* window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  window.hidden = NO;
  UIView* view = [[UIView alloc] initWithFrame:window.bounds];
  [window addSubview:view];
  view.transform = CGAffineTransformMakeTranslation(12, 4);
  self.ui = [[LynxUI alloc] initWithView:view];
  self.ui.updatedFrame = view.bounds;

  auto start = [&](gfx::PlatformAnimationCommand command, int elapsed_seconds = 0) {
    command.use_uikit = true;
    auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        lynx::fml::TimeDelta::FromSeconds(elapsed_seconds), false, EventState::kNotStarted);
    command.playback = playback;
    command.executor = playback->ChangeExecutor();
    Apply(self.ui, std::move(command));
    return playback;
  };
  gfx::TransformOperations tilt;
  tilt.AppendRotate(gfx::TransformOperation::kRotateX, 45.f);
  XCTAssertTrue(start(OpacityCommand(1, 10000, 1, -0.1f))->event_state() == EventState::kCanceled);
  XCTAssertTrue(start(TransformCommand({}, tilt))->event_state() == EventState::kCanceled);
  gfx::TransformOperations scale;
  scale.AppendScale(2.f, 1.f);
  gfx::TransformOperations rotation;
  rotation.AppendRotate(gfx::TransformOperation::kRotateZ, 45.f);
  XCTAssertTrue(start(TransformCommand(scale, rotation))->event_state() == EventState::kCanceled);
  auto perFrameTiming = OpacityCommand();
  auto easedFrame = gfx::FloatKeyframe::Create(
      lynx::fml::TimeDelta::Zero(), gfx::CubicBezierTimingFunction::Create(0.42, 0, 1, 1));
  easedFrame->SetValue(0.2f);
  perFrameTiming.properties.front().keyframes.front() = std::move(easedFrame);
  XCTAssertTrue(start(std::move(perFrameTiming))->event_state() == EventState::kCanceled);
  XCTAssertFalse([self.ui.animationManager hasAnimationRunning]);

  gfx::TransformOperations end;
  end.AppendTranslate({120.f, gfx::LengthUnit::kNumber}, {50.f, gfx::LengthUnit::kNumber}, {});
  auto rejectedPlayback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
      lynx::fml::TimeDelta::FromSeconds(1), true, EventState::kStarted);
  const auto executor = rejectedPlayback->ChangeExecutor();
  OCMExpect([self.events sendAnimationEvent:self.ui
                                  eventName:@"animationcancel"
                                eventParams:HasElapsedTime(1)]);
  auto overshoot = TransformCommand({}, end);
  overshoot.use_uikit = true;
  overshoot.playback = rejectedPlayback;
  overshoot.executor = executor;
  overshoot.animation_data.timing_func = {0.25f, -0.5f, 0.75f, 1,
                                          gfx::TimingFunctionType::kCubicBezier};
  Apply(self.ui, std::move(overshoot));
  XCTAssertTrue(rejectedPlayback->event_state() == EventState::kCanceled);
  auto replay = TransformCommand({}, end);
  replay.use_uikit = true;
  replay.playback = rejectedPlayback;
  replay.executor = executor;
  Apply(self.ui, std::move(replay));
  OCMVerify(times(1), [self.events sendAnimationEvent:self.ui
                                            eventName:@"animationcancel"
                                          eventParams:HasElapsedTime(1)]);
  XCTAssertFalse([self.ui.animationManager hasAnimationRunning]);

  auto playback = start(TransformCommand({}, end));
  [self drainMainQueue];

  XCTAssertTrue(playback->event_state() == EventState::kStarted);
  XCTAssertTrue([self.ui.animationManager hasAnimationRunning]);
  XCTAssertEqualWithAccuracy(view.transform.tx, 120, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.ty, 50, 0.001);
  XCTAssertNil([self animationForKeyPath:@"transform"]);

  auto cancel = TransformCommand({}, end);
  cancel.type = gfx::PlatformAnimationCommandType::kCancel;
  Apply(self.ui, std::move(cancel));
  XCTAssertTrue(playback->event_state() == EventState::kCanceled);
  XCTAssertFalse([self.ui.animationManager hasAnimationRunning]);
  XCTAssertEqualWithAccuracy(view.transform.tx, 12, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.ty, 4, 0.001);

  auto scaled = end;
  scaled.AppendScale(2.f, 1.f);
  auto forwards = TransformCommand({}, scaled);
  forwards.animation_id = 2;
  auto filledPlayback = start(std::move(forwards), 11);
  XCTAssertTrue(filledPlayback->event_state() == EventState::kFinished);
  XCTAssertEqualWithAccuracy(view.transform.a, 2, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.d, 1, 0.001);
  auto remove = [&](uint64_t id) {
    auto command = OpacityCommand(3);
    command.animation_id = id;
    command.type = gfx::PlatformAnimationCommandType::kCancel;
    Apply(self.ui, std::move(command));
  };
  auto overlap = TransformCommand({}, end);
  overlap.animation_id = 3;
  overlap.animation_data.fill_mode = gfx::AnimationFillModeType::kNone;
  XCTAssertTrue(start(std::move(overlap), 11)->event_state() == EventState::kFinished);
  XCTAssertEqualWithAccuracy(view.transform.a, 2, 0.001);
  remove(2);
  XCTAssertEqualWithAccuracy(view.transform.tx, 12, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.ty, 4, 0.001);

  auto move = TransformCommand({}, end);
  move.animation_id = 5;
  auto moving = start(std::move(move));
  auto fade = OpacityCommand();
  fade.animation_id = 6;
  auto fading = start(std::move(fade));
  [self drainMainQueue];
  XCTAssertEqualWithAccuracy(view.alpha, 0.8, 0.001);
  remove(6);
  XCTAssertTrue(fading->event_state() == EventState::kCanceled);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);
  XCTAssertTrue(moving->event_state() == EventState::kStarted);
  XCTAssertEqualWithAccuracy(view.transform.tx, 120, 0.001);
  remove(5);
  XCTAssertEqualWithAccuracy(view.transform.tx, 12, 0.001);

  auto earlier = OpacityCommand();
  earlier.animation_id = 7;
  auto first = start(std::move(earlier));
  auto later = OpacityCommand(1, 10000, 1, 0.9f, 0.1f);
  later.animation_id = 8;
  auto second = start(std::move(later));
  [self drainMainQueue];
  XCTAssertTrue(first->event_state() == EventState::kStarted);
  XCTAssertTrue(second->event_state() == EventState::kStarted);
  first->SetPaused(true);
  first->SetCurrentTime(lynx::fml::TimeDelta::FromSeconds(6));
  auto pause = OpacityCommand(2);
  pause.animation_id = 7;
  pause.use_uikit = true;
  pause.animation_data.play_state = gfx::AnimationPlayStateType::kPaused;
  pause.reuse_keyframes = true;
  pause.properties.clear();
  pause.playback = first;
  pause.executor = first->ChangeExecutor();
  Apply(self.ui, std::move(pause));
  XCTAssertEqualWithAccuracy(view.alpha, 0.1, 0.001);
  remove(8);
  XCTAssertEqualWithAccuracy(view.alpha, 0.56, 0.001);
  remove(7);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);

  auto filled = OpacityCommand(1, 10000, 1, 0.2f, 0.4f);
  filled.animation_id = 9;
  start(std::move(filled), 11);
  auto newer = OpacityCommand();
  newer.animation_id = 12;
  start(std::move(newer), 11);
  XCTAssertEqualWithAccuracy(view.alpha, 0.8, 0.001);
  remove(12);
  XCTAssertEqualWithAccuracy(view.alpha, 0.4, 0.001);

  auto covering = OpacityCommand();
  covering.animation_id = 10;
  start(std::move(covering));
  [self drainMainQueue];
  [self.ui.animationManager resetAnimation];
  remove(10);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);
  [self.ui.animationManager restartAnimation];
  XCTAssertEqualWithAccuracy(view.alpha, 0.4, 0.001);
  remove(9);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);

  auto combined = TransformCommand({}, end);
  combined.animation_id = 11;
  combined.animation_data.fill_mode = gfx::AnimationFillModeType::kNone;
  combined.properties.push_back(std::move(OpacityCommand().properties.front()));
  start(std::move(combined));
  [self drainMainQueue];
  XCTAssertEqualWithAccuracy(view.alpha, 0.8, 0.001);
  view.transform = CGAffineTransformMakeTranslation(60, 0);
  remove(11);
  XCTAssertEqualWithAccuracy(view.transform.tx, 60, 0.001);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);
  view.transform = CGAffineTransformMakeTranslation(12, 4);

  auto pending = TransformCommand({}, end);
  pending.animation_id = 4;
  auto pendingPlayback = start(std::move(pending));
  ApplyTransformTransition(self.ui, {}, end);
  [self drainMainQueue];
  XCTAssertTrue(pendingPlayback->event_state() == EventState::kCanceled);
  XCTAssertNotNil([view.layer animationForKey:[LynxConverter toLynxPropName:TRANSITION_TRANSFORM]]);
  XCTAssertEqualWithAccuracy(view.transform.tx, 12, 0.001);
  window.hidden = YES;
}

- (void)testUIKitRetargetUsesPresentationOnce {
  UIWindow* window = [[UIWindow alloc] initWithFrame:self.ui.view.bounds];
  window.hidden = NO;
  [window addSubview:self.ui.view];
  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  layer.transform = CATransform3DMakeTranslation(12, 0, 0);
  auto start = [&](uint32_t generation, float x, bool paused = true, int delay = 0,
                   lynx::fml::RefPtr<gfx::AnimationPlaybackState> playback = nullptr) {
    gfx::TransformOperations target;
    target.AppendTranslate({x, gfx::LengthUnit::kNumber}, {}, {});
    auto command = TransformCommand(target, target);
    if (generation > 1) {
      auto middle = gfx::TransformKeyframe::Create(lynx::fml::TimeDelta::FromMilliseconds(500));
      middle->SetResolvedValue(gfx::TransformOperations{});
      auto& frames = command.properties.front().keyframes;
      frames.insert(frames.begin() + 1, std::move(middle));
      command.type = gfx::PlatformAnimationCommandType::kUpdate;
    }
    command.use_uikit = true;
    command.begin_from_current_state = !playback;
    command.generation = generation;
    command.animation_data.delay = delay;
    command.animation_data.timing_func.timing_func = gfx::TimingFunctionType::kLinear;
    command.animation_data.play_state =
        paused ? gfx::AnimationPlayStateType::kPaused : gfx::AnimationPlayStateType::kRunning;
    if (!playback) {
      playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
          lynx::fml::TimeDelta::FromSeconds(1), true, EventState::kNotStarted);
    }
    command.playback = playback;
    command.executor = playback->ChangeExecutor();
    Apply(self.ui, std::move(command));
    return playback;
  };
  XCTAssertTrue(start(1, 50, false, 50)->event_state() == EventState::kCanceled);
  XCTAssertTrue(start(2, 100, false)->event_state() == EventState::kStarted);
  XCTAssertEqualWithAccuracy(layer.transform.m41, 0, 0.001);
  start(3, 150);
  XCTAssertEqualWithAccuracy(layer.transform.m41, 12, 0.001);
  layer.displayedLayer = [ManuallyDrivenAnimationLayer layer];
  layer.displayedLayer.transform = CATransform3DMakeTranslation(40, 0, 0);
  XCTAssertTrue(start(4, 160, false, 50)->event_state() == EventState::kCanceled);
  XCTAssertTrue(start(5, 180, false)->event_state() == EventState::kStarted);
  XCTAssertEqualWithAccuracy(layer.transform.m41, 0, 0.001);
  auto playback = start(6, 200);
  XCTAssertEqualWithAccuracy(layer.transform.m41, 40, 0.001);
  XCTAssertEqual(playback->CurrentTime().ToMilliseconds(), 0);
  layer.displayedLayer.transform = CATransform3DMakeTranslation(90, 0, 0);
  playback->SetCurrentTime(lynx::fml::TimeDelta::FromMilliseconds(2500));
  start(7, 200, true, 0, playback);
  XCTAssertEqualWithAccuracy(layer.transform.m41, 20, 0.001);
  auto resume = OpacityCommand(8);
  resume.use_uikit = true;
  resume.properties.clear();
  resume.reuse_keyframes = true;
  resume.playback = playback;
  resume.executor = playback->ChangeExecutor();
  playback->SetPaused(false);
  Apply(self.ui, std::move(resume));
  [self drainMainQueue];
  XCTAssertEqualWithAccuracy(layer.transform.m41, 0, 0.001);
  auto cancel = TransformCommand({}, {});
  cancel.type = gfx::PlatformAnimationCommandType::kCancel;
  cancel.generation = 9;
  Apply(self.ui, std::move(cancel));
  XCTAssertEqualWithAccuracy(layer.transform.m41, 12, 0.001);
  window.hidden = YES;
}

- (void)testUIKitSamplesMatchingKeyframeIntervals {
  UIWindow* window = [[UIWindow alloc] initWithFrame:self.ui.view.bounds];
  window.hidden = NO;
  [window addSubview:self.ui.view];
  auto apply = [&](int middleTime) {
    auto command = TransformCommand({}, {});
    auto& transforms = command.properties.front().keyframes;
    auto middle = gfx::TransformKeyframe::Create(lynx::fml::TimeDelta::FromMilliseconds(250));
    gfx::TransformOperations ops;
    ops.AppendRotate(gfx::TransformOperation::kRotateZ, 360);
    middle->SetResolvedValue(std::move(ops));
    transforms.insert(transforms.begin() + 1, std::move(middle));
    auto fade = OpacityCommand();
    auto& opacities = fade.properties.front().keyframes;
    auto peak = gfx::FloatKeyframe::Create(lynx::fml::TimeDelta::FromMilliseconds(middleTime));
    peak->SetValue(0);
    opacities.insert(opacities.begin() + 1, std::move(peak));
    command.properties.push_back(std::move(fade.properties.front()));
    command.use_uikit = true;
    command.animation_data.play_state = gfx::AnimationPlayStateType::kPaused;
    command.animation_data.timing_func = {1.f / 3, 0, 2.f / 3, 0,
                                          gfx::TimingFunctionType::kCubicBezier};
    auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        lynx::fml::TimeDelta::FromMilliseconds(6250), true, EventState::kNotStarted);
    command.playback = playback;
    command.executor = playback->ChangeExecutor();
    Apply(self.ui, std::move(command));
    return playback;
  };
  XCTAssertTrue(apply(500)->event_state() == EventState::kCanceled);
  apply(250);
  // Halfway through the second interval, cubic easing has advanced by 1/8.
  XCTAssertEqualWithAccuracy(self.ui.view.alpha, 0.1, 0.001);
  XCTAssertEqualWithAccuracy(self.ui.view.transform.b, -sqrt(0.5), 0.001);
  window.hidden = YES;
}

- (void)testUIKitTransformAndOpacityResumeFromTheLogicalClock {
  UIWindow* window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  window.hidden = NO;
  UIView* view = [[UIView alloc] initWithFrame:window.bounds];
  [window addSubview:view];
  view.transform = CGAffineTransformMakeScale(0.75, 0.75);
  self.ui = [[LynxUI alloc] initWithView:view];
  self.ui.updatedFrame = view.bounds;

  gfx::TransformOperations end;
  end.AppendTranslate({80.f, gfx::LengthUnit::kNumber}, {}, {});
  end.AppendRotate(gfx::TransformOperation::kRotateZ, -360.f);
  end.AppendScale(3.f, 3.f);
  auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
      lynx::fml::TimeDelta::FromMilliseconds(2500), true, EventState::kNotStarted);
  const auto executor = playback->ChangeExecutor();
  auto apply = [&](uint32_t generation, bool paused) {
    auto command = TransformCommand({}, end);
    auto fade = OpacityCommand();
    command.properties.push_back(std::move(fade.properties.front()));
    command.use_uikit = true;
    command.generation = generation;
    command.playback = playback;
    command.executor = executor;
    command.animation_data.play_state =
        paused ? gfx::AnimationPlayStateType::kPaused : gfx::AnimationPlayStateType::kRunning;
    if (generation > 1) {
      command.type = gfx::PlatformAnimationCommandType::kUpdate;
      command.reuse_keyframes = true;
      command.properties.clear();
    }
    Apply(self.ui, std::move(command));
  };
  apply(1, true);
  XCTAssertEqualWithAccuracy(view.alpha, 0.35, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.tx, 20, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.b, -1.5, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.c, 1.5, 0.001);

  playback->SetPaused(false);
  apply(2, false);
  [self drainMainQueue];
  XCTAssertTrue(playback->event_state() == EventState::kStarted);
  XCTAssertLessThan(view.transform.a, 0);
  XCTAssertEqualWithAccuracy(view.alpha, 0.5, 0.01);
  playback->SetPaused(true);
  playback->SetCurrentTime(lynx::fml::TimeDelta::FromSeconds(5));
  apply(3, true);
  XCTAssertEqualWithAccuracy(view.alpha, 0.5, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.a, -2, 0.001);
  XCTAssertEqualWithAccuracy(view.transform.d, -2, 0.001);

  auto cancel = TransformCommand({}, end);
  cancel.type = gfx::PlatformAnimationCommandType::kCancel;
  cancel.generation = 4;
  Apply(self.ui, std::move(cancel));
  XCTAssertTrue(playback->event_state() == EventState::kCanceled);
  XCTAssertEqualWithAccuracy(view.alpha, 1, 0.001);
  XCTAssertTrue(
      CGAffineTransformEqualToTransform(view.transform, CGAffineTransformMakeScale(0.75, 0.75)));
  window.hidden = YES;
}

- (void)testTypedTransformConstructionMatchesLegacyConversion {
  gfx::TransformOperations operations;
  operations.AppendTranslate({25.f, gfx::LengthUnit::kPercent}, {12.f, gfx::LengthUnit::kNumber},
                             {3.f, gfx::LengthUnit::kNumber});
  operations.AppendScale(2.f, 3.f);
  operations.AppendSkew(10.f, 20.f);
  const std::array<float, 16> matrix = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 7, 8, 9, 1};
  operations.AppendMatrix(gfx::TransformOperation::kMatrix3d, matrix);
  NSArray* legacy = @[
    @[
      @(LynxTransformTypeTranslate3d), @0.25, @(LynxPlatformLengthUnitPercentage), @12,
      @(LynxPlatformLengthUnitNumber), @3, @(LynxPlatformLengthUnitNumber)
    ],
    @[ @(LynxTransformTypeScale), @2, @0, @3, @0, @0, @0 ],
    @[ @(LynxTransformTypeSkew), @10, @0, @20, @0, @0, @0 ],
    @[
      @(LynxTransformTypeMatrix3d), @1, @0, @0, @0, @0, @1, @0, @0, @0, @0, @1, @0, @7, @8, @9, @1
    ]
  ];
  CATransform3D expected = [LynxConverter toCATransform3D:[LynxTransformRaw toTransformRaw:legacy]
                                                       ui:self.ui];
  auto from = operations;
  operations.AppendRotate(gfx::TransformOperation::kRotateZ, -360.f);
  auto command = TransformCommand(from, operations);
  auto opacity = OpacityCommand();
  command.properties.push_back(std::move(opacity.properties.front()));
  Apply(self.ui, std::move(command));
  CAKeyframeAnimation* animation = [self animationForKeyPath:@"transform"];
  XCTAssertNotNil(animation);
  XCTAssertTrue(
      CATransform3DEqualToTransform([animation.values.firstObject CATransform3DValue], expected));
  XCTAssertEqualWithAccuracy(
      [[self animationForKeyPath:@"transform.rotation.z"].values.lastObject doubleValue], -2 * M_PI,
      0.001);
  XCTAssertEqualWithAccuracy([[self animationForKeyPath:@"opacity"].values.lastObject doubleValue],
                             0.8, 0.001);
}

- (void)testTransformTransitionRetargetsAndPreservesModelStyle {
  NSString* const key = @"transition-transform";
  auto commandForTarget = [](float from, float to, uint32_t generation) {
    gfx::TransformOperations start, end;
    start.AppendTranslate({from, gfx::LengthUnit::kNumber}, {}, {});
    end.AppendTranslate({to, gfx::LengthUnit::kNumber}, {}, {});
    start.AppendRotate(gfx::TransformOperation::kRotateX, 45);
    end.AppendRotate(gfx::TransformOperation::kRotateX, 45);
    auto command = TransformCommand(start, end);
    command.kind = gfx::AnimationKind::kTransition;
    command.type = generation == 1 ? gfx::PlatformAnimationCommandType::kHandoff
                                   : gfx::PlatformAnimationCommandType::kUpdate;
    command.generation = generation;
    return command;
  };
  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  Apply(self.ui, commandForTarget(20, 100, 1));
  CAAnimationGroup* previous = (CAAnimationGroup*)[layer animationForKey:key];
  CABasicAnimation* rotation = (CABasicAnimation*)previous.animations.lastObject;
  XCTAssertEqualObjects(rotation.keyPath, @"transform.rotation.x");
  XCTAssertEqualObjects(rotation.fromValue, @((float)M_PI_4));
  XCTAssertEqualObjects(rotation.toValue, rotation.fromValue);
  id<CAAnimationDelegate> previousDelegate = previous.delegate;

  LynxTransformRaw* model = [LynxTransformRaw new];
  model.type = LynxTransformTypeMatrix3d;
  model.transformMatrix = CATransform3DMakeTranslation(200, 0, 0);
  self.ui.transformRaw = @[ model ];
  [self.ui setValue:@YES forKey:@"didTransformChanged"];
  [self.ui onNodeReadyForUIOwner];
  XCTAssertNotNil([layer animationForKey:key]);

  Apply(self.ui, commandForTarget(100, 150, 2));
  CAAnimationGroup* pending = (CAAnimationGroup*)[layer animationForKey:key];
  CABasicAnimation* pendingTransform = (CABasicAnimation*)pending.animations.firstObject;
  XCTAssertEqualWithAccuracy([pendingTransform.fromValue CATransform3DValue].m41, 20, 1e-5);

  layer.displayedLayer = [ManuallyDrivenAnimationLayer layer];
  layer.displayedLayer.transform =
      CATransform3DRotate(CATransform3DMakeTranslation(50, 0, 0), M_PI_4, 1, 0, 0);
  Apply(self.ui, commandForTarget(150, 200, 3));
  CAAnimationGroup* current = (CAAnimationGroup*)[layer animationForKey:key];
  CABasicAnimation* transform = (CABasicAnimation*)current.animations.firstObject;
  XCTAssertEqualWithAccuracy([transform.fromValue CATransform3DValue].m41, 50, 1e-5);
  XCTAssertEqualWithAccuracy([transform.toValue CATransform3DValue].m41, 200, 1e-5);
  XCTAssertNotNil(previousDelegate);
  [previousDelegate animationDidStop:previous finished:YES];
  XCTAssertNotNil([layer animationForKey:key]);

  [current.delegate animationDidStop:current finished:YES];
  XCTAssertNil([layer animationForKey:key]);
}

- (void)testTransformTransitionSnapshotsDisplayedTurnsAfterRetarget {
  gfx::TransformOperations to, next;
  to.AppendRotate(gfx::TransformOperation::kRotateZ, 720);
  next.AppendRotate(gfx::TransformOperation::kRotateZ, 540);
  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  layer.speed = 0;
  layer.timeOffset = 10;
  ApplyTransformTransition(self.ui, {}, to);

  NSString* const key = @"transition-transform";
  CAAnimation* old = [layer animationForKey:key];
  layer.timeOffset = old.beginTime + old.duration * (450.0 / 720.0);
  layer.displayedLayer = [ManuallyDrivenAnimationLayer layer];
  layer.displayedLayer.transform = CATransform3DMakeRotation(M_PI_2, 0, 0, 1);
  ApplyTransformTransition(self.ui, to, next, 2);
  CAAnimationGroup* current = (CAAnimationGroup*)[layer animationForKey:key];
  XCTAssertEqual(current.animations.count, 1u);
  // The timeline captures the original start, while the hold uses the displayed frame.
  layer.timeOffset = current.beginTime + current.duration / 4;
  layer.displayedLayer.transform = CATransform3DMakeRotation(110.0 * M_PI / 180, 0, 0, 1);
  auto snapshot = DetachTransition(self.ui, 2, Snapshot::Capture::kTimelineWithHold);
  const Snapshot::Value* captured = nullptr;
  XCTAssertTrue(snapshot->Read(captured) && captured);
  XCTAssertEqualWithAccuracy(captured ? captured->rotation.degrees[2] : 0, 450, 1e-3);
  auto presentation = DetachTransition(self.ui, 2);
  XCTAssertTrue(presentation->Read(captured) && captured);
  XCTAssertEqualWithAccuracy(captured ? captured->rotation.degrees[2] : 0, 470, 1e-3);
  CAAnimation* hold = [layer animationForKey:key];
  XCTAssertNotNil(hold);
  XCTAssertEqual(hold.speed, 0);
}

- (void)testTransformRetargetKeepsRotationInMatrix {
  gfx::TransformOperations initial, target;
  initial.AppendMatrix(gfx::TransformOperation::kMatrix3d,
                       std::array<float, 16>{1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1});
  target.AppendMatrix(gfx::TransformOperation::kMatrix3d,
                      std::array<float, 16>{1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1});
  ApplyTransformTransition(self.ui, {}, initial);

  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  layer.displayedLayer = [ManuallyDrivenAnimationLayer layer];
  layer.displayedLayer.transform = CATransform3DMakeRotation(M_PI_4, 1, 0, 0);
  ApplyTransformTransition(self.ui, initial, target, 2);

  CAAnimationGroup* animation = (CAAnimationGroup*)[layer animationForKey:@"transition-transform"];
  XCTAssertEqual(animation.animations.count, 1u);
  CABasicAnimation* matrix = (CABasicAnimation*)animation.animations.firstObject;
  XCTAssertTrue(CATransform3DEqualToTransform([matrix.fromValue CATransform3DValue],
                                              layer.displayedLayer.transform));

  gfx::TransformOperations rotation;
  rotation.AppendRotate(gfx::TransformOperation::kRotateX, 720);
  ApplyTransformTransition(self.ui, target, rotation, 3);
  animation = (CAAnimationGroup*)[layer animationForKey:@"transition-transform"];
  CABasicAnimation* rotateX = (CABasicAnimation*)animation.animations.lastObject;
  XCTAssertEqualObjects(rotateX.keyPath, @"transform.rotation.x");
  XCTAssertEqualWithAccuracy([rotateX.fromValue doubleValue], M_PI_4, 1e-4);
}

- (void)testTransformResizeKeepsInheritedRotationTracks {
  __attribute__((objc_precise_lifetime)) LynxUIContext* context = [LynxUIContext new];
  context.prefersHighFrameRateForPlatformAnimations = YES;
  self.ui.context = context;
  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  layer.speed = 0;
  layer.timeOffset = 10;
  gfx::TransformOperations from, to, next;
  from.AppendRotate(gfx::TransformOperation::kRotateX, 45);
  to.AppendTranslate({100.f, gfx::LengthUnit::kPercent}, {}, {});
  to.AppendRotate(gfx::TransformOperation::kRotateY, 540);
  to.AppendRotate(gfx::TransformOperation::kRotateY, 180);
  next.AppendRotate(gfx::TransformOperation::kRotateY, 900);
  ApplyTransformTransition(self.ui, {}, from);
  layer.displayedLayer = [ManuallyDrivenAnimationLayer layer];
  layer.displayedLayer.transform = CATransform3DMakeRotation(M_PI_4, 1, 0, 0);
  ApplyTransformTransition(self.ui, from, to, 2);

  NSString* const key = @"transition-transform";
  CAAnimationGroup* before = (CAAnimationGroup*)[layer animationForKey:key];
  self.ui.updatedFrame = CGRectMake(0, 0, 200, 100);
  [self.ui onNodeReadyForUIOwner];
  CAAnimationGroup* resized = (CAAnimationGroup*)[layer animationForKey:key];
  NSArray* tracks = @[ @"transform", @"transform.rotation.x", @"transform.rotation.y" ];
  XCTAssertEqualObjects([resized.animations valueForKey:@"keyPath"], tracks);
  CABasicAnimation* rotateY = (CABasicAnimation*)resized.animations.lastObject;
  XCTAssertEqualWithAccuracy([rotateY.toValue doubleValue], 4 * M_PI, 1e-4);
  XCTAssertEqual(resized.beginTime, before.beginTime);
  CABasicAnimation* matrix = (CABasicAnimation*)resized.animations.firstObject;
  XCTAssertEqualWithAccuracy([matrix.toValue CATransform3DValue].m41, 200, 1e-5);
  if (@available(iOS 15.0, tvOS 15.0, *)) {
    for (CAAnimation* animation in resized.animations) {
      XCTAssertEqual(animation.preferredFrameRateRange.preferred, 120);
    }
  }
  [before.delegate animationDidStop:before finished:NO];
  XCTAssertNotNil([layer animationForKey:key]);

  layer.timeOffset = resized.beginTime + resized.duration / 4;
  layer.displayedLayer.transform = CATransform3DMakeScale(2, 3, 4);
  [layer.displayedLayer setValue:@(M_PI / 6) forKeyPath:@"transform.rotation.x"];
  [layer.displayedLayer setValue:@(M_PI / 8) forKeyPath:@"transform.rotation.y"];
  ApplyTransformTransition(self.ui, to, next, 3);
  CAAnimationGroup* retarget = (CAAnimationGroup*)[layer animationForKey:key];
  XCTAssertEqualObjects([retarget.animations valueForKey:@"keyPath"], tracks);
  matrix = (CABasicAnimation*)retarget.animations.firstObject;
  CALayer* reconstructed = [CALayer layer];
  reconstructed.transform = [matrix.fromValue CATransform3DValue];
  for (CABasicAnimation* track in retarget.animations) {
    if (track != matrix) {
      [reconstructed setValue:track.fromValue forKeyPath:track.keyPath];
    }
  }
  const CATransform3D actual = reconstructed.transform;
  const CATransform3D displayed = layer.displayedLayer.transform;
  XCTAssertEqualWithAccuracy(actual.m13, displayed.m13, 1e-5);
  XCTAssertEqualWithAccuracy(actual.m23, displayed.m23, 1e-5);
  XCTAssertEqualWithAccuracy(actual.m22, displayed.m22, 1e-5);
}

- (void)testTransformHandoffWithoutPresentationKeepsTypedStart {
  gfx::TransformOperations from, to;
  from.AppendTranslate({25.f, gfx::LengthUnit::kPercent}, {}, {});
  to.AppendTranslate({100.f, gfx::LengthUnit::kPercent}, {}, {});
  auto command = TransformCommand(from, to);
  command.kind = gfx::AnimationKind::kTransition;
  Apply(self.ui, std::move(command));

  [self.ui setValue:@[ @200, @(LynxPerspectiveLengthUnitNumber) ] forKey:@"perspective"];
  // Retarget while a timeline handoff holds the start because no frame was presented.
  DetachTransition(self.ui, 1, Snapshot::Capture::kTimelineWithHold);
  auto snapshot = DetachTransition(self.ui, 1);
  const Snapshot::Value* captured = nullptr;
  XCTAssertTrue(snapshot->Read(captured) && captured);
  XCTAssertTrue(captured && captured->transform.ApproximatelyEqual(from, 1e-5f));
}

- (void)testPerspectiveRefreshAfterRoutedTransformDoesNotStartTransition {
  LynxTransformRaw* rotation = [LynxTransformRaw new];
  rotation.type = LynxTransformTypeRotateY;
  rotation.p0 = 30;
  self.ui.transformRaw = @[ rotation ];
  [self.ui setValue:@YES forKey:@"didTransformChanged"];
  [self.ui onNodeReadyForUIOwner];

  CALayer* layer = self.ui.view.layer;
  const CATransform3D original = layer.transform;
  NSString* const key = @"transition-transform";
  [[self.ui transitionManagerCreatingIfNeeded:YES] assembleTransitions:@[
    @[ @(TRANSITION_TRANSFORM), @1000, @(LynxTimingFunctionLinear), @0, @0, @0, @0, @0, @0 ]
  ]];
  void (^setPerspective)(id) = ^(id value) {
    [LynxPropsProcessor updateProp:value withKey:@"perspective" forUI:self.ui];
    [self.ui onNodeReadyForUIOwner];
  };
  setPerspective(@[ @500, @(LynxPerspectiveLengthUnitNumber) ]);
  XCTAssertTrue(CATransform3DEqualToTransform(layer.transform, original));
  XCTAssertNil([layer animationForKey:key]);
  setPerspective(NSNull.null);

  gfx::TransformOperations target;
  target.AppendRotate(gfx::TransformOperation::kRotateY, 30);
  ApplyTransformTransition(self.ui, {}, target);
  CAAnimation* routed = [layer animationForKey:key];
  XCTAssertNotNil(routed);
  [routed.delegate animationDidStop:routed finished:YES];

  setPerspective(@[ @800, @(LynxPerspectiveLengthUnitNumber) ]);
  XCTAssertFalse(CATransform3DEqualToTransform(layer.transform, original));
  XCTAssertNil([layer animationForKey:key]);
  setPerspective(NSNull.null);
  XCTAssertTrue(CATransform3DEqualToTransform(layer.transform, original));
  XCTAssertNil([layer animationForKey:key]);
}

- (void)testOpacityKeyframesKeepTransitionAndItsEvents {
  [self.events stopMocking];
  self.events = nil;
  id emitter = OCMStrictClassMock([LynxEventEmitter class]);
  id context = OCMClassMock([LynxUIContext class]);
  OCMStub([context eventEmitter]).andReturn(emitter);
  self.ui.context = context;
  [self.ui setRawEvents:[NSSet setWithObjects:@"transitionstart(bindEvent)",
                                              @"transitionend(bindEvent)", nil]
      andLepusRawEvents:nil];
  id (^eventMatching)(NSString*, double) = ^id(NSString* name, double elapsedTime) {
    return [OCMArg checkWithBlock:^BOOL(LynxCustomEvent* event) {
      return [event.eventName isEqualToString:name] && [event.params isEqualToDictionary:@{
               @"new_animator" : @YES,
               @"animation_type" : @"transition-animation",
               @"animation_name" : @"opacity",
               @"elapsedTime" : @(elapsedTime)
             }];
    }];
  };

  auto transition = OpacityCommand(1, 2000);
  transition.kind = gfx::AnimationKind::kTransition;
  transition.name = "opacity";
  Apply(self.ui, std::move(transition));
  CALayer* layer = self.ui.view.layer;
  NSString* const key = @"transition-opacity";
  CAAnimation* initial = [layer animationForKey:key];
  XCTAssertNotNil(initial);
  OCMExpect([emitter dispatchCustomEvent:eventMatching(@"transitionstart", 0)]);
  [initial.delegate animationDidStart:initial];
  [initial.delegate animationDidStart:initial];

  uint32_t generation = 0;
  for (int delay : {0, 500}) {
    auto keyframe = OpacityCommand(++generation, 100, 1, 0.8f, 0.8f);
    keyframe.animation_data.delay = delay;
    keyframe.animation_data.fill_mode = gfx::AnimationFillModeType::kNone;
    auto playback = lynx::fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        lynx::fml::TimeDelta::Zero(), false, EventState::kNotStarted);
    keyframe.playback = playback;
    keyframe.executor = playback->ChangeExecutor();
    Apply(self.ui, std::move(keyframe));

    CAKeyframeAnimation* native = [self animationForKeyPath:@"opacity"];
    XCTAssertNotNil(native);
    playback->SetCurrentTime(lynx::fml::TimeDelta::FromMilliseconds(delay));
    [native.delegate animationDidStart:native];
    XCTAssertNotNil([layer animationForKey:key]);
    [native.delegate animationDidStop:native finished:YES];
    XCTAssertNil([self animationForKeyPath:@"opacity"]);

    CAAnimation* remaining = [layer animationForKey:key];
    XCTAssertNotNil(remaining);
    XCTAssertEqual(remaining.beginTime, initial.beginTime);
    XCTAssertEqual(remaining.duration, initial.duration);
  }

  OCMExpect([emitter dispatchCustomEvent:eventMatching(@"transitionend", 2)]);
  [initial.delegate animationDidStop:initial finished:YES];
  [initial.delegate animationDidStop:initial finished:YES];
  OCMVerify(times(1), [emitter dispatchCustomEvent:eventMatching(@"transitionstart", 0)]);
  OCMVerify(times(1), [emitter dispatchCustomEvent:eventMatching(@"transitionend", 2)]);
  [context stopMocking];
}

- (void)testOpacityTransitionReportsCancelToLateListener {
  [self.events stopMocking];
  self.events = nil;
  id emitter = OCMStrictClassMock([LynxEventEmitter class]);
  id context = OCMClassMock([LynxUIContext class]);
  OCMStub([context eventEmitter]).andReturn(emitter);
  self.ui.context = context;

  auto transition = OpacityCommand(1, 2000);
  transition.kind = gfx::AnimationKind::kTransition;
  transition.name = "opacity";
  transition.animation_data.delay = 250;
  CALayer* layer = self.ui.view.layer;
  layer.speed = 0;
  layer.timeOffset = 10;
  Apply(self.ui, std::move(transition));
  NSString* const key = @"transition-opacity";
  CAAnimation* native = [layer animationForKey:key];
  XCTAssertNotNil(native);
  layer.timeOffset = native.beginTime + 0.5;
  [native.delegate animationDidStart:native];

  [self.ui setRawEvents:[NSSet setWithObject:@"transitioncancel(bindEvent)"] andLepusRawEvents:nil];
  id event = [OCMArg checkWithBlock:^BOOL(LynxCustomEvent* value) {
    return [value.eventName isEqualToString:@"transitioncancel"] &&
           [value.params[@"animation_name"] isEqual:@"opacity"] &&
           [value.params[@"elapsedTime"] isEqual:@0.5];
  }];
  OCMExpect([emitter dispatchCustomEvent:event]);
  for (int i = 0; i < 2; ++i) {
    gfx::PlatformAnimationCommand cancel;
    cancel.type = gfx::PlatformAnimationCommandType::kCancel;
    cancel.kind = gfx::AnimationKind::kTransition;
    cancel.animation_id = 1;
    cancel.generation = 1;
    Apply(self.ui, std::move(cancel));
  }
  [native.delegate animationDidStop:native finished:NO];
  OCMVerify(times(1), [emitter dispatchCustomEvent:event]);
  XCTAssertNil([layer animationForKey:key]);
  [context stopMocking];
}

- (void)testTransformTransitionCancelsOnceAfterHoldRelease {
  using Command = gfx::PlatformAnimationCommandType;
  gfx::TransformOperations target;
  target.AppendTranslate({100.f, gfx::LengthUnit::kNumber}, {}, {});
  ApplyTransformTransition(self.ui, {}, target);
  CALayer* layer = self.ui.view.layer;
  NSString* const key = @"transition-transform";
  CAAnimation* running = [layer animationForKey:key];
  XCTAssertNotNil(running);
  OCMStub([self.events sendAnimationEvent:self.ui
                                eventName:@"transitioncancel"
                              eventParams:[OCMArg any]]);
  DetachTransition(self.ui, 1, Snapshot::Capture::kTimelineWithHold);
  XCTAssertNotNil([layer animationForKey:key]);

  const auto stop = [&](Command type) {
    gfx::PlatformAnimationCommand command;
    command.kind = gfx::AnimationKind::kTransition;
    command.type = type;
    command.animation_id = 1;
    command.generation = 1;
    Apply(self.ui, std::move(command));
  };
  stop(Command::kDetach);
  XCTAssertNil([layer animationForKey:key]);
  OCMVerify(never(), [self.events sendAnimationEvent:self.ui
                                           eventName:@"transitioncancel"
                                         eventParams:[OCMArg any]]);
  stop(Command::kCancel);
  stop(Command::kCancel);
  [running.delegate animationDidStop:running finished:NO];
  OCMVerify(times(1), [self.events sendAnimationEvent:self.ui
                                            eventName:@"transitioncancel"
                                          eventParams:[OCMArg any]]);
}

- (void)testNegativeTransitionDelayIsAppliedOnce {
  auto transition = OpacityCommand(1, 1000);
  transition.kind = gfx::AnimationKind::kTransition;
  transition.animation_data.delay = -250;
  CALayer* layer = self.ui.view.layer;
  layer.speed = 0;
  layer.timeOffset = 10;
  Apply(self.ui, std::move(transition));
  CAAnimation* animation = [layer animationForKey:@"transition-opacity"];
  XCTAssertEqualWithAccuracy(animation.beginTime, 9.75, 1e-5);
  [animation.delegate animationDidStart:animation];
  OCMVerify(times(1), [self.events sendAnimationEvent:self.ui
                                            eventName:@"transitionstart"
                                          eventParams:HasElapsedTime(0.25)]);

  // After 250 ms the effect is halfway through, but Core will apply the delay itself.
  layer.timeOffset = 10.25;
  const auto elapsed = lynx::fml::TimeDelta::FromMilliseconds(250);
  const auto earliest = lynx::fml::TimePoint::Now() - elapsed;
  auto snapshot = DetachTransition(self.ui, 1, Snapshot::Capture::kTimeline);
  const auto latest = lynx::fml::TimePoint::Now() - elapsed;
  XCTAssertTrue(snapshot->timeline().started);
  XCTAssertTrue(snapshot->timeline().start_time >= earliest);
  XCTAssertTrue(snapshot->timeline().start_time <= latest);
}

- (void)testOpacityTransitionRetargetsBeforeFirstFrameAndCancels {
  auto command = OpacityCommand();
  command.kind = gfx::AnimationKind::kTransition;
  Apply(self.ui, std::move(command));
  auto* layer = (ManuallyDrivenAnimationLayer*)self.ui.view.layer;
  NSString* const key = @"transition-opacity";
  CAAnimation* previous = [layer animationForKey:key];
  XCTAssertNotNil(previous);
  OCMReject([self.events sendAnimationEvent:self.ui
                                  eventName:@"transitionend"
                                eventParams:[OCMArg any]]);

  auto update = OpacityCommand(2, 10000, 1, 0.8f, 0.4f);
  update.kind = gfx::AnimationKind::kTransition;
  Apply(self.ui, std::move(update));
  CABasicAnimation* animation = (CABasicAnimation*)[layer animationForKey:key];
  XCTAssertEqualWithAccuracy([animation.fromValue doubleValue], 0.2, 1e-5);
  XCTAssertEqualWithAccuracy([animation.toValue doubleValue], 0.4, 1e-5);

  [previous.delegate animationDidStop:previous finished:YES];
  auto snapshot = DetachTransition(self.ui, 2);
  [animation.delegate animationDidStop:animation finished:YES];
  const gfx::PlatformTransitionSnapshot::Value* captured = nullptr;
  XCTAssertTrue(snapshot->Read(captured));
  XCTAssertEqualWithAccuracy(captured ? captured->opacity : -1, 0.2, 1e-5);
  CABasicAnimation* hold = (CABasicAnimation*)[layer animationForKey:key];
  XCTAssertEqualObjects(hold.keyPath, @"opacity");
  XCTAssertEqualWithAccuracy([hold.fromValue doubleValue], 0.2, 1e-5);
  layer.opacity = 0.4;
  gfx::PlatformAnimationCommand release;
  release.type = gfx::PlatformAnimationCommandType::kDetach;
  release.kind = gfx::AnimationKind::kTransition;
  release.animation_id = 1;
  release.generation = 2;
  Apply(self.ui, std::move(release));
  XCTAssertNil([layer animationForKey:key]);
  XCTAssertEqualWithAccuracy(self.ui.view.layer.opacity, 0.4, 1e-5);

  auto next = OpacityCommand(3, 2000, 1, 0.4f, 1.f);
  next.kind = gfx::AnimationKind::kTransition;
  next.animation_data.delay = 250;
  layer.speed = 0;
  layer.timeOffset = 10;
  Apply(self.ui, std::move(next));
  CAAnimation* running = [layer animationForKey:key];
  XCTAssertNotNil(running);
  layer.timeOffset = running.beginTime + 0.5;
  [running.delegate animationDidStart:running];
  const auto expected = lynx::fml::TimeDelta::FromMilliseconds(750);
  const auto earliest_start = lynx::fml::TimePoint::Now() - expected;
  OCMReject([self.events sendAnimationEvent:self.ui
                                  eventName:@"transitioncancel"
                                eventParams:[OCMArg any]]);
  auto timeline = DetachTransition(self.ui, 3, Snapshot::Capture::kTimeline);
  const auto latest_start = lynx::fml::TimePoint::Now() - expected;
  XCTAssertTrue(timeline->Read(captured));
  XCTAssertEqualWithAccuracy(captured ? captured->opacity : -1, 0.4, 1e-5);
  XCTAssertTrue(timeline->timeline().started);
  XCTAssertTrue(timeline->timeline().start_time >= earliest_start);
  XCTAssertTrue(timeline->timeline().start_time <= latest_start);
  XCTAssertNil([layer animationForKey:key]);
}
@end

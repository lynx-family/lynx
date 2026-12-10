// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxGestureFlingTrigger.h"
#import <Lynx/LynxWeakProxy.h>

static const CGFloat kLynxMinVelocity = 50.0;
static const CGFloat kLynxMaxVelocity = 10000.0;

static CGFloat updateDistance(NSTimeInterval elapsedTime, CGFloat velocity, CGFloat dCoefficient,
                              CGFloat decelerationRate) {
  return (pow(decelerationRate, 1000. * elapsedTime) - 1.) / dCoefficient * velocity;
}

@interface LynxGestureFlingTrigger ()
@property(readonly, nonatomic, weak) id target;
@property(readonly, nonatomic, assign) SEL action;
@property(readonly, nonatomic, strong) CADisplayLink *displayLink;
@property(readonly, nonatomic, assign) NSTimeInterval beginTime;
@property(readonly, nonatomic, assign) CGFloat decelerationRate;
@property(readonly, nonatomic, assign) CGFloat dCoefficient;
@property(readonly, nonatomic, assign) CGFloat threshold;
@property(readonly, nonatomic, assign) NSTimeInterval durationX;
@property(readonly, nonatomic, assign) NSTimeInterval durationY;
@property(readonly, nonatomic, assign) BOOL flingX;
@property(readonly, nonatomic, assign) BOOL flingY;
@end

@implementation LynxGestureFlingTrigger {
  NSUInteger _generation;
}

- (instancetype)initWithTarget:(nullable id)target action:(nullable SEL)action {
  if (self = [super init]) {
    _target = target;
    _action = action;
    _displayLink = [CADisplayLink displayLinkWithTarget:[LynxWeakProxy proxyWithTarget:self]
                                               selector:@selector(tick:)];
    [_displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
    _displayLink.paused = YES;
    // TODO(xiamengfei.moonface): [ResizableWindowScale] Check whether this should use window or
    // physical screen metrics.
    _threshold = 0.5f / [[UIScreen mainScreen] scale];
    NSInteger maxFPS = 60;
    if (@available(iOS 10.3, tvOS 10.3, *)) {
      NSInteger screenFPS = UIScreen.mainScreen.maximumFramesPerSecond;
      if (screenFPS > 0) {
        maxFPS = screenFPS;
      }
    }
    if (@available(iOS 15.0, tvOS 15.0, *)) {
      _displayLink.preferredFrameRateRange = CAFrameRateRangeMake(MIN(30, maxFPS), maxFPS, maxFPS);
    } else if (@available(iOS 10.0, tvOS 10.0, *)) {
      _displayLink.preferredFramesPerSecond = maxFPS;
    }
    _state = LynxGestureFlingTriggerStateEnd;
  }
  return self;
}

- (NSTimeInterval)currentMediaTime {
  return CACurrentMediaTime();
}

- (void)tick:(CADisplayLink *)displayLink {
  // A callback can stop, reset, or replace the fling before this tick returns.
  NSUInteger generation = _generation;
  id target = _target;
  IMP imp = target && _action ? [target methodForSelector:_action] : NULL;
  void (*invoke)(id, SEL, LynxGestureFlingTrigger *) = (void *)imp;
  if (_state == LynxGestureFlingTriggerStateStart) {
    // Start
    if (invoke) {
      invoke(target, _action, self);
    }
    if (generation != _generation) {
      return;
    }

    _state = LynxGestureFlingTriggerStateUpdate;
  }

  NSTimeInterval elapsedTime = MAX(0.0, [self currentMediaTime] - _beginTime);
  NSTimeInterval clampedTimeX = MIN(elapsedTime, _durationX);
  NSTimeInterval clampedTimeY = MIN(elapsedTime, _durationY);

  BOOL willEnd = (!_flingX || elapsedTime >= _durationX) && (!_flingY || elapsedTime >= _durationY);

  // calculate current distance. Use C function to speed up.
  _distance.x = _flingX
                    ? updateDistance(clampedTimeX, _velocity.x, _dCoefficient, _decelerationRate)
                    : _lastDistance.x;
  _distance.y = _flingY
                    ? updateDistance(clampedTimeY, _velocity.y, _dCoefficient, _decelerationRate)
                    : _lastDistance.y;

  // Update
  if (invoke) {
    invoke(target, _action, self);
  }
  if (generation != _generation) {
    return;
  }

  _lastDistance = _distance;

  if (willEnd) {
    _state = LynxGestureFlingTriggerStateEnd;
    // END
    if (invoke) {
      invoke(target, _action, self);
    }
    if (generation != _generation) {
      return;
    }

    [self stop];
  }
}

- (BOOL)startWithVelocity:(CGPoint)velocity {
  // Limit the maximum initial velocity
  velocity.x = MAX(MIN(kLynxMaxVelocity, velocity.x), -kLynxMaxVelocity);
  velocity.y = MAX(MIN(kLynxMaxVelocity, velocity.y), -kLynxMaxVelocity);

  // Will not begin FLING, if the initial velocity is not enough
  BOOL flingX = ABS(velocity.x) >= kLynxMinVelocity;
  BOOL flingY = ABS(velocity.y) >= kLynxMinVelocity;

  if (!flingX && !flingY) {
    return NO;
  }

  ++_generation;

  _flingX = flingX;
  _flingY = flingY;

  _beginTime = [self currentMediaTime];
  _velocity = velocity;

  // Do some math to get the duration of FLING
  _decelerationRate = 0.998f;

  _dCoefficient = 1000.f * log(_decelerationRate);

  _durationX = flingX ? log(-_dCoefficient * _threshold / fabs(velocity.x)) / _dCoefficient : 0.0;
  _durationY = flingY ? log(-_dCoefficient * _threshold / fabs(velocity.y)) / _dCoefficient : 0.0;

  _lastDistance = CGPointZero;
  _distance = CGPointZero;
  _state = LynxGestureFlingTriggerStateStart;
  // Start ticking
  _displayLink.paused = NO;
  return YES;
}

- (void)stop {
  ++_generation;
  if (!_displayLink.paused) {
    _displayLink.paused = YES;
  }
}

- (void)reset {
  ++_generation;
  _beginTime = [self currentMediaTime];
  _lastDistance = CGPointZero;
  _distance = CGPointZero;
  _state = LynxGestureFlingTriggerStateEnd;
  _displayLink.paused = YES;
}

- (BOOL)isFinished {
  return _displayLink.paused;
}

- (void)dealloc {
  [_displayLink invalidate];
}

@end

@interface LynxGestureVelocityTracker () <UIGestureRecognizerDelegate>

@end

@implementation LynxGestureVelocityTracker

- (instancetype)initWithRootView:(UIView *)rootView {
  if (self = [super init]) {
    _tracker = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(update:)];
    _tracker.delegate = self;
    [rootView addGestureRecognizer:_tracker];
  }
  return self;
}

- (CGPoint)velocityInView:(nullable UIView *)view {
  if (!view) {
    view = _tracker.view;
  }
  return [_tracker velocityInView:view];
}

/**
 * Our dummy `UIPanGestureRecognizer` must be detected
 */
- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer
    shouldRecognizeSimultaneouslyWithGestureRecognizer:
        (UIGestureRecognizer *)otherGestureRecognizer {
  return YES;
}

- (void)update:(id)sender {
  // Do nothing
}

- (void)dealloc {
  [_tracker.view removeGestureRecognizer:_tracker];
}

@end

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#import <Lynx/LynxAnimationDelegate.h>
#import <Lynx/LynxAnimationUtils.h>
#import <Lynx/LynxColorUtils.h>
#import <Lynx/LynxConverter+LynxCSSType.h>
#import <Lynx/LynxConverter+Transform.h>
#import <Lynx/LynxConverter+UI.h>
#import <Lynx/LynxGlobalObserver.h>
#import <Lynx/LynxKeyframeAnimator.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxPlatformAnimation.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUI.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <mach/mach_time.h>
#import "LynxAnimationUtils+Private.h"
#import "LynxUIKitAnimation+Private.h"

static const CFTimeInterval kTimeNotInit = 0;
static const double kAnimationIterationCountInfinite = 1E9;

static NSTimeInterval GetActiveDuration(LynxAnimationInfo* info) {
  if (info.duration <= 0 || info.iterationCount <= 0) {
    return 0;
  }
  return info.iterationCount >= kAnimationIterationCountInfinite
             ? DBL_MAX
             : info.duration * info.iterationCount;
}

static double CubicValue(double first, double second, double parameter) {
  const double inverse = 1 - parameter;
  return parameter *
         (3 * inverse * inverse * first + 3 * inverse * parameter * second + parameter * parameter);
}

static double CubicParameter(double first, double second, double progress) {
  double low = 0;
  double high = 1;
  for (NSUInteger i = 0; i < 28; ++i) {
    double middle = (low + high) / 2;
    if (CubicValue(first, second, middle) < progress) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return (low + high) / 2;
}

static double CubicDerivativeThird(double first, double second, double parameter) {
  const double inverse = 1 - parameter;
  return inverse * inverse * first + 2 * inverse * parameter * (second - first) +
         parameter * parameter * (1 - second);
}

static void GetTimingSlice(double first, double second, double begin, double end, double distance,
                           double* slicedFirst, double* slicedSecond) {
  if (distance <= DBL_EPSILON) {
    *slicedFirst = 1.0 / 3;
    *slicedSecond = 2.0 / 3;
    return;
  }
  const double scale = (end - begin) / distance;
  *slicedFirst = MAX(0, MIN(1, scale * CubicDerivativeThird(first, second, begin)));
  *slicedSecond = MAX(0, MIN(1, 1 - scale * CubicDerivativeThird(first, second, end)));
}

static BOOL IsFiniteAffineTransform(CATransform3D transform) {
  return CATransform3DIsAffine(transform) && isfinite(transform.m11) && isfinite(transform.m12) &&
         isfinite(transform.m21) && isfinite(transform.m22) && isfinite(transform.m41) &&
         isfinite(transform.m42);
}

typedef struct {
  CGFloat x, y, rotation, scaleX, scaleY;
} UIKitTransform;

static UIKitTransform TransformComponents(CATransform3D matrix, NSNumber* rotation) {
  return (UIKitTransform){matrix.m41, matrix.m42,
                          rotation ? rotation.doubleValue : atan2(matrix.m12, matrix.m11),
                          hypot(matrix.m11, matrix.m12), hypot(matrix.m21, matrix.m22)};
}

static CGAffineTransform TransformAt(UIKitTransform from, UIKitTransform to, CGFloat value) {
  CGAffineTransform transform = CGAffineTransformMakeTranslation(from.x + (to.x - from.x) * value,
                                                                 from.y + (to.y - from.y) * value);
  transform =
      CGAffineTransformRotate(transform, from.rotation + (to.rotation - from.rotation) * value);
  return CGAffineTransformScale(transform, from.scaleX + (to.scaleX - from.scaleX) * value,
                                from.scaleY + (to.scaleY - from.scaleY) * value);
}

static BOOL HasTransformTransition(CALayer* layer) {
  return [layer animationForKey:[LynxConverter toLynxPropName:TRANSITION_TRANSFORM]] != nil;
}

static BOOL HasOpacityTransition(CALayer* layer) {
  return [layer animationForKey:[LynxConverter toLynxPropName:OPACITY]] != nil;
}

static void SetUnanimatedValues(CALayer* layer, NSDictionary* values, CATransform3D transform,
                                float opacity) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  if (values[@"transform"]) {
    layer.transform = transform;
  }
  if (values[@"opacity"]) {
    layer.opacity = opacity;
  }
  [CATransaction commit];
}

void LynxSendKeyframeCancelEvent(LynxUI* ui, NSString* name, NSTimeInterval elapsedTime) {
  [LynxAnimationDelegate sendAnimationEvent:ui
                                  eventName:(NSString*)kAnimationEventCancel
                                eventParams:@{
                                  @"animation_type" : @"keyframe-animation",
                                  @"animation_name" : name,
                                  @"elapsedTime" : @(elapsedTime),
                                  @"finished" : @YES
                                }];
}

#pragma mark - PauseTimeHelper
@interface PauseTimeHelper : NSObject
@property(nonatomic) CFTimeInterval pauseTime;
@property(nonatomic, weak) LynxUI* ui;
- (void)recordPauseTime;
- (CFTimeInterval)getPauseDuration;
@end

@implementation PauseTimeHelper
- (instancetype)initWithUI:(LynxUI*)lynxUI {
  self = [super init];
  if (self) {
    _pauseTime = kTimeNotInit;
    _ui = lynxUI;
  }
  return self;
}

- (void)recordPauseTime {
  if (_pauseTime == kTimeNotInit) {
    _pauseTime = [_ui.view.layer convertTime:getSyncedTimestamp() fromLayer:nil];
  }
}
- (CFTimeInterval)getPauseDuration {
  if (_pauseTime == kTimeNotInit) {
    return 0;
  }
  CFTimeInterval pauseDuration =
      [_ui.view.layer convertTime:getSyncedTimestamp() fromLayer:nil] - _pauseTime;
  _pauseTime = kTimeNotInit;
  return pauseDuration;
}

@end

#pragma mark - LynxKeyframeParsedData
@implementation LynxKeyframeParsedData
- (instancetype)init {
  _keyframeValues = [[NSMutableDictionary alloc] init];
  _keyframeTimes = [[NSMutableDictionary alloc] init];
  _beginStyles = [[NSMutableDictionary alloc] init];
  _endStyles = [[NSMutableDictionary alloc] init];
  _isPercentTransform = NO;
  return self;
}
@end

#pragma mark - LynxKeyframeAnimator
@implementation LynxPlatformAnimationPlayback
@end

@interface LynxKeyframeAnimator ()
@property(nonatomic, strong, nullable) LynxAnimationInfo* info;
@property(nonatomic, assign) LynxKFAnimatorState state;
@property(nonatomic, assign) uint32_t platformAnimationGeneration;
@property(nonatomic, copy) LynxTypedKeyframesProvider typedKeyframesProvider;
@property(nonatomic, strong) LynxPlatformAnimationPlayback* platformPlayback;
- (BOOL)claimPlatformEvent:(NSString*)event;
- (void)stopObservingAnimation;
- (void)sendStartEvent:(LynxAnimationInfo*)info;
- (void)sendEndEvent:(LynxAnimationInfo*)info finished:(BOOL)finished;
- (void)apply:(LynxAnimationInfo*)info forceReapply:(BOOL)forceReapply;
- (void)applyInstantAnimation:(LynxAnimationInfo*)info;
- (void)stopUIKitAnimation __attribute__((objc_direct));
- (void)scheduleUIKitAnimation __attribute__((objc_direct));
- (void)applyUIKitAnimation __attribute__((objc_direct));
- (BOOL)isCurrentUIKitAnimation:(uint64_t)revision __attribute__((objc_direct));
- (void)completeAnimation:(BOOL)finished __attribute__((objc_direct));
+ (nullable LynxKeyframeParsedData*)buildParsedTransformKeyframes:
                                        (NSArray<NSArray<LynxTransformRaw*>*>*)keyframes
                                                            times:(NSArray<NSNumber*>*)times
                                                               ui:(LynxUI*)ui;
@end

@implementation LynxKeyframeAnimator {
  LynxKeyframeParsedData* _keyframeParsedData;
  CFTimeInterval _keyframeStartTime;
  NSTimeInterval _elapsedTimeAtCancel;
  NSMutableDictionary<NSString*, CAKeyframeAnimation*>* _internalAnimators;
  PauseTimeHelper* _pauseTimeHelper;
  LynxAnimationDelegate* _delegate;
  CADisplayLink* _displayLink;
  // Pair this executor's observer notifications independently of JS events.
  LynxGlobalObserver* _animationObserver;
  // Invalidates pending callbacks from instant and UIKit animations that may
  // still arrive after the same animator is stopped and restarted.
  uint64_t _instantAnimationRevision;
  UIViewPropertyAnimator* _uikitAnimator;
  NSTimer* _uikitAnimationTimer;
  __weak UIView* _uikitAnimationView;
  NSValue* _uikitInitialTranslation;
  CGAffineTransform _uikitSegmentStart;
  CGAffineTransform _uikitTransform;
  float _uikitOpacity;
  BOOL _uikitCovered;
}

static NSString* const kTransformStr = @"transform";
static NSString* const kOpacityStr = @"opacity";
// for _ui.backgroundManager.backgroundLayer.backgroundColor
static NSString* const kExtraBackgroundColorStr = @"extraBackgroundColor";
// for _ui.view.layer.backgroundColor
static NSString* const kBackgroundColorStr = @"backgroundColor";
static NSString* const kTransformRotationXStr = @"transform.rotation.x";
static NSString* const kTransformRotationYStr = @"transform.rotation.y";
static NSString* const kTransformRotationZStr = @"transform.rotation.z";
static NSString* const kPlatformAnimationGenerationKey = @"lynxPlatformAnimationGeneration";
static const CATransform3D kEmptyCATransform3D = {0};

+ (NSString*)kTransformStr {
  return kTransformStr;
}
+ (NSString*)kOpacityStr {
  return kOpacityStr;
}
+ (NSString*)kBackgroundColorStr {
  return kBackgroundColorStr;
}

- (instancetype)initWithUI:(LynxUI*)ui {
  self = [super init];
  if (self) {
    _ui = ui;
    _keyframeParsedData = nil;
    _propertyOriginValue = nil;
    _keyframeStartTime = kTimeNotInit;
    _info = nil;
    _state = LynxKFAnimatorStateIdle;
    _internalAnimators = nil;
    _pauseTimeHelper = [[PauseTimeHelper alloc] initWithUI:ui];
    _autoResumeAnimation = YES;
    _displayLink = nil;
    [self initAnimationDelegate];
  }
  return self;
}

#pragma mark - public function
- (void)apply:(LynxAnimationInfo*)info {
  [self apply:info forceReapply:NO];
}

- (void)reapply {
  if (_platformPlayback.useUIKit && _state == LynxKFAnimatorStateCanceled) {
    _uikitCovered = NO;
    [[_ui.animationManager activeAnimationForKey:[self uikitKey]] setUIKitCovered:YES];
  }
  [self apply:_info];
}

- (void)apply:(LynxAnimationInfo*)info forceReapply:(BOOL)forceReapply {
  if (info == nil) {
    return;
  }
  switch (_state) {
    case LynxKFAnimatorStateIdle:
    case LynxKFAnimatorStateCanceled:
    case LynxKFAnimatorStateCanceledLegacy: {
      if ([info isEqualToKeyframeInfo:_info] && _state == LynxKFAnimatorStateIdle &&
          ![self shouldReInitTransform] && !forceReapply) {
        return;
      }
      // iOS-specific state : LynxKFAnimatorStateCanceledLegacy. In order to keep the legacy logic
      // consistent in legacy mode, we should return here.
      if ([info isEqualToKeyframeInfo:_info] && _state == LynxKFAnimatorStateCanceledLegacy &&
          !forceReapply) {
        return;
      }
      if (_typedKeyframesProvider == nil && (info.iterationCount <= 0 || info.duration <= 0)) {
        return;
      }
      [self applyAnimationInfo:info];
      break;
    }

    case LynxKFAnimatorStatePaused:
    case LynxKFAnimatorStateRunning: {
      if ([info isEqualToKeyframeInfo:_info] && ![self shouldReInitTransform] && !forceReapply) {
        return;
      }
      if ([info isOnlyPlayStateChanged:_info] && !forceReapply) {
        if (_state == LynxKFAnimatorStatePaused) {
          [self resume:info];
        } else {
          [self pause:info];
        }
      } else {
        [self cancel];
        [self apply:info forceReapply:forceReapply];
      }
      break;
    }
    default:
      break;
  }
}

// Both inputs use the same lifecycle. A provider retains only normalized
// values and rebuilds frame-dependent platform matrices without parsing CSS.
- (void)applyAnimationInfo:(LynxAnimationInfo*)info
         keyframesProvider:(LynxTypedKeyframesProvider)provider
            reuseKeyframes:(BOOL)reuseKeyframes
                generation:(uint32_t)generation {
  if (info == nil) {
    return;
  }
  // Reuse commands may omit the provider, but size changes still need it.
  if (reuseKeyframes && provider == nil) {
    provider = _typedKeyframesProvider;
  }
  LynxKeyframeParsedData* parsedKeyframes =
      reuseKeyframes && _keyframeParsedData != nil && ![self shouldReInitTransform]
          ? _keyframeParsedData
          : (provider ? provider(_ui) : nil);
  if (parsedKeyframes == nil) {
    return;
  }
  NSValue* start = _platformPlayback.initialTranslation;
  if (start) {
    // Stop the previous segment without dispatching a cancel for the same name.
    [self cancel];
    _uikitCovered = NO;
    _uikitInitialTranslation = start;
  }
  if (_uikitInitialTranslation && parsedKeyframes != _keyframeParsedData) {
    parsedKeyframes.keyframeValues[kTransformStr][0] = _uikitInitialTranslation;
    parsedKeyframes.beginStyles[kTransformStr] = _uikitInitialTranslation;
  }
  const BOOL reuseUIKitKeyframes = _platformPlayback.useUIKit && reuseKeyframes;
  if (reuseKeyframes && _info != nil) {
    // Core reuses endpoints only when timing is unchanged. Keep the same
    // timing object because CAMediaTimingFunction compares by identity.
    info.timingFunction = _info.timingFunction;
  }
  // A reused provider result already includes the same values, offsets and curves.
  BOOL sameValues =
      parsedKeyframes == _keyframeParsedData ||
      ([_keyframeParsedData.keyframeValues isEqual:parsedKeyframes.keyframeValues] &&
       [_keyframeParsedData.keyframeTimes isEqual:parsedKeyframes.keyframeTimes] &&
       _keyframeParsedData.timingFunctionsByKeyPath == parsedKeyframes.timingFunctionsByKeyPath);
  _typedKeyframesProvider = [provider copy];
  _platformAnimationGeneration = generation;
  _keyframeParsedData = parsedKeyframes;
  if (_platformPlayback.useUIKit && (!_info || start)) {
    LynxKeyframeAnimator* previous = [_ui.animationManager activeAnimationForKey:[self uikitKey]];
    _propertyOriginValue = previous.propertyOriginValue;
    [previous setUIKitCovered:YES];
  }
  NSMutableDictionary* currentStyles = [self recordLayerStyles];
  [currentStyles addEntriesFromDictionary:_propertyOriginValue ?: @{}];
  _propertyOriginValue = currentStyles;
  // Resume reuses the existing CAAnimation objects, so refresh their tokens.
  for (CAKeyframeAnimation* animation in _internalAnimators.allValues) {
    [animation setValue:@(generation) forKey:kPlatformAnimationGenerationKey];
  }
  // An initial pause is deferred until the next runloop. If a running update
  // arrives first, rebuild with the new token instead of pausing that update.
  BOOL onlyPauseOrResume =
      sameValues && [info isOnlyPlayStateChanged:_info] &&
      ((_state == LynxKFAnimatorStatePaused && info.playState == LynxAnimationPlayStateRunning) ||
       (_state == LynxKFAnimatorStateRunning && info.playState == LynxAnimationPlayStatePaused));
  [self apply:info forceReapply:!onlyPauseOrResume && !(reuseUIKitKeyframes && sameValues)];
}

- (void)dealloc {
  [self stopUIKitAnimation];
  [self stopObservingAnimation];
  if (_displayLink) {
    [_displayLink invalidate];
    _displayLink = nil;
  }
}

+ (NSString*)UIKitRejectionReasonForUI:(LynxUI*)ui transform:(BOOL)transform {
  UIView* view = ui.view;
  if (!view.window || !UIView.areAnimationsEnabled) {
    return @"the native view is off-window or UIKit animations are disabled";
  }
  LynxBackgroundManager* background = ui.backgroundManager;
  if (background.opacityView || background.animationOptions != 0 ||
      (transform && (ui.offsetPath || ui.sticky.count || view.layer.mask ||
                     [LynxTransformRaw hasPercent:ui.transformRaw]))) {
    return @"the native view requires separate transform or background layers";
  }
  if ((transform && !IsFiniteAffineTransform(view.layer.transform)) ||
      fabs([view.layer convertTime:1 fromLayer:nil] - [view.layer convertTime:0 fromLayer:nil] -
           1) > 1e-6) {
    return @"the native layer has a non-planar transform or a custom animation clock";
  }
  return nil;
}

- (void)stopUIKitAnimation {
  ++_instantAnimationRevision;
  [_uikitAnimationTimer invalidate];
  _uikitAnimationTimer = nil;
  UIViewPropertyAnimator* animator = _uikitAnimator;
  _uikitAnimator = nil;
  if (animator.state == UIViewAnimatingStateActive) {
    // UIKit stop can commit the presentation value over the model transform.
    CALayer* layer = _uikitAnimationView.layer;
    const CATransform3D modelTransform = layer ? layer.transform : CATransform3DIdentity;
    const float modelOpacity = layer.opacity;
    [animator stopAnimation:YES];
    if (layer) {
      SetUnanimatedValues(layer, _keyframeParsedData.keyframeValues, modelTransform, modelOpacity);
    }
  }
}

- (void)cancelUIKitAnimation {
  if (![self hasUIKitAnimation]) {
    return;
  }
  NSDictionary* styles = [self ownedUIKitStyles];
  const BOOL wasActive = _state == LynxKFAnimatorStateRunning ||
                         _state == LynxKFAnimatorStatePaused ||
                         _state == LynxKFAnimatorStateCanceled;
  LynxUI* ui = _ui;
  LynxAnimationInfo* info = _info;
  LynxPlatformAnimationPlayback* playback = _platformPlayback;
  const NSTimeInterval elapsed = wasActive ? [self activeElapsedTime:info] : 0;
  [self detachPlatformAnimation];
  [self restoreLayerStyles:styles];
  if (!_uikitCovered) {
    [[ui.animationManager activeAnimationForKey:[self uikitKey]] setUIKitCovered:NO];
  }
  if (wasActive && playback.claimEvent((NSString*)kAnimationEventCancel)) {
    LynxSendKeyframeCancelEvent(ui, info.name, elapsed);
  }
}

- (BOOL)hasKeyframesForKey:(NSString*)key {
  return _keyframeParsedData.keyframeValues[key] != nil;
}

- (BOOL)hasUIKitAnimation {
  return _platformPlayback.useUIKit && _state != LynxKFAnimatorStateDestroy;
}

- (NSString*)uikitKey __attribute__((objc_direct)) {
  return [self hasKeyframesForKey:kTransformStr] ? kTransformStr : kOpacityStr;
}

- (BOOL)hasUIKitFill __attribute__((objc_direct)) {
  return _platformPlayback.useUIKit && _state == LynxKFAnimatorStateIdle && _info &&
         ![LynxAnimationInfo isFillModeRemoved:_info];
}

- (BOOL)hasEffectForKey:(NSString*)key {
  return (_state == LynxKFAnimatorStateRunning || _state == LynxKFAnimatorStatePaused ||
          [self hasUIKitFill]) &&
         [self hasKeyframesForKey:key];
}

- (void)setUIKitCovered:(BOOL)covered {
  if (_uikitCovered == covered) {
    return;
  }
  [self stopUIKitAnimation];
  _uikitCovered = covered;
  _uikitAnimationView = nil;
  if (covered) {
    if ([self isRunning]) {
      [self scheduleUIKitAnimation];
    }
  } else if ([self hasUIKitFill]) {
    _uikitAnimationView = _ui.view;
    [self applyFinalStyles];
  } else {
    [self applyUIKitAnimation];
  }
}

+ (CATransform3D)currentUIKitTransformForUI:(LynxUI*)ui {
  CALayer* layer = ui.view.layer;
  CALayer* presentation = layer.presentationLayer;
  if (presentation) {
    return presentation.transform;
  }
  // Before the first commit, the model layer already holds the segment target.
  LynxKeyframeAnimator* previous = [ui.animationManager activeAnimationForKey:kTransformStr];
  return previous && previous->_uikitAnimator
             ? CATransform3DMakeAffineTransform(previous->_uikitSegmentStart)
             : layer.transform;
}

- (BOOL)ownsUIKitTransform {
  UIView* view = _uikitAnimationView;
  return view && view == _ui.view &&
         CATransform3DEqualToTransform(view.layer.transform,
                                       CATransform3DMakeAffineTransform(_uikitTransform)) &&
         !HasTransformTransition(view.layer);
}

- (BOOL)ownsUIKitOpacity __attribute__((objc_direct)) {
  UIView* view = _uikitAnimationView;
  return view && view == _ui.view && view.layer.opacity == _uikitOpacity &&
         !HasOpacityTransition(view.layer);
}

- (NSDictionary*)ownedUIKitStyles __attribute__((objc_direct)) {
  BOOL transform = [self hasKeyframesForKey:kTransformStr] && [self ownsUIKitTransform];
  BOOL opacity = [self hasKeyframesForKey:kOpacityStr] && [self ownsUIKitOpacity];
  if (!transform && !opacity) {
    return nil;
  }
  if ((transform && opacity) || _propertyOriginValue.count == 1) {
    return _propertyOriginValue;
  }
  NSString* key = transform ? kTransformStr : kOpacityStr;
  return @{key : _propertyOriginValue[key]};
}

- (BOOL)canContinueUIKitAnimation __attribute__((objc_direct)) {
  const BOOL transform = [self hasKeyframesForKey:kTransformStr];
  return _uikitCovered || ((!transform || [self ownsUIKitTransform]) &&
                           (![self hasKeyframesForKey:kOpacityStr] || [self ownsUIKitOpacity]) &&
                           ![LynxKeyframeAnimator UIKitRejectionReasonForUI:_ui
                                                                  transform:transform]);
}

- (BOOL)isCurrentUIKitAnimation:(uint64_t)revision {
  return _instantAnimationRevision == revision && _state == LynxKFAnimatorStateRunning &&
         _platformPlayback.useUIKit && _platformPlayback.isCurrentExecutor();
}

- (void)scheduleUIKitAnimation {
  const uint64_t revision = ++_instantAnimationRevision;
  __weak LynxKeyframeAnimator* weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    LynxKeyframeAnimator* strongSelf = weakSelf;
    if ([strongSelf isCurrentUIKitAnimation:revision]) {
      [strongSelf applyUIKitAnimation];
    }
  });
}

- (void)applyUIKitAnimation {
  LynxUI* ui = _ui;
  // Covered animations keep their logical clock and finish timer without writing the view.
  NSDictionary* frames = _uikitCovered ? nil : _keyframeParsedData.keyframeValues;
  NSArray<NSValue*>* values = frames[kTransformStr];
  NSArray<NSNumber*>* opacities = frames[kOpacityStr];
  const BOOL animateTransform = values != nil;
  const BOOL animateOpacity = opacities != nil;
  NSString* rejection = [LynxKeyframeAnimator UIKitRejectionReasonForUI:ui
                                                              transform:animateTransform];
  if (rejection) {
    LLogWarn(@"UIKit animation '%@' stopped: %@", _info.name, rejection);
    [self cancelUIKitAnimation];
    return;
  }
  if ((animateTransform && (_uikitAnimationView ? ![self ownsUIKitTransform]
                                                : HasTransformTransition(ui.view.layer))) ||
      (animateOpacity &&
       (_uikitAnimationView ? ![self ownsUIKitOpacity] : HasOpacityTransition(ui.view.layer)))) {
    [self cancelUIKitAnimation];
    return;
  }
  const BOOL paused = _state == LynxKFAnimatorStatePaused;
  if (paused) {
    // The main thread may receive the pause after the logical clock has frozen.
    [self stopUIKitAnimation];
  }
  const double elapsed = _platformPlayback.currentTime();
  const double overall = MAX(0, MIN(1, elapsed / _info.duration));
  NSArray<NSNumber*>* times =
      frames ? _keyframeParsedData.keyframeTimes[animateTransform ? kTransformStr : kOpacityStr]
             : nil;
  NSUInteger index = 0;
  NSUInteger next = times ? times.count - 1 : 1;
  while (index + 1 < next) {
    NSUInteger middle = (index + next) / 2;
    if (times[middle].doubleValue <= overall) {
      index = middle;
    } else {
      next = middle;
    }
  }
  const double begin = times[index].doubleValue;
  const double finish = times ? times[next].doubleValue : 1;
  const double progress = (overall - begin) / (finish - begin);
  UIKitTransform from = {0}, to = {0};
  if (animateTransform) {
    NSArray<NSNumber*>* rotations = frames[kTransformRotationZStr];
    from = TransformComponents(values[index].CATransform3DValue, rotations[index]);
    to = TransformComponents(values[next].CATransform3DValue, rotations[next]);
  }
  const double opacity = opacities[index].doubleValue;
  const double delta = opacities[next].doubleValue - opacity;
  float first[2] = {0, 0};
  float second[2] = {1, 1};
  CAMediaTimingFunction* timingFunction = _uikitCovered ? nil : _info.timingFunction;
  [timingFunction getControlPointAtIndex:1 values:first];
  [timingFunction getControlPointAtIndex:2 values:second];
  const double parameter =
      progress == 0 || progress == 1 ? progress : CubicParameter(first[0], second[0], progress);
  const double value = CubicValue(first[1], second[1], parameter);
  UIView* view = ui.view;
  _uikitAnimationView = _uikitCovered ? nil : view;
  _uikitTransform = animateTransform ? TransformAt(from, to, value) : CGAffineTransformIdentity;
  _uikitOpacity = opacity + delta * value;
  if (frames) {
    SetUnanimatedValues(view.layer, frames, CATransform3DMakeAffineTransform(_uikitTransform),
                        _uikitOpacity);
  }
  if (paused) {
    return;
  }

  const uint64_t revision = _instantAnimationRevision;
  [self sendStartEvent:_info];
  if (![self isCurrentUIKitAnimation:revision]) {
    return;
  }
  if (![self canContinueUIKitAnimation]) {
    [self cancelUIKitAnimation];
    return;
  }
  if (overall == 1) {
    [self completeAnimation:YES];
    return;
  }
  // Each half of a crossed cubic has ordered controls. Splitting also
  // permits an exact timing slice if execution starts partway through it.
  double end = parameter < 0.5 && (first[0] > second[0] || first[1] > second[1]) ? 0.5 : 1;
  // Split long rotations because UIKit takes the shortest arc.
  const double rotation = fabs(to.rotation - from.rotation);
  if (rotation * (CubicValue(first[1], second[1], end) - value) >= M_PI) {
    end = CubicParameter(first[1], second[1], value + M_PI_2 / rotation);
  }
  const BOOL hasNextSegment = end < 1 || finish < 1;
  const double endProgress = CubicValue(first[0], second[0], end);
  const double endValue = CubicValue(first[1], second[1], end);
  const NSTimeInterval duration =
      MAX(0, (endProgress - progress) * (finish - begin) * _info.duration);
  __weak LynxKeyframeAnimator* weakSelf = self;
  void (^completion)(UIViewAnimatingPosition) = ^(UIViewAnimatingPosition position) {
    LynxKeyframeAnimator* strongSelf = weakSelf;
    if (!strongSelf || ![strongSelf isCurrentUIKitAnimation:revision]) {
      return;
    }
    strongSelf->_uikitAnimator = nil;
    strongSelf->_uikitAnimationTimer = nil;
    if (![strongSelf canContinueUIKitAnimation]) {
      [strongSelf cancelUIKitAnimation];
    } else if (hasNextSegment && position == UIViewAnimatingPositionEnd) {
      [strongSelf scheduleUIKitAnimation];
    } else {
      if (position != UIViewAnimatingPositionEnd) {
        [strongSelf restoreLayerStyles:strongSelf->_propertyOriginValue];
      }
      [strongSelf completeAnimation:position == UIViewAnimatingPositionEnd];
    }
  };
  CGAffineTransform target =
      animateTransform ? TransformAt(from, to, endValue) : CGAffineTransformIdentity;
  const float targetOpacity = opacity + delta * endValue;
  if (CGAffineTransformEqualToTransform(_uikitTransform, target) &&
      _uikitOpacity == targetOpacity) {
    // UIKit may complete a no-op immediately, but the logical effect remains active.
    _uikitAnimationTimer = [NSTimer timerWithTimeInterval:duration
                                                  repeats:NO
                                                    block:^(NSTimer* timer) {
                                                      completion(UIViewAnimatingPositionEnd);
                                                    }];
    [[NSRunLoop mainRunLoop] addTimer:_uikitAnimationTimer forMode:NSRunLoopCommonModes];
    return;
  }
  double x1, x2, y1, y2;
  GetTimingSlice(first[0], second[0], parameter, end, endProgress - progress, &x1, &x2);
  GetTimingSlice(first[1], second[1], parameter, end, endValue - value, &y1, &y2);
  _uikitSegmentStart = _uikitTransform;
  _uikitTransform = target;
  _uikitOpacity = targetOpacity;
  UIViewPropertyAnimator* animator =
      [[UIViewPropertyAnimator alloc] initWithDuration:duration
                                         controlPoint1:CGPointMake(x1, y1)
                                         controlPoint2:CGPointMake(x2, y2)
                                            animations:^{
                                              if (animateTransform) {
                                                view.transform = target;
                                              }
                                              if (animateOpacity) {
                                                view.alpha = targetOpacity;
                                              }
                                            }];
  _uikitAnimator = animator;
  [animator addCompletion:completion];
  [animator startAnimation];
}

- (NSTimeInterval)activeElapsedTime:(LynxAnimationInfo*)info {
  NSTimeInterval localTime;
  if (_platformPlayback != nil) {
    localTime = _platformPlayback.currentTime();
  } else if (_keyframeStartTime == kTimeNotInit) {
    return 0;
  } else {
    CFTimeInterval sampleTime = _pauseTimeHelper.pauseTime;
    if (sampleTime == kTimeNotInit) {
      sampleTime = [_ui.view.layer convertTime:CACurrentMediaTime() fromLayer:nil];
    }
    localTime = sampleTime - _keyframeStartTime;
  }
  return MIN(MAX(0, localTime - info.delay), GetActiveDuration(info));
}

- (void)sendCancelEvent {
  // Routed cancellation is a lifecycle event regardless of auto-resume.
  if ((_platformPlayback != nil || _autoResumeAnimation) &&
      (_state == LynxKFAnimatorStateCanceled || _state == LynxKFAnimatorStateRunning ||
       _state == LynxKFAnimatorStatePaused)) {
    if (![self claimPlatformEvent:(NSString*)kAnimationEventCancel]) {
      return;
    }
    NSTimeInterval elapsedTime = _state == LynxKFAnimatorStateCanceled && _platformPlayback == nil
                                     ? _elapsedTimeAtCancel
                                     : [self activeElapsedTime:_info];
    LynxSendKeyframeCancelEvent(_ui, _info.name, elapsedTime);
  }
}

- (BOOL)claimPlatformEvent:(NSString*)event {
  return _platformPlayback == nil || _platformPlayback.claimEvent(event);
}

- (void)stopObservingAnimation {
  LynxGlobalObserver* observer = _animationObserver;
  _animationObserver = nil;
  [observer notifyAnimationEnd];
}

- (void)sendStartEvent:(LynxAnimationInfo*)info {
  if ([self claimPlatformEvent:(NSString*)kAnimationEventStart]) {
    NSTimeInterval elapsedTime = MIN(MAX(0, -info.delay), GetActiveDuration(info));
    [LynxAnimationDelegate sendAnimationEvent:_ui
                                    eventName:(NSString*)kAnimationEventStart
                                  eventParams:@{
                                    @"animation_type" : @"keyframe-animation",
                                    @"animation_name" : info.name,
                                    @"elapsedTime" : @(elapsedTime)
                                  }];
  }
}

- (void)sendEndEvent:(LynxAnimationInfo*)info finished:(BOOL)finished {
  if ([self claimPlatformEvent:(NSString*)kAnimationEventEnd]) {
    NSTimeInterval elapsedTime = finished && info.iterationCount < kAnimationIterationCountInfinite
                                     ? GetActiveDuration(info)
                                     : [self activeElapsedTime:info];
    [LynxAnimationDelegate sendAnimationEvent:_ui
                                    eventName:(NSString*)kAnimationEventEnd
                                  eventParams:@{
                                    @"animation_type" : @"keyframe-animation",
                                    @"animation_name" : info.name,
                                    @"elapsedTime" : @(elapsedTime),
                                    @"finished" : @(finished)
                                  }];
  }
}

- (void)detachPlatformAnimation {
  ++_instantAnimationRevision;
  ++_platformAnimationGeneration;
  [_displayLink invalidate];
  _displayLink = nil;
  _state = LynxKFAnimatorStateDestroy;
  [self stopObservingAnimation];
  [self removeAllAnimationFromLayer:_info];
  _uikitAnimationView = nil;
  _internalAnimators = nil;
  // The next executor supplies the sampled style in this UI update. Restoring
  // the old base style here would overwrite it, especially after a pause.
}

- (void)destroy {
  if (_platformPlayback.useUIKit) {
    [self cancelUIKitAnimation];
    return;
  }
  ++_instantAnimationRevision;
  [_displayLink invalidate];
  _displayLink = nil;
  // Special case in iOS.
  // Most of time, the state should not be canceled when destroying, but iOS will
  // cancel the animation in the background, and special processing should be done at this time.
  [self sendCancelEvent];
  if (_state == LynxKFAnimatorStateCanceledLegacy) {
    [self removeAllAnimationFromLayer:_info];
  }
  [self cancel];
  [self removeAllAnimationFromLayer:_info];
  _internalAnimators = nil;
  [self restoreLayerStyles:_propertyOriginValue];
  _state = LynxKFAnimatorStateDestroy;
}

- (BOOL)shouldReInitTransform {
  return !_platformPlayback.useUIKit && [self isPercentTransform] && [_ui didSizeChanged];
}

// Background layer and border layer may not have been created when keyframe start. So need to
// notify animator BGlayer have been added.
- (void)notifyBGLayerAdded {
  if (_platformPlayback.useUIKit) {
    [self cancelUIKitAnimation];
    return;
  }
  if (_state == LynxKFAnimatorStateRunning || _state == LynxKFAnimatorStatePaused) {
    LynxAnimationInfo* temp_info = _info;
    [self cancel];
    [self apply:temp_info];
  }
}

// UI's property may be changed when keyframe is running, we should notify animator that property
// has been updated in order to make sure UI's props correct after animator destoryed.
- (void)notifyPropertyUpdated:(NSString*)name value:(id)value {
  if ([_propertyOriginValue objectForKey:name]) {
    _propertyOriginValue[name] = value;
  }
  if ([name isEqualToString:kBackgroundColorStr]) {
    if ([_propertyOriginValue objectForKey:kExtraBackgroundColorStr]) {
      _propertyOriginValue[kExtraBackgroundColorStr] = value;
    }
  }
}

- (BOOL)isRunning {
  return _state == LynxKFAnimatorStateRunning;
}

- (void)tryToResumeAnimationOnNextFrame {
  if (!_displayLink) {
    _displayLink = [CADisplayLink displayLinkWithTarget:self
                                               selector:@selector(tryToResumeAnimation:)];
    [_displayLink addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
  } else {
    _displayLink.paused = false;
  }
}

- (void)detachFromUI {
  [self cancel];
  if (!_platformPlayback.useUIKit) {
    [self removeAllAnimationFromLayer:_info];
    [self restoreLayerStyles:_propertyOriginValue];
  }
  _ui = nil;
}

- (void)attachToUI:(LynxUI*)ui {
  _ui = ui;
  _pauseTimeHelper.ui = ui;
  // Reinstall Core Animation objects after detaching from the old layer.
  [self apply:_info forceReapply:!_platformPlayback.useUIKit];
}

#pragma mark - private function
- (void)tryToResumeAnimation:(CADisplayLink*)link {
  _displayLink.paused = true;
  // If LynxView's window is nil, it means that LynxView has been removed from window. We are not
  // necessary to do anything. We also need do nothing if app is in background. We will try to
  // resume animation in LynxView's willMoveToWindow lifetime or enterForeground lifetime.
  if ([[UIApplication sharedApplication] applicationState] == UIApplicationStateBackground ||
      _ui.context.rootView.window == nil) {
    return;
  }
  [self apply:_info];
}

- (void)initAnimationDelegate {
  __weak LynxKeyframeAnimator* weakSelf = self;
  _delegate = [LynxAnimationDelegate
      initWithDidStart:nil
               didStop:^(CAAnimation* anim, BOOL finished) {
                 if ([anim isKindOfClass:[CAKeyframeAnimation class]]) {
                   __strong LynxKeyframeAnimator* strongSelf = weakSelf;
                   if (!strongSelf) {
                     return;
                   }
                   if (strongSelf.platformPlayback != nil &&
                       (!strongSelf.platformPlayback.isCurrentExecutor() ||
                        strongSelf.state != LynxKFAnimatorStateRunning)) {
                     return;
                   }
                   NSNumber* generation = [anim valueForKey:kPlatformAnimationGenerationKey];
                   if (generation != nil &&
                       generation.unsignedIntValue != strongSelf.platformAnimationGeneration) {
                     return;
                   }

                   [strongSelf completeAnimation:finished];
                 }
               }];

  _delegate.didStart = ^(CAAnimation* anim) {
    __strong LynxKeyframeAnimator* strongSelf = weakSelf;
    if (strongSelf.platformPlayback == nil || !strongSelf.platformPlayback.isCurrentExecutor() ||
        strongSelf.state != LynxKFAnimatorStateRunning) {
      return;
    }
    NSNumber* generation = [anim valueForKey:kPlatformAnimationGenerationKey];
    if (generation.unsignedIntValue != strongSelf.platformAnimationGeneration) {
      return;
    }
    // CA starts after beginTime, including any remaining logical delay.
    [strongSelf sendStartEvent:strongSelf.info];
  };
}

- (void)completeAnimation:(BOOL)finished {
  const BOOL wasUIKit = _platformPlayback.useUIKit;
  const uint64_t revision = _instantAnimationRevision;
  if (_state == LynxKFAnimatorStateRunning && (finished || !_autoResumeAnimation)) {
    [self sendEndEvent:_info finished:finished];
  }
  // An imperative event can synchronously replace or cancel playback.
  if (wasUIKit && ![self isCurrentUIKitAnimation:revision]) {
    return;
  }
  if (wasUIKit && finished && ![self canContinueUIKitAnimation]) {
    [self cancelUIKitAnimation];
    return;
  }
  if (finished) {
    [self finish];
  } else if (_autoResumeAnimation) {
    // The system can interrupt playback while the app is entering the background.
    [self cancel];
    [self tryToResumeAnimationOnNextFrame];
  } else {
    _state = LynxKFAnimatorStateCanceledLegacy;
    [self stopObservingAnimation];
  }
}

- (BOOL)isAnimationExpired:(LynxAnimationInfo*)info {
  if (_keyframeStartTime == kTimeNotInit) {
    return NO;
  }

  double allDuration = info.iterationCount >= kAnimationIterationCountInfinite
                           ? DBL_MAX
                           : info.duration * info.iterationCount + info.delay;
  if (_typedKeyframesProvider != nil && (info.duration <= 0 || info.iterationCount <= 0)) {
    allDuration = info.delay;
  }

  CFTimeInterval currentTime =
      _platformPlayback != nil
          ? _platformPlayback.currentTime()
          : [_ui.view.layer convertTime:getSyncedTimestamp() fromLayer:nil] - _keyframeStartTime;
  return currentTime >= allDuration;
}

// Check whether is percentage transform keyframe.
- (BOOL)isPercentTransform {
  if (_keyframeParsedData != nil && _keyframeParsedData.isPercentTransform) {
    return YES;
  }
  if (_ui.transformOriginRaw != nil && _ui.transformOriginRaw.hasPercent) {
    return YES;
  }
  return NO;
}

- (NSDictionary*)getForwardsFillStyles {
  // With zero iterations, forwards fill uses the start of the first iteration
  // in the playback direction, rather than always using the 100% keyframe.
  if (_typedKeyframesProvider != nil && _info.iterationCount <= 0) {
    return [LynxAnimationInfo isDirectionReverse:_info] ? _keyframeParsedData.endStyles
                                                        : _keyframeParsedData.beginStyles;
  }
  BOOL isAlternate = [LynxAnimationInfo isDirectionAlternate:_info];
  BOOL isReverse = [LynxAnimationInfo isDirectionReverse:_info];
  BOOL isIterCountOdd = ((uint64_t)_info.iterationCount % 2 != 0);
  BOOL reverse_style =
      (!isAlternate && isReverse) ||
      (isAlternate && ((isReverse && isIterCountOdd) || (!isReverse && !isIterCountOdd)));
  // If iteration count is infinite, use end styles always.
  reverse_style &= (_info.iterationCount < kAnimationIterationCountInfinite);

  return reverse_style ? _keyframeParsedData.beginStyles : _keyframeParsedData.endStyles;
}

- (NSMutableDictionary*)recordLayerStyles {
  NSMutableDictionary* styles = [[NSMutableDictionary alloc] init];
  NSArray<NSString*>* keys = [_keyframeParsedData.keyframeValues allKeys];
  for (NSString* key in keys) {
    if ([key isEqualToString:kTransformStr]) {
      // We should record _ui.transformRaw instand of _ui.view.layer.transform, because
      // _ui.view.layer.transform will be incorrect with percentage transform before layout ready.
      CATransform3D layerTrans = _ui.view.layer.transform;
      styles[kTransformStr] = _ui.transformRaw
                                  ? _ui.transformRaw
                                  : (CATransform3DEqualToTransform(layerTrans, kEmptyCATransform3D)
                                         ? [NSValue valueWithCATransform3D:CATransform3DIdentity]
                                         : [NSValue valueWithCATransform3D:layerTrans]);
    } else if ([key isEqualToString:kOpacityStr]) {
      if (_ui.backgroundManager.opacityView) {
        styles[kOpacityStr] =
            [NSNumber numberWithFloat:_ui.backgroundManager.opacityView.layer.opacity];
      } else {
        styles[kOpacityStr] = [NSNumber numberWithFloat:_ui.view.layer.opacity];
      }
    } else if ([key isEqualToString:kBackgroundColorStr]) {
      // backgroundColor will be apply to view or backgroundLayer, so we record both of them.
      CGColorRef clearColor = [[UIColor clearColor] CGColor];
      CGColorRef viewLayerColor = _ui.view.layer.backgroundColor;
      CGColorRef bgLayerColor = _ui.backgroundManager.backgroundLayer
                                    ? _ui.backgroundManager.backgroundLayer.backgroundColor
                                    : nil;
      CGColorRef bgManagerColor = _ui.backgroundManager.backgroundColor
                                      ? _ui.backgroundManager.backgroundColor.CGColor
                                      : nil;
      styles[kBackgroundColorStr] =
          viewLayerColor ? (__bridge id)viewLayerColor
                         : (bgManagerColor ? (__bridge id)bgManagerColor : (__bridge id)clearColor);
      if (_ui.backgroundManager.backgroundLayer != nil) {
        styles[kExtraBackgroundColorStr] =
            bgLayerColor ? (__bridge id)bgLayerColor
                         : (bgManagerColor ? (__bridge id)bgManagerColor : (__bridge id)clearColor);
      }
    } else if ([key isEqualToString:kTransformRotationXStr] ||
               [key isEqualToString:kTransformRotationYStr] ||
               [key isEqualToString:kTransformRotationZStr]) {
      id rotation = [_ui.view.layer valueForKeyPath:key];
      if (rotation) {
        styles[key] = rotation;
      }
    }
  }
  return styles;
}

- (NSDictionary*)recordPresentationLayerStyles {
  NSMutableDictionary* styles = [[NSMutableDictionary alloc] init];
  NSArray<NSString*>* keys = [_keyframeParsedData.keyframeValues allKeys];
  for (NSString* key in keys) {
    if ([key isEqualToString:kTransformStr]) {
      // PresentationLayer's states may be invalid in the early stage. So check whether the value is
      // valid firstly, if not, record layer's states.
      CATransform3D presentLayerTrans = _ui.view.layer.presentationLayer.transform;
      CATransform3D layerTrans = _ui.view.layer.transform;
      CATransform3D recordedTrans =
          CATransform3DEqualToTransform(presentLayerTrans, kEmptyCATransform3D) ? layerTrans
                                                                                : presentLayerTrans;
      recordedTrans = CATransform3DEqualToTransform(recordedTrans, kEmptyCATransform3D)
                          ? CATransform3DIdentity
                          : recordedTrans;
      styles[kTransformStr] = [NSValue valueWithCATransform3D:recordedTrans];
    } else if ([key isEqualToString:kOpacityStr]) {
      // When presentationLayer is nil, it is very early stage. We should get opacity from keyframe
      // begin value rather than from layer.
      if (_ui.view.layer.presentationLayer == nil) {
        styles[kOpacityStr] = [_keyframeParsedData.keyframeValues[@"opacity"] firstObject];
      } else {
        if (_ui.backgroundManager.opacityView) {
          styles[kOpacityStr] = [NSNumber
              numberWithFloat:_ui.backgroundManager.opacityView.layer.presentationLayer.opacity];
        } else {
          styles[kOpacityStr] = [NSNumber numberWithFloat:_ui.view.layer.presentationLayer.opacity];
        }
      }
    } else if ([key isEqualToString:kBackgroundColorStr]) {
      CGColorRef clearColor = [[UIColor clearColor] CGColor];
      CGColorRef viewPresentLayerColor =
          _ui.view.layer.presentationLayer ? _ui.view.layer.presentationLayer.backgroundColor : nil;
      CGColorRef viewLayerColor = _ui.view.layer ? _ui.view.layer.backgroundColor : nil;
      CALayer* bgPresentLayer = _ui.backgroundManager.backgroundLayer
                                    ? _ui.backgroundManager.backgroundLayer.presentationLayer
                                    : nil;
      CGColorRef bgPresentLayerColor = bgPresentLayer ? bgPresentLayer.backgroundColor : nil;
      CGColorRef bgLayerColor = _ui.backgroundManager.backgroundLayer
                                    ? _ui.backgroundManager.backgroundLayer.backgroundColor
                                    : nil;
      styles[kBackgroundColorStr] =
          viewPresentLayerColor
              ? (__bridge id)viewPresentLayerColor
              : (viewLayerColor ? (__bridge id)viewLayerColor : (__bridge id)clearColor);
      if (_ui.backgroundManager.backgroundLayer != nil) {
        styles[kExtraBackgroundColorStr] =
            bgPresentLayerColor
                ? (__bridge id)bgPresentLayerColor
                : (bgLayerColor ? (__bridge id)bgLayerColor : (__bridge id)clearColor);
      }
    }
  }
  return styles;
}

- (void)restoreLayerStyles:(NSDictionary*)styles {
  if (!styles) {
    return;
  }
  NSArray<NSString*>* keys = [_keyframeParsedData.keyframeValues allKeys];
  for (NSString* key in keys) {
    if (!styles[key] || [styles[key] isEqual:[NSNull null]]) {
      continue;
    }
    if ([key isEqualToString:kTransformStr]) {
      CATransform3D transform3D = CATransform3DIdentity;
      if ([styles[kTransformStr] isKindOfClass:[NSArray<LynxTransformRaw*> class]]) {
        transform3D = [LynxConverter toCATransform3D:styles[kTransformStr] ui:_ui];

      } else if ([styles[kTransformStr] isKindOfClass:[NSValue class]]) {
        transform3D = [styles[kTransformStr] CATransform3DValue];
      }
      _ui.view.layer.transform = transform3D;
      _ui.backgroundManager.transform = transform3D;
      if (_ui.backgroundManager.backgroundLayer != nil) {
        _ui.backgroundManager.backgroundLayer.transform = transform3D;
      }
      if (_ui.backgroundManager.borderLayer != nil) {
        _ui.backgroundManager.borderLayer.transform = transform3D;
      }
    } else if ([key isEqualToString:kOpacityStr] &&
               [styles[kOpacityStr] isKindOfClass:[NSNumber class]]) {
      _ui.view.layer.opacity = [styles[kOpacityStr] floatValue];
      _ui.backgroundManager.opacity = [styles[kOpacityStr] floatValue];
    } else if ([key isEqualToString:kBackgroundColorStr]) {
      _ui.view.layer.backgroundColor = (__bridge CGColorRef)styles[kBackgroundColorStr];
      if (_ui.backgroundManager.backgroundLayer != nil &&
          [styles objectForKey:kExtraBackgroundColorStr]) {
        _ui.backgroundManager.backgroundLayer.backgroundColor =
            (__bridge CGColorRef)styles[kExtraBackgroundColorStr];
      }
    }
  }
  [_ui.view setNeedsDisplay];
}

// state can only be changed by these five functions(pause, resume, cancel, run, finish).
- (void)pause:(LynxAnimationInfo*)info {
  NSAssert(info.playState == LynxAnimationPlayStatePaused, @"info.playState must be paused");
  NSAssert(_state == LynxKFAnimatorStateRunning, @"_state must be running");

  ++_instantAnimationRevision;
  _state = LynxKFAnimatorStatePaused;
  if (_platformPlayback.useUIKit) {
    _info = info;
    [self applyUIKitAnimation];
    return;
  }
  if (_typedKeyframesProvider != nil && (info.duration <= 0 || info.iterationCount <= 0)) {
    [_pauseTimeHelper recordPauseTime];
    _info = info;
    return;
  }
  if (_platformPlayback != nil) {
    // Freeze at logical time, including a pause transferred from New Animator.
    // No presentation-layer snapshot from the previous executor is required.
    for (NSString* key in _internalAnimators) {
      CAKeyframeAnimation* animator = _internalAnimators[key];
      animator.speed = 0;
      animator.beginTime = 0;
      animator.timeOffset = _platformPlayback.currentTime() - info.delay;
      [self addAnimationToLayer:key name:info.name animator:animator];
    }
    _info = info;
    return;
  }
  NSDictionary* layerStyles = [self recordPresentationLayerStyles];

  [self removeAllAnimationFromLayer:info];

  [self restoreLayerStyles:layerStyles];

  if (![self isAnimationExpired:info]) {
    [_pauseTimeHelper recordPauseTime];
  }
  _info = info;
}

- (void)resume:(LynxAnimationInfo*)info {
  NSAssert(info.playState == LynxAnimationPlayStateRunning, @"info.playState must be running");
  NSAssert(_state == LynxKFAnimatorStatePaused, @"_state must be paused");

  if (_platformPlayback.useUIKit) {
    _info = info;
    _state = LynxKFAnimatorStateRunning;
    [self scheduleUIKitAnimation];
    return;
  }
  if (_typedKeyframesProvider != nil && (info.duration <= 0 || info.iterationCount <= 0)) {
    _state = LynxKFAnimatorStateCanceled;
    [self applyAnimationInfo:info];
    return;
  }
  _state = LynxKFAnimatorStateRunning;
  NSArray<NSString*>* keys = [_internalAnimators allKeys];
  // transform's animator.beginTime must be earlier than transform.rotation.x's
  // animator.beginTime(=.=) So we sort keys here firstly to make transform ahead of
  // transform.rotation.x
  NSArray* sortedKeys = [keys sortedArrayUsingComparator:^NSComparisonResult(
                                  NSString* _Nonnull str1, NSString* _Nonnull str2) {
    return [str1 compare:str2 options:NSCaseInsensitiveSearch];
  }];

  CFTimeInterval pauseDuration = [_pauseTimeHelper getPauseDuration];
  if (_platformPlayback != nil) {
    _keyframeStartTime = [_ui.view.layer convertTime:CACurrentMediaTime() fromLayer:nil] -
                         _platformPlayback.currentTime();
  } else {
    _keyframeStartTime += pauseDuration;
  }

  LynxAnimationDelegate* delegate = [_delegate copy];
  for (NSString* key in sortedKeys) {
    CAKeyframeAnimation* animator = _internalAnimators[key];
    if (animator == nil) {
      continue;
    }
    animator.beginTime = _keyframeStartTime + info.delay;
    if (_platformPlayback != nil) {
      animator.speed = 1;
      animator.timeOffset = 0;
    }
    if (delegate) {
      // We only need set delegate to one animator.
      animator.delegate = delegate;
      delegate = nil;
    }
    [self addAnimationToLayer:key name:info.name animator:animator];
  }

  _info = info;
}

- (void)cancel {
  // A reset also clears a completed UIKit fill before the view can be reused.
  if (_state != LynxKFAnimatorStateRunning && _state != LynxKFAnimatorStatePaused &&
      ![self hasUIKitFill]) {
    return;
  }
  if (_platformPlayback == nil) {
    _elapsedTimeAtCancel = [self activeElapsedTime:_info];
  }
  ++_instantAnimationRevision;
  _state = LynxKFAnimatorStateCanceled;
  if (_platformPlayback.useUIKit || _uikitAnimator || _uikitAnimationTimer) {
    NSDictionary* styles = [self ownedUIKitStyles];
    [self stopUIKitAnimation];
    _uikitAnimationView = nil;
    [self restoreLayerStyles:styles];
  }
  [self stopObservingAnimation];
}

- (void)run {
  NSAssert(_state == LynxKFAnimatorStateIdle || _state == LynxKFAnimatorStateCanceled ||
               _state == LynxKFAnimatorStateCanceledLegacy,
           @"_state must be idle or canceled");
  _state = LynxKFAnimatorStateRunning;
  if (_animationObserver == nil) {
    _animationObserver = _ui.context.observer;
    [_animationObserver notifyAnimationStart];
  }
}

- (void)finish {
  NSAssert(_state == LynxKFAnimatorStateRunning || _state == LynxKFAnimatorStateIdle,
           @"_state must be running");
  [self removeAllAnimationFromLayer:_info];
  _internalAnimators = nil;
  if (!_uikitCovered) {
    [self applyFinalStyles];
  }
  _state = LynxKFAnimatorStateIdle;
  [self stopObservingAnimation];
  if (_platformPlayback.useUIKit && !_uikitCovered && ![self hasUIKitFill]) {
    [[_ui.animationManager activeAnimationForKey:[self uikitKey]] setUIKitCovered:NO];
  }
}

- (void)applyFinalStyles __attribute__((objc_direct)) {
  const BOOL removeFill = [LynxAnimationInfo isFillModeRemoved:_info];
  [self restoreLayerStyles:removeFill ? _propertyOriginValue : [self getForwardsFillStyles]];
  if (removeFill) {
    _uikitAnimationView = nil;
  } else if (_uikitAnimationView) {
    // The fill uses the original CSS values, which can differ by rounding.
    _uikitTransform = _uikitAnimationView.transform;
    _uikitOpacity = _uikitAnimationView.layer.opacity;
  }
}

// adding rotation keyframes algorithm:
// For all n rotations, we have moment[1], moment[2]...moment[n] and rotation[1],
// rotation[2]...rotation[n].(in order) We need to insert rotations if the differences between
// rotation[i] and rotation[i+1] is bigger than half a circle. delta moment = moment[i+1] -
// moment[i], delta rotaion = rotation[i+1] - rotation[i] delta n= ceil(delta rotaion / 3), delta n
// means (delta n - 1) rotation(s) needs to be added 3rad is a little smaller than PI, and make
// every part inserted smaller than PI. add moment = delta moment / delta n, add rotation = delta
// rotaion / delta n moment = moment[i] + add moment * k, rotation = rotaion[i] + add rotaion * k, 1
// <= k < delta n
void setRotationValues(CGFloat currentRotation, NSNumber* currentMoment, CGFloat previousRotation,
                       NSNumber* previousMoment, NSMutableArray<NSNumber*>* values,
                       NSMutableArray<NSNumber*>* moments) {
  if (previousMoment) {
    CGFloat deltaRotation = currentRotation - previousRotation;
    CGFloat deltaMoment = [currentMoment floatValue] - [previousMoment floatValue];
    NSInteger deltaN = ceil(ABS(deltaRotation / 3));
    deltaRotation = deltaRotation / deltaN;
    deltaMoment = deltaMoment / deltaN;
    for (int i = 1; i <= deltaN; ++i) {
      CGFloat iRotation = previousRotation + i * deltaRotation;
      CGFloat iMoment = [previousMoment floatValue] + i * deltaMoment;
      [values addObject:[NSNumber numberWithFloat:iRotation]];
      [moments addObject:[NSNumber numberWithFloat:iMoment]];
    }
  } else {
    [values addObject:[NSNumber numberWithFloat:currentRotation]];
    [moments addObject:currentMoment];
  }
}

// Shared by raw CSS parsing and typed keyframes construction.
static void AppendRotationKeyframe(LynxKeyframeParsedData* parsedData, NSString* key,
                                   NSNumber* time, BOOL hasRotation, CGFloat rotation,
                                   CGFloat* previousRotation, NSNumber** previousTime) {
  NSMutableArray<NSNumber*>* values = parsedData.keyframeValues[key];
  if (values == nil) {
    values = [[NSMutableArray alloc] init];
    parsedData.keyframeValues[key] = values;
  }
  NSMutableArray<NSNumber*>* keyTimes = parsedData.keyframeTimes[key];
  if (keyTimes == nil) {
    keyTimes = [[NSMutableArray alloc] init];
    parsedData.keyframeTimes[key] = keyTimes;
  }

  const CGFloat value = hasRotation ? rotation : 0;
  if (!hasRotation || (*previousTime != nil && value == *previousRotation)) {
    // Keep constant and identity frames at their declared offsets as well.
    [values addObject:@(value)];
    [keyTimes addObject:time];
  } else {
    setRotationValues(value, time, *previousRotation, *previousTime, values, keyTimes);
  }
  *previousRotation = value;
  *previousTime = time;
  if (time.doubleValue == 0.0) {
    parsedData.beginStyles[key] = @(value);
  } else if (time.doubleValue == 1.0) {
    parsedData.endStyles[key] = @(value);
  }
}

+ (nullable LynxKeyframeParsedData*)buildParsedTransformKeyframes:
                                        (NSArray<NSArray<LynxTransformRaw*>*>*)keyframes
                                                            times:(NSArray<NSNumber*>*)times
                                                               ui:(LynxUI*)ui {
  return [self buildParsedTransformKeyframes:keyframes times:times ui:ui useUIKit:NO];
}

+ (nullable LynxKeyframeParsedData*)buildParsedTransformKeyframes:
                                        (NSArray<NSArray<LynxTransformRaw*>*>*)keyframes
                                                            times:(NSArray<NSNumber*>*)times
                                                               ui:(LynxUI*)ui
                                                         useUIKit:(BOOL)useUIKit {
  if (keyframes.count < 2 || keyframes.count != times.count || ui == nil) {
    return nil;
  }

  LynxKeyframeParsedData* parsedData = [[LynxKeyframeParsedData alloc] init];
  NSMutableArray* transformValues = [[NSMutableArray alloc] init];
  NSMutableArray<NSNumber*>* transformTimes = [[NSMutableArray alloc] init];

  NSMutableArray* rotations = useUIKit ? [NSMutableArray arrayWithCapacity:keyframes.count] : nil;
  BOOL performRotateZInMatrix = !useUIKit;
  CGFloat lastRotateZ = 0;
  for (NSArray<LynxTransformRaw*>* transformRaw in (useUIKit ? nil : keyframes)) {
    CGFloat rotateZ = [LynxTransformRaw getRotateZRad:transformRaw];
    if (fabs(rotateZ - lastRotateZ) >= M_PI) {
      performRotateZInMatrix = NO;
      break;
    }
    lastRotateZ = rotateZ;
  }

  CGFloat previousRotationX = 0;
  CGFloat previousRotationY = 0;
  CGFloat previousRotationZ = 0;
  NSNumber* previousRotationXTime = nil;
  NSNumber* previousRotationYTime = nil;
  NSNumber* previousRotationZTime = nil;

  for (NSUInteger index = 0; index < keyframes.count; ++index) {
    NSArray<LynxTransformRaw*>* transformRaw = keyframes[index];
    NSNumber* time = times[index];
    char rotationType = LynxTransformRotationNone;
    CGFloat rotationX = 0;
    CGFloat rotationY = 0;
    CGFloat rotationZ = 0;
    CATransform3D transformWithoutRotate = CATransform3DIdentity;
    CATransform3D transformWithoutRotateXY = CATransform3DIdentity;
    [LynxConverter toCATransform3D:transformRaw
                                ui:ui
                          newFrame:ui.updatedFrame
            transformWithoutRotate:&transformWithoutRotate
          transformWithoutRotateXY:&transformWithoutRotateXY
                      rotationType:&rotationType
                         rotationX:&rotationX
                         rotationY:&rotationY
                         rotationZ:&rotationZ];

    CATransform3D matrix =
        performRotateZInMatrix ? transformWithoutRotateXY : transformWithoutRotate;
    [transformValues addObject:[NSValue valueWithCATransform3D:matrix]];
    [transformTimes addObject:time];
    if (time.doubleValue == 0.0) {
      parsedData.beginStyles[kTransformStr] =
          transformRaw.count > 0 ? transformRaw : [NSValue valueWithCATransform3D:matrix];
    } else if (time.doubleValue == 1.0) {
      parsedData.endStyles[kTransformStr] =
          transformRaw.count > 0 ? transformRaw : [NSValue valueWithCATransform3D:matrix];
    }

    if (useUIKit) {
      // UIKit splits long arcs at playback time. Keep one angle per declared frame.
      [rotations addObject:@(rotationZ)];
      continue;
    }
    AppendRotationKeyframe(parsedData, kTransformRotationXStr, time,
                           rotationType & LynxTransformRotationX, rotationX, &previousRotationX,
                           &previousRotationXTime);
    AppendRotationKeyframe(parsedData, kTransformRotationYStr, time,
                           rotationType & LynxTransformRotationY, rotationY, &previousRotationY,
                           &previousRotationYTime);
    if (!performRotateZInMatrix) {
      AppendRotationKeyframe(parsedData, kTransformRotationZStr, time,
                             rotationType & LynxTransformRotationZ, rotationZ, &previousRotationZ,
                             &previousRotationZTime);
    }
  }

  if (useUIKit) {
    parsedData.keyframeValues[kTransformRotationZStr] = rotations;
  }
  parsedData.keyframeValues[kTransformStr] = transformValues;
  parsedData.keyframeTimes[kTransformStr] = transformTimes;
  for (NSArray<LynxTransformRaw*>* transformRaw in keyframes) {
    if ([LynxTransformRaw hasPercent:transformRaw]) {
      parsedData.isPercentTransform = YES;
      break;
    }
  }
  return parsedData;
}

- (void)prepareKFValuesAndTimesContainer:(NSString*)key {
  if ([_keyframeParsedData.keyframeValues objectForKey:key] == nil) {
    _keyframeParsedData.keyframeValues[key] = [[NSMutableArray alloc] init];
  }
  if ([_keyframeParsedData.keyframeTimes objectForKey:key] == nil) {
    _keyframeParsedData.keyframeTimes[key] = [[NSMutableArray alloc] init];
  }
}

// TODO: ugly code, will remove in release/2.2
- (BOOL)shouldPerformRotateZInMatrix:(LynxAnimationInfo*)info {
  LynxKeyframes* keyframes = [_ui.context.keyframesDict objectForKey:info.name];
  NSArray<NSString*>* moments = [keyframes.styles allKeys];
  moments = [moments sortedArrayUsingComparator:^(NSString* number1, NSString* number2) {
    return [number1 floatValue] > [number2 floatValue] ? NSOrderedDescending : NSOrderedAscending;
  }];
  NSEnumerator* momentsEnumerator = [LynxAnimationInfo isDirectionReverse:info]
                                        ? [moments reverseObjectEnumerator]
                                        : [moments objectEnumerator];
  NSNumber* currentMoment = nil;
  NSString* currentMomentStr = nil;
  __block CGFloat lastRotateZRad = 0;
  __block CGFloat newRotateZRad = 0;
  while (currentMomentStr = [momentsEnumerator nextObject]) {
    NSDictionary* currentStyle = [keyframes.styles objectForKey:currentMomentStr];
    currentMoment = [NSNumber numberWithFloat:[currentMomentStr floatValue]];

    // calc reverse currentMoment if direction is reversed
    if ([LynxAnimationInfo isDirectionReverse:info]) {
      currentMoment = [NSNumber numberWithFloat:1.0f - [currentMoment floatValue]];
    }

    [currentStyle enumerateKeysAndObjectsUsingBlock:^(id key, id obj, BOOL* stop) {
      if ([key isEqualToString:kTransformStr]) {
        NSArray<LynxTransformRaw*>* transformRawArr = [LynxTransformRaw toTransformRaw:obj];
        newRotateZRad = [LynxTransformRaw getRotateZRad:transformRawArr];
        *stop = YES;
      }
    }];
    if (newRotateZRad - lastRotateZRad >= M_PI) {
      return NO;
    }
    lastRotateZRad = newRotateZRad;
  }
  return YES;
}

- (void)parseKeyframes:(LynxAnimationInfo*)info {
  _keyframeParsedData = [[LynxKeyframeParsedData alloc] init];
  LynxKeyframes* keyframes = [_ui.context.keyframesDict objectForKey:info.name];
  NSArray<NSString*>* moments = [keyframes.styles allKeys];
  moments = [moments sortedArrayUsingComparator:^(NSString* number1, NSString* number2) {
    return [number1 floatValue] > [number2 floatValue] ? NSOrderedDescending : NSOrderedAscending;
  }];
  NSEnumerator* momentsEnumerator = [LynxAnimationInfo isDirectionReverse:info]
                                        ? [moments reverseObjectEnumerator]
                                        : [moments objectEnumerator];

  // rotation is different, previous status needs recording.
  __block char rotationType = LynxTransformRotationNone;
  __block CGFloat currentRotationX = 0;
  __block CGFloat currentRotationY = 0;
  __block CGFloat currentRotationZ = 0;
  __block CGFloat previousRotationXValue = 0;
  __block CGFloat previousRotationYValue = 0;
  __block CGFloat previousRotationZValue = 0;
  __block NSNumber* previousRotationXKeyTimes = nil;
  __block NSNumber* previousRotationYKeyTimes = nil;
  __block NSNumber* previousRotationZKeyTimes = nil;

  BOOL performRotateZInMatrix = [self shouldPerformRotateZInMatrix:info];

  NSNumber* currentMoment = nil;
  NSString* currentMomentStr = nil;
  while (currentMomentStr = [momentsEnumerator nextObject]) {
    NSDictionary* currentStyle = [keyframes.styles objectForKey:currentMomentStr];
    currentMoment = [NSNumber numberWithFloat:[currentMomentStr floatValue]];

    // calc reverse currentMoment if direction is reversed
    if ([LynxAnimationInfo isDirectionReverse:info]) {
      currentMoment = [NSNumber numberWithFloat:1.0f - [currentMoment floatValue]];
    }

    [currentStyle enumerateKeysAndObjectsUsingBlock:^(id key, id obj, BOOL* stop) {
      if ([key isEqualToString:kTransformStr]) {
        NSArray<LynxTransformRaw*>* transformRawArr = [LynxTransformRaw toTransformRaw:obj];
        if (transformRawArr != nil && [LynxTransformRaw hasPercent:transformRawArr]) {
          _keyframeParsedData.isPercentTransform = YES;
        }
        CATransform3D transformWithoutRotate = CATransform3DIdentity;
        CATransform3D transformWithoutRotateXY = CATransform3DIdentity;
        [LynxConverter toCATransform3D:transformRawArr
                                    ui:_ui
                              newFrame:_ui.updatedFrame
                transformWithoutRotate:&transformWithoutRotate
              transformWithoutRotateXY:&transformWithoutRotateXY
                          rotationType:&rotationType
                             rotationX:&currentRotationX
                             rotationY:&currentRotationY
                             rotationZ:&currentRotationZ];

        CATransform3D newTransformMatrix =
            performRotateZInMatrix ? transformWithoutRotateXY : transformWithoutRotate;

        [self prepareKFValuesAndTimesContainer:kTransformStr];
        [_keyframeParsedData.keyframeValues[kTransformStr]
            addObject:[NSValue valueWithCATransform3D:newTransformMatrix]];
        [_keyframeParsedData.keyframeTimes[kTransformStr] addObject:currentMoment];
        if ([currentMoment floatValue] == 0.0f) {
          _keyframeParsedData.beginStyles[kTransformStr] = transformRawArr;
        } else if ([currentMoment floatValue] == 1.0f) {
          _keyframeParsedData.endStyles[kTransformStr] = transformRawArr;
        }

        AppendRotationKeyframe(_keyframeParsedData, kTransformRotationXStr, currentMoment,
                               rotationType & LynxTransformRotationX, currentRotationX,
                               &previousRotationXValue, &previousRotationXKeyTimes);
        AppendRotationKeyframe(_keyframeParsedData, kTransformRotationYStr, currentMoment,
                               rotationType & LynxTransformRotationY, currentRotationY,
                               &previousRotationYValue, &previousRotationYKeyTimes);
        if (!performRotateZInMatrix) {
          AppendRotationKeyframe(_keyframeParsedData, kTransformRotationZStr, currentMoment,
                                 rotationType & LynxTransformRotationZ, currentRotationZ,
                                 &previousRotationZValue, &previousRotationZKeyTimes);
        }
      } else if ([key isEqualToString:kOpacityStr]) {
        [self prepareKFValuesAndTimesContainer:kOpacityStr];
        NSNumber* opacity = [NSNumber numberWithFloat:[LynxConverter toCGFloat:obj]];
        [_keyframeParsedData.keyframeValues[kOpacityStr] addObject:opacity];
        [_keyframeParsedData.keyframeTimes[kOpacityStr] addObject:currentMoment];
        if ([currentMoment floatValue] == 0.0f) {
          _keyframeParsedData.beginStyles[kOpacityStr] = opacity;
        } else if ([currentMoment floatValue] == 1.0f) {
          _keyframeParsedData.endStyles[kOpacityStr] = opacity;
        }

      } else if ([key isEqualToString:@"background-color"]) {
        [self prepareKFValuesAndTimesContainer:kBackgroundColorStr];
        id color = (id)[LynxConverter toUIColor:obj].CGColor;
        [_keyframeParsedData.keyframeValues[kBackgroundColorStr] addObject:color];
        [_keyframeParsedData.keyframeTimes[kBackgroundColorStr] addObject:currentMoment];
        if ([currentMoment floatValue] == 0.0f) {
          _keyframeParsedData.beginStyles[kBackgroundColorStr] = color;
        } else if ([currentMoment floatValue] == 1.0f) {
          _keyframeParsedData.endStyles[kBackgroundColorStr] = color;
        }
      }
    }];
  }

  // Just need to recode origin value once.
  // Must record layer state here, because we may need the layer origin state as start and end
  // value.
  if (_propertyOriginValue == nil) {
    _propertyOriginValue = [self recordLayerStyles];
  }

  NSArray<NSString*>* keys = [_keyframeParsedData.keyframeTimes allKeys];
  for (NSString* key in keys) {
    if (![_propertyOriginValue objectForKey:key] ||
        [[_propertyOriginValue objectForKey:key] isEqual:[NSNull null]]) {
      continue;
    }
    id origin_value = _propertyOriginValue[key];
    if ([key isEqualToString:kTransformStr] &&
        [origin_value isKindOfClass:[NSArray<LynxTransformRaw*> class]]) {
      origin_value = [NSValue valueWithCATransform3D:[LynxConverter toCATransform3D:origin_value
                                                                                 ui:_ui]];
    }
    if (![_keyframeParsedData.beginStyles objectForKey:key]) {
      [_keyframeParsedData.keyframeValues[key] insertObject:origin_value atIndex:0];
      [_keyframeParsedData.keyframeTimes[key] insertObject:[NSNumber numberWithFloat:0.0f]
                                                   atIndex:0];
      _keyframeParsedData.beginStyles[key] = origin_value;
    }
    if (![_keyframeParsedData.endStyles objectForKey:key]) {
      [_keyframeParsedData.keyframeValues[key] addObject:origin_value];
      [_keyframeParsedData.keyframeTimes[key] addObject:[NSNumber numberWithFloat:1.0f]];
      _keyframeParsedData.endStyles[key] = origin_value;
    }
  }
}

- (void)applyAnimationInfo:(LynxAnimationInfo*)info {
  NSAssert(_state == LynxKFAnimatorStateIdle || _state == LynxKFAnimatorStateCanceled ||
               _state == LynxKFAnimatorStateCanceledLegacy,
           @"_state must be idle or canceled when call applyAnimationInfo()");

  if (info == nil) {
    return;
  }

  BOOL firstTimeApplied = (_keyframeStartTime == kTimeNotInit);

  // If the state is `canceled`, clear all old animators firstly.
  if (_state == LynxKFAnimatorStateCanceled) {
    [self removeAllAnimationFromLayer:_info];
    _internalAnimators = nil;
  }

  if (_keyframeParsedData == nil || [self shouldReInitTransform]) {
    if (_typedKeyframesProvider != nil) {
      _keyframeParsedData = _typedKeyframesProvider(_ui);
      if (_keyframeParsedData == nil) {
        return;
      }
    } else {
      [self parseKeyframes:info];
    }
  }

  // We will use '_keyframeStartTime' to get play time later, so should update '_keyframeStartTime'
  // ahead here.
  if (_platformPlayback != nil) {
    _keyframeStartTime = [_ui.view.layer convertTime:CACurrentMediaTime() fromLayer:nil] -
                         _platformPlayback.currentTime();
  } else if (_keyframeStartTime != kTimeNotInit &&
             info.playState == LynxAnimationPlayStateRunning) {
    _keyframeStartTime += [_pauseTimeHelper getPauseDuration];
  }

  if (_typedKeyframesProvider != nil && (info.duration <= 0 || info.iterationCount <= 0)) {
    [self applyInstantAnimation:info];
    return;
  }

  if (_platformPlayback.useUIKit) {
    _info = info;
    [self run];
    if ([self isAnimationExpired:info]) {
      [self applyUIKitAnimation];
    } else if (info.playState == LynxAnimationPlayStatePaused) {
      [self pause:info];
    } else if (_platformPlayback.initialTranslation) {
      [self applyUIKitAnimation];
    } else {
      [self scheduleUIKitAnimation];
    }
    return;
  }

  _internalAnimators = [[NSMutableDictionary alloc] init];
  NSArray<NSString*>* keys = _keyframeParsedData.keyframeValues.allKeys;
  // transform's animator.beginTime must be earlier than transform.rotation.x's
  // animator.beginTime(=.=) So we sort keys here firstly to make transform ahead of
  // transform.rotation.x
  NSArray* sortedKeys = [keys sortedArrayUsingComparator:^NSComparisonResult(
                                  NSString* _Nonnull str1, NSString* _Nonnull str2) {
    return [str1 compare:str2 options:NSCaseInsensitiveSearch];
  }];

  LynxAnimationDelegate* delegate = [_delegate copy];
  for (NSString* key in sortedKeys) {
    CAKeyframeAnimation* animator = [CAKeyframeAnimation animationWithKeyPath:key];
    animator.duration = info.duration;
    NSArray<CAMediaTimingFunction*>* timingFunctions =
        _keyframeParsedData.timingFunctionsByKeyPath[key];
    // A single CSS interval can cover several native rotation samples.
    animator.timingFunction =
        timingFunctions.count == 1 ? timingFunctions.firstObject : info.timingFunction;
    if (timingFunctions.count > 1) {
      animator.timingFunctions = timingFunctions;
    }
    animator.repeatCount =
        ([LynxAnimationInfo isDirectionAlternate:info] ? (info.iterationCount / 2)
                                                       : info.iterationCount);
    animator.fillMode = info.fillMode;
    animator.removedOnCompletion = NO;

    // mKeyframeStartTime only need to be updated once.
    if (_keyframeStartTime == kTimeNotInit) {
      _keyframeStartTime = [self.ui.view.layer convertTime:getSyncedTimestamp() fromLayer:nil];
    }

    animator.beginTime = _keyframeStartTime + info.delay;

    animator.autoreverses = [LynxAnimationInfo isDirectionAlternate:info];
    if (delegate) {
      // We only need set delegate to one animator.
      animator.delegate = delegate;
      delegate = nil;
    }
    animator.values = _keyframeParsedData.keyframeValues[key];
    animator.keyTimes = _keyframeParsedData.keyframeTimes[key];
    LynxApplyHighFrameRateHint(animator, _ui.context.prefersHighFrameRateForPlatformAnimations);
    if (_platformAnimationGeneration != 0) {
      [animator setValue:@(_platformAnimationGeneration) forKey:kPlatformAnimationGenerationKey];
    }

    [self addAnimationToLayer:key name:info.name animator:animator];
    _internalAnimators[key] = animator;
  }

  if (![self isAnimationExpired:info]) {
    // Legacy reports start on apply; routed effects wait for CA's actual start.
    if (_state == LynxKFAnimatorStateIdle && _platformPlayback == nil) {
      [self sendStartEvent:info];
    }

    // Change animator state
    [self run];
    if (info.playState == LynxAnimationPlayStatePaused) {
      // If the initial play state is paused, we should post the pause task to next runloop in order
      // to getting correct styles from presentation layer.
      if (firstTimeApplied && _platformPlayback == nil) {
        __weak LynxKeyframeAnimator* weakSelf = self;
        const uint32_t generation = _platformAnimationGeneration;
        dispatch_async(dispatch_get_main_queue(), ^{
          __strong LynxKeyframeAnimator* strongSelf = weakSelf;
          if (strongSelf.platformAnimationGeneration == generation &&
              strongSelf.state == LynxKFAnimatorStateRunning &&
              strongSelf.info.playState == LynxAnimationPlayStatePaused) {
            [strongSelf pause:strongSelf.info];
          }
        });
      } else {
        [self pause:info];
      }
    }
  } else if (_platformPlayback != nil) {
    // The logical animation can already be finished when the UI receives a
    // handoff. Apply its updated fill without restarting native playback.
    _info = info;
    [self sendStartEvent:info];
    [self run];
    [self finish];
    [self sendEndEvent:info finished:YES];
  } else {
    // Special case in iOS. IOS may cancel animation sometimes, so we should try to resume animation
    // even if animation is expired when _autoResumeAnimation is enabled.
    if (_autoResumeAnimation && _state == LynxKFAnimatorStateCanceled) {
      [self run];
    }
  }

  _info = info;
}

// CAAnimation treats a zero duration as a default duration. Complete the
// typed effect explicitly instead, retaining delay, fill and pause semantics.
- (void)applyInstantAnimation:(LynxAnimationInfo*)info {
  const BOOL firstTime = _keyframeStartTime == kTimeNotInit;
  const BOOL alreadyFinished = _platformPlayback == nil && !firstTime &&
                               _state == LynxKFAnimatorStateIdle && [self isAnimationExpired:info];
  const CFTimeInterval now = [_ui.view.layer
      convertTime:(_platformPlayback != nil ? CACurrentMediaTime() : getSyncedTimestamp())
        fromLayer:nil];
  if (firstTime) {
    _keyframeStartTime = now;
  }
  _info = info;
  [self run];
  if (alreadyFinished) {
    // Reordering an effect may update its fill, but must not emit another end.
    [self finish];
    return;
  }
  if (firstTime && _platformPlayback == nil) {
    [self sendStartEvent:info];
  }
  if (_platformPlayback != nil && [self isAnimationExpired:info]) {
    // Apply completed fill even when the handoff arrives paused.
    [self sendStartEvent:info];
    [self finish];
    [self sendEndEvent:info finished:YES];
    return;
  }
  if ([info.fillMode isEqualToString:kCAFillModeBackwards] ||
      [info.fillMode isEqualToString:kCAFillModeBoth]) {
    [self restoreLayerStyles:[LynxAnimationInfo isDirectionReverse:info]
                                 ? _keyframeParsedData.endStyles
                                 : _keyframeParsedData.beginStyles];
  } else {
    [self restoreLayerStyles:_propertyOriginValue];
  }
  if (info.playState == LynxAnimationPlayStatePaused) {
    [self pause:info];
    return;
  }
  const uint64_t revision = ++_instantAnimationRevision;
  const uint32_t generation = _platformAnimationGeneration;
  const double remainingDelay = MAX(0, _keyframeStartTime + info.delay - now);
  __weak LynxKeyframeAnimator* weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(remainingDelay * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   __strong LynxKeyframeAnimator* strongSelf = weakSelf;
                   if (strongSelf == nil || strongSelf->_instantAnimationRevision != revision ||
                       strongSelf.platformAnimationGeneration != generation ||
                       strongSelf.state != LynxKFAnimatorStateRunning ||
                       (strongSelf.platformPlayback != nil &&
                        !strongSelf.platformPlayback.isCurrentExecutor())) {
                     return;
                   }
                   if (strongSelf.platformPlayback != nil) {
                     [strongSelf sendStartEvent:info];
                   }
                   [strongSelf finish];
                   [strongSelf sendEndEvent:info finished:YES];
                 });
}

- (void)addAnimationToLayer:(NSString*)key
                       name:(NSString*)name
                   animator:(CAKeyframeAnimation*)animator {
  [_ui.animationManager cancelUIKitAnimationForKey:key];
  if ([key isEqualToString:kOpacityStr]) {
    [self addOpacityAnimationToLayer:key name:name animator:animator];
    return;
  }
  // If two keyframes which have same property be applyed to a layer, we should give them a unique
  // key in layer. Otherwise they will be overwritten.
  NSString* animationUniqueKey = [key stringByAppendingString:name];

  [_ui.view.layer addAnimation:animator forKey:animationUniqueKey];

  // backgroundColor animation not need to be added to borderLayer and backgroundLayer. Otherwise
  // color animation will overflow out of border radius when the border radius is
  // complex(background's context is image).
  CAKeyframeAnimation* bgAnimator = [animator mutableCopy];
  if (![key isEqualToString:kBackgroundColorStr]) {
    // Animator in backgroundLayer and borderLayer do not need delegate.
    bgAnimator.delegate = nil;
    if (_ui.backgroundManager.backgroundLayer != nil) {
      [_ui.backgroundManager.backgroundLayer addAnimation:bgAnimator forKey:animationUniqueKey];
    }
    if (_ui.backgroundManager.borderLayer != nil) {
      [_ui.backgroundManager.borderLayer addAnimation:bgAnimator forKey:animationUniqueKey];
    }
  }
}

- (void)addOpacityAnimationToLayer:(NSString*)key
                              name:(NSString*)name
                          animator:(CAKeyframeAnimation*)animator {
  NSString* animationUniqueKey = [key stringByAppendingString:name];
  if (_ui.backgroundManager.opacityView) {
    // overlap rendering
    [_ui.backgroundManager.opacityView.layer addAnimation:animator forKey:animationUniqueKey];
  } else {
    // add animation for each layer
    [_ui.view.layer addAnimation:animator forKey:animationUniqueKey];
    CAKeyframeAnimation* bgAnimator = [animator mutableCopy];
    bgAnimator.delegate = nil;
    [_ui.backgroundManager addAnimation:bgAnimator forKey:animationUniqueKey];
  }
}

- (void)removeAllAnimationFromLayer:(LynxAnimationInfo*)info {
  if (_platformPlayback.useUIKit || _uikitAnimator || _uikitAnimationTimer) {
    [self stopUIKitAnimation];
  }
  if (info == nil) {
    return;
  }
  NSArray<NSString*>* keys = [_internalAnimators allKeys];
  for (NSString* key in keys) {
    // Remove action from internal not need to invoke delegate's didStop callback.
    ((LynxAnimationDelegate*)_internalAnimators[key].delegate).didStop = nil;
    NSString* animationUniqueKey = [key stringByAppendingString:info.name];
    [self.ui.view.layer removeAnimationForKey:animationUniqueKey];
    [_ui.backgroundManager removeAnimationForKey:animationUniqueKey];
    if ([key isEqualToString:kOpacityStr] && _ui.backgroundManager.opacityView) {
      [_ui.backgroundManager.opacityView.layer removeAnimationForKey:animationUniqueKey];
    }
  }
}

@end

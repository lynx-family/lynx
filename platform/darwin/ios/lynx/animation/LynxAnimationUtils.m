// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxAnimationInfo.h>
#import <Lynx/LynxAnimationUtils.h>

#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxConverter+Transform.h>
#import <Lynx/LynxEnv.h>
#import <LynxEnv+Internal.h>
#import "LynxAnimationUtils+Private.h"

BOOL LynxIsScaleThenTranslate(NSArray<LynxTransformRaw*>* raw, LynxUI* ui) {
  if (raw.count == 0) {
    return YES;
  }
  int first = raw.firstObject.type;
  if (first != LynxTransformTypeScale && first != LynxTransformTypeScaleX &&
      first != LynxTransformTypeScaleY) {
    return NO;
  }
  if (ui.perspective || (!ui.enableNewTransformOrigin &&
                         ![LynxConverter isDefaultTransformOrigin:ui.transformOriginRaw])) {
    return NO;
  }
  int second = raw.lastObject.type;
  return raw.count == 1 ||
         (raw.count == 2 &&
          (second == LynxTransformTypeTranslate || second == LynxTransformTypeTranslateX ||
           second == LynxTransformTypeTranslateY || second == LynxTransformTypeTranslate3d));
}

// A single matrix track interpolates the products at the endpoints. Let CA interpolate
// each operand first, then concatenate the local translation onto the animated scale.
CAAnimationGroup* LynxScaleTranslationGroup(NSArray<NSValue*>* values, NSArray<NSNumber*>* times,
                                            NSArray<CAMediaTimingFunction*>* functions,
                                            CFTimeInterval duration) {
  BOOL needsProduct = NO;
  CATransform3D previous = CATransform3DIdentity;
  for (NSUInteger i = 0; i < values.count; ++i) {
    CATransform3D m = values[i].CATransform3DValue;
    if (m.m11 <= 0 || m.m22 <= 0 || !CATransform3DIsAffine(m) || m.m12 || m.m21) {
      return nil;
    }
    if (i > 0) {
      needsProduct |= (m.m11 != previous.m11 && m.m41 / m.m11 != previous.m41 / previous.m11) ||
                      (m.m22 != previous.m22 && m.m42 / m.m22 != previous.m42 / previous.m22);
    }
    previous = m;
  }
  if (!needsProduct) {
    return nil;
  }
  NSMutableArray* scales = [NSMutableArray arrayWithCapacity:values.count];
  NSMutableArray* translations = [NSMutableArray arrayWithCapacity:values.count];
  for (NSValue* value in values) {
    CATransform3D m = value.CATransform3DValue;
    [scales addObject:[NSValue valueWithCATransform3D:CATransform3DMakeScale(m.m11, m.m22, 1)]];
    [translations addObject:[NSValue valueWithCATransform3D:CATransform3DMakeTranslation(
                                                                m.m41 / m.m11, m.m42 / m.m22, 0)]];
  }
  CAKeyframeAnimation* scale = [CAKeyframeAnimation animationWithKeyPath:@"transform"];
  scale.duration = duration;
  scale.keyTimes = times;
  scale.timingFunctions = functions;
  CAKeyframeAnimation* translation = [scale copy];
  scale.values = scales;
  translation.values = translations;
  translation.additive = YES;
  CAAnimationGroup* group = [CAAnimationGroup animation];
  group.animations = @[ scale, translation ];
  return group;
}

void LynxApplyHighFrameRateHint(CAAnimation* animation, BOOL enabled) {
  if (!enabled) {
    return;
  }
  if (@available(iOS 15.0, tvOS 15.0, *)) {
    CAFrameRateRange range = CAFrameRateRangeMake(120, 120, 120);
    animation.preferredFrameRateRange = range;
    // Give the animations inside the group the same hint before it is added to the layer.
    if ([animation isKindOfClass:[CAAnimationGroup class]]) {
      for (CAAnimation* child in ((CAAnimationGroup*)animation).animations) {
        child.preferredFrameRateRange = range;
      }
    }
  }
}

@implementation LynxAnimationUtils

const NSString* const DUP_ANI_PREFIX = @"DUP-";
const NSString* const DUP_CONTENT_ANI_PREFIX = @"DUP-CONTENT-";
const NSString* const kAnimationEventStart = @"animationstart";
const NSString* const kAnimationEventEnd = @"animationend";
const NSString* const kAnimationEventCancel = @"animationcancel";

+ (CABasicAnimation*)createBasicAnimation:(NSString*)path
                                     from:(id)fromValue
                                       to:(id)toValue
                                     info:(LynxAnimationInfo*)info {
  CABasicAnimation* c = [CABasicAnimation animationWithKeyPath:path];
  c.fromValue = fromValue;
  c.toValue = toValue;
  c.timingFunction = info.timingFunction;
  return c;
}

+ (void)applyAnimationProperties:(CAAnimation*)animation
                        withInfo:(LynxAnimationInfo*)info
                        forLayer:(CALayer*)layer {
  animation.duration = info.duration;
  [animation setBeginTime:[layer convertTime:getSyncedTimestamp() fromLayer:nil] + info.delay];
  [animation setRepeatCount:1];
  [animation setRemovedOnCompletion:NO];
  // Transition is a special keyframe animation.
  // We need to make sure that the fillmode of the transition animation is both, otherwise the
  // animation will be weird when its delay is not zero.
  [animation setFillMode:kCAFillModeBoth];
}

+ (void)removeAnimation:(LynxUI*)ui withName:(NSString*)animationKey {
  [ui.view.layer removeAnimationForKey:animationKey];
  [ui.backgroundManager
      removeAnimationForKey:[NSString stringWithFormat:@"%@%@", DUP_ANI_PREFIX, animationKey]];
  [ui.backgroundManager
      removeAnimationForKey:[NSString
                                stringWithFormat:@"%@%@", DUP_CONTENT_ANI_PREFIX, animationKey]];
  if ([animationKey isEqualToString:[LynxConverter toLynxPropName:OPACITY]]) {
    if (ui.backgroundManager.opacityView) {
      [ui.backgroundManager.opacityView.layer removeAnimationForKey:animationKey];
    }
  }
}

+ (void)attachTo:(LynxUI*)ui animation:(CAAnimation*)animation forKey:(NSString*)animationName {
  CAAnimation* bgAnimation = [animation mutableCopy];

  // layer animation with callback
  [animation setValue:animationName forKey:@"animationName"];
  [ui.view.layer addAnimation:animation forKey:animationName];

  // ba animation with no callback
  bgAnimation.delegate = nil;
  NSString* bgName = [NSString stringWithFormat:@"%@%@", DUP_ANI_PREFIX, animationName];
  [bgAnimation setValue:bgName forKey:@"animationName"];
  [ui.backgroundManager addAnimation:bgAnimation forKey:bgName];
}

+ (void)attachOpacityTo:(LynxUI*)ui
              animation:(CAAnimation*)animation
                 forKey:(NSString*)animationName {
  [animation setValue:animationName forKey:@"animationName"];
  if (ui.backgroundManager.opacityView) {
    [ui.backgroundManager.opacityView.layer addAnimation:animation forKey:animationName];
  } else {
    [ui.view.layer addAnimation:animation forKey:@"animationName"];
  }
}

+ (void)addContentAnimationDelegateTo:(CABasicAnimation*)contentAnimation
                       forTargetLayer:(CALayer*)targetLayer
                          withContent:(UIImage*)content
                             withProp:(LynxAnimationProp)prop {
  __weak CALayer* weakLayer = targetLayer;
  contentAnimation.delegate = [LynxAnimationDelegate
      initWithDidStart:^(CAAnimation* animation) {
      }
      didStop:^(CAAnimation* animation, BOOL finished) {
        __strong CALayer* strongLayer = weakLayer;
        if (!strongLayer) {
          return;
        }
        // We should remove content animation from layer when animation end. Otherwise the content
        // animation on the layer will make background property invalid.
        [strongLayer
            removeAnimationForKey:[NSString stringWithFormat:@"%@%@", DUP_CONTENT_ANI_PREFIX,
                                                             [LynxConverter toLynxPropName:prop]]];
        strongLayer.contents = (id)content.CGImage;
      }];
}

+ (void)addPathAnimationDelegateTo:(CABasicAnimation*)pathAnimation
                    forTargetLayer:(CAShapeLayer*)targetLayer
                          withPath:(CGPathRef)path
                          withProp:(LynxAnimationProp)prop {
  __weak CAShapeLayer* weakLayer = targetLayer;
  pathAnimation.delegate = [LynxAnimationDelegate
      initWithDidStart:^(CAAnimation* animation) {
      }
      didStop:^(CAAnimation* animation, BOOL finished) {
        __strong CAShapeLayer* strongLayer = weakLayer;
        if (!strongLayer) {
          return;
        }
        // We should remove path animation from layer when animation end. Otherwise the path
        // animation on the layer will make border property invalid.
        [strongLayer
            removeAnimationForKey:[NSString stringWithFormat:@"%@%@", DUP_CONTENT_ANI_PREFIX,
                                                             [LynxConverter toLynxPropName:prop]]];
        strongLayer.path = path;
        CGPathRelease(path);
      }];
}

@end

#pragma mark - SyncedTimeHelper
CFTimeInterval getSyncedTimestamp(void) {
  if ([LynxEnv sharedInstance].enableAnimationSyncTimeOpt) {
    return [[OptimizedSyncedTimeHelper sharedInstance] getSyncedTime];
  }
  return [[SyncedTimeHelper sharedInstance] getSyncedTime];
}

@implementation SyncedTimeHelper {
  CADisplayLink* _displayLink;
  CFTimeInterval _syncedTimestamp;
}

+ (instancetype)sharedInstance {
  static SyncedTimeHelper* sharedInstance = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    sharedInstance = [[self alloc] init];
  });
  return sharedInstance;
}

- (instancetype)init {
  self = [super init];
  if (self) {
    _displayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(setSyncedTime:)];
    [_displayLink addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
    _syncedTimestamp = CACurrentMediaTime();
  }
  return self;
}

- (CFTimeInterval)getSyncedTime {
  return _syncedTimestamp;
}

- (void)setSyncedTime:(CADisplayLink*)link {
  _syncedTimestamp = CACurrentMediaTime();
}
@end

static const CFTimeInterval kInitTimestamp = 0.0f;

@implementation OptimizedSyncedTimeHelper {
  CADisplayLink* _displayLink;
  CFTimeInterval _syncedTimestamp;
}

+ (instancetype)sharedInstance {
  static OptimizedSyncedTimeHelper* sharedInstance = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    sharedInstance = [[self alloc] init];
  });
  return sharedInstance;
}

- (instancetype)init {
  self = [super init];
  if (self) {
    _displayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(clearSyncedTime:)];
    [_displayLink addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
    _displayLink.paused = true;
    _syncedTimestamp = kInitTimestamp;
  }
  return self;
}

- (CFTimeInterval)getSyncedTime {
  // If _syncedTimestamp is in its initial state, assign a value to it and request the next VSync.
  // In the next VSync callback, clear _syncedTimestamp. This way, all animations before the next
  // VSync will use the same synced timestamp.
  if (_syncedTimestamp == kInitTimestamp) {
    _syncedTimestamp = CACurrentMediaTime();
    _displayLink.paused = false;
  }
  return _syncedTimestamp;
}

- (void)clearSyncedTime:(CADisplayLink*)link {
  _syncedTimestamp = kInitTimestamp;
  _displayLink.paused = true;
}
@end

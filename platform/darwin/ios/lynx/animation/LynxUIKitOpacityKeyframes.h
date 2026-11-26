// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxKeyframeAnimator.h>

NS_ASSUME_NONNULL_BEGIN

/** @cond */
@class LynxUIKitOpacityKeyframes;

@interface LynxKeyframeAnimator (LynxUIKitOpacityPlayback)
- (BOOL)isCurrentOpacityPlayback:(LynxUIKitOpacityKeyframes*)playback forView:(UIView*)view;
- (void)opacityPlayback:(LynxUIKitOpacityKeyframes*)playback
     didFinishAnimation:(CAKeyframeAnimation*)animation
                   view:(nullable UIView*)view
               finished:(BOOL)finished;
@end

__attribute__((objc_direct_members))
@interface LynxUIKitOpacityKeyframes : NSObject
+ (BOOL)canAnimate:(CAKeyframeAnimation*)animation;
- (instancetype)initWithAnimation:(CAKeyframeAnimation*)animation
                             view:(UIView*)view
                   activeDuration:(NSTimeInterval)activeDuration
                underlyingOpacity:(CGFloat)underlyingOpacity
                            owner:(LynxKeyframeAnimator*)owner;
- (void)start;
- (void)stop;
- (void)setUnderlyingOpacity:(CGFloat)opacity;
- (NSNumber*)currentOpacity;
@end
// cspell:ignore endcond
/** @endcond */

NS_ASSUME_NONNULL_END

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxPlatformAnimation.h>

NS_ASSUME_NONNULL_BEGIN

/** @cond */
FOUNDATION_EXPORT void LynxSendKeyframeCancelEvent(LynxUI* _Nullable ui, NSString* name,
                                                   NSTimeInterval elapsedTime);

@interface LynxPlatformAnimationPlayback ()
@property(nonatomic, assign, direct) BOOL useUIKit;
@property(nonatomic, strong, nullable, direct) NSValue* initialTranslation;
@end

@interface LynxKeyframeAnimator ()
+ (nullable LynxKeyframeParsedData*)buildParsedTransformKeyframes:
                                        (NSArray<NSArray<LynxTransformRaw*>*>*)keyframes
                                                            times:(NSArray<NSNumber*>*)times
                                                               ui:(LynxUI*)ui
                                                         useUIKit:(BOOL)useUIKit
    __attribute__((objc_direct));
+ (nullable NSString*)UIKitRejectionReasonForUI:(LynxUI*)ui
                                      transform:(BOOL)transform __attribute__((objc_direct));
+ (CATransform3D)currentUIKitTransformForUI:(LynxUI*)ui __attribute__((objc_direct));
- (BOOL)hasKeyframesForKey:(NSString*)key __attribute__((objc_direct));
- (BOOL)hasUIKitAnimation __attribute__((objc_direct));
- (BOOL)hasEffectForKey:(NSString*)key __attribute__((objc_direct));
- (void)setUIKitCovered:(BOOL)covered __attribute__((objc_direct));
- (BOOL)ownsUIKitTransform __attribute__((objc_direct));
- (void)cancelUIKitAnimation __attribute__((objc_direct));
@end

@interface LynxKeyframeManager ()
- (nullable LynxKeyframeAnimator*)activeAnimationForKey:(NSString*)key __attribute__((objc_direct));
- (BOOL)canUpdateUIKitAnimation:(uint64_t)animationID __attribute__((objc_direct));
- (BOOL)isStaleUIKitAnimation:(uint64_t)animationID
                   generation:(uint32_t)generation __attribute__((objc_direct));
- (BOOL)hasAppliedUIKitTransform __attribute__((objc_direct));
- (void)cancelUIKitAnimation:(uint64_t)animationID __attribute__((objc_direct));
- (void)cancelUIKitAnimationForKey:(nullable NSString*)key __attribute__((objc_direct));
@end
// cspell:ignore endcond
/** @endcond */

NS_ASSUME_NONNULL_END

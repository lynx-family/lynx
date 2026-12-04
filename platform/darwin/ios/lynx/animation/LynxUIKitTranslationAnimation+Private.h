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
@end

@interface LynxKeyframeAnimator ()
+ (nullable NSString*)UIKitTranslationRejectionReasonForUI:(LynxUI*)ui __attribute__((objc_direct));
- (BOOL)hasActiveTransformKeyframes __attribute__((objc_direct));
- (BOOL)hasUIKitTranslation __attribute__((objc_direct));
- (BOOL)ownsUIKitTransform __attribute__((objc_direct));
- (void)cancelUIKitTranslation __attribute__((objc_direct));
@end

@interface LynxKeyframeManager ()
- (BOOL)canApplyUIKitTranslation:(uint64_t)animationID
                        isUpdate:(BOOL)isUpdate __attribute__((objc_direct));
- (BOOL)isStaleUIKitTranslation:(uint64_t)animationID
                     generation:(uint32_t)generation __attribute__((objc_direct));
- (BOOL)hasAppliedUIKitTranslation __attribute__((objc_direct));
- (void)cancelUIKitTranslation:(uint64_t)animationID __attribute__((objc_direct));
- (void)cancelUIKitTranslations __attribute__((objc_direct));
@end
// cspell:ignore endcond
/** @endcond */

NS_ASSUME_NONNULL_END

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxPlatformAnimation.h>

NS_ASSUME_NONNULL_BEGIN

/** @cond */
@interface LynxPlatformAnimationPlayback (UIKitTranslation)
@property(nonatomic, assign) BOOL useUIKit;
@end

@interface LynxKeyframeAnimator (UIKitTranslation)
+ (nullable NSString*)UIKitTranslationRejectionReasonForUI:(LynxUI*)ui;
- (BOOL)hasActiveTransformKeyframes;
- (BOOL)hasUIKitTranslation;
- (void)cancelUIKitTranslation;
@end

@interface LynxKeyframeManager (UIKitTranslation)
- (BOOL)canApplyUIKitTranslation:(uint64_t)animationID isUpdate:(BOOL)isUpdate;
- (BOOL)hasPlatformAnimation:(uint64_t)animationID;
- (BOOL)isStaleUIKitTranslation:(uint64_t)animationID generation:(uint32_t)generation;
- (void)cancelUIKitTranslation:(uint64_t)animationID;
- (void)cancelUIKitTranslations;
@end
// cspell:ignore endcond
/** @endcond */

NS_ASSUME_NONNULL_END

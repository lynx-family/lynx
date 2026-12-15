// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <QuartzCore/QuartzCore.h>

@class LynxTransformRaw, LynxUI;

/** @cond */
CF_EXTERN_C_BEGIN
__attribute__((visibility("hidden"))) CAAnimationGroup* _Nullable LynxTransformAnimation(
    NSArray<NSArray<LynxTransformRaw*>*>* _Nonnull frames, NSArray<NSNumber*>* _Nullable times,
    LynxUI* _Nonnull ui, double duration, CGRect startFrame, CALayer* _Nullable presentation);
CF_EXTERN_C_END
__attribute__((visibility("hidden"))) void LynxApplyHighFrameRateHint(
    CAAnimation* _Nullable animation, BOOL enabled);
// cspell:ignore endcond
/** @endcond */

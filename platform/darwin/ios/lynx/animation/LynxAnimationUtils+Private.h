// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <QuartzCore/QuartzCore.h>

@class LynxTransformRaw;
@class LynxUI;

/** @cond */
__attribute__((visibility("hidden"))) BOOL LynxIsScaleThenTranslate(
    NSArray<LynxTransformRaw*>* _Nullable raw, LynxUI* _Nonnull ui);
__attribute__((visibility("hidden"))) CAAnimationGroup* _Nullable LynxScaleTranslationGroup(
    NSArray<NSValue*>* _Nonnull values, NSArray<NSNumber*>* _Nullable times,
    NSArray<CAMediaTimingFunction*>* _Nullable functions, CFTimeInterval duration);

__attribute__((visibility("hidden"))) void LynxApplyHighFrameRateHint(
    CAAnimation* _Nullable animation, BOOL enabled);
// cspell:ignore endcond
/** @endcond */

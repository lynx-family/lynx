// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <QuartzCore/QuartzCore.h>

@class LynxUI;
@class UIViewPropertyAnimator;

/** @cond */
__attribute__((visibility("hidden"))) void LynxApplyHighFrameRateHint(
    CAAnimation* _Nullable animation, BOOL enabled);
__attribute__((visibility("hidden"))) BOOL LynxCanUseUIKitForHighFrameRateAnimation(
    LynxUI* _Nullable ui);
__attribute__((visibility("hidden")))
UIViewPropertyAnimator* _Nonnull LynxCreateUIKitAnimator(NSTimeInterval duration, CGPoint first,
                                                         CGPoint second);
// cspell:ignore endcond
/** @endcond */

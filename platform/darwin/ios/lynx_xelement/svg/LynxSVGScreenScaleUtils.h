// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DARWIN_IOS_LYNX_XELEMENT_SVG_LYNXSVGSCREENSCALEUTILS_H_
#define DARWIN_IOS_LYNX_XELEMENT_SVG_LYNXSVGSCREENSCALEUTILS_H_

#import <CoreGraphics/CoreGraphics.h>
#import <Lynx/LynxScreenMetrics.h>
#import <Lynx/LynxUIUnitUtils.h>
#import <UIKit/UIKit.h>
#import <math.h>

static inline CGFloat LynxSVGValidatedScreenScale(CGFloat scale) {
  if (isfinite(scale) && scale > 0) {
    return scale;
  }
  // Fallback reads UIKit state. Callers on async queues must pass a captured scale.
  if ([NSThread isMainThread]) {
    CGFloat fallback = [LynxUIUnitUtils screenScale];
    if (!(isfinite(fallback) && fallback > 0)) {
      fallback = [UIScreen mainScreen].scale;
    }
    if (isfinite(fallback) && fallback > 0) {
      return fallback;
    }
  }
  return 1.0;
}

static inline CGFloat LynxSVGResolveScreenScale(LynxScreenMetrics *screenMetrics) {
  return LynxSVGValidatedScreenScale(screenMetrics.scale);
}

#endif  // DARWIN_IOS_LYNX_XELEMENT_SVG_LYNXSVGSCREENSCALEUTILS_H_

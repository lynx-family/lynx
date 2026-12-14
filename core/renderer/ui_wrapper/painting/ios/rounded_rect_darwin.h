// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_ROUNDED_RECT_DARWIN_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_ROUNDED_RECT_DARWIN_H_

#include <CoreGraphics/CoreGraphics.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

__attribute__((visibility("hidden"))) void LynxCGPathAddEllipticArc(
    CGMutablePathRef path, CGPoint origin, CGFloat width, CGFloat height, CGFloat start_angle,
    CGFloat end_angle, bool clockwise);

// Radii are already resolved and ordered top-left, top-right, bottom-right,
// bottom-left.
__attribute__((visibility("hidden"))) void LynxCGPathAddRoundedRect(CGMutablePathRef path,
                                                                    CGRect bounds,
                                                                    const CGSize radii[4]);

// Shared SVG-to-CGPath builder used by both PathDarwin and
// LBSCoreGraphicsPathParser to avoid duplicating the LBSPathConsumer callbacks.
__attribute__((visibility("hidden"))) CGPathRef LynxCGPathCreateFromSvgData(
    const char* data, bool fail_on_invalid_arc);

#ifdef __cplusplus
}
#endif

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_ROUNDED_RECT_DARWIN_H_

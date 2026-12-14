// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LBSCoreGraphicsPathParser.h"

#include <stdbool.h>

// Reuse the shared Darwin CGPath SVG consumer in painting/ios (mirroring
// LynxBackgroundUtils.m) while preserving legacy basic-shape arc tolerance.
#include "core/renderer/ui_wrapper/painting/ios/rounded_rect_darwin.h"

CGPathRef LBSCreatePathFromData(const char *data) {
  return LynxCGPathCreateFromSvgData(data, false);
}

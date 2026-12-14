// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_DARWIN_IOS_LYNX_RENDERER_LYNXCLIPMASK_H_
#define PLATFORM_DARWIN_IOS_LYNX_RENDERER_LYNXCLIPMASK_H_

#import <QuartzCore/QuartzCore.h>

/// @cond INTERNAL
typedef NSMapTable<CALayer *, id> LynxClipMaskTable;

CF_EXTERN_C_BEGIN

__attribute__((visibility("hidden"))) void LynxSyncClipMasks(LynxClipMaskTable *__strong *table,
                                                             CALayer *host,
                                                             NSArray<CALayer *> *decorations,
                                                             CAShapeLayer *owner,
                                                             CAShapeLayer *overflow);
__attribute__((visibility("hidden"))) void LynxClearClipMasks(LynxClipMaskTable *__strong *table);

CF_EXTERN_C_END
/// @endcond
#endif  // PLATFORM_DARWIN_IOS_LYNX_RENDERER_LYNXCLIPMASK_H_

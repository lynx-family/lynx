// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_DARWIN_IOS_LYNX_RENDERER_LYNXCLIPMASK_H_
#define PLATFORM_DARWIN_IOS_LYNX_RENDERER_LYNXCLIPMASK_H_

#import <QuartzCore/QuartzCore.h>

/// @cond INTERNAL
typedef NSMapTable<CALayer *, id> LynxClipMaskTable;

// The renderer wraps an existing mask when composing overflow and clip-path.
// A native replacement takes precedence over a previously installed wrapper.
static inline CALayer *LynxBaseClipMask(LynxClipMaskTable *table, CALayer *layer) {
  CALayer *mask = layer.mask;
  if (!table) return mask;
  id entry = [table objectForKey:layer];
  BOOL hasBase = [entry isKindOfClass:[NSArray class]];
  CALayer *installed = hasBase ? entry[0] : entry;
  if (mask != installed) return mask;
  return hasBase ? entry[1] : nil;
}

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

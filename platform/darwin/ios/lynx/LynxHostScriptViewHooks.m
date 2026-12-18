// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxHostScriptViewHooks.h"

#import <stdatomic.h>

static atomic_bool gHasHostScriptViewHooksDelegate = false;
static id<LynxHostScriptViewHooksDelegate> gHostScriptViewHooksDelegate = nil;

@implementation LynxHostScriptViewHooks

+ (void)setDelegate:(nullable id<LynxHostScriptViewHooksDelegate>)delegate {
  @synchronized(self) {
    gHostScriptViewHooksDelegate = delegate;
    atomic_store_explicit(&gHasHostScriptViewHooksDelegate, delegate != nil, memory_order_release);
  }
}

+ (BOOL)hasDelegate {
  return atomic_load_explicit(&gHasHostScriptViewHooksDelegate, memory_order_acquire);
}

+ (nullable id<LynxHostScriptViewHooksDelegate>)delegate {
  if (!atomic_load_explicit(&gHasHostScriptViewHooksDelegate, memory_order_acquire)) {
    return nil;
  }
  @synchronized(self) {
    return gHostScriptViewHooksDelegate;
  }
}

+ (void)registerView:(LynxView *)view identifier:(int64_t)viewId {
  [[self delegate] registerView:view identifier:viewId];
}

+ (void)unregisterView:(int64_t)viewId {
  [[self delegate] unregisterView:viewId];
}

+ (void)updateURL:(nullable NSString *)url identifier:(int64_t)viewId {
  [[self delegate] updateURL:url identifier:viewId];
}

@end

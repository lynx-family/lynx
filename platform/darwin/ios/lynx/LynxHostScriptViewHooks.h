// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_DARWIN_IOS_LYNX_LYNXHOSTSCRIPT_VIEWHOOKS_H_
#define PLATFORM_DARWIN_IOS_LYNX_LYNXHOSTSCRIPT_VIEWHOOKS_H_

#import <Foundation/Foundation.h>

@class LynxView;

NS_ASSUME_NONNULL_BEGIN

// cspell:ignore endcond
/** @cond */
@protocol LynxHostScriptViewHooksDelegate <NSObject>
- (void)registerView:(LynxView *)view identifier:(int64_t)viewId;
- (void)unregisterView:(int64_t)viewId;
- (void)updateURL:(nullable NSString *)url identifier:(int64_t)viewId;
@end

@interface LynxHostScriptViewHooks : NSObject
+ (void)setDelegate:(nullable id<LynxHostScriptViewHooksDelegate>)delegate;
+ (BOOL)hasDelegate;
+ (nullable id<LynxHostScriptViewHooksDelegate>)delegate;
+ (void)registerView:(LynxView *)view identifier:(int64_t)viewId;
+ (void)unregisterView:(int64_t)viewId;
+ (void)updateURL:(nullable NSString *)url identifier:(int64_t)viewId;
@end
/** @endcond */

NS_ASSUME_NONNULL_END

#endif  // PLATFORM_DARWIN_IOS_LYNX_LYNXHOSTSCRIPT_VIEWHOOKS_H_

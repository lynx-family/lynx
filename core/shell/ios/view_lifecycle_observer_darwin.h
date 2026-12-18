// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_IOS_VIEW_LIFECYCLE_OBSERVER_DARWIN_H_
#define CORE_SHELL_IOS_VIEW_LIFECYCLE_OBSERVER_DARWIN_H_

#import <Foundation/Foundation.h>

#include "core/base/lynx_export.h"

NS_ASSUME_NONNULL_BEGIN

@class LynxError;
@class LynxView;
@protocol LynxViewLifecycleObserver <NSObject>
+ (void)registerView:(LynxView *)view identifier:(int64_t)viewId;
+ (void)updateURL:(nullable NSString *)url identifier:(int64_t)viewId;
+ (void)updateDebugRouterSessionId:(int32_t)sessionId identifier:(int64_t)viewId;
+ (void)notifyView:(int64_t)viewId event:(NSString *)event error:(nullable LynxError *)error;
+ (void)unregisterView:(int64_t)viewId;
@end

namespace lynx {
namespace shell {
LYNX_EXPORT void SetViewLifecycleObserver(Class<LynxViewLifecycleObserver> _Nullable observer);
}  // namespace shell
}  // namespace lynx

NS_ASSUME_NONNULL_END

#endif  // CORE_SHELL_IOS_VIEW_LIFECYCLE_OBSERVER_DARWIN_H_

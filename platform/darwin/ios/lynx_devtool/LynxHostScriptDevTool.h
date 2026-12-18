// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_DARWIN_IOS_LYNX_DEVTOOL_LYNX_HOST_SCRIPT_DEV_TOOL_H_
#define PLATFORM_DARWIN_IOS_LYNX_DEVTOOL_LYNX_HOST_SCRIPT_DEV_TOOL_H_

#import <Lynx/LynxEnv.h>

#include <string>

#include "base/include/closure.h"

// The result is a serialized CDP object. On failure, the reply carries an error instead.
using LynxHostScriptDevToolReply = lynx::base::MoveOnlyClosure<void, const char*, const char*>;

@interface LynxEnv (HostScriptDevTool)
// Reads the source and takes ownership of the reply before returning.
+ (void)lynx_handleHostScriptSource:(const std::string*)source
                            fromURL:(BOOL)fromURL
                             thread:(NSInteger)thread
                           evaluate:(BOOL)evaluate
                              debug:(BOOL)debug
                              reply:(LynxHostScriptDevToolReply*)reply;
@end

#endif  // PLATFORM_DARWIN_IOS_LYNX_DEVTOOL_LYNX_HOST_SCRIPT_DEV_TOOL_H_

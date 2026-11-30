// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxLazyLoad.h>
#import <XElement/LynxAnimaXAbility.h>

// cspell:ignore lynxanimax
static NSString *const kLynxAnimaXScope = @"lynxanimax";

@interface LynxAnimaXSettingService : NSObject <AnimaXService>
@end

@implementation LynxAnimaXSettingService

- (nullable id)settingValueForKey:(NSString *)key {
  return [[LynxEnv sharedInstance] _stringFromExternalEnv:key];
}

@end

@implementation LynxAnimaXAbility

- (AnimaXServiceScope *)getServiceScope {
  return [AnimaXServiceScope scopeWithValue:kLynxAnimaXScope];
}

// Resolve the protocol at runtime so XElement also builds with older AnimaX SDKs.
LYNX_LOAD_LAZY({
  Protocol *proto = NSProtocolFromString(@"AnimaXSettingService");
  if (proto) {
    [[AnimaXServiceCenter sharedInstance]
        registerServiceWithScope:[AnimaXServiceScope scopeWithValue:kLynxAnimaXScope]
                        protocol:proto
                        withImpl:[LynxAnimaXSettingService new]];
  }
})

@end

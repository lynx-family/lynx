// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/AnimaXSettingService.h>
#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxLazyLoad.h>
#import <XElement/LynxAnimaXAbility.h>

// cspell:ignore lynxanimax
static NSString *const kLynxAnimaXScope = @"lynxanimax";

@interface LynxAnimaXSettingService : NSObject <AnimaXSettingService>
@end

@implementation LynxAnimaXSettingService

- (NSString *)settingValueForKey:(NSString *)key {
  return [[LynxEnv sharedInstance] _stringFromExternalEnv:key];
}

@end

@implementation LynxAnimaXAbility

- (AnimaXServiceScope *)getServiceScope {
  return [AnimaXServiceScope scopeWithValue:kLynxAnimaXScope];
}

LYNX_LOAD_LAZY([[AnimaXServiceCenter sharedInstance]
                   registerServiceWithScope:[AnimaXServiceScope scopeWithValue:kLynxAnimaXScope]
                                   protocol:@protocol(AnimaXSettingService)
                                   withImpl:[LynxAnimaXSettingService new]];)

@end

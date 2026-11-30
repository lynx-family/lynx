// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/AnimaXSettingService.h>
#import <Lynx/LynxEnv+Internal.h>
#import <XElement/LynxAnimaXAbility.h>

@interface LynxAnimaXSettingService : NSObject <AnimaXSettingService>
@end

@implementation LynxAnimaXSettingService

- (NSString *)settingValueForKey:(NSString *)key {
  return [[LynxEnv sharedInstance] _stringFromExternalEnv:key];
}

@end

@implementation LynxAnimaXAbility

+ (void)load {
  [[AnimaXServiceCenter sharedInstance] registerServiceWithScope:[self serviceScope]
                                                        protocol:@protocol(AnimaXSettingService)
                                                        withImpl:[LynxAnimaXSettingService new]];
}

+ (AnimaXServiceScope *)serviceScope {
  return [AnimaXServiceScope scopeWithValue:@"lynxanimax"];
}

- (AnimaXServiceScope *)getServiceScope {
  return [LynxAnimaXAbility serviceScope];
}

@end

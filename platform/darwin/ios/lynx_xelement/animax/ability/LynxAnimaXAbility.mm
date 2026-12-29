// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxAnimaXAbility+Internal.h"

#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxLazyLoad.h>
#import <XElement/LynxAnimaXImageDecoderServiceImpl.h>
#import <XElement/LynxAnimaXResourceFactoryServiceImpl.h>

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

- (void)registerResourceServicesWithContext:(LynxUIContext *)context {
  LynxAnimaXResourceFactoryServiceImpl *resourceFactoryServiceImpl =
      [[LynxAnimaXResourceFactoryServiceImpl alloc] initWithLynxUIContext:context];
  [self registerService:@protocol(AnimaXResourceFactoryService)
               withImpl:resourceFactoryServiceImpl];
  BOOL enableImageDecoderService =
      [LynxEnv stringValueToBool:[[LynxEnv sharedInstance]
                                     _stringFromExternalEnv:@"enable_image_decoder_service"]
                    defaultValue:YES];
  if (enableImageDecoderService) {
    [self registerService:@protocol(AnimaXImageDecoderService)
                 withImpl:[LynxAnimaXImageDecoderServiceImpl new]];
  }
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

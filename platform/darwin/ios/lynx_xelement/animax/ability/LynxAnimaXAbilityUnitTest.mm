// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxUIContext.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import <XElement/LynxAnimaXImageDecoderServiceImpl.h>
#import <XElement/LynxAnimaXResourceFactoryServiceImpl.h>
#import "LynxAnimaXAbility+Internal.h"

static NSString *const kImageDecoderServiceSetting = @"enable_image_decoder_service";

@interface LynxAnimaXAbilityUnitTest : XCTestCase
@property(nonatomic, strong) id mockContext;
@property(nonatomic, copy) NSString *previousImageDecoderServiceSetting;
@end

@implementation LynxAnimaXAbilityUnitTest

- (void)setUp {
  [super setUp];
  _previousImageDecoderServiceSetting =
      [[LynxEnv sharedInstance] _stringFromExternalEnv:kImageDecoderServiceSetting];
  _mockContext = OCMClassMock([LynxUIContext class]);
}

- (void)tearDown {
  [_mockContext stopMocking];
  _mockContext = nil;
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kImageDecoderServiceSetting
                                               withValue:self.previousImageDecoderServiceSetting];
  [super tearDown];
}

- (void)testRegistersResourceFactoryAndImageDecoderByDefault {
  // An empty value is what the setting reads as when it is not set.
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kImageDecoderServiceSetting withValue:@""];
  LynxAnimaXAbility *ability = [[LynxAnimaXAbility alloc] init];

  [ability registerResourceServicesWithContext:self.mockContext];

  XCTAssertTrue([[ability getService:@protocol(AnimaXResourceFactoryService)]
      isKindOfClass:[LynxAnimaXResourceFactoryServiceImpl class]]);
  XCTAssertTrue([[ability getService:@protocol(AnimaXImageDecoderService)]
      isKindOfClass:[LynxAnimaXImageDecoderServiceImpl class]]);
}

- (void)testSkipsImageDecoderWhenSettingIsOff {
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kImageDecoderServiceSetting
                                               withValue:@"false"];
  LynxAnimaXAbility *ability = [[LynxAnimaXAbility alloc] init];

  [ability registerResourceServicesWithContext:self.mockContext];

  XCTAssertTrue([[ability getService:@protocol(AnimaXResourceFactoryService)]
      isKindOfClass:[LynxAnimaXResourceFactoryServiceImpl class]]);
  XCTAssertNil([ability getService:@protocol(AnimaXImageDecoderService)]);
}

@end

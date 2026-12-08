// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxContext.h>
#import <Lynx/LynxFontFaceManager.h>
#import <Lynx/LynxGenericResourceFetcher.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxServiceResourceProtocol.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIOwner.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import "LynxResourceModule.h"

@interface LynxReadBytesTestFetcher : NSObject <LynxGenericResourceFetcher>
@property(nonatomic, copy) void (^onFetch)
    (LynxResourceRequest *, LynxGenericResourceCompletionBlock);
@end

@implementation LynxReadBytesTestFetcher
- (dispatch_block_t)fetchResource:(LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock)callback {
  self.onFetch(request, callback);
  return ^{
  };
}

- (dispatch_block_t)fetchResourcePath:(LynxResourceRequest *)request
                           onComplete:(LynxGenericResourcePathCompletionBlock)callback {
  return ^{
  };
}
@end

@interface LynxResourceModule (Testing)
- (void)readBytes:(nullable NSString *)uri
          options:(nullable NSDictionary *)options
         callback:(nullable LynxCallbackBlock)callback;
- (void)requestResourcePrefetch:(NSDictionary *)params
                       callback:(nullable LynxCallbackBlock)callback
                         config:(nullable NSDictionary *)config;
@end

@interface LynxResourceModuleUnitTest : XCTestCase {
  LynxResourceModule *module;
  id mockContext;
  id mockUIOwner;
  id mockFontFaceContext;
  id mockFontFaceManager;
}
@end

@implementation LynxResourceModuleUnitTest

- (void)setUp {
  [super setUp];
  mockContext = OCMClassMock([LynxContext class]);
  mockUIOwner = OCMClassMock([LynxUIOwner class]);
  mockFontFaceContext = OCMClassMock([LynxFontFaceContext class]);

  // Setup Context -> UIOwner -> FontFaceContext chain
  OCMStub([mockContext uiOwner]).andReturn(mockUIOwner);
  OCMStub([mockUIOwner fontFaceContext]).andReturn(mockFontFaceContext);

  // Mock LynxFontFaceManager singleton
  mockFontFaceManager = OCMClassMock([LynxFontFaceManager class]);
  OCMStub([mockFontFaceManager sharedManager]).andReturn(mockFontFaceManager);
  OCMStub([mockContext runOnJSThread:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    __unsafe_unretained dispatch_block_t task = nil;
    [invocation getArgument:&task atIndex:2];
    if (task) {
      task();
    }
  });

  module = [[LynxResourceModule alloc] initWithLynxContext:mockContext];
}

- (void)tearDown {
  [mockFontFaceManager stopMocking];
  module = nil;
  [super tearDown];
}

- (LynxReadBytesTestFetcher *)stubReadBytesFetcher {
  id uiContext = OCMClassMock([LynxUIContext class]);
  LynxReadBytesTestFetcher *fetcher = [[LynxReadBytesTestFetcher alloc] init];
  OCMStub([mockUIOwner uiContext]).andReturn(uiContext);
  OCMStub([uiContext genericResourceFetcher]).andReturn(fetcher);
  return fetcher;
}

- (void)testReadBytesPassesThroughUriAndDataInSyncMode {
  XCTAssertEqualObjects([LynxResourceModule methodLookup][@"readBytes"],
                        NSStringFromSelector(@selector(readBytes:options:callback:)));
  LynxReadBytesTestFetcher *fetcher = [self stubReadBytesFetcher];
  NSString *uri = @"resource://images/file.bin?version=1";
  const uint8_t bytes[] = {0x00, 0x80, 0xff};
  NSData *expected = [NSData dataWithBytes:bytes length:sizeof(bytes)];
  NSThread *callingThread = [NSThread currentThread];
  fetcher.onFetch = ^(LynxResourceRequest *request, LynxGenericResourceCompletionBlock complete) {
    XCTAssertEqualObjects(request.url, uri);
    XCTAssertEqual(request.type, LynxResourceTypeGeneric);
    XCTAssertEqual(request.mode, EXACTLY_SYNC);
    XCTAssertNotNil(request.uiContext);
    XCTAssertEqualObjects([NSThread currentThread], callingThread);
    complete(expected, nil);
  };

  __block NSUInteger callbacks = 0;
  [module readBytes:uri
            options:@{@"sync" : @YES}
           callback:^(id result) {
             XCTAssertEqualObjects(result, expected);
             callbacks++;
           }];
  XCTAssertEqual(callbacks, 1U);
}

- (void)testReadBytesStartsAsyncOnAWorkerByDefault {
  LynxReadBytesTestFetcher *fetcher = [self stubReadBytesFetcher];
  XCTestExpectation *callback = [self expectationWithDescription:@"empty bytes returned"];
  NSThread *callingThread = [NSThread currentThread];
  fetcher.onFetch = ^(LynxResourceRequest *request, LynxGenericResourceCompletionBlock complete) {
    XCTAssertEqualObjects(request.url, @"https://example.com/file.bin");
    XCTAssertEqual(request.mode, EXACTLY_ASYNC);
    XCTAssertNotEqualObjects([NSThread currentThread], callingThread);
    complete([NSData data], nil);
  };

  [module readBytes:@"https://example.com/file.bin"
            options:nil
           callback:^(id result) {
             XCTAssertEqualObjects(result, [NSData data]);
             [callback fulfill];
           }];
  [self waitForExpectations:@[ callback ] timeout:2];
}

- (void)testReadBytesReturnsNullOnceOnFetchError {
  LynxReadBytesTestFetcher *fetcher = [self stubReadBytesFetcher];
  fetcher.onFetch = ^(LynxResourceRequest *request, LynxGenericResourceCompletionBlock complete) {
    XCTAssertEqualObjects(request.url, @"local:///file.bin");
    complete([NSData data], [NSError errorWithDomain:NSCocoaErrorDomain
                                                code:NSFileReadUnknownError
                                            userInfo:nil]);
    complete([NSData data], nil);
  };

  __block NSUInteger callbacks = 0;
  [module readBytes:@"local:///file.bin"
            options:@{@"sync" : @YES}
           callback:^(id result) {
             XCTAssertEqualObjects(result, [NSNull null]);
             callbacks++;
           }];
  XCTAssertEqual(callbacks, 1U);
}

- (void)testReadBytesReturnsNullWithoutAFetcher {
  __block NSUInteger callbacks = 0;
  [module readBytes:@"local:///file.bin"
            options:nil
           callback:^(id result) {
             XCTAssertEqualObjects(result, [NSNull null]);
             callbacks++;
           }];
  XCTAssertEqual(callbacks, 1U);
}

- (void)testReadBytesIgnoresCompletionAfterDestroy {
  LynxReadBytesTestFetcher *fetcher = [self stubReadBytesFetcher];
  __block LynxGenericResourceCompletionBlock completion;
  fetcher.onFetch = ^(LynxResourceRequest *request, LynxGenericResourceCompletionBlock complete) {
    completion = complete;
  };

  [module readBytes:@"local:///file.bin"
            options:@{@"sync" : @YES}
           callback:^(id result) {
             XCTFail(@"A destroyed module must not deliver a resource callback");
           }];
  XCTAssertNotNil(completion);
  [module destroy];
  if (completion) {
    completion([NSData data], nil);
  }
}

- (void)testRequestResourcePrefetch_Font_Success {
  NSString *uri = @"http://example.com/font.ttf";
  NSString *fontFamily = @"MyFont";
  NSDictionary *params = @{@"font-family" : fontFamily};

  NSDictionary *requestData =
      @{@"data" : @[ @{@"uri" : uri, @"type" : @"font", @"params" : params} ]};

  // We expect generateFontWithSize to be called on the manager
  // Since we create a temp context inside, we accept any LynxFontFaceContext instance
  OCMExpect([mockFontFaceManager generateFontWithSize:12
                                               weight:UIFontWeightRegular
                                                style:LynxFontStyleNormal
                                       fontFamilyName:fontFamily
                                      fontFaceContext:[OCMArg any]
                                     fontFaceObserver:[OCMArg any]]);

  [module requestResourcePrefetch:requestData callback:nil config:nil];

  OCMVerifyAll(mockFontFaceManager);
}

- (void)testRequestResourcePrefetch_Font_MissingFamily {
  NSString *uri = @"http://example.com/font.ttf";
  NSDictionary *params = @{};  // Missing font-family

  NSDictionary *requestData =
      @{@"data" : @[ @{@"uri" : uri, @"type" : @"font", @"params" : params} ]};

  // Should call generateFontWithSize with uri as fontFamilyName
  [[mockFontFaceManager expect] generateFontWithSize:12
                                              weight:UIFontWeightRegular
                                               style:LynxFontStyleNormal
                                      fontFamilyName:uri
                                     fontFaceContext:[OCMArg any]
                                    fontFaceObserver:[OCMArg any]];

  [module requestResourcePrefetch:requestData
                         callback:^(id result) {
                           NSDictionary *res = result;
                           NSArray *details = res[@"details"];
                           XCTAssertEqual(details.count, 1);
                           NSDictionary *item = details[0];
                           NSNumber *code = item[@"code"];
                           NSString *msg = item[@"msg"];

                           // Verify success
                           XCTAssertEqual([code integerValue], 0);
                           XCTAssertEqualObjects(msg, @"");
                         }
                           config:nil];

  OCMVerifyAll(mockFontFaceManager);
}

- (void)testRequestResourcePrefetch_Font_AwaitComplete_Success {
  NSString *uri = @"http://example.com/font.ttf";
  NSString *fontFamily = @"MyFont";
  NSDictionary *params = @{@"font-family" : fontFamily};
  NSDictionary *requestData =
      @{@"data" : @[ @{@"uri" : uri, @"type" : @"font", @"params" : params} ]};
  NSDictionary *config = @{@"awaitComplete" : @YES, @"awaitTimeout" : @10000};

  XCTestExpectation *expectation = [self expectationWithDescription:@"await complete callback"];

  [[[mockFontFaceManager stub] ignoringNonObjectArgs] generateFontWithSize:12
                                                                    weight:UIFontWeightRegular
                                                                     style:LynxFontStyleNormal
                                                            fontFamilyName:fontFamily
                                                           fontFaceContext:[OCMArg any]
                                                          fontFaceObserver:[OCMArg any]
                                                           didRequestAsync:NULL];

  [module requestResourcePrefetch:requestData
                         callback:^(id result) {
                           NSDictionary *res = result;
                           XCTAssertEqualObjects(res[@"code"], @(0));
                           XCTAssertEqualObjects(res[@"msg"], @"");

                           NSArray *details = res[@"details"];
                           XCTAssertEqual(details.count, 1);

                           NSDictionary *item = details[0];
                           XCTAssertEqualObjects(item[@"uri"], uri);
                           XCTAssertEqualObjects(item[@"type"], @"font");
                           XCTAssertEqualObjects(item[@"code"], @(0));
                           XCTAssertEqualObjects(item[@"msg"], @"");
                           [expectation fulfill];
                         }
                           config:config];

  [self waitForExpectations:@[ expectation ] timeout:1];
  [[[mockFontFaceManager verify] ignoringNonObjectArgs] generateFontWithSize:12
                                                                      weight:UIFontWeightRegular
                                                                       style:LynxFontStyleNormal
                                                              fontFamilyName:fontFamily
                                                             fontFaceContext:[OCMArg any]
                                                            fontFaceObserver:[OCMArg any]
                                                             didRequestAsync:NULL];
}

- (void)testRequestResourcePrefetch_Font_AwaitTimeout {
  NSString *uri = @"http://example.com/font.ttf";
  NSString *fontFamily = @"MyFont";
  NSDictionary *params = @{@"font-family" : fontFamily};
  NSDictionary *requestData =
      @{@"data" : @[ @{@"uri" : uri, @"type" : @"font", @"params" : params} ]};
  NSDictionary *config = @{@"awaitComplete" : @YES, @"awaitTimeout" : @1};

  XCTestExpectation *expectation = [self expectationWithDescription:@"await timeout callback"];

  [[[[mockFontFaceManager stub] ignoringNonObjectArgs] andDo:^(NSInvocation *invocation) {
    BOOL *didRequestAsync = NULL;
    [invocation getArgument:&didRequestAsync atIndex:8];
    if (didRequestAsync) {
      *didRequestAsync = YES;
    }
  }] generateFontWithSize:12
                   weight:UIFontWeightRegular
                    style:LynxFontStyleNormal
           fontFamilyName:fontFamily
          fontFaceContext:[OCMArg any]
         fontFaceObserver:[OCMArg any]
          didRequestAsync:NULL];

  [module requestResourcePrefetch:requestData
                         callback:^(id result) {
                           NSDictionary *res = result;
                           XCTAssertEqualObjects(res[@"code"], @(ECLynxResourceModuleAwaitTimeout));
                           XCTAssertEqualObjects(
                               res[@"msg"],
                               @"The prefetch task did not complete within the specified timeout.");

                           NSArray *details = res[@"details"];
                           XCTAssertEqual(details.count, 0);
                           [expectation fulfill];
                         }
                           config:config];

  [self waitForExpectations:@[ expectation ] timeout:1];
}

@end

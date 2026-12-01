// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#import <AnimaX/AnimaXLoaderRequest.h>
#import <AnimaX/AnimaXLoaderResponse.h>
#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxGenericResourceFetcher.h>
#import <Lynx/LynxResourceFetcher.h>
#import <Lynx/LynxResourceRequest.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import <XElement/LynxAnimaXResourceFetcherLoader.h>

@interface MockGenericResourceFetcher : NSObject <LynxGenericResourceFetcher>
- (dispatch_block_t)fetchResource:(LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock)callback;
- (dispatch_block_t)fetchResourcePath:(LynxResourceRequest *)request
                           onComplete:(LynxGenericResourcePathCompletionBlock)callback;
@end

@implementation MockGenericResourceFetcher
- (dispatch_block_t)fetchResource:(LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock)callback {
  return nil;
}

- (dispatch_block_t)fetchResourcePath:(LynxResourceRequest *)request
                           onComplete:(LynxGenericResourcePathCompletionBlock)callback {
  return nil;
}
@end

@interface MockLynxResourceFetcher : NSObject <LynxResourceFetcher>
- (dispatch_block_t)loadResourceWithURL:(NSURL *)url
                                   type:(LynxFetchResType)type
                             completion:(LynxResourceLoadCompletionBlock)completionBlock;
@end

@implementation MockLynxResourceFetcher
- (dispatch_block_t)loadResourceWithURL:(NSURL *)url
                                   type:(LynxFetchResType)type
                             completion:(LynxResourceLoadCompletionBlock)completionBlock {
  return nil;
}
@end

// Plays a host whose generic fetcher implements both methods and reports how it obtained each
// resource in the extra of the response.
@interface ReportingGenericResourceFetcher : MockGenericResourceFetcher
@property(nonatomic, copy) NSDictionary<NSString *, id> *extra;
@property(nonatomic, strong) NSError *error;
@property(nonatomic, assign) BOOL calledOriginalMethod;
@property(nonatomic, assign) BOOL calledResponseMethod;
@end

@implementation ReportingGenericResourceFetcher
- (dispatch_block_t)fetchResource:(LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock)callback {
  self.calledOriginalMethod = YES;
  callback(self.error ? nil : [@"{}" dataUsingEncoding:NSUTF8StringEncoding], self.error);
  return nil;
}

- (dispatch_block_t)fetchResource:(LynxResourceRequest *)request
                       onResponse:(LynxGenericResourceResponseBlock)callback {
  self.calledResponseMethod = YES;
  LynxResourceResponse *response =
      self.error ? [[LynxResourceResponse alloc] initWithError:self.error
                                                          code:LynxResourceResponseCodeFailed]
                 : [[LynxResourceResponse alloc]
                       initWithData:[@"{}" dataUsingEncoding:NSUTF8StringEncoding]];
  response.extra = self.extra;
  callback(response);
  return nil;
}
@end

// Plays a host whose legacy fetcher implements both methods and reports how it obtained each
// resource through the one with the extra.
@interface ReportingLynxResourceFetcher : MockLynxResourceFetcher
@property(nonatomic, copy) NSDictionary<NSString *, id> *extra;
@property(nonatomic, strong) NSURL *fileURL;
@property(nonatomic, strong) NSError *error;
@property(nonatomic, assign) LynxFetchResType requestedType;
@property(nonatomic, assign) BOOL calledOriginalMethod;
@property(nonatomic, assign) BOOL calledExtraMethod;
@end

@implementation ReportingLynxResourceFetcher
- (NSData *)payload {
  return self.fileURL || self.error ? nil : [@"{}" dataUsingEncoding:NSUTF8StringEncoding];
}

- (dispatch_block_t)loadResourceWithURL:(NSURL *)url
                                   type:(LynxFetchResType)type
                             completion:(LynxResourceLoadCompletionBlock)completionBlock {
  self.calledOriginalMethod = YES;
  completionBlock(NO, [self payload], self.error, self.fileURL);
  return nil;
}

- (dispatch_block_t)loadResourceWithURL:(NSURL *)url
                                   type:(LynxFetchResType)type
                    completionWithExtra:(LynxResourceLoadExtraCompletionBlock)completionBlock {
  self.requestedType = type;
  self.calledExtraMethod = YES;
  completionBlock(NO, [self payload], self.error, self.fileURL, self.extra);
  return nil;
}
@end

static NSString *const kResourceLoadReportingSetting = @"ANIMAX_ENABLE_RESOURCE_CACHE_REPORT";

// The public build may use an AnimaX SDK without these properties, so read them by name.
static BOOL SDKReportsCacheSource(void) {
  return [AnimaXLoaderResponse instancesRespondToSelector:NSSelectorFromString(@"cacheSource")];
}

// Both return nothing when the SDK cannot report a source.
static NSString *CacheSource(AnimaXLoaderResponse *response) {
  return SDKReportsCacheSource() ? [response valueForKey:@"cacheSource"] : nil;
}

static BOOL FromMemory(AnimaXLoaderResponse *response) {
  return SDKReportsCacheSource() && [[response valueForKey:@"fromMemory"] boolValue];
}

static BOOL RequestReused(AnimaXLoaderResponse *response) {
  return SDKReportsCacheSource() && [[response valueForKey:@"requestReused"] boolValue];
}

@interface LynxAnimaXResourceFetcherLoaderUnitTest : XCTestCase
@property(nonatomic) NSData *expectedData;
@property(nonatomic) NSError *expectedError;
@property(nonatomic) NSURL *expectedURL;
@property(nonatomic) id mockFetcher;
@property(nonatomic) id mockGenericFetcher;
@property(nonatomic) id mockContext;
@property(nonatomic) id<AnimaXLoaderProtocol> loader;
@property(nonatomic, copy) NSString *previousReportingSetting;
@end

@implementation LynxAnimaXResourceFetcherLoaderUnitTest

- (void)setUp {
  [super setUp];
  // Loaders read the setting when they are created. Tests run with reporting enabled unless they
  // turn it off before creating a loader.
  _previousReportingSetting =
      [[LynxEnv sharedInstance] _stringFromExternalEnv:kResourceLoadReportingSetting];
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kResourceLoadReportingSetting
                                               withValue:@"true"];
  _expectedData = nil;
  _expectedError = nil;
  _expectedURL = nil;
  // Partial mocks of classes that implement only the original methods. A protocol mock would also
  // answer the optional methods that report how the data was obtained.
  _mockFetcher = OCMPartialMock([MockLynxResourceFetcher new]);
  _mockGenericFetcher = OCMPartialMock([MockGenericResourceFetcher new]);
  _mockContext = OCMClassMock([LynxUIContext class]);

  OCMStub([_mockContext resourceFetcher]).andReturn(_mockFetcher);
  OCMStub([_mockContext genericResourceFetcher]).andReturn(_mockGenericFetcher);

  _loader = [LynxAnimaXResourceFetcherLoader loaderWithLynxUIContext:self.mockContext];
}

- (void)tearDown {
  [_mockFetcher stopMocking];
  [_mockGenericFetcher stopMocking];
  [_mockContext stopMocking];
  _mockFetcher = nil;
  _mockGenericFetcher = nil;
  _mockContext = nil;
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kResourceLoadReportingSetting
                                               withValue:self.previousReportingSetting];
  [super tearDown];
}

- (void)testHandleRequestWithValidURL {
  NSString *urlString = @"http://example.com/resource";
  NSURL *expectedURL = [NSURL URLWithString:urlString];
  NSData *expectedData = [@"Example Data" dataUsingEncoding:NSUTF8StringEncoding];

  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:expectedData, [NSNull null], nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];

  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.payload, @"Payload should not be nil");
                    XCTAssertEqualObjects(response.payload, expectedData,
                                          @"Payload should match expected data");
                    XCTAssertNil(response.error, @"Error should be nil");
                    // A host without the methods with the extra reports nothing.
                    XCTAssertNil(CacheSource(response));
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testGenericFetcherReportsHowTheHostObtainedTheData {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  host.extra = @{@"cache_source" : @"disk_cache", @"from_memory" : @YES, @"request_reused" : @YES};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader
      handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
         completion:^(AnimaXLoaderResponse *response) {
           XCTAssertEqualObjects(response.payload, [@"{}" dataUsingEncoding:NSUTF8StringEncoding]);
           if (SDKReportsCacheSource()) {
             XCTAssertEqualObjects(CacheSource(response), @"disk_cache");
             XCTAssertTrue(FromMemory(response));
             XCTAssertTrue(RequestReused(response));
           }
           [done fulfill];
         }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
  XCTAssertTrue(host.calledResponseMethod);
  XCTAssertFalse(host.calledOriginalMethod);
}

- (void)testGenericFetcherFailureDropsTheHostResult {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  host.extra = @{@"cache_source" : @"network", @"request_reused" : @NO};
  host.error = [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorTimedOut userInfo:nil];
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertEqualObjects(response.error, host.error);
               XCTAssertNil(CacheSource(response));
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testLegacyFetcherReportsHowTheHostObtainedTheData {
  ReportingLynxResourceFetcher *host = [ReportingLynxResourceFetcher new];
  host.extra = @{@"cache_source" : @"network", @"request_reused" : @NO};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxResourceFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader
      handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
         completion:^(AnimaXLoaderResponse *response) {
           XCTAssertEqualObjects(response.payload, [@"{}" dataUsingEncoding:NSUTF8StringEncoding]);
           if (SDKReportsCacheSource()) {
             XCTAssertEqualObjects(CacheSource(response), @"network");
           }
           XCTAssertFalse(FromMemory(response));
           XCTAssertFalse(RequestReused(response));
           [done fulfill];
         }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
  XCTAssertEqual(host.requestedType, LynxFetchResUnknown);
  XCTAssertTrue(host.calledExtraMethod);
  XCTAssertFalse(host.calledOriginalMethod);
}

- (void)testLegacyFetcherReportsTheSourceOfALocalFile {
  ReportingLynxResourceFetcher *host = [ReportingLynxResourceFetcher new];
  host.fileURL = [NSURL fileURLWithPath:@"/tmp/offline/animation.json"];
  host.extra = @{@"cache_source" : @"offline", @"request_reused" : @NO};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxResourceFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertEqualObjects(response.payload, @"/tmp/offline/animation.json");
               if (SDKReportsCacheSource()) {
                 XCTAssertEqualObjects(CacheSource(response), @"offline");
               }
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testResponseWithoutExtraLeavesTheSourceUnset {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertNotNil(response.payload);
               XCTAssertNil(CacheSource(response));
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testExtraWithoutTheReportedKeysLeavesTheSourceUnset {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  host.extra = @{@"other" : @"value"};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertNotNil(response.payload);
               XCTAssertNil(CacheSource(response));
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testReusedRequestWithoutSourceIsPassedAsUnknown {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  host.extra = @{@"request_reused" : @YES};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               if (SDKReportsCacheSource()) {
                 XCTAssertEqualObjects(CacheSource(response), @"unknown");
                 XCTAssertTrue(RequestReused(response));
               }
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testMemoryHitWithoutSourceIsPassedAsUnknown {
  ReportingGenericResourceFetcher *host = [ReportingGenericResourceFetcher new];
  host.extra = @{@"from_memory" : @YES};
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               if (SDKReportsCacheSource()) {
                 XCTAssertEqualObjects(CacheSource(response), @"unknown");
                 XCTAssertTrue(FromMemory(response));
               }
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testLegacyFetcherFailureDropsTheHostResult {
  ReportingLynxResourceFetcher *host = [ReportingLynxResourceFetcher new];
  host.extra = @{@"cache_source" : @"network", @"request_reused" : @NO};
  host.error = [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorTimedOut userInfo:nil];
  id<AnimaXLoaderProtocol> loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxResourceFetcher:host];
  XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
  [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertEqualObjects(response.error, host.error);
               XCTAssertNil(CacheSource(response));
               [done fulfill];
             }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)testReportingOffCallsOnlyTheOriginalMethods {
  [[LynxEnv sharedInstance] updateExternalEnvCacheForKey:kResourceLoadReportingSetting
                                               withValue:@"false"];
  ReportingGenericResourceFetcher *genericHost = [ReportingGenericResourceFetcher new];
  ReportingLynxResourceFetcher *legacyHost = [ReportingLynxResourceFetcher new];
  for (id<AnimaXLoaderProtocol> loader in @[
         [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:genericHost],
         [LynxAnimaXResourceFetcherLoader loaderWithLynxResourceFetcher:legacyHost]
       ]) {
    XCTestExpectation *done = [self expectationWithDescription:@"Resource completed"];
    [loader handleRequest:[AnimaXLoaderRequest requestWithURL:@"https://example.org/animation"]
               completion:^(AnimaXLoaderResponse *response) {
                 XCTAssertEqualObjects(response.payload,
                                       [@"{}" dataUsingEncoding:NSUTF8StringEncoding]);
                 XCTAssertNil(CacheSource(response));
                 [done fulfill];
               }];
    [self waitForExpectationsWithTimeout:5 handler:nil];
  }
  XCTAssertTrue(genericHost.calledOriginalMethod);
  XCTAssertFalse(genericHost.calledResponseMethod);
  XCTAssertTrue(legacyHost.calledOriginalMethod);
  XCTAssertFalse(legacyHost.calledExtraMethod);
}

- (void)testHandleRequestWithValidURL_ReturnFileNSURL {
  NSString *urlString = @"http://example.com/resource";
  NSURL *resultURL = [NSURL URLWithString:@"/tmp/user/a.json"];

  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:[resultURL path], [NSNull null], nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];

  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.payload);
                    XCTAssertEqualObjects(response.payload, [resultURL path]);
                    XCTAssertNil(response.error);
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:1.0 handler:nil];
}

- (void)testHandleRequestWithInvalidURL {
  NSString *invalidURLString = @"http://";
  NSError *expectedError = [NSError errorWithDomain:NSURLErrorDomain
                                               code:NSURLErrorBadURL
                                           userInfo:nil];

  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:[NSNull null], expectedError, nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:invalidURLString];

  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.error, @"Error should not be nil");
                    XCTAssertNil(response.payload, @"Payload should be nil");
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleRequestWithNilRequest {
  AnimaXLoaderRequest *nilRequest = nil;

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Completion handler called for nil request"];
  [self.loader handleRequest:nilRequest
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.error, @"Error should be present for nil request");
                    XCTAssertNil(response.payload, @"There should be no payload for nil request");
                    [expectation fulfill];
                  }];
  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleRequestWithNilURL {
  AnimaXLoaderRequest *requestWithNilURL = [AnimaXLoaderRequest requestWithURL:nil];

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Completion handler called for request with nil URL"];
  [self.loader
      handleRequest:requestWithNilURL
         completion:^(AnimaXLoaderResponse *response) {
           XCTAssertNotNil(response.error, @"Error should be present for request with nil URL");
           XCTAssertNil(response.payload, @"There should be no payload for request with nil URL");
           [expectation fulfill];
         }];
  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleRequestWithEmptyURL {
  AnimaXLoaderRequest *requestWithEmptyURL = [AnimaXLoaderRequest requestWithURL:@""];

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Completion handler called for request with empty URL"];
  [self.loader
      handleRequest:requestWithEmptyURL
         completion:^(AnimaXLoaderResponse *response) {
           XCTAssertNotNil(response.error, @"Error should be present for request with empty URL");
           XCTAssertNil(response.payload, @"There should be no payload for request with empty URL");
           [expectation fulfill];
         }];
  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleNilResponse {
  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:[NSNull null], [NSNull null], nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:@"https://example.com"];

  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.error, @"Error should be present");
                    [expectation fulfill];
                  }];
  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleRequestWithGenericFetcher {
  NSString *urlString = @"http://example.com/resource";
  NSData *expectedData = [@"Example Data" dataUsingEncoding:NSUTF8StringEncoding];

  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:expectedData, [NSNull null], nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Generic fetcher completion called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.payload, @"Payload should not be nil");
                    XCTAssertEqualObjects(response.payload, expectedData,
                                          @"Payload should match expected data");
                    XCTAssertNil(response.error, @"Error should be nil");
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testHandleRequestWithGenericFetcherError {
  NSString *urlString = @"http://example.com/resource";
  NSError *expectedError = [NSError errorWithDomain:NSURLErrorDomain
                                               code:NSURLErrorBadURL
                                           userInfo:nil];

  OCMStub([self.mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:[NSNull null], expectedError, nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Generic fetcher error completion called"];
  [self.loader handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.error, @"Error should not be nil");
                    XCTAssertNil(response.payload, @"Payload should be nil");
                    XCTAssertEqualObjects(response.error, expectedError,
                                          @"Error should match expected error");
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testFallbackToLegacyFetcherWhenGenericFetcherIsNull {
  id mockContextLocal = OCMClassMock([LynxUIContext class]);
  OCMStub([mockContextLocal resourceFetcher]).andReturn(self.mockFetcher);

  id<AnimaXLoaderProtocol> loaderLocal =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxUIContext:mockContextLocal];

  NSString *urlString = @"http://example.com/resource";
  NSURL *expectedURL = [NSURL URLWithString:urlString];
  NSData *expectedData = [@"Legacy Data" dataUsingEncoding:NSUTF8StringEncoding];

  OCMStub([self.mockFetcher
      loadResourceWithURL:[OCMArg isEqual:expectedURL]
                     type:LynxFetchResUnknown
               completion:([OCMArg invokeBlockWithArgs:@(YES), expectedData, [NSNull null],
                                                       [NSNull null], nil])]);

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];

  XCTestExpectation *expectation =
      [self expectationWithDescription:@"Legacy fetcher fallback called"];
  [loaderLocal handleRequest:request
                  completion:^(AnimaXLoaderResponse *response) {
                    XCTAssertNotNil(response.payload, @"Payload should not be nil");
                    XCTAssertEqualObjects(response.payload, expectedData,
                                          @"Payload should match expected data");
                    XCTAssertNil(response.error, @"Error should be nil");
                    [expectation fulfill];
                  }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];

  [mockContextLocal stopMocking];
}

- (void)testLoaderWithLynxGenericFetcher {
  id mockGenericFetcher = OCMPartialMock([MockGenericResourceFetcher new]);
  NSString *urlString = @"http://example.com/resource";
  NSURL *expectedURL = [NSURL URLWithString:urlString];
  NSData *expectedData = [@"test data" dataUsingEncoding:NSUTF8StringEncoding];

  OCMStub([mockGenericFetcher
      fetchResource:[OCMArg any]
         onComplete:([OCMArg invokeBlockWithArgs:expectedData, [NSNull null], nil])]);

  LynxAnimaXResourceFetcherLoader *loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxGenericFetcher:mockGenericFetcher];

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];
  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];

  [loader handleRequest:request
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertNotNil(response.payload, @"Payload should not be nil");
               XCTAssertEqualObjects(response.payload, expectedData,
                                     @"Payload should match expected data");
               XCTAssertNil(response.error, @"Error should be nil");
               [expectation fulfill];
             }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

- (void)testLoaderWithLynxResourceFetcher {
  id mockResourceFetcher = OCMPartialMock([MockLynxResourceFetcher new]);
  NSString *urlString = @"http://example.com/resource";
  NSURL *expectedURL = [NSURL URLWithString:urlString];
  NSURL *resultURL = [NSURL URLWithString:@"/tmp/user/a.json"];

  OCMStub([mockResourceFetcher
      loadResourceWithURL:[OCMArg isEqual:expectedURL]
                     type:LynxFetchResUnknown
               completion:([OCMArg invokeBlockWithArgs:@(YES), [NSNull null], [NSNull null],
                                                       resultURL, nil])]);

  LynxAnimaXResourceFetcherLoader *loader =
      [LynxAnimaXResourceFetcherLoader loaderWithLynxResourceFetcher:mockResourceFetcher];

  AnimaXLoaderRequest *request = [AnimaXLoaderRequest requestWithURL:urlString];
  XCTestExpectation *expectation = [self expectationWithDescription:@"Completion handler called"];

  [loader handleRequest:request
             completion:^(AnimaXLoaderResponse *response) {
               XCTAssertNotNil(response.payload, @"Payload should not be nil");
               XCTAssertEqualObjects(response.payload, [resultURL path],
                                     @"Payload should match expected path");
               XCTAssertNil(response.error, @"Error should be nil");
               [expectation fulfill];
             }];

  [self waitForExpectationsWithTimeout:5.0 handler:nil];
}

@end

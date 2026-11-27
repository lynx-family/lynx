// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#import <Lynx/LynxService.h>
#import <OCMock/OCMock.h>
#import <objc/runtime.h>

#include <memory>

#import <Lynx/LynxBackgroundRuntime+Internal.h>
#import <Lynx/LynxError.h>
#import <Lynx/LynxErrorBehavior.h>
#import <Lynx/LynxTemplateRender.h>
#import <Lynx/LynxView+Internal.h>
#import <Lynx/LynxView.h>
#import "LynxTemplateRender+Protected.h"
#import "LynxUnitTestUtils.h"

#include "core/resource/lazy_bundle/lazy_bundle_loader.h"
#include "core/resource/lynx_resource_loader_darwin.h"
#include "core/shell/lynx_shell.h"
#include "core/shell/runtime/bts/bts_runtime_mediator.h"
#include "core/shell/runtime/bts/bts_runtime_standalone_helper.h"
#include "core/template_bundle/template_codec/magic_number.h"

@interface Mock2GenericResourceFetcher : NSObject <LynxGenericResourceFetcher>

@end

@implementation Mock2GenericResourceFetcher

- (dispatch_block_t)fetchResource:(LynxResourceRequest*)request
                       onComplete:(LynxGenericResourceCompletionBlock)callback {
  return nil;
}

- (dispatch_block_t)fetchResourcePath:(LynxResourceRequest*)request
                           onComplete:(LynxGenericResourcePathCompletionBlock)callback {
  return nil;
}

@end

@interface MockDynamicComponentFetcher : NSObject <LynxDynamicComponentFetcher>

@property(nonatomic, assign) BOOL fetchedOnMainThread;
@property(nonatomic, assign) BOOL waitForContinueSignal;
@property(nonatomic, strong) dispatch_semaphore_t fetchStartedSemaphore;
@property(nonatomic, strong) dispatch_semaphore_t continueSemaphore;

@end

@implementation MockDynamicComponentFetcher

- (instancetype)init {
  if (self = [super init]) {
    _fetchStartedSemaphore = dispatch_semaphore_create(0);
    _continueSemaphore = dispatch_semaphore_create(0);
  }
  return self;
}

- (void)loadDynamicComponent:(NSString*)url withLoadedBlock:(onComponentLoaded)block {
  self.fetchedOnMainThread = [NSThread isMainThread];
  dispatch_semaphore_signal(self.fetchStartedSemaphore);
  if (self.waitForContinueSignal) {
    dispatch_semaphore_wait(self.continueSemaphore, DISPATCH_TIME_FOREVER);
  }
  NSData* data = [@"unit_test_bundle" dataUsingEncoding:NSUTF8StringEncoding];
  block(data, nil);
}

@end

@interface MockLynxViewClient : NSObject <LynxViewLifecycle, LynxBackgroundRuntimeLifecycle>

- (instancetype)init:(XCTestExpectation*)expectation;

@end

@implementation MockLynxViewClient {
  XCTestExpectation* _expectation;
}

- (instancetype)init:(XCTestExpectation*)expectation {
  if (self = [super init]) {
    _expectation = expectation;
  }
  return self;
}

- (void)lynxView:(LynxView*)view didRecieveError:(NSError*)error {
  [self checkLynxError:error];
}

- (void)runtime:(LynxBackgroundRuntime*)runtime didReceiveError:(NSError*)error {
  [self checkLynxError:error];
}

- (void)checkLynxError:(NSError*)error {
  if ([error code] == EBLynxResourceExternalResource) {
    LynxError* resourceError = (LynxError*)error;
    XCTAssertEqualObjects(resourceError.rootCause, @"Failed to load local script: test");
    NSDictionary* json =
        [NSJSONSerialization JSONObjectWithData:[resourceError.userInfo[LynxErrorUserInfoKeyMessage]
                                                    dataUsingEncoding:NSUTF8StringEncoding]
                                        options:0
                                          error:nil];
    XCTAssertEqualObjects(json[@"root_cause"], resourceError.rootCause);
    [_expectation fulfill];
  }
}

@end

@interface LynxTemplateRender (UnitTest)

- (lynx::shell::LynxShell*)getShell;

@end

@implementation LynxTemplateRender (UnitTest)

- (lynx::shell::LynxShell*)getShell {
  return shell_.get();
}

@end

@interface LynxResourceLoaderDarwinUnitTest : LynxUnitTest
@property XCTestExpectation* onErrorExpectation;
@end

@implementation LynxResourceLoaderDarwinUnitTest

- (void)testLoadFrameLynxMLThroughPlatformLoaderSkipsVerification {
  NSString* url = @"https://example.com/frame.lynxml";
  NSData* source = [@"<!doctype lynx><lynx><script thread=\"main\">globalThis.frameLoaded = "
                    @"true;</script></lynx>" dataUsingEncoding:NSUTF8StringEncoding];
  __block NSInteger fetchCalls = 0;
  __block NSInteger verificationCalls = 0;
  XCTestExpectation* completed = [self expectationWithDescription:@"frame bundle loaded"];
  id security = OCMProtocolMock(@protocol(LynxServiceSecurityProtocol));
  LynxVerificationResult* rejected = [[LynxVerificationResult alloc] init];
  rejected.verified = NO;
  for (auto type : {LynxTASMTypeTemplate, LynxTASMTypeDynamicComponent}) {
    OCMStub([security verifyTASM:[OCMArg any] target:nil url:[OCMArg any] type:type])
        .andDo(^(NSInvocation* invocation) {
          ++verificationCalls;
        })
        .andReturn(rejected);
  }
  id services = OCMClassMock([LynxServices class]);
  OCMStub(ClassMethod([services getInstanceWithProtocol:@protocol(LynxServiceSecurityProtocol)]))
      .andReturn(security);
  @try {
    XCTAssertEqual(LynxService(LynxServiceSecurityProtocol), security);
    id fetcher = OCMProtocolMock(@protocol(LynxTemplateResourceFetcher));
    OCMStub([fetcher fetchTemplate:[OCMArg any] onComplete:[OCMArg any]])
        .andDo(^(NSInvocation* invocation) {
          ++fetchCalls;
          __unsafe_unretained LynxResourceRequest* request;
          [invocation getArgument:&request atIndex:2];
          XCTAssertEqualObjects(request.url, url);
          XCTAssertEqual(request.type, LynxResourceTypeDynamicComponent);
          __unsafe_unretained LynxTemplateResourceCompletionBlock callback;
          [invocation getArgument:&callback atIndex:3];
          callback([[LynxTemplateResource alloc] initWithNSData:source], nil);
          // Wait until the real loader has decoded and cached the response.
          [completed fulfill];
        });
    auto resourceLoader =
        std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(nil, nil, fetcher, nil);
    auto bundleLoader = std::make_shared<lynx::tasm::LazyBundleLoader>(resourceLoader);
    const std::string frameUrl = [url UTF8String];
    bundleLoader->LoadFrameBundle(frameUrl);
    [self waitForExpectations:@[ completed ] timeout:5];

    XCTAssertEqual(fetchCalls, 1);
    XCTAssertEqual(verificationCalls, 0);
    auto bundle = bundleLoader->GetTemplateBundle(frameUrl);
    XCTAssertTrue(bundle.has_value() && bundle->IsCard() && bundle->GetContextBundle() != nullptr);
  } @finally {
    [services stopMocking];
  }
}

- (void)testFrameLynxMLSkipsOnlyBinaryVerification {
  const uint32_t header[] = {sizeof(uint32_t) * 2, lynx::template_codec::kQuickBinaryMagic};
  NSData* binary = [NSData dataWithBytes:header length:sizeof(header)];
  NSData* source = [@"<!doctype lynx><lynx><script thread=\"main\">globalThis.frameLoaded = "
                    @"true;</script></lynx>" dataUsingEncoding:NSUTF8StringEncoding];
  id services = OCMClassMock([LynxServices class]);
  __block id currentSecurity;
  OCMStub(ClassMethod([services getInstanceWithProtocol:@protocol(LynxServiceSecurityProtocol)]))
      .andDo(^(NSInvocation* invocation) {
        __unsafe_unretained id result = currentSecurity;
        [invocation setReturnValue:&result];
      });
  @try {
    for (NSData* data in @[ source, binary ]) {
      for (auto type :
           {lynx::pub::LynxResourceType::kFrame, lynx::pub::LynxResourceType::kLazyBundle}) {
        id security = OCMProtocolMock(@protocol(LynxServiceSecurityProtocol));
        currentSecurity = security;
        XCTAssertEqual(LynxService(LynxServiceSecurityProtocol), security);
        __block int verificationCalls = 0;
        LynxVerificationResult* rejected = [[LynxVerificationResult alloc] init];
        rejected.verified = NO;
        OCMStub([security verifyTASM:[OCMArg any]
                              target:nil
                                 url:[OCMArg any]
                                type:LynxTASMTypeDynamicComponent])
            .andDo(^(NSInvocation* invocation) {
              ++verificationCalls;
              __unsafe_unretained id result = rejected;
              [invocation setReturnValue:&result];
            });
        id fetcher = OCMProtocolMock(@protocol(LynxTemplateResourceFetcher));
        OCMStub([fetcher fetchTemplate:[OCMArg any] onComplete:[OCMArg any]])
            .andDo(^(NSInvocation* invocation) {
              __unsafe_unretained LynxResourceRequest* request;
              [invocation getArgument:&request atIndex:2];
              XCTAssertEqual(request.type, LynxResourceTypeDynamicComponent);
              __unsafe_unretained LynxTemplateResourceCompletionBlock callback;
              [invocation getArgument:&callback atIndex:3];
              callback([[LynxTemplateResource alloc] initWithNSData:data], nil);
            });
        id legacyFetcher = OCMProtocolMock(@protocol(LynxDynamicComponentFetcher));
        OCMStub([legacyFetcher loadDynamicComponent:[OCMArg any] withLoadedBlock:[OCMArg any]])
            .andDo(^(NSInvocation* invocation) {
              __unsafe_unretained onComponentLoaded callback;
              [invocation getArgument:&callback atIndex:3];
              callback(data, nil);
            });
        id provider = OCMProtocolMock(@protocol(LynxResourceProvider));
        OCMStub([provider request:[OCMArg any] onComplete:[OCMArg any]])
            .andDo(^(NSInvocation* invocation) {
              __unsafe_unretained LynxResourceLoadBlock callback;
              [invocation getArgument:&callback atIndex:3];
              callback([[LynxResourceResponse alloc] initWithData:data]);
            });
        LynxProviderRegistry* registry = [[LynxProviderRegistry alloc] init];
        [registry addLynxResourceProvider:LYNX_PROVIDER_TYPE_DYNAMIC_COMPONENT provider:provider];
        using Loader = lynx::shell::LynxResourceLoaderDarwin;
        for (const auto& loader : {std::make_shared<Loader>(nil, nil, fetcher, nil),
                                   std::make_shared<Loader>(nil, legacyFetcher, nil, nil),
                                   std::make_shared<Loader>(registry, nil, nil, nil)}) {
          verificationCalls = 0;
          const bool isXMLFrame = data == source && type == lynx::pub::LynxResourceType::kFrame;
          bool called = false;
          loader->LoadResource(
              {"https://example.com/resource", lynx::pub::LynxResourceType::kLazyBundle, true,
               type == lynx::pub::LynxResourceType::kFrame},
              [&](lynx::pub::LynxResourceResponse& response) {
                called = true;
                XCTAssertEqual(response.Success(), isXMLFrame);
                if (isXMLFrame) {
                  XCTAssertEqual(response.data.size(), source.length);
                }
              });
          XCTAssertTrue(called);
          XCTAssertEqual(verificationCalls, isXMLFrame ? 0 : 1);
        }
      }
    }
  } @finally {
    [services stopMocking];
  }
}

- (void)testLoadBytecode {
  Mock2GenericResourceFetcher* genericFetcher = [[Mock2GenericResourceFetcher alloc] init];
  auto loader =
      std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(nil, nil, nil, genericFetcher);
  auto request = lynx::pub::LynxResourceRequest{"bytecode_url",
                                                lynx::pub::LynxResourceType::kExternalByteCode};
  std::promise<std::string> promise;
  std::future<std::string> future = promise.get_future();
  loader->LoadBytecode(
      request, [promise = std::move(promise)](lynx::pub::LynxResourceResponse& response) mutable {
        promise.set_value(response.err_msg);
      });

  if (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    XCTAssertTrue(false);
  }
  XCTAssertTrue(future.get().length() > 0);
}

- (void)testLoadLazyBundleOffCurrentThreadWhenRequested {
  MockDynamicComponentFetcher* fetcher = [[MockDynamicComponentFetcher alloc] init];
  auto loader = std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(nil, fetcher, nil, nil);
  auto request = lynx::pub::LynxResourceRequest{"unit_test_url",
                                                lynx::pub::LynxResourceType::kLazyBundle, false};

  std::promise<std::tuple<bool, bool, size_t>> promise;
  std::future<std::tuple<bool, bool, size_t>> future = promise.get_future();
  loader->LoadResource(request, [fetcher, promise = std::move(promise)](
                                    lynx::pub::LynxResourceResponse& response) mutable {
    promise.set_value(std::make_tuple(fetcher.fetchedOnMainThread, [NSThread isMainThread],
                                      response.data.size()));
  });

  XCTAssertEqual(future.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  auto [fetch_on_main_thread, callback_on_main_thread, response_size] = future.get();
  XCTAssertFalse(fetch_on_main_thread);
  XCTAssertFalse(callback_on_main_thread);
  XCTAssertTrue(response_size > 0);
}

- (void)testOffThreadLoadKeepsLoaderAliveUntilQueuedWorkCompletes {
  MockDynamicComponentFetcher* fetcher = [[MockDynamicComponentFetcher alloc] init];
  fetcher.waitForContinueSignal = YES;
  auto loader = std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(nil, fetcher, nil, nil);
  std::weak_ptr<lynx::shell::LynxResourceLoaderDarwin> weak_loader = loader;
  auto request = lynx::pub::LynxResourceRequest{"unit_test_url",
                                                lynx::pub::LynxResourceType::kLazyBundle, false};

  std::promise<size_t> promise;
  std::future<size_t> future = promise.get_future();
  loader->LoadResource(
      request, [promise = std::move(promise)](lynx::pub::LynxResourceResponse& response) mutable {
        promise.set_value(response.data.size());
      });

  XCTAssertEqual(dispatch_semaphore_wait(fetcher.fetchStartedSemaphore,
                                         dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)),
                 0);

  loader.reset();
  XCTAssertFalse(weak_loader.expired());

  dispatch_semaphore_signal(fetcher.continueSemaphore);

  XCTAssertEqual(future.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  XCTAssertTrue(future.get() > 0);

  // The callback can finish before the queued work releases its strong reference.
  NSPredicate* loaderReleased =
      [NSPredicate predicateWithBlock:^BOOL(id evaluatedObject, NSDictionary* bindings) {
        (void)evaluatedObject;
        (void)bindings;
        return weak_loader.expired();
      }];
  [self expectationForPredicate:loaderReleased evaluatedWithObject:nil handler:nil];
  [self waitForExpectationsWithTimeout:2 handler:nil];
  XCTAssertTrue(weak_loader.expired());
}

- (void)testReportErrorToLynxView {
  // create a LynxView and LynxViewClient
  _onErrorExpectation = [self expectationWithDescription:@"onReceiveError"];
  LynxView* lynxView = [[LynxView alloc] init];
  MockLynxViewClient* client = [[MockLynxViewClient alloc] init:_onErrorExpectation];
  [lynxView addLifecycleClient:client];

  // invoke LynxResourceLoader.reportError
  lynx::shell::LynxShell* shell = [[lynxView templateRender] getShell];
  [self invokeReportError:shell->runtime_actor_];

  // wait to receive error
  [self await];
}

- (void)testReportErrorToBackground {
  // create a BackgroundRuntime and BackgroundRuntimeClient
  _onErrorExpectation = [self expectationWithDescription:@"onReceiveError"];
  LynxBackgroundRuntime* backgroundRuntime =
      [[LynxBackgroundRuntime alloc] initWithOptions:[[LynxBackgroundRuntimeOptions alloc] init]];
  MockLynxViewClient* client = [[MockLynxViewClient alloc] init:_onErrorExpectation];
  [backgroundRuntime addLifecycleClient:client];

  // invoke LynxResourceLoader.reportError
  [self invokeReportError:[backgroundRuntime runtimeActor]];

  // wait to receive error
  [self await];
}

- (void)await {
  [self waitForExpectationsWithTimeout:5
                               handler:^(NSError* error) {
                                 if (error) {
                                   NSLog(@"Timeout Error: %@", error);
                                 }
                               }];
}

- (void)invokeReportError:
    (const std::shared_ptr<lynx::shell::LynxActor<lynx::shell::BTSRuntime>>&)runtime {
  lynx::runtime::TemplateDelegate* delegate = runtime->impl_->delegate_.get();
  lynx::shell::BTSRuntimeMediator* runtime_mediator =
      static_cast<lynx::shell::BTSRuntimeMediator*>(delegate);
  runtime_mediator->external_resource_loader_->LoadJSSource("test");
}

@end

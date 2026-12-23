// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxHttpRequest.h>
#import <Lynx/LynxHttpStreamingDelegate.h>
#import <LynxServiceAPI/ServiceAPI.h>

@protocol LynxHttpInterceptor
// TODO(huzhanbo.luc): let interceptRequest support streaming response by chunk

- (LynxHttpResponse*)interceptRequest:(LynxHttpRequest*)request;

- (void)onRequest:(LynxHttpRequest*)request;

- (void)onResponse:(LynxHttpResponse*)response withRequest:(LynxHttpRequest*)request;

@optional
/// Takes precedence over interceptRequest:. Return NO to decline without calling completion.
/// Return YES to handle the request and call completion exactly once, inline or later on any
/// thread. A nonnull response conveys the final result, including failures and timeouts.
/// As with interceptRequest:, a streaming hit only invokes the response callback; it does not emit
/// stream data or an end event.
/// Only if all interceptors decline does the service run the hooks and send the network request.
- (BOOL)interceptRequest:(LynxHttpRequest*)request
              completion:(LynxHttpInterceptionCompletion)completion;

@end

typedef void (^LynxHttpCallback)(LynxHttpResponse* result);

@protocol LynxServiceHttpProtocol <LynxServiceProtocol>

- (void)invokeWithRequest:(LynxHttpRequest*)request callback:(LynxHttpCallback)callback;

- (void)invokeStreamingWithRequest:(LynxHttpRequest*)request
                          callback:(LynxHttpCallback)callback
                      withDelegate:(LynxHttpStreamingDelegate*)delegate;

- (BOOL)setHttpInterceptor:(id<LynxHttpInterceptor>)interceptor;

@optional
/// Appends an interceptor after the single interceptor installed with setHttpInterceptor:.
/// Each request uses the registration order at its start. Duplicate registrations return NO.
- (BOOL)addHttpInterceptor:(id<LynxHttpInterceptor>)interceptor;

@end

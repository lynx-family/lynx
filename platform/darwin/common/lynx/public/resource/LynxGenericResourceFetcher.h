// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DARWIN_COMMON_LYNX_RESOURCE_LYNXGENERICRESOURCEFETCHER_H_
#define DARWIN_COMMON_LYNX_RESOURCE_LYNXGENERICRESOURCEFETCHER_H_

#import <Lynx/LynxResourceHandle.h>
#import <Lynx/LynxResourceRequest.h>
#import <Lynx/LynxResourceResponse.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^LynxGenericResourceCompletionBlock)(NSData *_Nullable data,
                                                   NSError *_Nullable error);
typedef void (^LynxGenericResourceResponseBlock)(LynxResourceResponse *_Nonnull response);
typedef void (^LynxGenericResourcePathCompletionBlock)(NSString *_Nullable path,
                                                       NSError *_Nullable error);
typedef void (^LynxGenericResourceHandleCompletionBlock)(LynxResourceHandle *_Nullable handle,
                                                         NSError *_Nullable error);

@protocol LynxResourceStreamLoadDelegate <NSObject>
@required
/// Load process started
/// @param contentLength total length or -1 means unknown
- (void)onStart:(NSInteger)contentLength;

// Load process return part of data
/// @param data
/// May be called once or more
- (void)onData:(nullable NSData *)data;

/// Load process ended
- (void)onEnd;

/// Load ended with error
- (void)onError:(nullable NSString *)msg;

@end

/**
 * @apidoc
 * @brief `LynxGenericResourceFetcher` is defined inside `LynxEngine`
 * and injected from outside to implement a general resource loading interface.
 * It is used inside LynxEngine for resource loading capabilities of components such as `Text`
 */
@protocol LynxGenericResourceFetcher <NSObject>

/**
 * @apidoc
 * @brief `LynxEngine` internally calls this method to obtain the general
 * resource content, and the return result is required to be the resource content `NSData*` type.
 *
 * @param request Request for the requiring resource.
 * @param callback Contents of the requiring resource.
 * @note This method must be implemented.
 */
@required
- (dispatch_block_t)fetchResource:(nonnull LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock _Nonnull)callback;

/**
 * @apidoc
 * @brief `LynxEngine` internally calls this method to obtain the path of the common
 * resource on the local disk, and the return result is required to be of `String` type.
 *
 * @param request Request for the requiring resource.
 * @param callback Path on the disk of the requiring resource.
 * @note This method must be implemented.
 */
@required
- (dispatch_block_t)fetchResourcePath:(nonnull LynxResourceRequest *)request
                           onComplete:(LynxGenericResourcePathCompletionBlock _Nonnull)callback;

/**
 * @apidoc
 * @brief Same as `fetchResource:onComplete:`, but passes the result as a `LynxResourceResponse`,
 * which can also carry additional information about the response, such as how the data was
 * obtained.
 *
 * On success, `data` of the response is the resource content as `NSData*`; on failure, `error`
 * describes the failure. `extra` may be nil. Lynx passes it to the caller without reading it; its
 * keys and values are agreed between the fetcher and the caller. A caller that needs this
 * information uses this method when the fetcher implements it, and `fetchResource:onComplete:`
 * otherwise. An implementation must load the resource the same way as `fetchResource:onComplete:`.
 *
 * @param request Request for the requiring resource.
 * @param callback The response of the requiring resource.
 * @note This method is optional to be implemented.
 */
@optional
- (_Nullable dispatch_block_t)fetchResource:(nonnull LynxResourceRequest *)request
                                 onResponse:(LynxGenericResourceResponseBlock _Nonnull)callback;

/**
 * @apidoc
 * @brief `LynxEngine` internally calls this method to acquire the bytecode content of the
 * input request, and the return result is required to be the resource content `NSData*` type.
 *
 * @param request Request for the requiring resource.
 * @param callback Contents of the requiring resource.
 * @note This method is optional to be implemented.
 *
 * @Since 3.6
 */
@optional
- (dispatch_block_t)fetchBytecode:(nonnull LynxResourceRequest *)request
                       onComplete:(LynxGenericResourceCompletionBlock _Nonnull)callback;

/**
 * @apidoc
 * @brief `LynxEngine` calls this method to obtain bytecode through a reusable resource handle.
 *
 * Returning `NO` declines the request and must not invoke `callback`; Lynx then calls
 * `fetchBytecode:onComplete:`. Returning `YES` accepts the request and requires exactly one
 * callback. Lynx shares ownership of a successful handle during the callback, so the provider may
 * invalidate or reuse its handle after the callback returns.
 *
 * @param request Request for the requiring resource.
 * @param callback Resource handle for the requiring resource.
 * @return Whether this method accepted responsibility for the request.
 * @note This method is optional to be implemented.
 */
@optional
- (BOOL)fetchBytecodeHandle:(nonnull LynxResourceRequest *)request
                 onComplete:(LynxGenericResourceHandleCompletionBlock _Nonnull)callback;

/**
 * @apidoc
 * @brief `LynxEngine` internally calls this method to obtain resource content in a streaming
 * manner.
 *
 * @param request Request for the requiring resource.
 * @param delegate Streaming of the requiring resource.
 * @note This method is optional to be implemented.
 */
@optional
- (dispatch_block_t)fetchStream:(nonnull LynxResourceRequest *)request
                     withStream:(nonnull id<LynxResourceStreamLoadDelegate>)delegate;

@end

NS_ASSUME_NONNULL_END

#endif  // DARWIN_COMMON_LYNX_RESOURCE_LYNXGENERICRESOURCEFETCHER_H_

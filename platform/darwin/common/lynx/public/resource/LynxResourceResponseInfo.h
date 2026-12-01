// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DARWIN_COMMON_LYNX_RESOURCE_LYNXRESOURCERESPONSEINFO_H_
#define DARWIN_COMMON_LYNX_RESOURCE_LYNXRESOURCERESPONSEINFO_H_

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * Where the data of a completed resource request came from.
 */
typedef NS_ENUM(NSInteger, LynxResourceSource) {
  // The fetcher did not report a source.
  LynxResourceSourceUnknown = 0,
  // A memory cache of the current process.
  LynxResourceSourceMemory,
  // A cache on local disk, including entries the server confirmed as still valid.
  LynxResourceSourceDiskCache,
  // A resource package delivered to the device before the request.
  LynxResourceSourceOffline,
  // A resource bundled with the application.
  LynxResourceSourceBuiltin,
  // Downloaded over the network for this request.
  LynxResourceSourceNetwork,
};

/**
 * Describes how a fetcher obtained the data of a completed resource request.
 * Callers use it for diagnostics only.
 */
@interface LynxResourceResponseInfo : NSObject

@property(nonatomic, readonly, assign) LynxResourceSource source;

// Whether the request shared the result of an identical request that was already in progress.
@property(nonatomic, readonly, assign) BOOL requestReused;

- (instancetype)initWithSource:(LynxResourceSource)source requestReused:(BOOL)requestReused;

@end

NS_ASSUME_NONNULL_END

#endif  // DARWIN_COMMON_LYNX_RESOURCE_LYNXRESOURCERESPONSEINFO_H_

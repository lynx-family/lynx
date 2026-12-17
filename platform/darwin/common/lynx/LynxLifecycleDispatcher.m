// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxEnv.h>
#import <Lynx/LynxEventReporter.h>
#import <Lynx/LynxLifecycleDispatcher.h>
#import <Lynx/LynxView+Internal.h>
#import <Lynx/LynxViewClient.h>
#import <Lynx/LynxWeakProxy.h>
#import <objc/runtime.h>

static const NSPointerFunctionsOptions kLynxEventClientOptions =
    NSPointerFunctionsWeakMemory | NSPointerFunctionsObjectPointerPersonality;

static id<LynxViewLifecycle> LynxEventReceiver(id client) {
  if (object_getClass(client) == LynxWeakProxy.class) {
    return ((LynxWeakProxy*)client).target;
  }
  return client;
}

@implementation LynxLifecycleDispatcher {
  NSHashTable<id<LynxViewBaseLifecycle>>* _innerLifecycleClients;
  NSHashTable<id<LynxViewBaseLifecycle>>* _lynxEventClients;
}

- (instancetype)init {
  self = [super init];
  if (self) {
    _innerLifecycleClients = [NSHashTable hashTableWithOptions:NSPointerFunctionsWeakMemory];
    _instanceId = kUnknownInstanceId;
  }

  return self;
}

- (void)dummyMethod {
};

- (void)addLifecycleClient:(id<LynxViewBaseLifecycle>)lifecycleClient {
  @synchronized(self) {
    if (lifecycleClient && ![_innerLifecycleClients containsObject:lifecycleClient]) {
      [_innerLifecycleClients addObject:lifecycleClient];
      if ([LynxEventReceiver(lifecycleClient) respondsToSelector:@selector(onLynxEvent:)]) {
        if (_lynxEventClients == nil) {
          _lynxEventClients = [NSHashTable hashTableWithOptions:kLynxEventClientOptions];
        }
        [_lynxEventClients addObject:lifecycleClient];
      }
    }
  }
}

- (void)removeLifecycleClient:(id<LynxViewBaseLifecycle>)lifecycleClient {
  @synchronized(self) {
    if (lifecycleClient) {
      id registeredClient = [_innerLifecycleClients member:lifecycleClient] ?: lifecycleClient;
      [_innerLifecycleClients removeObject:registeredClient];
      [_lynxEventClients removeObject:registeredClient];
    }
  }
}

- (BOOL)hasLynxEventListener {
  @synchronized(self) {
    for (id client in _lynxEventClients) {
      id receiver = LynxEventReceiver(client);
      // The page dispatcher also forwards clients registered on LynxEnv.
      if (receiver != nil && (object_getClass(receiver) != LynxLifecycleDispatcher.class ||
                              [(LynxLifecycleDispatcher*)receiver hasLynxEventListener])) {
        return YES;
      }
    }
  }
  return NO;
}

- (void)onLynxEvent:(LynxEventDetail*)event {
  NSArray* clients;
  @synchronized(self) {
    clients = _lynxEventClients.allObjects;
  }
  for (id client in clients) {
    [LynxEventReceiver(client) onLynxEvent:event];
  }
}

- (NSArray<id<LynxViewBaseLifecycle>>*)lifecycleClients {
  NSMutableArray<id<LynxViewBaseLifecycle>>* clients = [[NSMutableArray alloc] init];
  @synchronized(self) {
    @autoreleasepool {
      for (id<LynxViewBaseLifecycle> client in _innerLifecycleClients) {
        [clients addObject:client];
      }
    }
  }

  return clients;
}

- (void)lynxView:(LynxView*)view didRecieveError:(NSError*)error {
  // Client will retrieve error info through LynxError.userInfo.
  // We invoke 'userInfo' to pre-generate the json string cache
  // for LynxError to avoid race conditions in clients.
  if (!error || !error.userInfo) {
    return;
  }

  NSArray* allLifecycleClients = self.lifecycleClients;
  [allLifecycleClients
      enumerateObjectsUsingBlock:^(id _Nonnull client, NSUInteger idx, BOOL* _Nonnull stop) {
        if ([client respondsToSelector:@selector(lynxView:didRecieveError:)] ||
            [client isKindOfClass:LynxLifecycleDispatcher.class]) {
          [client lynxView:view didRecieveError:error];
        }
      }];
}

- (void)forwardInvocation:(NSInvocation*)invocation {
  SEL sel = invocation.selector;

  NSArray* allLifecycleClients = self.lifecycleClients;
  [allLifecycleClients enumerateObjectsUsingBlock:^(id _Nonnull client, NSUInteger idx,
                                                    BOOL* _Nonnull stop) {
    if ([client respondsToSelector:sel] || [client isKindOfClass:LynxLifecycleDispatcher.class]) {
      [invocation invokeWithTarget:client];
    }
  }];
}

// issue: #1510
// see https://developer.apple.com/documentation/objectivec/nsobject/1571955-forwardinvocation
// CAUTION:
// To respond to methods that your object does not itself recognize, you must override
// methodSignatureForSelector: If methodSignatureForSelector: is not overrided, an exception with
// message: unrecognized selector sent to instance will be thrown
- (NSMethodSignature*)methodSignatureForSelector:(SEL)sel {
  for (id sub in self.lifecycleClients) {
    if ([sub respondsToSelector:sel]) {
      NSMethodSignature* signature = [sub methodSignatureForSelector:sel];
      if (signature) {
        return signature;
      }
    }
  }
  return [LynxLifecycleDispatcher instanceMethodSignatureForSelector:@selector(dummyMethod)];
}

#if OS_OSX
- (void)lynxViewDidConstructJSRuntime:(LynxView*)view {
  for (id sub in self.lifecycleClients) {
    [sub lynxViewDidConstructJSRuntime:view];
  }
}
#endif

@end

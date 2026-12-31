// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <XElement/LynxAnimaXAbility.h>

NS_ASSUME_NONNULL_BEGIN

@interface LynxAnimaXAbility ()

// Registers the services that load resources for the page of context. The
// component and the preload module both call it, so they load the same way.
- (void)registerResourceServicesWithContext:(LynxUIContext *)context;

@end

NS_ASSUME_NONNULL_END

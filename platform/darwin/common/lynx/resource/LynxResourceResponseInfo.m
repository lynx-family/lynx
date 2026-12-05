// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxResourceResponseInfo.h>

@implementation LynxResourceResponseInfo

- (instancetype)initWithSource:(LynxResourceSource)source requestReused:(BOOL)requestReused {
  if (self = [super init]) {
    _source = source;
    _requestReused = requestReused;
  }
  return self;
}

@end

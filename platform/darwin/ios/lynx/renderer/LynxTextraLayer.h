// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <UIKit/UIKit.h>

@class LynxRendererContext;

@interface LynxTextraLayer : CALayer <CALayerDelegate>

- (instancetype)initWithTextID:(int32_t)textID
               rendererContext:(LynxRendererContext *)rendererContext;
- (instancetype)initWithTextID:(int32_t)textID
               rendererContext:(LynxRendererContext *)rendererContext
                         scale:(CGFloat)scale;

@end

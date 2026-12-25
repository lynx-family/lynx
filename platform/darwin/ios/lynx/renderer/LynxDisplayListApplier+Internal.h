// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "gfx/public/display_list.h"

namespace lynx::tasm {
struct ScrollProjection;
}

@protocol LynxRendererHost;
@class LynxRendererContext;

@interface LynxDisplayListApplier : NSObject

- (instancetype)initWithView:(UIView<LynxRendererHost> *)view
                  andContext:(LynxRendererContext *)context;

- (void)applyDisplayList:(lynx::tasm::DisplayList *)list;
- (void)updateScrollClip:(const lynx::tasm::ScrollProjection &)projection;

- (void)applyClipPathProperty:(const lynx::tasm::SubtreeProperty &)property
                     fromList:(const lynx::tasm::DisplayList *)list;

- (void)detachHostDecorationLayers;

- (void)reattachHostDecorationLayers;

- (void)syncHostDecorationLayers;

- (void)updateScrollClipOrigin:(CGPoint)origin;

- (void)onRebuildSubRenderers;

- (void)reset;

@end

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxRenderer.h>

// Layout hooks for native components hosted by the renderer.
@interface LynxRenderer ()

// Publish direct renderer children after their native container lays out or scrolls.
- (void)publishNativeChildGeometryForPages:(BOOL)pages includeOrder:(BOOL)includeOrder;

// Synchronize children mounted outside their logical parent by native containers.
- (void)publishLayoutPosition:(CGPoint)position;
- (void)publishIsOnTree:(BOOL)isOnTree;
- (void)publishSiblingOrder:(int32_t)order;

// Update the renderer when a component positions an inline view.
- (void)updateRendererLayoutFrame:(CGRect)frame;

// Align decorations with the host after its geometry changes.
- (void)syncHostDecorationLayers;

@end

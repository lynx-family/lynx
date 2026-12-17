// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxRenderer.h>
#import <QuartzCore/QuartzCore.h>
#ifdef __cplusplus
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "gfx/public/display_list.h"

namespace lynx::tasm {
void UpdateScrollClipOrigin(CALayer *layer, CGPoint origin);
void UpdateScrollClip(CALayer *layer, CGRect clip, const ScrollProjection::Outline *outline);
}  // namespace lynx::tasm
#endif

// The projected viewport can extend beyond the bounds of a scroll host.
@interface LynxScrollClipLayer : CAShapeLayer
@end

@interface LynxRenderer ()

#ifdef __cplusplus
- (void)setPlatformRenderer:(const lynx::fml::WeakPtr<lynx::tasm::PlatformRenderer> &)renderer;

- (void)updateDisplayList:(lynx::tasm::DisplayList *)list;
- (void)applyScrollProjection:(const lynx::tasm::ScrollProjection &)projection;

- (lynx::tasm::DisplayList *)getDisplayList;
#endif

@property(nonatomic, assign) CGSize scrollContentSize;
@property(nonatomic, assign) BOOL usesWebPositioning;
@property(nonatomic, assign) BOOL splitScrollClip;

- (void)publishLayoutPosition:(CGPoint)position;
- (void)publishScrollOffset:(CGPoint)offset;
- (BOOL)hasScrollProjection;
- (UIView *)projectedScrollView;
- (void)publishStickyOffset:(CGPoint)offset;
- (void)publishIsOnTree:(BOOL)isOnTree;
- (void)publishSiblingOrder:(int32_t)order;

- (void)detachHostDecorationLayers;

- (void)reattachHostDecorationLayers;

- (void)syncHostDecorationLayers;

- (CGPoint)rendererLayoutOrigin;

- (void)updateRendererLayoutFrame:(CGRect)frame;

- (void)updateRendererLayoutSize:(CGSize)size;

- (void)updateRendererLayoutCenter:(CGPoint)center;

- (void)updateLayoutOffsetIfNeeded:(CGPoint)offset;

// SubtreeProperties support
#ifdef __cplusplus
- (void)applySubtreeProperties:(const lynx::tasm::SubtreeProperty *)properties count:(size_t)count;
#endif
- (void)applyTransform:(const float *)transform;
- (void)applyOpacity:(float)opacity;
- (void)applyFilter:(int32_t)type amount:(float)amount;

@end

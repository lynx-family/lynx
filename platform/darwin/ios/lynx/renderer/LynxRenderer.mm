// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxDisplayListApplier+Internal.h>
#import <Lynx/LynxRenderer+Internal.h>
#import <Lynx/LynxRenderer.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxRendererHost.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIView.h>

#import "LynxFilterUtil.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_darwin.h"

namespace {

void UseTopLeftAnchorAtLayoutOrigin(UIView* view, CGPoint layout_origin) {
  CALayer* layer = view.layer;
  if (layer == nil) {
    return;
  }

  layer.anchorPoint = CGPointZero;
  layer.position = layout_origin;
}

}  // namespace

@implementation LynxRenderer {
  __weak UIView<LynxRendererHost>* _host;
  LynxDisplayListApplier* _applier;
  LynxRendererContext* _renderer_context;

  lynx::tasm::DisplayList* list_;

  CGRect layout_frame_;
  CGPoint scroll_offset_;
  int32_t sign_;
  lynx::fml::WeakPtr<lynx::tasm::PlatformRenderer> platform_renderer_;
}

- (instancetype)initWithRenderHost:(UIView<LynxRendererHost>*)host
                           andSign:(int32_t)sign
                        andContext:(LynxRendererContext*)context {
  self = [super init];
  if (self) {
    _host = host;
    sign_ = sign;
    _renderer_context = context;
    layout_frame_ = host != nil ? host.frame : CGRectZero;
  }
  return self;
}

- (void)setPlatformRenderer:(const lynx::fml::WeakPtr<lynx::tasm::PlatformRenderer>&)renderer {
  platform_renderer_ = renderer;
}

- (void)publishLayoutPosition:(CGPoint)position {
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateLayoutPosition(position.x, position.y);
  }
}

- (BOOL)hasScrollProjection {
  if constexpr (!lynx::kSupportsWebPositioning) return NO;
  if (!CGPointEqualToPoint(scroll_offset_, CGPointZero)) return YES;
  // Even at offset zero, a later scroll needs the current layout origin.
  auto* renderer = platform_renderer_.get();
  return renderer && renderer->GetPlatformState()->scroll_projection;
}

- (UIView*)projectedScrollView {
  if constexpr (!lynx::kSupportsWebPositioning) return nil;
  using lynx::tasm::PlatformRendererDarwin;
  auto* renderer = static_cast<PlatformRendererDarwin*>(platform_renderer_.get());
  if (!renderer || !renderer->GetPlatformState()->scroll_projection) return nil;
  auto* source = static_cast<PlatformRendererDarwin*>(renderer->GetProjectedScrollParent());
  return source ? source->GetUIView() : nil;
}

- (void)publishScrollOffset:(CGPoint)offset {
  if (lynx::kSupportsWebPositioning && _usesWebPositioning && _host.layer.mask) {
    [_applier updateScrollClipOrigin:offset];
  }
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateScrollOffset(offset.x, offset.y);
  }
}

- (void)applyScrollProjection:(const lynx::tasm::ScrollProjection&)projection {
  if constexpr (!lynx::kSupportsWebPositioning) return;
  CALayer* layer = _host.layer;
  if (layer == nil) return;
  scroll_offset_ = CGPointMake(projection.offset[0], projection.offset[1]);
  // Keep the layout frame and CSS transform independent of scrolling. A
  // parent DrawView can republish the unscrolled origin at any time.
  CGPoint origin = layout_frame_.origin;
  layer.position =
      CGPointMake(origin.x + scroll_offset_.x + layer.anchorPoint.x * layer.bounds.size.width,
                  origin.y + scroll_offset_.y + layer.anchorPoint.y * layer.bounds.size.height);
  [_applier updateScrollClip:projection];
}

- (void)publishStickyOffset:(CGPoint)offset {
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateStickyOffset(offset.x, offset.y, true);
  }
}

- (void)publishIsOnTree:(BOOL)isOnTree {
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateIsOnTree(isOnTree);
  }
}

- (void)publishSiblingOrder:(int32_t)order {
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateSiblingOrder(order);
  }
}

- (int32_t)sign {
  return sign_;
}

- (UIView<LynxRendererHost>*)rendererHost {
  return _host;
}

- (LynxRendererContext*)context {
  return _renderer_context;
}

- (void)ensureLynxDisplayListApplier {
  if (_applier != nil) {
    return;
  }

  _applier = [[LynxDisplayListApplier alloc] initWithView:_host andContext:_renderer_context];
}

- (void)updateDisplayList:(lynx::tasm::DisplayList*)list {
  list_ = list;

  [self ensureLynxDisplayListApplier];

  [_applier applyDisplayList:list_];
  [_applier syncHostDecorationLayers];
}

- (lynx::tasm::DisplayList*)getDisplayList {
  return list_;
}

- (void)detachHostDecorationLayers {
  if (_applier == nil) {
    return;
  }
  [_applier detachHostDecorationLayers];
}

- (void)reattachHostDecorationLayers {
  if (_applier == nil) {
    return;
  }
  [_applier reattachHostDecorationLayers];
  [_applier syncHostDecorationLayers];
}

- (void)onRebuildSubRenderers {
  if (_applier == nil) {
    return;
  }

  [_applier onRebuildSubRenderers];
}

- (void)onSetFrame:(CGRect)frame {
}

- (CGPoint)rendererLayoutOrigin {
  return layout_frame_.origin;
}

- (void)updateRendererLayoutFrame:(CGRect)frame {
  layout_frame_ = frame;
  [self onSetFrame:frame];
}

- (void)updateRendererLayoutSize:(CGSize)size {
  layout_frame_.size = size;
  [self onSetFrame:layout_frame_];
}

- (void)updateRendererLayoutCenter:(CGPoint)center {
  layout_frame_.origin = CGPointMake(center.x - layout_frame_.size.width * 0.5f,
                                     center.y - layout_frame_.size.height * 0.5f);
  [self onSetFrame:layout_frame_];
}

- (void)updateLayoutOffsetIfNeeded:(CGPoint)offset {
  if (_host == nil) {
    return;
  }

  CALayer* layer = _host.layer;
  layout_frame_.origin = offset;
  if constexpr (lynx::kSupportsWebPositioning) {
    offset.x += scroll_offset_.x;
    offset.y += scroll_offset_.y;
  }
  CGRect layoutFrame;
  if (CATransform3DIsIdentity(layer.transform)) {
    layoutFrame = _host.frame;
    BOOL anchorPointChanged = !CGPointEqualToPoint(layer.anchorPoint, CGPointZero);
    BOOL originChanged = !CGPointEqualToPoint(layoutFrame.origin, offset);
    if (!anchorPointChanged && !originChanged) {
      return;
    }
    layoutFrame.origin = offset;
    layer.anchorPoint = CGPointZero;
    [_host setFrame:layoutFrame];
  } else {
    BOOL anchorPointChanged = !CGPointEqualToPoint(layer.anchorPoint, CGPointZero);
    BOOL positionChanged = !CGPointEqualToPoint(layer.position, offset);
    if (!anchorPointChanged && !positionChanged) {
      return;
    }
    layoutFrame = CGRectMake(offset.x, offset.y, layer.bounds.size.width, layer.bounds.size.height);
    layer.anchorPoint = CGPointZero;
    layer.position = offset;
  }

  layoutFrame.origin = layout_frame_.origin;
  [self updateRendererLayoutFrame:layoutFrame];
  [self syncHostDecorationLayers];
}

- (void)syncHostDecorationLayers {
  if (_applier == nil) {
    return;
  }
  [_applier syncHostDecorationLayers];
}

#pragma mark - SubtreeProperties

- (void)applySubtreeProperties:(const lynx::tasm::SubtreeProperty*)properties count:(size_t)count {
  if (!_host || count == 0 || properties == nullptr) {
    return;
  }

  bool needs_sync = false;
  for (size_t i = 0; i < count; i++) {
    const auto& prop = properties[i];

    if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kTransform) {
      [self applyTransform:prop.data.transform];
      needs_sync = true;
    } else if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kOpacity) {
      [self applyOpacity:prop.data.opacity];
      needs_sync = true;
    } else if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kFilter) {
      [self applyFilter:prop.data.filter.type amount:prop.data.filter.amount];
      needs_sync = true;
    }
  }

  if (needs_sync) {
    [self syncHostDecorationLayers];
  }
}

/**
 * Apply 4x4 transform matrix to the host view's layer.
 *
 * The input matrix from C++ Matrix44 is stored in column-major order:
 * [ m00 m10 m20 m30 ]  col 0: m[0], m[1], m[2], m[3]
 * [ m01 m11 m21 m31 ]  col 1: m[4], m[5], m[6], m[7]
 * [ m02 m12 m22 m32 ]  col 2: m[8], m[9], m[10], m[11]
 * [ m03 m13 m23 m33 ]  col 3: m[12], m[13], m[14], m[15]
 *
 * C++ uses column-vector convention (v' = M * v), where translation is in column 3.
 * CATransform3D uses row-vector convention (v' = v * M), where translation is in row 4.
 *
 * To convert, we need to transpose the matrix:
 * - C++ column 0 -> CATransform3D row 0
 * - C++ column 1 -> CATransform3D row 1
 * - C++ column 2 -> CATransform3D row 2
 * - C++ column 3 -> CATransform3D row 3 (translation)
 */
- (void)applyTransform:(const float*)m {
  if (!_host || m == nullptr) {
    return;
  }

  CATransform3D transform;

  // C++ column 0 -> CATransform3D row 0
  transform.m11 = m[0];  // m00
  transform.m12 = m[1];  // m10
  transform.m13 = m[2];  // m20
  transform.m14 = m[3];  // m30 (perspective X)

  // C++ column 1 -> CATransform3D row 1
  transform.m21 = m[4];  // m01
  transform.m22 = m[5];  // m11
  transform.m23 = m[6];  // m21
  transform.m24 = m[7];  // m31 (perspective Y)

  // C++ column 2 -> CATransform3D row 2
  transform.m31 = m[8];   // m02
  transform.m32 = m[9];   // m12
  transform.m33 = m[10];  // m22
  transform.m34 = m[11];  // m32 (perspective Z)

  // C++ column 3 -> CATransform3D row 3 (translation)
  transform.m41 = m[12];  // m03 (translate X)
  transform.m42 = m[13];  // m13 (translate Y)
  transform.m43 = m[14];  // m23 (translate Z)
  transform.m44 = m[15];  // m33

  CGRect frame = layout_frame_;
  if constexpr (lynx::kSupportsWebPositioning) {
    frame = CGRectOffset(frame, scroll_offset_.x, scroll_offset_.y);
  }
  CALayer* layer = _host.layer;
  if (CATransform3DIsIdentity(transform)) {
    // Restore ordinary UIKit geometry when a transform is removed. Keeping
    // the top-left anchor would make a later parent-assigned center move the
    // page by half of its size.
    layer.transform = transform;
    layer.anchorPoint = CGPointMake(0.5f, 0.5f);
    [_host setFrame:frame];
    return;
  }

  // FLR matrices already contain transform-origin. Restore the last renderer
  // layout origin instead of deriving it from transformed UIView geometry.
  UseTopLeftAnchorAtLayoutOrigin(_host, frame.origin);
  layer.transform = transform;
}

- (void)applyOpacity:(float)opacity {
  if (!_host) {
    return;
  }

  _host.alpha = MAX(0.0f, MIN(1.0f, opacity));
}

- (void)applyFilter:(int32_t)type amount:(float)amount {
  if (!_host) {
    return;
  }

  LynxFilterType filter_type = static_cast<LynxFilterType>(type);
  switch (filter_type) {
    case LynxFilterTypeNone:
      _host.layer.filters = nil;
      return;
    case LynxFilterTypeGrayScale:
      amount = MAX(0.0f, MIN(1.0f, 1.0f - amount));
      break;
    case LynxFilterTypeBrightness:
      amount = MAX(0.0f, MIN(2.0f, amount));
      break;
    case LynxFilterTypeContrast:
      amount = MAX(0.0f, MIN(3.0f, amount));
      break;
    case LynxFilterTypeSaturate:
      amount = MAX(0.0f, MIN(3.0f, amount));
      break;
    case LynxFilterTypeBlur:
    case LynxFilterTypeHueRotate:
      break;
  }

  id filter = [LynxFilterUtil getFilterWithType:filter_type filterAmount:amount];
  _host.layer.filters = filter ? @[ filter ] : nil;
}

// Override point for subclasses to handle attribute updates.
// Called when the native framework sends new props to this renderer.
- (void)updateAttributes:(NSDictionary*)props {
  // Subclasses should override this method to process props.
}

// Override point for subclasses to handle platform-specific extra data.
// Called when the shadow node sends extra data to this renderer.
- (void)updatePlatformExtraBundle:(id)data {
  // Subclasses should override this method to process extra data.
}

@end

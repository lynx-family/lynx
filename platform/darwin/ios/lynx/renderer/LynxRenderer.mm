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
#import <UIKit/UIScrollView.h>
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

// Map the child plane through the native wrappers, including cell transforms.
// A child's local hit coordinates start at its bounds origin. Wrapper bounds
// origins, in contrast, include any scrolling not represented in the event tree.
CATransform3D ChildTransform(UIView* child, UIView* root, CGPoint* position,
                             bool* transformedWrapper) {
  CATransform3D matrix = CATransform3DIdentity;
  for (UIView* view = child; view != root; view = view.superview) {
    CALayer* layer = view.layer;
    CGRect bounds = layer.bounds;
    CGPoint anchor = {bounds.size.width * layer.anchorPoint.x,
                      bounds.size.height * layer.anchorPoint.y};
    CGPoint origin = view == child ? CGPointZero : bounds.origin;
    position->x += layer.position.x - anchor.x - origin.x;
    position->y += layer.position.y - anchor.y - origin.y;
    if (view != child && !CATransform3DIsIdentity(layer.transform)) *transformedWrapper = true;
    matrix = CATransform3DConcat(
        matrix, CATransform3DMakeTranslation(-anchor.x - origin.x, -anchor.y - origin.y, 0));
    matrix = CATransform3DConcat(matrix, layer.transform);
    matrix = CATransform3DConcat(
        matrix, CATransform3DMakeTranslation(layer.position.x, layer.position.y, 0));
  }
  return matrix;
}

void PublishChildTransform(lynx::tasm::PlatformRenderer* child, UIView* view, UIView* root) {
  CGPoint position = CGPointZero;
  bool transformedWrapper = false;
  CATransform3D matrix = ChildTransform(view, root, &position, &transformedWrapper);
  // Native geometry includes the applied projection. Publish the unscrolled
  // origin so that later scrolls can reuse it without accumulating a delta.
  const auto* projection = lynx::kSupportsWebPositioning ? child->GetScrollProjection() : nullptr;
  child->UpdateLayoutPosition(position.x - (projection ? projection->offset[0] : 0),
                              position.y - (projection ? projection->offset[1] : 0));
  if (transformedWrapper) {
    matrix = CATransform3DConcat(matrix, CATransform3DMakeTranslation(-position.x, -position.y, 0));
    const float projected[] = {static_cast<float>(matrix.m11), static_cast<float>(matrix.m21),
                               static_cast<float>(matrix.m41), static_cast<float>(matrix.m12),
                               static_cast<float>(matrix.m22), static_cast<float>(matrix.m42),
                               static_cast<float>(matrix.m14), static_cast<float>(matrix.m24),
                               static_cast<float>(matrix.m44)};
    child->UpdateViewTransform(projected);
  } else {
    child->UpdateViewTransform(nullptr);
  }
}

// Compare the first different branches under their common native ancestor.
NSComparisonResult CompareNativeOrder(UIView* a, UIView* b) {
  if (a == b) return NSOrderedSame;
  UIView* left = a;
  UIView* right = b;
  while (left != right) {
    left = left ? left.superview : b;
    right = right ? right.superview : a;
  }
  UIView* common = left;
  if (common == a) return NSOrderedAscending;
  if (common == b) return NSOrderedDescending;
  while (a.superview != common) a = a.superview;
  while (b.superview != common) b = b.superview;
  const CGFloat zA = a.layer.zPosition;
  const CGFloat zB = b.layer.zPosition;
  if (zA != zB) return zA < zB ? NSOrderedAscending : NSOrderedDescending;
  NSArray* siblings = common.subviews;
  return [siblings indexOfObjectIdenticalTo:a] < [siblings indexOfObjectIdenticalTo:b]
             ? NSOrderedAscending
             : NSOrderedDescending;
}

}  // namespace

@implementation LynxRenderer {
  __weak UIView<LynxRendererHost>* _host;
  LynxDisplayListApplier* _applier;
  LynxRendererContext* _renderer_context;

  lynx::tasm::DisplayList* list_;

  CGRect layout_frame_;
  CGPoint projection_offset_;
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

- (void)publishNativeChildGeometryForPages:(BOOL)pages includeOrder:(BOOL)includeOrder {
  auto* parent = platform_renderer_.get();
  UIView* root = _host;
  if (!parent || !root) return;

  // Only a scroll host's own offset is consumed separately by the event tree.
  // Internal scroll views are wrappers and contribute to child positions below.
  if ([root isKindOfClass:UIScrollView.class]) {
    [self publishScrollOffset:((UIScrollView*)root).contentOffset];
  }
  NSMutableArray<UIView<LynxRendererHost>*>* ordered = includeOrder ? [NSMutableArray array] : nil;
  for (const auto& entry : parent->Children()) {
    auto* child = static_cast<lynx::tasm::PlatformRendererDarwin*>(entry.get());
    if (child->IsOverlay()) continue;
    UIView<LynxRendererHost>* view = child->GetUIView();
    BOOL attached = view && [view isDescendantOfView:root];
    child->UpdateIsOnTree(attached);
    if (!attached) continue;
    PublishChildTransform(child, view, root);
    if (pages) child->UpdateViewSize(view.bounds.size.width, view.bounds.size.height);
    [ordered addObject:view];
  }
  [ordered sortUsingComparator:^NSComparisonResult(UIView* a, UIView* b) {
    return CompareNativeOrder(a, b);
  }];
  int32_t rank = 0;
  for (UIView<LynxRendererHost>* view in ordered) [view.renderer publishSiblingOrder:rank++];
}

- (void)publishLayoutPosition:(CGPoint)position {
  if (auto* renderer = platform_renderer_.get()) {
    renderer->UpdateLayoutPosition(position.x, position.y);
  }
}

- (UIView*)projectedScrollView {
  if constexpr (!lynx::kSupportsWebPositioning) return nil;
  using lynx::tasm::PlatformRendererDarwin;
  auto* renderer = static_cast<PlatformRendererDarwin*>(platform_renderer_.get());
  if (!renderer) return nil;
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
  projection_offset_ = CGPointMake(projection.offset[0], projection.offset[1]);
  // Keep the layout frame and CSS transform independent of scrolling. A
  // parent DrawView can republish the unscrolled origin at any time.
  CGPoint origin = layout_frame_.origin;
  layer.position =
      CGPointMake(origin.x + projection_offset_.x + layer.anchorPoint.x * layer.bounds.size.width,
                  origin.y + projection_offset_.y + layer.anchorPoint.y * layer.bounds.size.height);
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
    if (isOnTree && !renderer->GetPlatformState()->scroll_offset) {
      UIView* host = _host;
      if ([host isKindOfClass:UIScrollView.class]) {
        [self publishScrollOffset:((UIScrollView*)host).contentOffset];
      }
    }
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
  if (list_ == nullptr) {
    [_applier syncHostDecorationLayers];
  }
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
    offset.x += projection_offset_.x;
    offset.y += projection_offset_.y;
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

static void ApplySubtreeProperties(LynxRenderer* renderer,
                                   const lynx::tasm::SubtreeProperty* properties, size_t count,
                                   const lynx::tasm::DisplayList* list) {
  if (!renderer->_host || count == 0 || properties == nullptr) {
    return;
  }

  bool needs_sync = false;
  for (size_t i = 0; i < count; i++) {
    const auto& prop = properties[i];

    if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kTransform) {
      [renderer applyTransform:prop.data.transform];
      needs_sync = true;
    } else if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kOpacity) {
      [renderer applyOpacity:prop.data.opacity];
      needs_sync = true;
    } else if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kFilter) {
      [renderer applyFilter:prop.data.filter.type amount:prop.data.filter.amount];
      needs_sync = true;
    } else if (prop.type == lynx::tasm::DisplayListSubtreePropertyOpType::kClipPath && list) {
      [renderer ensureLynxDisplayListApplier];
      [renderer->_applier applyClipPathProperty:prop fromList:list];
      needs_sync = true;
    }
  }

  if (needs_sync) {
    [renderer syncHostDecorationLayers];
  }
}

- (void)applySubtreePropertiesFromList:(const lynx::tasm::DisplayList*)list {
  if (list == nullptr) return;
  ApplySubtreeProperties(self, list->GetSubtreePropertiesData(), list->GetSubtreePropertiesSize(),
                         list);
}

- (void)applySubtreeProperties:(const lynx::tasm::SubtreeProperty*)properties count:(size_t)count {
  ApplySubtreeProperties(self, properties, count, nullptr);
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
    frame = CGRectOffset(frame, projection_offset_.x, projection_offset_.y);
  }
  CALayer* layer = _host.layer;
  if (CATransform3DIsIdentity(transform)) {
    // Restore ordinary UIKit geometry when a transform is removed. Keeping
    // the top-left anchor would make a later parent-assigned center move the
    // page by half of its size.
    layer.transform = transform;
    layer.anchorPoint = CGPointMake(0.5f, 0.5f);
    [_host setFrame:frame];
  } else {
    // FLR matrices already contain transform-origin.
    UseTopLeftAnchorAtLayoutOrigin(_host, frame.origin);
    layer.transform = transform;
  }

  // A transformed native wrapper cached the page's own transform as well.
  auto* child = static_cast<lynx::tasm::PlatformRendererDarwin*>(platform_renderer_.get());
  if (child && child->GetPlatformState()->view_transform) {
    UIView* root = child->GetParentView();
    if (root && [_host isDescendantOfView:root]) PublishChildTransform(child, _host, root);
  }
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

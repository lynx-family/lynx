// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxBackgroundDrawable.h>
#import <Lynx/LynxBackgroundUtils.h>
#import <Lynx/LynxContext+Internal.h>
#import <Lynx/LynxImageLoader.h>
#import <Lynx/LynxImageManager.h>
#import <Lynx/LynxRenderer+Internal.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxRendererHost.h>
#import <Lynx/LynxTextLayer.h>
#import <Lynx/LynxTextRenderManager.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/UIView+Lynx.h>
#import "LynxDisplayListApplier+Internal.h"
#import "LynxTextraLayer.h"

#include <cmath>
#include <limits>
#include <stack>
#include "base/include/vector.h"
#include "core/renderer/ui_wrapper/painting/ios/path_darwin.h"
#include "gfx/public/display_list_reader.h"
#include "gfx/public/rounded_rectangle.h"

// Drawing children retain their own bounds inside a container that follows host geometry.
@interface LynxHostDrawingContainerLayer : CALayer
@end

@implementation LynxHostDrawingContainerLayer
@end

@interface LynxAppliedClipMask : NSObject
@property(nonatomic, strong) CALayer *original;
@property(nonatomic, strong) CALayer *applied;
@end
@implementation LynxAppliedClipMask
@end

@interface LynxRendererContext (TextContentReuse)
// Stable while the context owns this Page; changes when the Page is replaced.
- (id)textBundleIdentityForID:(int32_t)textID;
@end

using namespace lynx;
using namespace lynx::tasm;

namespace {

CATransform3D LayerToRootTransform(CALayer *layer) {
  CATransform3D result = CATransform3DIdentity;
  while (layer.superlayer != nil) {
    CALayer *parent = layer.superlayer;
    CGRect bounds = layer.bounds;
    CATransform3D local = CATransform3DMakeTranslation(
        -bounds.origin.x - layer.anchorPoint.x * bounds.size.width,
        -bounds.origin.y - layer.anchorPoint.y * bounds.size.height, -layer.anchorPointZ);
    local = CATransform3DConcat(local, layer.transform);
    local = CATransform3DConcat(
        local, CATransform3DMakeTranslation(layer.position.x, layer.position.y, layer.zPosition));
    CGPoint center =
        CGPointMake(parent.bounds.origin.x + parent.anchorPoint.x * parent.bounds.size.width,
                    parent.bounds.origin.y + parent.anchorPoint.y * parent.bounds.size.height);
    CATransform3D children = CATransform3DMakeTranslation(-center.x, -center.y, 0);
    children = CATransform3DConcat(children, parent.sublayerTransform);
    children = CATransform3DConcat(children, CATransform3DMakeTranslation(center.x, center.y, 0));
    result = CATransform3DConcat(result, CATransform3DConcat(local, children));
    layer = parent;
  }
  return result;
}

CATransform3D PlanarTransform(CATransform3D transform) {
  CATransform3D planar = CATransform3DIdentity;
  planar.m11 = transform.m11;
  planar.m12 = transform.m12;
  planar.m14 = transform.m14;
  planar.m21 = transform.m21;
  planar.m22 = transform.m22;
  planar.m24 = transform.m24;
  planar.m41 = transform.m41;
  planar.m42 = transform.m42;
  planar.m44 = transform.m44;
  CGFloat magnitude = 0;
  for (CGFloat value : {planar.m11, planar.m12, planar.m14, planar.m21, planar.m22, planar.m24,
                        planar.m41, planar.m42, planar.m44}) {
    if (!std::isfinite(value)) return planar;
    magnitude = MAX(magnitude, ABS(value));
  }
  if (magnitude != 0) {
    planar.m11 /= magnitude;
    planar.m12 /= magnitude;
    planar.m14 /= magnitude;
    planar.m21 /= magnitude;
    planar.m22 /= magnitude;
    planar.m24 /= magnitude;
    planar.m41 /= magnitude;
    planar.m42 /= magnitude;
    planar.m44 /= magnitude;
  }
  return planar;
}

bool PlanarCoefficientsAreValid(CATransform3D transform) {
  bool nonzero = false;
  for (CGFloat value : {transform.m11, transform.m12, transform.m14, transform.m21, transform.m22,
                        transform.m24, transform.m41, transform.m42, transform.m44}) {
    if (!std::isfinite(value)) return false;
    nonzero |= value != 0;
  }
  return nonzero;
}

bool InvertPlanarTransform(CATransform3D transform, CATransform3D *inverse) {
  transform = PlanarTransform(transform);
  if (!PlanarCoefficientsAreValid(transform)) return false;
  CGFloat first = transform.m11 * (transform.m22 * transform.m44 - transform.m24 * transform.m42);
  CGFloat second = transform.m12 * (transform.m21 * transform.m44 - transform.m24 * transform.m41);
  CGFloat third = transform.m14 * (transform.m21 * transform.m42 - transform.m22 * transform.m41);
  CGFloat determinant = first - second + third;
  CGFloat cancellation = ABS(transform.m11 * transform.m22 * transform.m44) +
                         ABS(transform.m11 * transform.m24 * transform.m42) +
                         ABS(transform.m12 * transform.m21 * transform.m44) +
                         ABS(transform.m12 * transform.m24 * transform.m41) +
                         ABS(transform.m14 * transform.m21 * transform.m42) +
                         ABS(transform.m14 * transform.m22 * transform.m41);
  if (!std::isfinite(determinant) || determinant == 0 ||
      ABS(determinant) <= std::numeric_limits<CGFloat>::epsilon() * 8 * cancellation)
    return false;
  *inverse = PlanarTransform(CATransform3DInvert(transform));
  return PlanarCoefficientsAreValid(*inverse);
}

bool LayerCoordinateTransform(CALayer *source, CALayer *target, CATransform3D *transform) {
  CATransform3D targetInverse;
  if (!InvertPlanarTransform(PlanarTransform(LayerToRootTransform(target)), &targetInverse)) {
    return false;
  }
  *transform = PlanarTransform(
      CATransform3DConcat(PlanarTransform(LayerToRootTransform(source)), targetInverse));
  return PlanarCoefficientsAreValid(*transform);
}

bool MaskProjectionIsFinite(CGRect bounds, CATransform3D transform) {
  for (CGFloat x : {CGRectGetMinX(bounds), CGRectGetMaxX(bounds)}) {
    for (CGFloat y : {CGRectGetMinY(bounds), CGRectGetMaxY(bounds)}) {
      CGFloat w = x * transform.m14 + y * transform.m24 + transform.m44;
      CGFloat projectedX = x * transform.m11 + y * transform.m21 + transform.m41;
      CGFloat projectedY = x * transform.m12 + y * transform.m22 + transform.m42;
      if (!std::isfinite(w) || w <= 0 || !std::isfinite(projectedX / w) ||
          !std::isfinite(projectedY / w))
        return false;
    }
  }
  return true;
}

void SetMaskCoordinateSystem(CALayer *mask, CGRect bounds, CATransform3D transform) {
  if (CGRectIsEmpty(bounds) || CGRectIsNull(bounds) || CGRectIsInfinite(bounds)) {
    bounds = CGRectMake(0, 0, 1, 1);
  }
  // The anchor is coordinate zero, so transform maps the mask's original coordinates directly.
  mask.bounds = bounds;
  mask.anchorPoint =
      CGPointMake(-bounds.origin.x / bounds.size.width, -bounds.origin.y / bounds.size.height);
  mask.position = CGPointZero;
  if (transform.m44 > 0) {
    CATransform3D native = transform;
    native.m11 /= transform.m44;
    native.m12 /= transform.m44;
    native.m14 /= transform.m44;
    native.m21 /= transform.m44;
    native.m22 /= transform.m44;
    native.m24 /= transform.m44;
    native.m41 /= transform.m44;
    native.m42 /= transform.m44;
    native.m44 = 1;
    if (PlanarCoefficientsAreValid(native)) transform = native;
  }
  mask.transform = transform;
}

bool BorderValuesAreApproximatelyEqual(CGFloat lhs, CGFloat rhs) {
  constexpr CGFloat kBorderThreshold = 0.001f;
  return ABS(lhs - rhs) < kBorderThreshold;
}

bool HasApproximatelyUniformRadius(const RoundedRectangle &rect) {
  const CGFloat radius = rect.GetRadiusXTopLeft();
  return radius > 0.0f && BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusYTopLeft()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusXTopRight()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusYTopRight()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusXBottomRight()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusYBottomRight()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusXBottomLeft()) &&
         BorderValuesAreApproximatelyEqual(radius, rect.GetRadiusYBottomLeft());
}

// Renderer hosts need renderer callbacks and decoration-layer synchronization. Legacy LynxUI-backed
// views have no renderer, so update only their host geometry here.
bool UpdateLegacyViewLayoutOffsetIfNeeded(UIView *view, CGPoint offset) {
  if (view == nil) {
    return false;
  }

  CALayer *layer = view.layer;
  if (CATransform3DIsIdentity(layer.transform)) {
    CGRect frame = view.frame;
    if (CGPointEqualToPoint(frame.origin, offset)) {
      return false;
    }
    frame.origin = offset;
    [view setFrame:frame];
    return true;
  }

  // Legacy LynxUI stores transform-origin in anchorPoint. Move its untransformed
  // layout box without replacing that transform semantic.
  CGPoint position = CGPointMake(offset.x + layer.anchorPoint.x * layer.bounds.size.width,
                                 offset.y + layer.anchorPoint.y * layer.bounds.size.height);
  if (CGPointEqualToPoint(layer.position, position)) {
    return false;
  }
  layer.position = position;
  return true;
}

}  // namespace

@interface LynxDisplayListApplier ()

- (CAShapeLayer *)clipShapeForPath:(const gfx::Path *)path
                          fillRule:(gfx::PathFillRule)fillRule
                                 x:(CGFloat)x
                                 y:(CGFloat)y;
- (void)recordActiveClipsForLayer:(CALayer *)layer;
- (void)restoreClipMaskForLayer:(CALayer *)layer;
- (void)updateClipMaskForLayer:(CALayer *)layer hostScope:(BOOL)hostScope;
- (void)insertHostDecorationLayer:(CALayer *)layer;
- (void)positionImageLayer:(CALayer *)layer reused:(BOOL)reused;
- (void)insertLayer:(CALayer *)layer forOp:(DisplayListOpType)op;
- (BOOL)shouldInsertAsHostDecorationForOp:(DisplayListOpType)op;
- (void)applyRoundedRect:(const RoundedRectangle &)box toLayer:(CALayer *)layer;
- (CGRect)rectForRoundedRectangle:(const RoundedRectangle &)rect applyingOffsets:(BOOL)applyOffsets;
- (CALayer *)createBoxShadowLayerWithShadowBox:(const RoundedRectangle &)shadowBox
                                       clipBox:(const RoundedRectangle &)clipBox
                                         color:(uint32_t)color
                                    blurRadius:(float)blurRadius
                                         inset:(BOOL)inset;
- (CALayer *)createLinearGradientLayerWithAngle:(float)angle
                                         colors:(NSArray<NSNumber *> *)colors
                                          stops:(NSArray<NSNumber *> *)stops
                                      originBox:(const RoundedRectangle &)originBox
                                        clipBox:(const RoundedRectangle &)clipBox
                                        repeatX:(int32_t)repeatX
                                        repeatY:(int32_t)repeatY;
- (CALayer *)layerForGradientDrawable:(LynxBackgroundGradientDrawable *)drawable
                            originBox:(const RoundedRectangle &)originBox
                              clipBox:(const RoundedRectangle &)clipBox
                              repeatX:(int32_t)repeatX
                              repeatY:(int32_t)repeatY;
- (LynxBorderRadii)borderRadiiWithRoundedRectangle:(const RoundedRectangle &)rect;
- (void)applyRoundedMaskToLayer:(CALayer *)layer
                      maskFrame:(CGRect)maskFrame
                           rect:(CGRect)rect
                    borderRadii:(LynxBorderRadii)radii;

@end

@implementation LynxDisplayListApplier {
  __weak UIView<LynxRendererHost> *_view;
  LynxRendererContext *_renderer_context;
  DisplayListReader reader_;
  const DisplayList *applying_list_;
  CAShapeLayer *_ownerClip;
  NSArray<CAShapeLayer *> *_parentClips;
  __weak CALayer *_parentClipSource;
  NSMutableArray<CAShapeLayer *> *_activeClips;
  std::stack<NSUInteger> clip_count_stack_;
  NSMapTable<CALayer *, LynxAppliedClipMask *> *_clipMasks;
  NSMapTable<CALayer *, NSArray<CAShapeLayer *> *> *_layerClips;
  NSHashTable<LynxRenderer *> *_clippedRenderers;
  CALayer *_rootOverflowMask;

  std::stack<float> x_stack_;
  float left_offset_;

  std::stack<float> y_stack_;
  float top_offset_;

  std::stack<int32_t> sign_stack_;
  CGSize host_recording_size_;

  base::Vector<RoundedRectangle> box_array_;

  CALayer *_refLayer;
  CALayer *_hostDecorationRefLayer;
  CALayer *_hostBackgroundLayer;
  BOOL _hasDrawnContent;

  NSMutableArray<UIImageView *> *_contentImageViews;
  NSMutableSet<UIView *> *_previousImageViews;
  NSMutableArray<CALayer *> *_contentLayers;
  NSMutableArray<CALayer *> *_hostDecorationLayers;
  // Resource identities, not display-list positions, own reusable content.
  // Keep only the current list and the previous list while applying an update.
  NSMapTable<id, id> *_reusableContent;
  NSMapTable<id, id> *_previousContent;
}

- (instancetype)initWithView:(UIView<LynxRendererHost> *)view
                  andContext:(LynxRendererContext *)context {
  self = [super init];
  if (self) {
    _view = view;
    _renderer_context = context;

    reader_ = DisplayListReader();

    left_offset_ = 0;
    top_offset_ = 0;

    _activeClips = [NSMutableArray new];
    _clipMasks = [NSMapTable weakToStrongObjectsMapTable];
    _layerClips = [NSMapTable weakToStrongObjectsMapTable];
    _clippedRenderers = [NSHashTable weakObjectsHashTable];
    _refLayer = nil;
    _hostDecorationRefLayer = nil;
    _contentImageViews = [NSMutableArray new];
    _contentLayers = [NSMutableArray new];
    _hostDecorationLayers = [NSMutableArray new];
  }
  return self;
}

- (CAShapeLayer *)clipShapeForPath:(const gfx::Path *)path
                          fillRule:(gfx::PathFillRule)fillRule
                                 x:(CGFloat)x
                                 y:(CGFloat)y {
  CAShapeLayer *shape = [CAShapeLayer layer];
  shape.fillRule =
      fillRule == gfx::PathFillRule::kEvenOdd ? kCAFillRuleEvenOdd : kCAFillRuleNonZero;
  // The Darwin painting context supplies a fixed PathDarwin factory.
  CGPathRef nativePath =
      path ? static_cast<const PathDarwin &>(path->GetImpl()).GetCGPath() : nullptr;
  CGAffineTransform translation = CGAffineTransformMakeTranslation(x, y);
  CGPathRef placed = nativePath ? CGPathCreateCopyByTransformingPath(nativePath, &translation)
                                : CGPathCreateMutable();
  shape.path = placed;
  CGPathRelease(placed);
  return shape;
}

- (void)applyClipPathProperty:(const SubtreeProperty &)property fromList:(const DisplayList *)list {
  const auto &clip = property.data.clip_path;
  _ownerClip = clip.path_index == UINT32_MAX
                   ? nil
                   : [self clipShapeForPath:list ? list->GetPath(clip.path_index) : nullptr
                                   fillRule:clip.fill_rule
                                          x:clip.x
                                          y:clip.y];
  [self syncHostDecorationLayers];
}

- (void)applyParentClips:(NSArray<CAShapeLayer *> *)clips fromLayer:(CALayer *)sourceLayer {
  _parentClips = [clips copy];
  _parentClipSource = sourceLayer;
  [self syncHostDecorationLayers];
}

- (void)clearParentClipsFromLayer:(CALayer *)sourceLayer {
  if (_parentClipSource != sourceLayer) return;
  [self applyParentClips:@[] fromLayer:nil];
}

- (void)recordActiveClipsForLayer:(CALayer *)layer {
  if (_activeClips.count != 0) [_layerClips setObject:[_activeClips copy] forKey:layer];
}

- (void)restoreClipMaskForLayer:(CALayer *)layer {
  LynxAppliedClipMask *record = [_clipMasks objectForKey:layer];
  if (record == nil || layer.mask != record.applied) return;
  CALayer *last = record.applied;
  while (last.mask != nil && last.mask != record.original) last = last.mask;
  last.mask = nil;
  layer.mask = record.original;
}

- (void)updateClipMaskForLayer:(CALayer *)layer hostScope:(BOOL)hostScope {
  [self restoreClipMaskForLayer:layer];
  [_clipMasks removeObjectForKey:layer];
  NSArray<CAShapeLayer *> *localClips = [_layerClips objectForKey:layer] ?: @[];
  NSMutableArray<CAShapeLayer *> *clips = [localClips mutableCopy];
  if (hostScope && _ownerClip != nil) [clips addObject:_ownerClip];
  if (hostScope) [clips addObjectsFromArray:_parentClips ?: @[]];
  if (clips.count == 0) return;

  LynxAppliedClipMask *record = [LynxAppliedClipMask new];
  record.original = layer.mask;
  CALayer *last = nil;
  CATransform3D previousToTarget = CATransform3DIdentity;
  for (CAShapeLayer *clip in clips) {
    BOOL owner = clip == _ownerClip;
    BOOL parent = hostScope && [_parentClips containsObject:clip];
    CALayer *source = parent ? _parentClipSource : _view.layer;
    CATransform3D sourceToTarget = CATransform3DIdentity;
    BOOL valid = source != nil;
    if (source != nil) {
      if (!parent && [_hostDecorationLayers containsObject:layer] && layer.superlayer == nil) {
        sourceToTarget =
            CATransform3DMakeTranslation(layer.bounds.origin.x - source.bounds.origin.x,
                                         layer.bounds.origin.y - source.bounds.origin.y, 0);
      } else {
        valid = LayerCoordinateTransform(source, layer, &sourceToTarget);
      }
      if (owner) {
        sourceToTarget = PlanarTransform(CATransform3DConcat(
            CATransform3DMakeTranslation(source.bounds.origin.x, source.bounds.origin.y, 0),
            sourceToTarget));
      }
    }
    CAShapeLayer *mask = [CAShapeLayer layer];
    CGRect pathBounds = CGPathGetPathBoundingBox(clip.path);
    if (!CGRectIsNull(pathBounds) && !CGRectIsEmpty(pathBounds)) {
      if (!MaskProjectionIsFinite(CGRectInset(pathBounds, -1, -1), sourceToTarget)) valid = NO;
    }
    if (!valid) sourceToTarget = CATransform3DIdentity;
    CGPathRef path = valid ? clip.path : nullptr;
    CGPathRef empty = path == nullptr ? CGPathCreateMutable() : nullptr;
    mask.path = path ?: empty;
    if (empty != nullptr) CGPathRelease(empty);
    mask.fillRule = clip.fillRule;
    mask.fillColor = UIColor.blackColor.CGColor;
    CATransform3D previousInverse;
    if (!InvertPlanarTransform(previousToTarget, &previousInverse))
      previousInverse = CATransform3DIdentity;
    CATransform3D relative = PlanarTransform(CATransform3DConcat(sourceToTarget, previousInverse));
    CGRect bounds = CGPathGetPathBoundingBox(mask.path);
    if (!CGRectIsNull(bounds) && !CGRectIsEmpty(bounds)) bounds = CGRectInset(bounds, -1, -1);
    SetMaskCoordinateSystem(mask, bounds, relative);
    if (last == nil)
      record.applied = mask;
    else
      last.mask = mask;
    last = mask;
    previousToTarget = sourceToTarget;
  }
  layer.mask = nil;
  if (record.original != nil) {
    // Return to target coordinates before applying its existing intrinsic mask.
    CALayer *intrinsic = [CALayer layer];
    intrinsic.backgroundColor = UIColor.blackColor.CGColor;
    CGRect bounds = CGRectUnion(layer.bounds, record.original.frame);
    CATransform3D targetToPrevious = CATransform3DInvert(previousToTarget);
    if (!MaskProjectionIsFinite(bounds, targetToPrevious)) {
      intrinsic.backgroundColor = UIColor.clearColor.CGColor;
      bounds = CGRectMake(0, 0, 1, 1);
      targetToPrevious = CATransform3DIdentity;
    }
    SetMaskCoordinateSystem(intrinsic, bounds, targetToPrevious);
    intrinsic.mask = record.original;
    last.mask = intrinsic;
  }
  layer.mask = record.applied;
  [_clipMasks setObject:record forKey:layer];
}

- (void)dealloc {
  [self reset];
}

- (BOOL)isTextServiceModeOn {
  LynxContext *lynxContext = _renderer_context.uiContext.lynxContext;
  return lynxContext != nil && lynxContext.isTextServiceModeOn;
}

- (void)processContentOperations {
  if (!reader_.HasNext()) {
    return;
  }

  NSArray<UIView *> *hostSubviewsSnapshot = [_view.subviews copy];
  if (_previousImageViews.count != 0) {
    NSMutableArray<UIView *> *nativeSubviews = [NSMutableArray new];
    for (UIView *view in hostSubviewsSnapshot) {
      if (![_previousImageViews containsObject:view]) {
        [nativeSubviews addObject:view];
      }
    }
    hostSubviewsSnapshot = nativeSubviews;
  }
  int32_t view_index = 0;
  UIView *refView = nil;

  while (reader_.HasNext()) {
    const auto &item = reader_.Next();
    auto op = item.type;
    switch (op) {
      case DisplayListOpType::kBegin: {
        // The first Begin describes the host renderer's frame, which is
        // already represented by the host UIView. Every nested Begin is in
        // the host's local coordinate space and must be applied, including a
        // text content Begin that intentionally reuses the host text sign.
        clip_count_stack_.push(_activeClips.count);
        bool record_offset = !sign_stack_.empty();
        if (!record_offset) {
          host_recording_size_ = CGSizeMake(item.payload.begin.w, item.payload.begin.h);
        }
        sign_stack_.emplace(item.payload.begin.id);

        x_stack_.emplace(record_offset ? item.payload.begin.x : 0.f);
        left_offset_ += x_stack_.top();

        y_stack_.emplace(record_offset ? item.payload.begin.y : 0.f);
        top_offset_ += y_stack_.top();
        break;
      }
      case DisplayListOpType::kEnd: {
        if (!clip_count_stack_.empty()) {
          NSUInteger count = clip_count_stack_.top();
          clip_count_stack_.pop();
          [_activeClips removeObjectsInRange:NSMakeRange(count, _activeClips.count - count)];
        }
        if (!sign_stack_.empty()) {
          sign_stack_.pop();
        }
        if (x_stack_.empty() || y_stack_.empty()) break;
        left_offset_ -= x_stack_.top();
        x_stack_.pop();

        top_offset_ -= y_stack_.top();
        y_stack_.pop();
        break;
      }
      case DisplayListOpType::kFill: {
        auto argb = item.payload.fill.color;
        auto clip_index = item.payload.fill.clip_index;

        CGFloat a = ((argb >> 24) & 0xFF) / 255.0;
        CGFloat r = ((argb >> 16) & 0xFF) / 255.0;
        CGFloat g = ((argb >> 8) & 0xFF) / 255.0;
        CGFloat b = (argb & 0xFF) / 255.0;

        CALayer *layer = [[CALayer alloc] init];
        layer.backgroundColor = [[UIColor alloc] initWithRed:r green:g blue:b alpha:a].CGColor;
        [self applyRectToLayer:layer withBoxIndex:clip_index];
        if (clip_index >= 0 && static_cast<size_t>(clip_index) < box_array_.size()) {
          [self applyRoundedRect:box_array_[clip_index] toLayer:layer];
        }
        [self insertLayer:layer forOp:op];
        break;
      }
      case DisplayListOpType::kDrawView: {
        auto view_id = item.payload.draw_view.view_id;
        auto offset_x = item.payload.draw_view.offset_x;
        auto offset_y = item.payload.draw_view.offset_y;
        if (static_cast<NSUInteger>(view_index) < hostSubviewsSnapshot.count) {
          refView = hostSubviewsSnapshot[view_index++];
          _refLayer = refView.layer;
          _hasDrawnContent = YES;
        } else {
          refView = nil;
          _refLayer = nil;
        }
        LynxRenderer *renderer = nil;
        if ([refView respondsToSelector:@selector(renderer)]) {
          renderer = ((UIView<LynxRendererHost> *)refView).renderer;
        }
        NSNumber *refViewSign = refView.lynxSign;
        BOOL rendererSignMatches = renderer != nil && renderer.sign == view_id;
        BOOL legacyViewSignMatches =
            renderer == nil && refViewSign != nil && refViewSign.intValue == view_id;
        if (rendererSignMatches) {
          [renderer updateLayoutOffsetIfNeeded:CGPointMake(offset_x, offset_y)];
        } else if (legacyViewSignMatches) {
          UpdateLegacyViewLayoutOffsetIfNeeded(refView, CGPointMake(offset_x, offset_y));
        }
        if (renderer != nil && _activeClips.count != 0) {
          [renderer applyParentClips:[_activeClips copy] fromLayer:_view.layer];
          [_clippedRenderers addObject:renderer];
        } else if (refView != nil) {
          [self recordActiveClipsForLayer:refView.layer];
        }
        break;
      }
      case DisplayListOpType::kText: {
        auto text_id = item.payload.text.text_id;
        auto box_index = item.payload.text.box_index;
        if (box_index < 0 || static_cast<size_t>(box_index) >= box_array_.size()) {
          break;
        }
        CALayer *layer = nil;
        BOOL needsDisplay = YES;
        if ([self isTextServiceModeOn]) {
          id bundleIdentity = [_renderer_context textBundleIdentityForID:text_id];
          if (bundleIdentity != nil) {
            layer = [_previousContent objectForKey:bundleIdentity];
            [_previousContent removeObjectForKey:bundleIdentity];
            if (layer == nil) {
              layer = [[LynxTextraLayer alloc] initWithTextID:text_id
                                              rendererContext:_renderer_context];
            } else {
              needsDisplay = layer.contents == nil;
            }
            [self recordReusableContent:layer forKey:bundleIdentity];
          }
        } else {
          LynxTextRenderer *textRenderer =
              (LynxTextRenderer *)[_renderer_context.textRenderManager takeTextRender:text_id];
          if (textRenderer != nil) {
            layer = [_previousContent objectForKey:textRenderer];
            [_previousContent removeObjectForKey:textRenderer];
            if (layer == nil) {
              layer = [[LynxTextLayer alloc] initWithLynxTextRenderer:textRenderer];
            } else {
              needsDisplay = layer.contents == nil;
            }
            [self recordReusableContent:layer forKey:textRenderer];
          }
        }
        if (layer != nil) {
          CGSize oldSize = layer.bounds.size;
          [self applyRectToLayer:layer withBoxIndex:box_index];
          [self insertLayer:layer];
          if (needsDisplay || !CGSizeEqualToSize(oldSize, layer.bounds.size)) {
            [layer setNeedsDisplay];
          }
        }
        break;
      }
      case DisplayListOpType::kImage: {
        auto image_id = item.payload.image.image_id;
        auto box_index = item.payload.image.box_index;
        if (box_index < 0 || static_cast<size_t>(box_index) >= box_array_.size()) {
          break;
        }
        LynxImageManager *imageManager = [self imageManagerForID:image_id];

        UIImageView *imageView = imageManager ? [_previousContent objectForKey:imageManager] : nil;
        if (imageManager) {
          [_previousContent removeObjectForKey:imageManager];
        }
        BOOL reused = imageView != nil;
        if (!reused) {
          imageView = [self createImageView];
        }
        [self recordReusableContent:imageView forKey:imageManager];

        auto &box = box_array_[box_index];
        CGRect rect = CGRectMake(box.GetX(), box.GetY(), box.GetWidth(), box.GetHeight());
        rect.origin.x += left_offset_;
        rect.origin.y += top_offset_;
        if (!reused || !CGRectEqualToRect(imageView.frame, rect)) {
          [imageView setFrame:rect];
        }
        CALayer *imageLayer = imageView.layer;
        if (!reused || (box.HasRadius() && !box.IsUniformRadius())) {
          [self applyRoundedRect:box toLayer:imageLayer];
          if (!box.HasRadius()) imageView.clipsToBounds = YES;
        } else {
          CGFloat radius = box.HasRadius() ? box.GetRadiusXTopLeft() : 0;
          if (imageLayer.mask != nil) imageLayer.mask = nil;
          if (imageLayer.cornerRadius != radius) imageLayer.cornerRadius = radius;
          if (!imageLayer.masksToBounds) imageLayer.masksToBounds = YES;
        }
        [imageManager setTarget:imageView];

        BOOL needsInsertion = YES;
        if (reused) {
          NSArray<UIView *> *subviews = _view.subviews;
          NSUInteger index = refView == nil ? 0 : [subviews indexOfObjectIdenticalTo:refView] + 1;
          needsInsertion = imageView.superview != _view || index >= subviews.count ||
                           subviews[index] != imageView;
        }
        if (needsInsertion) {
          if (refView == nil) {
            [_view insertSubview:imageView atIndex:0];
          } else {
            [_view insertSubview:imageView aboveSubview:refView];
          }
        }

        // Image layers are owned and removed through their views.
        [self positionImageLayer:imageLayer reused:reused];
        _hasDrawnContent = YES;
        if (reused) [_previousImageViews removeObject:imageView];

        refView = imageView;

        [_contentImageViews addObject:imageView];
        break;
      }
      case DisplayListOpType::kBackgroundImage: {
        const auto &background = item.payload.background_image;
        if (background.tiling_index < 0 || background.clip_index < 0 ||
            static_cast<size_t>(background.tiling_index) >= box_array_.size() ||
            static_cast<size_t>(background.clip_index) >= box_array_.size()) {
          break;
        }
        LynxImageManager *imageManager = [self imageManagerForID:background.image_id];
        const auto &tilingBox = box_array_[background.tiling_index];
        const auto &clipBox = box_array_[background.clip_index];
        CGRect clipRect = [self rectForRoundedRectangle:clipBox applyingOffsets:YES];
        if (imageManager == nil || CGRectIsEmpty(clipRect) || tilingBox.GetWidth() <= 0 ||
            tilingBox.GetHeight() <= 0) {
          break;
        }

        const CGFloat scale = _view.window.screen.scale ?: _view.contentScaleFactor;
        const bool repeatX = background.repeat_x == LynxBackgroundRepeatRepeat;
        const bool repeatY = background.repeat_y == LynxBackgroundRepeatRepeat;
        CAReplicatorLayer *horizontal = [CAReplicatorLayer layer];
        CAReplicatorLayer *vertical = [CAReplicatorLayer layer];
        horizontal.frame = CGRectMake(0, 0, clipRect.size.width, clipRect.size.height);
        vertical.frame = clipRect;
        CALayer *imageLayer = [CALayer layer];
        __weak CALayer *weakImageLayer = imageLayer;
        __weak CAReplicatorLayer *weakHorizontal = horizontal;
        __weak CAReplicatorLayer *weakVertical = vertical;
        // Capture geometry by value; the display list may change before loading completes.
        const CGRect fallbackRect = CGRectMake(tilingBox.GetX(), tilingBox.GetY(),
                                               tilingBox.GetWidth(), tilingBox.GetHeight());
        const CGPoint clipOrigin = CGPointMake(clipBox.GetX(), clipBox.GetY());
        const CGPoint hostOffset = CGPointMake(left_offset_, top_offset_);
        const BackgroundSizeMode sizeMode = background.size_mode;
        const bool needsIntrinsicSize = sizeMode != BackgroundSizeMode::kResolved;
        const CGPoint position = CGPointMake(background.position_x, background.position_y);
        void (^updateGeometry)(CGSize) = ^(CGSize imageSize) {
          CALayer *target = weakImageLayer;
          CAReplicatorLayer *horizontalLayer = weakHorizontal;
          CAReplicatorLayer *verticalLayer = weakVertical;
          if (!target || !horizontalLayer || !verticalLayer) {
            return;
          }
          if (needsIntrinsicSize && (imageSize.width <= 0 || imageSize.height <= 0)) {
            verticalLayer.hidden = YES;
            return;
          }
          CGFloat width = fallbackRect.size.width;
          CGFloat height = fallbackRect.size.height;
          switch (sizeMode) {
            case BackgroundSizeMode::kCover:
            case BackgroundSizeMode::kContain: {
              const CGFloat widthScale = width / imageSize.width;
              const CGFloat heightScale = height / imageSize.height;
              const CGFloat fitScale = sizeMode == BackgroundSizeMode::kCover
                                           ? MAX(widthScale, heightScale)
                                           : MIN(widthScale, heightScale);
              width = imageSize.width * fitScale;
              height = imageSize.height * fitScale;
              break;
            }
            case BackgroundSizeMode::kAutoBoth:
              width = imageSize.width;
              height = imageSize.height;
              break;
            case BackgroundSizeMode::kAutoWidth:
              width = height * imageSize.width / imageSize.height;
              break;
            case BackgroundSizeMode::kAutoHeight:
              height = width * imageSize.height / imageSize.width;
              break;
            case BackgroundSizeMode::kResolved:
              break;
          }
          CGPoint origin =
              CGPointMake(fallbackRect.origin.x + (fallbackRect.size.width - width) * position.x,
                          fallbackRect.origin.y + (fallbackRect.size.height - height) * position.y);
          width = repeatX ? MAX(1, round(width * scale)) / scale : width;
          height = repeatY ? MAX(1, round(height * scale)) / scale : height;
          // Align in host drawing pixels, then convert to the clip's local coordinates.
          auto firstTile = [scale](CGFloat origin, CGFloat clipStart, CGFloat size) {
            const CGFloat pixelSize = round(size * scale);
            const CGFloat clipPixel = floor(clipStart * scale);
            CGFloat phase = fmod(clipPixel - round(origin * scale), pixelSize);
            if (phase < 0) {
              phase += pixelSize;
            }
            return (clipPixel - phase) / scale - clipStart;
          };
          CGFloat x = origin.x - clipOrigin.x;
          CGFloat y = origin.y - clipOrigin.y;
          horizontalLayer.instanceTransform = CATransform3DMakeTranslation(width, 0, 0);
          verticalLayer.instanceTransform = CATransform3DMakeTranslation(0, height, 0);
          if (repeatX) {
            x = firstTile(origin.x + hostOffset.x, clipRect.origin.x, width);
            horizontalLayer.instanceCount = ceil((clipRect.size.width - x) / width);
          }
          if (repeatY) {
            y = firstTile(origin.y + hostOffset.y, clipRect.origin.y, height);
            verticalLayer.instanceCount = ceil((clipRect.size.height - y) / height);
          }
          target.frame = CGRectMake(x, y, width, height);
          verticalLayer.hidden = NO;
        };
        if (needsIntrinsicSize) {
          [imageManager setLayerTarget:imageLayer imageSizeDidChange:updateGeometry];
        } else {
          updateGeometry(CGSizeZero);
          [imageManager setLayerTarget:imageLayer];
        }
        // Replicate one image target so asynchronous updates reach every tile.
        [horizontal addSublayer:imageLayer];
        [vertical addSublayer:horizontal];
        if (clipBox.HasRadius()) {
          [self applyRoundedRect:clipBox toLayer:vertical];
        }
        vertical.masksToBounds = YES;
        [self insertLayer:vertical forOp:op];
        break;
      }
      case DisplayListOpType::kBorder: {
        int out_box_index = item.payload.border.out_index;
        int inner_box_index = item.payload.border.inner_index;

        // Validate box indices
        if (out_box_index < 0 || static_cast<size_t>(out_box_index) >= box_array_.size() ||
            inner_box_index < 0 || static_cast<size_t>(inner_box_index) >= box_array_.size()) {
          break;
        }

        const RoundedRectangle &outBox = box_array_[out_box_index];
        const RoundedRectangle &innerBox = box_array_[inner_box_index];
        if (outBox.GetWidth() <= 0.0f || outBox.GetHeight() <= 0.0f) {
          break;
        }
        const CGRect borderFrame =
            CGRectMake(outBox.GetX() + left_offset_, outBox.GetY() + top_offset_, outBox.GetWidth(),
                       outBox.GetHeight());

        const CGFloat topInset = MAX(0.0f, innerBox.GetY() - outBox.GetY());
        const CGFloat leftInset = MAX(0.0f, innerBox.GetX() - outBox.GetX());
        const CGFloat bottomInset =
            MAX(0.0f, outBox.GetY() + outBox.GetHeight() - innerBox.GetY() - innerBox.GetHeight());
        const CGFloat rightInset =
            MAX(0.0f, outBox.GetX() + outBox.GetWidth() - innerBox.GetX() - innerBox.GetWidth());
        const bool hasUniformWidth = topInset > 0.0f &&
                                     BorderValuesAreApproximatelyEqual(leftInset, rightInset) &&
                                     BorderValuesAreApproximatelyEqual(leftInset, bottomInset) &&
                                     BorderValuesAreApproximatelyEqual(leftInset, topInset);
        const bool hasUniformColor =
            item.payload.border.colors[0] == item.payload.border.colors[1] &&
            item.payload.border.colors[0] == item.payload.border.colors[2] &&
            item.payload.border.colors[0] == item.payload.border.colors[3];
        const bool isSolid =
            item.payload.border.styles[0] == 0 && item.payload.border.styles[1] == 0 &&
            item.payload.border.styles[2] == 0 && item.payload.border.styles[3] == 0;
        const CGFloat expectedInnerRadius = MAX(0.0f, outBox.GetRadiusXTopLeft() - topInset);
        const bool hasSupportedRadius =
            (!outBox.HasRadius() && !innerBox.HasRadius()) ||
            (HasApproximatelyUniformRadius(outBox) &&
             ((BorderValuesAreApproximatelyEqual(expectedInnerRadius, 0.0f) &&
               !innerBox.HasRadius()) ||
              (HasApproximatelyUniformRadius(innerBox) &&
               BorderValuesAreApproximatelyEqual(innerBox.GetRadiusXTopLeft(),
                                                 expectedInnerRadius))));
        if (hasUniformWidth && hasUniformColor && isSolid && hasSupportedRadius) {
          CALayer *borderLayer = [CALayer layer];
          borderLayer.frame = borderFrame;
          borderLayer.borderWidth = topInset;
          borderLayer.borderColor = [self colorFromARGB:item.payload.border.colors[0]].CGColor;
          if (outBox.HasRadius()) {
            borderLayer.cornerRadius = outBox.GetRadiusXTopLeft();
          }
          [self insertLayer:borderLayer forOp:op];
          break;
        }

        if (hasUniformColor && isSolid) {
          CGPathRef outerPath = [LynxBackgroundUtils
              createBezierPathWithRoundedRect:CGRectMake(0.0f, 0.0f, outBox.GetWidth(),
                                                         outBox.GetHeight())
                                  borderRadii:[self borderRadiiWithRoundedRectangle:outBox]];
          CGPathRef innerPath = [LynxBackgroundUtils
              createBezierPathWithRoundedRect:CGRectMake(innerBox.GetX() - outBox.GetX(),
                                                         innerBox.GetY() - outBox.GetY(),
                                                         innerBox.GetWidth(), innerBox.GetHeight())
                                  borderRadii:[self borderRadiiWithRoundedRectangle:innerBox]];
          CGMutablePathRef borderPath = CGPathCreateMutable();
          CGPathAddPath(borderPath, nullptr, outerPath);
          CGPathAddPath(borderPath, nullptr, innerPath);

          CAShapeLayer *borderLayer = [CAShapeLayer layer];
          borderLayer.frame = borderFrame;
          borderLayer.fillRule = kCAFillRuleEvenOdd;
          borderLayer.fillColor = [self colorFromARGB:item.payload.border.colors[0]].CGColor;
          borderLayer.path = borderPath;
          [self insertLayer:borderLayer forOp:op];

          CGPathRelease(borderPath);
          CGPathRelease(innerPath);
          CGPathRelease(outerPath);
          break;
        }

        // 4 colors: Top, Right, Bottom, Left (ARGB int)
        UIColor *topColor = [self colorFromARGB:item.payload.border.colors[0]];
        UIColor *rightColor = [self colorFromARGB:item.payload.border.colors[1]];
        UIColor *bottomColor = [self colorFromARGB:item.payload.border.colors[2]];
        UIColor *leftColor = [self colorFromARGB:item.payload.border.colors[3]];

        // 4 styles: Top, Right, Bottom, Left.
        int topStyle = item.payload.border.styles[0];
        int rightStyle = item.payload.border.styles[1];
        int bottomStyle = item.payload.border.styles[2];
        int leftStyle = item.payload.border.styles[3];

        // Create border image
        UIImage *borderImage =
            [self createBorderImageWithOutBox:outBox
                                        inner:innerBox
                                       colors:@[ topColor, rightColor, bottomColor, leftColor ]
                                       styles:@[
                                         @(topStyle), @(rightStyle), @(bottomStyle), @(leftStyle)
                                       ]];

        if (borderImage) {
          CALayer *borderLayer = [CALayer layer];
          borderLayer.contents = (id)borderImage.CGImage;

          borderLayer.frame = borderFrame;

          [self insertLayer:borderLayer forOp:op];
        }
        break;
      }
      case DisplayListOpType::kClipPath: {
        _hasDrawnContent = YES;
        const auto &clip = item.payload.clip_path;
        [_activeClips addObject:[self clipShapeForPath:applying_list_->GetPath(clip.path_index)
                                              fillRule:clip.fill_rule
                                                     x:clip.x + left_offset_
                                                     y:clip.y + top_offset_]];
        break;
      }
      case DisplayListOpType::kClipRect: {
        // Following decorations belong inside the clipped host, not in below-host siblings.
        // Leave decorations emitted before this clip (such as outset shadows) outside it.
        _hasDrawnContent = YES;
        if (sign_stack_.size() > 1) {
          RoundedRectangle box;
          box.SetWidth(item.payload.clip_rect.w);
          box.SetHeight(item.payload.clip_rect.h);
          if (item.payload.clip_rect.has_radii) {
            box.SetRadiusXTopLeft(item.payload.clip_rect.radii[0]);
            box.SetRadiusYTopLeft(item.payload.clip_rect.radii[1]);
            box.SetRadiusXTopRight(item.payload.clip_rect.radii[2]);
            box.SetRadiusYTopRight(item.payload.clip_rect.radii[3]);
            box.SetRadiusXBottomRight(item.payload.clip_rect.radii[4]);
            box.SetRadiusYBottomRight(item.payload.clip_rect.radii[5]);
            box.SetRadiusXBottomLeft(item.payload.clip_rect.radii[6]);
            box.SetRadiusYBottomLeft(item.payload.clip_rect.radii[7]);
          }
          CGRect rect =
              CGRectMake(item.payload.clip_rect.x + left_offset_,
                         item.payload.clip_rect.y + top_offset_, box.GetWidth(), box.GetHeight());
          CAShapeLayer *clip = [CAShapeLayer layer];
          CGPathRef path = [LynxBackgroundUtils
              createBezierPathWithRoundedRect:rect
                                  borderRadii:[self borderRadiiWithRoundedRectangle:box]];
          clip.path = path;
          CGPathRelease(path);
          [_activeClips addObject:clip];
          break;
        }
        // Clear previous clip state to avoid state leakage when multiple kClipRect in same frame
        _rootOverflowMask = nil;
        _view.layer.mask = nil;
        _view.layer.cornerRadius = 0;
        _view.layer.masksToBounds = NO;

        RoundedRectangle roundedRect;
        roundedRect.SetX(item.payload.clip_rect.x + left_offset_);
        roundedRect.SetY(item.payload.clip_rect.y + top_offset_);
        roundedRect.SetWidth(item.payload.clip_rect.w);
        roundedRect.SetHeight(item.payload.clip_rect.h);

        CGRect rect = CGRectMake(roundedRect.GetX(), roundedRect.GetY(), roundedRect.GetWidth(),
                                 roundedRect.GetHeight());

        if (item.payload.clip_rect.has_radii) {
          roundedRect.SetRadiusXTopLeft(item.payload.clip_rect.radii[0]);
          roundedRect.SetRadiusYTopLeft(item.payload.clip_rect.radii[1]);
          roundedRect.SetRadiusXTopRight(item.payload.clip_rect.radii[2]);
          roundedRect.SetRadiusYTopRight(item.payload.clip_rect.radii[3]);
          roundedRect.SetRadiusXBottomRight(item.payload.clip_rect.radii[4]);
          roundedRect.SetRadiusYBottomRight(item.payload.clip_rect.radii[5]);
          roundedRect.SetRadiusXBottomLeft(item.payload.clip_rect.radii[6]);
          roundedRect.SetRadiusYBottomLeft(item.payload.clip_rect.radii[7]);

          CGRect viewBounds = _view.bounds;
          BOOL isFullView = CGRectEqualToRect(rect, viewBounds);

          if (isFullView && roundedRect.IsUniformRadius()) {
            _view.layer.cornerRadius = roundedRect.GetRadiusXTopLeft();
            _view.layer.masksToBounds = YES;
          } else {
            LynxBorderRadii radii = [self borderRadiiWithRoundedRectangle:roundedRect];
            [self applyRoundedMaskToLayer:_view.layer
                                maskFrame:_view.bounds
                                     rect:rect
                              borderRadii:radii];
          }
        } else {
          if (CGRectEqualToRect(rect, _view.bounds)) {
            _view.layer.masksToBounds = YES;
          } else {
            CAShapeLayer *maskLayer = [CAShapeLayer layer];
            maskLayer.frame = _view.bounds;
            maskLayer.path = [UIBezierPath bezierPathWithRect:rect].CGPath;
            _view.layer.mask = maskLayer;
          }
        }
        _rootOverflowMask = _view.layer.mask;
        break;
      }
      case DisplayListOpType::kRecordBox: {
        RoundedRectangle rect;

        rect.SetX(item.payload.record_box.x);
        rect.SetY(item.payload.record_box.y);
        rect.SetWidth(item.payload.record_box.w);
        rect.SetHeight(item.payload.record_box.h);

        if (item.payload.record_box.has_radii) {
          rect.SetRadiusXTopLeft(item.payload.record_box.radii[0]);
          rect.SetRadiusYTopLeft(item.payload.record_box.radii[1]);
          rect.SetRadiusXTopRight(item.payload.record_box.radii[2]);
          rect.SetRadiusYTopRight(item.payload.record_box.radii[3]);
          rect.SetRadiusXBottomRight(item.payload.record_box.radii[4]);
          rect.SetRadiusYBottomRight(item.payload.record_box.radii[5]);
          rect.SetRadiusXBottomLeft(item.payload.record_box.radii[6]);
          rect.SetRadiusYBottomLeft(item.payload.record_box.radii[7]);
        }

        box_array_.emplace_back(std::move(rect));
        break;
      }
      case DisplayListOpType::kLinearGradient: {
        const int32_t innerPlusOne = item.payload.linear_gradient.inner_clip_index_plus_one;
        int32_t color_count = item.payload.linear_gradient.color_count;
        int32_t stop_count = item.payload.linear_gradient.stop_count;

        if (color_count < 0) {
          break;
        }

        NSMutableArray<NSNumber *> *colors = [NSMutableArray arrayWithCapacity:color_count];
        const uint32_t *color_data = reader_.Colors(item);
        for (int32_t i = 0; i < color_count; ++i) {
          [colors addObject:@(color_data[i])];
        }

        int32_t origin_index = item.payload.linear_gradient.tiling_index;
        int32_t clip_index = item.payload.linear_gradient.clip_index;
        int32_t repeat_x = item.payload.linear_gradient.repeat_x;
        int32_t repeat_y = item.payload.linear_gradient.repeat_y;

        if (origin_index < 0 || static_cast<size_t>(origin_index) >= box_array_.size() ||
            clip_index < 0 || static_cast<size_t>(clip_index) >= box_array_.size()) {
          break;
        }

        float angle = item.payload.linear_gradient.angle;
        NSMutableArray<NSNumber *> *stops = [NSMutableArray arrayWithCapacity:stop_count];
        const float *stop_data = reader_.Stops(item);
        for (int32_t i = 0; i < stop_count; ++i) {
          [stops addObject:@(stop_data[i] * 100.0f)];
        }

        CALayer *gradientLayer = [self createLinearGradientLayerWithAngle:angle
                                                                   colors:colors
                                                                    stops:stops
                                                                originBox:box_array_[origin_index]
                                                                  clipBox:box_array_[clip_index]
                                                                  repeatX:repeat_x
                                                                  repeatY:repeat_y];
        if (gradientLayer != nil && innerPlusOne > 0) {
          const auto &outer = box_array_[clip_index];
          const auto &inner = box_array_[innerPlusOne - 1];
          CGRect outerRect = CGRectMake(0, 0, outer.GetWidth(), outer.GetHeight());
          CGRect innerRect = CGRectMake(inner.GetX() - outer.GetX(), inner.GetY() - outer.GetY(),
                                        inner.GetWidth(), inner.GetHeight());
          CGPathRef outerPath = [LynxBackgroundUtils
              createBezierPathWithRoundedRect:outerRect
                                  borderRadii:[self borderRadiiWithRoundedRectangle:outer]];
          CGPathRef innerPath = [LynxBackgroundUtils
              createBezierPathWithRoundedRect:innerRect
                                  borderRadii:[self borderRadiiWithRoundedRectangle:inner]];
          CGMutablePathRef path = CGPathCreateMutable();
          CGPathAddPath(path, nullptr, outerPath);
          CGPathAddPath(path, nullptr, innerPath);
          CAShapeLayer *mask = [CAShapeLayer layer];
          mask.frame = outerRect;
          mask.fillRule = kCAFillRuleEvenOdd;
          mask.path = path;
          gradientLayer.mask = mask;
          CGPathRelease(path);
          CGPathRelease(innerPath);
          CGPathRelease(outerPath);
        }
        if (gradientLayer != nil) {
          [self insertLayer:gradientLayer forOp:op];
        }
        break;
      }
      case DisplayListOpType::kConicGradient:
      case DisplayListOpType::kRadialGradient: {
        bool conic = op == DisplayListOpType::kConicGradient;
        const auto &g = conic ? item.payload.conic_gradient : item.payload.radial_gradient;
        int32_t colorCount = g.color_count;
        int32_t stopCount = g.stop_count;
        NSMutableArray<NSNumber *> *colors = [NSMutableArray arrayWithCapacity:colorCount];
        const uint32_t *colorData = reader_.Colors(item);
        for (int32_t i = 0; i < colorCount; ++i) {
          [colors addObject:@(colorData[i])];
        }
        NSMutableArray<NSNumber *> *stops = [NSMutableArray arrayWithCapacity:stopCount];
        const float *stopData = reader_.Stops(item);
        for (int32_t i = 0; i < stopCount; ++i) {
          [stops addObject:@(stopData[i] * 100.0f)];
        }

        int32_t originIndex = g.tiling_index;
        int32_t clipIndex = g.clip_index;
        if (originIndex < 0 || static_cast<size_t>(originIndex) >= box_array_.size() ||
            clipIndex < 0 || static_cast<size_t>(clipIndex) >= box_array_.size()) {
          break;
        }
        LynxBackgroundGradientDrawable *drawable;
        if (conic) {
          NSArray *center = @[
            @(g.center_x), @(LynxPlatformLengthUnitNumber), @(g.center_y),
            @(LynxPlatformLengthUnitNumber)
          ];
          drawable = [[LynxBackgroundConicGradientDrawable alloc]
              initWithArray:@[ @(g.angle), center, colors, stops ]];
        } else {
          NSArray *shape = @[
            @(LynxRadialGradientShapeEllipse), @(LynxRadialGradientSizeLength),
            @(LynxRadialCenterTypePX), @(g.center_x), @(LynxRadialCenterTypePX), @(g.center_y), @0,
            @0, @0, @0, @(g.radius_x), @(LynxPlatformLengthUnitNumber), @(g.radius_y),
            @(LynxPlatformLengthUnitNumber)
          ];
          drawable = [[LynxBackgroundRadialGradientDrawable alloc]
              initWithArray:@[ shape, colors, stops ]];
        }
        CALayer *gradientLayer = [self layerForGradientDrawable:drawable
                                                      originBox:box_array_[originIndex]
                                                        clipBox:box_array_[clipIndex]
                                                        repeatX:g.repeat_x
                                                        repeatY:g.repeat_y];
        if (gradientLayer != nil) {
          [self insertLayer:gradientLayer forOp:op];
        }
        break;
      }
      case DisplayListOpType::kBoxShadow: {
        const auto &shadow = item.payload.box_shadow;
        if (shadow.shadow_box_index < 0 || shadow.clip_box_index < 0 ||
            static_cast<size_t>(shadow.shadow_box_index) >= box_array_.size() ||
            static_cast<size_t>(shadow.clip_box_index) >= box_array_.size()) {
          break;
        }
        CALayer *layer = [self createBoxShadowLayerWithShadowBox:box_array_[shadow.shadow_box_index]
                                                         clipBox:box_array_[shadow.clip_box_index]
                                                           color:shadow.color
                                                      blurRadius:shadow.blur_radius
                                                           inset:shadow.clip_mode == 1];
        if (layer != nil) {
          [self insertLayer:layer forOp:op];
        }
        break;
      }
      default:
        break;
    }
  }
}

- (void)applyDisplayList:(lynx::tasm::DisplayList *)list {
  if (list == nullptr) {
    return;
  }

  if (_view == nil) {
    return;
  }

  NSMapTable *previousContent = _reusableContent;
  NSMutableSet<UIView *> *previousImages = nil;
  if (_contentImageViews.count != 0) {
    previousImages = [NSMutableSet setWithArray:_contentImageViews];
    [_contentImageViews removeAllObjects];
  }
  CAShapeLayer *ownerClip = _ownerClip;
  NSArray<CAShapeLayer *> *parentClips = _parentClips;
  CALayer *parentSource = _parentClipSource;
  [self reset];
  _ownerClip = ownerClip;
  _parentClips = parentClips;
  _parentClipSource = parentSource;
  _previousContent = previousContent;
  _previousImageViews = previousImages;

  applying_list_ = list;
  reader_ = DisplayListReader(*list);

  [self processContentOperations];
  applying_list_ = nullptr;
  [self syncHostDecorationLayers];
  [_previousImageViews makeObjectsPerformSelector:@selector(removeFromSuperview)];
  _previousImageViews = nil;
  _previousContent = nil;
  [_view setNeedsDisplay];
}

- (void)recordReusableContent:(id)content forKey:(id)key {
  if (key == nil || content == nil) {
    return;
  }
  if (_reusableContent == nil) {
    _reusableContent = [NSMapTable strongToStrongObjectsMapTable];
  }
  [_reusableContent setObject:content forKey:key];
}

- (void)reset {
  for (LynxRenderer *renderer in _clippedRenderers) {
    [renderer clearParentClipsFromLayer:_view.layer];
  }
  [_clippedRenderers removeAllObjects];
  for (CALayer *layer in _clipMasks) {
    [self restoreClipMaskForLayer:layer];
  }
  [_clipMasks removeAllObjects];
  [_layerClips removeAllObjects];
  [_activeClips removeAllObjects];
  _rootOverflowMask = nil;
  clip_count_stack_ = std::stack<NSUInteger>();
  _ownerClip = nil;
  _parentClips = nil;
  _parentClipSource = nil;
  applying_list_ = nullptr;
  _reusableContent = nil;
  _previousContent = nil;
  _previousImageViews = nil;
  reader_ = DisplayListReader();
  top_offset_ = 0;
  left_offset_ = 0;
  box_array_.clear();
  _refLayer = nil;
  _hostDecorationRefLayer = nil;
  _hostBackgroundLayer = nil;
  _hasDrawnContent = NO;
  sign_stack_ = std::stack<int32_t>();
  x_stack_ = std::stack<float>();
  y_stack_ = std::stack<float>();
  // Clear previous clip state
  if (_view) {
    _view.layer.mask = nil;
    _view.layer.cornerRadius = 0;
    _view.layer.masksToBounds = NO;
  }

  for (UIImageView *imageView in _contentImageViews) {
    [imageView removeFromSuperview];
  }
  [_contentImageViews removeAllObjects];

  for (CALayer *layer in _contentLayers) {
    [layer removeFromSuperlayer];
  }
  [_contentLayers removeAllObjects];

  for (CALayer *layer in _hostDecorationLayers) {
    [layer removeFromSuperlayer];
  }
  [_hostDecorationLayers removeAllObjects];
}

- (void)detachHostDecorationLayers {
  [self applyParentClips:@[] fromLayer:nil];
  _hostDecorationRefLayer = nil;
  for (CALayer *layer in _hostDecorationLayers) {
    [layer removeFromSuperlayer];
  }
}

- (void)reattachHostDecorationLayers {
  CALayer *hostLayer = _view.layer;
  CALayer *superLayer = hostLayer.superlayer;
  if (superLayer == nil || _hostDecorationLayers.count == 0) {
    return;
  }

  _hostDecorationRefLayer = nil;
  for (CALayer *layer in _hostDecorationLayers) {
    [layer removeFromSuperlayer];
    if (_hostDecorationRefLayer == nil) {
      [superLayer insertSublayer:layer below:hostLayer];
    } else {
      [superLayer insertSublayer:layer above:_hostDecorationRefLayer];
    }
    _hostDecorationRefLayer = layer;
  }
}

- (void)syncHostDecorationLayers {
  if (_view == nil) {
    return;
  }

  CALayer *hostLayer = _view.layer;
  float hostOpacity = hostLayer.opacity;
  BOOL hostHidden = _view.hidden || hostLayer.hidden;

  [CATransaction begin];
  [CATransaction setDisableActions:YES];

  if (_rootOverflowMask != nil && [_view isKindOfClass:[UIScrollView class]]) {
    _rootOverflowMask.frame = hostLayer.bounds;
  }

  for (CALayer *layer in _hostDecorationLayers) {
    layer.transform = CATransform3DIdentity;
    layer.anchorPoint = hostLayer.anchorPoint;
    // Background and shadow children use viewport coordinates, independent of the scroll offset.
    BOOL usesViewportCoordinates = [layer isKindOfClass:[LynxHostDrawingContainerLayer class]];
    layer.bounds =
        usesViewportCoordinates ? (CGRect){CGPointZero, hostLayer.bounds.size} : hostLayer.bounds;
    layer.position = hostLayer.position;
    layer.transform = hostLayer.transform;

    layer.opacity = hostOpacity;
    layer.hidden = hostHidden;
    layer.filters = hostLayer.filters;
  }

  [self updateClipMaskForLayer:hostLayer hostScope:YES];
  for (CALayer *layer in _hostDecorationLayers) {
    [self updateClipMaskForLayer:layer hostScope:YES];
  }
  for (CALayer *layer in _layerClips) {
    if (layer != hostLayer && ![_hostDecorationLayers containsObject:layer]) {
      [self updateClipMaskForLayer:layer hostScope:NO];
    }
  }
  [CATransaction commit];
}

- (void)onRebuildSubRenderers {
  for (UIImageView *imageView in _contentImageViews) {
    [imageView removeFromSuperview];
  }
  [_contentImageViews removeAllObjects];
}

- (void)applyRectToLayer:(CALayer *)layer withBoxIndex:(int32_t)index {
  if (index < 0 || static_cast<size_t>(index) >= box_array_.size()) {
    return;
  }
  auto &box = box_array_[index];
  CGRect rect = CGRectMake(box.GetX(), box.GetY(), box.GetWidth(), box.GetHeight());
  rect.origin.x += left_offset_;
  rect.origin.y += top_offset_;
  [layer setFrame:rect];
}

- (CGRect)rectForRoundedRectangle:(const RoundedRectangle &)rect
                  applyingOffsets:(BOOL)applyOffsets {
  CGRect boxRect = CGRectMake(rect.GetX(), rect.GetY(), rect.GetWidth(), rect.GetHeight());
  if (applyOffsets) {
    boxRect.origin.x += left_offset_;
    boxRect.origin.y += top_offset_;
  }
  return boxRect;
}

- (CALayer *)createBoxShadowLayerWithShadowBox:(const RoundedRectangle &)shadowBox
                                       clipBox:(const RoundedRectangle &)clipBox
                                         color:(uint32_t)color
                                    blurRadius:(float)blurRadius
                                         inset:(BOOL)inset {
  const BOOL emptyHole = shadowBox.GetWidth() <= 0.f || shadowBox.GetHeight() <= 0.f;
  if (clipBox.GetWidth() <= 0.f || clipBox.GetHeight() <= 0.f || (!inset && emptyHole)) {
    return nil;
  }

  // Keep the drawing in a child layer: host decoration synchronization changes the container
  // bounds.
  CALayer *container = [LynxHostDrawingContainerLayer layer];
  container.frame = (CGRect){CGPointZero, _view.bounds.size};
  CGRect clipRect = CGRectMake(0, 0, clipBox.GetWidth(), clipBox.GetHeight());
  CGPathRef clipPath = [LynxBackgroundUtils
      createBezierPathWithRoundedRect:clipRect
                          borderRadii:[self borderRadiiWithRoundedRectangle:clipBox]];
  UIColor *shadowColor = [self colorFromARGB:color];
  if (inset && emptyHole) {
    // No hole remains. Fill the padding box without blurring its clipping edge.
    CAShapeLayer *fill = [CAShapeLayer layer];
    fill.frame = [self rectForRoundedRectangle:clipBox applyingOffsets:YES];
    fill.path = clipPath;
    fill.fillColor = shadowColor.CGColor;
    [container addSublayer:fill];
    CGPathRelease(clipPath);
    return container;
  }

  CGRect shadowRect =
      CGRectMake(shadowBox.GetX() - clipBox.GetX(), shadowBox.GetY() - clipBox.GetY(),
                 shadowBox.GetWidth(), shadowBox.GetHeight());
  CGPathRef shadowPath = [LynxBackgroundUtils
      createBezierPathWithRoundedRect:shadowRect
                          borderRadii:[self borderRadiiWithRoundedRectangle:shadowBox]];
  // Extend the inverse path beyond both boxes so its outer edge cannot affect the visible blur.
  CGFloat extent = MAX(blurRadius, 0.f) * 3.f + 1.f;
  CGRect outerRect = CGRectInset(CGRectUnion(clipRect, shadowRect), -extent, -extent);
  UIBezierPath *path = [UIBezierPath bezierPathWithCGPath:shadowPath];
  if (inset) {
    path = [path bezierPathByReversingPath];
    [path appendPath:[UIBezierPath bezierPathWithRect:outerRect]];
  }
  CALayer *layer = [CALayer layer];
  layer.frame = [self rectForRoundedRectangle:clipBox applyingOffsets:YES];
  layer.shadowPath = path.CGPath;
  layer.shadowColor = shadowColor.CGColor;
  layer.shadowOpacity = 1.f;
  layer.shadowOffset = CGSizeZero;  // The recorded shadow box already includes the CSS offset.
  layer.shadowRadius = MAX(blurRadius, 0.f) * 0.5f;

  CAShapeLayer *mask = [CAShapeLayer layer];
  // The outset mask must extend outside the layer's bounds.
  mask.frame = inset ? clipRect : outerRect;
  CGMutablePathRef maskPath = CGPathCreateMutable();
  CGAffineTransform translation =
      CGAffineTransformMakeTranslation(-mask.frame.origin.x, -mask.frame.origin.y);
  CGPathAddPath(maskPath, &translation, clipPath);
  if (!inset) {
    CGPathAddRect(maskPath, &translation, outerRect);
    mask.fillRule = kCAFillRuleEvenOdd;
  }
  mask.path = maskPath;
  layer.mask = mask;
  [container addSublayer:layer];
  CGPathRelease(maskPath);
  CGPathRelease(shadowPath);
  CGPathRelease(clipPath);
  return container;
}

- (CALayer *)createLinearGradientLayerWithAngle:(float)angle
                                         colors:(NSArray<NSNumber *> *)colors
                                          stops:(NSArray<NSNumber *> *)stops
                                      originBox:(const RoundedRectangle &)originBox
                                        clipBox:(const RoundedRectangle &)clipBox
                                        repeatX:(int32_t)repeatX
                                        repeatY:(int32_t)repeatY {
  CGRect clipRect = [self rectForRoundedRectangle:clipBox applyingOffsets:YES];
  if (CGRectIsEmpty(clipRect)) {
    return nil;
  }

  CGRect localBorderRect = CGRectMake(0, 0, clipRect.size.width, clipRect.size.height);
  CGRect originRect = [self rectForRoundedRectangle:originBox applyingOffsets:YES];
  CGRect localPaintRect =
      CGRectOffset(originRect, -CGRectGetMinX(clipRect), -CGRectGetMinY(clipRect));

  LynxBackgroundLinearGradientDrawable *drawable =
      [[LynxBackgroundLinearGradientDrawable alloc] initWithArray:@[ @(angle), colors, stops ]];
  if (drawable == nil) {
    return nil;
  }

  drawable.repeatX = static_cast<LynxBackgroundRepeatType>(repeatX);
  drawable.repeatY = static_cast<LynxBackgroundRepeatType>(repeatY);
  [drawable prepareGradientWithBorderBox:localBorderRect
                             andPaintBox:localPaintRect
                             andClipRect:localBorderRect];

  CALayer *layer = drawable.verticalRepeatLayer;
  if (layer == nil) {
    return nil;
  }

  layer.frame = clipRect;

  if (clipBox.HasRadius()) {
    RoundedRectangle localClipBox = clipBox;
    localClipBox.SetX(0);
    localClipBox.SetY(0);
    [self applyRoundedRect:localClipBox toLayer:layer];
  }
  return layer;
}

- (CALayer *)layerForGradientDrawable:(LynxBackgroundGradientDrawable *)drawable
                            originBox:(const RoundedRectangle &)originBox
                              clipBox:(const RoundedRectangle &)clipBox
                              repeatX:(int32_t)repeatX
                              repeatY:(int32_t)repeatY {
  CGRect clipRect = [self rectForRoundedRectangle:clipBox applyingOffsets:YES];
  if (CGRectIsEmpty(clipRect)) {
    return nil;
  }

  CGRect localBorderRect = CGRectMake(0, 0, clipRect.size.width, clipRect.size.height);
  CGRect originRect = [self rectForRoundedRectangle:originBox applyingOffsets:YES];
  CGRect localPaintRect =
      CGRectOffset(originRect, -CGRectGetMinX(clipRect), -CGRectGetMinY(clipRect));
  drawable.repeatX = static_cast<LynxBackgroundRepeatType>(repeatX);
  drawable.repeatY = static_cast<LynxBackgroundRepeatType>(repeatY);
  [drawable prepareGradientWithBorderBox:localBorderRect
                             andPaintBox:localPaintRect
                             andClipRect:localBorderRect];

  CALayer *layer = drawable.verticalRepeatLayer;
  if (layer == nil) {
    return nil;
  }
  layer.frame = clipRect;
  if (clipBox.HasRadius()) {
    RoundedRectangle localClipBox = clipBox;
    localClipBox.SetX(0);
    localClipBox.SetY(0);
    [self applyRoundedRect:localClipBox toLayer:layer];
  }
  return layer;
}

- (void)applyRoundedRect:(const RoundedRectangle &)box toLayer:(CALayer *)layer {
  layer.mask = nil;
  layer.cornerRadius = 0;
  layer.masksToBounds = NO;

  if (!box.HasRadius()) {
    return;
  }

  if (box.IsUniformRadius()) {
    layer.cornerRadius = box.GetRadiusXTopLeft();
    layer.masksToBounds = YES;
    return;
  }

  LynxBorderRadii radii = [self borderRadiiWithRoundedRectangle:box];
  CGRect localRect = CGRectMake(0, 0, box.GetWidth(), box.GetHeight());
  [self applyRoundedMaskToLayer:layer maskFrame:layer.bounds rect:localRect borderRadii:radii];
}

- (LynxBorderRadii)borderRadiiWithRoundedRectangle:(const RoundedRectangle &)rect {
  LynxBorderRadii radii;
  radii.topLeftX.val = rect.GetRadiusXTopLeft();
  radii.topLeftX.unit = LynxBorderValueUnitDefault;
  radii.topLeftY.val = rect.GetRadiusYTopLeft();
  radii.topLeftY.unit = LynxBorderValueUnitDefault;
  radii.topRightX.val = rect.GetRadiusXTopRight();
  radii.topRightX.unit = LynxBorderValueUnitDefault;
  radii.topRightY.val = rect.GetRadiusYTopRight();
  radii.topRightY.unit = LynxBorderValueUnitDefault;
  radii.bottomRightX.val = rect.GetRadiusXBottomRight();
  radii.bottomRightX.unit = LynxBorderValueUnitDefault;
  radii.bottomRightY.val = rect.GetRadiusYBottomRight();
  radii.bottomRightY.unit = LynxBorderValueUnitDefault;
  radii.bottomLeftX.val = rect.GetRadiusXBottomLeft();
  radii.bottomLeftX.unit = LynxBorderValueUnitDefault;
  radii.bottomLeftY.val = rect.GetRadiusYBottomLeft();
  radii.bottomLeftY.unit = LynxBorderValueUnitDefault;
  return radii;
}

- (void)applyRoundedMaskToLayer:(CALayer *)layer
                      maskFrame:(CGRect)maskFrame
                           rect:(CGRect)rect
                    borderRadii:(LynxBorderRadii)radii {
  CAShapeLayer *maskLayer = [CAShapeLayer layer];
  maskLayer.frame = maskFrame;
  CGPathRef path = [LynxBackgroundUtils createBezierPathWithRoundedRect:rect borderRadii:radii];
  maskLayer.path = path;
  CGPathRelease(path);
  layer.mask = maskLayer;
}

- (void)positionImageLayer:(CALayer *)layer reused:(BOOL)reused {
  [self recordActiveClipsForLayer:layer];
  if (reused && layer.superlayer == _view.layer) {
    NSArray<CALayer *> *layers = _view.layer.sublayers;
    NSUInteger index = _refLayer == nil ? 0 : [layers indexOfObjectIdenticalTo:_refLayer] + 1;
    if (index < layers.count && layers[index] == layer) {
      _refLayer = layer;
      return;
    }
  }
  if (_refLayer == nil) {
    [_view.layer insertSublayer:layer atIndex:0];
  } else {
    [_view.layer insertSublayer:layer above:_refLayer];
  }
  _refLayer = layer;
}

- (void)insertLayer:(CALayer *)layer {
  _hasDrawnContent = YES;
  if (_refLayer == nil) {
    [_view.layer insertSublayer:layer atIndex:0];
  } else {
    [_view.layer insertSublayer:layer above:_refLayer];
  }
  [self recordActiveClipsForLayer:layer];
  [_contentLayers addObject:layer];
  _refLayer = layer;
}

- (void)insertLayer:(CALayer *)layer forOp:(DisplayListOpType)op {
  if ([self shouldInsertAsHostDecorationForOp:op]) {
    if (op == DisplayListOpType::kBackgroundImage || op == DisplayListOpType::kLinearGradient ||
        op == DisplayListOpType::kRadialGradient || op == DisplayListOpType::kConicGradient) {
      // Share geometry only between consecutive backgrounds. A custom drawing
      // callback can interleave gradients and fills; reusing an earlier group
      // would move a later gradient below the intervening fill.
      if (_hostBackgroundLayer == nil || _hostDecorationLayers.lastObject != _hostBackgroundLayer) {
        _hostBackgroundLayer = [LynxHostDrawingContainerLayer layer];
        [self insertHostDecorationLayer:_hostBackgroundLayer];
      }
      [_hostBackgroundLayer addSublayer:layer];
      [self recordActiveClipsForLayer:layer];
      return;
    }
    if ((op == DisplayListOpType::kFill || op == DisplayListOpType::kBorder) &&
        !CGRectEqualToRect(layer.frame, (CGRect){CGPointZero, op == DisplayListOpType::kBorder
                                                                  ? host_recording_size_
                                                                  : _view.bounds.size})) {
      // Host property synchronization changes decoration bounds. Preserve a
      // custom fill or border's offset and size in a child layer instead.
      // Borders covering the recorded host keep their CSS resize behavior.
      CALayer *container = [LynxHostDrawingContainerLayer layer];
      [container addSublayer:layer];
      layer = container;
    }
    [self insertHostDecorationLayer:layer];
  } else {
    [self insertLayer:layer];
  }
}

- (void)insertHostDecorationLayer:(CALayer *)layer {
  // Shared background groups may span clip changes; their drawing children own those scopes.
  if (layer != _hostBackgroundLayer) [self recordActiveClipsForLayer:layer];
  CALayer *hostLayer = _view.layer;
  CALayer *superLayer = hostLayer.superlayer;
  if (superLayer == nil) {
    [_hostDecorationLayers addObject:layer];
    return;
  }

  if (_hostDecorationRefLayer == nil) {
    [superLayer insertSublayer:layer below:hostLayer];
  } else {
    [superLayer insertSublayer:layer above:_hostDecorationRefLayer];
  }
  [_hostDecorationLayers addObject:layer];
  _hostDecorationRefLayer = layer;
}

- (BOOL)shouldInsertAsHostDecorationForOp:(DisplayListOpType)op {
  // Decorations before a clip or content retain their below-host placement. Foreground
  // commands must instead follow the text/image/native child in display order.
  if (_hasDrawnContent) return NO;
  if (sign_stack_.empty() || sign_stack_.top() != _view.renderer.sign) {
    return NO;
  }
  return op == DisplayListOpType::kFill || op == DisplayListOpType::kBorder ||
         op == DisplayListOpType::kBackgroundImage || op == DisplayListOpType::kLinearGradient ||
         op == DisplayListOpType::kRadialGradient || op == DisplayListOpType::kConicGradient ||
         op == DisplayListOpType::kBoxShadow;
}

- (UIImageView *)createImageView {
  UIImageView *imageView = [[LynxImageLoader imageService] imageView];
  if (imageView) {
    // TODO(songshourui.null): handle AnimatedImageCallBack here.
    // [[LynxImageLoader imageService] addAnimatedImageCallBack:imageView UI:ui];
  } else {
    // fallback to create UIImageView if no imageService
    imageView = [UIImageView new];
  }
  imageView.clipsToBounds = YES;
  imageView.contentMode = UIViewContentModeScaleToFill;
  imageView.userInteractionEnabled = YES;
  return imageView;
}

- (LynxImageManager *)imageManagerForID:(int32_t)imageManagerID {
  return [_renderer_context imageManagerForID:imageManagerID];
}

#pragma mark - Border Helpers

- (UIColor *)colorFromARGB:(int)argb {
  CGFloat a = ((argb >> 24) & 0xFF) / 255.0;
  CGFloat r = ((argb >> 16) & 0xFF) / 255.0;
  CGFloat g = ((argb >> 8) & 0xFF) / 255.0;
  CGFloat b = (argb & 0xFF) / 255.0;
  return [UIColor colorWithRed:r green:g blue:b alpha:a];
}

- (LynxBorderStyle)lynxBorderStyleFromInt:(int)style {
  switch (style) {
    case 0:
      return LynxBorderStyleSolid;
    case 1:
      return LynxBorderStyleDashed;
    case 2:
      return LynxBorderStyleDotted;
    case 3:
      return LynxBorderStyleDouble;
    case 4:
      return LynxBorderStyleGroove;
    case 5:
      return LynxBorderStyleRidge;
    case 6:
      return LynxBorderStyleInset;
    case 7:
      return LynxBorderStyleOutset;
    case 8:
      return LynxBorderStyleHidden;
    case 9:
      return LynxBorderStyleNone;
    default:
      return LynxBorderStyleNone;
  }
}

- (UIImage *)createBorderImageWithOutBox:(const RoundedRectangle &)outBox
                                   inner:(const RoundedRectangle &)innerBox
                                  colors:(NSArray<UIColor *> *)colors
                                  styles:(NSArray<NSNumber *> *)styles {
  // Validate output box dimensions
  const CGFloat width = outBox.GetWidth();
  const CGFloat height = outBox.GetHeight();
  if (width <= 0 || height <= 0) {
    return nil;
  }
  CGSize size = CGSizeMake(width, height);

  // Calculate border insets with non-negative constraint: {top, left, bottom, right}
  const CGFloat topInset = MAX(0.0f, innerBox.GetY() - outBox.GetY());
  const CGFloat leftInset = MAX(0.0f, innerBox.GetX() - outBox.GetX());
  const CGFloat bottomInset =
      MAX(0.0f, outBox.GetY() + outBox.GetHeight() - innerBox.GetY() - innerBox.GetHeight());
  const CGFloat rightInset =
      MAX(0.0f, outBox.GetX() + outBox.GetWidth() - innerBox.GetX() - innerBox.GetWidth());

  UIEdgeInsets borderInsets = UIEdgeInsetsMake(topInset, leftInset, bottomInset, rightInset);

  // Check if there's any valid border width
  if (borderInsets.top == 0 && borderInsets.left == 0 && borderInsets.bottom == 0 &&
      borderInsets.right == 0) {
    return nil;
  }

  // Convert to LynxBorderColors (order: top, left, bottom, right)
  LynxBorderColors borderColors;
  borderColors.top = colors[0].CGColor;
  borderColors.left = colors[3].CGColor;
  borderColors.bottom = colors[2].CGColor;
  borderColors.right = colors[1].CGColor;

  // Convert to LynxBorderStyles (order: top, left, bottom, right)
  LynxBorderStyles borderStyles;
  borderStyles.top = [self lynxBorderStyleFromInt:styles[0].intValue];
  borderStyles.left = [self lynxBorderStyleFromInt:styles[3].intValue];
  borderStyles.bottom = [self lynxBorderStyleFromInt:styles[2].intValue];
  borderStyles.right = [self lynxBorderStyleFromInt:styles[1].intValue];

  // Get corner radii
  LynxBorderRadii cornerRadii = [self borderRadiiWithRoundedRectangle:outBox];

  // Generate border image using existing utility
  return LynxGetBorderLayerImage(borderStyles, size, cornerRadii, borderInsets, borderColors, NO);
}

@end

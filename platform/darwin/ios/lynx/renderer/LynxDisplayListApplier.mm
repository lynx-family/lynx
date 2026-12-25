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
#import <Lynx/LynxWeakProxy.h>
#import <Lynx/UIView+Lynx.h>
#import "LynxClipMask.h"
#import "LynxDisplayListApplier+Internal.h"
#import "LynxTextraLayer.h"

#include <cmath>
#include "base/include/vector.h"
#include "core/renderer/ui_wrapper/painting/ios/path_darwin.h"
#include "gfx/public/display_list_reader.h"
#include "gfx/public/rounded_rectangle.h"

// Drawing children retain their own bounds inside a container that follows host geometry.
@interface LynxHostDrawingContainerLayer : CALayer
@end

// Display-list scopes share the host coordinate system and have no native hit target.
@interface LynxDisplayListClipView : UIView
@end

@implementation LynxDisplayListClipView
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
  UIView *hit = [super hitTest:point withEvent:event];
  return hit == self ? nil : hit;
}
@end

@implementation LynxHostDrawingContainerLayer
@end

// The renderer host stays in its native parent. Its mask covers both the
// decorations and this inner view, which owns the independent overflow clip.
@interface LynxMaskedContentView : UIView
@end

@implementation LynxMaskedContentView
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
  UIView *hit = [super hitTest:point withEvent:event];
  return hit == self ? nil : hit;
}

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
  return YES;
}
@end

@interface LynxRendererContext (TextContentReuse)
// Stable while the context owns this Page; changes when the Page is replaced.
- (id)textBundleIdentityForID:(int32_t)textID;
@end

using namespace lynx;
using namespace lynx::tasm;

namespace {

struct DrawingScope {
  int32_t sign;
  float x;
  float y;
  NSUInteger clip_count;
};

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

UIColor *ColorFromARGB(uint32_t argb) {
  return [UIColor colorWithRed:((argb >> 16) & 0xFF) / 255.0
                         green:((argb >> 8) & 0xFF) / 255.0
                          blue:(argb & 0xFF) / 255.0
                         alpha:((argb >> 24) & 0xFF) / 255.0];
}

LynxBorderStyle BorderStyleFromInt(int32_t style) {
  static constexpr LynxBorderStyle kStyles[] = {
      LynxBorderStyleSolid,  LynxBorderStyleDashed, LynxBorderStyleDotted, LynxBorderStyleDouble,
      LynxBorderStyleGroove, LynxBorderStyleRidge,  LynxBorderStyleInset,  LynxBorderStyleOutset,
      LynxBorderStyleHidden, LynxBorderStyleNone,
  };
  return (style >= 0 && style < 10) ? kStyles[style] : LynxBorderStyleNone;
}

RoundedRectangle MakeRoundedRectangle(float x, float y, float w, float h, bool has_radii,
                                      const float *radii) {
  RoundedRectangle rect;
  rect.SetX(x);
  rect.SetY(y);
  rect.SetWidth(w);
  rect.SetHeight(h);
  if (has_radii) {
    rect.SetRadiusXTopLeft(radii[0]);
    rect.SetRadiusYTopLeft(radii[1]);
    rect.SetRadiusXTopRight(radii[2]);
    rect.SetRadiusYTopRight(radii[3]);
    rect.SetRadiusXBottomRight(radii[4]);
    rect.SetRadiusYBottomRight(radii[5]);
    rect.SetRadiusXBottomLeft(radii[6]);
    rect.SetRadiusYBottomLeft(radii[7]);
  }
  return rect;
}

LynxBorderRadii BorderRadiiWithRoundedRectangle(const RoundedRectangle &rect) {
  LynxBorderRadii radii;
  radii.topLeftX = {rect.GetRadiusXTopLeft(), LynxBorderValueUnitDefault};
  radii.topLeftY = {rect.GetRadiusYTopLeft(), LynxBorderValueUnitDefault};
  radii.topRightX = {rect.GetRadiusXTopRight(), LynxBorderValueUnitDefault};
  radii.topRightY = {rect.GetRadiusYTopRight(), LynxBorderValueUnitDefault};
  radii.bottomRightX = {rect.GetRadiusXBottomRight(), LynxBorderValueUnitDefault};
  radii.bottomRightY = {rect.GetRadiusYBottomRight(), LynxBorderValueUnitDefault};
  radii.bottomLeftX = {rect.GetRadiusXBottomLeft(), LynxBorderValueUnitDefault};
  radii.bottomLeftY = {rect.GetRadiusYBottomLeft(), LynxBorderValueUnitDefault};
  return radii;
}

CGRect OffsetBoxRect(const RoundedRectangle &rect, CGFloat left_offset, CGFloat top_offset) {
  return CGRectMake(static_cast<CGFloat>(rect.GetX()) + left_offset,
                    static_cast<CGFloat>(rect.GetY()) + top_offset, rect.GetWidth(),
                    rect.GetHeight());
}

CAShapeLayer *CreateRoundedMaskLayer(CGRect maskFrame, CGRect rect, const RoundedRectangle &box) {
  CAShapeLayer *maskLayer = [CAShapeLayer layer];
  maskLayer.frame = maskFrame;
  CGPathRef path =
      [LynxBackgroundUtils createBezierPathWithRoundedRect:rect
                                               borderRadii:BorderRadiiWithRoundedRectangle(box)];
  maskLayer.path = path;
  CGPathRelease(path);
  return maskLayer;
}

void ApplyRoundedRectToLayer(const RoundedRectangle &box, CALayer *layer) {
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
  layer.mask =
      CreateRoundedMaskLayer(layer.bounds, CGRectMake(0, 0, box.GetWidth(), box.GetHeight()), box);
}

CAShapeLayer *CreateEvenOddRingShapeLayer(CGRect frame, const RoundedRectangle &outer,
                                          const RoundedRectangle &inner) {
  CGRect outerRect = CGRectMake(0, 0, outer.GetWidth(), outer.GetHeight());
  CGRect innerRect = CGRectMake(inner.GetX() - outer.GetX(), inner.GetY() - outer.GetY(),
                                inner.GetWidth(), inner.GetHeight());
  CGPathRef outerPath =
      [LynxBackgroundUtils createBezierPathWithRoundedRect:outerRect
                                               borderRadii:BorderRadiiWithRoundedRectangle(outer)];
  CGPathRef innerPath =
      [LynxBackgroundUtils createBezierPathWithRoundedRect:innerRect
                                               borderRadii:BorderRadiiWithRoundedRectangle(inner)];
  CGMutablePathRef path = CGPathCreateMutable();
  CGPathAddPath(path, nullptr, outerPath);
  CGPathAddPath(path, nullptr, innerPath);
  CAShapeLayer *layer = [CAShapeLayer layer];
  layer.frame = frame;
  layer.fillRule = kCAFillRuleEvenOdd;
  layer.path = path;
  CGPathRelease(path);
  CGPathRelease(innerPath);
  CGPathRelease(outerPath);
  return layer;
}

CAShapeLayer *CreateClipShapeForPath(const gfx::Path *path, gfx::PathFillRule fillRule, CGFloat x,
                                     CGFloat y) {
  CAShapeLayer *shape = [CAShapeLayer layer];
  shape.fillRule =
      fillRule == gfx::PathFillRule::kEvenOdd ? kCAFillRuleEvenOdd : kCAFillRuleNonZero;
  // The Darwin painting context supplies a fixed PathDarwin factory.
  CGPathRef nativePath =
      path ? static_cast<const PathDarwin &>(path->GetImpl()).GetCGPath() : nullptr;
  if (nativePath && x == 0 && y == 0) {
    shape.path = nativePath;
    return shape;
  }
  CGAffineTransform translation = CGAffineTransformMakeTranslation(x, y);
  CGPathRef placed = nativePath ? CGPathCreateCopyByTransformingPath(nativePath, &translation)
                                : CGPathCreateMutable();
  shape.path = placed;
  CGPathRelease(placed);
  return shape;
}

struct GradientArrays {
  NSMutableArray<NSNumber *> *colors;
  NSMutableArray<NSNumber *> *stops;
};

GradientArrays ReadGradientArrays(const DisplayListReader &reader, const DisplayListItem &item,
                                  uint32_t colorCount, uint32_t stopCount) {
  NSMutableArray<NSNumber *> *colors = [NSMutableArray arrayWithCapacity:colorCount];
  const uint32_t *colorData = reader.Colors(item);
  for (uint32_t i = 0; i < colorCount; ++i) {
    [colors addObject:@(colorData[i])];
  }
  NSMutableArray<NSNumber *> *stops = [NSMutableArray arrayWithCapacity:stopCount];
  const float *stopData = reader.Stops(item);
  for (uint32_t i = 0; i < stopCount; ++i) {
    [stops addObject:@(stopData[i] * 100.0f)];
  }
  return {colors, stops};
}

CALayer *CreateGradientLayer(LynxBackgroundGradientDrawable *drawable,
                             const RoundedRectangle &originBox, const RoundedRectangle &clipBox,
                             CGRect clipRect, int32_t repeatX, int32_t repeatY, CGFloat leftOffset,
                             CGFloat topOffset) {
  if (drawable == nil || CGRectIsEmpty(clipRect)) {
    return nil;
  }
  CGRect localBorderRect = CGRectMake(0, 0, clipRect.size.width, clipRect.size.height);
  CGRect originRect = OffsetBoxRect(originBox, leftOffset, topOffset);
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
    ApplyRoundedRectToLayer(localClipBox, layer);
  }
  return layer;
}

CALayer *CreateBoxShadowLayer(const RoundedRectangle &shadowBox, const RoundedRectangle &clipBox,
                              uint32_t color, float blurRadius, BOOL inset, CGFloat leftOffset,
                              CGFloat topOffset, CGSize hostSize) {
  const BOOL emptyHole = shadowBox.GetWidth() <= 0.f || shadowBox.GetHeight() <= 0.f;
  if (clipBox.GetWidth() <= 0.f || clipBox.GetHeight() <= 0.f || (!inset && emptyHole)) {
    return nil;
  }

  // Keep the drawing in a child layer: host decoration synchronization changes the container
  // bounds.
  CALayer *container = [LynxHostDrawingContainerLayer layer];
  container.frame = (CGRect){CGPointZero, hostSize};
  CGRect clipRect = CGRectMake(0, 0, clipBox.GetWidth(), clipBox.GetHeight());
  CGPathRef clipPath = [LynxBackgroundUtils
      createBezierPathWithRoundedRect:clipRect
                          borderRadii:BorderRadiiWithRoundedRectangle(clipBox)];
  UIColor *shadowColor = ColorFromARGB(color);
  if (inset && emptyHole) {
    // No hole remains. Fill the padding box without blurring its clipping edge.
    CAShapeLayer *fill = [CAShapeLayer layer];
    fill.frame = OffsetBoxRect(clipBox, leftOffset, topOffset);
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
                          borderRadii:BorderRadiiWithRoundedRectangle(shadowBox)];
  // Extend the inverse path beyond both boxes so its outer edge cannot affect the visible blur.
  CGFloat extent = MAX(blurRadius, 0.f) * 3.f + 1.f;
  CGRect outerRect = CGRectInset(CGRectUnion(clipRect, shadowRect), -extent, -extent);
  UIBezierPath *path = [UIBezierPath bezierPathWithCGPath:shadowPath];
  if (inset) {
    path = [path bezierPathByReversingPath];
    [path appendPath:[UIBezierPath bezierPathWithRect:outerRect]];
  }
  CALayer *layer = [CALayer layer];
  layer.frame = OffsetBoxRect(clipBox, leftOffset, topOffset);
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

UIImage *CreateBorderImage(const RoundedRectangle &outBox, UIEdgeInsets borderInsets,
                           const uint32_t colors[4], const int32_t styles[4]) {
  if (borderInsets.top == 0 && borderInsets.left == 0 && borderInsets.bottom == 0 &&
      borderInsets.right == 0) {
    return nil;
  }
  // Retain UIColor instances until LynxGetBorderLayerImage finishes using their CGColors.
  UIColor *topColor = ColorFromARGB(colors[0]);
  UIColor *rightColor = ColorFromARGB(colors[1]);
  UIColor *bottomColor = ColorFromARGB(colors[2]);
  UIColor *leftColor = ColorFromARGB(colors[3]);
  LynxBorderColors borderColors = {
      .top = topColor.CGColor,
      .left = leftColor.CGColor,
      .bottom = bottomColor.CGColor,
      .right = rightColor.CGColor,
  };
  LynxBorderStyles borderStyles = {
      .top = BorderStyleFromInt(styles[0]),
      .left = BorderStyleFromInt(styles[3]),
      .bottom = BorderStyleFromInt(styles[2]),
      .right = BorderStyleFromInt(styles[1]),
  };
  return LynxGetBorderLayerImage(borderStyles, CGSizeMake(outBox.GetWidth(), outBox.GetHeight()),
                                 BorderRadiiWithRoundedRectangle(outBox), borderInsets,
                                 borderColors, NO);
}

CGBlendMode MaskBlendMode(MaskComposite op) {
  switch (op) {
    case MaskComposite::kSubtract:
      return kCGBlendModeSourceOut;
    case MaskComposite::kIntersect:
      return kCGBlendModeSourceIn;
    case MaskComposite::kExclude:
      return kCGBlendModeXOR;
    default:
      return kCGBlendModeNormal;
  }
}

}  // namespace

// Keep single masks and additive stacks as live Core Animation layers. Only
// non-additive operators require a backing store for the combined alpha plane.
@interface LynxFragmentMaskLayer : CALayer
- (void)beginSource:(MaskComposite)op;
- (void)addSourceLayer:(CALayer *)layer;
@property(nonatomic, weak) UIView *host;
- (void)imageDidChange:(CALayer *)layer;
- (void)stopAnimating;
@end

@implementation LynxFragmentMaskLayer {
  NSMutableArray<CALayer *> *_sources;
  base::Vector<CGBlendMode> _modes;
  NSMapTable<CALayer *, CAKeyframeAnimation *> *_animations;
  CADisplayLink *_displayLink;
}

- (void)beginSource:(MaskComposite)op {
  if (!_sources) {
    if (op == MaskComposite::kAdd) return;
    CALayer *bottom = [CALayer layer];
    bottom.frame = self.bounds;
    NSArray<CALayer *> *layers = self.sublayers;
    self.sublayers = nil;
    bottom.sublayers = layers;
    _sources = [NSMutableArray arrayWithObject:bottom];
    _modes.push_back(kCGBlendModeNormal);
    self.needsDisplayOnBoundsChange = YES;
    [self updateDisplayLink];
  }
  // An empty source also participates, e.g. intersect with a pending image.
  CALayer *source = [CALayer layer];
  source.frame = self.bounds;
  [_sources addObject:source];
  _modes.push_back(MaskBlendMode(op));
  [self setNeedsDisplay];
}

- (void)addSourceLayer:(CALayer *)layer {
  [(_sources.lastObject ?: self) addSublayer:layer];
}

- (void)imageDidChange:(CALayer *)layer {
  if (!layer || _host.layer.mask != self) return;
  if (_sources) [self setNeedsDisplay];
  [_animations removeObjectForKey:layer];
  // ImageManager installs discrete, equal-duration frames on the image tile.
  // A detached source has no presentation layer, so sample the same frames
  // when the mask needs Core Graphics composition.
  for (NSString *key in layer.animationKeys) {
    CAKeyframeAnimation *animation = (CAKeyframeAnimation *)[layer animationForKey:key];
    if (![animation isKindOfClass:CAKeyframeAnimation.class] ||
        ![animation.keyPath isEqualToString:@"contents"] || animation.duration <= 0 ||
        animation.values.count < 2) {
      continue;
    }
    if (!_animations) _animations = [NSMapTable strongToStrongObjectsMapTable];
    CAKeyframeAnimation *frames = [animation copy];
    frames.beginTime = CACurrentMediaTime();
    [_animations setObject:frames forKey:layer];
    break;
  }
  [self updateDisplayLink];
}

- (void)updateDisplayLink {
  if (!_sources || !_animations.count) {
    [self stopAnimating];
  } else if (!_displayLink) {
    _displayLink = [CADisplayLink displayLinkWithTarget:[LynxWeakProxy proxyWithTarget:self]
                                               selector:@selector(advanceImages:)];
    [_displayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
  }
}

- (void)advanceImages:(CADisplayLink *)link {
  if (!_host.window || _host.hidden) return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (CALayer *layer in _animations) {
    CAKeyframeAnimation *frames = [_animations objectForKey:layer];
    double elapsed = MAX(0.0, link.timestamp - frames.beginTime);
    double phase = fmod(elapsed, frames.duration) / frames.duration;
    NSUInteger index = MIN((NSUInteger)(phase * frames.values.count), frames.values.count - 1);
    id frame = frames.values[index];
    if (layer.contents != frame) {
      layer.contents = frame;
      [self setNeedsDisplay];
    }
  }
  [CATransaction commit];
}

- (void)stopAnimating {
  [_displayLink invalidate];
  _displayLink = nil;
}

- (void)dealloc {
  [_displayLink invalidate];
}

- (void)drawInContext:(CGContextRef)ctx {
  for (NSUInteger i = 0; i < _sources.count; ++i) {
    CGContextSaveGState(ctx);
    if (_modes[i] != kCGBlendModeNormal) {
      CGContextSetBlendMode(ctx, _modes[i]);
      CGContextBeginTransparencyLayerWithRect(ctx, self.bounds, nullptr);
      CGContextSetBlendMode(ctx, kCGBlendModeNormal);
    }
    [_sources[i] renderInContext:ctx];
    if (_modes[i] != kCGBlendModeNormal) {
      CGContextEndTransparencyLayer(ctx);
    }
    CGContextRestoreGState(ctx);
  }
}

@end

@interface LynxDisplayListApplier ()

- (void)pushClip:(CAShapeLayer *)clip;
- (void)insertHostDecorationLayer:(CALayer *)layer;
- (void)positionImageLayer:(CALayer *)layer reused:(BOOL)reused;
- (void)insertLayer:(CALayer *)layer forOp:(DisplayListOpType)op;
- (BOOL)shouldInsertAsHostDecorationForOp:(DisplayListOpType)op;

@end

@implementation LynxDisplayListApplier {
  __weak UIView<LynxRendererHost> *_view;
  LynxRendererContext *_renderer_context;
  DisplayListReader reader_;
  const DisplayList *applying_list_;
  CAShapeLayer *_ownerClip;
  LynxClipMaskTable *_clipMasks;
  NSMutableArray<CAShapeLayer *> *_scopeClips;
  UIView *_drawingScope;
  NSUInteger _drawingDepth;
  NSMutableArray<LynxDisplayListClipView *> *_clipViews;
  CAShapeLayer *_rootOverflowMask;

  base::Vector<DrawingScope> scopes_;
  float left_offset_;
  float top_offset_;
  CGSize host_recording_size_;

  base::Vector<RoundedRectangle> box_array_;

  LynxMaskedContentView *_maskedContentView;
  LynxFragmentMaskLayer *_maskLayer;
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

    _refLayer = nil;
    _hostDecorationRefLayer = nil;
    _contentImageViews = [NSMutableArray new];
    _contentLayers = [NSMutableArray new];
    _hostDecorationLayers = [NSMutableArray new];
  }
  return self;
}

- (void)applyClipPathProperty:(const SubtreeProperty &)property fromList:(const DisplayList *)list {
  const auto &clip = property.data.clip_path;
  _ownerClip = clip.path_index == UINT32_MAX
                   ? nil
                   : CreateClipShapeForPath(list ? list->GetPath(clip.path_index) : nullptr,
                                            clip.fill_rule, clip.x, clip.y);
}

- (void)pushClip:(CAShapeLayer *)clip {
  if (!_scopeClips) _scopeClips = [NSMutableArray new];
  [_scopeClips addObject:clip];
}

- (UIView *)drawingHost {
  // Materialize only scopes with local draws. A native renderer interrupts the
  // run; subsequent draws reopen these clips above that renderer in paint order.
  while (_drawingDepth < _scopeClips.count) {
    CAShapeLayer *clip = _scopeClips[_drawingDepth++];
    CGRect bounds = CGPathGetPathBoundingBox(clip.path);
    if (CGRectIsNull(bounds) || CGRectIsInfinite(bounds)) bounds = CGRectZero;
    LynxDisplayListClipView *scope = [[LynxDisplayListClipView alloc] initWithFrame:bounds];
    scope.bounds = bounds;
    if (CGPathIsRect(clip.path, nullptr)) {
      scope.clipsToBounds = YES;
    } else {
      CAShapeLayer *mask = [CAShapeLayer layer];
      mask.path = clip.path;
      mask.fillRule = clip.fillRule;
      mask.bounds = bounds;
      mask.anchorPoint = CGPointZero;
      mask.position = bounds.origin;
      scope.layer.mask = mask;
    }
    UIView *parent = _drawingScope ?: [self contentView];
    [parent addSubview:scope];
    if (_refLayer) {
      [parent.layer insertSublayer:scope.layer above:_refLayer];
    } else {
      [parent.layer insertSublayer:scope.layer atIndex:0];
    }
    if (!_clipViews) _clipViews = [NSMutableArray new];
    [_clipViews addObject:scope];
    _drawingScope = scope;
    _refLayer = nil;
  }
  return _drawingScope ?: [self contentView];
}

- (void)unwrapClipViews {
  for (UIView *scope in _clipViews.reverseObjectEnumerator) {
    UIView *parent = scope.superview;
    for (UIView *child in [scope.subviews copy]) {
      [parent insertSubview:child belowSubview:scope];
    }
    [scope removeFromSuperview];
  }
  [_clipViews removeAllObjects];
  [_scopeClips removeAllObjects];
  _drawingScope = nil;
  _drawingDepth = 0;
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

  UIView *contentView = [self contentView];
  NSArray<UIView *> *hostSubviewsSnapshot = [contentView.subviews copy];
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
        bool record_offset = !scopes_.empty();
        if (!record_offset) {
          host_recording_size_ = CGSizeMake(item.payload.begin.w, item.payload.begin.h);
        }
        DrawingScope scope{item.payload.begin.id, record_offset ? item.payload.begin.x : 0.f,
                           record_offset ? item.payload.begin.y : 0.f, _scopeClips.count};
        scopes_.push_back(scope);
        left_offset_ += scope.x;
        top_offset_ += scope.y;
        break;
      }
      case DisplayListOpType::kEnd: {
        if (scopes_.empty()) break;
        DrawingScope scope = scopes_.back();
        scopes_.pop_back();
        while (_drawingDepth > scope.clip_count) {
          _refLayer = _drawingScope.layer;
          _drawingScope = _drawingScope.superview;
          if (--_drawingDepth == 0) _drawingScope = nil;
        }
        [_scopeClips removeObjectsInRange:NSMakeRange(scope.clip_count,
                                                      _scopeClips.count - scope.clip_count)];
        left_offset_ -= scope.x;
        top_offset_ -= scope.y;
        break;
      }
      case DisplayListOpType::kFill: {
        auto clip_index = item.payload.fill.clip_index;
        CALayer *layer = [[CALayer alloc] init];
        layer.backgroundColor = ColorFromARGB(item.payload.fill.color).CGColor;
        [self applyRectToLayer:layer withBoxIndex:clip_index];
        if (clip_index >= 0 && static_cast<size_t>(clip_index) < box_array_.size()) {
          ApplyRoundedRectToLayer(box_array_[clip_index], layer);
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
          _hasDrawnContent = YES;
        } else {
          refView = nil;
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
        if (refView) {
          if (renderer == nil && _scopeClips.count) {
            [[self drawingHost] addSubview:refView];
          } else {
            _drawingScope = nil;
            _drawingDepth = 0;
          }
          _refLayer = refView.layer;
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
          ApplyRoundedRectToLayer(box, imageLayer);
          if (!box.HasRadius()) imageView.clipsToBounds = YES;
        } else {
          CGFloat radius = box.HasRadius() ? box.GetRadiusXTopLeft() : 0;
          if (imageLayer.mask != nil) imageLayer.mask = nil;
          if (imageLayer.cornerRadius != radius) imageLayer.cornerRadius = radius;
          if (!imageLayer.masksToBounds) imageLayer.masksToBounds = YES;
        }
        [imageManager setTarget:imageView];

        UIView *imageHost = [self drawingHost];
        UIView *previousView = refView.superview == imageHost ? refView : nil;
        NSArray<UIView *> *subviews = imageHost.subviews;
        NSUInteger index = previousView ? [subviews indexOfObjectIdenticalTo:previousView] + 1 : 0;
        if (imageView.superview != imageHost || index >= subviews.count ||
            subviews[index] != imageView) {
          if (previousView) {
            [imageHost insertSubview:imageView aboveSubview:previousView];
          } else {
            [imageHost insertSubview:imageView atIndex:0];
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
        [self applyImageLayerItem:item
                           reader:reader_
                            boxes:box_array_
                       leftOffset:left_offset_
                        topOffset:top_offset_
                           isMask:NO];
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
          borderLayer.borderColor = ColorFromARGB(item.payload.border.colors[0]).CGColor;
          if (outBox.HasRadius()) {
            borderLayer.cornerRadius = outBox.GetRadiusXTopLeft();
          }
          [self insertLayer:borderLayer forOp:op];
          break;
        }

        if (hasUniformColor && isSolid) {
          CAShapeLayer *borderLayer = CreateEvenOddRingShapeLayer(borderFrame, outBox, innerBox);
          borderLayer.fillColor = ColorFromARGB(item.payload.border.colors[0]).CGColor;
          [self insertLayer:borderLayer forOp:op];
          break;
        }

        UIImage *borderImage = CreateBorderImage(
            outBox, UIEdgeInsetsMake(topInset, leftInset, bottomInset, rightInset),
            item.payload.border.colors, item.payload.border.styles);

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
        [self pushClip:CreateClipShapeForPath(applying_list_->GetPath(clip.path_index),
                                              clip.fill_rule, clip.x + left_offset_,
                                              clip.y + top_offset_)];
        break;
      }
      case DisplayListOpType::kClipRect: {
        // Following decorations belong inside the clipped host, not in below-host siblings.
        // Leave decorations emitted before this clip (such as outset shadows) outside it.
        _hasDrawnContent = YES;
        RoundedRectangle roundedRect = MakeRoundedRectangle(
            item.payload.clip_rect.x + left_offset_, item.payload.clip_rect.y + top_offset_,
            item.payload.clip_rect.w, item.payload.clip_rect.h, item.payload.clip_rect.has_radii,
            item.payload.clip_rect.radii);
        CGRect rect = CGRectMake(roundedRect.GetX(), roundedRect.GetY(), roundedRect.GetWidth(),
                                 roundedRect.GetHeight());
        if (scopes_.size() > 1) {
          [self pushClip:CreateRoundedMaskLayer(CGRectZero, rect, roundedRect)];
          break;
        }
        // Clear previous clip state to avoid state leakage when multiple kClipRect in same frame
        _rootOverflowMask = nil;
        contentView.layer.cornerRadius = 0;
        contentView.layer.masksToBounds = NO;
        BOOL isFullView = CGRectEqualToRect(rect, contentView.bounds);

        if (item.payload.clip_rect.has_radii) {
          if (isFullView && roundedRect.IsUniformRadius()) {
            contentView.layer.cornerRadius = roundedRect.GetRadiusXTopLeft();
            contentView.layer.masksToBounds = YES;
          } else {
            _rootOverflowMask = CreateRoundedMaskLayer(contentView.bounds, rect, roundedRect);
          }
        } else if (isFullView) {
          contentView.layer.masksToBounds = YES;
        } else {
          CAShapeLayer *maskLayer = [CAShapeLayer layer];
          maskLayer.frame = contentView.bounds;
          maskLayer.path = [UIBezierPath bezierPathWithRect:rect].CGPath;
          _rootOverflowMask = maskLayer;
        }
        break;
      }
      case DisplayListOpType::kRecordBox: {
        box_array_.emplace_back(
            MakeRoundedRectangle(item.payload.record_box.x, item.payload.record_box.y,
                                 item.payload.record_box.w, item.payload.record_box.h,
                                 item.payload.record_box.has_radii, item.payload.record_box.radii));
        break;
      }
      case DisplayListOpType::kLinearGradient:
      case DisplayListOpType::kConicGradient:
      case DisplayListOpType::kRadialGradient: {
        [self applyImageLayerItem:item
                           reader:reader_
                            boxes:box_array_
                       leftOffset:left_offset_
                        topOffset:top_offset_
                           isMask:NO];
        break;
      }
      case DisplayListOpType::kBoxShadow: {
        const auto &shadow = item.payload.box_shadow;
        if (shadow.shadow_box_index < 0 || shadow.clip_box_index < 0 ||
            static_cast<size_t>(shadow.shadow_box_index) >= box_array_.size() ||
            static_cast<size_t>(shadow.clip_box_index) >= box_array_.size()) {
          break;
        }
        CALayer *layer = CreateBoxShadowLayer(box_array_[shadow.shadow_box_index],
                                              box_array_[shadow.clip_box_index], shadow.color,
                                              shadow.blur_radius, shadow.clip_mode == 1,
                                              left_offset_, top_offset_, _view.bounds.size);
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

- (void)applyImageLayerItem:(const DisplayListItem &)item
                     reader:(const DisplayListReader &)reader
                      boxes:(const base::Vector<RoundedRectangle> &)boxes
                 leftOffset:(float)leftOffset
                  topOffset:(float)topOffset
                     isMask:(BOOL)isMask {
  const auto op = item.type;
  switch (op) {
    case DisplayListOpType::kBackgroundImage: {
      const auto &background = item.payload.background_image;
      if (background.tiling_index < 0 || background.clip_index < 0 ||
          static_cast<size_t>(background.tiling_index) >= boxes.size() ||
          static_cast<size_t>(background.clip_index) >= boxes.size()) {
        break;
      }
      LynxImageManager *imageManager = [self imageManagerForID:background.image_id];
      const auto &tilingBox = boxes[background.tiling_index];
      const auto &clipBox = boxes[background.clip_index];
      CGRect clipRect = OffsetBoxRect(clipBox, leftOffset, topOffset);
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
      __weak LynxFragmentMaskLayer *weakMask = isMask ? _maskLayer : nil;
      __weak CALayer *weakImageLayer = imageLayer;
      __weak CAReplicatorLayer *weakHorizontal = horizontal;
      __weak CAReplicatorLayer *weakVertical = vertical;
      // Capture geometry by value; the display list may change before loading completes.
      const CGRect fallbackRect = CGRectMake(tilingBox.GetX(), tilingBox.GetY(),
                                             tilingBox.GetWidth(), tilingBox.GetHeight());
      const CGPoint clipOrigin = CGPointMake(clipBox.GetX(), clipBox.GetY());
      const CGPoint hostOffset = CGPointMake(leftOffset, topOffset);
      const BackgroundSizeMode sizeMode = background.size_mode;
      const bool needsIntrinsicSize = sizeMode != BackgroundSizeMode::kResolved;
      const CGPoint position = CGPointMake(background.position_x, background.position_y);
      void (^updateGeometry)(CGSize) = ^(CGSize imageSize) {
        CALayer *target = weakImageLayer;
        [weakMask imageDidChange:target];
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
      if (!needsIntrinsicSize) updateGeometry(CGSizeZero);
      if (needsIntrinsicSize || isMask) {
        [imageManager setLayerTarget:imageLayer imageSizeDidChange:updateGeometry];
      } else {
        [imageManager setLayerTarget:imageLayer];
      }
      // Replicate one image target so asynchronous updates reach every tile.
      [horizontal addSublayer:imageLayer];
      [vertical addSublayer:horizontal];
      if (clipBox.HasRadius()) {
        ApplyRoundedRectToLayer(clipBox, vertical);
      }
      vertical.masksToBounds = YES;
      [self insertImageLayer:vertical forOp:op isMask:isMask];
      break;
    }
    case DisplayListOpType::kLinearGradient: {
      const auto &g = item.payload.linear_gradient;
      if (g.color_count > static_cast<uint32_t>(INT32_MAX) || g.tiling_index < 0 ||
          static_cast<size_t>(g.tiling_index) >= boxes.size() || g.clip_index < 0 ||
          static_cast<size_t>(g.clip_index) >= boxes.size()) {
        break;
      }
      const auto &clipBox = boxes[g.clip_index];
      CGRect clipRect = OffsetBoxRect(clipBox, leftOffset, topOffset);
      if (CGRectIsEmpty(clipRect)) {
        break;
      }
      GradientArrays arrays = ReadGradientArrays(reader, item, g.color_count, g.stop_count);
      LynxBackgroundLinearGradientDrawable *drawable = [[LynxBackgroundLinearGradientDrawable alloc]
          initWithArray:@[ @(g.angle), arrays.colors, arrays.stops ]];
      CALayer *gradientLayer =
          CreateGradientLayer(drawable, boxes[g.tiling_index], clipBox, clipRect, g.repeat_x,
                              g.repeat_y, leftOffset, topOffset);
      if (gradientLayer != nil && g.inner_clip_index_plus_one > 0) {
        const auto &inner = boxes[g.inner_clip_index_plus_one - 1];
        gradientLayer.mask = CreateEvenOddRingShapeLayer(
            CGRectMake(0, 0, clipBox.GetWidth(), clipBox.GetHeight()), clipBox, inner);
      }
      if (gradientLayer != nil) {
        [self insertImageLayer:gradientLayer forOp:op isMask:isMask];
      }
      break;
    }
    case DisplayListOpType::kConicGradient:
    case DisplayListOpType::kRadialGradient: {
      bool conic = op == DisplayListOpType::kConicGradient;
      const auto &g = conic ? item.payload.conic_gradient : item.payload.radial_gradient;
      if (g.tiling_index < 0 || static_cast<size_t>(g.tiling_index) >= boxes.size() ||
          g.clip_index < 0 || static_cast<size_t>(g.clip_index) >= boxes.size()) {
        break;
      }
      const auto &clipBox = boxes[g.clip_index];
      CGRect clipRect = OffsetBoxRect(clipBox, leftOffset, topOffset);
      if (CGRectIsEmpty(clipRect)) {
        break;
      }
      GradientArrays arrays = ReadGradientArrays(reader, item, g.color_count, g.stop_count);
      LynxBackgroundGradientDrawable *drawable;
      if (conic) {
        NSArray *center = @[
          @(g.center_x), @(LynxPlatformLengthUnitNumber), @(g.center_y),
          @(LynxPlatformLengthUnitNumber)
        ];
        drawable = [[LynxBackgroundConicGradientDrawable alloc]
            initWithArray:@[ @(g.angle), center, arrays.colors, arrays.stops ]];
      } else {
        NSArray *shape = @[
          @(LynxRadialGradientShapeEllipse), @(LynxRadialGradientSizeLength),
          @(LynxRadialCenterTypePX), @(g.center_x), @(LynxRadialCenterTypePX), @(g.center_y), @0,
          @0, @0, @0, @(g.radius_x), @(LynxPlatformLengthUnitNumber), @(g.radius_y),
          @(LynxPlatformLengthUnitNumber)
        ];
        drawable = [[LynxBackgroundRadialGradientDrawable alloc]
            initWithArray:@[ shape, arrays.colors, arrays.stops ]];
      }
      CALayer *gradientLayer =
          CreateGradientLayer(drawable, boxes[g.tiling_index], clipBox, clipRect, g.repeat_x,
                              g.repeat_y, leftOffset, topOffset);
      if (gradientLayer != nil) {
        [self insertImageLayer:gradientLayer forOp:op isMask:isMask];
      }
      break;
    }
    default:
      break;
  }
}

- (void)clearMask {
  if (_maskLayer) {
    [_maskLayer stopAnimating];
    _view.layer.mask = nil;
    _maskLayer = nil;
  }
  [self updateMaskContainer:NO];
}

- (void)applyMaskProperty:(const SubtreeProperty &)property fromList:(const DisplayList *)list {
  if (_view == nil) {
    return;
  }
  const DisplayList *maskList =
      (property.data.mask.has_mask && list != nullptr) ? list->GetMaskDisplayList() : nullptr;
  if (maskList == nullptr || maskList->GetContentItemsSize() == 0) {
    [self clearMask];
    return;
  }
  [self updateMaskContainer:YES];
  base::Vector<RoundedRectangle> maskBoxes;
  DisplayListReader maskReader(*maskList);
  while (maskReader.HasNext()) {
    const auto &item = maskReader.Next();
    switch (item.type) {
      case DisplayListOpType::kBeginMaskLayer:
        [_maskLayer beginSource:item.payload.begin_mask_layer.composite];
        break;
      case DisplayListOpType::kRecordBox:
        maskBoxes.emplace_back(
            MakeRoundedRectangle(item.payload.record_box.x, item.payload.record_box.y,
                                 item.payload.record_box.w, item.payload.record_box.h,
                                 item.payload.record_box.has_radii, item.payload.record_box.radii));
        break;
      case DisplayListOpType::kBackgroundImage:
      case DisplayListOpType::kLinearGradient:
      case DisplayListOpType::kRadialGradient:
      case DisplayListOpType::kConicGradient:
        [self applyImageLayerItem:item
                           reader:maskReader
                            boxes:maskBoxes
                       leftOffset:0
                        topOffset:0
                           isMask:YES];
        break;
      default:
        break;
    }
  }
}

- (UIView *)contentView {
  return _maskedContentView ?: _view;
}

- (void)moveRendererChildrenFrom:(UIView *)from to:(UIView *)to {
  for (UIView *child in from.subviews) {
    LynxRenderer *renderer = [(id<LynxRendererHost>)child renderer];
    if (from == _view && !renderer && !child.lynxSign &&
        ![_previousImageViews containsObject:child]) {
      // Keep native implementation details such as scroll indicators in place.
      continue;
    }
    [to addSubview:child];
    [renderer reattachHostDecorationLayers];
  }
}

- (void)updateMaskContainer:(BOOL)masked {
  if (!masked) {
    if (_maskedContentView) {
      [self moveRendererChildrenFrom:_maskedContentView to:_view];
      [_maskedContentView removeFromSuperview];
      _maskedContentView = nil;
    }
    return;
  }
  if (!_maskedContentView) {
    _maskedContentView = [[LynxMaskedContentView alloc] initWithFrame:_view.bounds];
    [self moveRendererChildrenFrom:_view to:_maskedContentView];
    [_view insertSubview:_maskedContentView atIndex:0];
  }
  _maskedContentView.frame = _view.bounds;
  _maskedContentView.bounds = _view.bounds;
  [_maskLayer stopAnimating];
  _maskLayer = [LynxFragmentMaskLayer layer];
  _maskLayer.host = _view;
  _maskLayer.contentsScale = _view.window.screen.scale ?: _view.contentScaleFactor;
  _maskLayer.frame = _view.bounds;
  _view.layer.mask = _maskLayer;
}

- (void)insertImageLayer:(CALayer *)layer forOp:(DisplayListOpType)op isMask:(BOOL)isMask {
  if (isMask) {
    [_maskLayer addSourceLayer:layer];
  } else {
    [self insertLayer:layer forOp:op];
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
  [self resetContent];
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
  [self resetContent];
  _ownerClip = nil;
  [self clearMask];
}

- (void)resetContent {
  LynxClearClipMasks(&_clipMasks);
  [self unwrapClipViews];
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
  scopes_.clear();
  // Clear previous clip state
  _rootOverflowMask = nil;
  CALayer *contentLayer = [self contentView].layer;
  contentLayer.cornerRadius = 0;
  contentLayer.masksToBounds = NO;

  [_contentImageViews makeObjectsPerformSelector:@selector(removeFromSuperview)];
  [_contentImageViews removeAllObjects];

  [_contentLayers makeObjectsPerformSelector:@selector(removeFromSuperlayer)];
  [_contentLayers removeAllObjects];

  [_hostDecorationLayers makeObjectsPerformSelector:@selector(removeFromSuperlayer)];
  [_hostDecorationLayers removeAllObjects];
}

- (void)detachHostDecorationLayers {
  _hostDecorationRefLayer = nil;
  [_hostDecorationLayers makeObjectsPerformSelector:@selector(removeFromSuperlayer)];
}

- (void)reattachHostDecorationLayers {
  CALayer *hostLayer = [self contentView].layer;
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

  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  if (_maskLayer) {
    // A scroll view moves its bounds origin, while the mask uses the viewport.
    _maskedContentView.frame = _view.bounds;
    _maskedContentView.bounds = _view.bounds;
    _maskLayer.frame = _view.bounds;
  }
  CALayer *hostLayer = [self contentView].layer;
  float hostOpacity = hostLayer.opacity;
  BOOL hostHidden = hostLayer.hidden || (!_maskedContentView && _view.hidden);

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

  if (_ownerClip || _rootOverflowMask || _clipMasks) {
    LynxSyncClipMasks(&_clipMasks, hostLayer, _hostDecorationLayers, _ownerClip, _rootOverflowMask);
  }
  [CATransaction commit];
}

- (void)onRebuildSubRenderers {
  [self unwrapClipViews];
  [_contentImageViews makeObjectsPerformSelector:@selector(removeFromSuperview)];
  [_contentImageViews removeAllObjects];
}

- (void)applyRectToLayer:(CALayer *)layer withBoxIndex:(int32_t)index {
  if (index < 0 || static_cast<size_t>(index) >= box_array_.size()) {
    return;
  }
  [layer setFrame:OffsetBoxRect(box_array_[index], left_offset_, top_offset_)];
}

- (void)positionImageLayer:(CALayer *)layer reused:(BOOL)reused {
  CALayer *parent = layer.superlayer;
  if (reused) {
    NSArray<CALayer *> *layers = parent.sublayers;
    NSUInteger index = _refLayer == nil ? 0 : [layers indexOfObjectIdenticalTo:_refLayer] + 1;
    if (index < layers.count && layers[index] == layer) {
      _refLayer = layer;
      return;
    }
  }
  if (_refLayer == nil) {
    [parent insertSublayer:layer atIndex:0];
  } else {
    [parent insertSublayer:layer above:_refLayer];
  }
  _refLayer = layer;
}

- (void)insertLayer:(CALayer *)layer {
  UIView *host = [self drawingHost];
  _hasDrawnContent = YES;
  if (_refLayer == nil) {
    [host.layer insertSublayer:layer atIndex:0];
  } else {
    [host.layer insertSublayer:layer above:_refLayer];
  }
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
  CALayer *hostLayer = [self contentView].layer;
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
  if (scopes_.empty() || scopes_.back().sign != _view.renderer.sign) {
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

@end

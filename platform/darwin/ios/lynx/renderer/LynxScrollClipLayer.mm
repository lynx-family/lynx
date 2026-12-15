// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxRenderer+Internal.h>

#include "gfx/geometry/matrix44.h"

// A separate mask keeps CSS clipping and scroll clipping independent.
@interface LynxScrollClipLayer : CAShapeLayer
@property(nonatomic, assign) CGPoint viewportPosition;
@end

@implementation LynxScrollClipLayer
@end

namespace lynx::tasm {

void UpdateScrollClipOrigin(CALayer *mask, CGPoint origin) {
  // Only the viewport follows the scroll offset. A native mask, if any,
  // keeps its original geometry and owns the projected mask underneath it.
  if (![mask isKindOfClass:LynxScrollClipLayer.class]) mask = mask.mask;
  if ([mask isKindOfClass:LynxScrollClipLayer.class]) {
    CGPoint position = ((LynxScrollClipLayer *)mask).viewportPosition;
    mask.position = CGPointMake(position.x + origin.x, position.y + origin.y);
  }
}

void UpdateScrollClip(CALayer *layer, CGRect clip, const ScrollProjection::Outline *outline) {
  CALayer *owner =
      layer.mask && ![layer.mask isKindOfClass:[LynxScrollClipLayer class]] ? layer.mask : layer;
  if (owner.mask && ![owner.mask isKindOfClass:[LynxScrollClipLayer class]]) return;
  LynxScrollClipLayer *mask = (LynxScrollClipLayer *)owner.mask;
  if (CGRectIsNull(clip)) {
    if (mask) owner.mask = nil;
    return;
  }
  if (!mask) {
    mask = [LynxScrollClipLayer layer];
    mask.actions = @{
      @"bounds" : NSNull.null,
      @"position" : NSNull.null,
      @"path" : NSNull.null,
      @"backgroundColor" : NSNull.null
    };
    owner.mask = mask;
  }
  const CATransform3D m = layer.transform;
  CGMutablePathRef path = nullptr;
  if (outline || !CATransform3DIsIdentity(m)) {
    // The child's first display list precedes its parent's DrawView. Resolve
    // the layer plane directly even while it has no superlayer.
    const CGFloat ax = layer.anchorPoint.x * layer.bounds.size.width;
    const CGFloat ay = layer.anchorPoint.y * layer.bounds.size.height;
    gfx::Matrix44 plane(m.m11, m.m21, 0, m.m41, m.m12, m.m22, 0, m.m42, 0, 0, 1, 0, m.m14, m.m24, 0,
                        m.m44);
    gfx::Matrix44 inverse;
    if (!plane.invert(&inverse)) {
      clip = CGRectZero;
    } else {
      CGPoint corners[] = {{CGRectGetMinX(clip), CGRectGetMinY(clip)},
                           {CGRectGetMaxX(clip), CGRectGetMinY(clip)},
                           {CGRectGetMaxX(clip), CGRectGetMaxY(clip)},
                           {CGRectGetMinX(clip), CGRectGetMaxY(clip)}};
      clip = CGRectNull;
      auto toLocal = [&](CGPoint point) {
        float local[] = {static_cast<float>(point.x - ax), static_cast<float>(point.y - ay)};
        inverse.mapPoint(local, local);
        return CGPointMake(local[0] + ax, local[1] + ay);
      };
      for (CGPoint &point : corners) {
        point = toLocal(point);
        clip = CGRectUnion(clip, (CGRect){point, CGSizeZero});
      }
      // The bounding rectangle of a rotated or rounded viewport alone leaks pixels.
      if (outline || m.m12 || m.m21 || m.m14 || m.m24) {
        CGAffineTransform offset = CGAffineTransformMakeTranslation(-clip.origin.x, -clip.origin.y);
        path = CGPathCreateMutable();
        if (outline) {
          for (const auto &pt : *outline) {
            CGPoint local = toLocal(CGPointMake(pt[0], pt[1]));
            if (CGPathIsEmpty(path)) {
              CGPathMoveToPoint(path, &offset, local.x, local.y);
            } else {
              CGPathAddLineToPoint(path, &offset, local.x, local.y);
            }
          }
        } else {
          CGPathAddLines(path, &offset, corners, 4);
        }
        CGPathCloseSubpath(path);
      }
    }
  }
  clip = CGRectOffset(clip, layer.bounds.origin.x, layer.bounds.origin.y);
  if (owner != layer) {
    clip = CGRectOffset(clip, owner.bounds.origin.x - owner.frame.origin.x,
                        owner.bounds.origin.y - owner.frame.origin.y);
  }
  mask.frame = clip;
  mask.viewportPosition =
      CGPointMake(mask.position.x - layer.bounds.origin.x, mask.position.y - layer.bounds.origin.y);
  mask.backgroundColor = path ? nullptr : UIColor.blackColor.CGColor;
  mask.path = path;
  if (path) CGPathRelease(path);
}

}  // namespace lynx::tasm

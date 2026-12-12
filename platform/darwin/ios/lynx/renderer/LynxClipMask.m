// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxClipMask.h"

#import <UIKit/UIKit.h>

static void RestoreClipMask(CALayer *layer, CALayer *installed) {
  if (installed == nil || layer.mask != installed) return;
  CALayer *drawing = installed.sublayers.firstObject;
  CALayer *original = drawing.mask;
  drawing.mask = nil;
  layer.mask = original;
}

static void UpdateClipMask(LynxClipMaskTable *records, CALayer *layer, CAShapeLayer *owner) {
  RestoreClipMask(layer, [records objectForKey:layer]);
  // Decorations mirror the host geometry. The CSS path starts at the viewport
  // origin on both the host and its siblings, including while scrolling.
  CGAffineTransform offset =
      CGAffineTransformMakeTranslation(layer.bounds.origin.x, layer.bounds.origin.y);
  CGPathRef path = CGPathCreateCopyByTransformingPath(owner.path, &offset);
  CGRect bounds = CGPathGetPathBoundingBox(path);
  CAShapeLayer *shape = [CAShapeLayer layer];
  shape.path = path;
  CGPathRelease(path);
  shape.fillRule = owner.fillRule;
  if (!CGRectIsEmpty(bounds))
    bounds = CGRectInset(bounds, -1, -1);
  else
    bounds = CGRectZero;
  shape.bounds = bounds;
  shape.frame = bounds;

  CALayer *installed = shape;
  if (layer.mask) {
    // iOS 18 composites a masked drawing sublayer inside a mask container.
    // Keep every layer in target coordinates so the original mask stays in place.
    CALayer *original = layer.mask;
    layer.mask = nil;
    installed = [CALayer layer];
    installed.bounds = bounds;
    installed.frame = bounds;
    [installed addSublayer:shape];
    shape.mask = original;
  }
  layer.mask = installed;
  [records setObject:installed forKey:layer];
}

void LynxSyncClipMasks(LynxClipMaskTable *__strong *table, CALayer *host,
                       NSArray<CALayer *> *decorations, CAShapeLayer *owner) {
  if (!*table) *table = [NSMapTable weakToStrongObjectsMapTable];
  UpdateClipMask(*table, host, owner);
  for (CALayer *layer in decorations) UpdateClipMask(*table, layer, owner);
}

void LynxClearClipMasks(LynxClipMaskTable *__strong *table) {
  for (CALayer *layer in *table) RestoreClipMask(layer, [*table objectForKey:layer]);
  *table = nil;
}

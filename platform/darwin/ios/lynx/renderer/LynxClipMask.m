// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxClipMask.h"

#import <UIKit/UIKit.h>

static CALayer *ApplyViewportClip(CALayer *base, CAShapeLayer *clip, CGPoint origin) {
  // Decorations and viewport clips start at the viewport origin on both the
  // host and its siblings, including while scrolling.
  CGAffineTransform offset = CGAffineTransformMakeTranslation(origin.x, origin.y);
  CGPathRef path = CGPathCreateCopyByTransformingPath(clip.path, &offset);
  CGRect bounds = CGPathGetPathBoundingBox(path);
  CAShapeLayer *shape = [CAShapeLayer layer];
  shape.path = path;
  CGPathRelease(path);
  shape.fillRule = clip.fillRule;
  bounds = CGRectIsEmpty(bounds) ? CGRectZero : CGRectInset(bounds, -1, -1);
  shape.bounds = bounds;
  shape.frame = bounds;
  if (base == nil) return shape;
  // iOS 18 composites a masked drawing sublayer inside a mask container.
  // Keep every layer in target coordinates so the original mask stays in place.
  CALayer *container = [CALayer layer];
  container.bounds = bounds;
  container.frame = bounds;
  [container addSublayer:shape];
  shape.mask = base;
  return container;
}

static void InstallClipMask(LynxClipMaskTable *records, CALayer *layer, CAShapeLayer *owner,
                            CAShapeLayer *overflow) {
  CALayer *original = layer.mask;
  layer.mask = nil;
  CALayer *installed = original;
  if (overflow != nil) {
    installed =
        installed == nil ? overflow : ApplyViewportClip(installed, overflow, layer.bounds.origin);
  }
  if (owner != nil) {
    installed = ApplyViewportClip(installed, owner, layer.bounds.origin);
  }
  layer.mask = installed;
  [records setObject:(original ? @[ installed, original ] : installed) forKey:layer];
}

void LynxSyncClipMasks(LynxClipMaskTable *__strong *table, CALayer *host,
                       NSArray<CALayer *> *decorations, CAShapeLayer *owner,
                       CAShapeLayer *overflow) {
  LynxClearClipMasks(table);
  if (owner == nil && overflow == nil) return;
  *table = [NSMapTable weakToStrongObjectsMapTable];
  InstallClipMask(*table, host, owner, overflow);
  if (owner != nil) {
    for (NSUInteger i = 0, count = decorations.count; i < count; ++i) {
      InstallClipMask(*table, decorations[i], owner, nil);
    }
  }
}

void LynxClearClipMasks(LynxClipMaskTable *__strong *table) {
  for (CALayer *layer in *table) {
    id entry = [*table objectForKey:layer];
    BOOL hasOriginal = [entry isKindOfClass:[NSArray class]];
    CALayer *installed = hasOriginal ? entry[0] : entry;
    if (layer.mask != installed) continue;
    CALayer *original = hasOriginal ? entry[1] : nil;
    for (CALayer *node = installed; node != nil && node != original;) {
      CALayer *next = node.mask ?: node.sublayers.firstObject;
      if (node.mask != nil) node.mask = nil;
      node = next;
    }
    layer.mask = original;
  }
  *table = nil;
}

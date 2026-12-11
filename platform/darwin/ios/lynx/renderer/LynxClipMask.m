// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxClipMask.h"

#import <UIKit/UIKit.h>

@interface LynxClipMaskRecord : NSObject
@property(nonatomic, strong) CALayer *installed;
@property(nonatomic, strong) CALayer *original;
@end

@implementation LynxClipMaskRecord
@end

static void RestoreClipMask(CALayer *layer, LynxClipMaskRecord *record) {
  if (record == nil || layer.mask != record.installed) return;
  for (CALayer *node = record.installed; node != nil && node != record.original;) {
    CALayer *next = node.mask ?: node.sublayers.firstObject;
    if (node.mask != nil) {
      node.mask = nil;
    }
    node = next;
  }
  layer.mask = record.original;
}

static CAShapeLayer *MakeViewportClipShape(CAShapeLayer *clip, CGPoint origin) {
  // Decorations and viewport clips start at the viewport origin on both the
  // host and its siblings, including while scrolling.
  CGAffineTransform offset = CGAffineTransformMakeTranslation(origin.x, origin.y);
  CGPathRef path = CGPathCreateCopyByTransformingPath(clip.path, &offset);
  CGRect bounds = CGPathGetPathBoundingBox(path);
  CAShapeLayer *shape = [CAShapeLayer layer];
  shape.path = path;
  CGPathRelease(path);
  shape.fillRule = clip.fillRule;
  if (!CGRectIsEmpty(bounds))
    bounds = CGRectInset(bounds, -1, -1);
  else
    bounds = CGRectZero;
  shape.bounds = bounds;
  shape.frame = bounds;
  return shape;
}

static CALayer *WrapClipMask(CALayer *base, CAShapeLayer *shape) {
  if (base == nil) return shape;
  // iOS 18 composites a masked drawing sublayer inside a mask container.
  // Keep every layer in target coordinates so the original mask stays in place.
  CALayer *container = [CALayer layer];
  container.bounds = shape.bounds;
  container.frame = shape.frame;
  [container addSublayer:shape];
  shape.mask = base;
  return container;
}

static void InstallClipMask(LynxClipMaskTable *records, CALayer *layer, CAShapeLayer *owner,
                            CAShapeLayer *overflow) {
  RestoreClipMask(layer, [records objectForKey:layer]);
  [records removeObjectForKey:layer];
  if (owner == nil && overflow == nil) return;

  CALayer *original = layer.mask;
  layer.mask = nil;
  CALayer *installed = original;
  if (overflow != nil) {
    if (installed == nil) {
      installed = overflow;
    } else {
      installed = WrapClipMask(installed, MakeViewportClipShape(overflow, layer.bounds.origin));
    }
  }
  if (owner != nil) {
    installed = WrapClipMask(installed, MakeViewportClipShape(owner, layer.bounds.origin));
  }
  layer.mask = installed;
  LynxClipMaskRecord *record = [LynxClipMaskRecord new];
  record.installed = installed;
  record.original = original;
  [records setObject:record forKey:layer];
}

void LynxSyncClipMasks(LynxClipMaskTable *__strong *table, CALayer *host,
                       NSArray<CALayer *> *decorations, CAShapeLayer *owner,
                       CAShapeLayer *overflow) {
  if (!*table) *table = [NSMapTable weakToStrongObjectsMapTable];
  if (owner == nil) {
    for (CALayer *layer in [[*table keyEnumerator] allObjects]) {
      if (layer != host) {
        RestoreClipMask(layer, [*table objectForKey:layer]);
        [*table removeObjectForKey:layer];
      }
    }
  }
  InstallClipMask(*table, host, owner, overflow);
  if (owner != nil) {
    for (CALayer *layer in decorations) InstallClipMask(*table, layer, owner, nil);
  }
}

void LynxClearClipMasks(LynxClipMaskTable *__strong *table) {
  for (CALayer *layer in [[*table keyEnumerator] allObjects]) {
    RestoreClipMask(layer, [*table objectForKey:layer]);
  }
  *table = nil;
}

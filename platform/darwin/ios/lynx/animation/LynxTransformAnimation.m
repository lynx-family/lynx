// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxConverter+Transform.h>
#import "LynxAnimationUtils+Private.h"

@interface LynxConverter (TransformAnimation)
+ (CATransform3D)transformOperation:(LynxTransformRaw*)op frame:(CGRect)frame;
+ (NSMutableArray*)toTransformOrigin:(LynxTransformOriginRaw*)origin frame:(CGRect)frame;
@end

typedef NSArray<LynxTransformRaw*>* TransformList;

static CAValueFunctionName FunctionForOperation(LynxTransformRaw* op) {
  switch (op.type) {
    case LynxTransformTypeRotate:
    case LynxTransformTypeRotateZ:
      return kCAValueFunctionRotateZ;
    case LynxTransformTypeScale:
    case LynxTransformTypeScaleX:
    case LynxTransformTypeScaleY:
      return kCAValueFunctionScale;
    case LynxTransformTypeTranslate:
    case LynxTransformTypeTranslate3d:
    case LynxTransformTypeTranslateX:
    case LynxTransformTypeTranslateY:
      return [op.platformLengthP2 valueWithParentValue:0] == 0 ? kCAValueFunctionTranslate : nil;
    default:
      return nil;
  }
}

// Shorter lists are padded with the identity of the corresponding operation.
static id TrackValue(CAValueFunctionName function, LynxTransformRaw* op, CGRect frame) {
  if (function == kCAValueFunctionRotateZ) return @(op.p0 * M_PI / 180);
  CATransform3D m = op ? [LynxConverter transformOperation:op frame:frame] : CATransform3DIdentity;
  return function == kCAValueFunctionScale ? @[ @(m.m11), @(m.m22), @1 ]
                                           : @[ @(m.m41), @(m.m42), @0 ];
}

static NSValue* MatrixSuffix(TransformList frame, NSUInteger prefix, CGRect box) {
  CATransform3D matrix = CATransform3DIdentity;
  for (NSUInteger i = prefix; i < frame.count; ++i) {
    matrix = CATransform3DConcat([LynxConverter transformOperation:frame[i] frame:box], matrix);
  }
  return [NSValue valueWithCATransform3D:matrix];
}

static void AddTrack(NSMutableArray* tracks, CAValueFunctionName function, NSArray* values) {
  CAKeyframeAnimation* track = [CAKeyframeAnimation animationWithKeyPath:@"transform"];
  if (function) track.valueFunction = [CAValueFunction functionWithName:function];
  track.values = values;
  [tracks addObject:track];
}

static void AddOrigin(NSMutableArray* tracks, CGFloat x, CGFloat y) {
  NSArray* value = @[ @(x), @(y), @0 ];
  AddTrack(tracks, kCAValueFunctionTranslate, @[ value, value ]);
}

CAAnimationGroup* LynxTransformAnimation(NSArray<TransformList>* frames, NSArray<NSNumber*>* times,
                                         LynxUI* ui, double duration, CGRect startFrame,
                                         CALayer* presentation) {
  if (ui.perspective) return nil;
  // The longest list determines the operation at each position, even across "none".
  TransformList pattern = nil;
  BOOL split = NO;
  for (NSUInteger i = 0; i < frames.count; ++i) {
    TransformList frame = frames[i];
    for (NSUInteger j = 0; j < frame.count; ++j) {
      CAValueFunctionName function = FunctionForOperation(frame[j]);
      if (!function) return nil;
      if (j < pattern.count && function != FunctionForOperation(pattern[j])) split = YES;
    }
    if (frame.count > pattern.count) pattern = frame;
  }
  if (!pattern && !presentation) return nil;
  CGRect box = ui.updatedFrame;
  CGVector offset = CGVectorMake(0, 0);
  if (!presentation && !ui.enableNewTransformOrigin &&
      ![LynxConverter isDefaultTransformOrigin:ui.transformOriginRaw]) {
    NSArray* origin = [LynxConverter toTransformOrigin:ui.transformOriginRaw frame:box];
    offset = CGVectorMake([origin[0] floatValue] - box.size.width / 2,
                          [origin[1] floatValue] - box.size.height / 2);
  }

  // Aligned lists share one track per operation. Otherwise compare adjacent frames.
  NSMutableArray<CAKeyframeAnimation*>* tracks = [NSMutableArray array];
  BOOL changed = times != nil;  // Explicit keyframes fire events even with identical values.
  NSUInteger last = frames.count - 1;
  NSUInteger step = split ? 1 : last;
  for (NSUInteger begin = 0; begin < last; begin += step) {
    NSUInteger end = begin + step;
    TransformList left = frames[begin], right = frames[end];
    if (split) pattern = left.count > right.count ? left : right;
    NSUInteger first = tracks.count;
    if (offset.dx || offset.dy) AddOrigin(tracks, offset.dx, offset.dy);
    if (presentation) {
      // An interrupted transition only has a displayed matrix, including its origin.
      if (!CATransform3DIsAffine(presentation.transform)) return nil;
      AddTrack(tracks, nil, @[
        [NSValue valueWithCATransform3D:presentation.transform],
        [NSValue valueWithCATransform3D:[LynxConverter toCATransform3D:right ui:ui]]
      ]);
    } else if (!pattern.count) {
      AddOrigin(tracks, 0, 0);
    }
    for (NSUInteger j = 0; !presentation && j < pattern.count; ++j) {
      CAValueFunctionName function = FunctionForOperation(pattern[j]);
      if (split && j < left.count && j < right.count &&
          FunctionForOperation(left[j]) != FunctionForOperation(right[j])) {
        // CSS interpolates the remaining list as a matrix after the first mismatch.
        AddTrack(tracks, nil,
                 @[ MatrixSuffix(left, j, begin ? box : startFrame), MatrixSuffix(right, j, box) ]);
        break;
      }
      NSMutableArray* values = [NSMutableArray arrayWithCapacity:step + 1];
      for (NSUInteger i = begin; i <= end; ++i) {
        TransformList frame = frames[i];
        [values
            addObject:TrackValue(function, j < frame.count ? frame[j] : nil, i ? box : startFrame)];
      }
      AddTrack(tracks, function, values);
      if (!split) tracks.lastObject.keyTimes = times;
    }
    if (offset.dx || offset.dy) AddOrigin(tracks, -offset.dx, -offset.dy);

    double start = times[begin].doubleValue * duration;
    double span = times ? times[end].doubleValue * duration - start : duration;
    for (NSUInteger i = first; i < tracks.count; ++i) {
      CAKeyframeAnimation* track = tracks[i];
      if (!changed) changed = ![track.values.firstObject isEqual:track.values.lastObject];
      track.additive = i != first;
      track.beginTime = start;
      track.duration = span;
      if (end == last) track.fillMode = kCAFillModeForwards;
    }
  }
  if (!changed) return nil;
  CAAnimationGroup* group = [CAAnimationGroup animation];
  group.animations = tracks;
  group.duration = duration;
  return group;
}

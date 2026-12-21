// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/ios/platform_animation_darwin.h"

#import <Lynx/LynxAnimationInfo.h>
#import <Lynx/LynxConverter+Transform.h>
#import <Lynx/LynxKeyframeAnimator.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxPlatformAnimation.h>
#import <Lynx/LynxTransformRaw.h>
#import <Lynx/LynxTransitionAnimationManager+Private.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUI+Private.h>
#import <objc/runtime.h>

#include <array>
#include <cmath>

#include "gfx/animation/animation_timing.h"
#import "platform/darwin/ios/lynx/animation/LynxUIKitAnimation+Private.h"

namespace lynx::tasm {
namespace {
CAMediaTimingFillMode ToCAMediaTimingFillMode(gfx::AnimationFillModeType fill_mode) {
  switch (fill_mode) {
    case gfx::AnimationFillModeType::kForwards:
      return kCAFillModeForwards;
    case gfx::AnimationFillModeType::kBackwards:
      return kCAFillModeBackwards;
    case gfx::AnimationFillModeType::kBoth:
      return kCAFillModeBoth;
    case gfx::AnimationFillModeType::kNone:
      return kCAFillModeRemoved;
  }
  return kCAFillModeRemoved;
}

bool StartsReversed(gfx::AnimationDirectionType direction) {
  return direction == gfx::AnimationDirectionType::kReverse ||
         direction == gfx::AnimationDirectionType::kAlternateReverse;
}

CAMediaTimingFunction* MakeTimingFunction(double x1, double y1, double x2, double y2,
                                          bool reverse) {
  // Reversing the segment requires the curve 1 - f(1 - t).
  return reverse ? [CAMediaTimingFunction functionWithControlPoints:1 - x2:1 - y2:1 - x1:1 - y1]
                 : [CAMediaTimingFunction functionWithControlPoints:x1:y1:x2:y2];
}

LynxAnimationInfo* MakeAnimationInfo(const gfx::PlatformAnimationCommand& command) {
  NSString* name = [NSString stringWithUTF8String:command.name.c_str()];
  if (name == nil) {
    return nil;
  }
  const auto& data = command.animation_data;
  // The evaluator normalizes supported iOS timing to linear or cubic-bezier.
  const auto& timing = data.timing_func;
  if (timing.timing_func != gfx::TimingFunctionType::kLinear &&
      timing.timing_func != gfx::TimingFunctionType::kCubicBezier) {
    return nil;
  }
  LynxAnimationInfo* info = [[LynxAnimationInfo alloc] initWithName:name];
  // initWithName: already supplies the linear timing function.
  if (timing.timing_func == gfx::TimingFunctionType::kCubicBezier) {
    const bool reverse =
        command.kind == gfx::AnimationKind::kKeyframe && StartsReversed(data.direction);
    info.timingFunction = MakeTimingFunction(timing.x1, timing.y1, timing.x2, timing.y2, reverse);
  }
  info.duration = static_cast<NSTimeInterval>(data.duration) / 1000.0;
  info.delay = static_cast<NSTimeInterval>(data.delay) / 1000.0;
  // Match the legacy iOS infinite sentinel; zero still means an instant effect.
  info.iterationCount = data.iteration_count < 0 ? 1e9 : data.iteration_count;
  info.direction = static_cast<LynxAnimationDirectionType>(data.direction);
  info.fillMode = ToCAMediaTimingFillMode(data.fill_mode);
  info.playState = static_cast<LynxAnimationPlayStateType>(data.play_state);
  return info;
}

LynxPlatformLength* ToLynxLength(const gfx::LengthValue& value) {
  // gfx stores CSS percentages as percentage points. LynxPlatformLength uses
  // fractions for percentage transforms.
  const bool percent = value.unit == gfx::LengthUnit::kPercent;
  return [[LynxPlatformLength alloc]
      initWithValue:@(percent ? value.value / 100.0f : value.value)
               type:percent ? LynxPlatformLengthUnitPercentage : LynxPlatformLengthUnitNumber];
}

NSArray<LynxTransformRaw*>* ToLynxTransformRaw(const gfx::TransformOperations& operations) {
  NSMutableArray<LynxTransformRaw*>* result =
      [[NSMutableArray alloc] initWithCapacity:operations.GetOperations().size()];
  LynxTransformRaw* rotations[3] = {};
  for (const auto& operation : operations.GetOperations()) {
    if (operation.type == gfx::TransformOperation::kIdentity) {
      continue;
    }
    LynxTransformRaw* raw;
    if (operation.type == gfx::TransformOperation::kTranslate) {
      raw = [[LynxTransformRaw alloc] initWithTranslationX:ToLynxLength(operation.translate.x)
                                                         y:ToLynxLength(operation.translate.y)
                                                         z:ToLynxLength(operation.translate.z)];
    } else {
      raw = [[LynxTransformRaw alloc] init];
      switch (operation.type) {
        case gfx::TransformOperation::kRotateX:
        case gfx::TransformOperation::kRotateY:
        case gfx::TransformOperation::kRotateZ: {
          // The layer converter reads one angle per axis. Combine repeated
          // rotations here so legacy transform conversion stays unchanged.
          const int axis = operation.type == gfx::TransformOperation::kRotateX   ? 0
                           : operation.type == gfx::TransformOperation::kRotateY ? 1
                                                                                 : 2;
          if (rotations[axis]) {
            rotations[axis].p0 += operation.rotate.degree;
            continue;
          }
          rotations[axis] = raw;
          raw.type = operation.type == gfx::TransformOperation::kRotateX ? LynxTransformTypeRotateX
                     : operation.type == gfx::TransformOperation::kRotateY
                         ? LynxTransformTypeRotateY
                         : LynxTransformTypeRotateZ;
          raw.p0 = operation.rotate.degree;
          break;
        }
        case gfx::TransformOperation::kScale:
          raw.type = LynxTransformTypeScale;
          raw.p0 = operation.scale.x;
          raw.p1 = operation.scale.y;
          break;
        case gfx::TransformOperation::kSkew:
          raw.type = LynxTransformTypeSkew;
          raw.p0 = operation.skew.x;
          raw.p1 = operation.skew.y;
          break;
        case gfx::TransformOperation::kMatrix:
        case gfx::TransformOperation::kMatrix3d: {
          raw.type = operation.type == gfx::TransformOperation::kMatrix ? LynxTransformTypeMatrix
                                                                        : LynxTransformTypeMatrix3d;
          const auto& m = operation.matrix.matrix_data;
          raw.transformMatrix =
              (CATransform3D){m[0], m[1], m[2],  m[3],  m[4],  m[5],  m[6],  m[7],
                              m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]};
          break;
        }
        default:
          continue;
      }
    }
    [result addObject:raw];
  }
  return result;
}

id GetTypedKeyframeValue(const gfx::Keyframe* frame, bool transform) {
  const auto type = transform ? gfx::KeyframeValueType::kTransform : gfx::KeyframeValueType::kFloat;
  if (!frame || frame->IsEmpty() || frame->ValueType() != type) {
    return nil;
  }
  if (transform) {
    const auto* transform_frame = static_cast<const gfx::TransformKeyframe*>(frame);
    return transform_frame->HasResolvedValue()
               ? ToLynxTransformRaw(transform_frame->ResolvedValue())
               : nil;
  }
  return @(static_cast<const gfx::FloatKeyframe*>(frame)->Value());
}

CAMediaTimingFunction* SegmentTimingFunction(const gfx::Keyframe& frame, bool reverse) {
  const auto* timing = frame.timing_function();
  if (!timing || timing->GetType() != gfx::TimingFunction::Type::CUBIC_BEZIER) {
    return nil;
  }
  const auto& curve = static_cast<const gfx::CubicBezierTimingFunction*>(timing)->bezier();
  if (curve.GetX1() == curve.GetY1() && curve.GetX2() == curve.GetY2()) {
    return nil;
  }
  return MakeTimingFunction(curve.GetX1(), curve.GetY1(), curve.GetX2(), curve.GetY2(), reverse);
}

LynxKeyframeParsedData* MakeTypedKeyframes(const gfx::PlatformAnimationProperty& property,
                                           const gfx::PlatformAnimationCommand& command,
                                           LynxUI* ui) {
  const bool transform = property.property == gfx::AnimationPropertyType::kTransform;
  if ((!transform && property.property != gfx::AnimationPropertyType::kOpacity) ||
      property.keyframes.size() < 2 || (transform && ui == nil)) {
    return nil;
  }
  const bool reverse = StartsReversed(command.animation_data.direction);
  const bool useSegmentTiming = command.properties.size() > 1 || property.keyframes.size() > 2;
  NSMutableArray* values = [[NSMutableArray alloc] initWithCapacity:property.keyframes.size()];
  NSMutableArray<NSNumber*>* times =
      [[NSMutableArray alloc] initWithCapacity:property.keyframes.size()];
  LynxKeyframeParsedData* parsed = transform ? nil : [[LynxKeyframeParsedData alloc] init];
  NSMutableArray<CAMediaTimingFunction*>* functions = nil;
  CAMediaTimingFunction* linear = nil;
  const auto& keyframes = property.keyframes;
  for (size_t i = 0; i < keyframes.size(); ++i) {
    const auto& keyframe = keyframes[reverse ? keyframes.size() - 1 - i : i];
    id value = GetTypedKeyframeValue(keyframe.get(), transform);
    if (!value) {
      return nil;
    }
    if (!transform) {
      if (keyframe->Offset() == 0.0) {
        parsed.beginStyles[@"opacity"] = value;
      } else if (keyframe->Offset() == 1.0) {
        parsed.endStyles[@"opacity"] = value;
      }
    }
    // CSS stores the curve on the lower-offset endpoint in either direction.
    if (useSegmentTiming && i > 0) {
      const auto& start = reverse ? keyframe : keyframes[i - 1];
      CAMediaTimingFunction* curve = SegmentTimingFunction(*start, reverse);
      if (curve && !functions) {
        // Linear tracks need no array. Backfill any leading linear intervals.
        functions = [[NSMutableArray alloc] initWithCapacity:keyframes.size() - 1];
        if (keyframes.size() > 2) {
          linear = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionLinear];
        }
        while (functions.count < i - 1) {
          [functions addObject:linear];
        }
      }
      if (functions) {
        [functions addObject:curve ?: linear];
      }
    }
    [values addObject:value];
    [times addObject:@(reverse ? 1.0 - keyframe->Offset() : keyframe->Offset())];
  }
  if (transform) {
    parsed = [LynxKeyframeAnimator buildParsedTransformKeyframes:values
                                                           times:times
                                                              ui:ui
                                                        useUIKit:command.use_uikit];
    if (reverse) {
      // Playback values are reversed, but fill styles use the original CSS endpoints.
      NSMutableDictionary* beginStyles = parsed.beginStyles;
      parsed.beginStyles = parsed.endStyles;
      parsed.endStyles = beginStyles;
    }
  } else {
    parsed.keyframeValues[@"opacity"] = values;
    parsed.keyframeTimes[@"opacity"] = times;
  }

  if (functions) {
    parsed.timingFunctionsByKeyPath =
        [[NSMutableDictionary alloc] initWithCapacity:parsed.keyframeTimes.count];
    for (NSString* key in parsed.keyframeTimes) {
      parsed.timingFunctionsByKeyPath[key] = functions;
    }
  }
  return parsed;
}

void MergeParsedKeyframes(LynxKeyframeParsedData* target, LynxKeyframeParsedData* source) {
  [target.keyframeValues addEntriesFromDictionary:source.keyframeValues];
  [target.keyframeTimes addEntriesFromDictionary:source.keyframeTimes];
  [target.beginStyles addEntriesFromDictionary:source.beginStyles];
  [target.endStyles addEntriesFromDictionary:source.endStyles];
  if (!target.timingFunctionsByKeyPath) {
    target.timingFunctionsByKeyPath = source.timingFunctionsByKeyPath;
  } else if (source.timingFunctionsByKeyPath) {
    [target.timingFunctionsByKeyPath addEntriesFromDictionary:source.timingFunctionsByKeyPath];
  }
  target.isPercentTransform |= source.isPercentTransform;
}

struct RetainedPlatformAnimationCommand {
  fml::RefPtr<gfx::PlatformAnimationCommandBatch> batch;
  const gfx::PlatformAnimationCommand* command;

  const gfx::PlatformAnimationCommand* operator->() const { return command; }
};

bool ClaimKeyframeCancelEvent(const gfx::PlatformAnimationCommand& command) {
  if (!command.playback ||
      !command.playback->ClaimEvent(command.executor,
                                    gfx::AnimationPlaybackState::EventState::kCanceled)) {
    return false;
  }
  if (command.use_uikit) {
    command.playback->SetPaused(true);
  }
  return true;
}

LynxPlatformAnimationPlayback* MakePlatformPlayback(
    const RetainedPlatformAnimationCommand command) {
  if (!command->playback) {
    return nil;
  }
  LynxPlatformAnimationPlayback* platformPlayback = [LynxPlatformAnimationPlayback new];
  platformPlayback.useUIKit = command->use_uikit;
  platformPlayback.currentTime = ^NSTimeInterval {
    return command->playback->CurrentTime().ToSecondsF();
  };
  platformPlayback.isCurrentExecutor = ^BOOL {
    return command->playback->IsCurrentExecutor(command->executor);
  };
  platformPlayback.claimEvent = ^BOOL(NSString* event) {
    using EventState = gfx::AnimationPlaybackState::EventState;
    const auto& playback = command->playback;
    const auto executor = command->executor;
    if ([event isEqualToString:@"animationstart"]) {
      const auto& animation_data = command->animation_data;
      gfx::AnimationTimingInput timing;
      timing.animation_data = &animation_data;
      timing.duration = fml::TimeDelta::FromMilliseconds(animation_data.duration);
      // A finished animation can become active after a timing update, but
      // rebuilding its completed fill is not a new logical start.
      const bool active =
          gfx::CalculatePhase(timing, playback->CurrentTime()) == gfx::TimingPhase::ACTIVE;
      return playback->ClaimEvent(executor, EventState::kStarted, active);
    } else if ([event isEqualToString:@"animationend"]) {
      return playback->ClaimEvent(executor, EventState::kFinished);
    } else if ([event isEqualToString:@"animationcancel"]) {
      return ClaimKeyframeCancelEvent(*command.command);
    } else {
      // Iteration and unknown events do not change the logical animation state.
      return NO;
    }
  };
  return platformPlayback;
}

bool AnimatesProperty(CAAnimation* animation, NSString* property) {
  if ([animation isKindOfClass:[CAPropertyAnimation class]]) {
    NSString* key = ((CAPropertyAnimation*)animation).keyPath;
    return [key isEqualToString:property] ||
           ([property isEqualToString:@"transform"] && [key hasPrefix:@"transform."]);
  }
  if ([animation isKindOfClass:[CAAnimationGroup class]]) {
    for (CAAnimation* child in ((CAAnimationGroup*)animation).animations) {
      if (AnimatesProperty(child, property)) {
        return true;
      }
    }
  }
  return false;
}

bool HasUIKitKeyframes(LynxUI* ui, const gfx::PlatformAnimationProperty& property,
                       const gfx::PlatformAnimationCommand& command) {
  const auto& frames = property.keyframes;
  const auto& timeline = command.properties.front().keyframes;
  if (frames.size() < 2 || frames.size() != timeline.size()) {
    return false;
  }
  const bool opacity = property.property == gfx::AnimationPropertyType::kOpacity;
  const auto type = opacity ? gfx::KeyframeValueType::kFloat : gfx::KeyframeValueType::kTransform;
  bool has_rotation = false;
  bool has_non_uniform_scale = false;
  for (size_t index = 0; index < frames.size(); ++index) {
    const auto& keyframe = frames[index];
    if (!keyframe || keyframe->IsEmpty() || keyframe->ValueType() != type ||
        keyframe->Time() != timeline[index]->Time() ||
        (index > 0 && keyframe->Time() <= frames[index - 1]->Time()) ||
        (keyframe->timing_function() &&
         keyframe->timing_source() == gfx::Keyframe::TimingSource::kKeyframe)) {
      return false;
    }
    if (opacity) {
      const float value = static_cast<const gfx::FloatKeyframe&>(*keyframe).Value();
      if (!(value >= 0 && value <= 1)) {
        return false;
      }
      continue;
    }
    const auto& transform = static_cast<const gfx::TransformKeyframe&>(*keyframe);
    if (!transform.HasResolvedValue()) {
      return false;
    }
    bool rotated = false;
    bool scaled = false;
    for (const auto& operation : transform.ResolvedValue().GetOperations()) {
      if (operation.type == gfx::TransformOperation::kIdentity) {
        continue;
      }
      if (command.begin_from_current_state &&
          operation.type != gfx::TransformOperation::kTranslate) {
        return false;
      }
      if (operation.type == gfx::TransformOperation::kScale) {
        const auto& scale = operation.scale;
        if (scaled || !std::isfinite(scale.x) || !std::isfinite(scale.y) || scale.x < 0 ||
            scale.y < 0) {
          return false;
        }
        scaled = true;
        has_non_uniform_scale |= scale.x != scale.y;
        continue;
      }
      if (operation.type == gfx::TransformOperation::kRotateZ) {
        if (rotated || !std::isfinite(operation.rotate.degree)) {
          return false;
        }
        rotated = true;
        has_rotation = true;
        continue;
      }
      if (rotated || scaled || operation.type != gfx::TransformOperation::kTranslate ||
          operation.translate.x.unit != gfx::LengthUnit::kNumber ||
          operation.translate.y.unit != gfx::LengthUnit::kNumber ||
          !std::isfinite(operation.translate.x.value) ||
          !std::isfinite(operation.translate.y.value) || operation.translate.z.value != 0) {
        return false;
      }
    }
  }
  if (frames.front()->Offset() != 0 || frames.back()->Offset() != 1) {
    return false;
  }
  // UIKit can introduce shear between non-uniformly scaled rotations.
  // A legacy off-center pivot also requires a curved translation path.
  return !has_rotation || (!has_non_uniform_scale &&
                           (ui.enableNewTransformOrigin ||
                            [LynxConverter isDefaultTransformOrigin:ui.transformOriginRaw]));
}

bool SupportsUIKitTiming(const gfx::TimingFunctionData& timing) {
  const auto is_unit_coordinate = [](float value) { return value >= 0 && value <= 1; };
  return timing.timing_func == gfx::TimingFunctionType::kLinear ||
         (timing.timing_func == gfx::TimingFunctionType::kCubicBezier &&
          is_unit_coordinate(timing.x1) && is_unit_coordinate(timing.y1) &&
          is_unit_coordinate(timing.x2) && is_unit_coordinate(timing.y2));
}

bool CanApplyUIKitAnimation(LynxUI* ui, const gfx::PlatformAnimationCommand& command) {
  const auto& timing = command.animation_data;
  const bool update_existing = command.type == gfx::PlatformAnimationCommandType::kUpdate &&
                               !command.begin_from_current_state;
  if (!ui || !command.playback || !SupportsUIKitTiming(timing.timing_func) ||
      timing.duration <= 0 || timing.delay != 0 || timing.iteration_count != 1 ||
      timing.direction != gfx::AnimationDirectionType::kNormal ||
      (timing.fill_mode != gfx::AnimationFillModeType::kNone &&
       timing.fill_mode != gfx::AnimationFillModeType::kForwards) ||
      (update_existing && ![ui.animationManager canUpdateUIKitAnimation:command.animation_id])) {
    return false;
  }
  if (command.properties.empty()) {
    return update_existing && command.reuse_keyframes;
  }
  bool has_transform = false;
  for (const auto& property : command.properties) {
    const bool transform = property.property == gfx::AnimationPropertyType::kTransform;
    if ((!transform && property.property != gfx::AnimationPropertyType::kOpacity) ||
        (command.begin_from_current_state && !transform) ||
        !HasUIKitKeyframes(ui, property, command)) {
      return false;
    }
    has_transform |= transform;
    if (update_existing) {
      continue;
    }
    NSString* key = transform ? @"transform" : @"opacity";
    LynxKeyframeAnimator* previous = [ui.animationManager activeAnimationForKey:key];
    if (previous) {
      if (![previous hasUIKitAnimation] || command.properties.size() != 1 ||
          [previous hasKeyframesForKey:transform ? @"opacity" : @"transform"]) {
        return false;
      }
      continue;
    }
    CALayer* layer = ui.view.layer;
    for (NSString* name in layer.animationKeys) {
      if (AnimatesProperty([layer animationForKey:name], key)) {
        return false;
      }
    }
  }
  return ![LynxKeyframeAnimator UIKitRejectionReasonForUI:ui transform:has_transform];
}

void RejectUIKitAnimation(LynxUI* ui, const gfx::PlatformAnimationCommand& command) {
  LLogWarn(@"UIKit animation '%s' rejected: invalid animation or unavailable property",
           command.name.c_str());
  [ui.animationManager cancelUIKitAnimation:command.animation_id];
  if (ClaimKeyframeCancelEvent(command) && ui) {
    // The logical effect can already have started before a native animator is installed.
    gfx::AnimationTimingInput timing;
    timing.animation_data = &command.animation_data;
    timing.duration = fml::TimeDelta::FromMilliseconds(command.animation_data.duration);
    const auto elapsed = gfx::CalculateEventTime(timing, command.playback->CurrentTime());
    LynxSendKeyframeCancelEvent(ui, [NSString stringWithUTF8String:command.name.c_str()] ?: @"",
                                elapsed.ToSecondsF());
  }
}

gfx::TransformOperations MatrixTransform(const CATransform3D& value) {
  gfx::TransformOperations transform;
  transform.AppendMatrix(
      gfx::TransformOperation::kMatrix3d,
      std::array<double, 16>{value.m11, value.m12, value.m13, value.m14, value.m21, value.m22,
                             value.m23, value.m24, value.m31, value.m32, value.m33, value.m34,
                             value.m41, value.m42, value.m43, value.m44});
  return transform;
}

char kTypedTransitionStartKey;
using TypedTransitionStart = const gfx::TransformOperations& (^)();

gfx::PlatformTransitionSnapshot::Rotation CaptureRotation(const float (&angles)[3], uint8_t axes) {
  return {{angles[0], angles[1], angles[2]}, axes};
}

void ApplyTransitionCommand(LynxUI* ui, const gfx::PlatformAnimationCommand& command,
                            const fml::RefPtr<gfx::PlatformAnimationCommandBatch>& commands) {
  const bool cancel = command.type == gfx::PlatformAnimationCommandType::kCancel;
  if (cancel || command.type == gfx::PlatformAnimationCommandType::kDetach) {
    const auto& snapshot = command.transition_snapshot;
    LynxTransitionTimingSnapshot timing{};
    timing.captureTimeline = snapshot && snapshot->capture_timeline();
    timing.keepPlatformEffect = snapshot && snapshot->keep_platform_effect();
    const auto sampled_at = timing.captureTimeline ? fml::TimePoint::Now() : fml::TimePoint::Min();
    auto* manager = [ui transitionManagerCreatingIfNeeded:NO];
    id value = [manager stopPlatformTransition:command.animation_id
                                    generation:command.generation
                                        cancel:cancel
                                      snapshot:snapshot ? &timing : nullptr];
    if (snapshot) {
      const gfx::PlatformTransitionSnapshot::Timeline timeline{
          sampled_at - fml::TimeDelta::FromSecondsF(timing.currentTime),
          static_cast<bool>(timing.started)};
      if ([value isKindOfClass:[NSNumber class]]) {
        snapshot->PublishOpacity([value floatValue], timeline);
      } else if ([value isKindOfClass:[NSValue class]]) {
        snapshot->PublishTransform(MatrixTransform([value CATransform3DValue]),
                                   CaptureRotation(timing.rotation, timing.rotationAxes), timeline);
      } else if (auto typedStart = (TypedTransitionStart)objc_getAssociatedObject(
                     value, &kTypedTransitionStartKey)) {
        snapshot->PublishTransform(typedStart(), {}, timeline);
      } else {
        snapshot->Publish();
      }
    }
    return;
  }
  if (!ui || command.properties.size() != 1) {
    return;
  }
  const auto& property = command.properties.front();
  const auto& frames = property.keyframes;
  const bool transform = property.property == gfx::AnimationPropertyType::kTransform;
  if (frames.size() != 2 ||
      (!transform && property.property != gfx::AnimationPropertyType::kOpacity)) {
    return;
  }
  id from = GetTypedKeyframeValue(frames[0].get(), transform);
  id to = GetTypedKeyframeValue(frames[1].get(), transform);
  LynxAnimationInfo* info = MakeAnimationInfo(command);
  if (!from || !to || !info) {
    return;
  }
  if (transform) {
    // A snapshot can use either endpoint when no presentation layer exists.
    const RetainedPlatformAnimationCommand retained{commands, &command};
    for (size_t i = 0; i < frames.size(); ++i) {
      TypedTransitionStart capture = ^const gfx::TransformOperations& {
        return static_cast<const gfx::TransformKeyframe*>(
                   retained->properties.front().keyframes[i].get())
            ->ResolvedValue();
      };
      objc_setAssociatedObject(i == 0 ? from : to, &kTypedTransitionStartKey, capture,
                               OBJC_ASSOCIATION_COPY_NONATOMIC);
    }
  }
  info.prop = transform ? TRANSITION_TRANSFORM : OPACITY;
  auto* manager = [ui transitionManagerCreatingIfNeeded:YES];
  const auto playback = command.playback;
  const auto executor = command.executor;
  [manager applyPlatformTransition:info
                              from:from
                                to:to
                       animationID:command.animation_id
                        generation:command.generation
                         didFinish:^{
                           if (playback) {
                             playback->ClaimEvent(
                                 executor, gfx::AnimationPlaybackState::EventState::kFinished);
                           }
                         }];
}

}  // namespace

void ApplyPlatformAnimationCommands(
    LynxUI* ui, const fml::RefPtr<gfx::PlatformAnimationCommandBatch>& commands) {
  if (commands == nullptr || commands->empty()) {
    return;
  }

  for (const auto& command : *commands) {
    if (command.kind == gfx::AnimationKind::kTransition) {
      ApplyTransitionCommand(ui, command, commands);
      continue;
    }
    if (command.kind != gfx::AnimationKind::kKeyframe) {
      continue;
    }
    const bool cancel = command.type == gfx::PlatformAnimationCommandType::kCancel;
    const bool detach = command.type == gfx::PlatformAnimationCommandType::kDetach;
    if (cancel || detach) {
      [ui.animationManager applyAnimationInfo:nil
                            keyframesProvider:nil
                               reuseKeyframes:NO
                                  animationID:command.animation_id
                                   generation:command.generation
                                       cancel:cancel
                                       detach:detach
                                     playback:nil];
      continue;
    }

    if (command.playback && !command.playback->IsCurrentExecutor(command.executor)) {
      continue;
    }
    if (command.use_uikit) {
      if ((command.playback &&
           command.playback->event_state() == gfx::AnimationPlaybackState::EventState::kCanceled) ||
          [ui.animationManager isStaleUIKitAnimation:command.animation_id
                                          generation:command.generation]) {
        continue;
      }
      if (!CanApplyUIKitAnimation(ui, command)) {
        RejectUIKitAnimation(ui, command);
        continue;
      }
    }
    if (!ui) {
      continue;
    }
    LynxAnimationInfo* info = MakeAnimationInfo(command);
    if (info == nil || (command.properties.empty() && !command.reuse_keyframes)) {
      if (command.use_uikit) {
        RejectUIKitAnimation(ui, command);
      }
      continue;
    }
    // Keep the immutable command alive with its batch; providers can run again
    // after this call when a percentage transform needs the new view size.
    const RetainedPlatformAnimationCommand retained_command{commands, &command};

    LynxTypedKeyframesProvider provider = nil;
    if (!command.properties.empty()) {
      provider = ^LynxKeyframeParsedData*(LynxUI* target) {
        LynxKeyframeParsedData* parsed_data = nil;
        for (const auto& property : retained_command->properties) {
          LynxKeyframeParsedData* property_data =
              MakeTypedKeyframes(property, *retained_command.command, target);
          if (property_data == nil) {
            return nil;
          }
          if (parsed_data == nil) {
            parsed_data = property_data;
          } else {
            MergeParsedKeyframes(parsed_data, property_data);
          }
        }
        return parsed_data;
      };
    }
    [ui prepareKeyframeManager];
    LynxPlatformAnimationPlayback* playback = MakePlatformPlayback(retained_command);
    if (command.use_uikit && command.begin_from_current_state) {
      CATransform3D current = [LynxKeyframeAnimator currentUIKitTransformForUI:ui];
      if (!std::isfinite(current.m41) || !std::isfinite(current.m42) ||
          !CATransform3DEqualToTransform(
              current, CATransform3DMakeTranslation(current.m41, current.m42, 0))) {
        RejectUIKitAnimation(ui, command);
        continue;
      }
      playback.initialTranslation = [NSValue valueWithCATransform3D:current];
      command.playback->SetCurrentTime(fml::TimeDelta::Zero());
    }
    [ui.animationManager applyAnimationInfo:info
                          keyframesProvider:provider
                             reuseKeyframes:command.reuse_keyframes
                                animationID:command.animation_id
                                 generation:command.generation
                                     cancel:NO
                                     detach:NO
                                   playback:playback];
  }
}

}  // namespace lynx::tasm

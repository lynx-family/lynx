// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/animation/animation_backend_evaluator.h"

#include <algorithm>
#include <cmath>

#include "gfx/animation/timing_function.h"

namespace lynx {
namespace animation {
namespace {

bool PropertyAffectsLayout(gfx::AnimationPropertyType property) {
  using Property = gfx::AnimationPropertyType;
  switch (property) {
    case Property::kWidth:
    case Property::kHeight:
    case Property::kLeft:
    case Property::kTop:
    case Property::kRight:
    case Property::kBottom:
    case Property::kMaxWidth:
    case Property::kMinWidth:
    case Property::kMaxHeight:
    case Property::kMinHeight:
    case Property::kPaddingLeft:
    case Property::kPaddingRight:
    case Property::kPaddingTop:
    case Property::kPaddingBottom:
    case Property::kMarginLeft:
    case Property::kMarginRight:
    case Property::kMarginTop:
    case Property::kMarginBottom:
    case Property::kBorderLeftWidth:
    case Property::kBorderRightWidth:
    case Property::kBorderTopWidth:
    case Property::kBorderBottomWidth:
    case Property::kFlexBasis:
    case Property::kFlexGrow:
      return true;
    default:
      return false;
  }
}

// Capability checks and platform execution use the same normalized timing.
// In particular, a diagonal cubic-bezier only requires linear support.
gfx::TimingFunctionData NormalizeTimingFunction(
    const gfx::TimingFunction* timing) {
  gfx::TimingFunctionData result;
  if (timing == nullptr) {
    return result;
  }
  switch (timing->GetType()) {
    case gfx::TimingFunction::Type::LINEAR:
      break;
    case gfx::TimingFunction::Type::CUBIC_BEZIER: {
      const auto& bezier =
          static_cast<const gfx::CubicBezierTimingFunction*>(timing)->bezier();
      if (bezier.GetX1() == bezier.GetY1() &&
          bezier.GetX2() == bezier.GetY2()) {
        break;
      }
      result.timing_func = gfx::TimingFunctionType::kCubicBezier;
      result.x1 = bezier.GetX1();
      result.y1 = bezier.GetY1();
      result.x2 = bezier.GetX2();
      result.y2 = bezier.GetY2();
      break;
    }
    case gfx::TimingFunction::Type::STEPS: {
      const auto* steps = static_cast<const gfx::StepsTimingFunction*>(timing);
      result.timing_func = gfx::TimingFunctionType::kSteps;
      result.x1 = steps->steps();
      result.steps_type = steps->step_position();
      break;
    }
  }
  return result;
}

bool IsTimingFunctionSupported(
    const gfx::TimingFunctionData& timing,
    gfx::TimingFunctionCapabilityMask supported_types) {
  switch (timing.timing_func) {
    case gfx::TimingFunctionType::kLinear:
      return (supported_types & gfx::kTimingFunctionLinear) != 0;
    case gfx::TimingFunctionType::kCubicBezier:
      return (supported_types & gfx::kTimingFunctionCubicBezier) != 0;
    case gfx::TimingFunctionType::kSteps:
      return (supported_types & gfx::kTimingFunctionSteps) != 0;
    default:
      return false;
  }
}

AnimationBackendResult Unsupported(AnimationFallbackReason reason) {
  return {false, reason};
}

// `required` describes the axes needed by the current keyframe's transform
// operation; `supported` comes from the backend capability table. Even when all
// components are neutral, the backend must support the operation on some axis.
bool SupportsTransformAxes(gfx::TransformAxisCapabilityMask supported,
                           gfx::TransformAxisCapabilityMask required) {
  return supported != 0 && (required & ~supported) == 0;
}

// A translate component of {0, kNumber} is the default for an unused axis and
// needs no axis/unit support. A percentage, including 0%, still requires
// percent support because the typed value sent to the backend retains that
// unit.
bool IsTranslateComponentSupported(
    const gfx::LengthValue& value,
    gfx::TransformUnitCapabilityMask supported_units) {
  if (value.value == 0.0f && value.unit == gfx::LengthUnit::kNumber) {
    return true;
  }
  // Match this keyframe component's unit against the backend's units for its
  // axis.
  const auto required_unit = value.unit == gfx::LengthUnit::kPercent
                                 ? gfx::kTransformUnitPercent
                                 : gfx::kTransformUnitNumber;
  return (supported_units & required_unit) != 0;
}

// Collect the axes needed by this keyframe's scale or skew operation. Neutral
// components (1 for scale, 0 for skew) have no effect and are skipped. For
// example, scale(1, 2) requires Y-axis scale support only.
gfx::TransformAxisCapabilityMask RequiredXYAxes(float x, float x_neutral,
                                                float y, float y_neutral) {
  gfx::TransformAxisCapabilityMask axes = 0;
  if (x != x_neutral) {
    axes |= gfx::kTransformAxisX;
  }
  if (y != y_neutral) {
    axes |= gfx::kTransformAxisY;
  }
  return axes;
}

bool IsTransformOperationSupported(
    const gfx::TransformOperation& operation,
    const gfx::AnimationPropertyCapability& capability) {
  if (operation.type == gfx::TransformOperation::kIdentity) {
    return true;
  }
  switch (operation.type) {
    case gfx::TransformOperation::kTranslate: {
      const auto& transform = capability.transform;
      return (transform.translate_x_units | transform.translate_y_units |
              transform.translate_z_units) != 0 &&
             IsTranslateComponentSupported(operation.translate.x,
                                           transform.translate_x_units) &&
             IsTranslateComponentSupported(operation.translate.y,
                                           transform.translate_y_units) &&
             IsTranslateComponentSupported(operation.translate.z,
                                           transform.translate_z_units);
    }
    case gfx::TransformOperation::kRotateX:
      return SupportsTransformAxes(capability.transform.rotate_axes,
                                   gfx::kTransformAxisX);
    case gfx::TransformOperation::kRotateY:
      return SupportsTransformAxes(capability.transform.rotate_axes,
                                   gfx::kTransformAxisY);
    case gfx::TransformOperation::kRotateZ:
      return SupportsTransformAxes(capability.transform.rotate_axes,
                                   gfx::kTransformAxisZ);
    case gfx::TransformOperation::kScale:
      return SupportsTransformAxes(
          capability.transform.scale_axes,
          RequiredXYAxes(operation.scale.x, 1.0f, operation.scale.y, 1.0f));
    case gfx::TransformOperation::kSkew:
      return SupportsTransformAxes(
          capability.transform.skew_axes,
          RequiredXYAxes(operation.skew.x, 0.0f, operation.skew.y, 0.0f));
    case gfx::TransformOperation::kMatrix:
      return (capability.transform.matrix_dimensions &
              gfx::kTransformMatrix2D) != 0;
    case gfx::TransformOperation::kMatrix3d:
      return (capability.transform.matrix_dimensions &
              gfx::kTransformMatrix3D) != 0;
    default:
      return false;
  }
}

struct KeyframeRotation {
  int axes{0};
  double degrees{0.0};
};

bool IsTransformValueSupported(
    const gfx::Keyframe* keyframe,
    const gfx::AnimationPropertyCapability& capability, bool is_ios,
    TransitionRotation* rotation, KeyframeRotation& keyframe_rotation) {
  using TransformOperation = gfx::TransformOperation;
  const auto* transform_keyframe =
      static_cast<const gfx::TransformKeyframe*>(keyframe);
  if (!transform_keyframe->HasResolvedValue()) {
    return false;
  }
  int endpoint_scale_count = 0;
  for (const auto& operation :
       transform_keyframe->ResolvedValue().GetOperations()) {
    if (!IsTransformOperationSupported(operation, capability)) {
      return false;
    }
    const auto axis = operation.type & TransitionRotation::kAllAxes;
    if ((is_ios && (keyframe_rotation.axes & axis)) ||
        (rotation && keyframe_rotation.axes && axis)) {
      return false;
    }
    if (axis) {
      keyframe_rotation.axes |= axis;
      keyframe_rotation.degrees = operation.rotate.degree;
    }
    if (!rotation) {
      continue;
    }
    if (operation.type == TransformOperation::kScale &&
        ++endpoint_scale_count > 1) {
      return false;
    }
    if (axis) {
      rotation->axes |= axis;
      rotation->compatible_axes &= axis;
    } else if (operation.type == TransformOperation::kTranslate) {
      const auto& translate = operation.translate;
      constexpr int all_axes = TransitionRotation::kAllAxes;
      rotation->compatible_axes &=
          (translate.x.value ? TransformOperation::kRotateX : all_axes) &
          (translate.y.value ? TransformOperation::kRotateY : all_axes) &
          (translate.z.value ? TransformOperation::kRotateZ : all_axes);
    } else if (!operation.IsIdentity()) {
      rotation->compatible_axes = 0;
    }
  }
  return !rotation || rotation->CanSplit();
}

}  // namespace

AnimationBackendResult EvaluateAnimationBackend(
    const AnimationBackendRequest& request,
    const gfx::AnimationBackendCapabilities& capabilities) {
  if (PropertyAffectsLayout(request.property)) {
    return Unsupported(AnimationFallbackReason::kRequiresCoreLayout);
  }
  if (capabilities.backend == gfx::AnimationBackendType::kNone) {
    return Unsupported(AnimationFallbackReason::kBackendUnavailable);
  }
  if (!capabilities.SupportsEvents(request.kind, request.required_events)) {
    return Unsupported(AnimationFallbackReason::kUnsupportedEvent);
  }
  if (request.has_dynamic_dependencies) {
    // TODO: Allow dynamic dependencies only when the backend can track their
    // changes while preserving animation progress and lifecycle semantics.
    // Pure percentage transforms retain their units and are checked separately.
    return Unsupported(AnimationFallbackReason::kDynamicDependency);
  }
  const auto value_type = request.keyframes.front()->ValueType();
  const auto* property_capability =
      capabilities.FindProperty(request.kind, request.property, value_type);
  if (property_capability == nullptr) {
    return Unsupported(AnimationFallbackReason::kUnsupportedProperty);
  }

  AnimationBackendResult result{true, AnimationFallbackReason::kNone};
  const bool single_interval = request.keyframes.size() == 2;
  const bool is_ios = capabilities.backend == gfx::AnimationBackendType::kIOS;
  const bool ios_keyframe =
      is_ios && request.kind == gfx::AnimationKind::kKeyframe;
  const bool uses_segment_timing =
      request.kind == gfx::AnimationKind::kKeyframe &&
      property_capability->supports_per_keyframe_timing;
  auto* rotation = is_ios && request.kind == gfx::AnimationKind::kTransition
                       ? &result.transition_rotation
                       : nullptr;
  KeyframeRotation previous_rotation;
  bool has_subdivided_rotation = false;
  bool has_nonlinear_timing = false;
  for (size_t index = 0; index < request.keyframes.size(); ++index) {
    const auto* keyframe = request.keyframes[index];
    if (value_type == gfx::KeyframeValueType::kTransform) {
      KeyframeRotation keyframe_rotation;
      if (!IsTransformValueSupported(keyframe, *property_capability, is_ios,
                                     rotation, keyframe_rotation)) {
        return Unsupported(AnimationFallbackReason::kUnsupportedValue);
      }
      // Independent iOS axis tracks lose the declared rotation order.
      if (ios_keyframe) {
        const int interval_axes =
            previous_rotation.axes | keyframe_rotation.axes;
        if ((interval_axes & (interval_axes - 1)) != 0) {
          return Unsupported(AnimationFallbackReason::kUnsupportedValue);
        }
        if (uses_segment_timing && !single_interval && index > 0 &&
            interval_axes != 0) {
          // Match the rotation subdivision in LynxKeyframeAnimator.
          constexpr double kPi = 3.14159265358979323846;
          const double from = previous_rotation.degrees * kPi / 180.0;
          const double to = keyframe_rotation.degrees * kPi / 180.0;
          has_subdivided_rotation |= std::abs(to - from) > 3.0;
        }
        previous_rotation = keyframe_rotation;
      }
    }
    // The builder resolves CSS timing for each outgoing interval. The last
    // frame has no outgoing interval, but its value still needs checking.
    if (index + 1 == request.keyframes.size()) {
      continue;
    }
    const auto timing = NormalizeTimingFunction(keyframe->timing_function());
    if (!IsTimingFunctionSupported(timing,
                                   property_capability->timing_functions)) {
      return Unsupported(AnimationFallbackReason::kUnsupportedTimingFunction);
    }
    const bool nonlinear =
        timing.timing_func != gfx::TimingFunctionType::kLinear;
    if (uses_segment_timing) {
      has_nonlinear_timing |= nonlinear;
    } else if (single_interval) {
      result.platform_timing = timing;
    } else if (nonlinear) {
      return Unsupported(AnimationFallbackReason::kUnsupportedTimingFunction);
    }
  }
  // A single interval can ease its entire track, including inserted samples.
  // Multiple intervals need each native segment to match a CSS interval.
  if (!single_interval && has_subdivided_rotation && has_nonlinear_timing) {
    return Unsupported(AnimationFallbackReason::kUnsupportedTimingFunction);
  }
  if (rotation && rotation->axes) {
    const auto& from =
        static_cast<const gfx::TransformKeyframe*>(request.keyframes.front())
            ->ResolvedValue();
    const auto& to =
        static_cast<const gfx::TransformKeyframe*>(request.keyframes.back())
            ->ResolvedValue();
    if (from.MatchingPrefixLength(to) != std::max(from.size(), to.size())) {
      return Unsupported(AnimationFallbackReason::kUnsupportedValue);
    }
  }
  return result;
}

}  // namespace animation
}  // namespace lynx

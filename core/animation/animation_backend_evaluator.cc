// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/animation/animation_backend_evaluator.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "gfx/animation/timing_function.h"
#include "gfx/geometry/decomposed_transform.h"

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

}  // namespace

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

namespace {

bool IsTimingFunctionSupported(
    const gfx::TimingFunctionData& timing,
    gfx::TimingFunctionCapabilityMask supported_types) {
  switch (timing.timing_func) {
    case gfx::TimingFunctionType::kLinear:
      return (supported_types & gfx::kTimingFunctionLinear) != 0;
    case gfx::TimingFunctionType::kCubicBezier:
      // Assume valid CSS curves. Only X coordinates are bounded to [0, 1].
      return (supported_types & gfx::kTimingFunctionCubicBezier) != 0;
    case gfx::TimingFunctionType::kSteps:
      return (supported_types & gfx::kTimingFunctionSteps) != 0 &&
             timing.steps_type != gfx::StepsType::kInvalid &&
             timing.x1 >=
                 (timing.steps_type == gfx::StepsType::kJumpNone ? 2 : 1);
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
  return std::isfinite(value.value) && (supported_units & required_unit) != 0;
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

// For scale(s) translate(t), Core interpolates s and t before multiplying.
// Interpolating the endpoint products is equivalent only if one is constant.
struct ScaledTranslation {
  float scale{1.0f};
  double pixels{0.0};
  double percent{0.0};

  void Add(const gfx::LengthValue& delta) {
    if (delta.unit == gfx::LengthUnit::kPercent) {
      percent += delta.value;
    } else {
      pixels += delta.value;
    }
  }

  bool CanInterpolateWith(const ScaledTranslation& other) const {
    return scale == other.scale ||
           (pixels == other.pixels && percent == other.percent);
  }
};

struct TransformEndpoint {
  ScaledTranslation x;
  ScaledTranslation y;
  TransitionRotation rotation;
  std::array<float, 3> degrees{};
  std::array<int, 3> rotation_prefix{};
  const gfx::TransformOperations* operations{nullptr};
  bool has_skew{false};

  gfx::TransformOperation::Skew SkewAt(size_t index) const {
    const auto& ops = operations->GetOperations();
    if (index < ops.size() &&
        ops[index].type == gfx::TransformOperation::kSkew) {
      return ops[index].skew;
    }
    return {};
  }

  bool CanInterpolateWith(const TransformEndpoint& other,
                          gfx::AnimationBackendType backend) const {
    if (!x.CanInterpolateWith(other.x) || !y.CanInterpolateWith(other.y)) {
      return false;
    }
    // Independent tracks cannot reverse the order of axes shared by both ends.
    const int common = rotation.axes & other.rotation.axes;
    for (size_t i = 0; common && i < rotation_prefix.size(); ++i) {
      const int a = rotation_prefix[i], b = other.rotation_prefix[i];
      if (a && b && (a & common) != (b & common)) {
        return false;
      }
    }
    if (backend == gfx::AnimationBackendType::kAndroid) {
      return true;
    }
    const size_t count = std::max(operations->size(), other.operations->size());
    // Changing the rotation axis uses independent tracks. Keep the Core
    // matrix fallback when a rotation changes places with another operation.
    if (rotation.axes || other.rotation.axes) {
      const auto& a = operations->GetOperations();
      const auto& b = other.operations->GetOperations();
      for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i].type != b[i].type &&
            (!(a[i].type & TransitionRotation::kAllAxes) ||
             !(b[i].type & TransitionRotation::kAllAxes))) {
          return false;
        }
      }
    }
    if (has_skew || other.has_skew) {
      // A fixed skew can couple scale and translation across axes.
      if (x.scale != other.x.scale || y.scale != other.y.scale) {
        return false;
      }
      // Core interpolates angles, while the endpoint matrices contain tangents.
      for (size_t i = 0; i < count; ++i) {
        const auto a = SkewAt(i);
        const auto b = other.SkewAt(i);
        if (a.x != b.x || a.y != b.y) {
          return false;
        }
      }
    }
    return true;
  }
};

bool CanAnimateViewMatrix(const gfx::TransformOperation& operation) {
  // Match MatrixMathUtils.decomposeMatrix's singularity threshold. Android
  // animates Euler angles, even when Core would take a different rotation path.
  constexpr double kEpsilon = 1e-5;
  const auto& data = operation.matrix.matrix_data;
  if (!std::all_of(data.begin(), data.end(),
                   [](float v) { return std::isfinite(v); })) {
    return false;
  }
  const auto matrix = operation.GetMatrix(0, 0);
  // A reflected matrix decomposes into a different rotation and scale on View.
  const double determinant = matrix.determinant();
  if (matrix.HasPerspective() || !std::isfinite(determinant) ||
      determinant < kEpsilon) {
    return false;
  }
  // View exposes XYZ translation and rotation, but only XY scale and no shear.
  gfx::DecomposedTransform parts;
  return gfx::DecomposeTransform(&parts, matrix) &&
         std::abs(parts.scale[2] - 1) < kEpsilon &&
         std::abs(parts.skew[0]) < kEpsilon &&
         std::abs(parts.skew[1]) < kEpsilon &&
         std::abs(parts.skew[2]) < kEpsilon;
}

bool IsTransformValueSupported(
    const gfx::Keyframe* keyframe,
    const gfx::AnimationPropertyCapability& capability,
    gfx::AnimationBackendType backend, TransformEndpoint* endpoint) {
  using TransformOperation = gfx::TransformOperation;
  const auto* transform_keyframe =
      static_cast<const gfx::TransformKeyframe*>(keyframe);
  if (!transform_keyframe->HasResolvedValue()) {
    return false;
  }
  const auto& operations = transform_keyframe->ResolvedValue();
  const bool ios = backend == gfx::AnimationBackendType::kIOS;
  endpoint->operations = &operations;
  auto& sx = endpoint->x.scale;
  auto& sy = endpoint->y.scale;
  bool has_scale = false;
  int previous_axis = 0;
  for (const auto& operation : operations.GetOperations()) {
    if (!IsTransformOperationSupported(operation, capability)) {
      return false;
    }
    if (operation.type == TransformOperation::kMatrix ||
        operation.type == TransformOperation::kMatrix3d) {
      // A matrix can hide a scale or translation from the checks below.
      endpoint->rotation.compatible_axes = 0;
      return operations.size() == 1 && (ios || CanAnimateViewMatrix(operation));
    }
    // One track per axis can only combine adjacent rotations on that axis.
    const auto axis = operation.type & TransitionRotation::kAllAxes;
    if ((endpoint->rotation.axes & axis) && previous_axis != axis) {
      return false;
    }
    previous_axis = axis;
    if (operation.type == TransformOperation::kScale) {
      if (ios && has_scale) {
        return false;
      }
      has_scale = true;
      sx *= operation.scale.x;
      sy *= operation.scale.y;
      if (!std::isfinite(sx) || !std::isfinite(sy) ||
          (!ios && (sx < 0) != (sy < 0))) {
        return false;
      }
      if (ios && (sx <= 0 || sy <= 0)) {
        endpoint->rotation.compatible_axes = 0;
      }
      continue;
    }
    auto& rotation = endpoint->rotation;
    if (axis) {
      // Only a commuting scale may precede a rotation. Both executors
      // accumulate full turns independently on each axis.
      const size_t index = axis == TransformOperation::kRotateX   ? 0
                           : axis == TransformOperation::kRotateY ? 1
                                                                  : 2;
      auto& degrees = endpoint->degrees[index];
      degrees += operation.rotate.degree;
      const bool compatible_scale = index == 2 ? sx == sy : sx == 1 && sy == 1;
      if (!compatible_scale || !std::isfinite(degrees)) {
        return false;
      }
      rotation.axes |= axis;
      endpoint->rotation_prefix[index] = rotation.axes;
    } else if (operation.type == TransformOperation::kTranslate) {
      const auto& translate = operation.translate;
      // A View translation track cannot follow a rotated arc.
      if (!ios && rotation.axes) {
        return false;
      }
      if (has_scale) {
        endpoint->x.Add(translate.x);
        endpoint->y.Add(translate.y);
      }
      constexpr int all_axes = TransitionRotation::kAllAxes;
      rotation.compatible_axes &=
          (translate.x.value ? TransformOperation::kRotateX : all_axes) &
          (translate.y.value ? TransformOperation::kRotateY : all_axes) &
          (translate.z.value ? TransformOperation::kRotateZ : all_axes);
    } else if (operation.type == TransformOperation::kSkew) {
      endpoint->has_skew = true;
      if (!operation.IsIdentity()) {
        rotation.compatible_axes = 0;
      }
    }
  }
  return true;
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
  const bool uses_segment_timing =
      request.kind == gfx::AnimationKind::kKeyframe &&
      property_capability->supports_per_keyframe_timing &&
      (!single_interval || request.has_multiple_properties);
  const bool ios_transition =
      is_ios && request.kind == gfx::AnimationKind::kTransition;
  TransformEndpoint previous;
  bool has_subdivided_rotation = false;
  bool has_nonlinear_timing = false;
  for (size_t index = 0; index < request.keyframes.size(); ++index) {
    const auto* keyframe = request.keyframes[index];
    if (value_type == gfx::KeyframeValueType::kTransform) {
      TransformEndpoint current;
      if (!IsTransformValueSupported(keyframe, *property_capability,
                                     capabilities.backend, &current) ||
          (index > 0 &&
           !previous.CanInterpolateWith(current, capabilities.backend))) {
        return Unsupported(AnimationFallbackReason::kUnsupportedValue);
      }
      if (is_ios) {
        // Only adjacent keyframes share a rotation interval. Transitions also
        // retain their constraints for retargeting.
        const auto interval = current.rotation.CombinedWith(
            ios_transition ? result.transition_rotation : previous.rotation);
        if (!interval.CanSplit()) {
          return Unsupported(AnimationFallbackReason::kUnsupportedValue);
        }
        if (ios_transition) {
          result.transition_rotation = interval;
        } else if (!single_interval && index > 0) {
          // LynxKeyframeAnimator inserts samples every three radians.
          constexpr double kMaxStepDegrees =
              3.0 * 180.0 / 3.14159265358979323846;
          for (size_t axis = 0; axis < current.degrees.size(); ++axis) {
            has_subdivided_rotation |=
                std::abs(current.degrees[axis] - previous.degrees[axis]) >
                kMaxStepDegrees;
          }
        }
      }
      previous = current;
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
      // Keep the effect curve for single-track executors such as UIKit.
      result.platform_timing = timing;
    } else if (nonlinear) {
      return Unsupported(AnimationFallbackReason::kUnsupportedTimingFunction);
    }
  }
  // A single interval can ease its entire track, including inserted samples.
  // Multiple intervals need each native segment to match a CSS interval.
  if (has_subdivided_rotation && has_nonlinear_timing) {
    return Unsupported(AnimationFallbackReason::kUnsupportedTimingFunction);
  }
  return result;
}

}  // namespace animation
}  // namespace lynx

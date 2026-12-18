// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_ANIMATION_ANIMATION_BACKEND_EVALUATOR_H_
#define CORE_ANIMATION_ANIMATION_BACKEND_EVALUATOR_H_

#include "gfx/animation/platform_animation.h"

namespace lynx {
namespace animation {

enum class AnimationFallbackReason {
  kNone = 0,
  kRequiresCoreLayout,
  kUnresolvedKeyframe,
  kUnsupportedProperty,
  kUnsupportedValue,
  kUnsupportedTimingFunction,
  kDynamicDependency,
  kBackendUnavailable,
  kUnsupportedEvent,
};

struct TransitionTransform {
  static constexpr int kAllAxes = gfx::TransformOperation::kRotateX |
                                  gfx::TransformOperation::kRotateY |
                                  gfx::TransformOperation::kRotateZ;
  int axes{0};
  int compatible_axes{kAllAxes};
  // View interpolates ordered components. Preserve identity operations when
  // transferring the sampled values back to Core.
  int view_operations{0};

  TransitionTransform CombinedWith(const TransitionTransform& other) const {
    return {axes | other.axes, compatible_axes & other.compatible_axes,
            view_operations | other.view_operations};
  }

  bool RetargetFrom(const TransitionTransform& previous) {
    if (view_operations && previous.view_operations &&
        view_operations != previous.view_operations) {
      return false;
    }
    *this = CombinedWith(previous);
    return CanSplit();
  }

  bool CanSplit() const { return (axes & compatible_axes) == axes; }
};

struct AnimationBackendResult {
  bool can_run{false};
  AnimationFallbackReason fallback_reason{AnimationFallbackReason::kNone};
  // A single interval on a single property can use effect-wide timing.
  gfx::TimingFunctionData platform_timing;
  TransitionTransform transition_transform;

  bool CanRun() const { return can_run; }
};

struct AnimationBackendRequest {
  gfx::AnimationKind kind{gfx::AnimationKind::kKeyframe};
  gfx::AnimationPropertyType property{gfx::AnimationPropertyType::kNone};
  // The builder supplies at least two non-null, same-typed keyframes, sorted
  // with endpoints at 0 and 1. Values and outgoing-interval timing are already
  // resolved; a null timing function means linear.
  base::Vector<const gfx::Keyframe*> keyframes;
  bool has_dynamic_dependencies{false};
  bool has_multiple_properties{false};
  // Only bound events constrain routing; unobserved events need no delivery.
  gfx::AnimationEventCapabilityMask required_events{0};
};

gfx::TimingFunctionData NormalizeTimingFunction(
    const gfx::TimingFunction* timing);

AnimationBackendResult EvaluateAnimationBackend(
    const AnimationBackendRequest& request,
    const gfx::AnimationBackendCapabilities& capabilities);

}  // namespace animation
}  // namespace lynx

#endif  // CORE_ANIMATION_ANIMATION_BACKEND_EVALUATOR_H_

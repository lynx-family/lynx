// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/animation/css_keyframe_manager.h"

#include <algorithm>
#include <optional>
#include <queue>
#include <utility>
#include <vector>

#include "base/include/flex_optional.h"
#include "base/include/log/logging.h"
#include "base/include/no_destructor.h"
#include "core/animation/animation.h"
#include "core/animation/animation_backend_evaluator.h"
#include "core/animation/animation_delegate.h"
#include "core/animation/animation_trace_event_def.h"
#include "core/animation/constants.h"
#include "core/animation/keyframe_model.h"
#include "core/animation/keyframed_animation_curve.h"
#include "core/animation/transform_animation_curve.h"
#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/css_property_bitset.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/layout_property.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/starlight/style/css_type.h"
#include "gfx/animation/animation_timing.h"
#include "gfx/animation/timing_function.h"

namespace lynx {
namespace animation {

namespace {

// Only builds with a platform executor need routing and command generation.
// Unit tests supply capabilities through their painting context.
constexpr bool kHasPlatformAnimationBackend =
    LYNX_HAS_PLATFORM_ANIMATION_BACKEND;

// LOGD may be compiled out depending on LYNX_MIN_LOG_LEVEL.
[[maybe_unused]] const char* AnimationFallbackReasonToString(
    AnimationFallbackReason reason) {
  switch (reason) {
    case AnimationFallbackReason::kNone:
      return "none";
    case AnimationFallbackReason::kRequiresCoreLayout:
      return "requires-layout";
    case AnimationFallbackReason::kUnresolvedKeyframe:
      return "unresolved-keyframe";
    case AnimationFallbackReason::kUnsupportedProperty:
      return "unsupported-property";
    case AnimationFallbackReason::kUnsupportedValue:
      return "unsupported-value";
    case AnimationFallbackReason::kUnsupportedTimingFunction:
      return "unsupported-timing-function";
    case AnimationFallbackReason::kDynamicDependency:
      return "dynamic-dependency";
    case AnimationFallbackReason::kBackendUnavailable:
      return "backend-unavailable";
    case AnimationFallbackReason::kUnsupportedEvent:
      return "unsupported-event";
  }
  return "unknown";
}

template <typename Keyframe>
bool SetCSSKeyframeValue(Keyframe* keyframe, tasm::CSSPropertyID id,
                         const tasm::CSSValue& value, tasm::Element* element) {
  return keyframe->SetValue(id, value, element);
}

template <typename Keyframe>
bool SetNumericCSSKeyframeValue(Keyframe* keyframe, tasm::CSSPropertyID id,
                                const tasm::CSSValue& value,
                                tasm::Element* element) {
  auto resolved_value = HandleCSSVariableValueIfNeed(id, value, element);
  if (!resolved_value.IsNumber()) {
    return false;
  }
  keyframe->SetValue(
      static_cast<decltype(keyframe->Value())>(resolved_value.GetNumber()));
  return true;
}

bool SetCSSKeyframeValue(gfx::FloatKeyframe* keyframe, tasm::CSSPropertyID id,
                         const tasm::CSSValue& value, tasm::Element* element) {
  return SetNumericCSSKeyframeValue(keyframe, id, value, element);
}

bool SetCSSKeyframeValue(gfx::ColorKeyframe* keyframe, tasm::CSSPropertyID id,
                         const tasm::CSSValue& value, tasm::Element* element) {
  return SetNumericCSSKeyframeValue(keyframe, id, value, element);
}

bool SetCSSKeyframeValue(gfx::IntKeyframe* keyframe, tasm::CSSPropertyID id,
                         const tasm::CSSValue& value, tasm::Element* element) {
  auto resolved_value = HandleCSSVariableValueIfNeed(id, value, element);
  if (!resolved_value.IsEnum()) {
    return false;
  }
  keyframe->SetValue(static_cast<int32_t>(resolved_value.AsNumber()));
  return true;
}

bool HasNoSampleableKeyframes(const std::shared_ptr<Animation>& animation,
                              bool has_custom_property_keyframes) {
  if (animation == nullptr || animation->keyframe_effect() == nullptr) {
    return true;
  }
  return animation->keyframe_effect()->keyframe_models().empty() &&
         !has_custom_property_keyframes;
}

void SyncAnimationRawCustomPropertySet(
    Animation* animation,
    const tasm::CSSKeyframesCustomPropertyContent& custom_property_content) {
  if (animation == nullptr) {
    return;
  }
  animation->ClearRawCustomProperties();
  for (const auto& keyframe_custom_property : custom_property_content) {
    const auto& custom_properties = keyframe_custom_property.second;
    if (custom_properties == nullptr) {
      continue;
    }
    for (const auto& custom_property : *custom_properties) {
      animation->SetRawCustomProperty(custom_property.first);
    }
  }
}

}  // namespace

CSSKeyframeManager::CSSKeyframeManager(tasm::Element* element) {
  element_ = element;
}

namespace {

base::flex_optional<tasm::CSSValue> GetUnderlyingValueFromComputedStyle(
    tasm::CSSPropertyID id, const starlight::ComputedCSSStyle& computed_style,
    const tasm::StyleMap* underlying_layout_only_styles) {
  if (underlying_layout_only_styles != nullptr) {
    auto iter = underlying_layout_only_styles->find(id);
    if (iter != underlying_layout_only_styles->end()) {
      return iter->second;
    }
  }

  const auto& resolved_values = computed_style.GetResolvedValues();
  auto resolved_iter = resolved_values.find(id);
  if (resolved_iter != resolved_values.end()) {
    return resolved_iter->second;
  }

  auto canonical_value = computed_style.ExtractCanonicalComputedValue(id);
  if (!canonical_value.has_value()) {
    return {};
  }
  return ConvertCanonicalComputedValueForAnimation(
      id, *canonical_value, computed_style.GetMeasureContext());
}

}  // namespace

KeyframeModel* CSSKeyframeManager::ConstructModel(
    std::unique_ptr<AnimationCurve> curve, AnimationCurve::CurveType type,
    Animation* animation) {
  curve->SetElement(element_);
  curve->type_ = type;
  std::unique_ptr<KeyframeModel> new_keyframe_model =
      KeyframeModel::Create(std::move(curve));
  new_keyframe_model->UpdateAnimationData(&animation->get_animation_data());
  KeyframeModel* keyframe_model = new_keyframe_model.get();
  animation->keyframe_effect()->AddKeyframeModel(std::move(new_keyframe_model));
  return keyframe_model;
}

CSSKeyframeManager::ParsedKeyframe CSSKeyframeManager::CreateParsedKeyframe(
    AnimationCurve::CurveType type, double offset,
    std::unique_ptr<gfx::TimingFunction> timing_function,
    tasm::CSSPropertyID id, const tasm::CSSValue* value) {
  ParsedKeyframe result;
  const auto time = fml::TimeDelta::FromSecondsF(offset);
  auto init_keyframe = [&](auto typed_keyframe) {
    if (value != nullptr &&
        !SetCSSKeyframeValue(typed_keyframe.get(), id, *value, element_)) {
      return;
    }
    result.callbacks = MakeKeyframeCallbacks(typed_keyframe.get());
    typed_keyframe->SetTimingSource(gfx::Keyframe::TimingSource::kAnimation);
    result.keyframe = std::move(typed_keyframe);
  };

  if (IsLayoutCurveType(type)) {
    init_keyframe(LayoutKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::OPACITY ||
             type == AnimationCurve::CurveType::FLEX_GROW ||
             type == AnimationCurve::CurveType::OFFSET_DISTANCE) {
    init_keyframe(gfx::FloatKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::BGCOLOR ||
             type == AnimationCurve::CurveType::TEXTCOLOR ||
             type == AnimationCurve::CurveType::BORDER_LEFT_COLOR ||
             type == AnimationCurve::CurveType::BORDER_RIGHT_COLOR ||
             type == AnimationCurve::CurveType::BORDER_TOP_COLOR ||
             type == AnimationCurve::CurveType::BORDER_BOTTOM_COLOR) {
    init_keyframe(gfx::ColorKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::FILTER) {
    init_keyframe(FilterKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::BOX_SHADOW) {
    init_keyframe(BoxShadowKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::TRANSFORM) {
    init_keyframe(TransformKeyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::BACKGROUND_POSITION ||
             type == AnimationCurve::CurveType::TRANSFORM_ORIGIN) {
    init_keyframe(CSSVec2Keyframe::Create(time, std::move(timing_function)));
  } else if (type == AnimationCurve::CurveType::VISIBILITY) {
    init_keyframe(gfx::IntKeyframe::Create(time, std::move(timing_function)));
  }
  return result;
}

std::unique_ptr<AnimationCurve> CSSKeyframeManager::CreateCurve(
    AnimationCurve::CurveType type) {
  if (IsLayoutCurveType(type)) {
    return KeyframedLayoutAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::OPACITY) {
    return KeyframedOpacityAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::BGCOLOR ||
      type == AnimationCurve::CurveType::TEXTCOLOR ||
      type == AnimationCurve::CurveType::BORDER_LEFT_COLOR ||
      type == AnimationCurve::CurveType::BORDER_RIGHT_COLOR ||
      type == AnimationCurve::CurveType::BORDER_TOP_COLOR ||
      type == AnimationCurve::CurveType::BORDER_BOTTOM_COLOR) {
    return KeyframedColorAnimationCurve::Create(
        element()->computed_css_style()->new_animator_interpolation());
  }
  if (type == AnimationCurve::CurveType::FLEX_GROW ||
      type == AnimationCurve::CurveType::OFFSET_DISTANCE) {
    return KeyframedFloatAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::FILTER) {
    return KeyframedFilterAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::BOX_SHADOW) {
    return KeyframedBoxShadowAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::TRANSFORM) {
    return KeyframedTransformAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::BACKGROUND_POSITION) {
    return KeyframedBackgroundPositionAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::TRANSFORM_ORIGIN) {
    return KeyframedTransformOriginAnimationCurve::Create();
  }
  if (type == AnimationCurve::CurveType::VISIBILITY) {
    return KeyframedVisibilityAnimationCurve::Create();
  }
  return nullptr;
}

void CSSKeyframeManager::AddParsedPropertyToNewAnimator(
    ParsedPropertyKeyframes&& property, Animation* animation) {
  auto curve = CreateCurve(property.curve_type);
  if (!curve) {
    return;
  }
  // Neutral endpoints retain no concrete value. Sampling resolves them using
  // this underlying snapshot and the current element context.
  curve->SetUnderlyingValue(std::move(property.underlying_value));
  for (auto& parsed : property.keyframes) {
    curve->AddKeyframe(std::move(parsed.keyframe), parsed.callbacks);
  }
  ConstructModel(std::move(curve), property.curve_type, animation);
}

AnimationBackendResult CSSKeyframeManager::EvaluatePlatformSupport(
    const starlight::AnimationData& data, ParsedPropertyMap& properties,
    bool can_refresh_underlying_values) {
  // TODO: Profile caching eligibility by kind/property, keyframes/timing,
  // dynamic inputs, events and capabilities. Hits must still resolve endpoints
  // and validate the node.
  auto* painting_context = element_->painting_context();
  if (painting_context == nullptr) {
    return {false, AnimationFallbackReason::kBackendUnavailable};
  }

  const auto& capabilities =
      painting_context->GetPlatformAnimationCapabilities();
  gfx::AnimationEventCapabilityMask required_events = 0;
  const bool keyframe = GetAnimationKind() == gfx::AnimationKind::kKeyframe;
  if (keyframe &&
      (data.duration <= 0 || data.iteration_count == 0 ||
       element_->element_manager()->IsFragmentLayerRenderModeOn())) {
    return {false, AnimationFallbackReason::kBackendUnavailable};
  }
  for (const auto* events :
       {&element_->event_map(), &element_->lepus_event_map(),
        &element_->global_bind_event_map()}) {
    for (const auto& entry : *events) {
      const auto& name = entry.first;
      if (name ==
          (keyframe ? kKeyframeStartEventName : kTransitionStartEventName)) {
        required_events |= gfx::kAnimationEventStart;
      } else if (name ==
                 (keyframe ? kKeyframeEndEventName : kTransitionEndEventName)) {
        required_events |= gfx::kAnimationEventEnd;
      } else if (name == (keyframe ? kKeyframeCancelEventName
                                   : kTransitionCancelEventName)) {
        required_events |= gfx::kAnimationEventCancel;
      } else if (keyframe && name == kKeyframeIterationEventName) {
        required_events |= gfx::kAnimationEventIteration;
      }
    }
  }

  AnimationBackendResult effect_result;
  for (auto& entry : properties) {
    auto& property = entry.second;
    AnimationBackendRequest request;
    request.kind = GetAnimationKind();
    request.required_events = required_events;
    request.property = property.gfx_property;
    request.has_multiple_properties = properties.size() > 1;
    request.has_dynamic_dependencies = property.has_dynamic_dependencies;
    request.keyframes.reserve(property.keyframes.size());
    for (auto& parsed : property.keyframes) {
      if (parsed.keyframe == nullptr) {
        return {false, AnimationFallbackReason::kUnresolvedKeyframe};
      }
      if (parsed.keyframe->IsEmpty()) {
        // Legacy styling can update the base value without revisiting routing.
        // Keep implicit endpoints on Core unless the base snapshot is
        // refreshed.
        if (!can_refresh_underlying_values) {
          return {false, AnimationFallbackReason::kDynamicDependency};
        }
        const auto& value = property.underlying_value;
        if (value.IsEmpty()) {
          return {false, AnimationFallbackReason::kUnresolvedKeyframe};
        }
        auto resolved = CreateParsedKeyframe(
            property.curve_type, parsed.keyframe->Offset(),
            parsed.keyframe->timing_function()
                ? parsed.keyframe->timing_function()->Clone()
                : nullptr,
            property.css_id, &value);
        if (!resolved.keyframe || resolved.keyframe->IsEmpty()) {
          return {false, AnimationFallbackReason::kUnresolvedKeyframe};
        }
        resolved.keyframe->SetTimingSource(parsed.keyframe->timing_source());
        request.has_dynamic_dependencies |= value.IsVariable();
        if (resolved.keyframe->ValueType() ==
            gfx::KeyframeValueType::kTransform) {
          request.has_dynamic_dependencies |=
              static_cast<const TransformKeyframe*>(resolved.keyframe.get())
                  ->HasDynamicDependencies();
        }
        parsed.resolved_platform_endpoint = std::move(resolved.keyframe);
      }
      request.keyframes.push_back(parsed.KeyframeForPlatform());
    }
    const auto result = EvaluateAnimationBackend(request, capabilities);
    if (!result.CanRun()) {
      return result;
    }
    // All properties in one platform effect must share its timing function.
    if (effect_result.CanRun() &&
        !(effect_result.platform_timing == result.platform_timing)) {
      return {false, AnimationFallbackReason::kUnsupportedTimingFunction};
    }
    effect_result = result;
  }
  return effect_result;
}

// Backend selection happens during style updates. Frame sampling uses the
// resulting animation execution state.

CSSKeyframeManager::PlatformAnimationPtr*
CSSKeyframeManager::FindPlatformAnimation(const base::String& name) {
  for (auto& animation : platform_animations_) {
    if (animation && animation->animation->name() == name) {
      return &animation;
    }
  }
  return nullptr;
}

void CSSKeyframeManager::RestartUIKitAnimation(const base::String& name) {
  InvalidateKeyframes(name);
  if (auto* slot = FindPlatformAnimation(name); slot && (*slot)->use_uikit) {
    (*slot)->restart = true;
  }
}

bool CSSKeyframeManager::HasRoutedKeyframes() const {
  return std::any_of(
      platform_animations_.begin(), platform_animations_.end(),
      [](const auto& state) { return state && !state->use_uikit; });
}

void CSSKeyframeManager::CancelRoutedKeyframes() {
  // Explicit UIKit requests are independent of CSS routing.
  auto& states = platform_animations_;
  auto end =
      std::remove_if(states.begin(), states.end(), [this](const auto& state) {
        if (!state || state->use_uikit) {
          return false;
        }
        QueuePlatformAnimationCommands(
            *state, gfx::PlatformAnimationCommandType::kCancel);
        return true;
      });
  states.erase(end, states.end());
}

bool CSSKeyframeManager::PlatformKeyframeCanAffectProperty(
    tasm::CSSPropertyID property) const {
  return HasPlatformEffect(property, /*uikit_only=*/false);
}

void CSSKeyframeManager::FilterCleanupProperties(
    tasm::CSSIDBitset& properties) const {
  for (auto id : properties) {
    if (HasPlatformEffect(id, /*uikit_only=*/true)) {
      properties.Reset(id);
    }
  }
}

bool CSSKeyframeManager::HasPlatformEffect(tasm::CSSPropertyID property,
                                           bool uikit_only) const {
  for (const auto& state : platform_animations_) {
    if (!state || (uikit_only && !state->use_uikit) ||
        !state->animation->GetRawStyleSet().count(property)) {
      continue;
    }
    const auto& animation = *state->animation;
    if (kHasPlatformAnimationBackend && state->use_uikit &&
        animation.playback() &&
        animation.playback()->event_state() ==
            gfx::AnimationPlaybackState::EventState::kCanceled) {
      continue;
    }
    const auto data = ToGfxAnimationData(*animation.animation_data());
    if (data.fill_mode == gfx::AnimationFillModeType::kForwards ||
        data.fill_mode == gfx::AnimationFillModeType::kBoth) {
      return true;
    }
    gfx::AnimationTimingInput timing;
    timing.animation_data = &data;
    timing.duration = fml::TimeDelta::FromMilliseconds(data.duration);
    // The shared playback clock already gives time relative to the start.
    if (gfx::CalculatePhase(timing, animation.GetCurrentTime()) !=
        gfx::TimingPhase::AFTER) {
      return true;
    }
  }
  return false;
}

bool CSSKeyframeManager::CoreKeyframeInEffect(
    tasm::CSSPropertyID property) const {
  for (const auto& [name, animation] : animations_map_) {
    if (!animation || !animation->GetRawStyleSet().count(property)) {
      continue;
    }
    if (animation->GetState() == Animation::State::kStop) {
      // A finished keyframe can keep its final value without sampling again.
      auto* effect = animation->keyframe_effect();
      const auto type = static_cast<AnimationCurve::CurveType>(property);
      const auto* model =
          effect ? effect->GetKeyframeModelByCurveType(type) : nullptr;
      if (model && model->is_finished() && model->ShouldPersistFillStyle()) {
        return true;
      }
      continue;
    }
    const auto data = ToGfxAnimationData(*animation->animation_data());
    gfx::AnimationTimingInput timing;
    timing.animation_data = &data;
    timing.duration = fml::TimeDelta::FromMilliseconds(data.duration);
    if (gfx::IsInEffect(timing, fml::TimePoint::FromEpochDelta(
                                    animation->GetCurrentTime()))) {
      return true;
    }
  }
  return false;
}

CSSKeyframeManager::PlatformAnimationPtr
CSSKeyframeManager::CreatePlatformAnimationState(
    ParsedPropertyMap& properties, std::shared_ptr<Animation> logical) {
  auto animation = std::make_unique<PlatformAnimationState>();
  animation->animation = std::move(logical);
  animation->animation_id = next_platform_animation_id_++;
  animation->properties.reserve(properties.size());
  for (auto& entry : properties) {
    auto& property = entry.second;
    animation->animation->SetRawCssId(property.css_id);
    auto& platform_property = animation->properties.emplace_back();
    platform_property.property = property.gfx_property;
    platform_property.keyframes.reserve(property.keyframes.size());
    for (auto& parsed : property.keyframes) {
      if (parsed.resolved_platform_endpoint) {
        animation->underlying_endpoint_values.emplace(
            property.css_id, property.underlying_value);
      }
      platform_property.keyframes.emplace_back(
          parsed.resolved_platform_endpoint
              ? std::move(parsed.resolved_platform_endpoint)
              : std::move(parsed.keyframe));
    }
  }
  return animation;
}

gfx::PlatformAnimationCommand&
CSSKeyframeManager::QueuePlatformAnimationCommands(
    PlatformAnimationState& animation, gfx::PlatformAnimationCommandType type) {
  if (type == gfx::PlatformAnimationCommandType::kUpdate) {
    ++animation.generation;
  }
  if (type == gfx::PlatformAnimationCommandType::kCancel) {
    animation.animation->NotifyInspectorCanceled();
  }
  auto& command = element_->AppendPlatformAnimationCommand();
  command.type = type;
  command.animation_id = animation.animation_id;
  command.generation = animation.generation;
  command.kind = GetAnimationKind();
  command.use_uikit = animation.use_uikit;
  command.name = animation.animation->name();
  command.playback = animation.animation->playback();
  command.executor = animation.animation->executor();
  if (type == gfx::PlatformAnimationCommandType::kHandoff ||
      type == gfx::PlatformAnimationCommandType::kUpdate) {
    command.animation_data =
        ToGfxAnimationData(animation.animation->get_animation_data());
    command.animation_data.timing_func = animation.platform_timing;
    command.begin_from_current_state =
        std::exchange(animation.begin_from_current_state, false);
    command.reuse_keyframes = animation.properties.empty();
    command.properties = std::move(animation.properties);
    animation.handed_off = true;
  }
  return command;
}

void CSSKeyframeManager::TickAllAnimation(fml::TimePoint& frame_time) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_MANAGER_TICK_ALL_ANIMATION);
  base::InlineVector<std::shared_ptr<Animation>, 4> animations;
  // Snapshot and clear requests before DoFrame(), so new requests are kept
  // for the next frame. Keyframes already follow CSS declaration order.
  for (const auto& [name, animation] : animations_map_) {
    if (animation &&
        std::exchange(animation->has_pending_frame_request_, false)) {
      animations.push_back(animation);
    }
  }
  for (const auto& animation : animations) {
    animation->DoFrame(frame_time);
  }
  // After traversing the set, the final_animator_maps_ is now assembled.
}

void CSSKeyframeManager::SetAnimationDataAndPlay(
    base::Vector<starlight::AnimationData>& anim_data) {
  // Legacy styling relies on Play/Pause to sample and flush initial styles.
  SetAnimationDataAndPlayInternal(anim_data, false, true, false);
}

bool CSSKeyframeManager::InvalidatePlatformKeyframesForIterationEvents() {
  if (!kHasPlatformAnimationBackend || platform_animations_.empty() ||
      element_->painting_context()
          ->GetPlatformAnimationCapabilities()
          .SupportsEvents(gfx::AnimationKind::kKeyframe,
                          gfx::kAnimationEventIteration)) {
    return false;
  }
  bool needs_rebuild = false;
  for (const auto& slot : platform_animations_) {
    if (slot && slot->animation->HasIterationEvent()) {
      InvalidateKeyframes(slot->animation->name());
      needs_rebuild = true;
    }
  }
  return needs_rebuild;
}

void CSSKeyframeManager::SetAnimationDataAndPlayInternal(
    base::Vector<starlight::AnimationData>& anim_data, bool force_rebuild,
    bool play_handles_initial_frame, bool use_new_pipeline_cleanup,
    const tasm::StyleMap* new_base_resolved_styles,
    const tasm::StyleMap* new_underlying_layout_only_styles,
    const tasm::CustomPropertiesMap* new_base_custom_properties,
    const starlight::ComputedCSSStyle* new_base_style) {
  // The new styling pipeline hasn't committed the incoming style yet.
  bool blocked_by_path = false;
  if (kHasPlatformAnimationBackend && !anim_data.empty() && element_) {
    const auto* style =
        new_base_style ? new_base_style : element_->computed_css_style();
    if (style && style->HasOffsetPath()) {
      auto* context = element_->painting_context();
      blocked_by_path =
          context && context->GetPlatformAnimationCapabilities().backend ==
                         gfx::AnimationBackendType::kAndroid;
    }
  }
  auto underlying_values_changed = [&](const PlatformAnimationState& state) {
    for (const auto& entry : state.underlying_endpoint_values) {
      if (entry.second !=
          ResolveUnderlyingValue(entry.first, new_base_resolved_styles)) {
        return true;
      }
    }
    return false;
  };
  // Reconsider both handoff directions even when the animation declaration
  // is unchanged and Core currently owns all transform tracks.
  if (blocked_by_path == transform_blocked_by_path_ &&
      anim_data.size() == animation_data_.size() &&
      std::equal(anim_data.begin(), anim_data.end(), animation_data_.begin()) &&
      !force_rebuild && invalidated_keyframes_.empty() &&
      (!kHasPlatformAnimationBackend ||
       std::none_of(platform_animations_.begin(), platform_animations_.end(),
                    [&](const auto& entry) {
                      return entry && underlying_values_changed(*entry);
                    }))) {
    return;
  }
  transform_blocked_by_path_ = blocked_by_path;
  animation_data_ = anim_data;

  struct PreparedSlot {
    std::unique_ptr<PreparedAnimation> value;
    // The default-deleter pointer owns storage independent of this slot.
    using TriviallyRelocatable = bool;
  };
  base::InlineVector<PreparedSlot, 4> prepared;
  if (kHasPlatformAnimationBackend &&
      (element_->supports_platform_animation_routing() ||
       std::any_of(animation_data_.begin(), animation_data_.end(),
                   [this](const auto& data) {
                     return element_->ImperativeAnimationUsesUIKit(data.name);
                   }))) {
    // Reserve one slot per declaration before any slot owns a result.
    prepared.reserve(animation_data_.size());
    tasm::CSSIDBitset core_properties;
    if (element_->HasRoutedTransition(tasm::kPropertyIDTransform) ||
        blocked_by_path) {
      core_properties.Set(tasm::kPropertyIDTransform);
    }
    if (!use_new_pipeline_cleanup &&
        element_->HasRoutedTransition(tasm::kPropertyIDOpacity)) {
      core_properties.Set(tasm::kPropertyIDOpacity);
    }
    for (auto& data : animation_data_) {
      auto& result = prepared.emplace_back().value;
      if (data.name.empty()) {
        continue;
      }
      data.duration = std::max(data.duration, 0L);
      // Core tracks one effect per name. Keep repeated names on that path
      // so a second occurrence cannot orphan an iOS animation ID.
      const bool has_duplicate_name =
          std::any_of(animation_data_.begin(), animation_data_.end(),
                      [&](const auto& entry) {
                        return &entry != &data && entry.name == data.name;
                      });
      result = std::make_unique<PreparedAnimation>(
          *this, data, new_base_custom_properties, new_base_resolved_styles,
          !has_duplicate_name);
      if (!result->backend.CanRun()) {
        core_properties.Or(result->property_ids);
      }
    }
    // A layer animation overrides Core's model values regardless of CSS order.
    // Keep connected effects on Core whenever their properties overlap Core.
    bool changed;
    do {
      changed = false;
      for (size_t index = 0; index < animation_data_.size(); ++index) {
        auto& result = prepared[index].value;
        if (!result || !result->backend.CanRun()) {
          continue;
        }
        if ((result->property_ids & core_properties).HasAny()) {
          core_properties.Or(result->property_ids);
          result->backend.can_run = false;
          changed = true;
        }
      }
    } while (changed);
  }
  auto build_animation = [&](size_t index,
                             std::optional<Animation::Origin> origin) {
    auto& data = animation_data_[index];
    if (!prepared.empty()) {
      return BuildPreparedAnimation(data, std::move(*prepared[index].value),
                                    origin);
    }
    return BuildPreparedAnimation(
        data,
        PreparedAnimation(*this, data, new_base_custom_properties,
                          new_base_resolved_styles, false),
        origin);
  };
  PlatformAnimations next_platform_animations;
  auto activate_build_result = [&](starlight::AnimationData& data,
                                   AnimationBuildResult&& result,
                                   const std::shared_ptr<Animation>& previous =
                                       nullptr) {
    if (result.new_animator_animation != nullptr) {
      if (previous) {
        previous->ReplaceEffectFrom(*result.new_animator_animation);
        result.new_animator_animation = previous;
      } else {
        // Report only the animation we retain, not a temporary replacement
        // built to update an existing animation's effect.
        result.new_animator_animation->NotifyInspectorCreated();
      }
      temp_active_animations_map_[data.name] =
          std::move(result.new_animator_animation);
    } else if (kHasPlatformAnimationBackend) {
      if (result.platform_animation != nullptr) {
        auto& platform = *result.platform_animation;
        if (previous && previous != platform.animation) {
          previous->GetRawStyleSet().swap(platform.animation->GetRawStyleSet());
          previous->ClearRawCustomProperties();
          platform.animation = previous;
        }
        platform.animation->SetPlatformExecution(true);
        platform.animation->UpdateAnimationData(data);
        next_platform_animations.push_back(
            std::move(result.platform_animation));
      }
    }
  };

  auto remove_new_animator_animation =
      [&](const std::shared_ptr<Animation>& animation) {
        if (use_new_pipeline_cleanup) {
          PrepareAnimationRemoval(animation, new_base_resolved_styles,
                                  new_underlying_layout_only_styles);
        } else {
          animation->Destroy();
        }
      };

  auto clear_replaced_effect =
      [&](const std::shared_ptr<Animation>& animation) {
        if (use_new_pipeline_cleanup) {
          ClearAnimationEffects(animation, new_base_resolved_styles,
                                new_underlying_layout_only_styles);
        } else {
          SetNeedsAnimationStyleRecalc(animation->name());
          FlushAnimatedStyle();
        }
      };

  for (size_t index = 0; index < animation_data_.size(); ++index) {
    auto& data = animation_data_[index];
    if (data.name.empty()) {
      continue;
    }
    // negative duration is invalid, set it to 0.
    if (data.duration < 0) {
      data.duration = 0;
    }
    const bool use_uikit =
        !prepared.empty() && prepared[index].value->use_uikit;
    PlatformAnimationPtr* platform = nullptr;
    if (kHasPlatformAnimationBackend) {
      platform = FindPlatformAnimation(data.name);
      if (platform && (*platform)->use_uikit != use_uikit) {
        platform = nullptr;
      }
      // Transfer playback to the last declaration, which Core retains.
      if (platform &&
          std::any_of(
              animation_data_.begin() + index + 1, animation_data_.end(),
              [&](const auto& entry) { return entry.name == data.name; })) {
        continue;
      }
    }
    auto animation =
        platform ? animations_map_.end() : animations_map_.find(data.name);
    if (!platform && animation == animations_map_.end()) {
      activate_build_result(data, build_animation(index, std::nullopt));
      continue;
    }
    const auto& previous =
        platform ? (*platform)->animation : animation->second;
    const bool keyframes_changed =
        force_rebuild || invalidated_keyframes_.count(data.name);
    const bool can_route =
        !prepared.empty() && prepared[index].value->backend.CanRun();
    if (platform || keyframes_changed || can_route) {
      auto* existing_platform = platform ? platform->get() : nullptr;
      const bool reuse =
          existing_platform && can_route && !keyframes_changed &&
          previous->get_animation_data().EqualsIgnoringPlayState(data) &&
          !underlying_values_changed(*existing_platform);
      auto rebuilt = reuse ? AnimationBuildResult{nullptr, std::move(*platform)}
                           : build_animation(index, previous->GetOrigin());
      if (existing_platform && rebuilt.platform_animation) {
        rebuilt.platform_animation->RetainIdentityFrom(*existing_platform);
        // Retarget before UIKit loses the previous presentation value.
        if (existing_platform->restart &&
            (!rebuilt.platform_animation->begin_from_current_state ||
             previous->GetRawStyleSet().size() != 1 ||
             !previous->GetRawStyleSet().count(tasm::kPropertyIDTransform) ||
             previous->playback()->event_state() ==
                 gfx::AnimationPlaybackState::EventState::kCanceled)) {
          QueuePlatformAnimationCommands(
              *existing_platform, gfx::PlatformAnimationCommandType::kCancel);
          ++rebuilt.platform_animation->generation;
          rebuilt.platform_animation->handed_off = false;
        }
      } else if (rebuilt.new_animator_animation || rebuilt.platform_animation ||
                 existing_platform) {
        clear_replaced_effect(previous);
        if (existing_platform) {
          QueuePlatformAnimationCommands(
              *existing_platform,
              rebuilt.new_animator_animation
                  ? gfx::PlatformAnimationCommandType::kDetach
                  : gfx::PlatformAnimationCommandType::kCancel);
        }
      } else {
        remove_new_animator_animation(previous);
      }
      // A new animate() call can update the same native view, but must not
      // inherit the previous handle's clock or claimed lifecycle events.
      const bool restart =
          use_uikit && (!existing_platform || existing_platform->restart);
      activate_build_result(data, std::move(rebuilt),
                            restart ? nullptr : previous);
    } else {
      const auto& custom_property_keyframes =
          GetKeyframesCustomPropertyMap(data.name);
      const bool has_custom_property_keyframes = starlight::CSSStyleUtils::
          HasNonEmptyCSSKeyframesCustomPropertyContent(
              custom_property_keyframes);
      previous->keyframe_effect()->SetHasCustomPropertyKeyframes(
          has_custom_property_keyframes);
      SyncAnimationRawCustomPropertySet(previous.get(),
                                        custom_property_keyframes);
      if (previous->GetState() == Animation::State::kStop &&
          HasNoSampleableKeyframes(previous, has_custom_property_keyframes)) {
        const auto origin = previous->GetOrigin();
        remove_new_animator_animation(previous);
        activate_build_result(data, build_animation(index, origin));
        animations_map_.erase(animation);
        continue;
      }
      if (previous->get_animation_data() != data) {
        if (use_new_pipeline_cleanup &&
            previous->GetState() == Animation::State::kStop) {
          clear_replaced_effect(previous);
        }
        previous->UpdateAnimationData(data);
        temp_active_animations_map_[data.name] = previous;
      } else {
        temp_keep_animations_map_[data.name] = previous;
      }
    }
    if (platform) {
      // Leave consumed slots empty until we replace the old list.
      *platform = nullptr;
    } else {
      animations_map_.erase(animation);
    }
  }
  //   2. All animations remaining in animations_map_ need to be destroyed.
  for (auto& ani_iter : animations_map_) {
    remove_new_animator_animation(ani_iter.second);
  }
  if (kHasPlatformAnimationBackend) {
    for (auto& platform_animation : platform_animations_) {
      if (platform_animation) {
        QueuePlatformAnimationCommands(
            *platform_animation, gfx::PlatformAnimationCommandType::kCancel);
      }
    }
  }

  base::InlineVector<std::shared_ptr<Animation>, 4> active;
  for (const auto& item : temp_active_animations_map_) {
    active.push_back(item.second);
  }
  for (const auto& animation : active) {
    if (animation->animation_data()->play_state ==
        starlight::AnimationPlayStateType::kPaused) {
      animation->Pause(play_handles_initial_frame);
    } else {
      animation->Play(play_handles_initial_frame);
    }
  }
  if (kHasPlatformAnimationBackend) {
    // Resubmit in CSS declaration order to preserve platform precedence.
    for (auto& platform : next_platform_animations) {
      platform->animation->UpdatePlaybackState();
      QueuePlatformAnimationCommands(
          *platform, platform->handed_off
                         ? gfx::PlatformAnimationCommandType::kUpdate
                         : gfx::PlatformAnimationCommandType::kHandoff);
    }
  }
  // Rebuild in CSS declaration order, preferring active entries for names
  // that also occur in the retained map.
  animations_map_.clear();
  for (const auto& data : animation_data_) {
    auto active = temp_active_animations_map_.find(data.name);
    if (active != temp_active_animations_map_.end()) {
      animations_map_.try_emplace(data.name, std::move(active->second));
    } else if (auto keep = temp_keep_animations_map_.find(data.name);
               keep != temp_keep_animations_map_.end()) {
      animations_map_.try_emplace(data.name, std::move(keep->second));
    }
  }
  temp_keep_animations_map_.clear();
  temp_active_animations_map_.clear();
  if (kHasPlatformAnimationBackend) {
    platform_animations_ = std::move(next_platform_animations);
  }
  invalidated_keyframes_.clear();
}

void CSSKeyframeManager::SyncAnimationDataForNewPipeline(
    base::Vector<starlight::AnimationData>& anim_data, bool force_rebuild,
    const tasm::StyleMap* new_base_resolved_styles,
    const tasm::StyleMap* new_underlying_layout_only_styles,
    const tasm::CustomPropertiesMap* new_base_custom_properties,
    const starlight::ComputedCSSStyle* new_base_style) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              KEYFRAME_MANAGER_SYNC_ANIMATION_DATA_FOR_NEW_PIPELINE);
  // New styling samples in CollectAnimationUpdatesForNewPipeline() and
  // composes the final style in the same outer style pass.
  SetAnimationDataAndPlayInternal(anim_data, force_rebuild, false, true,
                                  new_base_resolved_styles,
                                  new_underlying_layout_only_styles,
                                  new_base_custom_properties, new_base_style);
  if (new_base_style != nullptr) {
    UpdateUnderlyingValuesFromComputedStyle(*new_base_style,
                                            new_underlying_layout_only_styles);
  }
}

void CSSKeyframeManager::UpdateUnderlyingValue(tasm::CSSPropertyID id,
                                               const tasm::CSSValue& value) {
  const auto curve_type = static_cast<AnimationCurve::CurveType>(id);
  for (auto& animation_iter : animations_map_) {
    animation_iter.second->UpdateUnderlyingValue(curve_type, value);
  }
}

void CSSKeyframeManager::UpdateUnderlyingValueFromComputedStyle(
    tasm::CSSPropertyID id, const starlight::ComputedCSSStyle& computed_style) {
  auto value = GetUnderlyingValueFromComputedStyle(id, computed_style, nullptr);
  if (value.has_value()) {
    UpdateUnderlyingValue(id, *value);
  }
}

void CSSKeyframeManager::UpdateUnderlyingValuesFromComputedStyle(
    const starlight::ComputedCSSStyle& computed_style,
    const tasm::StyleMap* underlying_layout_only_styles) {
  for (auto& animation_iter : animations_map_) {
    for (auto& model :
         animation_iter.second->keyframe_effect()->keyframe_models()) {
      auto* curve = model->animation_curve();
      auto value = GetUnderlyingValueFromComputedStyle(
          static_cast<tasm::CSSPropertyID>(curve->Type()), computed_style,
          underlying_layout_only_styles);
      if (value.has_value()) {
        animation_iter.second->UpdateUnderlyingValue(curve->Type(), *value);
      }
    }
  }
}

AnimationSampleForNewPipeline
CSSKeyframeManager::CollectAnimationUpdatesForNewPipeline(
    fml::TimePoint& frame_time) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              KEYFRAME_MANAGER_COLLECT_ANIMATION_UPDATES_FOR_NEW_PIPELINE);
  if (animations_map_.empty() && pending_property_overrides_.empty() &&
      pending_property_resets_.empty() &&
      pending_custom_property_resets_.empty() &&
      persisted_property_fill_styles_.empty() &&
      persisted_custom_property_fill_styles_.empty()) {
    return {};
  }

  base::flex_optional<AnimationSampleForNewPipeline> sample;
  auto ensure_sample = [&sample]() -> AnimationSampleForNewPipeline& {
    if (!sample.has_value()) {
      sample.emplace();
    }
    return *sample;
  };
  {
    // DrainPendingAnimationCleanup
    if (!pending_property_overrides_.empty()) {
      ensure_sample().property_overrides =
          std::move(pending_property_overrides_);
      pending_property_overrides_.clear();
    }
    if (!pending_property_resets_.empty()) {
      auto& sample_ref = ensure_sample();
      sample_ref.property_resets = std::move(pending_property_resets_);
      sample_ref.requires_base_style_rebuild = true;
      pending_property_resets_.clear();
    }
    if (!pending_custom_property_resets_.empty()) {
      auto& sample_ref = ensure_sample();
      sample_ref.custom_property_resets =
          std::move(pending_custom_property_resets_);
      sample_ref.requires_base_style_rebuild = true;
      pending_custom_property_resets_.clear();
    }
    if (!persisted_property_fill_styles_.empty()) {
      auto& sample_ref = ensure_sample();
      for (const auto& [key, value] : persisted_property_fill_styles_) {
        sample_ref.property_overrides.insert_or_assign(key, value);
      }
    }
    if (!persisted_custom_property_fill_styles_.empty()) {
      auto& sample_ref = ensure_sample();
      for (const auto& [key, value] : persisted_custom_property_fill_styles_) {
        sample_ref.custom_property_overrides.insert_or_assign(key, value);
      }
      sample_ref.requires_base_style_rebuild = true;
    }
  }

  {
    // SampleRunningAnimations
    base::InlineVector<std::shared_ptr<Animation>, 4> animations;
    for (const auto& item : animations_map_) {
      animations.push_back(item.second);
    }
    for (const auto& animation : animations) {
      if (animation == nullptr || animation->keyframe_effect() == nullptr) {
        continue;
      }
      const bool has_custom_property_keyframes =
          animation->keyframe_effect()->HasCustomPropertyKeyframes();
      // Capture the same timestamp before SampleAt can finish the animation
      // and clear its pending foreground sample.
      const auto custom_property_sample_time =
          has_custom_property_keyframes
              ? animation->ResolveStyleSampleTime(frame_time)
              : frame_time;
      // SampleAt samples normal CSS property curves into styles and advances
      // timeline side effects. For custom-property-only keyframes it still
      // synthesizes start/end/iteration events even though styles stays empty.
      auto sample_result = animation->SampleAt(frame_time);
      if (!sample_result.styles.empty()) {
        auto& sample_ref = ensure_sample();
        for (const auto& [key, value] : sample_result.styles) {
          sample_ref.property_overrides.insert_or_assign(key, value);
          sample_ref.property_resets.erase(
              std::remove(sample_ref.property_resets.begin(),
                          sample_ref.property_resets.end(), key),
              sample_ref.property_resets.end());
        }
      }
      tasm::CustomPropertiesMap custom_property_overrides;
      if (has_custom_property_keyframes) {
        // Custom property declarations such as `--box-padding: 16px` are
        // sampled separately because they are keyed by custom property name,
        // not CSSPropertyID. Normal properties that reference them, for example
        // `padding: var(--box-padding)`, are rebuilt by style resolution after
        // these overrides are applied.
        animation->keyframe_effect()->SampleCustomPropertyKeyframes(
            custom_property_sample_time,
            GetKeyframesCustomPropertyMap(animation->name()),
            custom_property_overrides);
        if (!custom_property_overrides.empty()) {
          auto& sample_ref = ensure_sample();
          for (const auto& [key, value] : custom_property_overrides) {
            sample_ref.custom_property_overrides.insert_or_assign(key, value);
            sample_ref.custom_property_resets.erase(
                std::remove(sample_ref.custom_property_resets.begin(),
                            sample_ref.custom_property_resets.end(), key),
                sample_ref.custom_property_resets.end());
          }
          sample_ref.requires_base_style_rebuild = true;
        }
      }
      // Event records come from SampleAt because animation events are tied to
      // timeline progress, not to whether this frame produced normal property
      // styles or custom property overrides.
      if (sample_result.should_send_start_event ||
          sample_result.should_send_end_event ||
          sample_result.iteration_events_due > 0) {
        AnimationSampleForNewPipeline::EventRecord event_record;
        event_record.animation = animation;
        event_record.send_start_event = sample_result.should_send_start_event;
        event_record.send_end_event = sample_result.should_send_end_event;
        event_record.iteration_events_due = sample_result.iteration_events_due;
        event_record.event_timing = sample_result.event_timing;
        pending_event_records_.push_back(std::move(event_record));
      }
      if (sample_result.should_persist_fill_styles &&
          !sample_result.styles.empty()) {
        if (element_ != nullptr) {
          element_->PersistAnimationFillStyles(sample_result.styles);
        }
        for (const auto& [key, value] : sample_result.styles) {
          persisted_property_fill_styles_.insert_or_assign(key, value);
        }
      }
      if (sample_result.should_persist_fill_styles &&
          !custom_property_overrides.empty()) {
        for (const auto& [key, value] : custom_property_overrides) {
          persisted_custom_property_fill_styles_.insert_or_assign(key, value);
        }
      }
      if (sample_result.should_clear_fill_styles) {
        for (const auto& key : animation->GetRawStyleSet()) {
          persisted_property_fill_styles_.erase(key);
          if (element_ != nullptr) {
            element_->ClearPersistedAnimationFillStyle(key);
          }
          auto& sample_ref = ensure_sample();
          sample_ref.property_overrides.erase(key);
          if (std::find(sample_ref.property_resets.begin(),
                        sample_ref.property_resets.end(),
                        key) == sample_ref.property_resets.end()) {
            sample_ref.property_resets.push_back(key);
          }
          sample_ref.requires_base_style_rebuild = true;
        }
        if (has_custom_property_keyframes) {
          for (const auto& key : animation->GetRawCustomPropertySet()) {
            persisted_custom_property_fill_styles_.erase(key);
            auto& sample_ref = ensure_sample();
            sample_ref.custom_property_overrides.erase(key);
            if (std::find(sample_ref.custom_property_resets.begin(),
                          sample_ref.custom_property_resets.end(),
                          key) == sample_ref.custom_property_resets.end()) {
              sample_ref.custom_property_resets.push_back(key);
            }
            sample_ref.requires_base_style_rebuild = true;
          }
        }
      }
    }
  }

  return sample.has_value() ? std::move(*sample)
                            : AnimationSampleForNewPipeline{};
}

void CSSKeyframeManager::DropPendingPropertyRestore(tasm::CSSPropertyID id) {
  pending_property_overrides_.erase(id);
}

AnimationEventRecordsForNewPipeline
CSSKeyframeManager::TakePendingAnimationEventsForNewPipeline() {
  auto pending_event_records = std::move(pending_event_records_);
  pending_event_records_.clear();
  return pending_event_records;
}

void CSSKeyframeManager::QueueCancelEvent(
    const std::shared_ptr<Animation>& animation) {
  if (animation == nullptr) {
    return;
  }
  if (animation->GetState() != Animation::State::kPlay &&
      animation->GetState() != Animation::State::kPause) {
    return;
  }
  AnimationSampleForNewPipeline::EventRecord event_record;
  event_record.animation = animation;
  event_record.send_cancel_event = true;
  event_record.cancel_elapsed_time =
      animation->ElapsedTimeAtCancel(animation->GetCurrentTime());
  pending_event_records_.push_back(std::move(event_record));
}

void CSSKeyframeManager::ClearAnimationEffects(
    const std::shared_ptr<Animation>& animation,
    const tasm::StyleMap* new_base_resolved_styles,
    const tasm::StyleMap* new_underlying_layout_only_styles) {
  if (animation == nullptr) {
    return;
  }

  ClearPersistedFillStyle(animation);

  if (element_ == nullptr) {
    return;
  }

  for (const auto& key : animation->GetRawStyleSet()) {
    element_->ClearPersistedAnimationFillStyle(key);
    std::optional<tasm::CSSValue> value_opt;
    if (tasm::LayoutProperty::IsLayoutOnly(key) &&
        new_underlying_layout_only_styles != nullptr) {
      auto iter = new_underlying_layout_only_styles->find(key);
      if (iter != new_underlying_layout_only_styles->end()) {
        value_opt = iter->second;
      }
    }
    if (!value_opt && new_base_resolved_styles != nullptr) {
      auto iter = new_base_resolved_styles->find(key);
      if (iter != new_base_resolved_styles->end()) {
        value_opt = iter->second;
      }
    }
    if (!value_opt && new_base_resolved_styles == nullptr &&
        new_underlying_layout_only_styles == nullptr) {
      value_opt = element_->GetElementStyle(key);
    }
    if (value_opt) {
      pending_property_overrides_.insert_or_assign(key, std::move(*value_opt));
      pending_property_resets_.erase(
          std::remove(pending_property_resets_.begin(),
                      pending_property_resets_.end(), key),
          pending_property_resets_.end());
    } else {
      pending_property_overrides_.erase(key);
      if (std::find(pending_property_resets_.begin(),
                    pending_property_resets_.end(),
                    key) == pending_property_resets_.end()) {
        pending_property_resets_.push_back(key);
      }
    }
  }

  for (const auto& key : animation->GetRawCustomPropertySet()) {
    if (std::find(pending_custom_property_resets_.begin(),
                  pending_custom_property_resets_.end(),
                  key) == pending_custom_property_resets_.end()) {
      pending_custom_property_resets_.push_back(key);
    }
  }
}

void CSSKeyframeManager::PrepareAnimationRemoval(
    const std::shared_ptr<Animation>& animation,
    const tasm::StyleMap* new_base_resolved_styles,
    const tasm::StyleMap* new_underlying_layout_only_styles) {
  QueueCancelEvent(animation);
  if (animation != nullptr) {
    // This path does not call Destroy(). Retire the Inspector record even for
    // finished animations, which do not dispatch a page cancel event.
    animation->NotifyInspectorCanceled();
  }
  ClearAnimationEffects(animation, new_base_resolved_styles,
                        new_underlying_layout_only_styles);
}

void CSSKeyframeManager::ClearPersistedFillStyle(
    const std::shared_ptr<Animation>& animation) {
  if (animation == nullptr) {
    return;
  }

  for (const auto& key : animation->GetRawStyleSet()) {
    persisted_property_fill_styles_.erase(key);
  }
  for (const auto& key : animation->GetRawCustomPropertySet()) {
    persisted_custom_property_fill_styles_.erase(key);
  }
}

bool CSSKeyframeManager::NeedsFutureTickForNewPipeline() const {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              KEYFRAME_MANAGER_NEEDS_FUTURE_TICK_FOR_NEW_PIPELINE);
  auto has_running_animation = [](const auto& animation_map) {
    return std::any_of(
        animation_map.begin(), animation_map.end(), [](const auto& item) {
          return item.second != nullptr &&
                 item.second->GetState() == Animation::State::kPlay;
        });
  };
  return has_running_animation(animations_map_) ||
         has_running_animation(temp_active_animations_map_) ||
         has_running_animation(temp_keep_animations_map_);
}

Animation::Origin CSSKeyframeManager::ResolveAnimationOrigin(
    const starlight::AnimationData& data) const {
  return element_->HasImperativeAnimationMetadata(data.name)
             ? Animation::Origin::kWebAnimation
             : Animation::Origin::kCSSAnimation;
}

tasm::CSSValue CSSKeyframeManager::ResolveUnderlyingValue(
    tasm::CSSPropertyID id, const tasm::StyleMap* base_resolved_styles,
    gfx::AnimationPropertyType type) const {
  // Incoming styles may not be committed yet. An absent declaration in this
  // snapshot means the default, not the previous Element value.
  if (base_resolved_styles != nullptr) {
    auto it = base_resolved_styles->find(id);
    if (it != base_resolved_styles->end() && !it->second.IsEmpty()) {
      return it->second;
    }
  } else {
    auto value = GetStyleInElement(id, element_);
    if (!value.IsEmpty()) {
      return value;
    }
  }
  return GetDefaultValue(
      type == gfx::AnimationPropertyType::kNone
          ? GetPropertyIDToAnimationPropertyTypeMap().at(id)
          : static_cast<starlight::AnimationPropertyType>(type));
}

CSSKeyframeManager::PreparedAnimation::PreparedAnimation(
    CSSKeyframeManager& manager, starlight::AnimationData& data,
    const tasm::CustomPropertiesMap* base_custom_properties,
    const tasm::StyleMap* base_resolved_styles, bool allow_platform)
    : properties(manager.ParseKeyframes(data.name, base_custom_properties)),
      use_uikit(kHasPlatformAnimationBackend &&
                manager.GetAnimationKind() == gfx::AnimationKind::kKeyframe &&
                manager.element_ != nullptr &&
                manager.element_->ImperativeAnimationUsesUIKit(data.name)) {
  auto& parsed_properties = properties;
  const auto animation_timing = ToGfxTimingFunctionData(data.timing_func);
  if (use_uikit) {
    // Explicit UIKit requests bypass automatic CSS routing.
    backend.can_run = allow_platform;
    backend.platform_timing = NormalizeTimingFunction(
        gfx::CreateTimingFunction(animation_timing).get());
    return;
  }
  for (auto& [type, property] : parsed_properties) {
    property_ids.Set(property.css_id);
    property.underlying_value = manager.ResolveUnderlyingValue(
        property.css_id, base_resolved_styles, property.gfx_property);
    for (auto& parsed : property.keyframes) {
      if (parsed.keyframe->timing_source() ==
          gfx::Keyframe::TimingSource::kAnimation) {
        parsed.keyframe->SetTimingFunction(
            gfx::CreateTimingFunction(animation_timing));
      }
    }
  }
  const auto& custom_property_keyframes =
      manager.GetKeyframesCustomPropertyMap(data.name);
  has_custom_property_keyframes =
      starlight::CSSStyleUtils::HasNonEmptyCSSKeyframesCustomPropertyContent(
          custom_property_keyframes);
  const bool routing_enabled =
      kHasPlatformAnimationBackend && allow_platform &&
      manager.element_ != nullptr &&
      manager.element_->supports_platform_animation_routing();

  auto& backend_result = backend;
  if (routing_enabled && !parsed_properties.empty() &&
      !has_custom_property_keyframes) {
    backend_result = manager.EvaluatePlatformSupport(
        data, parsed_properties, base_resolved_styles != nullptr);
    if (backend_result.CanRun() && manager.element_->IsShadowNodeVirtual()) {
      backend_result = {false, AnimationFallbackReason::kBackendUnavailable};
    }
    if (!backend_result.CanRun()) {
      LOGD("[AnimationRouting] executor=new-animator element_id="
           << manager.element_->impl_id() << " name=" << data.name.str()
           << " kind="
           << (manager.GetAnimationKind() == gfx::AnimationKind::kKeyframe
                   ? "keyframe"
                   : "transition")
           << " fallback_reason="
           << AnimationFallbackReasonToString(backend_result.fallback_reason));
    }
  }
}

CSSKeyframeManager::AnimationBuildResult
CSSKeyframeManager::BuildPreparedAnimation(
    starlight::AnimationData& data, PreparedAnimation&& prepared,
    std::optional<Animation::Origin> origin) {
  auto& parsed_properties = prepared.properties;
  if (kHasPlatformAnimationBackend && prepared.use_uikit &&
      !prepared.backend.CanRun()) {
    return {};
  }
  // Parsing keeps only supported curves. Custom-property-only animations
  // still need a C++ effect even without property models.
  if (parsed_properties.empty() && !prepared.has_custom_property_keyframes) {
    LOGE(
        "[animation] skip creating animation without sampleable keyframes, "
        "name:"
        << data.name.str());
    return {};
  }
  auto animation = std::make_shared<Animation>(data.name);
  animation->set_animation_data(data);
  animation->SetOrigin(origin.has_value() ? *origin
                                          : ResolveAnimationOrigin(data));
  animation->BindDelegate(this);
  animation->BindElement(element_);
  if (kHasPlatformAnimationBackend && prepared.backend.CanRun() &&
      element_->PrepareForPlatformAnimation()) {
    // Platform execution keeps the logical animation without sampling curves.
    auto platform =
        CreatePlatformAnimationState(parsed_properties, std::move(animation));
    platform->platform_timing = prepared.backend.platform_timing;
    platform->transition_rotation = prepared.backend.transition_rotation;
    platform->use_uikit = prepared.use_uikit;
    platform->begin_from_current_state =
        prepared.use_uikit &&
        element_->TakeUIKitBeginFromCurrentState(data.name);
    return {nullptr, std::move(platform)};
  }
  if (kHasPlatformAnimationBackend && prepared.use_uikit) {
    return {};
  }
  auto effect = KeyframeEffect::Create();
  effect->BindAnimationDelegate(this);
  effect->BindElement(element_);
  effect->SetHasCustomPropertyKeyframes(prepared.has_custom_property_keyframes);
  animation->SetKeyframeEffect(std::move(effect));
  SyncAnimationRawCustomPropertySet(animation.get(),
                                    GetKeyframesCustomPropertyMap(data.name));
  for (auto& [type, property] : parsed_properties) {
    animation->SetRawCssId(property.css_id);
    AddParsedPropertyToNewAnimator(std::move(property), animation.get());
  }
  return {std::move(animation), nullptr};
}

CSSKeyframeManager::AnimationBuildResult
CSSKeyframeManager::BuildTransitionAnimation(
    starlight::AnimationData& data, bool allow_platform,
    const TransitionRotation* previous_rotation) {
  PreparedAnimation prepared(*this, data, nullptr, nullptr, allow_platform);
  if (previous_rotation) {
    auto& rotation = prepared.backend.transition_rotation;
    rotation = rotation.CombinedWith(*previous_rotation);
    if (!prepared.backend.CanRun() || !rotation.CanSplit()) {
      return {};
    }
  }
  return BuildPreparedAnimation(data, std::move(prepared),
                                Animation::Origin::kCSSTransition);
}

std::shared_ptr<Animation> CSSKeyframeManager::CreateAnimation(
    starlight::AnimationData& data,
    const tasm::CustomPropertiesMap* base_custom_properties,
    std::optional<Animation::Origin> origin) {
  auto animation = BuildPreparedAnimation(
                       data,
                       PreparedAnimation(*this, data, base_custom_properties,
                                         nullptr, false),
                       origin)
                       .new_animator_animation;
  if (animation) {
    animation->NotifyInspectorCreated();
  }
  return animation;
}

const tasm::CSSKeyframesContent& CSSKeyframeManager::GetKeyframesStyleMap(
    const base::String& animation_name) {
  DCHECK(element() != nullptr);
  const auto& keyframes_map = element()->keyframes_map();
  if (keyframes_map.has_value()) {
    auto iter = keyframes_map->find(animation_name);
    if (iter != keyframes_map->end()) {
      return iter->second->GetKeyframesContent();
    }
  }
  tasm::CSSKeyframesToken* tokens =
      element()->GetCSSKeyframesToken(animation_name);
  if (tokens) {
    return tokens->GetKeyframesContent();
  }
  return GetEmptyKeyframeMap();
}

const tasm::CSSKeyframesCustomPropertyContent&
CSSKeyframeManager::GetKeyframesCustomPropertyMap(
    const base::String& animation_name) {
  DCHECK(element() != nullptr);
  const auto& keyframes_map = element()->keyframes_map();
  if (keyframes_map.has_value()) {
    auto iter = keyframes_map->find(animation_name);
    if (iter != keyframes_map->end()) {
      return iter->second->GetKeyframesCustomPropertyContent();
    }
  }
  tasm::CSSKeyframesToken* tokens =
      element()->GetCSSKeyframesToken(animation_name);
  if (tokens) {
    return tokens->GetKeyframesCustomPropertyContent();
  }
  return GetEmptyCustomPropertyKeyframeMap();
}

CSSKeyframeManager::ParsedPropertyMap CSSKeyframeManager::ParseKeyframes(
    const base::String& animation_name,
    const tasm::CustomPropertiesMap* base_custom_properties) {
  const auto& keyframes_map = GetKeyframesStyleMap(animation_name);
  const auto& keyframe_custom_properties =
      GetKeyframesCustomPropertyMap(animation_name);
  const auto& configs = element_->element_manager()->GetCSSParserConfigs();
  const auto& animation_property_types =
      GetPropertyIDToAnimationPropertyTypeMap();
  const auto* effective_base_custom_properties = base_custom_properties;
  if (effective_base_custom_properties == nullptr &&
      element_->computed_css_style() != nullptr) {
    effective_base_custom_properties =
        element_->computed_css_style()->GetCustomProperties();
  }
  ParsedPropertyMap parsed_properties;
  for (const auto& keyframe_info : keyframes_map) {
    double offset = keyframe_info.first;
    tasm::StyleMap* style_map = keyframe_info.second.get();
    if (!style_map) {
      continue;
    }
    starlight::TimingFunctionData timing_function_for_keyframe;
    const auto timing_iter =
        style_map->find(tasm::kPropertyIDAnimationTimingFunction);
    const bool has_explicit_timing = timing_iter != style_map->end();
    if (has_explicit_timing) {
      auto timing_function_value = timing_iter->second.GetArray()->get(0);
      starlight::CSSStyleUtils::ComputeTimingFunction(
          timing_function_value, false, timing_function_for_keyframe, configs);
    }
    const auto explicit_timing =
        ToGfxTimingFunctionData(timing_function_for_keyframe);
    const auto custom_property_iter =
        keyframe_custom_properties.find(keyframe_info.first);
    const auto* custom_properties =
        custom_property_iter != keyframe_custom_properties.end() &&
                custom_property_iter->second != nullptr
            ? custom_property_iter->second.get()
            : nullptr;
    for (const auto& css_value_pair : *style_map) {
      if (css_value_pair.first == tasm::kPropertyIDAnimationTimingFunction) {
        continue;
      }
      AnimationCurve::CurveType curve_type =
          static_cast<AnimationCurve::CurveType>(css_value_pair.first);
      const auto animation_property =
          animation_property_types.find(css_value_pair.first);
      if (animation_property == animation_property_types.end()) {
        LOGE("[animation] unsupported animation curve type for css:"
             << css_value_pair.first);
        continue;
      }
      auto resolved_value =
          starlight::CSSStyleUtils::ResolveCSSKeyframeValueWithCustomProperties(
              css_value_pair.first, css_value_pair.second, custom_properties,
              configs, effective_base_custom_properties);
      // Resolve animation defaults later; do not allocate a temporary linear
      // function that the animation builder would immediately replace.
      auto timing_function = has_explicit_timing
                                 ? gfx::CreateTimingFunction(explicit_timing)
                                 : nullptr;
      auto parsed =
          CreateParsedKeyframe(curve_type, offset, std::move(timing_function),
                               css_value_pair.first, &resolved_value);
      if (!parsed.keyframe) {
        continue;
      }
      // Explicit linear must stay distinct from an animation-sourced linear,
      // since only the latter follows animation-level timing updates.
      parsed.keyframe->SetTimingSource(
          has_explicit_timing ? gfx::Keyframe::TimingSource::kKeyframe
                              : gfx::Keyframe::TimingSource::kAnimation);
      auto& property = parsed_properties[curve_type];
      property.curve_type = curve_type;
      property.css_id = css_value_pair.first;
      property.gfx_property =
          static_cast<gfx::AnimationPropertyType>(animation_property->second);
      property.has_dynamic_dependencies |= css_value_pair.second.IsVariable();
      if (parsed.keyframe->ValueType() == gfx::KeyframeValueType::kTransform) {
        property.has_dynamic_dependencies |=
            static_cast<const TransformKeyframe*>(parsed.keyframe.get())
                ->HasDynamicDependencies();
      }
      // Insert after frames with the same normalized time to preserve their
      // input order, even when distinct CSS offsets resolve to the same time.
      auto position = property.keyframes.end();
      while (position != property.keyframes.begin() &&
             parsed.keyframe->Time() < (position - 1)->keyframe->Time()) {
        --position;
      }
      property.keyframes.insert(position, std::move(parsed));
    }
  }

  for (auto& [curve_type, property] : parsed_properties) {
    // Entries are added only after successfully parsing a property keyframe,
    // so each property is nonempty and its frame type supports empty endpoints.
    if (property.keyframes.front().keyframe->Offset() != 0.0) {
      property.keyframes.insert(property.keyframes.begin(),
                                CreateParsedKeyframe(curve_type, 0.0, nullptr,
                                                     property.css_id, nullptr));
    }
    if (property.keyframes.back().keyframe->Offset() != 1.0) {
      property.keyframes.push_back(CreateParsedKeyframe(
          curve_type, 1.0, nullptr, property.css_id, nullptr));
    }
  }

  return parsed_properties;
}

void CSSKeyframeManager::RequestNextFrame(std::weak_ptr<Animation> ptr) {
  if (auto animation = ptr.lock()) {
    animation->has_pending_frame_request_ = true;
    element_->RequestNextFrame();
  }
}

void CSSKeyframeManager::UpdateFinalStyleMap(const tasm::StyleMap& styles) {
  if (kHasPlatformAnimationBackend &&
      element()->supports_platform_animation_routing() &&
      !element()->element_manager()->EnableNewStylingPipeline()) {
    element()->UpdateLegacyPlatformTransitionKeyframeOverrides(styles);
  }
  element()->UpdateFinalStyleMap(styles);
}

void CSSKeyframeManager::NotifyClientAnimated(tasm::StyleMap& styles,
                                              tasm::CSSValue value,
                                              tasm::CSSPropertyID css_id) {
  if (!element_) {
    return;
  }
  switch (css_id) {
    case tasm::kPropertyIDTransform: {
      // If the transform value is empty, we use transform default value to fit
      // the CSS parsing logic.
      if (value.IsEmpty() ||
          (value.IsArray() && value.GetArray()->size() == 0)) {
        value = GetDefaultValue(starlight::AnimationPropertyType::kTransform);
      }
      break;
    }
    case tasm::kPropertyIDOpacity: {
      if (value.IsNumber() && value.GetNumber() < 0.0f) {
        return;
      }
      break;
    }
    case tasm::kPropertyIDVisibility: {
      if (!value.IsEnum()) {
        break;
      }
      break;
    }
    default: {
      break;
    }
  }
  if (styles.find(css_id) != styles.end()) {
    styles.erase(css_id);
  }
  styles.insert_or_assign(css_id, std::move(value));
}

void CSSKeyframeManager::SetNeedsAnimationStyleRecalc(
    const base::String& name) {
  // clear effect
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_MANAGER_NEEDS_ANIMATION_RECALC);
  if (element_) {
    Animation* animation = nullptr;
    if (auto it = animations_map_.find(name); it != animations_map_.end()) {
      animation = it->second.get();
    } else if (auto it = temp_active_animations_map_.find(name);
               it != temp_active_animations_map_.end()) {
      animation = it->second.get();
    } else if (kHasPlatformAnimationBackend) {
      if (auto it = FindPlatformAnimation(name); it != nullptr) {
        animation = (*it)->animation.get();
      }
    }
    if (animation) {
      const bool is_transition = animation->GetTransitionFlag();
      for (auto key : animation->GetRawStyleSet()) {
        if (is_transition) {
          if (ShouldKeepLegacyKeyframeStyle(key)) {
            continue;
          }
        } else {
          element_->ClearPersistedAnimationFillStyle(key);
        }
        element_->RestoreAnimatedStyle(key);
      }
    }
  }
}

void CSSKeyframeManager::FlushAnimatedStyle() {
  element()->FlushAnimatedStyle();
}

const tasm::CssMeasureContext& CSSKeyframeManager::GetLengthContext(
    tasm::Element* element) {
  if (!element || !element->computed_css_style()) {
    static base::NoDestructor<tasm::CssMeasureContext> sDefaultLengthContext(
        0.f,
        element->computed_css_style()->GetMeasureContext().layouts_unit_per_px_,
        element->computed_css_style()
            ->GetMeasureContext()
            .physical_pixels_per_layout_unit_,
        element->computed_css_style()
                ->GetMeasureContext()
                .layouts_unit_per_px_ *
            DEFAULT_FONT_SIZE_DP,
        element->computed_css_style()
                ->GetMeasureContext()
                .layouts_unit_per_px_ *
            DEFAULT_FONT_SIZE_DP,
        starlight::LayoutUnit(), starlight::LayoutUnit());
    return *sDefaultLengthContext;
  }
  return element->computed_css_style()->GetMeasureContext();
}

const tasm::CSSKeyframesContent& CSSKeyframeManager::GetEmptyKeyframeMap() {
  static base::NoDestructor<tasm::CSSKeyframesContent> kEmptyKeyframeMap;
  return *kEmptyKeyframeMap.get();
}

const tasm::CSSKeyframesCustomPropertyContent&
CSSKeyframeManager::GetEmptyCustomPropertyKeyframeMap() {
  static base::NoDestructor<tasm::CSSKeyframesCustomPropertyContent>
      kEmptyCustomPropertyKeyframeMap;
  return *kEmptyCustomPropertyKeyframeMap.get();
}

tasm::CSSValue CSSKeyframeManager::GetDefaultValue(
    starlight::AnimationPropertyType type) {
  if (type == starlight::AnimationPropertyType::kOpacity) {
    return tasm::CSSValue(kDefaultOpacity, tasm::CSSValuePattern::NUMBER);
  } else if (type == starlight::AnimationPropertyType::kBackgroundColor ||
             (type >= starlight::AnimationPropertyType::kBorderTopColor &&
              type <= starlight::AnimationPropertyType::kBorderBottomColor)) {
    return tasm::CSSValue(kDefaultBackgroundColor,
                          tasm::CSSValuePattern::NUMBER);
  } else if (type == starlight::AnimationPropertyType::kColor) {
    return tasm::CSSValue(kDefaultTextColor, tasm::CSSValuePattern::NUMBER);
  } else if (type == starlight::AnimationPropertyType::kTransform) {
    // There are many kinds of identity transforms, we choose one(rotateZ 0
    // degree) of them.
    auto items = lepus::CArray::Create();
    auto item = lepus::CArray::Create();
    item->emplace_back(static_cast<int>(starlight::TransformType::kRotateZ));
    item->emplace_back(0.0f);
    items->emplace_back(std::move(item));
    return tasm::CSSValue(std::move(items));
  } else if (type == starlight::AnimationPropertyType::kFlexGrow) {
    return tasm::CSSValue(kDefaultFloatValue, tasm::CSSValuePattern::NUMBER);
  } else if (type == starlight::AnimationPropertyType::kBoxShadow) {
    return tasm::CSSValue(lepus::CArray::Create());
  }
  return tasm::CSSValue();
}

// TODO:(wujintian) Remove AnimationPropertyType, it is redundant code. Only use
// AnimationCurve::CurveType and tasm::kPropertyIDxxx in animation code.
const std::unordered_map<tasm::CSSPropertyID, starlight::AnimationPropertyType>&
GetPropertyIDToAnimationPropertyTypeMap() {
  static const base::NoDestructor<
      std::unordered_map<tasm::CSSPropertyID, starlight::AnimationPropertyType>>
      kIDPropertyMap({
#define DECLARE_ID_TYPE_MAP(id, type) \
  {tasm::id, starlight::AnimationPropertyType::type},
          FOREACH_NEW_ANIMATOR_PROPERTY(DECLARE_ID_TYPE_MAP)
#undef DECLARE_ID_TYPE_MAP
      });
  return *kIDPropertyMap;
}

const std::unordered_map<tasm::CSSPropertyID, starlight::AnimationPropertyType>&
GetPolymericPropertyIDToAnimationPropertyTypeMap(
    starlight::AnimationPropertyType polymeric_type) {
  if (polymeric_type == starlight::AnimationPropertyType::kBorderWidth) {
    static const base::NoDestructor<std::unordered_map<
        tasm::CSSPropertyID, starlight::AnimationPropertyType>>
        kIDPropertyBorderWidthMap({
            {tasm::kPropertyIDBorderTopWidth,
             starlight::AnimationPropertyType::kBorderTopWidth},
            {tasm::kPropertyIDBorderLeftWidth,
             starlight::AnimationPropertyType::kBorderLeftWidth},
            {tasm::kPropertyIDBorderRightWidth,
             starlight::AnimationPropertyType::kBorderRightWidth},
            {tasm::kPropertyIDBorderBottomWidth,
             starlight::AnimationPropertyType::kBorderBottomWidth},
        });
    return *kIDPropertyBorderWidthMap;
  } else if (polymeric_type == starlight::AnimationPropertyType::kBorderColor) {
    static const base::NoDestructor<std::unordered_map<
        tasm::CSSPropertyID, starlight::AnimationPropertyType>>
        kIDPropertyBorderColorMap({
            {tasm::kPropertyIDBorderTopColor,
             starlight::AnimationPropertyType::kBorderTopColor},
            {tasm::kPropertyIDBorderLeftColor,
             starlight::AnimationPropertyType::kBorderLeftColor},
            {tasm::kPropertyIDBorderRightColor,
             starlight::AnimationPropertyType::kBorderRightColor},
            {tasm::kPropertyIDBorderBottomColor,
             starlight::AnimationPropertyType::kBorderBottomColor},
        });
    return *kIDPropertyBorderColorMap;
  } else if (polymeric_type == starlight::AnimationPropertyType::kMargin) {
    static const base::NoDestructor<std::unordered_map<
        tasm::CSSPropertyID, starlight::AnimationPropertyType>>
        kIDPropertyMarginMap({
            {tasm::kPropertyIDMarginTop,
             starlight::AnimationPropertyType::kMarginTop},
            {tasm::kPropertyIDMarginLeft,
             starlight::AnimationPropertyType::kMarginLeft},
            {tasm::kPropertyIDMarginRight,
             starlight::AnimationPropertyType::kMarginRight},
            {tasm::kPropertyIDMarginBottom,
             starlight::AnimationPropertyType::kMarginBottom},
        });
    return *kIDPropertyMarginMap;
  } else if (polymeric_type == starlight::AnimationPropertyType::kPadding) {
    static const base::NoDestructor<std::unordered_map<
        tasm::CSSPropertyID, starlight::AnimationPropertyType>>
        kIDPropertyPaddingMap({
            {tasm::kPropertyIDPaddingTop,
             starlight::AnimationPropertyType::kPaddingTop},
            {tasm::kPropertyIDPaddingLeft,
             starlight::AnimationPropertyType::kPaddingLeft},
            {tasm::kPropertyIDPaddingRight,
             starlight::AnimationPropertyType::kPaddingRight},
            {tasm::kPropertyIDPaddingBottom,
             starlight::AnimationPropertyType::kPaddingBottom},
        });
    return *kIDPropertyPaddingMap;
  } else {
    static const base::NoDestructor<std::unordered_map<
        tasm::CSSPropertyID, starlight::AnimationPropertyType>>
        kIDPropertyMap({});
    return *kIDPropertyMap;
  }
}

void CSSKeyframeManager::NotifyElementSizeUpdated() {
  for (auto& item : animations_map_) {
    item.second->NotifyElementSizeUpdated();
  }
}

void CSSKeyframeManager::NotifyUnitValuesUpdatedToAnimation(
    tasm::CSSValuePattern type) {
  for (auto& item : animations_map_) {
    item.second->NotifyUnitValuesUpdatedToAnimation(type);
  }
}

bool IsAnimatableProperty(tasm::CSSPropertyID css_id) {
  static constexpr tasm::CSSPropertyID kAnimatableProperties[] = {
      ALL_ANIMATABLE_PROPERTY_ID};
  static constexpr tasm::CSSIDBitset kAnimatable(kAnimatableProperties);
  return tasm::CSSProperty::IsPropertyValid(css_id) && kAnimatable.Has(css_id);
}

}  // namespace animation
}  // namespace lynx

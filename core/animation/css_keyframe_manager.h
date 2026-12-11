// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_ANIMATION_CSS_KEYFRAME_MANAGER_H_
#define CORE_ANIMATION_CSS_KEYFRAME_MANAGER_H_

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/fml/time/time_point.h"
#include "base/include/vector.h"
#include "core/animation/animation.h"
#include "core/animation/animation_backend_evaluator.h"
#include "core/animation/animation_delegate.h"
#include "core/animation/keyframe_effect.h"
#include "core/animation/keyframed_animation_curve.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/css_property_bitset.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/style/animation_data.h"
#include "gfx/animation/platform_animation.h"
#include "gfx/animation/timing_function.h"

namespace lynx {

namespace base {
class VSyncMonitor;
}

namespace tasm {
class Element;
class CSSKeyframesToken;
class CssMeasureContext;
}  // namespace tasm
namespace animation {

base::flex_optional<tasm::CSSValue> ConvertCanonicalComputedValueForAnimation(
    tasm::CSSPropertyID css_id, const starlight::CanonicalComputedValue& value,
    const tasm::CssMeasureContext& context);

const std::unordered_map<tasm::CSSPropertyID, starlight::AnimationPropertyType>&
GetPropertyIDToAnimationPropertyTypeMap();
const std::unordered_map<tasm::CSSPropertyID, starlight::AnimationPropertyType>&
GetPolymericPropertyIDToAnimationPropertyTypeMap(
    starlight::AnimationPropertyType polymeric_type);

// Check that is this property a animatable property for new animator.
bool IsAnimatableProperty(tasm::CSSPropertyID css_id);

struct AnimationSampleForNewPipeline {
  struct EventRecord {
    std::shared_ptr<Animation> animation;
    bool send_start_event{false};
    bool send_end_event{false};
    int iteration_events_due{0};
    gfx::AnimationEventTiming event_timing;
    bool send_cancel_event{false};
    fml::TimeDelta cancel_elapsed_time;
  };

  tasm::StyleMap property_overrides;
  tasm::CustomPropertiesMap custom_property_overrides;
  std::vector<tasm::CSSPropertyID> property_resets;
  std::vector<base::String> custom_property_resets;
  bool requires_base_style_rebuild{false};

  bool empty() const {
    return property_overrides.empty() && custom_property_overrides.empty() &&
           property_resets.empty() && custom_property_resets.empty() &&
           !requires_base_style_rebuild;
  }
};

using AnimationEventRecordsForNewPipeline =
    base::InlineVector<AnimationSampleForNewPipeline::EventRecord, 2>;

class CSSKeyframeManager : public AnimationDelegate {
 public:
  static const tasm::CssMeasureContext& GetLengthContext(
      tasm::Element* element);

  CSSKeyframeManager(tasm::Element* element);
  ~CSSKeyframeManager() = default;

  void AddAnimationDataAndPlay(
      base::Vector<starlight::AnimationData>& anim_data);

  void SetAnimationDataAndPlay(
      base::Vector<starlight::AnimationData>& anim_data);

  void InvalidateKeyframes(const base::String& name) {
    invalidated_keyframes_.insert(name);
  }
  void RestartUIKitAnimation(const base::String& name);
  bool InvalidatePlatformKeyframesForIterationEvents();

  void SyncAnimationDataForNewPipeline(
      base::Vector<starlight::AnimationData>& anim_data,
      bool force_rebuild = false,
      const tasm::StyleMap* new_base_resolved_styles = nullptr,
      const tasm::StyleMap* new_underlying_layout_only_styles = nullptr,
      const tasm::CustomPropertiesMap* new_base_custom_properties = nullptr,
      const starlight::ComputedCSSStyle* new_base_style = nullptr);

  void UpdateUnderlyingValue(tasm::CSSPropertyID id,
                             const tasm::CSSValue& value);

  void UpdateUnderlyingValueFromComputedStyle(
      tasm::CSSPropertyID id,
      const starlight::ComputedCSSStyle& computed_style);

  AnimationSampleForNewPipeline CollectAnimationUpdatesForNewPipeline(
      fml::TimePoint& time);

  void DropPendingPropertyRestore(tasm::CSSPropertyID id);

  AnimationEventRecordsForNewPipeline
  TakePendingAnimationEventsForNewPipeline();

  bool NeedsFutureTickForNewPipeline() const;
  bool HasRoutedKeyframes() const;
  void CancelRoutedKeyframes();
  bool PlatformKeyframeCanAffectProperty(tasm::CSSPropertyID property) const;
  void FilterCleanupProperties(tasm::CSSIDBitset& properties) const;
  bool CoreKeyframeInEffect(tasm::CSSPropertyID property) const;

  virtual void TickAllAnimation(fml::TimePoint& time);

  void RequestNextFrame(std::weak_ptr<Animation> ptr) override;

  void UpdateFinalStyleMap(const tasm::StyleMap& styles) override;

  void FlushAnimatedStyle() override;

  void NotifyClientAnimated(tasm::StyleMap& styles, tasm::CSSValue value,
                            tasm::CSSPropertyID css_id) override;
  void SetNeedsAnimationStyleRecalc(const base::String& name) override;

  KeyframeModel* ConstructModel(std::unique_ptr<AnimationCurve> curve,
                                AnimationCurve::CurveType type,
                                Animation* animation);
  bool SetKeyframeValue(
      const std::pair<tasm::CSSPropertyID, tasm::CSSValue>& css_value_pair);

  virtual const tasm::CSSKeyframesContent& GetKeyframesStyleMap(
      const base::String& animation_name);
  virtual const tasm::CSSKeyframesCustomPropertyContent&
  GetKeyframesCustomPropertyMap(const base::String& animation_name);

  static const tasm::CSSKeyframesContent& GetEmptyKeyframeMap();
  static const tasm::CSSKeyframesCustomPropertyContent&
  GetEmptyCustomPropertyKeyframeMap();

  static tasm::CSSValue GetDefaultValue(starlight::AnimationPropertyType type);

  void NotifyElementSizeUpdated();

  void NotifyUnitValuesUpdatedToAnimation(tasm::CSSValuePattern);

 protected:
  virtual bool ShouldKeepLegacyKeyframeStyle(tasm::CSSPropertyID property) {
    return false;
  }
  virtual Animation::Origin ResolveAnimationOrigin(
      const starlight::AnimationData& data) const;

  std::shared_ptr<Animation> CreateAnimation(
      starlight::AnimationData& data,
      const tasm::CustomPropertiesMap* base_custom_properties = nullptr,
      std::optional<Animation::Origin> origin = std::nullopt);

  void SetAnimationDataAndPlayInternal(
      base::Vector<starlight::AnimationData>& anim_data, bool force_rebuild,
      bool play_handles_initial_frame, bool use_new_pipeline_cleanup,
      const tasm::StyleMap* new_base_resolved_styles = nullptr,
      const tasm::StyleMap* new_underlying_layout_only_styles = nullptr,
      const tasm::CustomPropertiesMap* new_base_custom_properties = nullptr,
      const starlight::ComputedCSSStyle* new_base_style = nullptr);

  void QueueCancelEvent(const std::shared_ptr<Animation>& animation);

  void ClearAnimationEffects(
      const std::shared_ptr<Animation>& animation,
      const tasm::StyleMap* new_base_resolved_styles,
      const tasm::StyleMap* new_underlying_layout_only_styles);

  void PrepareAnimationRemoval(
      const std::shared_ptr<Animation>& animation,
      const tasm::StyleMap* new_base_resolved_styles,
      const tasm::StyleMap* new_underlying_layout_only_styles);

  void ClearPersistedFillStyle(const std::shared_ptr<Animation>& animation);

  void UpdateUnderlyingValuesFromComputedStyle(
      const starlight::ComputedCSSStyle& computed_style,
      const tasm::StyleMap* underlying_layout_only_styles);

  virtual gfx::AnimationKind GetAnimationKind() const {
    return gfx::AnimationKind::kKeyframe;
  }

  base::InlineVector<starlight::AnimationData, 1> animation_data_;
  // Retain pending names across paused flushes until effects are refreshed.
  base::LinearFlatSet<base::String> invalidated_keyframes_;
  // Keyframe animations stay in CSS declaration order, including retained ones.
  base::LinearFlatMap<base::String, std::shared_ptr<Animation>> animations_map_;
  // The collection of animations that no need to update states during the diff.
  base::LinearFlatMap<base::String, std::shared_ptr<Animation>>
      temp_keep_animations_map_;
  // The collection of animations that need to update states during the diff.
  base::LinearFlatMap<base::String, std::shared_ptr<Animation>>
      temp_active_animations_map_;
  tasm::StyleMap pending_property_overrides_;
  std::vector<tasm::CSSPropertyID> pending_property_resets_;
  std::vector<base::String> pending_custom_property_resets_;
  tasm::StyleMap persisted_property_fill_styles_;
  tasm::CustomPropertiesMap persisted_custom_property_fill_styles_;
  AnimationEventRecordsForNewPipeline pending_event_records_;

  struct PlatformAnimationState {
    gfx::AnimationId animation_id{0};
    uint32_t generation{1};
    gfx::TimingFunctionData platform_timing;
    TransitionRotation transition_rotation;
    // Empty after submission; later commands reuse the platform keyframes.
    base::Vector<gfx::PlatformAnimationProperty> properties;
    bool handed_off{false};
    bool use_uikit{false};
    bool restart{false};
    bool begin_from_current_state{false};
    // Only properties with implicit endpoints depend on these base values.
    tasm::StyleMap underlying_endpoint_values;
    std::shared_ptr<Animation> animation;

    void RetainIdentityFrom(const PlatformAnimationState& previous) {
      animation_id = previous.animation_id;
      generation = previous.generation;
      handed_off = previous.handed_off;
    }
  };

  using PlatformAnimationPtr = std::unique_ptr<PlatformAnimationState>;
  using PlatformAnimations = base::Vector<PlatformAnimationPtr>;
  PlatformAnimationPtr* FindPlatformAnimation(const base::String& name);

  struct AnimationBuildResult {
    std::shared_ptr<Animation> new_animator_animation;
    PlatformAnimationPtr platform_animation;
  };

  AnimationBuildResult BuildTransitionAnimation(
      starlight::AnimationData& data, bool allow_platform,
      const TransitionRotation* previous_rotation = nullptr);
  gfx::PlatformAnimationCommand& QueuePlatformAnimationCommands(
      PlatformAnimationState& animation,
      gfx::PlatformAnimationCommandType type);

 private:
  struct ParsedKeyframe {
    std::unique_ptr<gfx::Keyframe> keyframe;
    KeyframeCallbacks callbacks;
    // Platform evaluation needs a concrete snapshot for neutral endpoints.
    // New Animator keeps the original frame and samples live underlying values.
    std::unique_ptr<gfx::Keyframe> resolved_platform_endpoint;

    // Default-deleter pointers own heap objects. Callbacks refer to those
    // objects, never to this record, so base containers can relocate it intact.
    using TriviallyRelocatable = bool;

    const gfx::Keyframe* KeyframeForPlatform() const {
      return resolved_platform_endpoint ? resolved_platform_endpoint.get()
                                        : keyframe.get();
    }
  };

  struct ParsedPropertyKeyframes {
    AnimationCurve::CurveType curve_type{AnimationCurve::CurveType::UNSUPPORT};
    tasm::CSSPropertyID css_id{tasm::kPropertyStart};
    gfx::AnimationPropertyType gfx_property{gfx::AnimationPropertyType::kNone};
    base::Vector<ParsedKeyframe> keyframes;
    tasm::CSSValue underlying_value;
    bool has_dynamic_dependencies{false};

    // Vector owns heap storage and CSSValue supports relocation. Keep members
    // independent of this record's address when extending it.
    using TriviallyRelocatable = bool;
  };

  using ParsedPropertyMap =
      base::OrderedFlatMap<AnimationCurve::CurveType, ParsedPropertyKeyframes>;

  // Plan routing before allocating an Animation, effect, or curve/model.
  struct PreparedAnimation {
    PreparedAnimation(CSSKeyframeManager& manager,
                      starlight::AnimationData& data,
                      const tasm::CustomPropertiesMap* base_custom_properties,
                      const tasm::StyleMap* base_resolved_styles,
                      bool allow_platform);
    ParsedPropertyMap properties;
    tasm::CSSIDBitset property_ids;
    AnimationBackendResult backend;
    bool has_custom_property_keyframes{false};
    bool use_uikit{false};
  };

  AnimationBuildResult BuildPreparedAnimation(
      starlight::AnimationData& data, PreparedAnimation&& prepared,
      std::optional<Animation::Origin> origin);

  ParsedKeyframe CreateParsedKeyframe(
      AnimationCurve::CurveType type, double offset,
      std::unique_ptr<gfx::TimingFunction> timing_function,
      tasm::CSSPropertyID id, const tasm::CSSValue* value);
  std::unique_ptr<AnimationCurve> CreateCurve(AnimationCurve::CurveType type);
  void AddParsedPropertyToNewAnimator(ParsedPropertyKeyframes&& property,
                                      Animation* animation);
  ParsedPropertyMap ParseKeyframes(
      const base::String& animation_name,
      const tasm::CustomPropertiesMap* base_custom_properties);
  tasm::CSSValue ResolveUnderlyingValue(
      tasm::CSSPropertyID id, const tasm::StyleMap* base_resolved_styles,
      gfx::AnimationPropertyType type =
          gfx::AnimationPropertyType::kNone) const;
  bool HasPlatformEffect(tasm::CSSPropertyID property, bool uikit_only) const;
  AnimationBackendResult EvaluatePlatformSupport(
      const starlight::AnimationData& data, ParsedPropertyMap& properties,
      bool can_refresh_underlying_values);
  PlatformAnimationPtr CreatePlatformAnimationState(
      ParsedPropertyMap& properties, std::shared_ptr<Animation> logical);
  std::shared_ptr<base::VSyncMonitor> vsync_monitor_{nullptr};
  PlatformAnimations platform_animations_;
  bool transform_blocked_by_path_{false};
  gfx::AnimationId next_platform_animation_id_{1};
};

}  // namespace animation
}  // namespace lynx

#endif  // CORE_ANIMATION_CSS_KEYFRAME_MANAGER_H_

// Copyright (c) 2012 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/animation/keyframe_effect.h"

#include <algorithm>
#include <utility>

#include "base/include/log/logging.h"
#include "core/animation/animation.h"
#include "core/animation/animation_curve.h"
#include "core/animation/animation_trace_event_def.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"

namespace lynx {
namespace animation {

namespace {

bool ShouldPersistFillStyle(const starlight::AnimationData& data) {
  return data.fill_mode == starlight::AnimationFillModeType::kForwards ||
         data.fill_mode == starlight::AnimationFillModeType::kBoth;
}

gfx::AnimationTimingInput CreateCustomPropertyTimingInput(
    const Animation& animation, const gfx::AnimationData& data,
    gfx::TimingRunState run_state) {
  gfx::AnimationTimingInput input;
  input.animation_data = &data;
  input.duration = fml::TimeDelta::FromMilliseconds(data.duration);
  input.start_time = animation.start_time();
  input.pause_time = animation.pause_time();
  input.total_paused_duration = animation.total_paused_duration();
  input.is_paused = animation.GetState() == Animation::State::kPause &&
                    animation.pause_time() != fml::TimePoint::Min();
  input.run_state = run_state;
  return input;
}

}  // namespace

KeyframeEffect::KeyframeEffect()
    : gfx_effect_(lynx::gfx::KeyframeEffect::Create()),
      animation_delegate_(nullptr) {}

std::unique_ptr<KeyframeEffect> KeyframeEffect::Create() {
  return std::make_unique<KeyframeEffect>();
}

void KeyframeEffect::SetStartTime(fml::TimePoint& time,
                                  bool reset_effect_state) {
  gfx_effect_->SetStartTime(time);
  if (!reset_effect_state) {
    return;
  }
  custom_property_run_state_ = gfx::TimingRunState::STARTING;
  custom_property_current_iteration_count_ = 0;
}

void KeyframeEffect::SetPauseTime(fml::TimePoint& time) {
  gfx_effect_->SetPauseTime(time);
  custom_property_run_state_ = gfx::TimingRunState::PAUSED;
}

void KeyframeEffect::RestoreTiming(fml::TimePoint start_time,
                                   fml::TimePoint sample_time,
                                   gfx::KeyframeModel::RunState run_state) {
  // Priming styles during a handoff can advance the effect to RUNNING before
  // the first VSync. Preserve that state when rebasing its clock.
  if (run_state == gfx::KeyframeModel::STARTING) {
    const bool already_running =
        keyframe_models_.empty()
            ? custom_property_run_state_ == gfx::TimingRunState::RUNNING
            : keyframe_models_.front()->gfx_model_->GetRunState() ==
                  gfx::KeyframeModel::RUNNING;
    if (already_running) {
      run_state = gfx::KeyframeModel::RUNNING;
    }
  }
  for (auto& model : keyframe_models_) {
    model->gfx_model_->RestoreTiming(start_time, run_state);
    // Do not replay iterations that elapsed in the previous effect.
    model->gfx_model_->TrimTimeToCurrentIteration(
        sample_time, gfx_effect_->current_iteration_count_);
  }
  if (has_custom_property_keyframes_) {
    custom_property_run_state_ = static_cast<gfx::TimingRunState>(run_state);
    auto data = ToGfxAnimationData(*animation_->animation_data());
    auto trimmed = gfx::TrimTimeToCurrentIteration(
        CreateCustomPropertyTimingInput(*animation_, data,
                                        custom_property_run_state_),
        sample_time, 0);
    custom_property_current_iteration_count_ = trimmed.current_iteration_count;
  }
}

fml::TimeDelta KeyframeEffect::CurrentTime(fml::TimePoint sample_time) const {
  if (!keyframe_models_.empty()) {
    return keyframe_models_.front()
        ->gfx_model_->ConvertMonotonicTimeToLocalTime(sample_time);
  }
  const bool paused = animation_->GetState() == Animation::State::kPause &&
                      animation_->pause_time() != fml::TimePoint::Min();
  return (paused ? animation_->pause_time() : sample_time) -
         animation_->start_time() - animation_->total_paused_duration();
}

void KeyframeEffect::AddKeyframeModel(
    std::unique_ptr<KeyframeModel> keyframe_model) {
  if (!keyframe_model) {
    return;
  }
  gfx_effect_->AddKeyframeModel(keyframe_model->gfx_model_.get());
  keyframe_models_.push_back(std::move(keyframe_model));
}

gfx::KeyframeEffect::TickResult KeyframeEffect::TickKeyframeModel(
    fml::TimePoint monotonic_time, bool suppress_animation_events) {
  auto tick_result = gfx_effect_->Tick(monotonic_time);
  if (animation_ != nullptr && tick_result.active_time) {
    animation_->MaybeReportOverTime(*tick_result.active_time);
  }
  ApplyTickResult(tick_result, monotonic_time, suppress_animation_events);
  return tick_result;
}

void KeyframeEffect::SeekTo(fml::TimeDelta current_time,
                            fml::TimePoint reference_time, bool paused) {
  for (auto& keyframe_model : keyframe_models_) {
    if (!keyframe_model || !keyframe_model->gfx_model_) {
      continue;
    }
    auto* model = keyframe_model->gfx_model_.get();
    if (paused) {
      model->SetRunState(gfx::KeyframeModel::PAUSED, reference_time);
    } else if (model->GetRunState() == gfx::KeyframeModel::PAUSED) {
      model->SetRunState(gfx::KeyframeModel::RUNNING, reference_time);
    }
    auto model_start_time =
        reference_time - model->total_paused_duration() - current_time;
    model->set_start_time(model_start_time);
  }

  if (paused) {
    custom_property_run_state_ = gfx::TimingRunState::PAUSED;
  } else if (custom_property_run_state_ == gfx::TimingRunState::PAUSED) {
    custom_property_run_state_ = gfx::TimingRunState::RUNNING;
  }
}

KeyframeEffect::KeyframeSampleResult KeyframeEffect::SampleKeyframeModel(
    fml::TimePoint monotonic_time, bool events_only) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_EFFECT_SAMPLE_KEYFRAME_MODEL);
  KeyframeSampleResult result;
  auto tick_result = gfx_effect_->Tick(monotonic_time, events_only);
  if (keyframe_models_.empty() && has_custom_property_keyframes_ &&
      animation_ != nullptr) {
    auto gfx_animation_data = ToGfxAnimationData(*animation_->animation_data());
    const auto timing_input = CreateCustomPropertyTimingInput(
        *animation_, gfx_animation_data, custom_property_run_state_);
    const auto update = gfx::UpdateTimingState(timing_input, monotonic_time);
    custom_property_run_state_ = update.run_state;
    tick_result.start_event_due = update.start_event_due;
    tick_result.end_event_due = update.end_event_due;
    tick_result.event_timing.start_elapsed_time = update.start_elapsed_time;
    tick_result.event_timing.end_elapsed_time = update.end_elapsed_time;
    tick_result.has_finished_all =
        custom_property_run_state_ == gfx::TimingRunState::FINISHED;
    auto elapsed_time =
        events_only ? gfx::CalculateEventTime(timing_input, monotonic_time)
                    : gfx::CalculateActiveTime(timing_input, monotonic_time);
    if (elapsed_time != fml::TimeDelta::Min()) {
      tick_result.active_time = elapsed_time;
      const int old_iteration_count = custom_property_current_iteration_count_;
      auto trimmed = gfx::TrimTimeToCurrentIteration(
          timing_input, monotonic_time,
          custom_property_current_iteration_count_, events_only);
      custom_property_current_iteration_count_ =
          trimmed.current_iteration_count;
      if (gfx::ShouldSendIterationEvent(
              update, old_iteration_count,
              custom_property_current_iteration_count_)) {
        tick_result.iteration_events_due = 1;
        tick_result.event_timing.iteration_elapsed_time =
            timing_input.duration *
            static_cast<int64_t>(custom_property_current_iteration_count_);
      }
    }
  }
  if (animation_ != nullptr && tick_result.active_time) {
    animation_->MaybeReportOverTime(*tick_result.active_time);
  }
  result.styles.reserve(tick_result.samples.size());
  result.should_send_start_event = tick_result.start_event_due;
  result.should_send_end_event = tick_result.end_event_due;
  result.iteration_events_due = tick_result.iteration_events_due;
  result.event_timing = tick_result.event_timing;

  if (events_only) {
    return result;
  }

  ApplyTransitionStartBeforeDelay(tick_result, monotonic_time, result.styles);
  for (const auto& sample : tick_result.samples) {
    auto* curve = static_cast<AnimationCurve*>(sample.curve);
    if (curve == nullptr) {
      continue;
    }
    if (animation_delegate_) {
      fml::TimeDelta t = sample.trimmed_time;
      tasm::CSSValue value = curve->GetValue(t);
      animation_delegate_->NotifyClientAnimated(
          result.styles, value,
          static_cast<tasm::CSSPropertyID>(curve->Type()));
    }
  }

  const bool is_transition_effect =
      animation_ != nullptr && animation_->GetTransitionFlag();
  // A rebuilt finished effect must restore fill even when its end event has
  // already been sent. Fill depends on completion, not event delivery.
  if (!is_transition_effect && tick_result.has_finished_all) {
    for (const auto& keyframe_model : keyframe_models_) {
      if (!keyframe_model || !keyframe_model->is_finished() ||
          !keyframe_model->HasAnimationData()) {
        continue;
      }
      if (keyframe_model->ShouldPersistFillStyle()) {
        result.should_persist_fill_styles = true;
      } else {
        result.should_clear_fill_styles = true;
      }
    }
    if (has_custom_property_keyframes_ && animation_ != nullptr &&
        animation_->animation_data() != nullptr) {
      if (ShouldPersistFillStyle(*animation_->animation_data())) {
        result.should_persist_fill_styles = true;
      } else {
        result.should_clear_fill_styles = true;
      }
    }
  }

  return result;
}

bool KeyframeEffect::HasFinishedAll() const {
  return gfx_effect_->HasFinishedAll();
}

void KeyframeEffect::ApplyTransitionStartBeforeDelay(
    const gfx::KeyframeEffect::TickResult& tick_result,
    fml::TimePoint monotonic_time, tasm::StyleMap& styles) {
  // Preserve a transferred transition's start value until its easing begins.
  if (LYNX_HAS_PLATFORM_ANIMATION_BACKEND && transition_start_before_delay_ &&
      tick_result.samples.empty() && animation_delegate_ &&
      CurrentTime(monotonic_time) < fml::TimeDelta::FromMilliseconds(
                                        animation_->animation_data()->delay)) {
    animation_delegate_->NotifyClientAnimated(
        styles, transition_start_before_delay_->value,
        transition_start_before_delay_->property);
  }
}

void KeyframeEffect::ApplyTickResult(
    const lynx::gfx::KeyframeEffect::TickResult& tick_result,
    fml::TimePoint monotonic_time, bool suppress_animation_events) {
  tasm::StyleMap style_map;
  bool should_persist_fill_styles = false;
  bool should_clear_fill_styles = false;
  const bool is_transition_effect =
      animation_ != nullptr && animation_->GetTransitionFlag();
  style_map.reserve(keyframe_models_.size());

  if (animation_ != nullptr && !suppress_animation_events &&
      tick_result.iteration_events_due > 0) {
    animation_->SendIterationEvent(
        tick_result.event_timing.iteration_elapsed_time);
  }

  ApplyTransitionStartBeforeDelay(tick_result, monotonic_time, style_map);
  for (const auto& sample : tick_result.samples) {
    auto* curve = static_cast<AnimationCurve*>(sample.curve);
    if (curve == nullptr) {
      continue;
    }
    if (animation_delegate_) {
      fml::TimeDelta t = sample.trimmed_time;
      tasm::CSSValue value = curve->GetValue(t);
      animation_delegate_->NotifyClientAnimated(
          style_map, value, static_cast<tasm::CSSPropertyID>(curve->Type()));
    }
  }

  if (!is_transition_effect && tick_result.has_finished_all) {
    for (const auto& keyframe_model : keyframe_models_) {
      if (!keyframe_model || !keyframe_model->is_finished() ||
          !keyframe_model->HasAnimationData()) {
        continue;
      }
      if (keyframe_model->ShouldPersistFillStyle()) {
        should_persist_fill_styles = true;
      } else {
        should_clear_fill_styles = true;
      }
    }
  }

  if (animation_delegate_ != nullptr && !style_map.empty()) {
    animation_delegate_->UpdateFinalStyleMap(style_map);
  }
  if (!is_transition_effect && should_persist_fill_styles &&
      element_ != nullptr && !style_map.empty()) {
    element_->PersistAnimationFillStyles(style_map);
  }
  if (!is_transition_effect && should_clear_fill_styles &&
      element_ != nullptr && animation_ != nullptr) {
    for (const auto& id : animation_->GetRawStyleSet()) {
      element_->ClearPersistedAnimationFillStyle(id);
    }
  }

  if (animation_ && !suppress_animation_events) {
    if (tick_result.start_event_due) {
      animation_->SendStartEvent(tick_result.event_timing.start_elapsed_time);
      LOGI("Lynx Animation play, name is: " << animation_->name().str());
    }
    if (tick_result.end_event_due) {
      animation_->SendEndEvent(tick_result.event_timing.end_elapsed_time);
      LOGI("Lynx Animation end, name is: " << animation_->name().str());
    }
  }
}

void KeyframeEffect::ClearEffectIfOutOfEffect(fml::TimePoint& monotonic_time) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_EFFECT_CLEAR_IF_OUT_OF_EFFECT);
  KeyframeModel* first_model = nullptr;
  for (const auto& keyframe_model : keyframe_models_) {
    if (keyframe_model) {
      first_model = keyframe_model.get();
      break;
    }
  }
  if (first_model == nullptr) {
    return;
  }
  DCHECK(gfx_effect_->HasFinishedAll());
  if (!first_model->InEffect(monotonic_time)) {
    ClearEffect();
  }
}

bool KeyframeEffect::CheckHasFinished(fml::TimePoint& monotonic_time,
                                      bool clear_effect) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_EFFECT_CHECK_HAS_FINISHED);
  if (!keyframe_models_.empty()) {
    const bool has_finished_all = gfx_effect_->HasFinishedAll();
    if (has_finished_all && clear_effect) {
      ClearEffectIfOutOfEffect(monotonic_time);
    }
    return has_finished_all;
  }
  if (has_custom_property_keyframes_ && animation_ != nullptr) {
    auto gfx_animation_data = ToGfxAnimationData(*animation_->animation_data());
    auto timing_input = CreateCustomPropertyTimingInput(
        *animation_, gfx_animation_data, custom_property_run_state_);
    return gfx::CalculatePhase(timing_input, monotonic_time) ==
           gfx::TimingPhase::AFTER;
  }
  return true;
}

void KeyframeEffect::ClearEffect() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, KEYFRAME_EFFECT_CLEAR_EFFECT);
  if (animation_delegate_) {
    animation_delegate_->SetNeedsAnimationStyleRecalc(animation_->name());
  }
}

KeyframeModel* KeyframeEffect::GetKeyframeModelByCurveType(
    AnimationCurve::CurveType type) {
  for (auto& keyframe_model : keyframe_models_) {
    if (keyframe_model->animation_curve()->Type() == type) {
      return keyframe_model.get();
    }
  }
  return nullptr;
}

void KeyframeEffect::UpdateAnimationData(starlight::AnimationData* data) {
  for (auto& keyframe_model : keyframe_models_) {
    if (keyframe_model) {
      keyframe_model->UpdateAnimationData(data);
    }
  }
}

void KeyframeEffect::EnsureFromAndToKeyframe() {
  gfx_effect_->EnsureFromAndToKeyframe();
}

void KeyframeEffect::NotifyElementSizeUpdated() {
  for (auto& keyframe_model : keyframe_models_) {
    if (keyframe_model) {
      keyframe_model->NotifyElementSizeUpdated();
    }
  }
}

void KeyframeEffect::NotifyUnitValuesUpdated(tasm::CSSValuePattern type) {
  for (auto& keyframe_model : keyframe_models_) {
    if (keyframe_model) {
      keyframe_model->NotifyUnitValuesUpdated(type);
    }
  }
}

void KeyframeEffect::SampleCustomPropertyKeyframes(
    fml::TimePoint monotonic_time,
    const tasm::CSSKeyframesCustomPropertyContent& keyframes,
    tasm::CustomPropertiesMap& out_styles) const {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              KEYFRAME_EFFECT_SAMPLE_CUSTOM_PROPERTY_KEYFRAMES);
  if (animation_ == nullptr || keyframes.empty()) {
    return;
  }
  auto gfx_animation_data = ToGfxAnimationData(*animation_->animation_data());
  auto timing_input = CreateCustomPropertyTimingInput(
      *animation_, gfx_animation_data, custom_property_run_state_);
  if (gfx::CalculateActiveTime(timing_input, monotonic_time) ==
      fml::TimeDelta::Min()) {
    return;
  }
  const auto duration =
      fml::TimeDelta::FromMilliseconds(gfx_animation_data.duration);
  double progress = 1.0;
  if (duration > fml::TimeDelta()) {
    auto trimmed = gfx::TrimTimeToCurrentIteration(
        timing_input, monotonic_time, custom_property_current_iteration_count_);
    progress = std::clamp(
        trimmed.time.ToMillisecondsF() / duration.ToMillisecondsF(), 0.0, 1.0);
  }
  const std::shared_ptr<tasm::CustomPropertiesMap>* selected = nullptr;
  for (const auto& [offset, styles] : keyframes) {
    if (offset <= progress && styles != nullptr) {
      selected = &styles;
    }
  }
  if (selected == nullptr || *selected == nullptr) {
    return;
  }
  for (const auto& [key, value] : **selected) {
    out_styles.insert_or_assign(key, value);
  }
}

}  // namespace animation
}  // namespace lynx

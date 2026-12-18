// Copyright 2012 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/animation/animation.h"

#include <math.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>

#include "base/include/log/logging.h"
#include "base/trace/native/trace_event.h"
#include "core/animation/animation_trace_event_def.h"
#include "core/animation/constants.h"
#include "core/base/lynx_trace_categories.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/services/event_report/event_tracker.h"

namespace {

constexpr int64_t kThirtyMinutesInSeconds = 1800;

// Allocates nonzero Animation ids that are not reused during the process
// lifetime, including across page and Element lifecycles.
std::atomic<int64_t> g_next_animation_id{1};

}  // namespace

namespace lynx {
namespace animation {
namespace {

// Scale only real VSync intervals. Style-only samples reuse local time.
fml::TimePoint PlaybackFrameTime(const Animation& animation,
                                 fml::TimePoint time) {
  if (!animation.playback() ||
      time == Animation::GetAnimationDummyStartTime() ||
      time == fml::TimePoint::Min()) {
    return time;
  }
  return animation.playback()->ScaleFrameTime(time);
}

void SuppressSampleSideEffects(KeyframeEffect::KeyframeSampleResult& result) {
  result.should_send_start_event = false;
  result.should_send_end_event = false;
  result.iteration_events_due = 0;
  result.should_persist_fill_styles = false;
  result.should_clear_fill_styles = false;
}

void SuppressSampleEvents(KeyframeEffect::KeyframeSampleResult& result) {
  result.should_send_start_event = false;
  result.should_send_end_event = false;
  result.iteration_events_due = 0;
}

}  // namespace

Animation::Animation(const base::String& name)
    : name_(name),
      id_(g_next_animation_id.fetch_add(1, std::memory_order_relaxed)),
      keyframe_effect_(nullptr) {}

fml::TimeDelta Animation::GetCurrentTime() const {
  return GetCurrentTimeAt(fml::TimePoint::Now());
}

fml::TimeDelta Animation::GetCurrentTimeAt(
    fml::TimePoint reference_time) const {
  // Once created, the shared clock is used by either backend. Animations that
  // never needed shared playback use the local timing fields below.
  if (playback_) {
    return playback_->CurrentTime(reference_time);
  }
  if (start_time_ == fml::TimePoint::Min() ||
      start_time_ == GetAnimationDummyStartTime() ||
      current_run_start_system_time_ == fml::TimePoint::Min() ||
      reference_time == fml::TimePoint::Min()) {
    return fml::TimeDelta::Zero();
  }
  if (state_ == State::kPause || state_ == State::kStop) {
    return current_time_at_pause_;
  }
  fml::TimeDelta elapsed = current_time_at_pause_ +
                           (reference_time - current_run_start_system_time_);
  return elapsed < fml::TimeDelta::Zero() ? fml::TimeDelta::Zero() : elapsed;
}

void Animation::SeekTo(fml::TimeDelta current_time,
                       fml::TimePoint reference_time) {
  if (!keyframe_effect_ || reference_time == fml::TimePoint::Min()) {
    return;
  }

  const bool keep_paused = state_ == State::kPause;
  if (state_ == State::kIdle || state_ == State::kStop) {
    // CDP follows Chromium's behavior: seeking an animation that is not
    // paused makes it playable again. The requested time is installed below,
    // so none of the old pause bookkeeping is needed.
    ResetPauseTiming();
    ClearSampleHistory();
    state_ = State::kPlay;
  } else {
    InvalidateSampleCache();
  }

  current_time_at_pause_ = current_time;
  suppress_next_sample_events_ = true;
  if (playback_) {
    playback_->SetPaused(keep_paused, reference_time);
    playback_->SetCurrentTime(current_time, reference_time);
    if (playback_->UsesFrameTime()) {
      // Hold the seek position until a VSync can rebase the effect. A style
      // resolve in between may sample it without consuming the pending rebase.
      pending_run_state_ =
          current_time < fml::TimeDelta::FromMilliseconds(animation_data_.delay)
              ? gfx::KeyframeModel::STARTING
              : gfx::KeyframeModel::RUNNING;
      RequestNextFrame();
      return;
    }
  }

  if (keep_paused) {
    // Move the hold point to this request's reference time. The start time is
    // shifted by the same amount below, so currentTime remains the requested
    // value without counting time spent paused.
    pause_time_ = reference_time;
    was_paused_ = true;
  } else if (was_paused_ && pause_time_ != fml::TimePoint::Min()) {
    // A resume may not have reached its first normal sample yet. Account for
    // that pending paused interval before installing a new running timeline.
    total_paused_duration_ =
        total_paused_duration_ + (reference_time - pause_time_);
    was_paused_ = false;
  }

  start_time_ = reference_time - total_paused_duration_ - current_time;
  // Keep the Inspector's independent monotonic timeline aligned with the seek.
  current_run_start_system_time_ = reference_time;
  keyframe_effect_->SeekTo(current_time, reference_time, keep_paused);
  // The explicit seek replaces any pending effect timing transfer.
  pending_run_state_.reset();
  RequestNextFrame();
}

void Animation::SetPaused(bool paused, fml::TimePoint reference_time) {
  if (!keyframe_effect_ || reference_time == fml::TimePoint::Min() ||
      paused == (state_ == State::kPause)) {
    return;
  }

  if (playback_ && playback_->UsesFrameTime()) {
    state_ = paused ? State::kPause : State::kPlay;
    SeekTo(current_time_at_pause_, reference_time);
    NotifyInspectorUpdated();
    return;
  }
  RebaseEffectTiming(reference_time);
  const auto current_time = GetCurrentTimeAt(reference_time);
  const bool has_real_start_time = start_time_ != fml::TimePoint::Min() &&
                                   start_time_ != GetAnimationDummyStartTime();
  InvalidateSampleCache();

  if (paused) {
    current_time_at_pause_ = current_time;
    state_ = State::kPause;
    if (has_real_start_time) {
      pause_time_ = reference_time;
      was_paused_ = true;
      keyframe_effect_->SeekTo(current_time, reference_time, true);
    }
  } else {
    state_ = State::kPlay;
    if (has_real_start_time) {
      current_run_start_system_time_ = reference_time;
    }
    if (was_paused_ && pause_time_ != fml::TimePoint::Min()) {
      if (reference_time > pause_time_) {
        total_paused_duration_ =
            total_paused_duration_ + (reference_time - pause_time_);
      }
      was_paused_ = false;
      start_time_ = reference_time - total_paused_duration_ - current_time;
      keyframe_effect_->SeekTo(current_time, reference_time, false);
    }
  }

  if (playback_) {
    playback_->SetPaused(paused, reference_time);
  }

  // Inspector controls operate on the real Lynx animation rather than a
  // Chromium-style clone. Do not turn the timing discontinuity into page
  // animation lifecycle events on the next sample.
  suppress_next_sample_events_ = true;
  RequestNextFrame();
  NotifyInspectorUpdated();
}

void Animation::Play(bool play_handles_initial_frame) {
  if (state_ == State::kPlay) {
    if (pending_run_state_ && play_handles_initial_frame) {
      ApplyInitialFrame();
    }
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_PLAY);
  LOGI("Lynx Animation start, name is: " << name_.str());
  State temp_state = state_;
  if (playback_) {
    playback_->SetPaused(false);
  }
  if (!playback_ &&
      (temp_state == State::kIdle || temp_state == State::kStop)) {
    ResetPauseTiming();
    current_run_start_system_time_ = fml::TimePoint::Min();
    ClearSampleHistory();
  } else {
    // Resume keeps the last valid sample history, but drops same-timestamp
    // cache.
    InvalidateSampleCache();
  }
  if (temp_state == State::kPause &&
      current_run_start_system_time_ != fml::TimePoint::Min()) {
    current_run_start_system_time_ = fml::TimePoint::Now();
  }
  // Since `DoFrame` may reads and modifies state_, the change of state_ must be
  // completed before DoFrame is executed.
  state_ = State::kPlay;
  if (temp_state == State::kPause) {
    NotifyInspectorUpdated();
  }
  // The kIdle flag indicates that the animation has just been created and has
  // never been ticked before. Here we need to use dummy time to tick the
  // animation to ensure the style is correct.

  // This is a tricky code used to solve the UI flickering issue in some cases
  // on iOS. The root cause is that the operation of destroying an old animator
  // and ticking a newly created animator are not within the same UI operation,
  // causing them to take effect in different frames, resulting in flickering.
  // To solve this problem, these two operations need to occur within the same
  // UI operation. A tricky approach is used here, which involves using a dummy
  // time to actively tick the newly created animator. The more reasonable
  // approach is to delay the destruction of the old animator until the next
  // vsync, and then simultaneously perform the operations of destroying the old
  // animator and ticking the newly created animator on the next vsync.

  // TODO(WUJINTIAN): Remove these tricky code and defer the destruction of the
  // animator to the next vsync to solve the aforementioned problem.
  if (temp_state == State::kIdle && play_handles_initial_frame) {
    ApplyInitialFrame();
  } else if (play_handles_initial_frame || temp_state != State::kIdle) {
    RequestNextFrame();
  } else {
    // kIdle with external initial-frame handling is used by the new styling
    // pipeline. It samples in the current style pass and schedules later ticks
    // from the outer pipeline after checking for running animations.
  }
}

void Animation::Pause(bool pause_handles_initial_frame) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_PAUSE);
  LOGI("Lynx Animation pause, name is: " << name_.str());
  if (state_ == State::kPause) {
    if (pending_run_state_ && pause_handles_initial_frame) {
      ApplyInitialFrame();
    }
    return;
  }
  current_time_at_pause_ = GetCurrentTime();
  if (playback_) {
    playback_->SetPaused(true);
  }
  InvalidateSampleCache();
  state_ = State::kPause;
  NotifyInspectorUpdated();
}

void Animation::Stop() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_STOP);
  if (playback_) {
    playback_->SetPaused(true);
  }
  current_time_at_pause_ = GetCurrentTime();
  ClearSampleHistory();
  state_ = State::kStop;
  NotifyInspectorUpdated();
}

void Animation::Destroy(bool need_clear_effect) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_DESTORY);
  if (playback_) {
    playback_->SetPaused(true);
  }
  current_time_at_pause_ = GetCurrentTime();
  const auto elapsed_time = ElapsedTimeAtCancel(current_time_at_pause_);
  ClearSampleHistory();
  ClearTransitionPreviousEndValue();
  if (need_clear_effect && keyframe_effect_) {
    keyframe_effect_->ClearEffect();
  }
  if (state_ == State::kPlay || state_ == State::kPause) {
    SendCancelEvent(elapsed_time);
    LOGI("Lynx Animation cancel, name is: " << name_.str());
  }
  // The animation is being canceled/replaced/destroyed; always notify the
  // Inspector so its registry record is removed, regardless of prior state.
  NotifyInspectorCanceled();
  state_ = State::kStop;
  if (animation_delegate_) {
    animation_delegate_->FlushAnimatedStyle();
  }
}

fml::TimeDelta Animation::ElapsedTimeAtCancel(
    fml::TimeDelta current_time) const {
  const auto data = ToGfxAnimationData(animation_data_);
  gfx::AnimationTimingInput timing;
  timing.animation_data = &data;
  timing.duration = fml::TimeDelta::FromMilliseconds(data.duration);
  return gfx::CalculateEventTime(timing, current_time);
}

void Animation::CreateEventAndSend(const base::String& event,
                                   double elapsed_seconds) {
  if (element_->event_map().find(event) == element_->event_map().end() &&
      element_->lepus_event_map().find(event) ==
          element_->lepus_event_map().end() &&
      element_->global_bind_event_map().find(event) ==
          element_->global_bind_event_map().end()) {
    return;
  }
  auto dict = lepus::Dictionary::Create();
  BASE_STATIC_STRING_DECL(kNewAnimator, "new_animator");
  BASE_STATIC_STRING_DECL(kAnimationType, "animation_type");
  BASE_STATIC_STRING_DECL(kAnimationName, "animation_name");
  BASE_STATIC_STRING_DECL(kElapsedTime, "elapsedTime");
  dict->SetValue(kNewAnimator, true);
  dict->SetValue(kAnimationType,
                 is_transition_ ? BASE_STATIC_STRING(kTransitionAnimationName)
                                : BASE_STATIC_STRING(kKeyframeAnimationName));
  dict->SetValue(kAnimationName, this->get_animation_data().name);
  dict->SetValue(kElapsedTime, elapsed_seconds);
  element_->element_manager()->SendAnimationEvent(
      event.str(), element_->impl_id(), lepus::Value(std::move(dict)));
}

void Animation::SetKeyframeEffect(
    std::unique_ptr<KeyframeEffect> keyframe_effect) {
  keyframe_effect->SetAnimation(this);
  need_report_over_time_ = true;
  keyframe_effect_ = std::move(keyframe_effect);
}

void Animation::InitializeSampleTiming(fml::TimePoint frame_time) {
  // A resumed transition is already rebased by RebaseEffectTiming. Its
  // first frame and local time can legitimately yield a zero start time.
  if (playback_ && playback_->UsesFrameTime()) {
    return;
  }
  // Replace dummy time without resetting effect state.
  if (start_time_ == fml::TimePoint::Min() ||
      start_time_ == GetAnimationDummyStartTime()) {
    const bool reset_effect_state = start_time_ == fml::TimePoint::Min();
    start_time_ = frame_time;
    keyframe_effect_->SetStartTime(frame_time, reset_effect_state);
    NotifyInspectorStarted(frame_time);
  }
  if (state_ == State::kPlay && frame_time != GetAnimationDummyStartTime() &&
      current_run_start_system_time_ == fml::TimePoint::Min()) {
    current_run_start_system_time_ = fml::TimePoint::Now();
  }
}

bool Animation::Tick(fml::TimePoint& time) {
  if (!keyframe_effect_) {
    return true;
  }
  RebaseEffectTiming(time);
  InitializeSampleTiming(time);
  auto tick_result =
      keyframe_effect_->TickKeyframeModel(time, suppress_next_sample_events_);
  suppress_next_sample_events_ = false;
  RecordSampleTime(time);
  return tick_result.has_finished_all;
}

void Animation::MaybeReportOverTime(fml::TimeDelta active_time) {
  if (!need_report_over_time_ ||
      active_time.ToSeconds() <= kThirtyMinutesInSeconds) {
    return;
  }
  need_report_over_time_ = false;
  ReportAnimationOverTime();
}

void Animation::ReportAnimationOverTime() {
  if (!tasm::LynxEnv::GetInstance().EnableAnimationInfoReport()) {
    return;
  }
  tasm::report::EventTracker::OnEvent([css_animation_name =
                                           animation_data_.name.str()](
                                          tasm::report::MoveOnlyEvent& event) {
    event.SetName("lynxsdk_animation_report_event");
    event.SetProps("report_event_type", "css_animation_time_out_30_minutes");
    event.SetProps("css_animation_name", css_animation_name);
    event.SetProps("total_duration_seconds", kThirtyMinutesInSeconds);
  });
}

void Animation::BindDelegate(AnimationDelegate* target) {
  animation_delegate_ = target;
}

void Animation::RequestNextFrame() {
  if (platform_execution_) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_REQUEST_NEXT_FRAME);
  if (animation_delegate_) {
    animation_delegate_->RequestNextFrame(
        std::weak_ptr<Animation>(shared_from_this()));
  }
}

void Animation::DoFrame(fml::TimePoint& time) {
  if (platform_execution_) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANIMATION_DOFRAME,
              [this](lynx::perfetto::EventContext ctx) {
                auto* curveTypeInfo = ctx.event()->add_debug_annotations();
                curveTypeInfo->set_name("animationName");
                curveTypeInfo->set_string_value(name_.str());
              });
  auto frame_time = PlaybackFrameTime(*this, time);
  if (frame_time != fml::TimePoint::Min()) {
    if (Tick(frame_time)) {
      // Seeking a paused animation to its end must not resume it on the next
      // seek. Keep fill cleanup independent of the playback state.
      if (state_ != State::kPause) {
        Stop();
      }
      if (keyframe_effect_) {
        keyframe_effect_->ClearEffectIfOutOfEffect(frame_time);
      }
      ClearTransitionPreviousEndValue();
    }

    if (state_ == State::kPlay) {
      RequestNextFrame();
    } else if (state_ == State::kPause) {
      keyframe_effect_->SetPauseTime(frame_time);
    }
  }
}

bool Animation::HasIterationEvent() const {
  const auto& event = BASE_STATIC_STRING(kKeyframeIterationEventName);
  return !is_transition_ && element_ &&
         (element_->event_map().count(event) ||
          element_->lepus_event_map().count(event) ||
          element_->global_bind_event_map().count(event));
}

fml::TimePoint Animation::ResolveStyleSampleTime(
    fml::TimePoint frame_time) const {
  if (frame_time != GetAnimationDummyStartTime() ||
      (state_ != State::kPlay && !pending_final_sample_) ||
      pending_run_state_ || start_time_ == fml::TimePoint::Min() ||
      (start_time_ == GetAnimationDummyStartTime() &&
       !(playback_ && playback_->UsesFrameTime()))) {
    return frame_time;
  }
  // A style resolve has no new frame time. Preserve the latest timeline
  // position, including seeks and event-only samples, in the sampler's
  // own clock domain. A pending resume stays at its hold point until VSync.
  if (was_paused_ && pause_time_ != fml::TimePoint::Min()) {
    return pause_time_;
  }
  return start_time_ + total_paused_duration_ + current_time_at_pause_;
}

KeyframeEffect::KeyframeSampleResult Animation::SampleAt(fml::TimePoint& time,
                                                         bool events_only) {
  KeyframeEffect::KeyframeSampleResult result;
  // Invalid time and missing effect produce no sampled style changes.
  if (time == fml::TimePoint::Min() || !keyframe_effect_ ||
      platform_execution_) {
    return result;
  }
  auto frame_time = PlaybackFrameTime(*this, time);
  auto sample_time = ResolveStyleSampleTime(frame_time);
  RebaseEffectTiming(sample_time);
  if (state_ == State::kStop && !pending_final_sample_) {
    // A just-finished animation may be sampled repeatedly at the same timestamp
    // in one pipeline pass. Keep style output stable, but do not replay events
    // or fill side effects.
    if (has_cached_sample_ && cached_sample_time_ == sample_time) {
      result = cached_sample_result_;
      SuppressSampleSideEffects(result);
    }
    return result;
  }

  if (state_ == State::kPause && frame_time == GetAnimationDummyStartTime() &&
      !has_last_sample_ && !pending_run_state_ &&
      (!was_paused_ || pause_time_ == fml::TimePoint::Min())) {
    // Dummy time is only a style recalculation placeholder. Without a previous
    // real sample or an explicit hold point, it must not initialize pause
    // timing or advance timeline state.
    return result;
  }

  // Anchor a pause taken during dummy priming to the first real frame.
  // Rebase both timing layers before either accounts for a resumed interval.
  if (was_paused_ && pause_time_ == GetAnimationDummyStartTime() &&
      start_time_ == GetAnimationDummyStartTime() &&
      frame_time != GetAnimationDummyStartTime()) {
    pause_time_ = frame_time;
    keyframe_effect_->SetPauseTime(pause_time_);
  }

  // Resume from pause by excluding the paused interval from active time.
  if (state_ == State::kPlay && was_paused_ &&
      frame_time != GetAnimationDummyStartTime()) {
    total_paused_duration_ =
        total_paused_duration_ + (frame_time - pause_time_);
    was_paused_ = false;
  }

  InitializeSampleTiming(sample_time);

  // Resolve the timestamp that should be sampled. Paused animations keep
  // sampling at pause_time_ so repeated resolves return a frozen style.
  bool suppress_paused_dummy_side_effects = false;
  if (state_ == State::kPause) {
    // The new styling pipeline may resolve a paused animation with dummy time
    // during style recalculation. Reuse the last real sample instead of letting
    // dummy time move the timeline or replay one-shot effects.
    if (frame_time == GetAnimationDummyStartTime() && has_last_sample_) {
      // SeekTo/SetPaused may have installed a newer hold point. Only use
      // sample history when pause timing has not been established yet.
      if (!was_paused_ || pause_time_ == fml::TimePoint::Min()) {
        pause_time_ = last_sample_time_;
      }
      was_paused_ = true;
      keyframe_effect_->SetPauseTime(pause_time_);
      if (has_cached_sample_) {
        result = last_sample_result_;
        SuppressSampleSideEffects(result);
        cached_sample_time_ = pause_time_;
        cached_sample_result_ = result;
        return result;
      }
      suppress_paused_dummy_side_effects = true;
    }
    if (!was_paused_ || pause_time_ == fml::TimePoint::Min()) {
      pause_time_ = frame_time;
      was_paused_ = true;
    }
    sample_time = pause_time_;
    keyframe_effect_->SetPauseTime(sample_time);
  }

  if (has_cached_sample_ && cached_sample_time_ == sample_time) {
    // Repeated sampling at the same timestamp must not advance timeline state
    // or re-emit one-shot events. Reuse the sampled styles but clear event
    // and fill side-effect bits.
    if (!events_only) {
      result = cached_sample_result_;
      SuppressSampleSideEffects(result);
    }
    return result;
  }

  // Perform a fresh sample. The result is saved for repeated sampling at this
  // timestamp and, while history is kept, for future paused dummy-time
  // resolves.
  result = keyframe_effect_->SampleKeyframeModel(sample_time, events_only);
  if (suppress_next_sample_events_) {
    SuppressSampleEvents(result);
    suppress_next_sample_events_ = false;
  }
  if (frame_time != GetAnimationDummyStartTime()) {
    RecordSampleTime(sample_time);
  }
  if (!events_only) {
    has_last_sample_ = true;
    last_sample_time_ = sample_time;
    last_sample_result_ = result;
  }
  if (suppress_paused_dummy_side_effects) {
    SuppressSampleSideEffects(result);
  }

  // A dummy resolve must also leave a pending resume paused in the effect,
  // so its models exclude the paused interval on the next real frame.
  if (state_ == State::kPause ||
      (was_paused_ && frame_time == GetAnimationDummyStartTime())) {
    keyframe_effect_->SetPauseTime(pause_time_);
  } else if (keyframe_effect_->CheckHasFinished(sample_time, false)) {
    Stop();
    ClearTransitionPreviousEndValue();
  }

  // Event-only completion still needs one normal sample for fill styles.
  pending_final_sample_ = events_only && state_ == State::kStop;
  if (!events_only) {
    has_cached_sample_ = true;
    cached_sample_time_ = sample_time;
    cached_sample_result_ = result;
  }
  return result;
}

void Animation::UpdateAnimationData(starlight::AnimationData& data) {
  InvalidateSampleCache();
  animation_data_ = data;
  if (keyframe_effect_) {
    keyframe_effect_->UpdateAnimationData(&animation_data_);
  }
}

void Animation::EnsurePlaybackState() {
  if (!playback_) {
    playback_ = fml::MakeRefCounted<gfx::AnimationPlaybackState>(
        GetCurrentTime(),
        state_ == State::kPause || state_ == State::kStop ||
            (state_ == State::kIdle &&
             animation_data_.play_state ==
                 starlight::AnimationPlayStateType::kPaused),
        event_state_);
  }
}

void Animation::ApplyInitialFrame() {
  DoFrame(GetAnimationDummyStartTime());
  if (animation_delegate_) {
    animation_delegate_->FlushAnimatedStyle();
  }
}

void Animation::UpdatePlaybackState() {
  EnsurePlaybackState();
  const bool paused =
      animation_data_.play_state == starlight::AnimationPlayStateType::kPaused;
  playback_->SetPaused(paused);
  state_ = paused ? State::kPause : State::kPlay;
}

void Animation::SetPlatformExecution(bool platform) {
  EnsurePlaybackState();
  if (platform_execution_ != platform) {
    executor_ = playback_->ChangeExecutor();
    platform_execution_ = platform;
    if (platform) {
      keyframe_effect_.reset();
    }
  }
}

void Animation::ReplaceEffectFrom(Animation& replacement) {
  EnsurePlaybackState();
  // Native start notifications can precede the active interval. For forward
  // playback, max(delay, 0) detects that old before-delay phase; event_state
  // tracks completion.
  const auto delay =
      fml::TimeDelta::FromMilliseconds(std::max(animation_data_.delay, 0L));
  const auto event_state = playback_->event_state();
  current_time_at_pause_ = playback_->CurrentTime();
  if (current_time_at_pause_ < delay ||
      event_state == gfx::AnimationPlaybackState::EventState::kNotStarted) {
    pending_run_state_ = gfx::KeyframeModel::STARTING;
  } else if (event_state ==
             gfx::AnimationPlaybackState::EventState::kFinished) {
    pending_run_state_ = gfx::KeyframeModel::FINISHED;
  } else {
    pending_run_state_ = gfx::KeyframeModel::RUNNING;
  }
  SetKeyframeEffect(std::move(replacement.keyframe_effect_));
  raw_style_set_.swap(replacement.raw_style_set_);
  raw_custom_property_set_.swap(replacement.raw_custom_property_set_);
  UpdateAnimationData(replacement.animation_data_);
  SetPlatformExecution(false);
  UpdatePlaybackState();
  ClearSampleHistory();
  NotifyInspectorUpdated();
}

void Animation::RebaseEffectTiming(fml::TimePoint frame_time) {
  if (!pending_run_state_) {
    return;
  }
  // VSync timestamps and the UI clock can have different epochs. Transfer
  // elapsed time, then establish a start time in the new sampler's epoch.
  const auto position = playback_->UsesFrameTime() ? current_time_at_pause_
                                                   : playback_->CurrentTime();
  start_time_ = frame_time - position;
  pause_time_ = fml::TimePoint::Min();
  total_paused_duration_ = fml::TimeDelta::Zero();
  was_paused_ = false;
  const bool is_dummy_frame = frame_time == GetAnimationDummyStartTime();
  // Prime styles with the sampled iteration already accounted for. The first
  // real frame counts boundaries from the handoff position.
  const auto iteration_sample_time =
      is_dummy_frame ? frame_time : start_time_ + current_time_at_pause_;
  keyframe_effect_->RestoreTiming(start_time_, iteration_sample_time,
                                  *pending_run_state_);
  if (state_ == State::kPause && playback_->UsesFrameTime()) {
    pause_time_ = frame_time;
    was_paused_ = true;
    keyframe_effect_->SetPauseTime(frame_time);
  }
  if (!is_dummy_frame) {
    pending_run_state_.reset();
  }
}

void Animation::RecordSampleTime(fml::TimePoint frame_time) {
  // Paused samples must preserve the time frozen by Pause() or SeekTo().
  // Dummy frames only prime styles and cannot anchor the playback clock.
  if (state_ == State::kPause || frame_time == GetAnimationDummyStartTime()) {
    return;
  }
  current_time_at_pause_ = keyframe_effect_->CurrentTime(frame_time);
  if (playback_ && playback_->UsesFrameTime()) {
    playback_->SetCurrentTime(current_time_at_pause_, frame_time);
    return;
  }
  // Other animations extrapolate Inspector time between frames.
  current_run_start_system_time_ = fml::TimePoint::Now();
  if (playback_) {
    playback_->SetCurrentTime(current_time_at_pause_,
                              current_run_start_system_time_);
  }
}

void Animation::UpdateUnderlyingValue(AnimationCurve::CurveType type,
                                      const tasm::CSSValue& value) {
  if (!keyframe_effect_) {
    return;
  }
  auto* model = keyframe_effect_->GetKeyframeModelByCurveType(type);
  if (model != nullptr && model->animation_curve()->SetUnderlyingValue(value)) {
    InvalidateSampleCache();
  }
}

void Animation::NotifyElementSizeUpdated() {
  InvalidateSampleCache();
  if (keyframe_effect_) {
    keyframe_effect_->NotifyElementSizeUpdated();
  }
}

void Animation::NotifyUnitValuesUpdatedToAnimation(tasm::CSSValuePattern type) {
  InvalidateSampleCache();
  if (keyframe_effect_) {
    keyframe_effect_->NotifyUnitValuesUpdated(type);
  }
}

void Animation::ResetPauseTiming() {
  pause_time_ = fml::TimePoint::Min();
  total_paused_duration_ = fml::TimeDelta::Zero();
  current_time_at_pause_ = fml::TimeDelta::Zero();
  was_paused_ = false;
}

void Animation::InvalidateSampleCache() {
  has_cached_sample_ = false;
  cached_sample_time_ = fml::TimePoint::Min();
  cached_sample_result_ = KeyframeEffect::KeyframeSampleResult();
}

void Animation::ClearSampleHistory() {
  pending_final_sample_ = false;
  InvalidateSampleCache();
  suppress_next_sample_events_ = false;
  has_last_sample_ = false;
  last_sample_time_ = fml::TimePoint::Min();
  last_sample_result_ = KeyframeEffect::KeyframeSampleResult();
}

fml::TimePoint& Animation::GetAnimationDummyStartTime() {
  static fml::TimePoint kAnimationDummyStartTime = fml::TimePoint();
  return kAnimationDummyStartTime;
}

void Animation::ClearTransitionPreviousEndValue() {
  if (is_transition_) {
    element_->ClearTransitionPreviousEndValue(name());
  }
}

void Animation::SendStartEvent(fml::TimeDelta elapsed_time) {
  constexpr auto event_state =
      gfx::AnimationPlaybackState::EventState::kStarted;
  if (playback_ && !playback_->ClaimEvent(executor_, event_state)) {
    return;
  }
  event_state_ = event_state;
  CreateEventAndSend(is_transition_
                         ? BASE_STATIC_STRING(kTransitionStartEventName)
                         : BASE_STATIC_STRING(kKeyframeStartEventName),
                     elapsed_time.ToSecondsF());
}

void Animation::SendEndEvent(fml::TimeDelta elapsed_time) {
  constexpr auto event_state =
      gfx::AnimationPlaybackState::EventState::kFinished;
  if (playback_ && !playback_->ClaimEvent(executor_, event_state)) {
    return;
  }
  event_state_ = event_state;
  CreateEventAndSend(is_transition_
                         ? BASE_STATIC_STRING(kTransitionEndEventName)
                         : BASE_STATIC_STRING(kKeyframeEndEventName),
                     elapsed_time.ToSecondsF());
}

void Animation::SendCancelEvent(fml::TimeDelta elapsed_time) {
  constexpr auto event_state =
      gfx::AnimationPlaybackState::EventState::kCanceled;
  if (playback_ && !playback_->ClaimEvent(executor_, event_state)) {
    return;
  }
  event_state_ = event_state;
  CreateEventAndSend(is_transition_
                         ? BASE_STATIC_STRING(kTransitionCancelEventName)
                         : BASE_STATIC_STRING(kKeyframeCancelEventName),
                     elapsed_time.ToSecondsF());
}

void Animation::SendIterationEvent(fml::TimeDelta elapsed_time) {
  if (HasIterationEvent()) {
    CreateEventAndSend(BASE_STATIC_STRING(kKeyframeIterationEventName),
                       elapsed_time.ToSecondsF());
  }
}

void Animation::NotifyInspectorCreated() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_ && element_->element_manager()) {
      auto* observer =
          element_->element_manager()->inspector_animation_observer();
      if (observer) {
        observer->OnAnimationCreated(this);
      }
    }
  });
}

void Animation::NotifyInspectorStarted(fml::TimePoint time) {
  if (inspector_started_notified_) {
    return;
  }
  // Only the first real (non-Min, non-dummy) sample counts as "started".
  if (time == fml::TimePoint::Min() || time == GetAnimationDummyStartTime()) {
    return;
  }
  inspector_started_notified_ = true;
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_ && element_->element_manager()) {
      auto* observer =
          element_->element_manager()->inspector_animation_observer();
      if (observer) {
        observer->OnAnimationStarted(this);
      }
    }
  });
}

void Animation::NotifyInspectorUpdated() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_ && element_->element_manager()) {
      auto* observer =
          element_->element_manager()->inspector_animation_observer();
      if (observer) {
        observer->OnAnimationUpdated(this);
      }
    }
  });
}

void Animation::NotifyInspectorCanceled() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_ && element_->element_manager()) {
      auto* observer =
          element_->element_manager()->inspector_animation_observer();
      if (observer) {
        observer->OnAnimationCanceled(this);
      }
    }
  });
}

}  // namespace animation
}  // namespace lynx

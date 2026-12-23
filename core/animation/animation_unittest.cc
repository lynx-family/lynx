// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <chrono>
#include <memory>
#include <thread>

#include "core/animation/css_keyframe_manager.h"
#include "core/animation/keyframe_effect.h"
#include "core/animation/keyframe_model.h"
#include "core/animation/keyframed_animation_curve.h"
#include "core/animation/testing/mock_animation.h"
#include "core/animation/testing/mock_css_keyframe_manager.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/starlight/types/nlength.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/shell/tasm_operation_queue.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "core/style/animation_data.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;

class AnimationTest : public ::testing::Test {
 public:
  AnimationTest() {}
  ~AnimationTest() override {}
  std::unique_ptr<lynx::tasm::ElementManager> manager;
  std::shared_ptr<::testing::NiceMock<test::MockTasmDelegate>> tasm_mediator;
  fml::RefPtr<lynx::tasm::Element> element_;

  void SetUp() override {
    LynxEnvConfig lynx_env_config(kWidth, kHeight, kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<MockPaintingContext>(), tasm_mediator.get(),
        lynx_env_config);
    auto config = std::make_shared<PageConfig>();
    config->SetEnableZIndex(true);
    manager->SetConfig(config);
  }

  std::shared_ptr<animation::MockAnimation> InitTestAnimation() {
    auto test_animation =
        std::make_shared<animation::MockAnimation>("test_animation");
    auto effect = animation::KeyframeEffect::Create();
    InitTestEffect(*effect);
    test_animation->SetKeyframeEffect(std::move(effect));
    element_ = manager->CreateFiberElement("view");
    test_animation->BindElement(element_.get());
    return test_animation;
  }

  void InitTestEffect(animation::KeyframeEffect& test_effect) {
    std::unique_ptr<animation::KeyframedOpacityAnimationCurve> test_curve(
        animation::KeyframedOpacityAnimationCurve::Create());

    // keyframe 0% opacity 1
    auto test_frame1 = gfx::FloatKeyframe::Create(fml::TimeDelta(), nullptr);
    test_frame1->SetValue(0.0f);
    test_curve->AddKeyframe(std::move(test_frame1));
    test_curve->type_ = animation::AnimationCurve::CurveType::OPACITY;
    // keyframe 100% opacity 0
    auto test_frame2 =
        gfx::FloatKeyframe::Create(fml::TimeDelta::FromSecondsF(1.0), nullptr);
    test_frame2->SetValue(1.0f);
    test_curve->AddKeyframe(std::move(test_frame2));
    std::unique_ptr<animation::KeyframeModel> new_model =
        animation::KeyframeModel::Create(std::move(test_curve));
    test_effect.AddKeyframeModel(std::move(new_model));
  }

  starlight::AnimationData InitAnimationData(
      const base::String& name, long duration, long delay,
      starlight::TimingFunctionData timing_func, int iteration_count,
      starlight::AnimationFillModeType fill_mode,
      starlight::AnimationDirectionType direction,
      starlight::AnimationPlayStateType play_state) {
    starlight::AnimationData data;
    data.name = name;
    data.duration = duration;
    data.delay = delay;
    data.timing_func = timing_func;
    data.iteration_count = iteration_count;
    data.fill_mode = fill_mode;
    data.direction = direction;
    data.play_state = play_state;
    return data;
  }
};

TEST_F(AnimationTest, Pause) {
  auto test_animation = InitTestAnimation();
  test_animation->Pause();
  EXPECT_TRUE(test_animation->GetState() ==
              animation::Animation::State::kPause);
}

TEST_F(AnimationTest, Stop) {
  auto test_animation = InitTestAnimation();
  test_animation->Stop();
  EXPECT_TRUE(test_animation->GetState() == animation::Animation::State::kStop);
}

TEST_F(AnimationTest, SetKeyframeEffect) {
  auto test_animation = InitTestAnimation();
  auto test_effect = animation::KeyframeEffect::Create();
  InitTestEffect(*test_effect.get());
  auto temp_effect = test_effect.get();
  test_animation->SetKeyframeEffect(std::move(test_effect));
  EXPECT_TRUE(temp_effect->GetAnimation() == test_animation.get());
  EXPECT_TRUE(test_animation->keyframe_effect() == temp_effect);
}

TEST_F(AnimationTest, CheckHasFinished) {
  {
    auto test_animation = InitTestAnimation();
    auto test_animation_data =
        InitAnimationData(lynx::base::String("test_animation"), 3000, 2000,
                          starlight::TimingFunctionData(), 1,
                          starlight::AnimationFillModeType::kBoth,
                          starlight::AnimationDirectionType::kNormal,
                          starlight::AnimationPlayStateType::kRunning);

    test_animation->UpdateAnimationData(test_animation_data);
    fml::TimePoint test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0));
    test_animation->DoFrame(test_time0);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    fml::TimePoint test_time1 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.0));
    test_animation->DoFrame(test_time1);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time1 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.1));
    test_animation->DoFrame(test_time1);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    fml::TimePoint test_time2 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(6.1));
    test_animation->DoFrame(test_time2);
    EXPECT_TRUE(test_animation->keyframe_effect()->HasFinishedAll());
  }

  {
    auto test_animation = InitTestAnimation();
    auto test_animation_data =
        InitAnimationData(lynx::base::String("test_animation"), 1000, 0,
                          starlight::TimingFunctionData(), 3,
                          starlight::AnimationFillModeType::kBoth,
                          starlight::AnimationDirectionType::kNormal,
                          starlight::AnimationPlayStateType::kRunning);
    test_animation->UpdateAnimationData(test_animation_data);
    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    fml::TimePoint test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.1f));
    test_animation->DoFrame(start_time);
    test_animation->DoFrame(test_time0);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.0));
    test_animation->DoFrame(test_time0);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.0));
    test_animation->DoFrame(test_time0);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.9));
    test_animation->DoFrame(test_time0);
    EXPECT_FALSE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(4.1));
    test_animation->DoFrame(test_time0);
    EXPECT_TRUE(test_animation->keyframe_effect()->HasFinishedAll());

    test_time0 =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(5.0));
    test_animation->DoFrame(test_time0);
    EXPECT_TRUE(test_animation->keyframe_effect()->HasFinishedAll());
  }
}

TEST_F(AnimationTest, UpdateAnimationData) {
  auto test_animation = InitTestAnimation();
  auto test_effect = animation::KeyframeEffect::Create();
  InitTestEffect(*test_effect.get());
  auto test_animation_data = starlight::AnimationData();
  test_animation->UpdateAnimationData(test_animation_data);
  EXPECT_TRUE(test_animation->get_animation_data() == test_animation_data);
}

TEST_F(AnimationTest, ScaledPlaybackKeepsInspectorControlsInFrameTime) {
  using fml::TimeDelta;
  using fml::TimePoint;
  for (bool use_sample_at : {false, true}) {
    auto a = InitTestAnimation();
    animation::MockCSSKeyframeManager delegate(element_.get());
    a->BindDelegate(&delegate);
    a->keyframe_effect()->BindAnimationDelegate(&delegate);
    a->SetTransitionFlag();
    starlight::AnimationData data;
    data.duration = 2000;
    a->UpdateAnimationData(data);
    a->Play(false);
    a->SetPlatformExecution(false);
    a->playback()->ResumeTimeline(TimeDelta::Zero(), 0.5);
    auto sample = [&](int ms) {
      auto frame =
          TimePoint::FromEpochDelta(TimeDelta::FromMilliseconds(10000 + ms));
      if (use_sample_at) {
        a->SampleAt(frame);
      } else {
        a->DoFrame(frame);
      }
    };
    const auto clock = TimePoint::FromEpochDelta(TimeDelta::FromSeconds(3600));
    a->SeekTo(TimeDelta::Zero(), clock);
    sample(0);
    sample(500);
    a->SetPaused(true, clock);
    sample(4000);
    EXPECT_EQ(a->GetCurrentTime(), TimeDelta::FromMilliseconds(250));
    a->SeekTo(TimeDelta::FromSeconds(1), clock);
    auto dummy = animation::Animation::GetAnimationDummyStartTime();
    auto held = a->SampleAt(dummy);
    ASSERT_EQ(held.styles.count(kPropertyIDOpacity), 1u);
    EXPECT_NEAR(held.styles.at(kPropertyIDOpacity).AsNumber(), 0.5, 0.001);
    a->SetPaused(false, clock + TimeDelta::FromSeconds(60));
    sample(5000);
    EXPECT_EQ(a->GetCurrentTime(), TimeDelta::FromSeconds(1));
    sample(6500);
    EXPECT_EQ(a->GetCurrentTime(), TimeDelta::FromMilliseconds(1750));
    EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
    sample(7001);
    EXPECT_EQ(a->GetState(), animation::Animation::State::kStop);
  }
}

TEST_F(AnimationTest, PlatformHandoffKeepsTimeFromTickAndSample) {
  for (bool use_sample_at : {false, true}) {
    auto a = InitTestAnimation();
    starlight::AnimationData data;
    data.duration = 5000;
    a->UpdateAnimationData(data);
    a->Play(false);
    // Deliberately use a frame epoch unrelated to the system monotonic clock.
    auto frame_time = fml::TimePoint::FromTicks(1000);
    auto sample = [&]() {
      if (use_sample_at) {
        a->SampleAt(frame_time);
      } else {
        a->DoFrame(frame_time);
      }
    };
    sample();
    frame_time = frame_time + fml::TimeDelta::FromMilliseconds(2500);
    sample();
    a->Pause();
    const auto paused_time = a->GetCurrentTime();
    EXPECT_GE(paused_time, fml::TimeDelta::FromMilliseconds(2500));

    a->SetPlatformExecution(true);
    ASSERT_NE(a->playback(), nullptr);
    EXPECT_EQ(a->playback()->CurrentTime(), paused_time);
    frame_time = frame_time + fml::TimeDelta::FromSeconds(10);
    sample();  // Ignore a C++ tick queued before the platform handoff.
    EXPECT_EQ(a->GetCurrentTime(), paused_time);
  }
}

TEST_F(AnimationTest,
       PausedEffectReplacementKeepsTimeThroughDummyAndRealFrames) {
  ASSERT_FALSE(manager->SupportsPlatformAnimationRouting());
  for (bool apply_initial_frame : {false, true}) {
    auto a = InitTestAnimation();
    auto data = InitAnimationData(base::String("test_animation"), 1000, 0,
                                  starlight::TimingFunctionData(), 5,
                                  starlight::AnimationFillModeType::kBoth,
                                  starlight::AnimationDirectionType::kNormal,
                                  starlight::AnimationPlayStateType::kPaused);
    a->UpdateAnimationData(data);
    a->Play(false);
    auto initial_frame = fml::TimePoint::FromTicks(1000);
    a->SampleAt(initial_frame);
    a->SendStartEvent(fml::TimeDelta::Zero());
    a->Pause();
    const auto paused_time = fml::TimeDelta::FromMilliseconds(2500);
    a->SeekTo(paused_time, fml::TimePoint::Now());

    animation::MockCSSKeyframeManager delegate(element_.get());
    a->BindDelegate(&delegate);
    animation::MockAnimation replacement("test_animation");
    auto effect = animation::KeyframeEffect::Create();
    InitTestEffect(*effect);
    effect->BindAnimationDelegate(&delegate);
    replacement.SetKeyframeEffect(std::move(effect));
    replacement.UpdateAnimationData(data);
    a->ReplaceEffectFrom(replacement);

    a->Pause(apply_initial_frame);
    EXPECT_EQ(delegate.has_flush_animated_style(), apply_initial_frame);
    auto frame_time = fml::TimePoint::FromTicks(100000);
    for (int i = 0; i < 2; ++i) {
      auto result = a->SampleAt(frame_time);
      ASSERT_NE(result.styles.find(kPropertyIDOpacity), result.styles.end());
      EXPECT_NEAR(result.styles.at(kPropertyIDOpacity).AsNumber(), 0.5, 0.001);
      EXPECT_FALSE(result.should_send_start_event);
      EXPECT_FALSE(result.should_send_end_event);
      EXPECT_EQ(result.iteration_events_due, 0);
      EXPECT_EQ(a->GetCurrentTime(), paused_time);
      frame_time = frame_time + fml::TimeDelta::FromSeconds(1);
    }
  }
}

TEST_F(AnimationTest, PlatformFallbackCanSendEndAndCancel) {
  using EventState = gfx::AnimationPlaybackState::EventState;
  for (bool cancel : {false, true}) {
    SCOPED_TRACE(cancel);
    auto a = InitTestAnimation();
    a->SetPlatformExecution(true);
    const auto platform_executor = a->executor();
    auto playback = a->playback();
    ASSERT_TRUE(playback->ClaimEvent(platform_executor, EventState::kStarted));

    animation::MockAnimation replacement("test_animation");
    replacement.SetKeyframeEffect(animation::KeyframeEffect::Create());
    a->ReplaceEffectFrom(replacement);
    EXPECT_NE(a->executor(), platform_executor);
    const char* event = cancel ? "animationcancel" : "animationend";
    element_->data_model()->SetStaticEvent("bindEvent", event, event);
    tasm_mediator->ClearAnimationEvent();
    const auto elapsed_time = fml::TimeDelta::FromMilliseconds(250);
    if (cancel) {
      a->SendCancelEvent(elapsed_time);
    } else {
      a->SendEndEvent(elapsed_time);
    }
    EXPECT_STREQ(tasm_mediator->GetAnimationEventType(), event);
    const auto& params = tasm_mediator->GetAnimationEventParams();
    ASSERT_TRUE(params.IsTable());
    EXPECT_DOUBLE_EQ(params.Table()->GetValue("elapsedTime").Number(), 0.25);
  }
}

TEST_F(AnimationTest, CheckStartTime) {
  auto test_animation = InitTestAnimation();
  auto test_effect = animation::KeyframeEffect::Create();
  InitTestEffect(*test_effect.get());
  test_animation->SetKeyframeEffect(std::move(test_effect));
  auto test_animation_data = starlight::AnimationData();
  test_animation_data.name = "test_animation";
  test_animation->UpdateAnimationData(test_animation_data);

  // check start time
  test_animation->Play();
  EXPECT_TRUE(test_animation->start_time() ==
              animation::Animation::GetAnimationDummyStartTime());
  fml::TimePoint tick_time = fml::TimePoint::FromTicks(100);
  test_animation->DoFrame(tick_time);
  EXPECT_TRUE(test_animation->start_time() == tick_time);
}

TEST_F(AnimationTest, RunningAnimationKeepsTimeAcrossDummyStyleSamples) {
  for (bool is_transition : {false, true}) {
    SCOPED_TRACE(is_transition);
    auto a = InitTestAnimation();
    animation::MockCSSKeyframeManager delegate(element_.get());
    a->BindDelegate(&delegate);
    a->keyframe_effect()->BindAnimationDelegate(&delegate);
    if (is_transition) {
      a->SetTransitionFlag();
    }
    auto data = InitAnimationData(base::String("test_animation"), 1000, 0,
                                  starlight::TimingFunctionData(), 1,
                                  starlight::AnimationFillModeType::kBoth,
                                  starlight::AnimationDirectionType::kNormal,
                                  starlight::AnimationPlayStateType::kRunning);
    a->UpdateAnimationData(data);
    a->Play(false);
    auto dummy = animation::Animation::GetAnimationDummyStartTime();
    auto initial = a->SampleAt(dummy);
    EXPECT_TRUE(initial.should_send_start_event);
    auto start =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(10));
    EXPECT_FALSE(a->SampleAt(start).should_send_start_event);

    for (int elapsed : {250, 500, 750}) {
      auto frame = start + fml::TimeDelta::FromMilliseconds(elapsed);
      auto sample = a->SampleAt(frame);
      EXPECT_FALSE(sample.should_send_start_event);
      EXPECT_FALSE(sample.should_send_end_event);
      ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
      EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(),
                  elapsed / 1000.0, 0.001);
      // A style update between frames must preserve the last presented value
      // without moving the timeline backwards or replaying lifecycle events.
      for (int i = 0; i < 2; ++i) {
        if (i == 1) {
          a->NotifyElementSizeUpdated();
        }
        auto repeated = a->SampleAt(dummy);
        ASSERT_EQ(repeated.styles.count(kPropertyIDOpacity), 1u);
        EXPECT_NEAR(repeated.styles.at(kPropertyIDOpacity).AsNumber(),
                    elapsed / 1000.0, 0.001);
        EXPECT_FALSE(repeated.should_send_start_event);
        EXPECT_FALSE(repeated.should_send_end_event);
        EXPECT_EQ(repeated.iteration_events_due, 0);
        EXPECT_FALSE(repeated.should_persist_fill_styles);
        EXPECT_FALSE(repeated.should_clear_fill_styles);
      }
    }
    auto end = start + fml::TimeDelta::FromSeconds(1);
    EXPECT_TRUE(a->SampleAt(end).should_send_end_event);
    EXPECT_FALSE(a->SampleAt(dummy).should_send_end_event);
    EXPECT_FALSE(a->SampleAt(end).should_send_end_event);
  }
}

TEST_F(AnimationTest, RunningDummySamplePreservesResumeAndSeekTiming) {
  auto a = InitTestAnimation();
  animation::MockCSSKeyframeManager delegate(element_.get());
  a->BindDelegate(&delegate);
  a->keyframe_effect()->BindAnimationDelegate(&delegate);
  auto data = InitAnimationData("test_animation", 2000, 0, {}, 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  a->Play(false);
  auto start = fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(10));
  a->SampleAt(start);
  a->Pause();
  auto pause = start + fml::TimeDelta::FromMilliseconds(500);
  a->SampleAt(pause);
  a->Play(false);
  auto dummy = animation::Animation::GetAnimationDummyStartTime();
  auto sample = a->SampleAt(dummy);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.25, 0.001);
  EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::Zero());
  auto resume = pause + fml::TimeDelta::FromSeconds(2);
  sample = a->SampleAt(resume);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.25, 0.001);
  EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::FromSeconds(2));

  auto seek_reference =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(20));
  a->SeekTo(fml::TimeDelta::FromSeconds(1), seek_reference);
  sample = a->SampleAt(dummy);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.5, 0.001);
  EXPECT_FALSE(sample.should_send_start_event);
  EXPECT_FALSE(sample.should_send_end_event);
  auto next = seek_reference + fml::TimeDelta::FromMilliseconds(500);
  sample = a->SampleAt(next);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.75, 0.001);
}

TEST_F(AnimationTest, DummyPauseResumeBeforeFirstRealSample) {
  for (bool sample_dummy_after_resume : {false, true}) {
    SCOPED_TRACE(sample_dummy_after_resume);
    auto a = InitTestAnimation();
    animation::MockCSSKeyframeManager delegate(element_.get());
    a->BindDelegate(&delegate);
    a->keyframe_effect()->BindAnimationDelegate(&delegate);
    auto data = InitAnimationData("test_animation", 1000, 0, {}, 1,
                                  starlight::AnimationFillModeType::kBoth,
                                  starlight::AnimationDirectionType::kNormal,
                                  starlight::AnimationPlayStateType::kRunning);
    a->UpdateAnimationData(data);
    auto dummy = animation::Animation::GetAnimationDummyStartTime();
    a->Play(false);
    EXPECT_TRUE(a->SampleAt(dummy).should_send_start_event);
    a->Pause();
    a->SampleAt(dummy);
    a->Play(false);
    if (sample_dummy_after_resume) {
      for (int i = 0; i < 2; ++i) {
        auto sample = a->SampleAt(dummy);
        ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
        EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0, 0.001);
        EXPECT_FALSE(sample.should_send_start_event);
        EXPECT_FALSE(sample.should_send_end_event);
      }
    }

    auto start =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(10));
    auto sample = a->SampleAt(start);
    ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
    EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0, 0.001);
    EXPECT_FALSE(sample.should_send_start_event);
    EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::Zero());
    auto mid = start + fml::TimeDelta::FromMilliseconds(500);
    sample = a->SampleAt(mid);
    ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
    EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.5, 0.001);
    auto end = start + fml::TimeDelta::FromSeconds(1);
    sample = a->SampleAt(end);
    ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
    EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 1, 0.001);
    EXPECT_TRUE(sample.should_send_end_event);
    EXPECT_FALSE(a->SampleAt(end).should_send_end_event);
  }
}

TEST_F(AnimationTest, DummyPauseSpanningFirstRealSample) {
  auto a = InitTestAnimation();
  animation::MockCSSKeyframeManager delegate(element_.get());
  a->BindDelegate(&delegate);
  a->keyframe_effect()->BindAnimationDelegate(&delegate);
  auto data = InitAnimationData("test_animation", 1000, 0, {}, 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  auto dummy = animation::Animation::GetAnimationDummyStartTime();
  a->Play(false);
  a->SampleAt(dummy);
  a->Pause();
  a->SampleAt(dummy);
  auto start = fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(10));
  auto sample = a->SampleAt(start);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0, 0.001);
  EXPECT_EQ(a->pause_time(), start);
  auto paused = start + fml::TimeDelta::FromSeconds(1);
  sample = a->SampleAt(paused);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0, 0.001);
  a->Play(false);
  a->SampleAt(dummy);
  auto resume = start + fml::TimeDelta::FromSeconds(2);
  sample = a->SampleAt(resume);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0, 0.001);
  EXPECT_FALSE(sample.should_send_start_event);
  EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::FromSeconds(2));
  auto mid = resume + fml::TimeDelta::FromMilliseconds(500);
  sample = a->SampleAt(mid);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 0.5, 0.001);
  auto end = resume + fml::TimeDelta::FromSeconds(1);
  sample = a->SampleAt(end);
  ASSERT_EQ(sample.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(sample.styles.at(kPropertyIDOpacity).AsNumber(), 1, 0.001);
  EXPECT_TRUE(sample.should_send_end_event);
}

TEST_F(AnimationTest, PlayFromStoppedStateClearsPauseTimingForReuse) {
  auto test_animation = InitTestAnimation();
  auto test_animation_data =
      InitAnimationData(lynx::base::String("test_animation"), 4000, 0,
                        starlight::TimingFunctionData(), 1,
                        starlight::AnimationFillModeType::kBoth,
                        starlight::AnimationDirectionType::kNormal,
                        starlight::AnimationPlayStateType::kRunning);
  test_animation->UpdateAnimationData(test_animation_data);

  test_animation->Play(false);
  auto start_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
  test_animation->SampleAt(start_time);

  test_animation->Pause();
  auto pause_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1500));
  test_animation->SampleAt(pause_time);
  EXPECT_EQ(test_animation->pause_time(), pause_time);

  test_animation->Play(false);
  auto resume_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(2500));
  test_animation->SampleAt(resume_time);
  EXPECT_EQ(test_animation->total_paused_duration(),
            fml::TimeDelta::FromMilliseconds(1000));

  test_animation->Stop();
  test_animation->Play(false);
  EXPECT_EQ(test_animation->pause_time(), fml::TimePoint::Min());
  EXPECT_EQ(test_animation->total_paused_duration(), fml::TimeDelta::Zero());
}

TEST_F(AnimationTest, SendStartEvent) {
  auto test_animation = InitTestAnimation();
  auto test_animation_data = starlight::AnimationData();
  test_animation_data.name = "test_animation";
  test_animation_data.duration = 1000;
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationstart", "onanimationstart");
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationcancel", "onanimationcancel");
  // keyframe test
  test_animation->SendStartEvent(fml::TimeDelta::FromMilliseconds(250));
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "animationstart");
  lepus::Value params = tasm_mediator->GetAnimationEventParams();
  EXPECT_TRUE(params.IsTable());
  EXPECT_DOUBLE_EQ(0.25, params.Table()->GetValue("elapsedTime").Number());
  EXPECT_TRUE(params.Table()->Contains("new_animator") &&
              params.Table()->GetValue("new_animator").Bool());
  EXPECT_TRUE(params.Table()->Contains("animation_type") &&
              params.Table()
                  ->GetValue("animation_type")
                  .String()
                  .IsEqual("keyframe-animation"));
  EXPECT_TRUE(params.Table()->Contains("animation_name") &&
              params.Table()
                  ->GetValue("animation_name")
                  .String()
                  .IsEqual("test_animation"));

  test_animation->Play();
  test_animation->Destroy();
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "animationcancel");

  // transition test
  test_animation = InitTestAnimation();
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "transitionstart", "ontransitionstart");
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "transitioncancel", "ontransitioncancel");
  test_animation->SetTransitionFlag();
  test_animation->UpdateAnimationData(test_animation_data);

  test_animation->SendStartEvent(fml::TimeDelta::FromMilliseconds(250));
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "transitionstart");
  params = tasm_mediator->GetAnimationEventParams();
  EXPECT_TRUE(params.IsTable());
  EXPECT_DOUBLE_EQ(0.25, params.Table()->GetValue("elapsedTime").Number());
  EXPECT_TRUE(params.Table()->Contains("new_animator") &&
              params.Table()->GetValue("new_animator").Bool());
  EXPECT_TRUE(params.Table()->Contains("animation_type") &&
              params.Table()
                  ->GetValue("animation_type")
                  .String()
                  .IsEqual("transition-animation"));
  EXPECT_TRUE(params.Table()->Contains("animation_name") &&
              params.Table()
                  ->GetValue("animation_name")
                  .String()
                  .IsEqual("test_animation"));

  test_animation->Play();
  test_animation->Destroy();
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              std::string("transitioncancel"));
}

TEST_F(AnimationTest, SendEndEvent) {
  auto test_animation = InitTestAnimation();
  auto test_animation_data = starlight::AnimationData();
  test_animation_data.name = "test_animation";
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationend", "onanimationend");

  // keyframe test
  test_animation->SendEndEvent(fml::TimeDelta::Zero());
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "animationend");

  // transition test
  test_animation = InitTestAnimation();
  test_animation->SetTransitionFlag();
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "transitionend", "ontransitionend");
  test_animation->SendEndEvent(fml::TimeDelta::Zero());
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "transitionend");
}

TEST_F(AnimationTest, SendCancelEvent) {
  auto test_animation = InitTestAnimation();
  auto test_animation_data = starlight::AnimationData();
  test_animation_data.name = "test_animation";
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationcancel", "onanimationcancel");

  // keyframe test
  test_animation->SendCancelEvent(fml::TimeDelta::Zero());
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "animationcancel");

  // transition test
  test_animation = InitTestAnimation();
  test_animation->SetTransitionFlag();
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "transitioncancel", "ontransitioncancel");

  test_animation->SendCancelEvent(fml::TimeDelta::Zero());
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "transitioncancel");
}

TEST_F(AnimationTest, SendIterationEvent) {
  auto test_animation = InitTestAnimation();
  auto test_animation_data = starlight::AnimationData();
  test_animation_data.name = "test_animation";
  test_animation->UpdateAnimationData(test_animation_data);
  test_animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationiteration", "onanimationiteration");

  // keyframe test
  test_animation->SendIterationEvent(fml::TimeDelta::FromSeconds(1));
  EXPECT_TRUE(std::string(tasm_mediator->GetAnimationEventType()) ==
              "animationiteration");
  EXPECT_DOUBLE_EQ(1, tasm_mediator->GetAnimationEventParams()
                          .Table()
                          ->GetValue("elapsedTime")
                          .Number());
}

TEST_F(AnimationTest, ElapsedTimeAtCancelUsesPausedClockAndExcludesDelay) {
  auto animation = InitTestAnimation();
  starlight::AnimationData data;
  data.name = "test_animation";
  data.duration = 1000;
  data.delay = 500;
  animation->UpdateAnimationData(data);
  animation->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationcancel", "onanimationcancel");

  animation->Play(false);
  const auto now = fml::TimePoint::Now();
  animation->SetPaused(true, now);
  animation->SeekTo(fml::TimeDelta::FromMilliseconds(750), now);
  animation->Destroy(false);

  EXPECT_STREQ("animationcancel", tasm_mediator->GetAnimationEventType());
  EXPECT_DOUBLE_EQ(0.25, tasm_mediator->GetAnimationEventParams()
                             .Table()
                             ->GetValue("elapsedTime")
                             .Number());
}

TEST_F(AnimationTest, TestDelayEvent) {
  // fill mode forwards
  {
    auto test_animation = InitTestAnimation();
    auto css_keyframe_manager = std::make_unique<animation::CSSKeyframeManager>(
        test_animation->GetElement());
    test_animation->BindDelegate(css_keyframe_manager.get());
    test_animation->keyframe_effect()->BindAnimationDelegate(
        css_keyframe_manager.get());
    std::unique_ptr<starlight::AnimationData> animation_data =
        std::make_unique<starlight::AnimationData>();
    animation_data->duration = 1000;
    animation_data->iteration_count = 1;
    animation_data->delay = 1000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    test_animation->DoFrame(start_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // Event test
    fml::TimePoint tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_start_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.2f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_end_event());
    EXPECT_EQ(test_animation->GetState(), animation::Animation::State::kStop);
  }

  // fill mode backwards
  {
    auto test_animation = InitTestAnimation();
    auto css_keyframe_manager = std::make_unique<animation::CSSKeyframeManager>(
        test_animation->GetElement());
    test_animation->BindDelegate(css_keyframe_manager.get());
    test_animation->keyframe_effect()->BindAnimationDelegate(
        css_keyframe_manager.get());
    std::unique_ptr<starlight::AnimationData> animation_data =
        std::make_unique<starlight::AnimationData>();
    animation_data->duration = 1000;
    animation_data->iteration_count = 3;
    animation_data->delay = 1000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kBackwards;
    test_animation->UpdateAnimationData(*animation_data);
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationiteration", "onanimationiteration");
    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(start_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // Event test
    fml::TimePoint tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_start_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.2f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_iteration_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(4.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_iteration_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(5.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_end_event());
  }
}

TEST_F(AnimationTest, ShouldSendTwoStartEvent) {
  {
    auto test_animation = InitTestAnimation();
    auto css_keyframe_manager = std::make_unique<animation::CSSKeyframeManager>(
        test_animation->GetElement());
    test_animation->BindDelegate(css_keyframe_manager.get());
    test_animation->keyframe_effect()->BindAnimationDelegate(
        css_keyframe_manager.get());
    std::unique_ptr<starlight::AnimationData> animation_data =
        std::make_unique<starlight::AnimationData>();
    animation_data->duration = 1000;
    animation_data->iteration_count = 1;
    animation_data->fill_mode = starlight::AnimationFillModeType::kBoth;
    test_animation->UpdateAnimationData(*animation_data);
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationcancel", "onanimationcancel");

    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(start_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_start_event());

    // Event test
    fml::TimePoint tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.8f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // update a longer duration, since animation has not end, then it should not
    // have another start event.
    animation_data->duration = 2000;
    animation_data->iteration_count = 1;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_end_event());

    // update a longer duration, since animation has end, then it should have
    // another start event.
    animation_data->duration = 3000;
    animation_data->iteration_count = 1;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.2f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_start_event());
    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(4.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_end_event());

    // update a shorter duration
    animation_data->duration = 2500;
    animation_data->iteration_count = 1;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(4.2f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // update a zero duration
    animation_data->duration = 0;
    animation_data->iteration_count = 1;
    animation_data->delay = 1000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(4.3f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // update a zero duration with longer delay
    animation_data->duration = 0;
    animation_data->iteration_count = 1;
    animation_data->delay = 5000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(5.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(6.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->has_received_animation_start_event() &&
                tasm_mediator->has_received_animation_end_event());

    // longer delay
    animation_data->duration = 1000;
    animation_data->iteration_count = 1;
    animation_data->delay = 7000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kForwards;
    test_animation->UpdateAnimationData(*animation_data);

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(7.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // paused at 7.5s, resume at 8.5s, paused time 1s
    test_animation->Pause();
    test_animation->DoFrame(tick_time);
    test_animation->Play();
    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(8.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(9.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->only_received_animation_start_event());

    // cancel at 9.5s
    tasm_mediator->ClearAnimationEvent();
    test_animation->Destroy();
    EXPECT_TRUE(tasm_mediator->only_received_animation_cancel_event());
  }
}

TEST_F(AnimationTest, TestDurationZero) {
  // delay 0
  {
    auto test_animation = InitTestAnimation();
    auto css_keyframe_manager = std::make_unique<animation::CSSKeyframeManager>(
        test_animation->GetElement());
    test_animation->BindDelegate(css_keyframe_manager.get());
    test_animation->keyframe_effect()->BindAnimationDelegate(
        css_keyframe_manager.get());
    std::unique_ptr<starlight::AnimationData> animation_data =
        std::make_unique<starlight::AnimationData>();
    animation_data->duration = 0;
    animation_data->iteration_count = 1;
    animation_data->fill_mode = starlight::AnimationFillModeType::kBackwards;
    test_animation->UpdateAnimationData(*animation_data);
    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    test_animation->DoFrame(start_time);
    EXPECT_TRUE(tasm_mediator->has_received_animation_start_event() &&
                tasm_mediator->has_received_animation_end_event() &&
                !tasm_mediator->has_received_animation_cancel_event());

    fml::TimePoint tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());
  }

  // delay 1000
  {
    auto test_animation = InitTestAnimation();
    auto css_keyframe_manager = std::make_unique<animation::CSSKeyframeManager>(
        test_animation->GetElement());
    test_animation->BindDelegate(css_keyframe_manager.get());
    test_animation->keyframe_effect()->BindAnimationDelegate(
        css_keyframe_manager.get());
    std::unique_ptr<starlight::AnimationData> animation_data =
        std::make_unique<starlight::AnimationData>();
    animation_data->duration = 0;
    animation_data->iteration_count = 1;
    animation_data->delay = 1000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kBackwards;
    test_animation->UpdateAnimationData(*animation_data);
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    // update start time
    fml::TimePoint start_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(start_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    fml::TimePoint tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(2.1f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->has_received_animation_start_event() &&
                tasm_mediator->has_received_animation_end_event() &&
                !tasm_mediator->has_received_animation_cancel_event());

    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.0f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    // longer delay 3s
    animation_data->duration = 0;
    animation_data->iteration_count = 1;
    animation_data->delay = 3000;
    animation_data->fill_mode = starlight::AnimationFillModeType::kBackwards;
    test_animation->UpdateAnimationData(*animation_data);
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationstart", "onanimationstart");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationend", "onanimationend");
    test_animation->GetElement()->data_model()->SetStaticEvent(
        "bindEvent", "animationcancel", "onanimationcancel");
    tick_time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(3.5f));
    tasm_mediator->ClearAnimationEvent();
    test_animation->Play();
    test_animation->DoFrame(tick_time);
    EXPECT_TRUE(tasm_mediator->not_received_any_event());

    tasm_mediator->ClearAnimationEvent();
    test_animation->Destroy();
    EXPECT_TRUE(tasm_mediator->only_received_animation_cancel_event());
  }
}

// CDP Animation: each Animation gets a stable, process-unique numeric id that
// is never reused, so records cleared on navigation can never collide with
// fresh ids.
TEST_F(AnimationTest, IdIsUniqueAndNonZero) {
  auto a1 = InitTestAnimation();
  auto a2 = InitTestAnimation();
  EXPECT_GT(a1->id(), 0);
  EXPECT_GT(a2->id(), 0);
  EXPECT_NE(a1->id(), a2->id());
}

// CDP Animation: the origin tags an animation's entry point so the Inspector
// can map it to CSSAnimation / CSSTransition / WebAnimation. It defaults to
// CSSAnimation (CSS @keyframes) and is settable by the manager.
TEST_F(AnimationTest, OriginDefaultsToCSSAnimationAndIsSettable) {
  auto a = InitTestAnimation();
  EXPECT_EQ(a->GetOrigin(), animation::Animation::Origin::kCSSAnimation);
  a->SetOrigin(animation::Animation::Origin::kCSSTransition);
  EXPECT_EQ(a->GetOrigin(), animation::Animation::Origin::kCSSTransition);
  a->SetOrigin(animation::Animation::Origin::kWebAnimation);
  EXPECT_EQ(a->GetOrigin(), animation::Animation::Origin::kWebAnimation);
}

// CDP Animation.getCurrentTime: the timeline time is zero before the animation
// has a real start time.
TEST_F(AnimationTest, GetCurrentTimeIsZeroBeforeStart) {
  auto a = InitTestAnimation();
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::Zero());

  a->Pause();
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::Zero());
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);
}

// Pausing snapshots currentTime immediately. Inspector queries must remain
// stable before the animation receives another frame, and replaying a stopped
// animation must replace the old snapshot.
TEST_F(AnimationTest, GetCurrentTimeRemainsFrozenWhilePaused) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  a->Play(false);

  auto start_time = fml::TimePoint::FromEpochDelta(
      fml::TimeDelta::FromSecondsF(1000000000.0));
  a->SampleAt(start_time);
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_GT(a->GetCurrentTime(), fml::TimeDelta::Zero());
  a->Pause();

  const auto first_pause_current_time = a->GetCurrentTime();
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_EQ(a->GetCurrentTime(), first_pause_current_time);
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);

  a->Play(false);
  const auto current_time_at_resume = a->GetCurrentTime();
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_GT(a->GetCurrentTime(), current_time_at_resume);
  a->Pause();

  a->Stop();
  a->Play(false);
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::Zero());
  auto restart_time = start_time + fml::TimeDelta::FromSecondsF(1.0);
  a->SampleAt(restart_time);
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  a->Pause();

  const auto second_pause_current_time = a->GetCurrentTime();
  EXPECT_GT(second_pause_current_time, fml::TimeDelta::Zero());
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_EQ(a->GetCurrentTime(), second_pause_current_time);
}

// Stopping snapshots currentTime for explicit stops, natural completion, and
// destruction. Inspector queries must remain stable in the terminal state.
TEST_F(AnimationTest, GetCurrentTimeRemainsFrozenAfterStop) {
  const auto start_time = fml::TimePoint::FromEpochDelta(
      fml::TimeDelta::FromSecondsF(1000000000.0));
  auto start_animation = [this, start_time]() {
    auto animation = InitTestAnimation();
    auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                  starlight::TimingFunctionData(), 1,
                                  starlight::AnimationFillModeType::kBoth,
                                  starlight::AnimationDirectionType::kNormal,
                                  starlight::AnimationPlayStateType::kRunning);
    animation->UpdateAnimationData(data);
    animation->Play(false);
    auto frame_time = start_time;
    animation->SampleAt(frame_time);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return animation;
  };

  {
    auto animation = start_animation();
    animation->Stop();
    const auto stopped_current_time = animation->GetCurrentTime();
    EXPECT_GT(stopped_current_time, fml::TimeDelta::Zero());
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    EXPECT_EQ(animation->GetCurrentTime(), stopped_current_time);
  }

  {
    auto animation = start_animation();
    auto finish_time = start_time + fml::TimeDelta::FromSecondsF(4.0);
    animation->SampleAt(finish_time);
    EXPECT_EQ(animation->GetState(), animation::Animation::State::kStop);
    const auto stopped_current_time = animation->GetCurrentTime();
    EXPECT_GT(stopped_current_time, fml::TimeDelta::Zero());
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    EXPECT_EQ(animation->GetCurrentTime(), stopped_current_time);
  }

  {
    auto animation = start_animation();
    animation->Destroy();
    EXPECT_EQ(animation->GetState(), animation::Animation::State::kStop);
    const auto stopped_current_time = animation->GetCurrentTime();
    EXPECT_GT(stopped_current_time, fml::TimeDelta::Zero());
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    EXPECT_EQ(animation->GetCurrentTime(), stopped_current_time);
  }
}

// CDP Animation.getCurrentTime is strictly read-only: querying it must not
// advance, pause, restart, or otherwise mutate the animation's state, either
// before start or after the first frame.
TEST_F(AnimationTest, GetCurrentTimeIsReadOnly) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);

  // Before start: the query must not change state.
  auto state_before = a->GetState();
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::Zero());
  EXPECT_EQ(a->GetState(), state_before);

  a->Play(false);
  fml::TimePoint t0 =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSecondsF(1.0));
  a->DoFrame(t0);

  // After the first frame: current time is non-negative and the query must not
  // mutate state.
  auto state_after_start = a->GetState();
  EXPECT_GE(a->GetCurrentTime(), fml::TimeDelta::Zero());
  EXPECT_EQ(a->GetState(), state_after_start);
}

TEST_F(AnimationTest, SeekToKeepsRunningAnimationAtRequestedTimelineTime) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 2,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  animation::MockCSSKeyframeManager animation_delegate(element_.get());
  a->BindDelegate(&animation_delegate);
  a->keyframe_effect()->BindAnimationDelegate(&animation_delegate);

  a->Play(false);
  auto first_frame =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
  a->SampleAt(first_frame);
  animation_delegate.ClearUTStatus();

  const auto reference_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(5000));
  const auto requested_time = fml::TimeDelta::FromMillisecondsF(1250.5);
  a->SeekTo(requested_time, reference_time);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
  EXPECT_EQ(a->start_time(), reference_time - requested_time);
  EXPECT_TRUE(animation_delegate.has_request_next_frame());

  auto sample_time = reference_time;
  a->SampleAt(sample_time);
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
}

TEST_F(AnimationTest, SeekToKeepsPausedAnimationFrozenAtRequestedTime) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);

  a->Play(false);
  auto first_frame =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
  a->SampleAt(first_frame);
  a->Pause();
  auto original_pause =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1500));
  a->SampleAt(original_pause);

  const auto reference_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(5000));
  const auto requested_time = fml::TimeDelta::FromMilliseconds(750);
  a->SeekTo(requested_time, reference_time);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);
  EXPECT_EQ(a->pause_time(), reference_time);
  EXPECT_EQ(a->start_time(), reference_time - requested_time);

  auto later_frame =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(8000));
  a->SampleAt(later_frame);
  EXPECT_EQ(a->pause_time(), reference_time);
  EXPECT_EQ(a->start_time(), reference_time - requested_time);
}

TEST_F(AnimationTest, PausedSeekToEndAndBackThroughDoFrame) {
  for (auto fill : {starlight::AnimationFillModeType::kBoth,
                    starlight::AnimationFillModeType::kNone}) {
    auto a = InitTestAnimation();
    auto data = InitAnimationData(base::String("test_animation"), 1000, 0,
                                  starlight::TimingFunctionData(), 1, fill,
                                  starlight::AnimationDirectionType::kNormal,
                                  starlight::AnimationPlayStateType::kRunning);
    a->UpdateAnimationData(data);
    class RecordingDelegate : public animation::MockCSSKeyframeManager {
     public:
      explicit RecordingDelegate(Element* element)
          : MockCSSKeyframeManager(element) {}
      void UpdateFinalStyleMap(const StyleMap& value) override {
        styles = value;
      }
      StyleMap styles;
    } delegate(element_.get());
    a->BindDelegate(&delegate);
    a->keyframe_effect()->BindAnimationDelegate(&delegate);
    a->Play(false);
    auto time =
        fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
    a->DoFrame(time);
    a->Pause();

    time = time + fml::TimeDelta::FromMilliseconds(4000);
    a->SeekTo(fml::TimeDelta::FromMilliseconds(1000), time);
    time = time + fml::TimeDelta::FromMilliseconds(16);
    a->DoFrame(time);
    EXPECT_EQ(animation::Animation::State::kPause, a->GetState());
    EXPECT_EQ(fml::TimeDelta::FromMilliseconds(1000), a->GetCurrentTime());
    if (fill == starlight::AnimationFillModeType::kBoth) {
      EXPECT_NEAR(1.0, delegate.styles.at(kPropertyIDOpacity).AsNumber(),
                  0.001);
    } else {
      EXPECT_EQ("test_animation", delegate.GetClearEffectAnimationName());
    }

    time = time + fml::TimeDelta::FromMilliseconds(1000);
    a->SeekTo(fml::TimeDelta::FromMilliseconds(500), time);
    for (int i = 0; i < 2; ++i) {
      time = time + fml::TimeDelta::FromMilliseconds(16);
      a->DoFrame(time);
      EXPECT_EQ(animation::Animation::State::kPause, a->GetState());
      EXPECT_EQ(fml::TimeDelta::FromMilliseconds(500), a->GetCurrentTime());
      EXPECT_NEAR(0.5, delegate.styles.at(kPropertyIDOpacity).AsNumber(),
                  0.001);
    }
  }
}

TEST_F(AnimationTest, SeekToRevivesStoppedAnimation) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 1,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  a->Stop();

  const auto reference_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(5000));
  const auto requested_time = fml::TimeDelta::FromMilliseconds(500);
  a->SeekTo(requested_time, reference_time);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
  EXPECT_EQ(a->start_time(), reference_time - requested_time);
}

TEST_F(AnimationTest, SeekToDoesNotSynthesizeSkippedAnimationEvents) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 1000, 0,
                                starlight::TimingFunctionData(), 3,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  a->GetElement()->data_model()->SetStaticEvent("bindEvent", "animationstart",
                                                "onanimationstart");
  a->GetElement()->data_model()->SetStaticEvent(
      "bindEvent", "animationiteration", "onanimationiteration");
  a->GetElement()->data_model()->SetStaticEvent("bindEvent", "animationend",
                                                "onanimationend");

  a->Play(false);
  auto first_frame =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
  a->DoFrame(first_frame);
  tasm_mediator->ClearAnimationEvent();

  auto reference_time =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(5000));
  a->SeekTo(fml::TimeDelta::FromMilliseconds(2500), reference_time);
  a->DoFrame(reference_time);

  EXPECT_TRUE(tasm_mediator->not_received_any_event());
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
}

TEST_F(AnimationTest, SetPausedFreezesAndResumesAtRequestedReferenceTime) {
  auto a = InitTestAnimation();
  auto data = InitAnimationData(lynx::base::String("test_animation"), 3000, 0,
                                starlight::TimingFunctionData(), 2,
                                starlight::AnimationFillModeType::kBoth,
                                starlight::AnimationDirectionType::kNormal,
                                starlight::AnimationPlayStateType::kRunning);
  a->UpdateAnimationData(data);
  animation::MockCSSKeyframeManager animation_delegate(element_.get());
  a->BindDelegate(&animation_delegate);
  a->keyframe_effect()->BindAnimationDelegate(&animation_delegate);

  a->Play(false);
  auto first_frame =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1000));
  a->SampleAt(first_frame);
  // Align the independent Inspector clock with this synthetic test timeline.
  a->SeekTo(fml::TimeDelta::Zero(), first_frame);
  animation_delegate.ClearUTStatus();

  const auto pause_reference =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1500));
  a->SetPaused(true, pause_reference);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);
  EXPECT_EQ(a->pause_time(), pause_reference);
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::FromMilliseconds(500));
  EXPECT_TRUE(animation_delegate.has_request_next_frame());

  animation_delegate.ClearUTStatus();
  const auto resume_reference =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(2500));
  a->SetPaused(false, resume_reference);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
  EXPECT_EQ(a->start_time(), first_frame);
  EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::FromMilliseconds(1000));
  EXPECT_TRUE(animation_delegate.has_request_next_frame());

  a->SetPaused(false, resume_reference);
  EXPECT_EQ(a->total_paused_duration(), fml::TimeDelta::FromMilliseconds(1000));
}

TEST_F(AnimationTest, SetPausedDoesNotForceAnIdleAnimationToStart) {
  auto a = InitTestAnimation();
  const auto pause_reference =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(1500));
  a->SetPaused(true, pause_reference);

  EXPECT_EQ(a->GetState(), animation::Animation::State::kPause);
  EXPECT_EQ(a->GetCurrentTime(), fml::TimeDelta::Zero());
  EXPECT_EQ(a->start_time(), fml::TimePoint::Min());
  EXPECT_EQ(a->pause_time(), fml::TimePoint::Min());

  const auto resume_reference =
      fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromMilliseconds(2500));
  a->SetPaused(false, resume_reference);
  EXPECT_EQ(a->GetState(), animation::Animation::State::kPlay);
  EXPECT_EQ(a->start_time(), fml::TimePoint::Min());
}

namespace {
class BackgroundAnimationDelegate : public animation::AnimationDelegate {
 public:
  void NotifyClientAnimated(StyleMap& styles, CSSValue value,
                            CSSPropertyID id) override {
    ++sample_count;
    styles.insert_or_assign(id, value);
  }
  void UpdateFinalStyleMap(const StyleMap& styles) override { ++apply_count; }
  void SetNeedsAnimationStyleRecalc(const base::String&) override {
    ++clear_count;
  }
  int sample_count{0};
  int apply_count{0};
  int clear_count{0};
};
}  // namespace

class BackgroundAnimationTest : public AnimationTest {
 protected:
  std::shared_ptr<animation::MockAnimation> CreateAnimation(
      long duration, int iterations,
      starlight::AnimationFillModeType fill =
          starlight::AnimationFillModeType::kForwards,
      bool custom_property_only = false) {
    auto animation = InitTestAnimation();
    if (custom_property_only) {
      auto effect = animation::KeyframeEffect::Create();
      effect->SetHasCustomPropertyKeyframes(true);
      animation->SetKeyframeEffect(std::move(effect));
    }
    auto data =
        InitAnimationData("test_animation", duration, 0, {}, iterations, fill,
                          starlight::AnimationDirectionType::kNormal,
                          starlight::AnimationPlayStateType::kRunning);
    animation->UpdateAnimationData(data);
    for (auto event : {"animationstart", "animationiteration", "animationend",
                       "animationcancel", "transitionend"}) {
      element_->data_model()->SetStaticEvent("bindEvent", event, event);
    }
    animation->Play(false);
    return animation;
  }
};

TEST_F(BackgroundAnimationTest, FiniteAnimationFinishesOnForegroundFrame) {
  for (auto fill : {starlight::AnimationFillModeType::kNone,
                    starlight::AnimationFillModeType::kBackwards,
                    starlight::AnimationFillModeType::kForwards,
                    starlight::AnimationFillModeType::kBoth}) {
    for (bool legacy : {false, true}) {
      for (bool custom_only : {false, true}) {
        // Custom properties are sampled by the new styling pipeline.
        if (legacy && custom_only) {
          continue;
        }
        for (long delay : {-250, 250}) {
          SCOPED_TRACE(::testing::Message()
                       << static_cast<int>(fill) << " " << legacy << " "
                       << custom_only << " " << delay);
          auto a = CreateAnimation(1000, 2, fill, custom_only);
          auto data = *a->animation_data();
          data.delay = delay;
          a->UpdateAnimationData(data);
          BackgroundAnimationDelegate delegate;
          a->BindDelegate(&delegate);
          a->keyframe_effect()->BindAnimationDelegate(&delegate);
          a->keyframe_effect()->BindElement(element_.get());
          auto start = fml::TimePoint::FromTicks(10000000000);
          if (legacy) {
            a->DoFrame(start);
          } else {
            a->SampleAt(start);
          }
          // No frames or event-only ticks occur while the page is backgrounded.
          auto end = start + fml::TimeDelta::FromSeconds(5);
          const bool persists =
              fill == starlight::AnimationFillModeType::kForwards ||
              fill == starlight::AnimationFillModeType::kBoth;
          tasm_mediator->ClearAnimationEvent();
          if (legacy) {
            a->DoFrame(end);
            EXPECT_TRUE(tasm_mediator->has_received_animation_end_event());
            EXPECT_FALSE(
                tasm_mediator->has_received_animation_iteration_event());
            EXPECT_EQ(delegate.clear_count, persists ? 0 : 1);
            if (persists) {
              EXPECT_GT(delegate.apply_count, 0);
            }
            tasm_mediator->ClearAnimationEvent();
            a->DoFrame(end);
            EXPECT_TRUE(tasm_mediator->not_received_any_event());
          } else {
            auto result = a->SampleAt(end);
            EXPECT_TRUE(result.should_send_end_event);
            EXPECT_EQ(result.iteration_events_due, 0);
            EXPECT_EQ(result.should_send_start_event, delay > 0);
            EXPECT_EQ(result.should_persist_fill_styles, persists);
            EXPECT_EQ(result.should_clear_fill_styles, !persists);
            if (persists && !custom_only) {
              ASSERT_EQ(result.styles.size(), 1u);
              EXPECT_FLOAT_EQ(result.styles.at(kPropertyIDOpacity).GetNumber(),
                              1.f);
            }
            auto repeated = a->SampleAt(end);
            EXPECT_FALSE(repeated.should_send_start_event);
            EXPECT_FALSE(repeated.should_send_end_event);
            EXPECT_EQ(repeated.iteration_events_due, 0);
            EXPECT_FALSE(repeated.should_persist_fill_styles);
            EXPECT_FALSE(repeated.should_clear_fill_styles);
          }
          EXPECT_EQ(a->GetState(), animation::Animation::State::kStop);
          tasm_mediator->ClearAnimationEvent();
          a->Destroy(false);
          EXPECT_TRUE(tasm_mediator->not_received_any_event());
        }
      }
    }
  }
}

TEST_F(BackgroundAnimationTest, LongFrameGapSendsOneIterationEvent) {
  for (bool legacy : {false, true}) {
    for (bool custom_only : {false, true}) {
      if (legacy && custom_only) {
        continue;
      }
      SCOPED_TRACE(::testing::Message() << legacy << " " << custom_only);
      auto a = CreateAnimation(10, 1000000,
                               starlight::AnimationFillModeType::kForwards,
                               custom_only);
      BackgroundAnimationDelegate delegate;
      a->BindDelegate(&delegate);
      a->keyframe_effect()->BindAnimationDelegate(&delegate);
      auto start = fml::TimePoint::FromTicks(10000000000);
      if (legacy) {
        a->DoFrame(start);
      } else {
        a->SampleAt(start);
      }
      tasm_mediator->ClearAnimationEvent();
      auto resumed = start + fml::TimeDelta::FromSeconds(600);
      if (legacy) {
        a->DoFrame(resumed);
        EXPECT_TRUE(tasm_mediator->only_received_animation_iteration_event());
        EXPECT_DOUBLE_EQ(600.0, tasm_mediator->GetAnimationEventParams()
                                    .Table()
                                    ->GetValue("elapsedTime")
                                    .Number());
      } else {
        auto result = a->SampleAt(resumed);
        EXPECT_EQ(result.iteration_events_due, 1);
        EXPECT_EQ(result.event_timing.iteration_elapsed_time,
                  fml::TimeDelta::FromSeconds(600));
        EXPECT_FALSE(result.should_send_start_event);
        EXPECT_FALSE(result.should_send_end_event);
      }
      tasm_mediator->ClearAnimationEvent();
      auto next = resumed + fml::TimeDelta::FromMilliseconds(10);
      if (legacy) {
        a->DoFrame(next);
        EXPECT_TRUE(tasm_mediator->only_received_animation_iteration_event());
      } else {
        EXPECT_EQ(a->SampleAt(next).iteration_events_due, 1);
      }
    }
  }
}

TEST_F(BackgroundAnimationTest,
       ZeroDurationAnimationFinishesOnForegroundFrame) {
  for (auto fill : {starlight::AnimationFillModeType::kNone,
                    starlight::AnimationFillModeType::kForwards}) {
    auto a =
        CreateAnimation(0, starlight::kInfiniteAnimationIterationCount, fill);
    auto time = fml::TimePoint::FromTicks(10000000000);
    auto result = a->SampleAt(time);
    EXPECT_TRUE(result.should_send_start_event);
    EXPECT_TRUE(result.should_send_end_event);
    EXPECT_EQ(result.iteration_events_due, 0);
    EXPECT_EQ(result.should_persist_fill_styles,
              fill == starlight::AnimationFillModeType::kForwards);
    EXPECT_EQ(result.should_clear_fill_styles,
              fill == starlight::AnimationFillModeType::kNone);
    EXPECT_FALSE(a->SampleAt(time).should_persist_fill_styles);
    EXPECT_FALSE(a->SampleAt(time).should_clear_fill_styles);
  }
}

TEST_F(BackgroundAnimationTest, DummyResolveUsesLatestEventOnlySampleTime) {
  auto a = CreateAnimation(1000, 1);
  BackgroundAnimationDelegate delegate;
  a->BindDelegate(&delegate);
  a->keyframe_effect()->BindAnimationDelegate(&delegate);
  auto start = fml::TimePoint::FromEpochDelta(fml::TimeDelta::FromSeconds(10));
  a->SampleAt(start);
  auto event_time = start + fml::TimeDelta::FromMilliseconds(750);
  a->SampleAt(event_time, true);
  auto dummy = animation::Animation::GetAnimationDummyStartTime();
  auto result = a->SampleAt(dummy);
  ASSERT_EQ(result.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_NEAR(result.styles.at(kPropertyIDOpacity).AsNumber(), 0.75, 0.001);
  EXPECT_FALSE(result.should_send_start_event);
  EXPECT_FALSE(result.should_send_end_event);

  auto end = start + fml::TimeDelta::FromSeconds(1);
  EXPECT_TRUE(a->SampleAt(end, true).should_send_end_event);
  result = a->SampleAt(dummy);
  ASSERT_EQ(result.styles.count(kPropertyIDOpacity), 1u);
  EXPECT_FLOAT_EQ(result.styles.at(kPropertyIDOpacity).GetNumber(), 1.f);
  EXPECT_TRUE(result.should_persist_fill_styles);
  EXPECT_FALSE(result.should_send_start_event);
  EXPECT_FALSE(result.should_send_end_event);
}

TEST_F(BackgroundAnimationTest, TransitionFinishesOnForegroundFrame) {
  for (bool legacy : {false, true}) {
    auto a = CreateAnimation(100, 1);
    BackgroundAnimationDelegate delegate;
    a->keyframe_effect()->BindAnimationDelegate(&delegate);
    a->SetTransitionFlag();
    auto start = fml::TimePoint::FromTicks(10000000000);
    if (legacy) {
      a->DoFrame(start);
    } else {
      a->SampleAt(start);
    }
    auto end = start + fml::TimeDelta::FromSeconds(1);
    tasm_mediator->ClearAnimationEvent();
    if (legacy) {
      a->DoFrame(end);
      EXPECT_STREQ(tasm_mediator->GetAnimationEventType(), "transitionend");
      tasm_mediator->ClearAnimationEvent();
      a->DoFrame(end);
      EXPECT_TRUE(tasm_mediator->not_received_any_event());
    } else {
      auto result = a->SampleAt(end);
      EXPECT_TRUE(result.should_send_end_event);
      EXPECT_FALSE(result.should_persist_fill_styles);
      EXPECT_FLOAT_EQ(result.styles.at(kPropertyIDOpacity).GetNumber(), 1.f);
      EXPECT_FALSE(a->SampleAt(end).should_send_end_event);
    }
  }
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx

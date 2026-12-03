// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/renderer/dom/element_vsync_proxy.h"

#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

#define private public
#include "core/renderer/dom/element_manager.h"
#undef private

#include "base/include/fml/message_loop.h"
#include "core/animation/animation.h"
#include "core/animation/css_keyframe_manager.h"
#include "core/animation/keyframe_effect.h"
#include "core/animation/keyframe_model.h"
#include "core/animation/keyframed_animation_curve.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/fiber/view_element.h"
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

namespace {

constexpr int64_t kFrameDuration = 16000000;  // ns

class AnimationCallbackDelegate : public test::MockTasmDelegate {
 public:
  void SendAnimationEvent(const std::string& type, int tag,
                          const lepus::Value& dict) override {
    MockTasmDelegate::SendAnimationEvent(type, tag, dict);
    if (on_animation_event) {
      on_animation_event(type, tag);
    }
  }

  std::function<void(const std::string&, int)> on_animation_event;
};

class CountingAnimationManager : public animation::CSSKeyframeManager {
 public:
  CountingAnimationManager(Element* element,
                           std::function<void(fml::TimePoint&)> tick)
      : CSSKeyframeManager(element), tick_(std::move(tick)) {}

  void TickAllAnimation(fml::TimePoint& time) override { tick_(time); }

  void AddAnimation(const std::shared_ptr<animation::Animation>& animation) {
    animations_map_.insert_or_assign(animation->name(), animation);
  }

 private:
  std::function<void(fml::TimePoint&)> tick_;
};

class CountingTickElement : public ViewElement {
 public:
  explicit CountingTickElement(ElementManager* manager,
                               bool with_animation = true)
      : ViewElement(manager) {
    MarkAttached();
    if (!with_animation) {
      return;
    }
    css_keyframe_manager_ = std::make_unique<CountingAnimationManager>(
        this, [this](fml::TimePoint& time) { ++tick_count; });
  }

  void TickElement(fml::TimePoint& time) override {
    ++element_tick_count;
    last_element_tick_time = time;
  }

  void AddAnimation(const std::shared_ptr<animation::Animation>& animation) {
    static_cast<CountingAnimationManager*>(css_keyframe_manager_.get())
        ->AddAnimation(animation);
  }

  void TickAnimation(const std::shared_ptr<animation::Animation>& animation) {
    css_keyframe_manager_ = std::make_unique<CountingAnimationManager>(
        this, [this, animation](fml::TimePoint& time) {
          ++tick_count;
          animation->DoFrame(time);
        });
  }

  int tick_count{0};
  int element_tick_count{0};
  fml::TimePoint last_element_tick_time{fml::TimePoint::Min()};
};

class TestVSyncMonitor : public base::VSyncMonitor {
 public:
  TestVSyncMonitor() = default;
  ~TestVSyncMonitor() override = default;

  void RequestVSync() override { ++request_count; }

  void TriggerVsync() {
    OnVSync(current_, current_ + kFrameDuration);
    current_ += kFrameDuration;
  }

  void TriggerVsyncAt(int64_t frame_start) {
    OnVSync(frame_start, frame_start + kFrameDuration);
  }

  int request_count{0};

 private:
  int64_t current_ = kFrameDuration;
};

}  // namespace

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;

class ElementVsyncProxyTest : public ::testing::Test {
 public:
  ElementVsyncProxyTest() {}
  ~ElementVsyncProxyTest() override {}
  std::unique_ptr<lynx::tasm::ElementManager> manager;
  std::shared_ptr<::testing::NiceMock<AnimationCallbackDelegate>> tasm_mediator;
  std::shared_ptr<TestVSyncMonitor> vsync_monitor_;

  static void SetUpTestSuite() { base::UIThread::Init(); }

  void SetUp() override {
    LynxEnvConfig lynx_env_config(kWidth, kHeight, kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator =
        std::make_shared<::testing::NiceMock<AnimationCallbackDelegate>>();
    manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<MockPaintingContext>(), tasm_mediator.get(),
        lynx_env_config);
    manager->enable_pause_element_vsync_in_background_ = true;
    auto config = std::make_shared<PageConfig>();
    config->SetEnableZIndex(true);
    manager->SetConfig(config);
    vsync_monitor_ = std::make_shared<TestVSyncMonitor>();
    vsync_monitor_->BindToCurrentThread();
    manager->vsync_monitor() = vsync_monitor_;
  }

  std::shared_ptr<animation::Animation> AddBackgroundAnimation(
      CountingTickElement* element, const char* name, long duration,
      int iterations = -1, long delay = 0) {
    auto animation = std::make_shared<animation::Animation>(name);
    animation->BindElement(element);
    auto effect = animation::KeyframeEffect::Create();
    effect->SetHasCustomPropertyKeyframes(true);
    animation->SetKeyframeEffect(std::move(effect));
    starlight::AnimationData data;
    data.duration = duration;
    data.iteration_count = iterations;
    data.delay = delay;
    animation->UpdateAnimationData(data);
    animation->Play(false);
    element->AddAnimation(animation);
    return animation;
  }

  void RunTimer(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  }

  void AddEndingAnimation(CountingTickElement* element, fml::TimePoint start) {
    auto animation = std::make_shared<animation::Animation>("remove-node");
    animation->BindElement(element);
    auto effect = animation::KeyframeEffect::Create();
    auto curve = animation::KeyframedOpacityAnimationCurve::Create();
    curve->SetElement(element);
    curve->type_ = animation::AnimationCurve::CurveType::OPACITY;
    for (float value : {0.f, 1.f}) {
      auto frame = gfx::FloatKeyframe::Create(
          fml::TimeDelta::FromSecondsF(value), nullptr);
      frame->SetValue(value);
      curve->AddKeyframe(std::move(frame));
    }
    effect->AddKeyframeModel(
        animation::KeyframeModel::Create(std::move(curve)));
    animation->SetKeyframeEffect(std::move(effect));
    starlight::AnimationData data;
    data.duration = 100;
    data.iteration_count = 1;
    animation->UpdateAnimationData(data);
    animation->Play(false);
    element->data_model()->SetStaticEvent("bindEvent", "animationend", "end");
    animation->DoFrame(start);
    element->TickAnimation(animation);
  }

  std::shared_ptr<ElementVsyncProxy> InitTestVSyncProxy() {
    return std::make_shared<ElementVsyncProxy>(manager.get(), vsync_monitor_);
  }
};

TEST_F(ElementVsyncProxyTest, RequestNextFrame) {
  auto test_vsync_proxy = InitTestVSyncProxy();
  EXPECT_TRUE(!test_vsync_proxy->HasRequestedNextFrame());
  test_vsync_proxy->RequestNextFrame();
  EXPECT_TRUE(test_vsync_proxy->HasRequestedNextFrame());
  const auto before = fml::TimePoint::Now();
  // The test monitor deliberately uses a different clock epoch.
  vsync_monitor_->TriggerVsync();
  EXPECT_TRUE(!test_vsync_proxy->HasRequestedNextFrame());
  EXPECT_GE(test_vsync_proxy->last_tick_time(), before);
  EXPECT_LE(test_vsync_proxy->last_tick_time(), fml::TimePoint::Now());
}

TEST_F(ElementVsyncProxyTest, CustomVSyncKeepsInjectedFrameTime) {
  class CustomVSyncSource : public base::VSyncMonitorPlatformImpl {
   public:
    void RequestVSync(Callback callback) override {
      callback_ = std::move(callback);
    }

    void Trigger(int64_t frame_start, int64_t frame_end) {
      ASSERT_TRUE(callback_);
      auto callback = std::move(callback_);
      callback(frame_start, frame_end);
    }

   private:
    Callback callback_;
  };

  auto source = std::make_shared<CustomVSyncSource>();
  auto custom_vsync_monitor = std::make_shared<base::VSyncMonitor>(source);
  custom_vsync_monitor->BindToCurrentThread();
  auto test_vsync_proxy =
      std::make_shared<ElementVsyncProxy>(manager.get(), custom_vsync_monitor);

  const auto injected_time =
      fml::TimePoint::Now() - fml::TimeDelta::FromSeconds(2);
  test_vsync_proxy->SetMinFrameTime(fml::TimePoint::Now());
  test_vsync_proxy->RequestNextFrame();
  const int64_t frame_start = injected_time.ToEpochDelta().ToNanoseconds();
  source->Trigger(frame_start, frame_start + kFrameDuration);
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();

  EXPECT_EQ(test_vsync_proxy->last_tick_time(), injected_time);
}

TEST_F(ElementVsyncProxyTest, SetPreferredFps) {
  auto test_vsync_proxy = InitTestVSyncProxy();
  test_vsync_proxy->set_preferred_fps("high");
  EXPECT_EQ(test_vsync_proxy->preferred_fps(), "high");
}

TEST_F(ElementVsyncProxyTest, TickAllElement) {
  auto test_vsync_proxy = InitTestVSyncProxy();
  test_vsync_proxy->set_preferred_fps("low");
  auto time1 = fml::TimePoint::Now();
  test_vsync_proxy->TickAllElement(time1);
  test_vsync_proxy->set_preferred_fps("auto");
  auto time2 = fml::TimePoint::Now();
  test_vsync_proxy->TickAllElement(time2);
}

TEST_F(ElementVsyncProxyTest, AnimationCallbackDeletesPendingElement) {
  auto first = fml::AdoptRef(new CountingTickElement(manager.get()));
  auto removed = fml::AdoptRef(new CountingTickElement(manager.get()));
  // Frame requests are ordered by pointer, not by insertion order.
  if (std::less<Element*>()(removed.get(), first.get())) {
    std::swap(first, removed);
  }
  const auto removed_id = removed->impl_id();
  auto removed_weak = removed->WeakFromThis();
  auto detached = fml::AdoptRef(new CountingTickElement(manager.get()));
  detached->MarkDetached();
  fml::RefPtr<CountingTickElement> added;
  auto time = fml::TimePoint::Now();
  AddEndingAnimation(first.get(), time);
  int callbacks = 0;
  tasm_mediator->on_animation_event = [&](const std::string& type, int tag) {
    ASSERT_EQ(type, "animationend");
    ASSERT_EQ(tag, first->impl_id());
    ++callbacks;
    removed = nullptr;
    EXPECT_FALSE(removed_weak);
    EXPECT_EQ(manager->node_manager()->Get(removed_id), nullptr);
    added = fml::AdoptRef(new CountingTickElement(manager.get()));
    manager->RequestNextFrame(added.get());
  };
  manager->RequestNextFrame(first.get());
  manager->RequestNextFrame(removed.get());
  manager->RequestNextFrame(detached.get());
  time = time + fml::TimeDelta::FromMilliseconds(100);
  manager->TickAllElement(time);

  ASSERT_EQ(callbacks, 1);
  EXPECT_EQ(first->tick_count, 1);
  EXPECT_EQ(detached->element_tick_count, 0);
  ASSERT_TRUE(added);
  EXPECT_EQ(added->element_tick_count, 0);
  EXPECT_EQ(added->tick_count, 0);
  time = time + fml::TimeDelta::FromMilliseconds(16);
  manager->TickAllElement(time);
  EXPECT_EQ(added->element_tick_count, 1);
  EXPECT_EQ(added->tick_count, 1);
}

TEST_F(ElementVsyncProxyTest, AnimationCallbackReleasesCurrentElement) {
  auto element = fml::AdoptRef(new CountingTickElement(manager.get()));
  const auto id = element->impl_id();
  auto weak = element->WeakFromThis();
  auto time = fml::TimePoint::Now();
  AddEndingAnimation(element.get(), time);
  int callbacks = 0;
  tasm_mediator->on_animation_event = [&](const std::string& type, int tag) {
    ASSERT_EQ(type, "animationend");
    ASSERT_EQ(tag, id);
    ++callbacks;
    element->MarkDetached();
    element = nullptr;
    // The in-flight tick owns the element until the callback unwinds.
    EXPECT_TRUE(weak);
  };
  manager->RequestNextFrame(element.get());
  time = time + fml::TimeDelta::FromMilliseconds(100);
  manager->TickAllElement(time);

  EXPECT_EQ(callbacks, 1);
  EXPECT_FALSE(weak);
  EXPECT_EQ(manager->node_manager()->Get(id), nullptr);
}

TEST_F(ElementVsyncProxyTest, StoppedPageIgnoresQueuedFrame) {
  auto element = fml::AdoptRef(new CountingTickElement(manager.get()));
  manager->RequestNextFrame(element.get());
  vsync_monitor_->TriggerVsync();
  ASSERT_EQ(element->tick_count, 1);

  manager->RequestNextFrame(element.get());
  manager->StopAnimationVsync();
  // The page and its proxy are still alive when the queued callback runs.
  vsync_monitor_->TriggerVsync();
  EXPECT_EQ(element->tick_count, 1);

  manager->RequestNextFrame(element.get());
  vsync_monitor_->TriggerVsync();
  EXPECT_EQ(element->tick_count, 1);
}

TEST_F(ElementVsyncProxyTest, StoppedPageCannotCreateAnimationVsync) {
  auto element = fml::AdoptRef(new CountingTickElement(manager.get()));
  manager->StopAnimationVsync();
  manager->RequestNextFrame(element.get());
  vsync_monitor_->TriggerVsync();
  EXPECT_EQ(element->tick_count, 0);
}

TEST_F(ElementVsyncProxyTest, InvalidatedProxyCannotRequestNextFrame) {
  auto proxy = InitTestVSyncProxy();
  proxy->RequestNextFrame();
  proxy->Invalidate();
  manager.reset();

  // A retained proxy must not dereference its former manager.
  vsync_monitor_->TriggerVsync();
  proxy->RequestNextFrame();
  EXPECT_FALSE(proxy->HasRequestedNextFrame());
}

TEST_F(ElementVsyncProxyTest, BackgroundDefersElementFramesUntilForeground) {
  for (bool with_animation : {false, true}) {
    SCOPED_TRACE(with_animation);
    const auto requests = vsync_monitor_->request_count;
    auto element =
        fml::AdoptRef(new CountingTickElement(manager.get(), with_animation));
    manager->RequestNextFrame(element.get());
    // Rapid foreground/background switches reuse the outstanding native frame.
    manager->SetElementVsyncPaused(true);
    manager->SetElementVsyncPaused(false);
    manager->SetElementVsyncPaused(true);
    vsync_monitor_->TriggerVsync();
    for (int i = 0; i < 100; ++i) {
      manager->RequestNextFrame(element.get());
    }
    EXPECT_EQ(vsync_monitor_->request_count, requests + 1);
    EXPECT_EQ(element->tick_count, 0);
    EXPECT_EQ(element->element_tick_count, 0);

    manager->SetElementVsyncPaused(false);
    EXPECT_EQ(vsync_monitor_->request_count, requests + 2);
    vsync_monitor_->TriggerVsync();
    EXPECT_EQ(element->element_tick_count, 1);
    EXPECT_EQ(element->tick_count, with_animation ? 1 : 0);
  }
}

TEST_F(ElementVsyncProxyTest, BackgroundDefersFiniteAnimationEvents) {
  auto element = fml::AdoptRef(new CountingTickElement(manager.get()));
  auto animation = AddBackgroundAnimation(element.get(), "finite", 100, 3);
  element->data_model()->SetStaticEvent("bindEvent", "animationstart", "start");
  element->data_model()->SetStaticEvent("bindEvent", "animationend", "end");
  auto start = fml::TimePoint::Now() - fml::TimeDelta::FromSeconds(1);
  animation->SampleAt(start);
  manager->SetElementVsyncPaused(true);
  manager->RequestNextFrame(element.get());
  RunTimer(20);
  EXPECT_TRUE(tasm_mediator->not_received_any_event());
  EXPECT_EQ(element->tick_count, 0);
  EXPECT_EQ(element->element_tick_count, 0);
  EXPECT_EQ(vsync_monitor_->request_count, 0);

  manager->SetElementVsyncPaused(false);
  EXPECT_EQ(vsync_monitor_->request_count, 1);
  vsync_monitor_->TriggerVsync();
  EXPECT_EQ(element->tick_count, 1);
  auto result = animation->SampleAt(element->last_element_tick_time);
  EXPECT_TRUE(result.should_send_end_event);
  EXPECT_FALSE(animation->SampleAt(element->last_element_tick_time)
                   .should_send_end_event);
}

TEST_F(ElementVsyncProxyTest, ResumeSendsOneIterationEvent) {
  for (auto origin : {animation::Animation::Origin::kCSSAnimation,
                      animation::Animation::Origin::kWebAnimation}) {
    for (int iterations :
         {-1, starlight::kInfiniteAnimationIterationCount, 1000000}) {
      SCOPED_TRACE(::testing::Message()
                   << static_cast<int>(origin) << " " << iterations);
      manager->SetElementVsyncPaused(true);
      auto element = fml::AdoptRef(new CountingTickElement(manager.get()));
      auto animation =
          AddBackgroundAnimation(element.get(), "background", 10, iterations);
      animation->SetOrigin(origin);
      auto start = fml::TimePoint::Now() - fml::TimeDelta::FromSeconds(600);
      animation->SampleAt(start);
      const auto requests = vsync_monitor_->request_count;
      manager->RequestNextFrame(element.get());
      EXPECT_EQ(vsync_monitor_->request_count, requests);

      auto before_resume = fml::TimePoint::Now();
      manager->SetElementVsyncPaused(false);
      // The animation clock continues across the VSync pause.
      EXPECT_EQ(animation->start_time(), start);
      auto stale_frame = before_resume - fml::TimeDelta::FromMilliseconds(100);
      vsync_monitor_->TriggerVsyncAt(
          stale_frame.ToEpochDelta().ToNanoseconds());
      EXPECT_GE(element->last_element_tick_time, before_resume);
      auto result = animation->SampleAt(element->last_element_tick_time);
      EXPECT_FALSE(result.should_send_start_event);
      EXPECT_EQ(result.iteration_events_due, 1);
      EXPECT_EQ(animation->SampleAt(element->last_element_tick_time)
                    .iteration_events_due,
                0);
      auto next_iteration = element->last_element_tick_time +
                            fml::TimeDelta::FromMilliseconds(10);
      EXPECT_EQ(animation->SampleAt(next_iteration).iteration_events_due, 1);
    }
  }
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx

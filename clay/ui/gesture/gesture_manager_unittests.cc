// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <functional>
#include <future>
#include <memory>
#include <vector>

#include "base/include/fml/synchronization/waitable_event.h"
#include "base/include/fml/thread.h"
#include "clay/gfx/scroll_direction.h"
#include "clay/ui/event/gesture_event.h"
#include "clay/ui/gesture/arena_manager.h"
#include "clay/ui/gesture/drag_gesture_recognizer.h"
#include "clay/ui/gesture/gesture_manager.h"
#include "clay/ui/gesture/long_press_gesture_recognizer.h"
#include "clay/ui/gesture/macros.h"
#include "clay/ui/gesture/multi_tap_gesture_recognizer.h"
#if OS_HARMONY
#include "clay/ui/gesture/platform_view_gesture_recognizer.h"
#endif
#include "clay/ui/gesture/tap_gesture_recognizer.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {

namespace testing {

constexpr uint64_t kFastMoveTime = 1000ul;      // in micro second
constexpr uint64_t kLongPressTimeout = 1000ul;  // in milli second

static int ID() {
  static int id = 0;
  return id++;
}

PointerEvent CreateSinglePointer(int pointer_id, PointerEvent::EventType type,
                                 FloatPoint position = FloatPoint()) {
  PointerEvent pointer(type);
  pointer.buttons = PointerEvent::kPrimary;
  pointer.pointer_id = pointer_id;
  pointer.position = position;
  return pointer;
}

std::vector<PointerEvent> CreatePointer(int pointer_id,
                                        PointerEvent::EventType type,
                                        FloatPoint position = FloatPoint()) {
  return {CreateSinglePointer(pointer_id, type, position)};
}

void MovePointer(PointerEvent& pointer, const FloatSize& delta,
                 uint64_t time_elapsed) {
  pointer.type = PointerEvent::EventType::kMoveEvent;
  pointer.delta = delta;
  pointer.position.MoveBy(delta);
  pointer.timestamp += time_elapsed;
}

void UpPointer(PointerEvent& pointer) {
  pointer.type = PointerEvent::EventType::kUpEvent;
  pointer.delta = FloatSize();
}

#define MOVE_MULTI_STEPS(steps, args...) \
  for (int i = 0; i < steps; ++i) {      \
    MovePointer(args);                   \
  }

// Default target do nothing.
class MockHitTestTargetBase : public HitTestTarget {
 public:
  virtual ~MockHitTestTargetBase() = default;
  void HandleEvent(const PointerEvent& event) override {}
  bool HasDragGestureRecognizer(ScrollDirection direction) const override {
    return false;
  }
  bool HasTapGestureRecognizer() const override { return false; }
  bool HasLongPressGestureRecognizer() const override { return false; }
  bool HasTapEvent() const override { return false; }
  bool HasLongPressEvent() const override { return false; }
  bool ShouldBlockNativeEvent() const override { return false; }
};

class MultiRecognizerHitTestTarget : public MockHitTestTargetBase {
 public:
  void HandleEvent(const PointerEvent& event) override {
    if (event.type == PointerEvent::EventType::kMoveEvent ||
        event.type == PointerEvent::EventType::kPanZoomUpdateEvent) {
      ++move_events_;
    }
    if (event.type == PointerEvent::EventType::kDownEvent ||
        event.type == PointerEvent::EventType::kPanZoomStartEvent) {
      for (const auto& recognizer : recognizers_) {
        recognizer->AddPointer(event);
      }
    }
  }

  int move_events_ = 0;
  std::list<std::unique_ptr<GestureRecognizer>> recognizers_;
};

class ConsumeSlideHitTestTarget : public MockHitTestTargetBase {
 public:
  explicit ConsumeSlideHitTestTarget(SlideDirection direction)
      : direction_(direction) {}

  SlideDirection GetConsumeSlideEventDirection() const override {
    return direction_;
  }

 private:
  SlideDirection direction_;
};

class TestArenaMember : public ArenaMember {
 public:
  fml::WeakPtr<ArenaMember> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }

  void OnGestureAccepted(int pointer_id) override { ++accepted_count; }

  void OnGestureRejected(int pointer_id) override { ++rejected_count; }

  const char* GetMemberTag() const override { return "TestArenaMember"; }

  int accepted_count = 0;
  int rejected_count = 0;
};

class MockHitTestable : public HitTestable {
 public:
  MockHitTestable() = default;
  virtual ~MockHitTestable() = default;

  bool HitTest(const PointerEvent& event, HitTestResult& result) override {
    result = hit_test_result_;
    return true;
  }

  // Simplify hit test process.
  HitTestResult hit_test_result_;
};

class GestureManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    thread_ = std::make_unique<fml::Thread>("gesture");
    fml::AutoResetWaitableEvent latch;
    task_runner()->PostTask([&]() {
      hit_test_root_.reset(new MockHitTestable());
      gesture_manager_.reset(new GestureManager());
      latch.Signal();
    });
    latch.Wait();
  }

  void TearDown() override {
    fml::AutoResetWaitableEvent latch;
    task_runner()->PostTask([&]() {
      hit_test_root_.reset();
      gesture_manager_.reset();
      latch.Signal();
    });
    latch.Wait();
    thread_ = nullptr;
  }

  fml::RefPtr<fml::TaskRunner> task_runner() {
    return thread_->GetTaskRunner();
  }

  void AddHitTestTarget(HitTestTarget* target) {
    hit_test_root_->hit_test_result_.emplace_back(
        target->GetHitTestTargetWeakPtr());
  }

  void ClearHitTestTarget() { hit_test_root_->hit_test_result_.clear(); }

  GestureManager* gesture_manager() { return gesture_manager_.get(); }

  HitTestable* root() { return hit_test_root_.get(); }

 private:
  std::unique_ptr<MockHitTestable> hit_test_root_;
  std::unique_ptr<GestureManager> gesture_manager_;

  // long press or double tap needs timer.
  std::unique_ptr<fml::Thread> thread_;
};

// Test with abnormal case like pointers are not come by sequence.
// For example, Up/Move comes before Down. Or event with type Unknown.
// No crash is what we want.
TEST_F(GestureManagerTest, Exception_Test) {
  int pointer_id = ID();

  auto pointers =
      CreatePointer(pointer_id, PointerEvent::EventType::kUnkownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  auto pointers2 =
      CreatePointer(pointer_id, PointerEvent::EventType::kMoveEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers2);
  auto pointers3 = CreatePointer(pointer_id, PointerEvent::EventType::kUpEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers3);
  auto pointers4 =
      CreatePointer(pointer_id, PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers4);
  auto pointers5 = CreatePointer(pointer_id, PointerEvent::EventType::kUpEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers5);
}

class ResponsiveTarget : public MockHitTestTargetBase {
 public:
  bool HasTapEvent() const override { return tap; }
  bool HasLongPressEvent() const override { return long_press; }
  SlideDirection GetConsumeSlideEventDirection() const override {
    return slide_direction;
  }
  ScrollableDirection GetScrollableDirection() const override {
    return direction;
  }

  ScrollableDirection direction = ScrollableDirection::kNone;
  bool tap = false;
  bool long_press = false;
  SlideDirection slide_direction = SlideDirection::kNone;
};

TEST_F(GestureManagerTest, MoveUpdatesDirectionButRefreshRechecksStaticFlags) {
  ResponsiveTarget child, parent;
  child.tap = true;
  child.direction = ScrollableDirection::kUpwards;
  parent.long_press = true;
  parent.slide_direction = SlideDirection::kLeft;
  parent.SetInterceptGesture(true);
  parent.direction = ScrollableDirection::kLeftwards;
  AddHitTestTarget(&child);
  AddHitTestTarget(&parent);
  auto events = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), events);
  const auto& flags = gesture_manager()->GetHitTestResponsiveResult();
  EXPECT_EQ(static_cast<ScrollableDirection>(flags.scrollable_direction),
            ScrollableDirection::kUpwards | ScrollableDirection::kLeftwards);
  EXPECT_TRUE(flags.tappable);
  EXPECT_TRUE(flags.should_block_native_event);
  EXPECT_TRUE(flags.has_longpress_event);
  EXPECT_TRUE(flags.has_consume_slide_event);

  child.tap = parent.long_press = false;
  parent.slide_direction = SlideDirection::kNone;
  parent.SetInterceptGesture(false);
  child.direction = ScrollableDirection::kNone;
  parent.direction = ScrollableDirection::kRightwards;
  MovePointer(events.front(), {1, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(static_cast<ScrollableDirection>(flags.scrollable_direction),
            ScrollableDirection::kRightwards);
  EXPECT_TRUE(flags.tappable);
  EXPECT_TRUE(flags.should_block_native_event);
  EXPECT_TRUE(flags.has_longpress_event);
  EXPECT_TRUE(flags.has_consume_slide_event);

  gesture_manager()->RefreshHitTestTargetResponsive();
  EXPECT_EQ(static_cast<ScrollableDirection>(flags.scrollable_direction),
            ScrollableDirection::kRightwards);
  EXPECT_FALSE(flags.tappable);
  EXPECT_FALSE(flags.should_block_native_event);
  EXPECT_FALSE(flags.has_longpress_event);
  EXPECT_FALSE(flags.has_consume_slide_event);
}

TEST_F(GestureManagerTest, SharedTargetKeepsInterceptionUntilLastPointerEnds) {
  ResponsiveTarget shared, first_only, second_only;
  shared.SetInterceptGesture(true);
  first_only.SetInterceptGesture(true);
  first_only.tap = true;
  second_only.long_press = true;
  AddHitTestTarget(&first_only);
  AddHitTestTarget(&shared);
  auto first = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), first);
  ClearHitTestTarget();
  AddHitTestTarget(&shared);
  AddHitTestTarget(&second_only);
  auto second = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), second);

  gesture_manager()->RefreshHitTestTargetResponsive();
  const auto& flags = gesture_manager()->GetHitTestResponsiveResult();
  EXPECT_TRUE(flags.tappable);
  EXPECT_TRUE(flags.has_longpress_event);
  first.front().type = PointerEvent::EventType::kCancel;
  gesture_manager()->HandlePointerEvents(root(), first);
  EXPECT_FALSE(first_only.ShouldInterceptGesture());
  EXPECT_TRUE(shared.ShouldInterceptGesture());
  EXPECT_TRUE(gesture_manager()->ShouldInterceptGesture());
  EXPECT_FALSE(flags.tappable);
  EXPECT_TRUE(flags.has_longpress_event);
  UpPointer(second.front());
  gesture_manager()->HandlePointerEvents(root(), second);
  EXPECT_FALSE(shared.ShouldInterceptGesture());
  EXPECT_FALSE(gesture_manager()->ShouldInterceptGesture());
  EXPECT_FALSE(flags.has_longpress_event);
}

TEST_F(GestureManagerTest, DispatchSkipsTargetDestroyedByEarlierCallback) {
  struct Target : ResponsiveTarget {
    std::function<void()> on_move;
    void HandleEvent(const PointerEvent& event) override {
      if (event.type == PointerEvent::EventType::kMoveEvent) {
        on_move();
      }
    }
  };
  Target first, last;
  auto middle = std::make_unique<Target>();
  middle->tap = true;
  std::vector<int> visited;
  first.on_move = [&] {
    visited.push_back(1);
    middle.reset();
  };
  middle->on_move = [&] { visited.push_back(2); };
  last.on_move = [&] { visited.push_back(3); };
  AddHitTestTarget(&first);
  AddHitTestTarget(middle.get());
  AddHitTestTarget(&last);
  auto events = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), events);
  ASSERT_TRUE(gesture_manager()->GetHitTestResponsiveResult().tappable);
  MovePointer(events.front(), {1, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(visited, (std::vector<int>{1, 3}));
  gesture_manager()->RefreshHitTestTargetResponsive();
  EXPECT_FALSE(gesture_manager()->GetHitTestResponsiveResult().tappable);
}

TEST(ArenaManagerTest, AddDropsStaleClosedArenaBeforeReusingPointer) {
  ArenaManager arena_manager;
  int pointer_id = ID();
  auto down_event =
      CreateSinglePointer(pointer_id, PointerEvent::EventType::kDownEvent);

  arena_manager.SetHasOuterGestures(true);
  {
    TestArenaMember member;
    arena_manager.Add(pointer_id, member.GetWeakPtr());
    arena_manager.Close(down_event);
  }

  arena_manager.SetHasOuterGestures(false);
  TestArenaMember new_member;
  arena_manager.Add(pointer_id, new_member.GetWeakPtr());
  arena_manager.Close(down_event);

  EXPECT_EQ(new_member.accepted_count, 1);
  EXPECT_EQ(new_member.rejected_count, 0);
}

#if OS_HARMONY
class PlatformRecognizerHitTestTarget : public MockHitTestTargetBase {
 public:
  explicit PlatformRecognizerHitTestTarget(ArenaManager* manager)
      : recognizer(manager) {}
  void HandleEvent(const PointerEvent& event) override {
    if (event.type == PointerEvent::EventType::kDownEvent) {
      recognizer.AddPointer(event);
    }
  }
  PlatformViewGestureRecognizer recognizer;
};

TEST_F(GestureManagerTest, PlatformRejectAllowsWaitingDrag) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  auto native = std::make_unique<PlatformRecognizerHitTestTarget>(
      gesture_manager()->arena_manager());
  auto* proxy = &native->recognizer;
  AddHitTestTarget(native.get());
  auto drag =
      std::make_unique<VerticalDragGestureRecognizer>(gesture_manager());
  int starts = 0;
  drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto events = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  const int pointer = events[0].pointer_id;
  gesture_manager()->HandlePointerEvents(root(), events);
  ASSERT_TRUE(proxy->HasPendingPointer(pointer));
  MovePointer(events[0], {0, 100}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(starts, 0);
  EXPECT_TRUE(proxy->UpdateDecision(pointer, GestureDisposition::kReject));
  EXPECT_EQ(starts, 1);
  UpPointer(events[0]);
  gesture_manager()->HandlePointerEvents(root(), events);
}

TEST_F(GestureManagerTest, PlatformRejectAfterUpDoesNotAcceptEndedDrag) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  auto native = std::make_unique<PlatformRecognizerHitTestTarget>(
      gesture_manager()->arena_manager());
  auto* proxy = &native->recognizer;
  AddHitTestTarget(native.get());
  auto drag =
      std::make_unique<VerticalDragGestureRecognizer>(gesture_manager());
  int starts = 0;
  int cancels = 0;
  drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto events = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  const int pointer = events[0].pointer_id;
  gesture_manager()->HandlePointerEvents(root(), events);
  MovePointer(events[0], {0, 100}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(starts, 0);
  UpPointer(events[0]);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(cancels, 1);
  ASSERT_TRUE(proxy->HasPendingPointer(pointer));
  EXPECT_TRUE(proxy->UpdateDecision(pointer, GestureDisposition::kReject));
  EXPECT_EQ(starts, 0);
}

TEST_F(GestureManagerTest, PlatformRejectAfterCancelDoesNotAcceptEndedDrag) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  auto native = std::make_unique<PlatformRecognizerHitTestTarget>(
      gesture_manager()->arena_manager());
  auto* proxy = &native->recognizer;
  AddHitTestTarget(native.get());
  auto drag =
      std::make_unique<VerticalDragGestureRecognizer>(gesture_manager());
  int starts = 0;
  int cancels = 0;
  drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto events = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  const int pointer = events[0].pointer_id;
  gesture_manager()->HandlePointerEvents(root(), events);
  MovePointer(events[0], {0, 100}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(starts, 0);
  events[0].type = PointerEvent::EventType::kCancel;
  gesture_manager()->HandlePointerEvents(root(), events);
  EXPECT_EQ(cancels, 1);
  ASSERT_TRUE(proxy->HasPendingPointer(pointer));
  EXPECT_TRUE(proxy->UpdateDecision(pointer, GestureDisposition::kReject));
  EXPECT_EQ(starts, 0);
}
#endif

TEST_F(GestureManagerTest, NoConflict_Tap_Test) {
  auto empty_target = std::make_unique<MockHitTestTargetBase>();
  AddHitTestTarget(empty_target.get());

  auto target_with_tap = std::make_unique<MultiRecognizerHitTestTarget>();
  auto tap_recognizer =
      std::make_unique<TapGestureRecognizer>(gesture_manager());
  bool tapped = false;
  tap_recognizer->SetTapUpCallback(
      [&tapped](const PointerEvent& pointer) { tapped = true; });
  target_with_tap->recognizers_.emplace_back(std::move(tap_recognizer));
  AddHitTestTarget(target_with_tap.get());

  {
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];

    gesture_manager()->HandlePointerEvents(root(), pointers);
    // Although tap recognizer has already won, tap shouldn't callback until
    // up.
    EXPECT_TRUE(!tapped);

    MovePointer(pointer, FloatSize(1.f, 1.f), kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(!tapped);

    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(tapped);
  }

  // Test drift too much.
  {
    tapped = false;
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];

    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, FloatSize(100.f, 0.f), kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, FloatSize(-100.f, 0.f), kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(!tapped);
  }
}

TEST_F(GestureManagerTest, PointerDownAfterHitTestListenerRunsForRecognizer) {
  auto target_with_tap = std::make_unique<MultiRecognizerHitTestTarget>();
  auto tap_recognizer =
      std::make_unique<TapGestureRecognizer>(gesture_manager());
  target_with_tap->recognizers_.emplace_back(std::move(tap_recognizer));
  AddHitTestTarget(target_with_tap.get());

  int pointer_down_after_hit_test_count = 0;
  size_t last_hit_test_size = 0;

  gesture_manager()->SetListenerForPointerDownAfterHitTest(
      [&](const PointerEvent&, const HitTestResult& hit_test_result) {
        ++pointer_down_after_hit_test_count;
        last_hit_test_size = hit_test_result.size();
      });

  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers);

  EXPECT_EQ(pointer_down_after_hit_test_count, 1);
  EXPECT_EQ(last_hit_test_size, 1u);
}

TEST_F(GestureManagerTest, AggregatesConsumeSlideEventDirections) {
  auto horizontal_target =
      std::make_unique<ConsumeSlideHitTestTarget>(SlideDirection::kHorizontal);
  auto vertical_target =
      std::make_unique<ConsumeSlideHitTestTarget>(SlideDirection::kVertical);
  AddHitTestTarget(horizontal_target.get());
  AddHitTestTarget(vertical_target.get());

  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers);

  const auto& result = gesture_manager()->GetHitTestResponsiveResult();
  EXPECT_TRUE(result.has_consume_slide_event);
  EXPECT_EQ(result.GetConsumeSlideEventDirection(), SlideDirection::kAll);
}

enum LongPressStatus : uint32_t {
  kNoLongPressStatus = 0,
  kLongPressDown = 1 << 0,
  kLongPressStart = 1 << 1,
  kLongPressMove = 1 << 2,
  kLongPressEnd = 1 << 3,
  kLongPressCancel = 1 << 4,
};

TEST_F(GestureManagerTest, NoConflict_Long_Press_Test) {
  constexpr float kDriftTolerance = 20.f;
  fml::AutoResetWaitableEvent latch;
  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  std::unique_ptr<MockHitTestTargetBase> empty_target;
  std::unique_ptr<MultiRecognizerHitTestTarget> hit_test_target;
  std::unique_ptr<LongPressGestureRecognizer> long_press_recognizer;
  LongPressStatus long_press_status = kNoLongPressStatus;
  LongPressStatus expected_status = kLongPressDown;

  task_runner()->PostTask([&, this]() {
    empty_target = std::make_unique<MockHitTestTargetBase>();
    AddHitTestTarget(empty_target.get());

    hit_test_target = std::make_unique<MultiRecognizerHitTestTarget>();
    long_press_recognizer = std::make_unique<LongPressGestureRecognizer>(
        gesture_manager(), kLongPressTimeout);
    long_press_recognizer->SetTaskRunner(task_runner());
    long_press_recognizer->SetDriftTolerance(kDriftTolerance);
    long_press_recognizer->SetLongPressDownCallback(
        [&long_press_status](const PointerEvent&) {
          long_press_status =
              static_cast<LongPressStatus>(long_press_status | kLongPressDown);
        });
    long_press_recognizer->SetLongPressStartCallback(
        [&long_press_status](const PointerEvent&) {
          long_press_status =
              static_cast<LongPressStatus>(long_press_status | kLongPressStart);
        });
    long_press_recognizer->SetLongPressMoveCallback(
        [&long_press_status](const PointerEvent&) {
          long_press_status =
              static_cast<LongPressStatus>(long_press_status | kLongPressMove);
        });
    long_press_recognizer->SetLongPressEndCallback(
        [&long_press_status](const PointerEvent&) {
          long_press_status =
              static_cast<LongPressStatus>(long_press_status | kLongPressEnd);
        });
    long_press_recognizer->SetLongPressCancelCallback([&long_press_status]() {
      long_press_status =
          static_cast<LongPressStatus>(long_press_status | kLongPressCancel);
    });

    hit_test_target->recognizers_.emplace_back(
        std::move(long_press_recognizer));
    AddHitTestTarget(hit_test_target.get());

    // Normal case
    {
      long_press_status = kNoLongPressStatus;
      auto& pointer = pointers[0];

      gesture_manager()->HandlePointerEvents(root(), pointers);
      EXPECT_EQ(long_press_status, expected_status);
      MovePointer(pointer, FloatSize(kDriftTolerance - 1.f, 0.f),
                  kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      // Not trigger start
      EXPECT_EQ(long_press_status, expected_status);

      task_runner()->PostDelayedTask(
          [&]() {
            expected_status =
                static_cast<LongPressStatus>(expected_status | kLongPressStart);
            EXPECT_EQ(long_press_status, expected_status);

            MovePointer(pointer, FloatSize(1.f, 0.f), kFastMoveTime);
            gesture_manager()->HandlePointerEvents(root(), pointers);
            expected_status =
                static_cast<LongPressStatus>(expected_status | kLongPressMove);
            EXPECT_EQ(long_press_status, expected_status);

            UpPointer(pointer);
            gesture_manager()->HandlePointerEvents(root(), pointers);
            expected_status =
                static_cast<LongPressStatus>(expected_status | kLongPressEnd);
            EXPECT_EQ(long_press_status, expected_status);

            latch.Signal();
          },
          fml::TimeDelta::FromMilliseconds(kLongPressTimeout));
    }
  });
  latch.Wait();

  // Test drift too much.
  {
    latch.Reset();
    long_press_status = kNoLongPressStatus;
    expected_status = kLongPressDown;

    pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];

    task_runner()->PostTask([&]() {
      gesture_manager()->HandlePointerEvents(root(), pointers);
      EXPECT_EQ(long_press_status, expected_status);
      MovePointer(pointer, FloatSize(kDriftTolerance + 1.f, 0.f),
                  kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      expected_status =
          static_cast<LongPressStatus>(expected_status | kLongPressCancel);
      EXPECT_EQ(long_press_status, expected_status);

      task_runner()->PostDelayedTask(
          [&]() {
            EXPECT_EQ(long_press_status, expected_status);

            MovePointer(pointer, FloatSize(1.f, 0.f), kFastMoveTime);
            gesture_manager()->HandlePointerEvents(root(), pointers);
            EXPECT_EQ(long_press_status, expected_status);

            UpPointer(pointer);
            gesture_manager()->HandlePointerEvents(root(), pointers);
            EXPECT_EQ(long_press_status, expected_status);

            hit_test_target.reset();  // reset at last.
            empty_target.reset();

            latch.Signal();
          },
          fml::TimeDelta::FromMilliseconds(kLongPressTimeout));
    });
    latch.Wait();
  }
}

enum DragStatus : uint8_t {
  kNoDragStatus = 0,
  kHasDragDown = 1 << 0,
  kHasDragStart = 1 << 1,
  kHasDragUpdate = 1 << 2,
  kHasDragEnd = 1 << 3,
  kHasDragCancel = 1 << 4,
};

TEST_F(GestureManagerTest, ScrollInterceptionCancelsDragAndAllowsResume) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  auto drag = CreateDragRecognizerByDirection(ScrollDirection::kVertical,
                                              gesture_manager());
  int starts = 0;
  int cancels = 0;
  int ends = 0;
  std::vector<float> updates;
  drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
  drag->SetDragUpdateCallback([&](const FloatPoint&, const FloatSize& delta) {
    updates.push_back(delta.height());
  });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());

  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  ASSERT_EQ(starts, 1);

  auto& pointer = pointers.front();
  target->SetInterceptGesture(true);
  for (int i = 0; i < 2; ++i) {
    MovePointer(pointer, {0.f, 20.f}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
  }
  EXPECT_EQ(cancels, 1);
  EXPECT_TRUE(updates.empty());

  target->SetInterceptGesture(false);
  MovePointer(pointer, {0.f, 5.f}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(starts, 2);
  EXPECT_EQ(updates, std::vector<float>{5.f});

  target->SetInterceptGesture(true);
  MovePointer(pointer, {0.f, 20.f}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  UpPointer(pointer);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(cancels, 2);
  EXPECT_EQ(ends, 0);
}

TEST_F(GestureManagerTest, NoConflict_Drag_Normal_Test) {
  // hypotenuse value is 10.f
  const FloatSize kMoveStep(6.f, 8.f);

  auto target_with_drag = std::make_unique<MultiRecognizerHitTestTarget>();

  DragStatus expected_status = kNoDragStatus;
  DragStatus status = kNoDragStatus;
  auto drag_recognizer =
      std::make_unique<DragGestureRecognizer>(gesture_manager());
  drag_recognizer->SetTouchSlop(18.f);
  drag_recognizer->SetDragDownCallback([&status](const PointerEvent& pointer) {
    status = static_cast<DragStatus>(status | kHasDragDown);
  });
  drag_recognizer->SetDragStartCallback([&status](const FloatPoint& position) {
    status = static_cast<DragStatus>(status | kHasDragStart);
  });
  drag_recognizer->SetDragUpdateCallback(
      [&status](const FloatPoint& position, const FloatSize& delta) {
        status = static_cast<DragStatus>(status | kHasDragUpdate);
      });
  drag_recognizer->SetDragEndCallback([&status](const Velocity& velocity) {
    status = static_cast<DragStatus>(status | kHasDragEnd);
  });
  drag_recognizer->SetDragCancelCallback([&status]() {
    status = static_cast<DragStatus>(status | kHasDragCancel);
  });
  target_with_drag->recognizers_.emplace_back(std::move(drag_recognizer));
  AddHitTestTarget(target_with_drag.get());

  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  auto& pointer = pointers[0];
  gesture_manager()->HandlePointerEvents(root(), pointers);
  // Accepted immediately because no conflict.
  expected_status = static_cast<DragStatus>(expected_status | kHasDragStart);
  expected_status = static_cast<DragStatus>(expected_status | kHasDragDown);
  EXPECT_EQ(status, expected_status);

  MovePointer(pointer, kMoveStep, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  expected_status = static_cast<DragStatus>(expected_status | kHasDragUpdate);
  EXPECT_EQ(status, expected_status);

  for (int i = 0; i < 10; ++i) {
    MovePointer(pointer, kMoveStep, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
  }

  pointer.type = PointerEvent::EventType::kUpEvent;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  expected_status = static_cast<DragStatus>(expected_status | kHasDragEnd);
  EXPECT_EQ(status, expected_status);
}

TEST_F(GestureManagerTest,
       ScrollInterceptionPreservesRawMovesAndFreshThreshold) {
  for (auto direction :
       {ScrollDirection::kHorizontal, ScrollDirection::kVertical}) {
    ClearHitTestTarget();
    auto target = std::make_unique<MultiRecognizerHitTestTarget>();
    std::vector<FloatPoint> starts;
    std::vector<FloatSize> updates;
    int ends = 0;
    auto drag = CreateDragRecognizerByDirection(direction, gesture_manager());
    drag->SetTouchSlop(18);
    drag->SetDragStartCallback(
        [&](const FloatPoint& point) { starts.push_back(point); });
    drag->SetDragUpdateCallback([&](const FloatPoint&, const FloatSize& delta) {
      updates.push_back(delta);
    });
    drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
    auto tap = std::make_unique<TapGestureRecognizer>(gesture_manager());
    tap->SetDriftTolerance(500);
    target->recognizers_.push_back(std::move(drag));
    target->recognizers_.push_back(std::move(tap));
    AddHitTestTarget(target.get());
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    target->SetInterceptGesture(true);
    MovePointer(pointer, {100, 100}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(starts.empty());
    EXPECT_TRUE(updates.empty());
    target->SetInterceptGesture(false);
    MovePointer(pointer, {10, 10}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(starts.empty());
    MovePointer(pointer, {20, 20}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    ASSERT_EQ(starts.size(), 1u);
    EXPECT_EQ(starts.back(), FloatPoint(130, 130));
    MovePointer(pointer, {5, 5}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    ASSERT_EQ(updates.size(), 1u);
    EXPECT_EQ(updates.back(), direction == ScrollDirection::kHorizontal
                                  ? FloatSize(5, 0)
                                  : FloatSize(0, 5));
    EXPECT_EQ(target->move_events_, 4);
    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_EQ(ends, 1);
  }
}

TEST_F(GestureManagerTest, ScrollInterceptionResumesWithoutOldVelocity) {
  for (bool scroll : {true, false}) {
    ClearHitTestTarget();
    auto target = std::make_unique<MultiRecognizerHitTestTarget>();
    std::vector<FloatPoint> starts;
    std::vector<FloatSize> updates;
    std::vector<FloatSize> velocities;
    int cancels = 0;
    auto drag = scroll ? CreateDragRecognizerByDirection(
                             ScrollDirection::kHorizontal, gesture_manager())
                       : std::make_unique<HorizontalDragGestureRecognizer>(
                             gesture_manager());
    drag->SetDragStartCallback(
        [&](const FloatPoint& point) { starts.push_back(point); });
    drag->SetDragUpdateCallback([&](const FloatPoint&, const FloatSize& delta) {
      updates.push_back(delta);
    });
    drag->SetDragEndCallback([&](const Velocity& velocity) {
      velocities.push_back(velocity.pixels_per_second());
    });
    drag->SetDragCancelCallback([&]() { ++cancels; });
    target->recognizers_.push_back(std::move(drag));
    AddHitTestTarget(target.get());
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, {20, 0}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    target->SetInterceptGesture(true);
    for (int i = 0; i < 2; ++i) {
      MovePointer(pointer, {1000, 0}, kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers);
    }
    EXPECT_EQ(cancels, scroll ? 1 : 0);
    EXPECT_EQ(updates.size(), scroll ? 1u : 3u);
    target->SetInterceptGesture(false);
    MovePointer(pointer, {4, 0}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_EQ(starts.size(), scroll ? 2u : 1u);
    if (scroll) {
      EXPECT_EQ(starts.back(), FloatPoint(2020, 0));
    }
    EXPECT_EQ(updates.back(), FloatSize(4, 0));
    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    ASSERT_EQ(velocities.size(), 1u);
    if (scroll) {
      EXPECT_EQ(velocities.back(), FloatSize());
    }
  }
}

TEST_F(GestureManagerTest, ScrollInterceptionEndsCleanlyAndAllowsPointerReuse) {
  for (auto ending :
       {PointerEvent::EventType::kUpEvent, PointerEvent::EventType::kCancel}) {
    ClearHitTestTarget();
    auto target = std::make_unique<MultiRecognizerHitTestTarget>();
    int starts = 0;
    int updates = 0;
    int ends = 0;
    int cancels = 0;
    auto drag = CreateDragRecognizerByDirection(ScrollDirection::kHorizontal,
                                                gesture_manager());
    drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
    drag->SetDragUpdateCallback(
        [&](const FloatPoint&, const FloatSize&) { ++updates; });
    drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
    drag->SetDragCancelCallback([&]() { ++cancels; });
    target->recognizers_.push_back(std::move(drag));
    AddHitTestTarget(target.get());
    const int id = ID();
    auto pointers = CreatePointer(id, PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    target->SetInterceptGesture(true);
    MovePointer(pointer, {100, 0}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    pointer.type = ending;
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_EQ(starts, 1);
    EXPECT_EQ(updates, 0);
    EXPECT_EQ(ends, 0);
    EXPECT_EQ(cancels, 1);
    pointer = CreateSinglePointer(id, PointerEvent::EventType::kDownEvent);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, {20, 0}, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_EQ(starts, 2);
    EXPECT_EQ(updates, 1);
    EXPECT_EQ(ends, 1);
    EXPECT_EQ(cancels, 1);
    EXPECT_FALSE(gesture_manager()->ShouldInterceptGesture());
  }
}

TEST_F(GestureManagerTest,
       ScrollResumeUsesTheMovingPointerAndKeepsOtherTouches) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  std::vector<FloatPoint> starts;
  std::vector<FloatSize> velocities;
  int cancels = 0;
  auto drag = CreateDragRecognizerByDirection(ScrollDirection::kHorizontal,
                                              gesture_manager());
  drag->SetDragStartCallback(
      [&](const FloatPoint& point) { starts.push_back(point); });
  drag->SetDragEndCallback([&](const Velocity& velocity) {
    velocities.push_back(velocity.pixels_per_second());
  });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto first = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  auto second =
      CreatePointer(ID(), PointerEvent::EventType::kDownEvent, {500, 0});
  gesture_manager()->HandlePointerEvents(root(), first);
  gesture_manager()->HandlePointerEvents(root(), second);
  target->SetInterceptGesture(true);
  MovePointer(first[0], {100, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), first);
  MovePointer(second[0], {500, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), second);
  target->SetInterceptGesture(false);
  MovePointer(first[0], {4.75f, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), first);
  ASSERT_EQ(starts.size(), 2u);
  EXPECT_EQ(starts.back(), FloatPoint(100, 0));
  EXPECT_EQ(cancels, 1);
  second[0].type = PointerEvent::EventType::kCancel;
  gesture_manager()->HandlePointerEvents(root(), second);
  EXPECT_EQ(cancels, 1);
  EXPECT_TRUE(velocities.empty());
  UpPointer(first[0]);
  gesture_manager()->HandlePointerEvents(root(), first);
  ASSERT_EQ(velocities.size(), 1u);
  EXPECT_EQ(velocities.back(), FloatSize());
}

TEST_F(GestureManagerTest, ScrollReleaseBeforeUpDoesNotStartANewDrag) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  int starts = 0;
  int ends = 0;
  for (auto direction :
       {ScrollDirection::kVertical, ScrollDirection::kHorizontal}) {
    auto drag = CreateDragRecognizerByDirection(direction, gesture_manager());
    drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
    drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
    target->recognizers_.push_back(std::move(drag));
  }
  AddHitTestTarget(target.get());
  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  auto& pointer = pointers[0];
  gesture_manager()->HandlePointerEvents(root(), pointers);
  target->SetInterceptGesture(true);
  MovePointer(pointer, {100, 100}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  target->SetInterceptGesture(false);
  UpPointer(pointer);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(starts, 0);
  EXPECT_EQ(ends, 0);
}

TEST_F(GestureManagerTest, ScrollCancelDoesNotDeliverFlingEnd) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  int cancels = 0;
  int ends = 0;
  auto drag = CreateDragRecognizerByDirection(ScrollDirection::kHorizontal,
                                              gesture_manager());
  drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
  auto& pointer = pointers[0];
  gesture_manager()->HandlePointerEvents(root(), pointers);
  MovePointer(pointer, {100, 0}, kFastMoveTime);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  pointer.type = PointerEvent::EventType::kCancel;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(cancels, 1);
  EXPECT_EQ(ends, 0);
}

TEST_F(GestureManagerTest, ScrollPanZoomInterceptionResumesFreshUpdates) {
  auto target = std::make_unique<MultiRecognizerHitTestTarget>();
  int starts = 0;
  int cancels = 0;
  int ends = 0;
  std::vector<FloatSize> updates;
  auto drag = CreateDragRecognizerByDirection(ScrollDirection::kVertical,
                                              gesture_manager());
  drag->SetDragStartCallback([&](const FloatPoint&) { ++starts; });
  drag->SetDragUpdateCallback([&](const FloatPoint&, const FloatSize& delta) {
    updates.push_back(delta);
  });
  drag->SetDragEndCallback([&](const Velocity&) { ++ends; });
  drag->SetDragCancelCallback([&]() { ++cancels; });
  target->recognizers_.push_back(std::move(drag));
  AddHitTestTarget(target.get());
  auto pointers =
      CreatePointer(ID(), PointerEvent::EventType::kPanZoomStartEvent);
  auto& pointer = pointers[0];
  pointer.device = PointerEvent::DeviceType::kTrackpad;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  target->SetInterceptGesture(true);
  pointer.type = PointerEvent::EventType::kPanZoomUpdateEvent;
  pointer.pan = {0, 100};
  pointer.pan_delta = {0, 100};
  pointer.timestamp += kFastMoveTime;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_TRUE(updates.empty());
  EXPECT_EQ(cancels, 1);
  target->SetInterceptGesture(false);
  pointer.pan = {0, 105};
  pointer.pan_delta = {0, 5};
  pointer.timestamp += kFastMoveTime;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(starts, 2);
  ASSERT_EQ(updates.size(), 1u);
  EXPECT_EQ(updates.back(), FloatSize(0, 5));
  pointer.type = PointerEvent::EventType::kPanZoomEndEvent;
  gesture_manager()->HandlePointerEvents(root(), pointers);
  EXPECT_EQ(ends, 1);
}

// Mixed tap & drag & long press
TEST_F(GestureManagerTest, Conflict_Drag_Tap_LongPress_Test) {
  // hypotenuse value is 10.f
  const FloatSize kMoveStep(6.f, 8.f);

  auto hit_test_target = std::make_unique<MultiRecognizerHitTestTarget>();

  DragStatus status = kNoDragStatus;
  auto drag_recognizer =
      std::make_unique<DragGestureRecognizer>(gesture_manager());
  drag_recognizer->SetTouchSlop(18.f);
  drag_recognizer->SetDragDownCallback([&status](const PointerEvent& pointer) {
    status = static_cast<DragStatus>(status | kHasDragDown);
  });
  drag_recognizer->SetDragStartCallback([&status](const FloatPoint& position) {
    status = static_cast<DragStatus>(status | kHasDragStart);
  });
  drag_recognizer->SetDragUpdateCallback(
      [&status](const FloatPoint& position, const FloatSize& delta) {
        status = static_cast<DragStatus>(status | kHasDragUpdate);
      });
  drag_recognizer->SetDragEndCallback([&status](const Velocity& velocity) {
    status = static_cast<DragStatus>(status | kHasDragEnd);
  });
  drag_recognizer->SetDragCancelCallback([&status]() {
    status = static_cast<DragStatus>(status | kHasDragCancel);
  });

  auto tap_recognizer =
      std::make_unique<TapGestureRecognizer>(gesture_manager());
  bool tapped = false;
  tap_recognizer->SetTapUpCallback(
      [&tapped](const PointerEvent& pointer) { tapped = true; });
  // Set large tolerance in case tap reject before drag start.
  tap_recognizer->SetDriftTolerance(50.f);

  auto long_press_recognizer = std::make_unique<LongPressGestureRecognizer>(
      gesture_manager(), kLongPressTimeout);
  bool long_press_started = false;
  long_press_recognizer->SetTaskRunner(task_runner());
  long_press_recognizer->SetDriftTolerance(20.f);
  long_press_recognizer->SetLongPressStartCallback(
      [&long_press_started](const PointerEvent&) {
        long_press_started = true;
      });

  hit_test_target->recognizers_.emplace_back(std::move(tap_recognizer));
  hit_test_target->recognizers_.emplace_back(std::move(drag_recognizer));
  hit_test_target->recognizers_.emplace_back(std::move(long_press_recognizer));
  AddHitTestTarget(hit_test_target.get());

  {
    DragStatus expected_status = kNoDragStatus;
    status = kNoDragStatus;
    // Begin drag gesture
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    // Because of tap conflict, cannot resolve immediately.
    expected_status = static_cast<DragStatus>(expected_status | kHasDragDown);
    EXPECT_EQ(status, expected_status);

    MovePointer(pointer, kMoveStep, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);
    // Not reach touch slop for recognizing as drag gesture. (10.f < 18.f)
    EXPECT_EQ(status, expected_status);
    MovePointer(pointer, kMoveStep, kFastMoveTime);
    // Moved enough space for drag gesture (20.f > 18.f)
    gesture_manager()->HandlePointerEvents(root(), pointers);
    expected_status = static_cast<DragStatus>(expected_status | kHasDragStart);
    EXPECT_EQ(status, expected_status);

    for (int i = 0; i < 10; ++i) {
      MovePointer(pointer, kMoveStep, kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers);
    }
    expected_status = static_cast<DragStatus>(expected_status | kHasDragUpdate);

    pointer.type = PointerEvent::EventType::kUpEvent;
    gesture_manager()->HandlePointerEvents(root(), pointers);
    expected_status = static_cast<DragStatus>(expected_status | kHasDragEnd);
    EXPECT_EQ(status, expected_status);
  }

  EXPECT_FALSE(tapped);
  {
    status = kNoDragStatus;
    // Begin tap gesture: Down -> Move little -> Up
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, kMoveStep, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);

    pointer.type = PointerEvent::EventType::kUpEvent;
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_TRUE(tapped);
    // Now that tap is accepted, drag should be canceled.
    EXPECT_EQ(static_cast<uint8_t>(status & kHasDragCancel), kHasDragCancel);
  }

  {
    // Test recognizer reuse.
    status = kNoDragStatus;
    // Begin drag gesture
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    gesture_manager()->HandlePointerEvents(root(), pointers);
    MovePointer(pointer, kMoveStep, kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers);

    for (int i = 0; i < 10; ++i) {
      MovePointer(pointer, kMoveStep, kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers);
    }

    pointer.type = PointerEvent::EventType::kUpEvent;
    gesture_manager()->HandlePointerEvents(root(), pointers);
    EXPECT_EQ(status, 0xf);  // Down | Start | Update | End
  }

  EXPECT_FALSE(long_press_started);
}

// Test when same gesture in parent/child, child will always win.
TEST_F(GestureManagerTest, HitTest_Hierarchy_Test) {
  int tap_flag = 0;

  auto target_child = std::make_unique<MultiRecognizerHitTestTarget>();
  auto child_recognizer =
      std::make_unique<TapGestureRecognizer>(gesture_manager());
  child_recognizer->SetTapUpCallback(
      [&tap_flag](const PointerEvent& pointer) { tap_flag = 1; });
  target_child->recognizers_.emplace_back(std::move(child_recognizer));

  auto target_parent = std::make_unique<MultiRecognizerHitTestTarget>();
  auto parent_recognizer =
      std::make_unique<TapGestureRecognizer>(gesture_manager());
  parent_recognizer->SetTapUpCallback(
      [&tap_flag](const PointerEvent& pointer) { tap_flag = 2; });
  target_parent->recognizers_.emplace_back(std::move(parent_recognizer));

  AddHitTestTarget(target_child.get());
  AddHitTestTarget(target_parent.get());

  int pointer_id = ID();
  auto pointers =
      CreatePointer(pointer_id, PointerEvent::EventType::kDownEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers);
  auto pointers2 = CreatePointer(pointer_id, PointerEvent::EventType::kUpEvent);
  gesture_manager()->HandlePointerEvents(root(), pointers2);
  EXPECT_EQ(tap_flag, 1);  // child wins.
}

TEST_F(GestureManagerTest, NoConflict_MultiTap_Test) {
  std::unique_ptr<MockHitTestTargetBase> empty_target;
  std::unique_ptr<MultiRecognizerHitTestTarget> hit_test_target;
  std::unique_ptr<MultiTapGestureRecognizer> multi_tap_recognizer;
  fml::AutoResetWaitableEvent latch;
  int tap_counts = 0;

  auto init_all = [&]() {
    tap_counts = 0;
    empty_target = std::make_unique<MockHitTestTargetBase>();
    AddHitTestTarget(empty_target.get());

    hit_test_target = std::make_unique<MultiRecognizerHitTestTarget>();
    multi_tap_recognizer =
        std::make_unique<MultiTapGestureRecognizer>(gesture_manager());
    multi_tap_recognizer->SetMultiTapCallback(
        [&tap_counts](const PointerEvent& pointer, int count) {
          tap_counts = count;
        });
    multi_tap_recognizer->SetTaskRunner(task_runner());
    hit_test_target->recognizers_.emplace_back(std::move(multi_tap_recognizer));
    AddHitTestTarget(hit_test_target.get());
  };

  auto reset_all = [&]() {
    ClearHitTestTarget();
    empty_target.reset();
    hit_test_target.reset();
    multi_tap_recognizer.reset();
  };

  task_runner()->PostTask([&, this]() {
    init_all();

    GESTURE_LOG << "Test second tap drift too much.";

    auto pointers =
        CreatePointer(ID(), PointerEvent::EventType::kDownEvent, {1000, 0});
    auto& pointer = pointers[0];

    gesture_manager()->HandlePointerEvents(root(), pointers);
    UpPointer(pointer);
    gesture_manager()->HandlePointerEvents(root(), pointers);

    auto pointers2 =
        CreatePointer(ID(), PointerEvent::EventType::kDownEvent, {1000, 0});
    auto& pointer2 = pointers2[0];
    gesture_manager()->HandlePointerEvents(root(), pointers2);
    MovePointer(pointer2, FloatSize(1000.f, 1000.f), kFastMoveTime);
    gesture_manager()->HandlePointerEvents(root(), pointers2);
    UpPointer(pointer2);
    gesture_manager()->HandlePointerEvents(root(), pointers2);
    EXPECT_EQ(tap_counts, 1);
    reset_all();
    latch.Signal();
  });
  latch.Wait();

  {
    GESTURE_LOG << "Test normal case.";
    latch.Reset();

    task_runner()->PostTask([&]() {
      init_all();
      auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
      auto& pointer = pointers[0];

      gesture_manager()->HandlePointerEvents(root(), pointers);
      // Although tap recognizer has already won, tap shouldn't callback until
      // up.
      EXPECT_EQ(tap_counts, 0);

      UpPointer(pointer);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      EXPECT_EQ(tap_counts, 1);

      auto pointers2 = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
      auto& pointer2 = pointers2[0];
      gesture_manager()->HandlePointerEvents(root(), pointers2);
      EXPECT_EQ(tap_counts, 1);
      MovePointer(pointer2, FloatSize(1.f, 1.f), kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers2);
      UpPointer(pointer2);
      gesture_manager()->HandlePointerEvents(root(), pointers2);
      EXPECT_EQ(tap_counts, 2);
      reset_all();
      latch.Signal();
    });
    latch.Wait();
  }

  // Test drift too much.
  {
    GESTURE_LOG << "Test drift too much.";
    latch.Reset();
    task_runner()->PostTask([&]() {
      init_all();
      auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
      auto& pointer = pointers[0];

      gesture_manager()->HandlePointerEvents(root(), pointers);
      // Although tap recognizer has already won, tap shouldn't callback until
      // up.
      EXPECT_EQ(tap_counts, 0);

      UpPointer(pointer);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      EXPECT_EQ(tap_counts, 1);

      auto pointers2 = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
      auto& pointer2 = pointers2[0];
      // Second tap is too far from the first tap.
      MovePointer(pointer2, FloatSize(1000.f, 1000.f), kFastMoveTime);
      gesture_manager()->HandlePointerEvents(root(), pointers2);
      UpPointer(pointer2);
      gesture_manager()->HandlePointerEvents(root(), pointers2);
      EXPECT_EQ(tap_counts, 1);

      // Although pointer 2 is abandoned, pointer 3 still can be accepted.
      auto pointers3 = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
      auto& pointer3 = pointers3[0];
      gesture_manager()->HandlePointerEvents(root(), pointers3);
      UpPointer(pointer3);
      gesture_manager()->HandlePointerEvents(root(), pointers3);
      EXPECT_EQ(tap_counts, 2);
      reset_all();
      latch.Signal();
    });
    latch.Wait();
  }

  {
    GESTURE_LOG << "Test timeout.";
    latch.Reset();
    auto pointers = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer = pointers[0];
    auto pointers2 = CreatePointer(ID(), PointerEvent::EventType::kDownEvent);
    auto& pointer2 = pointers2[0];

    task_runner()->PostTask([&]() {
      init_all();
      EXPECT_EQ(tap_counts, 0);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      UpPointer(pointer);
      gesture_manager()->HandlePointerEvents(root(), pointers);
      EXPECT_EQ(tap_counts, 1);
      task_runner()->PostDelayedTask(
          [&]() {
            gesture_manager()->HandlePointerEvents(root(), pointers2);
            MovePointer(pointer2, {}, 1000);
            gesture_manager()->HandlePointerEvents(root(), pointers2);
            UpPointer(pointer2);
            gesture_manager()->HandlePointerEvents(root(), pointers2);
            reset_all();
            latch.Signal();
          },
          fml::TimeDelta::FromMilliseconds(1000));
    });
    latch.Wait();
    EXPECT_EQ(tap_counts, 1);
  }
}

// TODO(yulitao): Test multi pointer in one sequence.

}  // namespace testing

}  // namespace clay

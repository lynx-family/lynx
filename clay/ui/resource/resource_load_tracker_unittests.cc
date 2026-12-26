// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <deque>
#include <memory>
#include <utility>

#include "base/include/fml/message_loop_impl.h"
#include "clay/ui/resource/resource_load_tracker.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

class ResourceTaskRunner : public fml::TaskRunner {
 public:
  ResourceTaskRunner() : TaskRunner(nullptr) {}
  bool RunsTasksOnCurrentThread() override { return true; }
  void PostTask(lynx::base::closure task) override {
    tasks_.push_back(std::move(task));
  }
  void PostDelayedTask(lynx::base::closure task, fml::TimeDelta) override {
    timers_.push_back(std::move(task));
  }
  void RunPostedTasks() { Run(tasks_); }
  void RunNextTimer() {
    ASSERT_FALSE(timers_.empty());
    auto timer = std::move(timers_.front());
    timers_.pop_front();
    timer();
  }
  void RunTimers() { Run(timers_); }

 private:
  using Queue = std::deque<lynx::base::closure>;
  static void Run(Queue& queue) {
    while (!queue.empty()) {
      auto task = std::move(queue.front());
      queue.pop_front();
      task();
    }
  }
  Queue tasks_;
  Queue timers_;
};

constexpr auto kTimeout = fml::TimeDelta::FromSeconds(1);

TEST(ResourceLoadTrackerTest, WaitsForAllLoadsIncludingReplacements) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  ResourceLoadTracker tracker(runner);
  auto first = tracker.Track();
  auto second = tracker.Track();
  int draws = 0;
  tracker.WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++draws;
  });
  first.reset();
  runner->RunPostedTasks();
  EXPECT_EQ(draws, 0);
  second.reset();
  EXPECT_EQ(draws, 0);
  auto replacement = tracker.Track();
  runner->RunPostedTasks();
  EXPECT_EQ(draws, 0);
  replacement.reset();
  runner->RunPostedTasks();
  runner->RunTimers();
  EXPECT_EQ(draws, 1);
}

TEST(ResourceLoadTrackerTest, TeardownCancelsPostedDrawAndInvalidatesLoads) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  auto tracker = std::make_unique<ResourceLoadTracker>(runner);
  int cancellations = 0;
  auto load = tracker->Track();
  tracker->WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_FALSE(can_draw);
    ++cancellations;
  });
  load.reset();
  auto replacement = tracker->Track();
  tracker.reset();
  EXPECT_FALSE(replacement->IsValid());
  replacement.reset();
  runner->RunPostedTasks();
  runner->RunTimers();
  EXPECT_EQ(cancellations, 1);
}

TEST(ResourceLoadTrackerTest, CompletedLoadWinsOverQueuedTimeout) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  ResourceLoadTracker tracker(runner);
  auto load = tracker.Track();
  int draws = 0;
  tracker.WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++draws;
  });
  load.reset();
  runner->RunTimers();
  runner->RunPostedTasks();
  EXPECT_EQ(draws, 1);
}

TEST(ResourceLoadTrackerTest, PreviousDeadlineDoesNotReleaseNextWait) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  ResourceLoadTracker tracker(runner);
  int draws = 0;
  auto draw = [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++draws;
  };
  auto first = tracker.Track();
  tracker.WaitForIdle(kTimeout, draw);
  first.reset();
  runner->RunPostedTasks();
  ASSERT_EQ(1, draws);

  auto next = tracker.Track();
  tracker.WaitForIdle(kTimeout, draw);
  runner->RunNextTimer();  // Deadline left over from the completed wait.
  EXPECT_TRUE(tracker.HasPendingLoads());
  EXPECT_EQ(1, draws);
  runner->RunNextTimer();
  EXPECT_FALSE(tracker.HasPendingLoads());
  EXPECT_EQ(2, draws);
}

TEST(ResourceLoadTrackerTest, TimeoutRetiresPendingLoadsBeforeDrawing) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  ResourceLoadTracker tracker(runner);
  auto load = tracker.Track();
  int draws = 0;
  tracker.WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    EXPECT_FALSE(tracker.HasPendingLoads());
    ++draws;
  });
  runner->RunTimers();
  EXPECT_EQ(draws, 1);
  EXPECT_TRUE(load->IsValid());
  load.reset();
  runner->RunPostedTasks();
  EXPECT_FALSE(tracker.HasPendingLoads());
  EXPECT_EQ(draws, 1);
}

TEST(ResourceLoadTrackerTest, LateCompletionDoesNotReleaseNewLoads) {
  auto runner = fml::MakeRefCounted<ResourceTaskRunner>();
  ResourceLoadTracker tracker(runner);
  int callbacks = 0;
  auto load = tracker.Track();
  tracker.WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++callbacks;
  });
  runner->RunTimers();
  EXPECT_EQ(callbacks, 1);
  EXPECT_FALSE(tracker.HasPendingLoads());
  auto next = tracker.Track();
  tracker.WaitForIdle(kTimeout, [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++callbacks;
  });
  load.reset();
  runner->RunPostedTasks();
  EXPECT_TRUE(tracker.HasPendingLoads());
  EXPECT_EQ(callbacks, 1);
  next.reset();
  runner->RunPostedTasks();
  runner->RunTimers();
  EXPECT_EQ(callbacks, 2);
}

}  // namespace
}  // namespace clay

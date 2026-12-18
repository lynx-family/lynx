// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/android/native_create_view_scheduler.h"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace {

using Scheduler = NativeCreateViewScheduler<std::unique_ptr<int>>;
using CreateMode = Scheduler::CreateMode;

struct TrackedCapture {
  explicit TrackedCapture(std::atomic<int>* count) : destroyed_count(count) {}
  TrackedCapture(const TrackedCapture&) = delete;
  TrackedCapture& operator=(const TrackedCapture&) = delete;
  ~TrackedCapture() { destroyed_count->fetch_add(1); }
  std::atomic<int>* destroyed_count;
};

class NativeCreateViewSchedulerTest : public ::testing::Test {
 protected:
  Scheduler scheduler_{
      [this](base::closure task) { workers_.push_back(std::move(task)); }};
  std::vector<base::closure> workers_;
};

TEST_F(NativeCreateViewSchedulerTest,
       WorkerPreparesBeforeConsumeReturnsPreparedResult) {
  int prepare_calls = 0;
  int fallback_calls = 0;
  auto task = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          ++prepare_calls;
          return std::make_unique<int>(42);
        }
        ++fallback_calls;
        return std::make_unique<int>(-1);
      });

  ASSERT_EQ(workers_.size(), 1u);
  workers_[0]();

  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  ASSERT_NE(*result, nullptr);
  EXPECT_EQ(**result, 42);
  EXPECT_EQ(prepare_calls, 1);
  EXPECT_EQ(fallback_calls, 0);
  EXPECT_FALSE(scheduler_.Consume(task));
}

TEST_F(NativeCreateViewSchedulerTest,
       UnclaimedTaskRunsDirectFallbackAndSkipsLateWorker) {
  int prepare_calls = 0;
  int fallback_calls = 0;
  auto task = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          ++prepare_calls;
          return std::make_unique<int>(10);
        }
        ++fallback_calls;
        return std::make_unique<int>(99);
      });

  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  ASSERT_NE(*result, nullptr);
  EXPECT_EQ(**result, 99);
  EXPECT_EQ(fallback_calls, 1);
  EXPECT_EQ(prepare_calls, 0);

  // Late worker execution must see kFallbackDone and skip preparation.
  ASSERT_EQ(workers_.size(), 1u);
  workers_[0]();
  EXPECT_EQ(prepare_calls, 0);
  EXPECT_FALSE(scheduler_.Consume(task));
}

TEST_F(NativeCreateViewSchedulerTest,
       ConsumeAssistsLifoSnapshotAndReturnsPreparedResult) {
  std::promise<void> started;
  std::promise<void> release;
  std::promise<void> worker_finished;
  auto gate = release.get_future();
  auto finished_future = worker_finished.get_future();
  std::vector<int> assist_order;

  auto first = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          started.set_value();
          EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::make_unique<int>(1);
        }
        return std::make_unique<int>(-1);
      });
  auto second = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          assist_order.push_back(2);
          release.set_value();
          EXPECT_EQ(finished_future.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::make_unique<int>(2);
        }
        return std::make_unique<int>(-2);
      });
  auto third = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          assist_order.push_back(3);
          return std::make_unique<int>(3);
        }
        return std::make_unique<int>(-3);
      });

  scheduler_.ActivateBatch(scheduler_.TakeBatch());

  std::thread worker([&] {
    workers_[0]();
    worker_finished.set_value();
  });
  started.get_future().wait();

  auto first_result = scheduler_.Consume(first);
  worker.join();

  ASSERT_TRUE(first_result);
  EXPECT_EQ(**first_result, 1);
  ASSERT_EQ(assist_order.size(), 2u);
  EXPECT_EQ(assist_order[0], 3);
  EXPECT_EQ(assist_order[1], 2);

  auto second_result = scheduler_.Consume(second);
  auto third_result = scheduler_.Consume(third);
  ASSERT_TRUE(second_result);
  ASSERT_TRUE(third_result);
  EXPECT_EQ(**second_result, 2);
  EXPECT_EQ(**third_result, 3);
  scheduler_.ResetBatch();
}

TEST_F(NativeCreateViewSchedulerTest,
       StalledWorkerTriggersConcurrentFallbackAndDiscardsLateResult) {
  std::promise<void> started;
  std::promise<void> finish_worker;
  auto gate = finish_worker.get_future();

  std::atomic<int> capture_destroyed{0};
  std::atomic<int> prepared_destroyed{0};
  auto capture = std::make_shared<TrackedCapture>(&capture_destroyed);

  using TrackedScheduler = NativeCreateViewScheduler<std::shared_ptr<int>>;
  std::vector<base::closure> local_workers;
  TrackedScheduler local_scheduler(
      [&](base::closure fn) { local_workers.push_back(std::move(fn)); });

  auto task = local_scheduler.ScheduleWithFallback(
      [capture = std::move(capture), &started, &gate, &prepared_destroyed](
          TrackedScheduler::CreateMode mode) -> std::shared_ptr<int> {
        if (mode == TrackedScheduler::CreateMode::kPrepare) {
          started.set_value();
          EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::shared_ptr<int>(new int(100), [&](int* ptr) {
            prepared_destroyed.fetch_add(1);
            delete ptr;
          });
        }
        return std::make_shared<int>(200);
      });

  std::thread worker([&] { local_workers[0](); });
  started.get_future().wait();

  // No batch to assist; Consume must fall back immediately without blocking.
  auto result = local_scheduler.Consume(task);
  ASSERT_TRUE(result);
  ASSERT_NE(*result, nullptr);
  EXPECT_EQ(**result, 200);
  // Capture must remain alive while the worker is still running.
  EXPECT_EQ(capture_destroyed.load(), 0);

  finish_worker.set_value();
  worker.join();

  // Late prepared result must be discarded and capture released.
  EXPECT_EQ(prepared_destroyed.load(), 1);
  EXPECT_EQ(capture_destroyed.load(), 1);
}

TEST_F(NativeCreateViewSchedulerTest,
       WorkerFinishesDuringFallbackReleasesCaptureAfterFallbackReturns) {
  std::promise<void> worker_started;
  std::promise<void> release_worker;
  std::promise<void> worker_done;
  auto worker_gate = release_worker.get_future();
  auto worker_done_future = worker_done.get_future();

  std::atomic<int> capture_destroyed{0};
  std::atomic<int> prepared_destroyed{0};
  auto capture = std::make_shared<TrackedCapture>(&capture_destroyed);

  using TrackedScheduler = NativeCreateViewScheduler<std::shared_ptr<int>>;
  std::vector<base::closure> local_workers;
  TrackedScheduler local_scheduler(
      [&](base::closure fn) { local_workers.push_back(std::move(fn)); });

  auto task = local_scheduler.ScheduleWithFallback(
      [capture = std::move(capture), &worker_started, &worker_gate,
       &release_worker, &worker_done_future, &prepared_destroyed,
       &capture_destroyed](
          TrackedScheduler::CreateMode mode) -> std::shared_ptr<int> {
        if (mode == TrackedScheduler::CreateMode::kPrepare) {
          worker_started.set_value();
          EXPECT_EQ(worker_gate.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::shared_ptr<int>(new int(300), [&](int* ptr) {
            prepared_destroyed.fetch_add(1);
            delete ptr;
          });
        }
        // Let the worker finish publishing while fallback is still running.
        release_worker.set_value();
        EXPECT_EQ(worker_done_future.wait_for(std::chrono::seconds(5)),
                  std::future_status::ready);
        // Late prepared result is discarded, but capture must remain alive.
        EXPECT_EQ(prepared_destroyed.load(), 1);
        EXPECT_EQ(capture_destroyed.load(), 0);
        return std::make_shared<int>(400);
      });

  std::thread worker([&] {
    local_workers[0]();
    worker_done.set_value();
  });
  worker_started.get_future().wait();

  auto result = local_scheduler.Consume(task);
  worker.join();

  ASSERT_TRUE(result);
  ASSERT_NE(*result, nullptr);
  EXPECT_EQ(**result, 400);
  EXPECT_EQ(prepared_destroyed.load(), 1);
  EXPECT_EQ(capture_destroyed.load(), 1);
}

TEST_F(NativeCreateViewSchedulerTest,
       ReentrantConsumeDuringUiAssistReturnsNulloptAndPreservesResult) {
  Scheduler::TaskRef assisted_task;
  bool reentrant_returned_empty = false;

  std::promise<void> started;
  std::promise<void> release;
  std::promise<void> worker_finished;
  auto gate = release.get_future();
  auto finished_future = worker_finished.get_future();

  auto first = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          started.set_value();
          EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::make_unique<int>(1);
        }
        return std::make_unique<int>(-1);
      });
  assisted_task = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        if (mode == CreateMode::kPrepare) {
          reentrant_returned_empty = !scheduler_.Consume(assisted_task);
          release.set_value();
          EXPECT_EQ(finished_future.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return std::make_unique<int>(77);
        }
        return std::make_unique<int>(-77);
      });

  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  std::thread worker([&] {
    workers_[0]();
    worker_finished.set_value();
  });
  started.get_future().wait();

  auto first_res = scheduler_.Consume(first);
  worker.join();

  ASSERT_TRUE(first_res);
  EXPECT_EQ(**first_res, 1);
  EXPECT_TRUE(reentrant_returned_empty);

  auto assisted_res = scheduler_.Consume(assisted_task);
  ASSERT_TRUE(assisted_res);
  EXPECT_EQ(**assisted_res, 77);
  scheduler_.ResetBatch();
}

TEST_F(NativeCreateViewSchedulerTest, DeferredTasksDispatchInOriginalOrder) {
  std::vector<int> order;
  auto first = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        order.push_back(1);
        return std::make_unique<int>(mode == CreateMode::kPrepare ? 11 : 21);
      },
      /*defer=*/true);
  auto second = scheduler_.ScheduleWithFallback(
      [&](CreateMode mode) -> std::unique_ptr<int> {
        order.push_back(2);
        return std::make_unique<int>(mode == CreateMode::kPrepare ? 12 : 22);
      },
      /*defer=*/true);

  EXPECT_TRUE(workers_.empty());
  EXPECT_EQ(scheduler_.TakeBatch(), nullptr);

  scheduler_.DispatchDeferred();
  ASSERT_EQ(workers_.size(), 2u);
  workers_[0]();
  workers_[1]();

  ASSERT_EQ(order.size(), 2u);
  EXPECT_EQ(order[0], 1);
  EXPECT_EQ(order[1], 2);

  auto r1 = scheduler_.Consume(first);
  auto r2 = scheduler_.Consume(second);
  ASSERT_TRUE(r1);
  ASSERT_TRUE(r2);
  EXPECT_EQ(**r1, 11);
  EXPECT_EQ(**r2, 12);
}

TEST_F(NativeCreateViewSchedulerTest, WorkerOutlivesSchedulerSafely) {
  std::vector<base::closure> local_workers;
  std::atomic<int> capture_destroyed{0};
  {
    NativeCreateViewScheduler<int> local_scheduler(
        [&](base::closure fn) { local_workers.push_back(std::move(fn)); });
    auto capture = std::make_shared<TrackedCapture>(&capture_destroyed);
    local_scheduler.ScheduleWithFallback(
        [capture = std::move(capture)](
            NativeCreateViewScheduler<int>::CreateMode) -> int { return 7; });
  }
  ASSERT_EQ(local_workers.size(), 1u);
  EXPECT_EQ(capture_destroyed.load(), 0);
  local_workers[0]();
  EXPECT_EQ(capture_destroyed.load(), 1);
}

TEST_F(NativeCreateViewSchedulerTest, ConcurrentPrepareAndFallbackStressRace) {
  constexpr int kIterations = 250;
  for (int i = 0; i < kIterations; ++i) {
    std::vector<base::closure> local_workers;
    NativeCreateViewScheduler<int> local_scheduler(
        [&](base::closure fn) { local_workers.push_back(std::move(fn)); });

    auto shared_value = std::make_shared<int>(i);
    auto task = local_scheduler.ScheduleWithFallback(
        [shared_value](NativeCreateViewScheduler<int>::CreateMode mode) -> int {
          return mode == NativeCreateViewScheduler<int>::CreateMode::kPrepare
                     ? *shared_value + 1000
                     : *shared_value + 2000;
        });

    std::atomic<bool> go{false};
    std::thread worker([&] {
      while (!go.load(std::memory_order_acquire)) {
      }
      local_workers[0]();
    });

    go.store(true, std::memory_order_release);
    auto result = local_scheduler.Consume(task);
    worker.join();

    ASSERT_TRUE(result);
    EXPECT_TRUE(*result == i + 1000 || *result == i + 2000);
    EXPECT_FALSE(local_scheduler.Consume(task));
  }
}

}  // namespace
}  // namespace tasm
}  // namespace lynx

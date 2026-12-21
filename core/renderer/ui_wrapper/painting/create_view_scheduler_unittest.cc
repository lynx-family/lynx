// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/create_view_scheduler.h"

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

using Scheduler = CreateViewScheduler<std::unique_ptr<int>>;
using CreateMode = Scheduler::CreateMode;

class CreateViewSchedulerTest : public ::testing::Test {
 protected:
  Scheduler scheduler_{
      [this](base::closure task) { workers_.push_back(std::move(task)); }};
  std::vector<base::closure> workers_;
};

TEST_F(CreateViewSchedulerTest, MainClaimsAndConsumesOnlyOnce) {
  int preparations = 0;
  auto task = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    ++preparations;
    return std::make_unique<int>(7);
  });
  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 7);
  workers_[0]();
  EXPECT_EQ(preparations, 1);
  EXPECT_FALSE(scheduler_.Consume(task));
}

TEST_F(CreateViewSchedulerTest, WorkerClaimsAndNullResultStillCompletes) {
  int preparations = 0;
  auto task = scheduler_.Schedule([&](CreateMode mode) -> std::unique_ptr<int> {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    ++preparations;
    return nullptr;
  });
  std::thread worker([&] { workers_[0](); });
  worker.join();
  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->get(), nullptr);
  EXPECT_FALSE(scheduler_.Consume(task));
  EXPECT_EQ(preparations, 1);
}

TEST_F(CreateViewSchedulerTest,
       ConsumeAssistsSnapshotInLifoOrderWithoutConsuming) {
  std::promise<void> started;
  std::promise<void> release;
  auto gate = release.get_future();
  std::vector<int> order;
  std::thread worker;
  auto first = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    started.set_value();
    EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(1);
  });
  auto second = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    order.push_back(2);
    release.set_value();
    worker.join();
    return std::make_unique<int>(2);
  });
  auto third = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    order.push_back(3);
    return std::make_unique<int>(3);
  });
  auto batch = scheduler_.TakeBatch();
  int later_preparations = 0;
  auto later = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    ++later_preparations;
    return std::make_unique<int>(4);
  });
  scheduler_.ActivateBatch(std::move(batch));
  worker = std::thread([&] { workers_[0](); });
  started.get_future().wait();
  auto first_result = scheduler_.Consume(first);
  ASSERT_TRUE(first_result);
  EXPECT_EQ(**first_result, 1);
  EXPECT_EQ(order, (std::vector<int>{3, 2}));
  EXPECT_EQ(later_preparations, 0);
  // Assistance never takes a result or runs a caller's finalizer.
  EXPECT_EQ(**scheduler_.Consume(second), 2);
  EXPECT_EQ(**scheduler_.Consume(third), 3);
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  EXPECT_EQ(**scheduler_.Consume(later), 4);
  EXPECT_FALSE(scheduler_.TakeBatch());
}

TEST_F(CreateViewSchedulerTest, AssistedTaskCanBeConsumedAfterReentry) {
  std::promise<void> started, release;
  auto gate = release.get_future();
  Scheduler::TaskRef first, assisted;
  first = scheduler_.Schedule([&](CreateMode mode) {
    if (mode == CreateMode::kPrepare) {
      started.set_value();
      EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                std::future_status::ready);
      return std::make_unique<int>(1);
    }
    EXPECT_FALSE(scheduler_.Consume(first));
    return std::make_unique<int>(2);
  });
  assisted = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    // This is not a second UI operation. The first one reentered while
    // assisting a different task, before that task's own operation ran.
    EXPECT_FALSE(scheduler_.Consume(assisted));
    EXPECT_FALSE(scheduler_.Consume(first));
    scheduler_.ResetBatch();
    return std::make_unique<int>(3);
  });
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  std::thread worker([&] { workers_[0](); });
  started.get_future().wait();
  auto result = scheduler_.Consume(first);
  release.set_value();
  worker.join();
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 2);
  EXPECT_FALSE(scheduler_.Consume(first));
  auto other = scheduler_.Consume(assisted);
  ASSERT_TRUE(other);
  EXPECT_EQ(**other, 3);
  workers_[1]();
  EXPECT_FALSE(scheduler_.Consume(assisted));
}

TEST_F(CreateViewSchedulerTest, ConsumedDeferredTaskCannotRunOnAttachment) {
  int calls = 0;
  auto task = scheduler_.Schedule(
      [&](CreateMode mode) {
        ++calls;
        EXPECT_EQ(mode, CreateMode::kPrepare);
        return std::unique_ptr<int>();
      },
      true);
  EXPECT_TRUE(workers_.empty());
  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  EXPECT_EQ(*result, nullptr);
  scheduler_.DispatchDeferred();
  ASSERT_EQ(workers_.size(), 1u);
  workers_[0]();
  EXPECT_FALSE(scheduler_.Consume(task));
  EXPECT_EQ(calls, 1);
}

TEST_F(CreateViewSchedulerTest, UnclaimedTaskStillPreparesOnUI) {
  int calls = 0;
  auto task = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    ++calls;
    return std::make_unique<int>(7);
  });
  EXPECT_EQ(**scheduler_.Consume(task), 7);
  workers_[0]();
  EXPECT_FALSE(scheduler_.Consume(task));
  EXPECT_EQ(calls, 1);
}

TEST(CreateViewSchedulerFallbackTest, PublishingResultDoesNotBlockFallback) {
  // Suspend the worker inside result_.emplace(), after its JNI call returns.
  struct Result {
    explicit Result(std::promise<void>* started = nullptr,
                    std::future<void>* release = nullptr)
        : started(started), release(release) {}
    Result(Result&& other) : Result() {
      if (other.started) {
        other.started->set_value();
        EXPECT_EQ(other.release->wait_for(std::chrono::seconds(5)),
                  std::future_status::ready);
      }
    }
    std::promise<void>* started;
    std::future<void>* release;
  };
  using TestScheduler = CreateViewScheduler<Result>;
  base::closure run;
  TestScheduler scheduler([&](base::closure task) { run = std::move(task); });
  std::promise<void> started, release;
  auto gate = release.get_future();
  int fallbacks = 0;
  auto task = scheduler.Schedule([&](TestScheduler::CreateMode mode) {
    if (mode == TestScheduler::CreateMode::kFallback) {
      ++fallbacks;
      return Result();
    }
    return Result(&started, &gate);
  });
  std::thread worker([&] { run(); });
  started.get_future().wait();
  EXPECT_TRUE(scheduler.Consume(task));
  release.set_value();
  worker.join();
  EXPECT_EQ(fallbacks, 1);
  EXPECT_FALSE(scheduler.Consume(task));
}

TEST(CreateViewSchedulerFallbackTest,
     UnfinishedResultIsDiscardedAfterAssistance) {
  using Result = base::MoveOnlyClosure<void>;
  using Mode = CreateViewScheduler<Result>::CreateMode;
  for (bool with_batch : {false, true}) {
    std::vector<base::closure> workers;
    CreateViewScheduler<Result> scheduler(
        [&](base::closure task) { workers.push_back(std::move(task)); });
    std::promise<void> started, release;
    auto gate = release.get_future();
    int publications = 0, assisted = 0;
    auto owner = std::make_shared<int>(7);
    std::weak_ptr<int> weak = owner;
    CreateViewScheduler<Result>::TaskRef task;
    task =
        scheduler.Schedule([&, owner = std::move(owner)](Mode mode) -> Result {
          if (mode == Mode::kFallback) {
            EXPECT_EQ(assisted, with_batch ? 1 : 0);
            EXPECT_FALSE(scheduler.Consume(task));
            return [&] { ++publications; };
          }
          started.set_value();
          EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                    std::future_status::ready);
          return [&, owner] { publications += *owner; };
        });
    auto other = scheduler.Schedule([&](Mode mode) -> Result {
      EXPECT_EQ(mode, Mode::kPrepare);
      ++assisted;
      return [] {};
    });
    if (with_batch) {
      scheduler.ActivateBatch(scheduler.TakeBatch());
    }
    std::thread worker([&] { workers[0](); });
    started.get_future().wait();
    auto result = scheduler.Consume(task);
    if (result) {
      (*result)();
    } else {
      ADD_FAILURE() << "An unfinished task must return the synchronous result";
    }
    EXPECT_EQ(publications, 1);
    release.set_value();
    worker.join();
    EXPECT_TRUE(weak.expired());
    EXPECT_FALSE(scheduler.Consume(task));
    workers[0]();
    EXPECT_EQ(publications, 1);
    EXPECT_TRUE(scheduler.Consume(other));
  }
}

TEST_F(CreateViewSchedulerTest, CompletionDuringAssistanceDoesNotFallback) {
  std::promise<void> started, release;
  auto gate = release.get_future();
  std::thread worker;
  auto task = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    started.set_value();
    EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(1);
  });
  auto other = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    release.set_value();
    worker.join();
    return std::make_unique<int>(2);
  });
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  worker = std::thread([&] { workers_[0](); });
  started.get_future().wait();
  auto result = scheduler_.Consume(task);
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 1);
  EXPECT_EQ(**scheduler_.Consume(other), 2);
}

TEST_F(CreateViewSchedulerTest,
       WorkerReleasesFallbackInputsBeforeUIConsumption) {
  std::thread::id released_on;
  auto owner = std::shared_ptr<int>(new int(7), [&](int* value) {
    released_on = std::this_thread::get_id();
    delete value;
  });
  std::weak_ptr<int> weak = owner;
  auto task = scheduler_.Schedule([owner](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    return std::make_unique<int>(*owner);
  });
  owner.reset();
  std::thread worker([&] { workers_[0](); });
  auto worker_id = worker.get_id();
  worker.join();
  // Task and queued UI consumption still exist, but no longer retain inputs.
  EXPECT_TRUE(weak.expired());
  EXPECT_EQ(released_on, worker_id);
  EXPECT_EQ(**scheduler_.Consume(task), 7);
}

TEST_F(CreateViewSchedulerTest, PreparationAndFallbackShareOneCaptureSet) {
  auto owner = std::make_shared<int>(7);
  auto task = scheduler_.Schedule([owner](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    return std::make_unique<int>(*owner);
  });
  // Queued preparation and fallback together own only one reference.
  EXPECT_EQ(owner.use_count(), 2);
  workers_[0]();
  EXPECT_EQ(owner.use_count(), 1);
  EXPECT_EQ(**scheduler_.Consume(task), 7);
}

TEST_F(CreateViewSchedulerTest,
       FallbackFinishesFirstAndWorkerReleasesSharedMoveOnlyInputs) {
  std::promise<void> started, release;
  auto gate = release.get_future();
  const int* prepare_input = nullptr;
  const int* fallback_input = nullptr;
  std::atomic_bool released{false};
  std::thread::id released_on;
  auto deleter = [&](int* value) {
    released_on = std::this_thread::get_id();
    released.store(true);
    delete value;
  };
  auto owner = std::unique_ptr<int, decltype(deleter)>(new int(7), deleter);
  auto task =
      scheduler_.Schedule([&, owner = std::move(owner)](CreateMode mode) {
        if (mode == CreateMode::kFallback) {
          fallback_input = owner.get();
          return std::make_unique<int>(*owner + 1);
        }
        prepare_input = owner.get();
        started.set_value();
        EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                  std::future_status::ready);
        return std::make_unique<int>(*owner);
      });
  std::thread worker([&] { workers_[0](); });
  auto worker_id = worker.get_id();
  started.get_future().wait();
  auto result = scheduler_.Consume(task);
  EXPECT_EQ(prepare_input, fallback_input);
  EXPECT_FALSE(released.load());
  release.set_value();
  worker.join();
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 8);
  EXPECT_EQ(released_on, worker_id);
  EXPECT_FALSE(scheduler_.Consume(task));
}

TEST_F(CreateViewSchedulerTest,
       FallbackRetainsInputsWhileWorkerCompletesWithoutHoldingLock) {
  std::promise<void> started, release, finished;
  auto gate = release.get_future();
  auto completed = finished.get_future();
  auto owner = std::make_shared<int>(7);
  std::weak_ptr<int> weak = owner;
  auto task = scheduler_.Schedule([&, owner](CreateMode mode) {
    if (mode == CreateMode::kFallback) {
      release.set_value();
      // Completion can return while fallback still reads the shared inputs.
      EXPECT_EQ(completed.wait_for(std::chrono::seconds(5)),
                std::future_status::ready);
      EXPECT_FALSE(weak.expired());
      return std::make_unique<int>(*owner + 1);
    }
    started.set_value();
    EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(*owner);
  });
  owner.reset();
  std::thread worker([&] {
    workers_[0]();
    finished.set_value();
  });
  started.get_future().wait();
  auto result = scheduler_.Consume(task);
  worker.join();
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 8);
  EXPECT_TRUE(weak.expired());
  EXPECT_FALSE(scheduler_.Consume(task));
}

TEST_F(CreateViewSchedulerTest,
       CompletionRacesFallbackAcquisitionWithoutLosingResultOrInputs) {
  for (int i = 0; i < 200; ++i) {
    std::promise<void> started, release;
    auto gate = release.get_future();
    auto owner = std::make_shared<int>(1);
    std::weak_ptr<int> weak = owner;
    int fallbacks = 0;
    auto task = scheduler_.Schedule([&, owner](CreateMode mode) {
      if (mode == CreateMode::kFallback) {
        ++fallbacks;
        return std::make_unique<int>(*owner + 1);
      }
      started.set_value();
      EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
                std::future_status::ready);
      return std::make_unique<int>(*owner);
    });
    owner.reset();
    std::thread worker([&] { workers_.back()(); });
    started.get_future().wait();
    release.set_value();
    auto result = scheduler_.Consume(task);
    worker.join();
    ASSERT_TRUE(result);
    EXPECT_EQ(**result, fallbacks == 0 ? 1 : 2);
    EXPECT_TRUE(weak.expired());
    EXPECT_FALSE(scheduler_.Consume(task));
    workers_.clear();
    scheduler_.TakeBatch();
  }
}

TEST_F(CreateViewSchedulerTest, ContextFreeTasksDispatchOnAttachmentInOrder) {
  std::vector<int> order;
  auto first = scheduler_.Schedule(
      [&](CreateMode mode) {
        EXPECT_EQ(mode, CreateMode::kPrepare);
        order.push_back(1);
        return std::make_unique<int>(1);
      },
      true);
  auto second = scheduler_.Schedule(
      [&](CreateMode mode) {
        EXPECT_EQ(mode, CreateMode::kPrepare);
        order.push_back(2);
        return std::make_unique<int>(2);
      },
      true);
  EXPECT_TRUE(workers_.empty());
  EXPECT_FALSE(scheduler_.TakeBatch());
  // A UI flush can claim a deferred task before attachment.
  EXPECT_EQ(**scheduler_.Consume(first), 1);
  scheduler_.DispatchDeferred();
  ASSERT_EQ(workers_.size(), 2u);
  workers_[0]();
  workers_[1]();
  scheduler_.DispatchDeferred();
  EXPECT_EQ(workers_.size(), 2u);
  EXPECT_EQ(order, (std::vector<int>{1, 2}));
  EXPECT_EQ(**scheduler_.Consume(second), 2);
  EXPECT_TRUE(scheduler_.TakeBatch());
  EXPECT_FALSE(scheduler_.TakeBatch());
}

TEST_F(CreateViewSchedulerTest, ReentrantConsumptionClaimsBeforePreparation) {
  Scheduler::TaskRef task;
  task = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    EXPECT_FALSE(scheduler_.Consume(task));
    scheduler_.ResetBatch();
    // Consume must retain the task even when its caller releases it.
    task = nullptr;
    return std::make_unique<int>(9);
  });
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  EXPECT_EQ(**scheduler_.Consume(task), 9);
  workers_[0]();
}

TEST_F(CreateViewSchedulerTest,
       ReentrantFlushRetainsOldBatchAndAdvancesCursor) {
  std::promise<void> started;
  std::promise<void> release;
  auto gate = release.get_future();
  std::thread worker;
  auto first = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    started.set_value();
    EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(1);
  });
  auto second = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    release.set_value();
    worker.join();
    return std::make_unique<int>(2);
  });
  Scheduler::TaskRef later;
  Scheduler::TaskRef third;
  third = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    EXPECT_FALSE(scheduler_.Consume(third));
    // Nested consumption must skip the preparation currently on the stack.
    EXPECT_FALSE(scheduler_.Consume(first));
    later = scheduler_.Schedule(
        [](CreateMode) { return std::make_unique<int>(4); });
    scheduler_.ActivateBatch(scheduler_.TakeBatch());
    return std::make_unique<int>(3);
  });
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  worker = std::thread([&] { workers_[0](); });
  started.get_future().wait();
  EXPECT_EQ(**scheduler_.Consume(first), 1);
  EXPECT_EQ(**scheduler_.Consume(second), 2);
  EXPECT_EQ(**scheduler_.Consume(third), 3);
  EXPECT_EQ(**scheduler_.Consume(later), 4);
}

TEST_F(CreateViewSchedulerTest, NestedConsumeSharesAdvancedAssistanceCursor) {
  std::promise<void> first_started, second_started, release_first,
      release_second;
  auto first_gate = release_first.get_future();
  auto second_gate = release_second.get_future();
  std::thread first_worker;
  std::thread second_worker;
  auto first = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    first_started.set_value();
    EXPECT_EQ(first_gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(1);
  });
  auto release = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    release_second.set_value();
    second_worker.join();
    return std::make_unique<int>(2);
  });
  auto second = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    second_started.set_value();
    EXPECT_EQ(second_gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(3);
  });
  auto nested = scheduler_.Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    EXPECT_EQ(**scheduler_.Consume(second), 3);
    release_first.set_value();
    first_worker.join();
    return std::make_unique<int>(4);
  });
  scheduler_.ActivateBatch(scheduler_.TakeBatch());
  first_worker = std::thread([&] { workers_[0](); });
  second_worker = std::thread([&] { workers_[2](); });
  first_started.get_future().wait();
  second_started.get_future().wait();
  EXPECT_EQ(**scheduler_.Consume(first), 1);
  EXPECT_FALSE(scheduler_.Consume(second));
  EXPECT_EQ(**scheduler_.Consume(release), 2);
  EXPECT_EQ(**scheduler_.Consume(nested), 4);
}

TEST_F(CreateViewSchedulerTest,
       PreparationCapturesReleaseAndPagesStayIndependent) {
  Scheduler other([](base::closure) {});
  for (int i = 0; i < 20; ++i) {
    auto owner = std::make_shared<int>(i);
    std::weak_ptr<int> weak = owner;
    auto task = scheduler_.Schedule([owner = std::move(owner)](CreateMode) {
      return std::make_unique<int>(*owner);
    });
    scheduler_.ActivateBatch(scheduler_.TakeBatch());
    EXPECT_FALSE(other.TakeBatch());
    EXPECT_EQ(**scheduler_.Consume(task), i);
    // Preparation captures are released even while the posted task is retained.
    EXPECT_TRUE(weak.expired());
    scheduler_.ResetBatch();
    EXPECT_FALSE(scheduler_.TakeBatch());
  }
}

TEST(CreateViewSchedulerDispatchTest, DefaultDispatchUsesHighPriorityLoop) {
  Scheduler scheduler;
  auto on_worker = std::make_shared<std::promise<bool>>();
  auto dispatched = on_worker->get_future();
  auto task = scheduler.Schedule([on_worker](CreateMode mode) {
    if (mode == CreateMode::kPrepare) {
      on_worker->set_value(base::TaskRunnerManufactor::IsOnConcurrentLoopWorker(
          base::ConcurrentTaskType::HIGH_PRIORITY));
    }
    return std::make_unique<int>(1);
  });
  ASSERT_EQ(dispatched.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(dispatched.get());
  EXPECT_EQ(**scheduler.Consume(task), 1);
}

TEST(CreateViewSchedulerLifetimeTest,
     ReplacingAndResettingBatchesReleasesResults) {
  std::vector<base::closure> workers;
  CreateViewScheduler<std::shared_ptr<int>> scheduler(
      [&](base::closure task) { workers.push_back(std::move(task)); });
  using Mode = CreateViewScheduler<std::shared_ptr<int>>::CreateMode;
  std::weak_ptr<int> previous;
  for (int i = 0; i < 20; ++i) {
    auto result = std::make_shared<int>(i);
    std::weak_ptr<int> current = result;
    scheduler.Schedule([result = std::move(result)](Mode) { return result; });
    workers.back()();
    workers.clear();
    scheduler.ActivateBatch(scheduler.TakeBatch());
    EXPECT_TRUE(previous.expired());
    EXPECT_FALSE(current.expired());
    previous = current;
  }
  scheduler.ResetBatch();
  EXPECT_TRUE(previous.expired());
}

TEST(CreateViewSchedulerLifetimeTest,
     ConsumeRetainsStateAcrossSchedulerTeardown) {
  base::closure worker;
  auto scheduler = std::make_unique<Scheduler>(
      [&](base::closure task) { worker = std::move(task); });
  auto task = scheduler->Schedule([&](CreateMode mode) {
    EXPECT_EQ(mode, CreateMode::kPrepare);
    scheduler.reset();
    return std::make_unique<int>(5);
  });
  scheduler->ActivateBatch(scheduler->TakeBatch());
  EXPECT_EQ(**scheduler->Consume(task), 5);
  EXPECT_FALSE(scheduler);
  worker();
}

TEST(CreateViewSchedulerLifetimeTest, WorkerOutlivesScheduler) {
  base::closure worker;
  int preparations = 0;
  std::weak_ptr<int> weak;
  {
    Scheduler scheduler([&](base::closure task) { worker = std::move(task); });
    auto owner = std::make_shared<int>(1);
    weak = owner;
    scheduler.Schedule([&, owner](CreateMode mode) {
      EXPECT_EQ(mode, CreateMode::kPrepare);
      ++preparations;
      return std::make_unique<int>(*owner);
    });
  }
  EXPECT_FALSE(weak.expired());
  worker();
  worker();
  EXPECT_EQ(preparations, 1);
  EXPECT_TRUE(weak.expired());
}

TEST(CreateViewSchedulerLifetimeTest,
     FallbackCanDestroySchedulerBeforeWorkerEnds) {
  base::closure worker;
  std::promise<void> started, release;
  auto gate = release.get_future();
  auto scheduler = std::make_unique<Scheduler>(
      [&](base::closure task) { worker = std::move(task); });
  auto owner = std::make_shared<int>(7);
  std::weak_ptr<int> weak = owner;
  auto task = scheduler->Schedule([&, owner](CreateMode mode) {
    if (mode == CreateMode::kFallback) {
      scheduler.reset();
      return std::make_unique<int>(*owner + 1);
    }
    started.set_value();
    EXPECT_EQ(gate.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
    return std::make_unique<int>(*owner);
  });
  owner.reset();
  scheduler->ActivateBatch(scheduler->TakeBatch());
  std::thread background([&] { worker(); });
  started.get_future().wait();
  auto result = scheduler->Consume(task);
  EXPECT_FALSE(scheduler);
  release.set_value();
  background.join();
  ASSERT_TRUE(result);
  EXPECT_EQ(**result, 8);
  EXPECT_TRUE(weak.expired());
}

}  // namespace
}  // namespace tasm
}  // namespace lynx

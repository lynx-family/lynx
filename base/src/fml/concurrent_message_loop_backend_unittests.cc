// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/include/fml/concurrent_message_loop_backend.h"
#include "base/include/fml/synchronization/count_down_latch.h"
#include "base/include/fml/thread.h"
#include "gtest/gtest.h"

// The tests hand a backend to the private constructor of ConcurrentMessageLoop.
// It is the only way to get a loop with a backend on the hosts, because the
// system backend is compiled in on HarmonyOS only. Everything else is
// included beforehand and the access specifier is restored right after, so
// that the redefinition only reaches this one header.
#define private public
#include "base/include/fml/concurrent_message_loop.h"
#undef private

namespace lynx {
namespace fml {
namespace {

constexpr size_t kWorkerCount = 4;

// Backend that runs every task on a thread of its own and counts the calls it
// receives from the loop.
class FakeBackend : public ConcurrentLoopBackend {
 public:
  FakeBackend() = default;

  ~FakeBackend() override {
    for (auto& thread : threads_) {
      if (thread.joinable()) {
        thread.join();
      }
    }
  }

  void PostTask(base::closure task) override {
    post_task_count_.fetch_add(1);
    std::lock_guard<std::mutex> lock(threads_mutex_);
    threads_.emplace_back([this, task = std::move(task)]() mutable {
      current_worker_ = this;
      task();
      current_worker_ = nullptr;
    });
  }

  bool RunsTasksOnCurrentThreadWorker() const override {
    runs_tasks_count_.fetch_add(1);
    return current_worker_ == this;
  }

  size_t GetWorkerCount() const override {
    get_worker_count_count_.fetch_add(1);
    return kBackendWorkerCount;
  }

  void Terminate() override { terminate_count_.fetch_add(1); }

  // Not the worker count any loop of these tests is created with.
  static constexpr size_t kBackendWorkerCount = 7;

  std::atomic<int> post_task_count_{0};
  mutable std::atomic<int> runs_tasks_count_{0};
  mutable std::atomic<int> get_worker_count_count_{0};
  std::atomic<int> terminate_count_{0};

 private:
  static thread_local FakeBackend* current_worker_;

  std::mutex threads_mutex_;
  std::vector<std::thread> threads_;
};

thread_local FakeBackend* FakeBackend::current_worker_ = nullptr;

// Waits until the predicate holds, or gives up after |timeout|.
bool WaitUntil(
    const std::function<bool()>& predicate,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!predicate()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

// Counts the calls it receives, one per std worker thread on startup.
Thread::ThreadConfigSetter CountingSetter(std::atomic<int>* call_count) {
  return [call_count](const Thread::ThreadConfig& /*config*/) {
    call_count->fetch_add(1);
  };
}

class ConcurrentMessageLoopBackendTest : public ::testing::Test {
 protected:
  // Creates a loop that forwards to a new FakeBackend, which the loop owns and
  // outlives.
  std::unique_ptr<ConcurrentMessageLoop> CreateLoopWithBackend(
      const Thread::ThreadConfigSetter& setter) {
    auto backend = std::make_unique<FakeBackend>();
    backend_ = backend.get();
    return std::unique_ptr<ConcurrentMessageLoop>(new ConcurrentMessageLoop(
        "with-backend", setter, Thread::ThreadPriority::NORMAL, kWorkerCount,
        std::move(backend)));
  }

  std::unique_ptr<ConcurrentMessageLoop> CreateLoopWithBackend() {
    return CreateLoopWithBackend(Thread::SetCurrentThreadName);
  }

  FakeBackend* backend() const { return backend_; }

 private:
  FakeBackend* backend_ = nullptr;
};

TEST_F(ConcurrentMessageLoopBackendTest, PostTaskIsForwardedToBackend) {
  auto loop = CreateLoopWithBackend();

  CountDownLatch latch(1);
  const std::thread::id caller_thread = std::this_thread::get_id();
  std::thread::id task_thread{};
  std::atomic<int> run_count{0};
  loop->PostTask([&]() {
    task_thread = std::this_thread::get_id();
    run_count.fetch_add(1);
    latch.CountDown();
  });
  latch.Wait();

  EXPECT_EQ(run_count.load(), 1);
  EXPECT_NE(task_thread, caller_thread);
  EXPECT_EQ(backend()->post_task_count_.load(), 1);
}

TEST_F(ConcurrentMessageLoopBackendTest, NullTaskIsNotForwardedToBackend) {
  auto loop = CreateLoopWithBackend();

  loop->PostTask(nullptr);

  EXPECT_EQ(backend()->post_task_count_.load(), 0);
}

TEST_F(ConcurrentMessageLoopBackendTest,
       RunsTasksOnCurrentThreadWorkerIsForwardedToBackend) {
  auto loop = CreateLoopWithBackend();

  EXPECT_FALSE(loop->RunsTasksOnCurrentThreadWorker());

  CountDownLatch latch(1);
  std::atomic<bool> runs_on_worker_inside_task{true};
  loop->PostTask([&]() {
    runs_on_worker_inside_task.store(loop->RunsTasksOnCurrentThreadWorker());
    latch.CountDown();
  });
  latch.Wait();

  EXPECT_TRUE(runs_on_worker_inside_task.load());
  // Once outside the task and once inside it.
  EXPECT_EQ(backend()->runs_tasks_count_.load(), 2);
}

TEST_F(ConcurrentMessageLoopBackendTest, GetWorkerCountIsForwardedToBackend) {
  auto loop = CreateLoopWithBackend();

  EXPECT_EQ(loop->GetWorkerCount(), FakeBackend::kBackendWorkerCount);
  EXPECT_EQ(backend()->get_worker_count_count_.load(), 1);
}

TEST_F(ConcurrentMessageLoopBackendTest, TerminateIsForwardedToBackend) {
  auto loop = CreateLoopWithBackend();

  loop->Terminate();

  EXPECT_EQ(backend()->terminate_count_.load(), 1);
}

TEST_F(ConcurrentMessageLoopBackendTest,
       PostTaskAfterTerminateRunsSynchronouslyOnCaller) {
  auto loop = CreateLoopWithBackend();
  loop->Terminate();

  const std::thread::id caller_thread = std::this_thread::get_id();
  std::atomic<int> run_count{0};
  std::thread::id task_thread{};
  loop->PostTask([&]() {
    task_thread = std::this_thread::get_id();
    run_count.fetch_add(1);
  });

  EXPECT_EQ(run_count.load(), 1);
  EXPECT_EQ(task_thread, caller_thread);
  // The task is run by the loop itself, not handed to the backend.
  EXPECT_EQ(backend()->post_task_count_.load(), 0);
}

TEST_F(ConcurrentMessageLoopBackendTest, NoWorkerThreadIsStartedWithBackend) {
  std::atomic<int> setter_call_count{0};
  auto loop = CreateLoopWithBackend(CountingSetter(&setter_call_count));

  // A task runs to completion and no std worker thread has started: every std
  // worker thread would apply the setter once on startup.
  CountDownLatch latch(1);
  std::atomic<bool> runs_on_worker_inside_task{false};
  loop->PostTask([&]() {
    runs_on_worker_inside_task.store(loop->RunsTasksOnCurrentThreadWorker());
    latch.CountDown();
  });
  latch.Wait();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  EXPECT_TRUE(runs_on_worker_inside_task.load());
  EXPECT_EQ(setter_call_count.load(), 0);
}

TEST(ConcurrentMessageLoopWithoutBackendTest,
     WorkerThreadsAreStartedWithoutBackend) {
  // No system backend is selected on the hosts, so the loop runs on its own
  // std worker threads.
  std::atomic<int> setter_call_count{0};
  const size_t worker_count = 3;
  ConcurrentMessageLoop loop("without-backend",
                             CountingSetter(&setter_call_count),
                             Thread::ThreadPriority::NORMAL, worker_count);

  CountDownLatch latch(1);
  std::atomic<bool> runs_on_worker_inside_task{false};
  loop.PostTask([&]() {
    runs_on_worker_inside_task.store(loop.RunsTasksOnCurrentThreadWorker());
    latch.CountDown();
  });
  latch.Wait();

  EXPECT_TRUE(WaitUntil([&]() {
    return setter_call_count.load() == static_cast<int>(worker_count);
  })) << "Every std worker thread applies the setter once on startup";
  EXPECT_EQ(loop.GetWorkerCount(), worker_count);
  EXPECT_TRUE(runs_on_worker_inside_task.load());
  EXPECT_FALSE(loop.RunsTasksOnCurrentThreadWorker());

  // A std worker thread that is about to go to sleep can miss the wake up of
  // Terminate(), and then never exits, so destroying the loop would block
  // forever. It is a race of the std worker threads that exists independently
  // of the backend, and terminating again wakes the worker up.
  for (int i = 0; i < 20; ++i) {
    loop.Terminate();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

TEST(ConcurrentMessageLoopWithoutBackendTest,
     LoopsCreatedByCreateKeepTheirWorkerThreads) {
  // Loops created by Create() always run on std worker threads.
  std::atomic<int> setter_call_count{0};
  const size_t worker_count = 2;
  auto loop = ConcurrentMessageLoop::Create(CountingSetter(&setter_call_count),
                                            worker_count);

  EXPECT_EQ(loop->GetWorkerCount(), worker_count);
  EXPECT_TRUE(WaitUntil([&]() {
    return setter_call_count.load() == static_cast<int>(worker_count);
  })) << "Every std worker thread applies the setter once on startup";

  for (int i = 0; i < 20; ++i) {
    loop->Terminate();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

}  // namespace
}  // namespace fml
}  // namespace lynx

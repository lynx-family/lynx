// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_CREATE_VIEW_SCHEDULER_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_CREATE_VIEW_SCHEDULER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

#include "base/include/closure.h"
#include "base/include/concurrent_queue.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "core/base/threading/task_runner_manufactor.h"

namespace lynx {
namespace tasm {

// Threading contract: ai/docs/shared_create_view_scheduler.md.
template <typename Result>
class CreateViewScheduler {
 public:
  enum class CreateMode { kPrepare, kFallback };

 private:
  // kPreparing includes preparation claimed by the UI thread. kFinished
  // publishes a result only if the UI has not already claimed fallback.
  enum class State : uint8_t {
    kUnclaimed,
    kPreparing,
    kFallbackRunning,
    kFinished,
  };

 public:
  class Task : public fml::RefCountedThreadSafeStorage {
   public:
    void ReleaseSelf() const override {
      (void)ref_count_.load(std::memory_order_acquire);
      delete this;
    }

   protected:
    Task() = default;

   private:
    friend class CreateViewScheduler;
    virtual Result Invoke(CreateMode mode) = 0;
    virtual void ReleaseInputs() = 0;

    bool IsFinished() const {
      return state_.load(std::memory_order_acquire) == State::kFinished;
    }

    void Run() {
      State expected = State::kUnclaimed;
      if (!state_.compare_exchange_strong(expected, State::kPreparing,
                                          std::memory_order_relaxed)) {
        return;
      }
      result_.emplace(Invoke(CreateMode::kPrepare));
      const auto previous =
          state_.exchange(State::kFinished, std::memory_order_acq_rel);
      if (previous == State::kFallbackRunning || previous == State::kFinished) {
        // Only preparation writes the slot. A fallback never reads it.
        result_.reset();
      }
      if (previous != State::kFallbackRunning) {
        ReleaseInputs();
      }
    }

    void PrepareOnUI() {
      if (preparing_on_ui_) {
        return;
      }
      preparing_on_ui_ = true;
      this->Run();
      preparing_on_ui_ = false;
    }

    Result TakeResult() {
      Result value = std::move(*result_);
      result_.reset();
      return value;
    }

    Result FinishOnUI() {
      State expected = State::kPreparing;
      if (!state_.compare_exchange_strong(expected, State::kFallbackRunning,
                                          std::memory_order_acq_rel)) {
        // Preparation published before this claim. No other consumer exists.
        return TakeResult();
      }
      Result fallback = Invoke(CreateMode::kFallback);
      // Both invocations use the same captures. The second to finish
      // observes kFinished and releases them, whichever thread it is.
      if (state_.exchange(State::kFinished, std::memory_order_acq_rel) ==
          State::kFinished) {
        ReleaseInputs();
      }
      return fallback;
    }

    std::optional<Result> result_;
    std::atomic<State> state_{State::kUnclaimed};
    // UI-thread only. Claim before Run: preparation may reenter Consume.
    bool consumed_ = false;
    bool preparing_on_ui_ = false;
  };
  using TaskRef = fml::RefPtr<Task>;

 private:
  // Keep the operation in the task allocation. Preparation and synchronous
  // fallback may run concurrently through the same const callable.
  template <typename Operation>
  class TaskImpl final : public Task {
   public:
    explicit TaskImpl(Operation operation) : operation_(std::move(operation)) {}

   private:
    Result Invoke(CreateMode mode) override {
      return (*std::as_const(operation_))(mode);
    }
    void ReleaseInputs() override { operation_.reset(); }

    std::optional<Operation> operation_;
  };

  using Queue = base::ConcurrentQueue<TaskRef>;

 public:
  class Batch {
   public:
    explicit Batch(typename Queue::IterableContainer tasks)
        : tasks_(std::move(tasks)), next_(tasks_.begin()) {}

   private:
    friend class CreateViewScheduler;
    TaskRef TakeNext() {
      if (next_ == tasks_.end()) {
        return nullptr;
      }
      // Advance and release this entry before any reentrant JNI callback.
      return std::move(*next_++);
    }
    typename Queue::IterableContainer tasks_;
    typename Queue::Iterator next_;
  };
  using BatchRef = std::shared_ptr<Batch>;
  using Dispatch = std::function<void(base::closure)>;

  CreateViewScheduler()
      : CreateViewScheduler([](base::closure task) {
          base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
              std::move(task), base::ConcurrentTaskType::HIGH_PRIORITY);
        }) {}

  explicit CreateViewScheduler(Dispatch dispatch)
      : dispatch_(std::move(dispatch)) {}

  // Both modes share the same const-callable captures and may run concurrently.
  template <typename Operation>
  TaskRef Schedule(Operation&& operation, bool defer = false) {
    using Impl = TaskImpl<std::decay_t<Operation>>;
    TaskRef task =
        fml::MakeRefCounted<Impl>(std::forward<Operation>(operation));
    if (defer) {
      deferred_.Push(task);
    } else {
      DispatchTask(task);
    }
    return task;
  }

  void DispatchDeferred() {
    auto tasks = deferred_.PopAll();
    for (auto& task : tasks) {
      DispatchTask(std::move(task));
    }
  }

  BatchRef TakeBatch() {
    auto tasks = scheduled_.ReversePopAll();
    return tasks.empty() ? nullptr : std::make_shared<Batch>(std::move(tasks));
  }
  void ActivateBatch(BatchRef batch) { active_batch_ = std::move(batch); }
  void ResetBatch() { active_batch_.reset(); }

  // An engaged optional is the sole consumption, even if Result itself is null.
  // Return nullopt if already claimed or if preparation is on this UI stack.
  // The latter leaves the result available for consumption after preparation.
  std::optional<Result> Consume(TaskRef task) {
    if (task->consumed_ || task->preparing_on_ui_) {
      return std::nullopt;
    }
    task->consumed_ = true;
    if (task->IsFinished()) {
      return task->TakeResult();
    }
    // Preparation may destroy the scheduler; retain state before invoking it.
    auto batch = active_batch_;
    task->PrepareOnUI();
    while (batch && !task->IsFinished()) {
      auto other = batch->TakeNext();
      if (!other) {
        break;
      }
      other->PrepareOnUI();  // Never consume another task's result.
    }
    return task->IsFinished() ? task->TakeResult() : task->FinishOnUI();
  }

 private:
  void DispatchTask(TaskRef task) {
    dispatch_([task]() { task->Run(); });
    scheduled_.Push(std::move(task));
  }

  Dispatch dispatch_;
  Queue deferred_;
  Queue scheduled_;
  BatchRef active_batch_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_CREATE_VIEW_SCHEDULER_H_

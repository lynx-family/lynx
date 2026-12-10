// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_NATIVE_CREATE_VIEW_SCHEDULER_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_NATIVE_CREATE_VIEW_SCHEDULER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

#include "base/include/closure.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "core/base/threading/task_runner_manufactor.h"

namespace lynx {
namespace tasm {

// Lock-free async view creation scheduler isolated to the Android
// native-scheduled create-view path. Every task supports wait-free synchronous
// fallback on the UI thread, so no mutexes or condition variables are needed.
template <typename Result>
class NativeCreateViewScheduler {
 public:
  enum class CreateMode { kPrepare, kFallback };
  using Dispatch = std::function<void(base::closure)>;

 private:
  // Linearizable 1-byte task state machine:
  //   kUnclaimed -> kPreparing -> kPrepared
  //              \-> kFallbackDone (UI claimed unclaimed task directly)
  //   kPreparing -> kFallbackRunning -> kFallbackDone (concurrent fallback)
  static constexpr uint8_t kUnclaimed = 0;
  static constexpr uint8_t kPreparing = 1;
  static constexpr uint8_t kPrepared = 2;
  static constexpr uint8_t kFallbackRunning = 3;
  static constexpr uint8_t kFallbackDone = 4;

 public:
  class Task : public fml::RefCountedThreadSafeStorage {
   public:
    void ReleaseSelf() const override { delete this; }

   protected:
    virtual void RunPrepare() = 0;
    virtual Result RunFallbackDirect() = 0;
    virtual Result RunFallbackConcurrent() = 0;
    virtual void ResetOperation() = 0;

    void PublishPreparedResult(Result&& value) {
      result_.emplace(std::move(value));
      const uint8_t previous =
          state_.exchange(kPrepared, std::memory_order_acq_rel);
      if (previous != kPreparing) {
        // The UI already chose fallback and will never access this result.
        result_.reset();
      }
      if (previous != kFallbackRunning) {
        ResetOperation();
      }
    }

    std::atomic<uint8_t> state_{kUnclaimed};
    std::optional<Result> result_;

   private:
    friend class NativeCreateViewScheduler;

    Result TakePreparedResult() {
      auto value = std::move(*result_);
      result_.reset();
      return value;
    }

    void Run() {
      uint8_t expected = kUnclaimed;
      if (state_.compare_exchange_strong(expected, kPreparing,
                                         std::memory_order_acq_rel,
                                         std::memory_order_relaxed)) {
        RunPrepare();
      }
    }

    void PrepareOnUI() {
      if (!preparing_on_ui_) {
        preparing_on_ui_ = true;
        Run();
        preparing_on_ui_ = false;
      }
    }

    // Intrusive Treiber-stack link owned exclusively by whichever list
    // (deferred_, scheduled_, or Batch) currently holds a reference to Task.
    Task* next_ = nullptr;
    // UI-thread only. Claim before invoking reentrant JNI callbacks.
    bool consumed_ = false;
    bool preparing_on_ui_ = false;
  };
  using TaskRef = fml::RefPtr<Task>;

 private:
  // Owns one already-retained Task reference without extra AddRef/Release
  // traffic when transferring ownership out of intrusive stacks.
  class OwnedTaskPtr {
   public:
    explicit OwnedTaskPtr(Task* raw = nullptr) : ptr_(raw) {}
    ~OwnedTaskPtr() { Reset(); }

    OwnedTaskPtr(const OwnedTaskPtr&) = delete;
    OwnedTaskPtr& operator=(const OwnedTaskPtr&) = delete;
    OwnedTaskPtr(OwnedTaskPtr&& other) noexcept : ptr_(other.Release()) {}
    OwnedTaskPtr& operator=(OwnedTaskPtr&& other) noexcept {
      if (this != &other) {
        Reset(other.Release());
      }
      return *this;
    }

    Task* get() const { return ptr_; }
    Task* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    Task* Release() {
      Task* raw = ptr_;
      ptr_ = nullptr;
      return raw;
    }

    void Reset(Task* raw = nullptr) {
      if (ptr_ != nullptr) {
        ptr_->Release();
      }
      ptr_ = raw;
    }

   private:
    Task* ptr_;
  };

  template <typename Op>
  class TaskImpl final : public Task {
   public:
    explicit TaskImpl(Op&& operation) : operation_(std::move(operation)) {}

   protected:
    void RunPrepare() override {
      const Op& op = *operation_;
      this->PublishPreparedResult(op(CreateMode::kPrepare));
    }

    Result RunFallbackDirect() override {
      // Sole owner (transitioned kUnclaimed -> kFallbackDone); no worker runs.
      const Op& op = *operation_;
      auto result = op(CreateMode::kFallback);
      operation_.reset();
      return result;
    }

    Result RunFallbackConcurrent() override {
      const Op& op = *operation_;
      auto result = op(CreateMode::kFallback);
      // The last invocation releases the shared captures, even when a worker
      // or batch still retains the task.
      const uint8_t previous =
          this->state_.exchange(kFallbackDone, std::memory_order_acq_rel);
      if (previous == kPrepared) {
        operation_.reset();
      }
      return result;
    }

    void ResetOperation() override { operation_.reset(); }

   private:
    std::optional<Op> operation_;
  };

  // Intrusive lock-free Treiber stack transferring TaskRef ownership with
  // zero per-node heap allocations.
  class IntrusiveStack {
   public:
    ~IntrusiveStack() {
      Clear(head_.exchange(nullptr, std::memory_order_acq_rel));
    }

    void Push(TaskRef task) { PushRaw(task.AbandonRef()); }

    void PushRaw(Task* raw) {
      raw->next_ = head_.load(std::memory_order_relaxed);
      while (!head_.compare_exchange_weak(raw->next_, raw,
                                          std::memory_order_release,
                                          std::memory_order_relaxed)) {
      }
    }

    Task* PopAllReversed() {
      return head_.exchange(nullptr, std::memory_order_acq_rel);
    }

    static Task* Reverse(Task* head) {
      Task* previous = nullptr;
      while (head != nullptr) {
        Task* next = head->next_;
        head->next_ = previous;
        previous = head;
        head = next;
      }
      return previous;
    }

    static void Clear(Task* head) {
      while (head != nullptr) {
        Task* next = head->next_;
        head->next_ = nullptr;
        head->Release();
        head = next;
      }
    }

   private:
    std::atomic<Task*> head_{nullptr};
  };

 public:
  class Batch {
   public:
    explicit Batch(Task* head) : head_(head) {}
    ~Batch() { IntrusiveStack::Clear(head_); }

    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;

   private:
    friend class NativeCreateViewScheduler;

    OwnedTaskPtr TakeNext() {
      Task* current = head_;
      if (current == nullptr) {
        return OwnedTaskPtr(nullptr);
      }
      // Advance and release this entry before any reentrant JNI callback.
      head_ = current->next_;
      current->next_ = nullptr;
      return OwnedTaskPtr(current);
    }

    Task* head_ = nullptr;
  };
  using BatchRef = std::shared_ptr<Batch>;

  NativeCreateViewScheduler() = default;
  explicit NativeCreateViewScheduler(Dispatch dispatch)
      : dispatch_(std::move(dispatch)) {}

  NativeCreateViewScheduler(const NativeCreateViewScheduler&) = delete;
  NativeCreateViewScheduler& operator=(const NativeCreateViewScheduler&) =
      delete;

  template <typename Op, typename = std::enable_if_t<std::is_invocable_r_v<
                             Result, const std::decay_t<Op>&, CreateMode>>>
  TaskRef ScheduleWithFallback(Op&& operation, bool defer = false) {
    auto task = fml::MakeRefCounted<TaskImpl<std::decay_t<Op>>>(
        std::forward<Op>(operation));
    TaskRef ref(std::move(task));
    if (defer) {
      deferred_.Push(ref);
    } else {
      DispatchTask(ref);
    }
    return ref;
  }

  void DispatchDeferred() {
    Task* head = IntrusiveStack::Reverse(deferred_.PopAllReversed());
    while (head != nullptr) {
      Task* next = head->next_;
      head->next_ = nullptr;
      DispatchTask(fml::AdoptRef(head));
      head = next;
    }
  }

  BatchRef TakeBatch() {
    Task* head = scheduled_.PopAllReversed();
    return head == nullptr ? nullptr : std::make_shared<Batch>(head);
  }

  void ActivateBatch(BatchRef batch) { active_batch_ = std::move(batch); }
  void ResetBatch() { active_batch_.reset(); }

  std::optional<Result> Consume(TaskRef task) {
    if (task->consumed_ || task->preparing_on_ui_) {
      return std::nullopt;
    }
    task->consumed_ = true;

    // 1. Non-virtual fast path: worker already finished preparing.
    uint8_t state = task->state_.load(std::memory_order_acquire);
    if (state == kPrepared) {
      return task->TakePreparedResult();
    }

    // 2. Unclaimed task: claim directly and run synchronous fallback at this
    //    queue position (avoids async Runnable allocation and double JNI).
    if (state == kUnclaimed) {
      uint8_t expected = kUnclaimed;
      if (task->state_.compare_exchange_strong(expected, kFallbackDone,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
        return task->RunFallbackDirect();
      }
      if (expected == kPrepared) {
        return task->TakePreparedResult();
      }
    }

    // Preparation may destroy the scheduler; retain the snapshot first.
    auto batch = active_batch_;

    // 3. Assist LIFO snapshot while worker is preparing this task.
    while (task->state_.load(std::memory_order_acquire) != kPrepared && batch) {
      auto other = batch->TakeNext();
      if (!other) {
        break;
      }
      other->PrepareOnUI();
    }

    if (task->state_.load(std::memory_order_acquire) == kPrepared) {
      return task->TakePreparedResult();
    }

    // 4. Wait-free takeover: run synchronous fallback concurrently with the
    //    still-running worker; the worker discards its late result when done.
    uint8_t expected = kPreparing;
    if (!task->state_.compare_exchange_strong(expected, kFallbackRunning,
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire)) {
      return task->TakePreparedResult();
    }
    return task->RunFallbackConcurrent();
  }

 private:
  void DispatchTask(TaskRef task) {
    if (dispatch_) {
      dispatch_([task]() { task->Run(); });
    } else {
      base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
          [task]() { task->Run(); }, base::ConcurrentTaskType::HIGH_PRIORITY);
    }
    scheduled_.Push(std::move(task));
  }

  Dispatch dispatch_;
  IntrusiveStack deferred_;
  IntrusiveStack scheduled_;
  BatchRef active_batch_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_NATIVE_CREATE_VIEW_SCHEDULER_H_

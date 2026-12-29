// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_COMMON_BINDINGS_RESOURCE_RESPONSE_PROMISE_H_
#define CORE_RUNTIME_COMMON_BINDINGS_RESOURCE_RESPONSE_PROMISE_H_

#include <future>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/log/logging.h"

namespace lynx {
namespace runtime {

/**
 * Stores a single response for Wait() and AddCallback().
 *
 * SetValue() runs pending callbacks on the resolving thread. Once the
 * response is ready, AddCallback() runs the callback on the calling thread
 * before returning. Callbacks can safely call Wait() or AddCallback() on the
 * same response because they run outside the mutex.
 */
template <typename T>
class ResponsePromise {
 public:
  using ResponsePromiseCallback = base::MoveOnlyClosure<void, T>;

  ResponsePromise() : future_(promise_.get_future().share()) {}

  void AddCallback(ResponsePromiseCallback callback) {
    LOGI("ResponsePromise: AddCallback. " << this);
    std::unique_lock<std::mutex> locker(mutex_);
    if (!result_.has_value()) {
      callbacks_.emplace_back(std::move(callback));
      return;
    }
    // Inline listeners can call then() or wait() on this same response.
    auto value = *result_;
    locker.unlock();
    callback(std::move(value));
  }

  std::optional<T> Wait(double timeout) {
    LOGI("ResponsePromise: Wait " << timeout << " " << this);
    {
      std::lock_guard<std::mutex> locker(mutex_);
      if (result_.has_value()) {
        return result_;
      }
    }

    if (future_.wait_for(std::chrono::duration<double>(timeout)) ==
        std::future_status::ready) {
      auto value = future_.get();
      std::lock_guard<std::mutex> locker(mutex_);
      if (!result_.has_value()) {
        result_ = value;
      }
      return result_;
    }
    return std::nullopt;
  }

  void SetValue(const T& value) {
    LOGI("ResponsePromise: SetValue " << this);
    std::vector<ResponsePromiseCallback> callbacks;
    {
      std::lock_guard<std::mutex> locker(mutex_);
      if (result_.has_value()) {
        return;
      }
      promise_.set_value(value);
      result_ = value;
      callbacks.swap(callbacks_);
    }
    for (auto& cb : callbacks) {
      cb(value);
    }
  }

 private:
  std::promise<T> promise_;
  std::shared_future<T> future_;
  std::mutex mutex_;
  std::optional<T> result_{std::nullopt};

  std::vector<ResponsePromiseCallback> callbacks_;
};
}  // namespace runtime
}  // namespace lynx

#endif  // CORE_RUNTIME_COMMON_BINDINGS_RESOURCE_RESPONSE_PROMISE_H_

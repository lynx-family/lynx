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
 * @brief A Promise wrapper with callback support
 *
 * SetValue publishes the first result and invokes pending callbacks inline.
 * Callbacks added after resolution run immediately on the registering thread.
 * Both paths release the mutex before invoking callbacks so they can safely
 * call Wait or AddCallback on the same promise.
 */
template <typename T>
class ResponsePromise {
 public:
  using ResponsePromiseCallback = base::MoveOnlyClosure<void, T>;

  ResponsePromise() : future_(promise_.get_future().share()) {}

  void AddCallback(ResponsePromiseCallback callback) {
    LOGI("ResponsePromise: AddCallback. " << this);
    std::unique_lock<std::mutex> locker(mutex_);
    if (result_.has_value()) {
      auto result = *result_;
      locker.unlock();
      callback(std::move(result));
      return;
    }
    callbacks_.emplace_back(std::move(callback));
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
    std::unique_lock<std::mutex> locker(mutex_);
    if (result_.has_value()) {
      return;
    }
    promise_.set_value(value);
    result_ = value;
    auto callbacks = std::move(callbacks_);
    locker.unlock();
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

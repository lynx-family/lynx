// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RUNTIME_JS_JSI_V8_V8_ISOLATE_WRAPPER_H_
#define CORE_RUNTIME_JS_JSI_V8_V8_ISOLATE_WRAPPER_H_

#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "core/base/observer/observer_list.h"
#include "core/runtime/js/jsi/jsi.h"
#include "v8.h"

namespace lynx {
namespace runtime {
namespace profile {
class V8RuntimeProfilerWrapperImpl;
}
namespace js {
class V8IsolateInstance : public VMInstance {
 public:
  V8IsolateInstance() = default;
  virtual ~V8IsolateInstance() = default;

  virtual void InitIsolate(const char* arg, bool useSnapshot) = 0;

  // void AddObserver(base::Observer* obs) { observers_.AddObserver(obs); }
  // void RemoveObserver(base::Observer* obs) {
  // observers_.RemoveObserver(obs);
  // }
  virtual v8::Isolate* Isolate() const = 0;
  profile::V8RuntimeProfilerWrapperImpl* GetProfiler();

  using StackCallback = base::MoveOnlyClosure<void, std::string>;
  StackCallback TakeStackCapture() {
    std::lock_guard<std::mutex> lock(capture_mutex_);
    auto callback = std::move(pending_captures_.front());
    pending_captures_.pop_front();
    return callback;
  }
  JSRuntimeType GetRuntimeType() const override { return JSRuntimeType::v8; }
  std::string GetDebugDescription() const override { return "v8"; }
  size_t GetHeapSize() const override {
    if (auto isolate = Isolate(); isolate) {
      v8::HeapStatistics stats;
      isolate->GetHeapStatistics(&stats);
      return stats.used_heap_size();
    }
    return 0;
  }

 protected:
  void RequestStackCapture(v8::InterruptCallback interrupt, StackCallback cb) {
    // One interrupt per request. Requests that never enter JS again are
    // destroyed with the isolate instead of being leaked as interrupt data.
    std::lock_guard<std::mutex> lock(capture_mutex_);
    pending_captures_.emplace_back(std::move(cb));
    Isolate()->RequestInterrupt(interrupt, this);
  }
  std::shared_ptr<profile::V8RuntimeProfilerWrapperImpl> profiler_;

 private:
  std::mutex capture_mutex_;
  std::list<StackCallback> pending_captures_;
};

}  // namespace js

}  // namespace runtime
}  // namespace lynx
#endif  // CORE_RUNTIME_JS_JSI_V8_V8_ISOLATE_WRAPPER_H_

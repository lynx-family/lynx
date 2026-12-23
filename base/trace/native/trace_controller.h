// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef BASE_TRACE_NATIVE_TRACE_CONTROLLER_H_
#define BASE_TRACE_NATIVE_TRACE_CONTROLLER_H_

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/notification_center.h"
#include "base/trace/native/trace_export.h"

namespace lynx {
namespace trace {

enum class RuntimeProfilerType { v8 = 0, quickjs };

struct TRACE_EXPORT TraceConfig {
  static constexpr uint32_t kDefaultBufferSize = 40960;  // kb
  static constexpr uint32_t kDefaultFileWritePeriodMs = 3000;
  static constexpr uint32_t kMemoryTraceFileWritePeriodMs = 300;
  enum RecordMode {
    RECORD_AS_MUCH_AS_POSSIBLE,
    RECORD_UNTIL_FULL,
    RECORD_CONTINUOUSLY,
    ECHO_TO_CONSOLE
  } record_mode;
  uint32_t buffer_size;
  uint32_t file_write_period_ms;
  bool enable_systrace;
  bool is_startup_tracing;
  std::vector<std::string> included_categories;
  std::vector<std::string> excluded_categories;
  std::string file_path;
  int32_t js_profile_interval;
  RuntimeProfilerType js_profile_type;
  bool enable_compress;
  bool enable_memory_trace;
  TraceConfig()
      : record_mode(RECORD_AS_MUCH_AS_POSSIBLE),
        buffer_size(kDefaultBufferSize),
        file_write_period_ms(kDefaultFileWritePeriodMs),
        enable_systrace(false),
        is_startup_tracing(false),
        js_profile_interval(-1),
        js_profile_type(RuntimeProfilerType::quickjs),
        enable_compress(false),
        enable_memory_trace(false) {}
};

// DispatchBegin()/DispatchEnd() of TracePlugin that injected into
// TraceController is called when start/stop lynx trace.
class TRACE_EXPORT TracePlugin
    : public std::enable_shared_from_this<TracePlugin> {
 public:
  TracePlugin() = default;
  virtual ~TracePlugin() = default;
  virtual void DispatchBegin() = 0;
  virtual void DispatchEnd() = 0;
  virtual void DispatchSetup(const std::shared_ptr<TraceConfig>& config) {}
  virtual std::string Name() = 0;
};

using MemoryTracePluginGetter = TracePlugin* (*)();
inline constexpr char kGetMemoryTracePlugin[] = "lynx_get_memory_trace_plugin";

class TRACE_EXPORT TraceController {
 public:
  class Delegate {
   public:
    virtual ~Delegate() = default;
    virtual std::string GenerateTracingFileDir() = 0;
#ifdef OS_ANDROID
    virtual void RefreshATraceTags() = 0;
    virtual void SetIsTracingStarted(bool is_tracing_started) = 0;
#endif  // BASE_TRACE_NATIVE_TRACE_CONTROLLER_H_
    virtual std::vector<std::string> GetMemoryStats() { return {}; }
  };

  TraceController() = default;
  virtual ~TraceController() = default;

  TraceController(const TraceController&) = delete;
  TraceController& operator=(const TraceController&) = delete;
  TraceController(TraceController&&) = delete;
  TraceController& operator=(TraceController&&) = delete;

  static TraceController* Instance();

  void SetDelegate(std::unique_ptr<Delegate> delegate) {
    delegate_ = std::move(delegate);
  }
  Delegate* GetDelegate() const { return delegate_.get(); }
  // Returns the platform trace directory after the delegate is initialized.
  std::string GenerateTracingFileDir() const {
    return delegate_ ? delegate_->GenerateTracingFileDir() : "";
  }

  virtual int StartTracing(const std::shared_ptr<TraceConfig>& config) {
    return -1;
  };
  virtual bool StopTracing(int session_id) { return false; }

  void ConfigureMemoryTrace(TraceConfig& config) {
    // Write continuously to limit the memory used by the trace itself.
    config.record_mode = TraceConfig::RECORD_CONTINUOUSLY;
    config.file_write_period_ms = TraceConfig::kMemoryTraceFileWritePeriodMs;

    // The platform getter can initialize the plugin; call it after Notify
    // releases the notification center lock.
    MemoryTracePluginGetter get_plugin = nullptr;
    base::NotificationCallback::Notify(kGetMemoryTracePlugin,
                                       reinterpret_cast<intptr_t>(&get_plugin));
    if (get_plugin) AddTracePlugin(get_plugin());
  }

  // trace plugin
  virtual void AddTracePlugin(TracePlugin* plugin) {}
  virtual bool DeleteTracePlugin(const std::string& plugin_name) {
    return false;
  }

  // register callback
  virtual void AddCompleteCallback(int session_id,
                                   const std::function<void()> callback) {}
  virtual void RemoveCompleteCallbacks(int session_id) {}

  // startup functions
  virtual void StartStartupTracingIfNeeded() {}
  virtual void SetStartupTracingConfig(std::string config) {}
  virtual std::string GetStartupTracingConfig() { return ""; }
  virtual std::string GetStartupTracingFilePath() { return ""; }
  virtual bool IsTracingStarted() { return false; }
  virtual std::shared_ptr<TraceConfig> GetLastSessionTraceConfig() {
    return nullptr;
  }
  // Returns the config only while tracing with memory collection is active.
  std::shared_ptr<TraceConfig> GetMemoryTraceConfig() {
    if (!IsTracingStarted()) return nullptr;
    auto config = GetLastSessionTraceConfig();
    if (!config || !config->enable_memory_trace) return nullptr;
    return config;
  }

 protected:
  std::unique_ptr<Delegate> delegate_ = nullptr;
};

// Returns the platform trace controller and initializes its delegate when the
// platform can do so without caller state. Android installs the delegate from
// the JNI CreateTraceController entry because it requires a Java owner.
[[maybe_unused]] TRACE_EXPORT TraceController* GetTraceControllerInstance();

}  // namespace trace
}  // namespace lynx

#endif  // BASE_TRACE_NATIVE_TRACE_CONTROLLER_H_

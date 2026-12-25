// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_HSR_SCRIPT_CONTROLLER_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_HSR_SCRIPT_CONTROLLER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "base/include/closure.h"
#include "base/include/fml/task_runner.h"
#include "base/include/fml/time/time_delta.h"
#include "devtool/lynx_devtool/agent/hsr_script_request.h"

namespace lynx {
namespace devtool {

struct HSRScriptExecutionResult {
  bool success = false;
  bool has_value = false;
  std::string value_json;
  std::string error;
};

// Platform-neutral DevTool coordinator for HSR.loadScript and HSR.evaluate.
// Owns the single-slot pending URL fetch state, fetch timeout, source bounds,
// and CDP result formatting on the DevTool task runner.
class HSRScriptController final {
 public:
  static constexpr size_t kMaxSourceBytes = 16 * 1024 * 1024;

  using Callback = base::MoveOnlyClosure<void, Json::Value, const std::string&>;
  using ExecutionCallback = std::function<void(HSRScriptExecutionResult)>;

  struct Backend {
    std::function<bool()> is_debug_enabled;
    std::function<void(const std::string& url, uint64_t request_id)>
        fetch_source;
    std::function<void(HSRScriptRequest::Thread thread, std::string source,
                       std::string url, ExecutionCallback completion)>
        load_script;
    std::function<void(HSRScriptRequest::Thread thread, std::string source,
                       std::string url, bool debug,
                       ExecutionCallback completion)>
        evaluate;
  };

  explicit HSRScriptController(Backend backend);
  ~HSRScriptController() = default;

  HSRScriptController(const HSRScriptController&) = delete;
  HSRScriptController& operator=(const HSRScriptController&) = delete;

  void Handle(HSRScriptRequest request, Callback callback,
              fml::RefPtr<fml::TaskRunner> runner,
              fml::TimeDelta fetch_timeout = fml::TimeDelta::FromSeconds(30));

  void OnSourceFetched(uint64_t request_id, std::string source,
                       std::string error, fml::RefPtr<fml::TaskRunner> runner);

 private:
  struct PendingLoad {
    uint64_t id = 0;
    bool fetching = false;
    HSRScriptRequest::Thread thread = HSRScriptRequest::Thread::kBTS;
    std::string url;
    Callback callback;
    fml::RefPtr<fml::TaskRunner> runner;
  };

  void StartLoad(HSRScriptRequest request, Callback callback,
                 fml::RefPtr<fml::TaskRunner> runner,
                 fml::TimeDelta fetch_timeout);
  void SourceLoaded(uint64_t id, std::string source, const std::string& error);
  void FinishLoad(uint64_t id, const std::string& error);
  void Evaluate(HSRScriptRequest request, Callback callback);

  Backend backend_;
  PendingLoad load_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_HSR_SCRIPT_CONTROLLER_H_

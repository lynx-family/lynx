// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/hsr_script_controller.h"

#include <memory>
#include <utility>

#include "base/include/string/string_utils.h"

namespace lynx {
namespace devtool {
namespace {

const char* EvaluateSourceUrl(HSRScriptRequest::Thread thread) {
  switch (thread) {
    case HSRScriptRequest::Thread::kBTS:
      return "host-script://cdp-bts.js";
    case HSRScriptRequest::Thread::kMTS:
      return "host-script://cdp-mts.js";
    case HSRScriptRequest::Thread::kUI:
      return "host-script://cdp-ui.js";
  }
  return "host-script://cdp-bts.js";
}

}  // namespace

HSRScriptController::HSRScriptController(Backend backend)
    : backend_(std::move(backend)) {}

void HSRScriptController::Handle(HSRScriptRequest request, Callback callback,
                                 fml::RefPtr<fml::TaskRunner> runner,
                                 fml::TimeDelta fetch_timeout) {
  if (!callback) return;
  if (!runner) {
    std::move(callback)(Json::Value(), "HSR DevTool runner is unavailable");
    return;
  }
  // Schema callers may arrive from a platform thread. CDP already runs here.
  fml::TaskRunner::RunNowOrPostTask(runner, [this, request = std::move(request),
                                             callback = std::move(callback),
                                             runner, fetch_timeout]() mutable {
    if (!backend_.is_debug_enabled || !backend_.is_debug_enabled()) {
      std::move(callback)(Json::Value(), "HSR_DEBUG_DISABLED");
    } else if (request.operation == HSRScriptRequest::Operation::kLoadScript) {
      StartLoad(std::move(request), std::move(callback), std::move(runner),
                fetch_timeout);
    } else {
      Evaluate(std::move(request), std::move(callback));
    }
  });
}

void HSRScriptController::OnSourceFetched(uint64_t request_id,
                                          std::string source, std::string error,
                                          fml::RefPtr<fml::TaskRunner> runner) {
  if (!runner) return;
  if (error.empty() && source.size() > kMaxSourceBytes) {
    source.clear();
    error = "INVALID_SCRIPT_SOURCE";
  }
  runner->PostTask([this, request_id, source = std::move(source),
                    error = std::move(error)]() mutable {
    SourceLoaded(request_id, std::move(source), error);
  });
}

void HSRScriptController::StartLoad(HSRScriptRequest request, Callback callback,
                                    fml::RefPtr<fml::TaskRunner> runner,
                                    fml::TimeDelta fetch_timeout) {
  if (load_.callback) {
    std::move(callback)(Json::Value(), "HSR_LOAD_IN_PROGRESS");
    return;
  }
  const auto id = ++load_.id;
  load_.fetching = true;
  load_.callback = std::move(callback);
  load_.runner = std::move(runner);
  load_.thread = request.thread;
  load_.url = request.source_type == HSRScriptRequest::SourceType::kUrl
                  ? request.source
                  : "host-script://cdp-main.js";
  if (request.source_type == HSRScriptRequest::SourceType::kInline) {
    SourceLoaded(id, std::move(request.source), "");
    return;
  }
  if (!base::IsValidUtf8(reinterpret_cast<const uint8_t*>(load_.url.data()),
                         load_.url.size())) {
    FinishLoad(id, "INVALID_SCRIPT_URL");
    return;
  }
  if (!backend_.fetch_source) {
    FinishLoad(id, "HSR_SOURCE_LOAD_FAILED");
    return;
  }
  // A broken resource provider must not retain the global load slot forever.
  // This only expires fetching; it never cancels executing JavaScript.
  load_.runner->PostDelayedTask(
      [this, id] {
        if (load_.id == id && load_.fetching) {
          FinishLoad(id, "HSR_SOURCE_LOAD_TIMEOUT");
        }
      },
      fetch_timeout);
  backend_.fetch_source(load_.url, id);
}

void HSRScriptController::SourceLoaded(uint64_t id, std::string source,
                                       const std::string& error) {
  if (load_.id != id || !load_.callback || !load_.fetching) return;
  load_.fetching = false;
  if (!error.empty()) {
    FinishLoad(id, error);
    return;
  }
  if (!backend_.load_script) {
    FinishLoad(id, "HSR_LOAD_FAILED");
    return;
  }
  auto runner = load_.runner;
  backend_.load_script(
      load_.thread, std::move(source), load_.url,
      [this, id, runner](HSRScriptExecutionResult result) {
        std::string load_error = std::move(result.error);
        if (!result.success && load_error.empty()) {
          load_error = "HSR_LOAD_FAILED";
        }
        runner->PostTask([this, id, error = std::move(load_error)] {
          FinishLoad(id, error);
        });
      });
}

void HSRScriptController::FinishLoad(uint64_t id, const std::string& error) {
  if (load_.id != id || !load_.callback) return;
  auto callback = std::move(load_.callback);
  load_.fetching = false;
  load_.url.clear();
  load_.runner = nullptr;
  std::move(callback)(Json::Value(Json::objectValue), error);
}

void HSRScriptController::Evaluate(HSRScriptRequest request,
                                   Callback callback) {
  if (!backend_.evaluate) {
    std::move(callback)(Json::Value(), "HSR runtime is not connected");
    return;
  }
  auto completion = std::make_shared<Callback>(std::move(callback));
  const char* url = EvaluateSourceUrl(request.thread);
  backend_.evaluate(
      request.thread,
      request.source.empty() ? "void 0;" : std::move(request.source), url,
      request.debug, [completion](HSRScriptExecutionResult result) mutable {
        std::string error = std::move(result.error);
        Json::Value response(Json::objectValue);
        if (result.success) {
          response["valueType"] = result.has_value ? "json" : "undefined";
          if (result.has_value &&
              !Json::Reader().parse(result.value_json, response["value"],
                                    false)) {
            error = "Cannot decode Host Script result JSON";
          }
        }
        if (*completion) {
          auto cb = std::move(*completion);
          std::move(cb)(std::move(response), error);
        }
      });
}

}  // namespace devtool
}  // namespace lynx

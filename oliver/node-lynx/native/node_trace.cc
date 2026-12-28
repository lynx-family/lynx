// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/node_trace.h"

#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "base/include/no_destructor.h"
#include "base/trace/native/trace_controller.h"

namespace lynx::node {
namespace {

// Workers share the process-wide controller. Only the environment that started
// a recording may stop it, including during worker shutdown.
struct NodeTrace {
  std::mutex mutex;
  napi_env owner = nullptr;
  int session_id = -1;

  const char* Start(napi_env env, const std::string& file_path) {
    std::lock_guard<std::mutex> lock(mutex);
    auto* controller = trace::TraceController::Instance();
    if (owner || controller->IsTracingStarted()) {
      return "A trace is already running";
    }
    auto config = std::make_shared<trace::TraceConfig>();
    config->file_path = file_path;
    // Open the file before recording so invalid destinations fail at start.
    config->record_mode = trace::TraceConfig::RECORD_CONTINUOUSLY;
    session_id = controller->StartTracing(config);
    if (session_id < 0) {
      return "Failed to start tracing. Check the output path and Perfetto "
             "support";
    }
    owner = env;
    return nullptr;
  }

  const char* Stop(napi_env env) {
    std::lock_guard<std::mutex> lock(mutex);
    if (owner != env) {
      return "No active trace in this environment";
    }
    owner = nullptr;
    if (!trace::TraceController::Instance()->StopTracing(session_id)) {
      return "Failed to stop tracing";
    }
    return nullptr;
  }
};

NodeTrace& GetNodeTrace() {
  static base::NoDestructor<NodeTrace> trace;
  return *trace;
}

// Perfetto waits for its producers and flushes the file on stop. Keep both
// blocking controller calls off the Node.js event loop.
struct TraceWork {
  napi_env owner;
  std::string file_path;
  napi_async_work work = nullptr;
  napi_deferred deferred = nullptr;
  const char* error = nullptr;

  static void Execute(napi_env, void* data) {
    auto* task = static_cast<TraceWork*>(data);
    auto& trace = GetNodeTrace();
    task->error = task->file_path.empty()
                      ? trace.Stop(task->owner)
                      : trace.Start(task->owner, task->file_path);
  }

  static void Complete(napi_env env, napi_status status, void* data) {
    std::unique_ptr<TraceWork> task(static_cast<TraceWork*>(data));
    napi_delete_async_work(env, task->work);
    napi_value value = nullptr;
    if (status != napi_ok || task->error) {
      napi_value message = nullptr;
      napi_create_string_utf8(
          env, task->error ? task->error : "Trace work cancelled",
          NAPI_AUTO_LENGTH, &message);
      napi_create_error(env, nullptr, message, &value);
      napi_reject_deferred(env, task->deferred, value);
    } else {
      napi_get_undefined(env, &value);
      napi_resolve_deferred(env, task->deferred, value);
    }
  }
};

napi_value QueueTraceWork(napi_env env, const std::string& file_path) {
  auto task = std::make_unique<TraceWork>();
  task->owner = env;
  task->file_path = file_path;
  napi_value name = nullptr;
  napi_value promise = nullptr;
  napi_create_string_utf8(env, file_path.empty() ? "stopTrace" : "startTrace",
                          NAPI_AUTO_LENGTH, &name);
  if (napi_create_promise(env, &task->deferred, &promise) != napi_ok ||
      napi_create_async_work(env, nullptr, name, TraceWork::Execute,
                             TraceWork::Complete, task.get(),
                             &task->work) != napi_ok ||
      napi_queue_async_work(env, task->work) != napi_ok) {
    if (task->work) {
      napi_delete_async_work(env, task->work);
    }
    napi_throw_error(env, nullptr, "Failed to queue trace work");
    return nullptr;
  }
  task.release();
  return promise;
}

}  // namespace

napi_value StartNodeTrace(napi_env env, const std::string& file_path) {
  if (file_path.empty() || file_path.find('\0') != std::string::npos) {
    napi_throw_type_error(env, nullptr, "Invalid trace file path");
    return nullptr;
  }
  return QueueTraceWork(env, file_path);
}

napi_value StopNodeTrace(napi_env env) { return QueueTraceWork(env, {}); }

void CleanupNodeTrace(void* env) {
  GetNodeTrace().Stop(static_cast<napi_env>(env));
}

}  // namespace lynx::node

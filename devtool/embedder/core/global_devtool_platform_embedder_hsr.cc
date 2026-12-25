// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/embedder/core/global_devtool_platform_embedder_hsr.h"

#include <utility>

#include "base/include/no_destructor.h"
#include "core/shell/host_script/runtime/platform/embedder/process_runtime_embedder.h"
#include "devtool/embedder/core/global_devtool_platform_embedder.h"
#include "devtool/lynx_devtool/agent/hsr_script_controller.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator_base.h"

namespace lynx {
namespace devtool {
namespace {
using shell::ProcessRuntime;

ProcessRuntime::Domain RuntimeDomain(HSRScriptRequest::Thread thread) {
  switch (thread) {
    case HSRScriptRequest::Thread::kBTS:
      return ProcessRuntime::Domain::kBTS;
    case HSRScriptRequest::Thread::kMTS:
      return ProcessRuntime::Domain::kMTS;
    case HSRScriptRequest::Thread::kUI:
      return ProcessRuntime::Domain::kUI;
  }
  return ProcessRuntime::Domain::kBTS;
}

HSRScriptExecutionResult ToExecutionResult(ProcessRuntime::Result result) {
  return {result.success, result.has_value, std::move(result.value_json),
          std::move(result.error)};
}

HSRScriptController& Controller() {
  static base::NoDestructor<HSRScriptController> controller(
      HSRScriptController::Backend{
          &shell::IsEmbedderHostScriptDebugEnabled,
          [](const std::string& url, uint64_t request_id) {
            auto runner =
                LynxDevToolMediatorBase::GetDevToolsThread().GetTaskRunner();
            FetchEmbedderHSRScriptSource(
                url, HSRScriptController::kMaxSourceBytes,
                [request_id, runner](std::string source, std::string error) {
                  Controller().OnSourceFetched(request_id, std::move(source),
                                               std::move(error), runner);
                });
          },
          [](HSRScriptRequest::Thread thread, std::string source,
             std::string url,
             HSRScriptController::ExecutionCallback completion) {
            shell::LoadEmbedderHostScriptRuntime(
                std::move(source), std::move(url),
                [completion = std::move(completion)](
                    ProcessRuntime::Result result) mutable {
                  completion(ToExecutionResult(std::move(result)));
                },
                RuntimeDomain(thread));
          },
          [](HSRScriptRequest::Thread thread, std::string source,
             std::string url, bool debug,
             HSRScriptController::ExecutionCallback completion) {
            shell::EvaluateEmbedderHostScriptRuntime(
                RuntimeDomain(thread), std::move(source), std::move(url),
                [completion = std::move(completion)](
                    ProcessRuntime::Result result) mutable {
                  completion(ToExecutionResult(std::move(result)));
                },
                debug);
          }});
  return *controller;
}

}  // namespace

void GlobalDevtoolPlatformEmbedder::HandleHSRScript(
    HSRScriptRequest request,
    GlobalDevToolPlatformFacade::HSRScriptCallback callback) {
  Controller().Handle(
      std::move(request), std::move(callback),
      LynxDevToolMediatorBase::GetDevToolsThread().GetTaskRunner());
}

void GlobalDevtoolPlatformEmbedder::InitHSRRuntime() {
  shell::PrepareEmbedderHostScriptRuntime();
}

void GlobalDevtoolPlatformEmbedder::UpdateHSRDebugState() {
  shell::UpdateEmbedderHostScriptDebugState(
      shell::IsEmbedderHostScriptDebugEnabled());
}

}  // namespace devtool
}  // namespace lynx

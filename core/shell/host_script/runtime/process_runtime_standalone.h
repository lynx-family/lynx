// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_STANDALONE_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_STANDALONE_H_

#include <string>

#include "base/include/fml/task_runner.h"
#include "core/shell/host_script/runtime/host_script_runtime_callbacks.h"
#include "core/shell/host_script/runtime/host_script_task_runners.h"
#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx {
namespace shell {

// Shared by the optional platform Host Script libraries. All entry points use
// the engine-owned runners obtained through GetHostScriptEngine().

// Called on UI after Lynx initialization. Reuses the process runners;
// readiness is reported on each owner after its bootstrap has been installed.
LYNX_EXPORT_FOR_DEVTOOL bool InitializeHostScriptRuntime(
    ProcessRuntime::Completion ready, std::string bootstrap);

// Executes requests on the engine-owned runners.
LYNX_EXPORT_FOR_DEVTOOL void EvaluateHostScriptRuntime(
    ProcessRuntime::Domain domain, std::string source, std::string url,
    ProcessRuntime::Completion completion, bool debug = false,
    std::string ns = "default");

LYNX_EXPORT_FOR_DEVTOOL void LoadHostScriptRuntime(
    std::string source, std::string url, ProcessRuntime::Completion completion,
    ProcessRuntime::Domain domain = ProcessRuntime::Domain::kBTS,
    std::string ns = "default");

// Returns false and reports RUNTIME_NOT_RUNNING through `completion` until the
// engine has prepared the runtime on UI. Once true, it stays true.
bool CheckStandaloneHostScriptReady(
    const ProcessRuntime::Completion& completion);

// The provider table registered with GetHostScriptEngine()->set_provider().
const HostScriptRuntimeCallbacks* GetStandaloneHostScriptRuntimeCallbacks();

void PrepareStandaloneHostScriptRuntime(bool view_created);
void UpdateStandaloneHostScriptDebugState(bool enabled);
bool IsHostScriptDebugEnabled();
const HostScriptEngineOps* GetHostScriptEngineOps();

// Implemented by each platform library.
// Returns the platform-owned local resource root for process Host Scripts.
std::string GetHostScriptResourceRoot();
// Lets LynxViews register as operable Views, independent of DevTool. Commands
// run on `ui_runner`, the platform UI thread.
void EnableHostScriptViewRegistry(fml::RefPtr<fml::TaskRunner> ui_runner);
// Enables or disables UI-domain interception on the UI thread.
void InstallHostScriptViewHooks();
void UninstallHostScriptViewHooks();

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_STANDALONE_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_EMBEDDER_PROCESS_RUNTIME_EMBEDDER_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_EMBEDDER_PROCESS_RUNTIME_EMBEDDER_H_

#include <string>

#include "base/include/fml/task_runner.h"
#include "core/base/lynx_export.h"
#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx {
namespace shell {

// Environment variable consulted when no explicit resource root was set.
inline constexpr char kEmbedderHostScriptResourceRootEnv[] =
    "LYNX_HSR_RESOURCE_ROOT";

// Returns whether both the DevTool lifecycle and Embedder DevTool switch allow
// Host Script execution.
LYNX_EXPORT_FOR_DEVTOOL bool IsEmbedderHostScriptDebugEnabled();

// Overrides or clears the local directory backing resources.readText/readBytes
// for subsequent ProcessRuntime generations.
LYNX_EXPORT_FOR_DEVTOOL void SetEmbedderHostScriptResourceRoot(
    std::string root);
LYNX_EXPORT_FOR_DEVTOOL std::string GetEmbedderHostScriptResourceRoot();

// Registers BTS module interception, binds the UI runner on process registries,
// and lazily initializes the three Host Script domains on the UI runner.
LYNX_EXPORT_FOR_DEVTOOL void PrepareEmbedderHostScriptRuntime(
    fml::RefPtr<fml::TaskRunner> ui_runner = nullptr,
    bool view_created = false);

LYNX_EXPORT_FOR_DEVTOOL void LoadEmbedderHostScriptRuntime(
    std::string source, std::string url, ProcessRuntime::Completion completion,
    ProcessRuntime::Domain domain = ProcessRuntime::Domain::kBTS);

LYNX_EXPORT_FOR_DEVTOOL void EvaluateEmbedderHostScriptRuntime(
    ProcessRuntime::Domain domain, std::string source, std::string url,
    ProcessRuntime::Completion completion, bool debug = false);

// Shuts down a previously enabled Host Script generation when DevTool is
// disabled, or prepares it again on re-enable.
LYNX_EXPORT_FOR_DEVTOOL void UpdateEmbedderHostScriptDebugState(bool enabled);

// Shuts down the current Host Script generation asynchronously.
LYNX_EXPORT_FOR_DEVTOOL void ShutdownEmbedderHostScriptRuntime(
    ProcessRuntime::Completion completion = {});

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_EMBEDDER_PROCESS_RUNTIME_EMBEDDER_H_

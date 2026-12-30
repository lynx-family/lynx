// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <utility>

#include "core/shell/host_script/runtime/host_script_runtime_callbacks.h"
#include "core/shell/host_script/runtime/process_runtime_init.h"
#include "core/shell/host_script/runtime/process_runtime_standalone.h"

namespace lynx {
namespace shell {

bool SetHostScriptRuntimeProvider(const HostScriptRuntimeCallbacks*, bool) {
  return false;
}
void PrepareHostScriptRuntime() {}
void OnHostScriptViewCreated() {}
void RegisterHostScriptView(base::LynxEntityId) {}
void UnregisterHostScriptView(base::LynxEntityId) {}
void UpdateHostScriptDebugState(bool) {}

void LoadHostScriptRuntime(std::string, std::string,
                           ProcessRuntime::Completion completion,
                           ProcessRuntime::Domain, std::string) {
  ProcessRuntime::Result result;
  result.error = "HSR_DEBUG_LIBRARY_REQUIRED";
  if (completion) completion(std::move(result));
}

void EvaluateHostScriptRuntime(ProcessRuntime::Domain domain,
                               std::string source, std::string url,
                               ProcessRuntime::Completion completion,
                               bool debug, std::string) {
  ProcessRuntime::Result result;
  result.error = "HSR_DEBUG_LIBRARY_REQUIRED";
  if (completion) completion(std::move(result));
}

}  // namespace shell
}  // namespace lynx

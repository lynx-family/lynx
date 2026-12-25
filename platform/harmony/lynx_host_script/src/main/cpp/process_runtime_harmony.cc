// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_host_script/src/main/cpp/process_runtime_harmony.h"

#include <string>
#include <utility>

#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_task_runners.h"
#include "core/shell/host_script/runtime/process_runtime_standalone.h"

namespace lynx {
namespace shell {

// Harmony has no packaged local resource root.
std::string GetHostScriptResourceRoot() { return {}; }

void EnableHostScriptViewRegistry(fml::RefPtr<fml::TaskRunner> ui_runner) {
  LynxViewRegistry::GetInstance().SetUIRunner(std::move(ui_runner));
}

// Harmony has no UI-domain interception yet.
void InstallHostScriptViewHooks() {}
void UninstallHostScriptViewHooks() {}

bool InstallHarmonyHostScriptRuntime(bool commit) {
  if (!GetHostScriptEngine()->set_provider(
          GetStandaloneHostScriptRuntimeCallbacks(), commit)) {
    return false;
  }
  if (commit) {
    ProcessRuntime::MarkInstalled();
    // If LynxEnv already initialized the UI thread before install, set_provider
    // triggered PrepareHostScriptRuntime before MarkInstalled(). Re-prepare now
    // so ProcessRuntime starts even when DevTool is disabled.
    HostScriptTaskRunners runners;
    if (GetHostScriptEngine()->get_runners(&runners)) {
      PrepareStandaloneHostScriptRuntime(false);
    }
  }
  return true;
}

}  // namespace shell
}  // namespace lynx

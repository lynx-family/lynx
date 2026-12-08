// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/runtime/js/js_executor.h"
#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx::shell {

// Both realms run on one owner. The framework and its dispatch function must
// outlive the tool. Only value snapshots cross the boundary.
bool InstallFrameworkBridge(runtime::js::Runtime& tool,
                            runtime::js::Runtime& framework,
                            const runtime::js::Function& dispatch);

class HostScriptFramework {
 public:
  using Executor = std::unique_ptr<runtime::js::JSExecutor,
                                   void (*)(runtime::js::JSExecutor*)>;
  ~HostScriptFramework();
  bool Initialize(
      fml::RefPtr<fml::TaskRunner> runner = nullptr,
      std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings = {},
      ProcessRuntime::Guard alive = {});
  Executor CreateToolRealm();
  uintptr_t ContextId() const;

 private:
  Executor executor_{nullptr, nullptr};
  std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings_;
  std::optional<runtime::js::Function> dispatch_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_

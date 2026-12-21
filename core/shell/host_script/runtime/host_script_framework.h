// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_

#include <cstdint>
#include <memory>
#include <string>

#include "core/runtime/js/js_executor.h"
#include "core/shell/host_script/runtime/host_script_bridge.h"
#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx::runtime::js {
class NapiEnvironment;
}  // namespace lynx::runtime::js

namespace lynx::shell {

class HostScriptFramework {
 public:
  using Executor = std::unique_ptr<runtime::js::JSExecutor,
                                   void (*)(runtime::js::JSExecutor*)>;
  HostScriptFramework();
  ~HostScriptFramework();

  bool Initialize(
      fml::RefPtr<fml::TaskRunner> runner = nullptr,
      std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings = {},
      ProcessRuntime::Guard alive = {},
      ProcessRuntime::Domain domain = ProcessRuntime::Domain::kBTS,
      HostScriptBridge::ThreadEvalHandler thread_eval = {},
      HostScriptBridge::Guard runtime_enabled = {});
  Executor CreateToolRealm();
  static std::unique_ptr<runtime::js::NapiEnvironment> CreateNapiEnvironment(
      base::UnsafeWeakPtr<runtime::js::Runtime> runtime,
      fml::RefPtr<fml::TaskRunner> runner);
  bool AttachTool(uint64_t tool_id, Napi::Env tool_env);
  void CommitTool(uint64_t tool_id);
  void DetachTool(uint64_t tool_id);
  void NotifyScriptBegin(const std::string& op, uint64_t tool_id,
                         uint64_t prev_tool_id, const std::string& url,
                         const std::string& source);
  void NotifyScriptEnd(uint64_t tool_id, bool committed, bool success,
                       const std::string& error);
  HostScriptBridge* Bridge() const { return bridge_.get(); }
  uintptr_t ContextId() const;

 private:
  static Executor NewExecutor();
  Executor executor_{nullptr, nullptr};
  std::unique_ptr<runtime::js::NapiEnvironment> napi_;
  std::shared_ptr<HostScriptBridge> bridge_;
  std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_FRAMEWORK_H_

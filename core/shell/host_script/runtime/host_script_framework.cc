// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_framework.h"

#include <string>
#include <utility>
#include <vector>

#include "core/runtime/common/napi/napi_environment.h"
#include "core/runtime/common/napi/napi_runtime_proxy.h"

namespace lynx::shell {
namespace {

void LoadEmptyRealm(runtime::js::JSExecutor& executor) {
  runtime::js::JSRuntimeExternalParams params;
  params.runtime_id = tasm::PageOptions::kUnknownInstanceID;
  params.group_id = "-1";
  executor.loadPreJSBundle(
      [] {
        return std::vector<
            std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>{};
      },
      true, params, tasm::PageOptions{});
}

}  // namespace

HostScriptFramework::HostScriptFramework() = default;

HostScriptFramework::~HostScriptFramework() {
  bindings_.reset();
  if (bridge_) {
    bridge_->Detach();
    bridge_.reset();
  }
  if (napi_) {
    napi_->Detach();
    napi_.reset();
  }
  if (executor_) executor_->Destroy();
}

bool HostScriptFramework::Initialize(
    fml::RefPtr<fml::TaskRunner> runner,
    std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings,
    ProcessRuntime::Guard alive, ProcessRuntime::Domain domain,
    HostScriptBridge::ThreadEvalHandler thread_eval,
    HostScriptBridge::Guard runtime_enabled) {
  executor_ = NewExecutor();
  if (!executor_) return false;
  LoadEmptyRealm(*executor_);
  auto* runtime = executor_->GetJSRuntime().Lock();
  if (!runtime) return false;
  runtime::js::Scope scope(*runtime);
  runtime::js::JSINativeExceptionCollector::Scope exceptions;

  napi_ = CreateNapiEnvironment(executor_->GetJSRuntime(), runner);
  if (!napi_) return false;

  HostScriptBridge::Config cfg;
  cfg.domain = domain;
  cfg.enable_threads = true;
  cfg.runner = runner;
  cfg.alive = alive;
  cfg.runtime_enabled = std::move(runtime_enabled);
  cfg.thread_eval = std::move(thread_eval);
  bridge_ = HostScriptBridge::Create(napi_->proxy()->Env(), std::move(cfg));

  bindings_ = std::move(bindings);
  if (bindings_ &&
      !bindings_->Attach(executor_->GetJSRuntime(), std::move(runner),
                         {std::move(alive), true, bridge_.get()})) {
    return false;
  }
  if (bindings_ && !bindings_->Activate()) return false;
  if (bridge_->InterceptorEnabled() && !bridge_->Activate()) return false;
  if (!bridge_->Bootstrap()) return false;
  return true;
}

HostScriptFramework::Executor HostScriptFramework::CreateToolRealm() {
  auto tool = NewExecutor();
  if (tool) {
    LoadEmptyRealm(*tool);
    auto* runtime = tool->GetJSRuntime().Lock();
    if (runtime) {
      runtime->SetEnableJsBindingApiThrowException(true);
    } else {
      tool->Destroy();
      tool.reset();
    }
  }
  return tool;
}

std::unique_ptr<runtime::js::NapiEnvironment>
HostScriptFramework::CreateNapiEnvironment(
    base::UnsafeWeakPtr<runtime::js::Runtime> runtime,
    fml::RefPtr<fml::TaskRunner> runner) {
  auto* locked = runtime.Lock();
  if (!locked) return nullptr;
  auto proxy = runtime::js::NapiRuntimeProxy::Create(
      *locked,
      std::make_shared<runtime::js::DelegateObserver>(std::move(runner)));
  if (!proxy) return nullptr;
  proxy->SetJSRuntime(std::move(runtime));
  auto napi = std::make_unique<runtime::js::NapiEnvironment>(
      std::make_unique<runtime::js::NapiEnvironment::Delegate>());
  napi->SetRuntimeProxy(std::move(proxy));
  napi->Attach();
  return napi;
}

bool HostScriptFramework::AttachTool(uint64_t tool_id, Napi::Env tool_env) {
  return bridge_ && bridge_->AttachTool(tool_id, tool_env);
}

void HostScriptFramework::CommitTool(uint64_t tool_id) {
  if (bridge_) bridge_->CommitTool(tool_id);
}

void HostScriptFramework::DetachTool(uint64_t tool_id) {
  if (bridge_) bridge_->DetachTool(tool_id);
}

void HostScriptFramework::NotifyScriptBegin(const std::string& op,
                                            uint64_t tool_id,
                                            uint64_t prev_tool_id,
                                            const std::string& url,
                                            const std::string& source) {
  if (bridge_) {
    bridge_->NotifyScriptBegin(op, tool_id, prev_tool_id, url, source);
  }
}

void HostScriptFramework::NotifyScriptEnd(uint64_t tool_id, bool committed,
                                          bool success,
                                          const std::string& error) {
  if (bridge_) bridge_->NotifyScriptEnd(tool_id, committed, success, error);
}

uintptr_t HostScriptFramework::ContextId() const {
  return reinterpret_cast<uintptr_t>(
      executor_->GetJSRuntime().Lock()->getSharedContext().get());
}

}  // namespace lynx::shell

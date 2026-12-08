// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_framework.h"

#include <utility>
#include <vector>

#include "core/shell/host_script/runtime/host_script_value_snapshot.h"
#if defined(OS_ANDROID)
#include "core/shell/host_script/runtime/platform/android/process_runtime_android.h"
#endif

namespace lynx::shell {
namespace {
using runtime::js::Buffer;
using runtime::js::Function;
using runtime::js::JSExecutor;
using runtime::js::JSINativeException;
using runtime::js::JSINativeExceptionCollector;
using runtime::js::JSRuntimeExternalParams;
using runtime::js::PropNameID;
using runtime::js::Runtime;
using runtime::js::Scope;
using runtime::js::String;
using runtime::js::StringBuffer;
using runtime::js::Value;

HostScriptFramework::Executor NewExecutor(Runtime* framework) {
#if defined(OS_ANDROID)
  auto executor = CreateHostScriptExecutor();
#else
  HostScriptFramework::Executor executor(
      new JSExecutor("-1", nullptr, nullptr, true),
      [](JSExecutor* ptr) { delete ptr; });
#endif
  if (executor && framework) executor->InitSiblingRealm(*framework);
  return executor;
}

constexpr char kFramework[] = R"JS((() => {
  const views = new Map();
  if (typeof interceptor !== 'undefined') {
    interceptor.on('view.created', view => {
      const id = view.viewId;
      views.set(id, view);
      view.on('destroyed', () => {
        if (views.get(id) === view) views.delete(id);
      });
    });
  }
  return (method, data) => {
    if (method !== 'view.lookup') throw new TypeError('Unknown framework operation');
    const view = views.get(data.viewId);
    return view && view.available ? { id: Number(view.viewId), url: view.url } : null;
  };
})())JS";

JSINativeException BridgeError(const std::string& message) {
  return JSINativeException("TypeError", message, "at host-script-framework",
                            false, 20103);
}
}  // namespace

HostScriptFramework::~HostScriptFramework() {
  dispatch_.reset();
  bindings_.reset();
  if (executor_) executor_->Destroy();
}

bool HostScriptFramework::Initialize(
    fml::RefPtr<fml::TaskRunner> runner,
    std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings,
    ProcessRuntime::Guard alive) {
  executor_ = NewExecutor(nullptr);
  if (!executor_) return false;
  JSRuntimeExternalParams params;
  params.runtime_id = tasm::PageOptions::kUnknownInstanceID;
  params.group_id = "-1";
  executor_->loadPreJSBundle(
      [] {
        return std::vector<std::pair<std::string, std::shared_ptr<Buffer>>>{};
      },
      true, params, tasm::PageOptions{});
  auto* runtime = executor_->GetJSRuntime().Lock();
  if (!runtime) return false;
  Scope scope(*runtime);
  JSINativeExceptionCollector::Scope exceptions;
  bindings_ = std::move(bindings);
  if (bindings_ &&
      (!bindings_->Attach(executor_->GetJSRuntime(), std::move(runner),
                          {std::move(alive), {}, true}) ||
       !bindings_->Activate())) {
    return false;
  }
  auto handler = runtime->evaluateJavaScript(
      std::make_shared<StringBuffer>(kFramework), "host-script-framework.js");
  if (!handler.has_value() || !handler->isObject()) return false;
  auto object = handler->getObject(*runtime);
  if (!object.isFunction(*runtime)) return false;
  dispatch_.emplace(std::move(object).getFunction(*runtime));
  return true;
}

HostScriptFramework::Executor HostScriptFramework::CreateToolRealm() {
  auto& framework = *executor_->GetJSRuntime().Lock();
  auto tool = NewExecutor(&framework);
  if (tool) {
    auto* runtime = tool->GetJSRuntime().Lock();
    if (runtime) runtime->SetEnableJsBindingApiThrowException(true);
    if (!runtime || !InstallFrameworkBridge(*runtime, framework, *dispatch_)) {
      tool->Destroy();
      tool.reset();
    }
  }
  return tool;
}

bool InstallFrameworkBridge(Runtime& tool, Runtime& framework,
                            const Function& dispatch) {
  auto call = Function::createFromHostFunction(
      tool, PropNameID::forAscii(tool, "__hostScriptFramework"), 2,
      [&framework, &dispatch](
          Runtime& source, const Value&, const Value* args,
          size_t count) -> base::expected<Value, JSINativeException> {
        if (count != 2 || !args[0].isString())
          return base::unexpected(BridgeError("Expected a method and payload"));
        auto payload = SnapshotJSValue(source, args[1]);
        if (!payload)
          return base::unexpected(BridgeError("Unsupported framework payload"));
        auto method = args[0].getString(source).utf8(source);
        std::optional<lepus::Value> reply;
        {
          Scope scope(framework);
          JSINativeExceptionCollector::Scope exceptions;
          auto result = dispatch.call(framework,
                                      String::createFromUtf8(framework, method),
                                      RestoreJSValue(framework, *payload));
          if (!result) {
            const auto& error =
                JSINativeExceptionCollector::Instance()->GetException();
            return base::unexpected(BridgeError(
                error ? error->message() : "Framework call failed"));
          }
          reply = SnapshotJSValue(framework, *result);
        }
        if (!reply)
          return base::unexpected(BridgeError("Unsupported framework reply"));
        return RestoreJSValue(source, *reply);
      });
  return tool.global().setProperty(tool, "__hostScriptFramework",
                                   std::move(call));
}

uintptr_t HostScriptFramework::ContextId() const {
  return reinterpret_cast<uintptr_t>(
      executor_->GetJSRuntime().Lock()->getSharedContext().get());
}

}  // namespace lynx::shell

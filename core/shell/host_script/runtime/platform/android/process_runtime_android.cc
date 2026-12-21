// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/platform/android/process_runtime_android.h"

#include <atomic>
#include <string>
#include <utility>

#include "base/include/log/logging.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/shell/host_script/android/runtime/process_runtime_init_android.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_framework.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"
#include "core/shell/host_script/runtime/platform/android/host_script_task_runners.h"
#include "core/shell/host_script/runtime/platform/android/host_script_view_hooks_android.h"

namespace lynx {
namespace shell {
namespace {
std::atomic<bool> ui_initialized{false};
std::atomic<bool> view_created{false};
std::atomic<bool> debug_was_enabled{false};
std::atomic<bool (*)()> debug_enabled_reader{nullptr};
std::atomic<const HostScriptExecutorFactory*> executor_factory{nullptr};
std::atomic<const HostScriptEngineOps*> engine_ops{nullptr};

ProcessRuntime::BindingFactory CreateAndroidProcessBindings() {
  return HostScriptInterceptorBindings::CreateFactory(
      GetHostScriptResourceRoot());
}

// UI setup is published once and stays valid for the process lifetime.
bool CheckUIInitialized(const ProcessRuntime::Completion& completion) {
  if (ui_initialized.load(std::memory_order_acquire)) return true;
  ProcessRuntime::Result result;
  result.error = kHostScriptErrRuntimeNotRunning;
  if (completion) completion(std::move(result));
  return false;
}
}  // namespace

bool IsHostScriptDebugEnabled() {
  auto reader = debug_enabled_reader.load(std::memory_order_acquire);
  return reader && reader();
}

const HostScriptEngineOps* GetHostScriptEngineOps() {
  return engine_ops.load(std::memory_order_acquire);
}

HostScriptFramework::Executor HostScriptFramework::NewExecutor() {
  const auto* factory = executor_factory.load(std::memory_order_acquire);
  if (!factory || !factory->create || !factory->destroy)
    return {nullptr, nullptr};
  return {factory->create(), factory->destroy};
}

bool InitializeHostScriptRuntime(ProcessRuntime::Completion ready,
                                 std::string bootstrap) {
  HostScriptTaskRunners runners;
  if (!GetHostScriptEngine()->get_runners(&runners)) return false;
  executor_factory.store(runners.executor_factory, std::memory_order_release);
  debug_enabled_reader.store(runners.is_debug_enabled,
                             std::memory_order_release);
  if (IsHostScriptDebugEnabled())
    debug_was_enabled.store(true, std::memory_order_release);
  engine_ops.store(runners.engine_ops, std::memory_order_release);
  return ProcessRuntime::GetInstance().Initialize(
      {runners.bts, runners.mts, runners.ui}, std::move(ready),
      CreateAndroidProcessBindings(), std::move(bootstrap));
}

void LoadHostScriptRuntime(std::string source, std::string url,
                           ProcessRuntime::Completion completion,
                           ProcessRuntime::Domain domain) {
  // GetRunner waits until UI setup; reject before asking for that runner.
  if (!CheckUIInitialized(completion)) return;
  fml::TaskRunner::RunNowOrPostTask(
      base::UIThread::GetRunner(),
      [domain, source = std::move(source), url = std::move(url),
       completion = std::move(completion)]() mutable {
        PrepareStandaloneHostScriptRuntime(false);
        ProcessRuntime::GetInstance().LoadScript(
            std::move(source), std::move(url), std::move(completion), domain);
      });
}

void EvaluateHostScriptRuntime(ProcessRuntime::Domain domain,
                               std::string source, std::string url,
                               ProcessRuntime::Completion completion,
                               bool debug) {
  if (!CheckUIInitialized(completion)) return;
  ProcessRuntime::GetInstance().Evaluate(
      domain, std::move(source), std::move(url), std::move(completion), debug);
}

void PrepareStandaloneHostScriptRuntime(bool had_view) {
  fml::TaskRunner::RunNowOrPostTask(base::UIThread::GetRunner(), [had_view] {
    ui_initialized.store(true, std::memory_order_release);
    if (had_view) view_created.store(true, std::memory_order_release);
    HostScriptTaskRunners runners;
    if (!GetHostScriptEngine()->get_runners(&runners)) return;
    executor_factory.store(runners.executor_factory, std::memory_order_release);
    debug_enabled_reader.store(runners.is_debug_enabled,
                               std::memory_order_release);
    if (IsHostScriptDebugEnabled())
      debug_was_enabled.store(true, std::memory_order_release);
    engine_ops.store(runners.engine_ops, std::memory_order_release);
    DCHECK(runners.ui->RunsTasksOnCurrentThread());
    EnableHostScriptViewRegistry(runners.ui);
    HostScriptPlatformRegistry::GetInstance().SetUIRunner(runners.ui);
    InstallHostScriptViewHooks();
    auto& runtime = ProcessRuntime::GetInstance();
    runtime.Initialize({runners.bts, runners.mts, runners.ui}, {},
                       CreateAndroidProcessBindings(), {},
                       ProcessRuntime::InitializationMode::kLazy);
    if (view_created.load(std::memory_order_acquire))
      runtime.InitializeBindings();
  });
}

void UpdateStandaloneHostScriptDebugState(bool) {
  if (!ui_initialized.load(std::memory_order_acquire)) return;
  fml::TaskRunner::RunNowOrPostTask(base::UIThread::GetRunner(), [] {
    if (IsHostScriptDebugEnabled()) {
      debug_was_enabled.store(true, std::memory_order_release);
      PrepareStandaloneHostScriptRuntime(false);
    } else {
      UninstallHostScriptViewHooks();
      // Only shut down on an explicit enabled -> disabled transition so tests
      // and hosts driving LynxHostScript directly without DevTool stay intact.
      if (debug_was_enabled.exchange(false, std::memory_order_acq_rel)) {
        ProcessRuntime::GetInstance().Shutdown([](ProcessRuntime::Result) {
          if (IsHostScriptDebugEnabled()) {
            PrepareStandaloneHostScriptRuntime(false);
          }
        });
      }
    }
  });
}

}  // namespace shell
}  // namespace lynx

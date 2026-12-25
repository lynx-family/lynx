// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/platform/embedder/process_runtime_embedder.h"

#include <atomic>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <utility>

#include "base/include/closure.h"
#include "base/include/no_destructor.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/host_script_module_interceptor.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"

namespace lynx {
namespace shell {
namespace {

struct EmbedderRuntimeState {
  std::mutex mutex;
  std::string resource_root;
  fml::RefPtr<fml::TaskRunner> ui_runner;
  std::atomic<bool> ui_initialized{false};
  std::atomic<bool> view_created{false};

  // Owned and mutated exclusively on "ui_runner" to serialize asynchronous
  // generation shutdown against subsequent prepare/load/evaluate operations.
  std::deque<base::MoveOnlyClosure<void>> ui_queue;
  bool shutting_down = false;
  bool draining_ui_queue = false;
  bool debug_was_enabled = false;
};

EmbedderRuntimeState& State() {
  static base::NoDestructor<EmbedderRuntimeState> state;
  return *state;
}

std::string ReadEnvResourceRoot() {
#if defined(_WIN32)
  char* buf = nullptr;
  size_t len = 0;
  // cspell:ignore dupenv
  if (_dupenv_s(&buf, &len, kEmbedderHostScriptResourceRootEnv) != 0 || !buf) {
    return {};
  }
  std::string value(buf);
  std::free(buf);
  return value;
#else
  const char* env = std::getenv(kEmbedderHostScriptResourceRootEnv);
  return env ? std::string(env) : std::string{};
#endif
}

fml::RefPtr<fml::TaskRunner> ResolveUIRunner(
    fml::RefPtr<fml::TaskRunner> candidate) {
  auto& state = State();
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (candidate) {
      state.ui_runner = candidate;
      state.ui_initialized.store(true, std::memory_order_release);
      return state.ui_runner;
    }
    if (state.ui_runner) {
      return state.ui_runner;
    }
  }
  auto runner = base::UIThread::GetRunner();
  if (runner) {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.ui_runner) {
      state.ui_runner = runner;
    }
    state.ui_initialized.store(true, std::memory_order_release);
    return state.ui_runner;
  }
  return nullptr;
}

ProcessRuntime::BindingFactory CreateEmbedderProcessBindings() {
  return HostScriptInterceptorBindings::CreateFactory(
      GetEmbedderHostScriptResourceRoot());
}

ProcessRuntime::Result MakeFailure(ProcessRuntime::Domain domain,
                                   const char* error) {
  ProcessRuntime::Result result;
  result.domain = HostScriptDomainName(domain);
  result.error = error;
  return result;
}

void DrainUIQueue() {
  auto& state = State();
  if (state.draining_ui_queue) {
    return;
  }
  state.draining_ui_queue = true;
  while (!state.shutting_down && !state.ui_queue.empty()) {
    auto next = std::move(state.ui_queue.front());
    state.ui_queue.pop_front();
    next();
  }
  state.draining_ui_queue = false;
}

void EnqueueOnUIThread(const fml::RefPtr<fml::TaskRunner>& ui_runner,
                       base::MoveOnlyClosure<void> task) {
  fml::TaskRunner::RunNowOrPostTask(
      ui_runner, [task = std::move(task)]() mutable {
        State().ui_queue.push_back(std::move(task));
        DrainUIQueue();
      });
}

void StartShutdownOnUIThread(const fml::RefPtr<fml::TaskRunner>& ui_runner,
                             ProcessRuntime::Completion completion) {
  auto& state = State();
  state.debug_was_enabled = false;
  state.shutting_down = true;
  ProcessRuntime::GetInstance().Shutdown(
      [ui_runner,
       completion = std::move(completion)](ProcessRuntime::Result res) mutable {
        fml::TaskRunner::RunNowOrPostTask(
            ui_runner, [res = std::move(res),
                        completion = std::move(completion)]() mutable {
              State().shutting_down = false;
              if (completion) {
                completion(std::move(res));
              }
              DrainUIQueue();
            });
      });
}

void PrepareOnUIThread(const fml::RefPtr<fml::TaskRunner>& ui_runner,
                       bool had_view) {
  auto& state = State();
  if (had_view) {
    state.view_created.store(true, std::memory_order_release);
  }
  HostScriptModuleInterceptor::Register();
  LynxViewRegistry::GetInstance().SetUIRunner(ui_runner);
  HostScriptPlatformRegistry::GetInstance().SetUIRunner(ui_runner);
  if (!IsEmbedderHostScriptDebugEnabled()) {
    return;
  }
  state.debug_was_enabled = true;
  // Embedder LynxTemplateRenderer uses ALL_ON_UI for TASM and Lynx_JS for BTS.
  base::TaskRunnerManufactor runners(base::ALL_ON_UI, false, false);
  auto mts_runner = runners.GetTASMTaskRunner();
  if (!mts_runner) {
    mts_runner = ui_runner;
  }
  auto& runtime = ProcessRuntime::GetInstance();
  runtime.Initialize({runners.GetJSTaskRunner(), mts_runner, ui_runner}, {},
                     CreateEmbedderProcessBindings(), {},
                     ProcessRuntime::InitializationMode::kLazy);
  if (state.view_created.load(std::memory_order_acquire)) {
    runtime.InitializeBindings();
  }
}

}  // namespace

bool IsEmbedderHostScriptDebugEnabled() {
  return tasm::DevToolLifecycle::GetInstance().IsEnabled() &&
         tasm::LynxEnv::GetInstance().IsDevToolEnabled();
}

void SetEmbedderHostScriptResourceRoot(std::string root) {
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.resource_root = std::move(root);
}

std::string GetEmbedderHostScriptResourceRoot() {
  {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.resource_root.empty()) {
      return state.resource_root;
    }
  }
  return ReadEnvResourceRoot();
}

void PrepareEmbedderHostScriptRuntime(fml::RefPtr<fml::TaskRunner> ui_runner,
                                      bool view_created) {
  HostScriptModuleInterceptor::Register();
  if (view_created) {
    State().view_created.store(true, std::memory_order_release);
  }
  auto resolved = ResolveUIRunner(std::move(ui_runner));
  if (!resolved) {
    return;
  }
  EnqueueOnUIThread(resolved, [resolved, view_created] {
    PrepareOnUIThread(resolved, view_created);
  });
}

void LoadEmbedderHostScriptRuntime(std::string source, std::string url,
                                   ProcessRuntime::Completion completion,
                                   ProcessRuntime::Domain domain) {
  if (!IsEmbedderHostScriptDebugEnabled()) {
    UpdateEmbedderHostScriptDebugState(false);
    if (completion) {
      completion(MakeFailure(domain, kHostScriptErrHsrDebugDisabled));
    }
    return;
  }
  auto ui_runner = ResolveUIRunner(nullptr);
  if (!ui_runner) {
    if (completion) {
      completion(MakeFailure(domain, kHostScriptErrRuntimeNotRunning));
    }
    return;
  }
  EnqueueOnUIThread(ui_runner, [ui_runner, domain, source = std::move(source),
                                url = std::move(url),
                                completion = std::move(completion)]() mutable {
    if (!IsEmbedderHostScriptDebugEnabled()) {
      if (completion) {
        completion(MakeFailure(domain, kHostScriptErrHsrDebugDisabled));
      }
      return;
    }
    PrepareOnUIThread(ui_runner, false);
    ProcessRuntime::GetInstance().LoadScript(std::move(source), std::move(url),
                                             std::move(completion), domain);
  });
}

void EvaluateEmbedderHostScriptRuntime(ProcessRuntime::Domain domain,
                                       std::string source, std::string url,
                                       ProcessRuntime::Completion completion,
                                       bool debug) {
  if (!IsEmbedderHostScriptDebugEnabled()) {
    UpdateEmbedderHostScriptDebugState(false);
    if (completion) {
      completion(MakeFailure(domain, kHostScriptErrHsrDebugDisabled));
    }
    return;
  }
  auto ui_runner = ResolveUIRunner(nullptr);
  if (!ui_runner) {
    if (completion) {
      completion(MakeFailure(domain, kHostScriptErrRuntimeNotRunning));
    }
    return;
  }
  EnqueueOnUIThread(
      ui_runner,
      [ui_runner, domain, source = std::move(source), url = std::move(url),
       completion = std::move(completion), debug]() mutable {
        if (!IsEmbedderHostScriptDebugEnabled()) {
          if (completion) {
            completion(MakeFailure(domain, kHostScriptErrHsrDebugDisabled));
          }
          return;
        }
        PrepareOnUIThread(ui_runner, false);
        ProcessRuntime::GetInstance().Evaluate(domain, std::move(source),
                                               std::move(url),
                                               std::move(completion), debug);
      });
}

void UpdateEmbedderHostScriptDebugState(bool enabled) {
  if (!State().ui_initialized.load(std::memory_order_acquire)) {
    return;
  }
  auto ui_runner = ResolveUIRunner(nullptr);
  if (!ui_runner) {
    return;
  }
  EnqueueOnUIThread(ui_runner, [ui_runner, enabled] {
    if (!enabled || !IsEmbedderHostScriptDebugEnabled()) {
      if (State().debug_was_enabled) {
        StartShutdownOnUIThread(ui_runner, {});
      }
      return;
    }
    PrepareOnUIThread(ui_runner, false);
  });
}

void ShutdownEmbedderHostScriptRuntime(ProcessRuntime::Completion completion) {
  auto ui_runner = ResolveUIRunner(nullptr);
  if (!ui_runner) {
    ProcessRuntime::GetInstance().Shutdown(std::move(completion));
    return;
  }
  EnqueueOnUIThread(ui_runner,
                    [ui_runner, completion = std::move(completion)]() mutable {
                      StartShutdownOnUIThread(ui_runner, std::move(completion));
                    });
}

}  // namespace shell
}  // namespace lynx

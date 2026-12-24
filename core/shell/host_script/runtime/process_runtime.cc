// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/process_runtime.h"

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/lynx_actor.h"
#include "base/include/string/string_utils.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/runtime/common/napi/napi_environment.h"
#include "core/runtime/js/js_executor.h"
#include "core/runtime/js/jsi/quickjs/quickjs_runtime.h"
#include "core/shell/host_script/runtime/host_script_bridge.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_framework.h"

namespace lynx {
namespace shell {

namespace {
std::atomic<bool> host_script_installed{false};
}  // namespace

void ProcessRuntime::MarkInstalled() { host_script_installed = true; }

bool ProcessRuntime::IsInstalled() { return host_script_installed; }

bool IsHostScriptRuntimeEnabled() {
#if defined(OS_ANDROID)
  // The optional Android library owns the process runtime.
  return true;
#else
  return ProcessRuntime::IsInstalled() ||
         tasm::DevToolLifecycle::GetInstance().IsEnabled();
#endif
}

namespace {

using Domain = ProcessRuntime::Domain;
using Result = ProcessRuntime::Result;
using Completion = ProcessRuntime::Completion;
using Guard = ProcessRuntime::Guard;
using BindingFactory = ProcessRuntime::BindingFactory;
using InitializationMode = ProcessRuntime::InitializationMode;
enum class ProcessState { kRunning, kStopping, kStopped };
enum class CompletionValue { kJSON, kSynchronous, kIgnored };

std::string CurrentThread() {
  std::ostringstream stream;
  stream << std::this_thread::get_id();
  return stream.str();
}

using Owners = std::array<fml::RefPtr<fml::TaskRunner>, kHostScriptDomainCount>;

bool IsValidDomain(Domain domain) {
  return HostScriptDomainIndex(domain) < kHostScriptDomainCount;
}

// Input-byte normalization only; JavaScript syntax belongs to the engine.
bool NormalizeScriptSource(std::string& source, bool allow_empty = false) {
  // Single script / evaluate source cap (keep aligned with Android CDP fetch).
  constexpr size_t kMaxSourceBytes = 16 * 1024 * 1024;
  if ((!allow_empty && source.empty()) || source.size() > kMaxSourceBytes ||
      !base::IsValidUtf8(reinterpret_cast<const uint8_t*>(source.data()),
                         source.size()))
    return false;
  if (source.compare(0, 3, "\xEF\xBB\xBF") == 0) source.erase(0, 3);
  return allow_empty || !source.empty();
}

Result WithError(Result result, std::string error) {
  result.success = false;
  result.has_value = false;
  result.value_json.clear();
  result.error = std::move(error);
  result.executing_thread = CurrentThread();
  return result;
}

class ScopedQuickJSInterrupt final {
 public:
  ScopedQuickJSInterrupt(runtime::js::Runtime& runtime, const Guard& guard)
      : guard_(guard) {
    if (!guard_ || runtime.type() != runtime::js::JSRuntimeType::quickjs) {
      return;
    }
    auto* qjs_runtime = static_cast<runtime::js::QuickjsRuntime*>(&runtime);
    rt_ = qjs_runtime->getJSRuntime();
    if (rt_) {
      LEPUS_SetInterruptHandler(rt_, &HandleInterrupt, this);
    }
  }

  ~ScopedQuickJSInterrupt() {
    if (rt_) {
      LEPUS_SetInterruptHandler(rt_, nullptr, nullptr);
    }
  }

  bool WasInterrupted() const { return interrupted_; }

 private:
  static int HandleInterrupt(LEPUSRuntime*, void* opaque) {
    auto* self = static_cast<ScopedQuickJSInterrupt*>(opaque);
    if (self->guard_ && !self->guard_()) {
      self->interrupted_ = true;
      return 1;
    }
    return 0;
  }

  const Guard& guard_;
  LEPUSRuntime* rt_ = nullptr;
  bool interrupted_ = false;
};

// One replaceable tool realm, owned exclusively by the domain runner.
// All native capabilities live in the persistent HostScriptFramework bridge.
class DomainRuntime final {
 public:
  DomainRuntime(Result identity, fml::RefPtr<fml::TaskRunner> runner,
                std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings,
                std::shared_ptr<std::atomic<ProcessState>> lifetime,
                HostScriptFramework& framework)
      : identity_(std::move(identity)),
        runner_(std::move(runner)),
        bindings_(std::move(bindings)),
        lifetime_(std::move(lifetime)),
        framework_(framework) {}

  ~DomainRuntime() {
    DCHECK(runner_->RunsTasksOnCurrentThread());
    alive_->store(false);
    bindings_.reset();
    if (attached_) {
      framework_.DetachTool(identity_.runtime_id);
      attached_ = false;
    }
    if (napi_) {
      napi_->Detach();
      napi_.reset();
    }
    stringify_.reset();
    if (executor_) executor_->Destroy();
  }

  Result Initialize() {
    DCHECK(runner_->RunsTasksOnCurrentThread());
    if (lifetime_->load() != ProcessState::kRunning)
      return WithError(Identity(), kHostScriptErrRuntimeShutdown);
    if (!IsHostScriptRuntimeEnabled())
      return WithError(Identity(), kHostScriptErrHsrDebugDisabled);
    identity_.owner_thread = CurrentThread();
    executor_ = framework_.CreateToolRealm();
    if (!executor_)
      return WithError(Identity(), kHostScriptErrRuntimeAllocationFailed);
    auto* runtime = executor_->GetJSRuntime().Lock();
    if (!runtime)
      return WithError(Identity(), kHostScriptErrRuntimeAllocationFailed);
    Guard alive = [lifetime = lifetime_, realm = alive_] {
      return realm->load() && lifetime->load() == ProcessState::kRunning;
    };
    napi_ = HostScriptFramework::CreateNapiEnvironment(
        executor_->GetJSRuntime(), runner_);
    if (!napi_)
      return WithError(Identity(), kHostScriptErrRuntimeAllocationFailed);

    if (bindings_ && !bindings_->Attach(executor_->GetJSRuntime(), runner_,
                                        {alive, false, framework_.Bridge()})) {
      return WithError(Identity(), kHostScriptErrRuntimeBindingsAttachFailed);
    }
    if (!framework_.AttachTool(identity_.runtime_id, napi_->proxy()->Env())) {
      return WithError(Identity(), kHostScriptErrThreadBindingsAttachFailed);
    }
    attached_ = true;
    identity_.framework_context_id = framework_.ContextId();
    identity_.context_id =
        reinterpret_cast<uintptr_t>(runtime->getSharedContext().get());
    runtime::js::Scope scope(*runtime);
    runtime::js::JSINativeExceptionCollector::Scope exceptions;
    auto json_value = runtime->global().getProperty(*runtime, "JSON");
    if (!json_value || !json_value->isObject()) return FailedCall();
    auto json = json_value->getObject(*runtime);
    auto stringify = json.getPropertyAsFunction(*runtime, "stringify");
    if (!stringify) return FailedCall();
    stringify_.emplace(std::move(*stringify));
    auto result = Identity();
    result.success = true;
    return result;
  }

  uint64_t ToolId() const { return identity_.runtime_id; }
  bool Activate() { return !bindings_ || bindings_->Activate(); }
  void Deactivate() {
    if (bindings_) bindings_->Deactivate();
  }

  Result Identity() const {
    Result result = identity_;
    result.executing_thread = CurrentThread();
    return result;
  }

  Result Execute(
      const std::string& source, const std::string& url,
      CompletionValue completion_value = CompletionValue::kJSON,
      const Guard& continue_guard = {},
      const char* cancel_error = kHostScriptErrRuntimeLoadCancelled) {
    DCHECK(runner_->RunsTasksOnCurrentThread());
    if (lifetime_->load() != ProcessState::kRunning)
      return WithError(Identity(), kHostScriptErrRuntimeShutdown);
    // Recheck owner admission on platforms with a revocable lifecycle.
    if (!IsHostScriptRuntimeEnabled())
      return WithError(Identity(), kHostScriptErrHsrDebugDisabled);
    if (continue_guard && !continue_guard())
      return WithError(Identity(), cancel_error);
    if (executing_)
      return WithError(Identity(), kHostScriptErrReentrantEvaluation);
    executing_ = true;
    struct Reset {
      bool& flag;
      ~Reset() { flag = false; }
    } reset{executing_};
    auto& runtime = *executor_->GetJSRuntime().Lock();
    runtime::js::Scope scope(runtime);
    runtime::js::JSINativeExceptionCollector::Scope exceptions;
    base::expected<runtime::js::Value, runtime::js::JSINativeException> value;
    bool interrupted = false;
    {
      ScopedQuickJSInterrupt interrupt(runtime, continue_guard);
      value = runtime.evaluateJavaScript(
          std::make_shared<runtime::js::StringBuffer>(source), url);
      interrupted = interrupt.WasInterrupted();
    }
    if (interrupted) return WithError(Identity(), cancel_error);
    if (!value.has_value())
      return WithError(Identity(), value.error().message());
    Result result = Identity();
    if (completion_value != CompletionValue::kIgnored && value->isObject()) {
      auto then = value->getObject(runtime).getProperty(runtime, "then");
      if (!then) return FailedCall();
      if (then->isObject() && then->getObject(runtime).isFunction(runtime))
        return WithError(Identity(), kHostScriptErrAsyncResultUnsupported);
    }
    if (completion_value == CompletionValue::kJSON && !value->isUndefined()) {
      auto encoded = stringify_->call(
          runtime, static_cast<const runtime::js::Value*>(&*value), size_t{1});
      if (!encoded) return FailedCall();
      if (!encoded->isString())
        return WithError(Identity(), kHostScriptErrResultNotJsonSerializable);
      result.has_value = true;
      result.value_json = encoded->getString(runtime).utf8(runtime);
    }
    result.success = true;
    return result;
  }

 private:
  Result FailedCall() const {
    const auto& error =
        runtime::js::JSINativeExceptionCollector::Instance()->GetException();
    return WithError(Identity(), error ? error->message()
                                       : kHostScriptErrJavaScriptCallFailed);
  }

  Result identity_;
  const fml::RefPtr<fml::TaskRunner> runner_;
  HostScriptFramework::Executor executor_{nullptr, nullptr};
  std::unique_ptr<runtime::js::NapiEnvironment> napi_;
  std::shared_ptr<std::atomic<bool>> alive_ =
      std::make_shared<std::atomic<bool>>(true);
  bool attached_ = false;
  std::unique_ptr<ProcessRuntime::RuntimeBindings> bindings_;
  const std::shared_ptr<std::atomic<ProcessState>> lifetime_;
  HostScriptFramework& framework_;
  std::optional<runtime::js::Function> stringify_;
  bool executing_ = false;
};

// Only immutable identity and an atomic readiness snapshot cross runners.
struct DomainPublication {
  DomainPublication(Domain domain, uint64_t runtime_id,
                    const fml::RefPtr<fml::TaskRunner>& runner) {
    identity.domain = HostScriptDomainName(domain);
    identity.runtime_id = runtime_id;
    identity.owner_runner_id = static_cast<size_t>(runner->GetTaskQueueId());
  }
  Result Snapshot() const {
    auto initialized = std::atomic_load(&initialized_identity);
    return initialized ? *initialized : identity;
  }
  Result identity;
  std::shared_ptr<const Result> initialized_identity;
  std::atomic<bool> ready{false};
};

class DomainState final {
 public:
  using Actor = LynxActor<DomainState>;

  DomainState(fml::RefPtr<fml::TaskRunner> runner,
              std::shared_ptr<DomainPublication> publication,
              std::shared_ptr<std::atomic<ProcessState>> process_state,
              Completion ready, Domain domain, BindingFactory binding_factory,
              std::string bootstrap)
      : runner_(std::move(runner)),
        publication_(std::move(publication)),
        process_state_(std::move(process_state)),
        identity_(publication_->identity),
        ready_callback_(std::move(ready)),
        domain_(domain),
        binding_factory_(std::move(binding_factory)),
        bootstrap_(std::move(bootstrap)) {}

  Result Initialize() {
    AssertOwner();
    if (initialization_result_) return *initialization_result_;
    identity_.owner_thread = CurrentThread();
    Result result = WithError(Identity(), kHostScriptErrRuntimeShutdown);
    if (IsRunning() && IsHostScriptRuntimeEnabled()) {
      result = Replace(identity_.runtime_id, "", "");
      if (result.success) return result;
    } else if (IsRunning()) {
      result = WithError(Identity(), kHostScriptErrHsrDebugDisabled);
    }
    PublishInitialization(result);
    NotifyReady(result);
    return result;
  }

  Result Load(uint64_t id, const std::string& source, const std::string& url,
              const ProcessRuntime::LoadGuard& guard) {
    AssertOwner();
    identity_.owner_thread = CurrentThread();
    if (!IsRunning())
      return WithError(Identity(), kHostScriptErrRuntimeShutdown);
    if (!IsHostScriptRuntimeEnabled())
      return WithError(Identity(), kHostScriptErrHsrDebugDisabled);
    if (guard && !guard(ProcessRuntime::LoadStage::kStart))
      return WithError(Identity(), kHostScriptErrRuntimeLoadCancelled);
    return Replace(id, source, url, guard);
  }

 private:
  void PublishInitialization(const Result& result) {
    std::atomic_store(&publication_->initialized_identity,
                      std::make_shared<const Result>(identity_));
    publication_->ready.store(result.success, std::memory_order_release);
    initialization_result_ = result;
    LOGI("Host Script initialized: domain="
         << result.domain << " runtime=" << result.runtime_id << " owner="
         << result.owner_thread << " executing=" << result.executing_thread
         << " success=" << result.success);
  }

  void NotifyReady(const Result& result) {
    auto ready = std::move(ready_callback_);
    if (ready) ready(result);
  }

  Result Replace(uint64_t id, const std::string& source, const std::string& url,
                 const ProcessRuntime::LoadGuard& guard = {}) {
    AssertOwner();
    if (!IsRunning())
      return WithError(Identity(), kHostScriptErrRuntimeShutdown);
    if (!framework_) {
      auto framework = std::make_unique<HostScriptFramework>();
      auto thread_eval = [](Domain target, std::string source, std::string url,
                            HostScriptBridge::ThreadEvalCompletion completion,
                            Guard guard) {
        ProcessRuntime::GetInstance().RunOnThread(
            target, std::move(source), std::move(url),
            [completion = std::move(completion)](Result result) mutable {
              if (completion) {
                completion(result.success, result.has_value,
                           std::move(result.value_json),
                           std::move(result.error));
              }
            },
            std::move(guard));
      };
      if (framework->Initialize(
              runner_, binding_factory_ ? binding_factory_(domain_) : nullptr,
              [state = process_state_] {
                return state->load() == ProcessState::kRunning;
              },
              domain_, std::move(thread_eval), &IsHostScriptRuntimeEnabled)) {
        framework_ = std::move(framework);
      } else {
        return WithError(Identity(), kHostScriptErrFrameworkInitFailed);
      }
    }
    const uint64_t prev_tool_id = runtime_ ? runtime_->ToolId() : 0;
    auto identity = identity_;
    identity.runtime_id = id;
    auto candidate = std::make_unique<DomainRuntime>(
        std::move(identity), runner_,
        binding_factory_ ? binding_factory_(domain_) : nullptr, process_state_,
        *framework_);
    auto result = candidate->Initialize();
    bool script_open = false;
    auto abort_script = [&](const std::string& error) {
      candidate.reset();
      if (script_open && IsRunning()) {
        framework_->NotifyScriptEnd(id, false, false, error);
      }
    };
    if (result.success && !bootstrap_.empty()) {
      framework_->NotifyScriptBegin("bootstrap", id, prev_tool_id,
                                    "host-script-bootstrap.js", bootstrap_);
      script_open = true;
      result = candidate->Execute(bootstrap_, "host-script-bootstrap.js",
                                  CompletionValue::kSynchronous);
      if (!result.success) {
        abort_script(result.error);
        return result;
      }
      if (!url.empty()) {
        if (IsRunning()) framework_->NotifyScriptEnd(id, false, true, "");
        script_open = false;
      }
    }
    if (result.success && !url.empty()) {
      framework_->NotifyScriptBegin("loadScript", id, prev_tool_id, url,
                                    source);
      script_open = true;
      Guard continue_guard;
      if (guard) {
        continue_guard = [this, &guard] {
          return IsRunning() && guard(ProcessRuntime::LoadStage::kStart);
        };
      }
      result = candidate->Execute(source, url, CompletionValue::kIgnored,
                                  continue_guard,
                                  kHostScriptErrRuntimeLoadCancelled);
    }
    if (!IsRunning()) {
      candidate.reset();
      return WithError(result, kHostScriptErrRuntimeShutdown);
    }
    if (!IsHostScriptRuntimeEnabled()) {
      abort_script(kHostScriptErrHsrDebugDisabled);
      return WithError(result, kHostScriptErrHsrDebugDisabled);
    }
    if (!result.success) {
      abort_script(result.error);
      return result;
    }
    if (guard && !guard(ProcessRuntime::LoadStage::kCommit)) {
      abort_script(kHostScriptErrRuntimeLoadCancelled);
      return WithError(result, kHostScriptErrRuntimeLoadCancelled);
    }

    if (runtime_) runtime_->Deactivate();
    if (!candidate->Activate()) {
      if (runtime_) runtime_->Activate();
      abort_script(kHostScriptErrRuntimeBindingsActivationFailed);
      return WithError(result, kHostScriptErrRuntimeBindingsActivationFailed);
    }
    auto previous = std::move(runtime_);
    runtime_ = std::move(candidate);
    identity_ = runtime_->Identity();
    const bool first_ready =
        !initialization_result_ || !initialization_result_->success;
    if (first_ready) {
      // Publish readiness before flushing staged entry tasks so same-domain
      // runOn* calls from an eager first load do not see RUNTIME_NOT_READY,
      // while deferring ready_callback_ until CommitTool activates handlers.
      PublishInitialization(result);
    } else {
      std::atomic_store(&publication_->initialized_identity,
                        std::make_shared<const Result>(identity_));
    }
    if (IsRunning()) framework_->CommitTool(runtime_->ToolId());
    if (IsRunning() && script_open) {
      framework_->NotifyScriptEnd(runtime_->ToolId(), true, true, "");
    }
    previous.reset();
    if (first_ready) NotifyReady(result);
    return result;
  }

 public:
  void Evaluate(uint64_t expected_id, const std::string& source,
                const std::string& url, Completion completion,
                const Guard& guard,
                CompletionValue completion_value = CompletionValue::kJSON,
                bool from_binding = false, bool debug = false) {
    AssertOwner();
    const char* cancel_error = from_binding
                                   ? kHostScriptErrSourceRuntimeDetached
                                   : kHostScriptErrRuntimeLoadCancelled;
    Result result;
    if (!IsRunning()) {
      result = WithError(Identity(), kHostScriptErrRuntimeShutdown);
    } else if (guard && !guard()) {
      result = WithError(Identity(), cancel_error);
    } else if (!IsRunning()) {
      // A guard is allowed to request shutdown.
      result = WithError(Identity(), kHostScriptErrRuntimeShutdown);
    } else {
      result = Initialize();
      // Bootstrap or the readiness callback may have detached the source.
      if (result.success && guard && !guard()) {
        result = WithError(Identity(), cancel_error);
      }
      if (result.success && identity_.runtime_id != expected_id)
        result = WithError(Identity(), kHostScriptErrTargetRuntimeDetached);
      if (result.success && IsRunning()) {
        const uint64_t tool_id = runtime_->ToolId();
        if (framework_ && !debug) {
          framework_->NotifyScriptBegin(
              from_binding ? "runOnThread" : "evaluate", tool_id, tool_id, url,
              source);
        }
        Guard continue_guard;
        if (guard) {
          continue_guard = [this, &guard] { return IsRunning() && guard(); };
        }
        result = runtime_->Execute(source, url, completion_value,
                                   continue_guard, cancel_error);
        if (framework_ && !debug && IsRunning()) {
          framework_->NotifyScriptEnd(tool_id, true, result.success,
                                      result.error);
        }
      }
      if (!IsRunning())
        result = WithError(Identity(), kHostScriptErrRuntimeShutdown);
    }
    LOGI("Host Script execution: domain="
         << result.domain << " runtime=" << result.runtime_id << " owner="
         << result.owner_thread << " executing=" << result.executing_thread
         << " success=" << result.success);
    // A synchronous task owns its sole completion; no target request table.
    if (completion) completion(std::move(result));
  }

  void Stop() {
    AssertOwner();
    // Complete readiness for unused lazy domains without allocating a VM.
    Initialize();
    publication_->ready.store(false, std::memory_order_release);
    runtime_.reset();
    framework_.reset();
  }

 private:
  void AssertOwner() const { DCHECK(runner_->RunsTasksOnCurrentThread()); }
  bool IsRunning() const {
    return process_state_->load(std::memory_order_acquire) ==
           ProcessState::kRunning;
  }
  Result Identity() const {
    Result result = identity_;
    result.executing_thread = CurrentThread();
    return result;
  }

  const fml::RefPtr<fml::TaskRunner> runner_;
  const std::shared_ptr<DomainPublication> publication_;
  const std::shared_ptr<std::atomic<ProcessState>> process_state_;
  // Engine state and destruction remain on runner_. Queued tasks carry their
  // own completion, while Promise handles remain on the calling runtime.
  Result identity_;
  Completion ready_callback_;
  std::optional<Result> initialization_result_;
  const Domain domain_;
  BindingFactory binding_factory_;
  std::string bootstrap_;
  std::unique_ptr<HostScriptFramework> framework_;
  std::unique_ptr<DomainRuntime> runtime_;
};

Result ShutdownResult() {
  Result result;
  result.success = true;
  result.domain = "process";
  result.executing_thread = CurrentThread();
  return result;
}

// A domain generation owns one immutable endpoint. Independent admission and
// lifetime state keep its executor alive until owner-local cleanup.
class RuntimeGeneration final
    : public std::enable_shared_from_this<RuntimeGeneration> {
 public:
  RuntimeGeneration(Domain domain, fml::RefPtr<fml::TaskRunner> owner,
                    fml::RefPtr<fml::TaskRunner> control, uint64_t runtime_id,
                    const Completion& ready,
                    const BindingFactory& binding_factory,
                    const std::string& bootstrap, InitializationMode mode)
      : control_(std::move(control)),
        state_(std::make_shared<std::atomic<ProcessState>>(
            ProcessState::kRunning)),
        mode_(mode),
        publication_(
            std::make_shared<DomainPublication>(domain, runtime_id, owner)),
        actor_(std::make_shared<DomainState::Actor>(
            std::make_unique<DomainState>(owner, publication_, state_, ready,
                                          domain, binding_factory, bootstrap),
            owner)) {}

  ProcessState State() const { return state_->load(std::memory_order_acquire); }
  bool IsLazy() const { return mode_ == InitializationMode::kLazy; }
  bool IsReady() const {
    return publication_->ready.load(std::memory_order_acquire);
  }
  Result Snapshot() const { return publication_->Snapshot(); }

  // Count admission until work is queued. Closing never waits: the last
  // submission wakes the lifecycle runner.
  template <typename Factory>
  bool Post(Factory&& task, bool run_sync_if_owner = false) {
    auto postings = postings_.load(std::memory_order_acquire);
    do {
      if (postings & kClosed) return false;
    } while (!postings_.compare_exchange_weak(postings, postings + 1,
                                              std::memory_order_acq_rel));
    if (run_sync_if_owner) {
      actor_->Act(task());
    } else {
      actor_->ActAsync(task());
    }
    if (postings_.fetch_sub(1, std::memory_order_acq_rel) == kClosed + 1) {
      control_->PostTask(
          [self = shared_from_this()] { self->StopOnControl(); });
    }
    return true;
  }

  void Start() {
    control_->PostTask([self = shared_from_this()] { self->StartOnControl(); });
  }

  void InitializeBindings() {
    if (State() != ProcessState::kRunning ||
        initialization_posted_.exchange(true))
      return;
    Post([] { return [](auto& owner) { owner->Initialize(); }; }, true);
  }

  // This also invalidates guards originating in this domain before owner-local
  // destruction can run. It is safe while another domain is executing.
  void Close() {
    auto expected = ProcessState::kRunning;
    state_->compare_exchange_strong(expected, ProcessState::kStopping,
                                    std::memory_order_acq_rel);
    postings_.fetch_or(kClosed, std::memory_order_acq_rel);
  }

  void Shutdown(Completion completion) {
    Close();
    control_->PostTask([self = shared_from_this(),
                        completion = std::move(completion)]() mutable {
      self->ShutdownOnControl(std::move(completion));
    });
  }

 private:
  void StartOnControl() {
    DCHECK(control_->RunsTasksOnCurrentThread());
    if (started_) return;
    started_ = true;
    if (!IsLazy()) InitializeBindings();
  }

  void ShutdownOnControl(Completion completion) {
    DCHECK(control_->RunsTasksOnCurrentThread());
    if (State() == ProcessState::kStopped) {
      if (completion) completion(ShutdownResult());
      return;
    }
    if (completion) shutdown_waiters_.push_back(std::move(completion));
    if (shutdown_started_) return;
    shutdown_started_ = true;
    // Even an unused lazy domain produces its readiness receipt before cleanup.
    StartOnControl();
    StopOnControl();
  }

  void StopOnControl() {
    DCHECK(control_->RunsTasksOnCurrentThread());
    if (!shutdown_started_ || stop_posted_ ||
        postings_.load(std::memory_order_acquire) != kClosed)
      return;
    stop_posted_ = true;
    // Every admitted submission is now enqueued ahead of its owner's Stop.
    actor_->ActAsync([self = shared_from_this()](auto& owner) {
      owner->Stop();
      self->control_->PostTask([self] { self->DomainStopped(); });
    });
  }

  void DomainStopped() {
    DCHECK(control_->RunsTasksOnCurrentThread());
    state_->store(ProcessState::kStopped, std::memory_order_release);
    auto waiters = std::move(shutdown_waiters_);
    shutdown_waiters_.clear();
    for (auto& waiter : waiters) waiter(ShutdownResult());
  }

  static constexpr uint64_t kClosed = uint64_t{1} << 63;
  std::atomic<uint64_t> postings_{0};
  std::atomic<bool> initialization_posted_{false};
  const fml::RefPtr<fml::TaskRunner> control_;
  const std::shared_ptr<std::atomic<ProcessState>> state_;
  const InitializationMode mode_;
  std::shared_ptr<DomainPublication> publication_;
  std::shared_ptr<DomainState::Actor> actor_;
  // Only control_ accesses these fields. No per-request process registry.
  std::vector<Completion> shutdown_waiters_;
  bool started_ = false;
  bool shutdown_started_ = false;
  bool stop_posted_ = false;
};

}  // namespace

class ProcessRuntime::Impl {
 public:
  bool Initialize(Runners runners, Completion ready,
                  BindingFactory binding_factory, std::string bootstrap,
                  InitializationMode mode) {
    if (!IsHostScriptRuntimeEnabled()) return false;
    if (!bootstrap.empty() && !NormalizeScriptSource(bootstrap)) return false;
    if (!runners.bts || !runners.mts || !runners.ui) return false;
    std::array<std::shared_ptr<RuntimeGeneration>, kHostScriptDomainCount>
        domains;
    {
      std::lock_guard<std::mutex> lock(lifecycle_mutex_);
      if (load_ || state_ != ProcessState::kStopped) return false;
      runners_ = runners;
      binding_factory_ = std::move(binding_factory);
      bootstrap_ = std::move(bootstrap);
      ++process_id_;
      state_ = ProcessState::kRunning;
      for (size_t i = 0; i < domains.size(); ++i) {
        auto domain = static_cast<Domain>(i);
        domains[i] = MakeDomain(domain, ready, mode);
        std::atomic_store(&current_[i], domains[i]);
      }
    }
    for (const auto& domain : domains) domain->Start();
    return true;
  }

  void InitializeBindings() {
    if (!IsHostScriptRuntimeEnabled()) return;
    for (size_t i = 0; i < current_.size(); ++i) {
      if (auto domain = Current(static_cast<Domain>(i)))
        domain->InitializeBindings();
    }
  }

  bool IsReady(Domain domain) const {
    auto generation = Current(domain);
    return IsHostScriptRuntimeEnabled() && !IsLoading(domain) && generation &&
           generation->State() == ProcessState::kRunning &&
           generation->IsReady();
  }

  void Evaluate(Domain domain, std::string source, std::string url,
                Completion completion, Guard guard, bool from_binding = false,
                bool debug = false) {
    auto generation = Current(domain);
    const char* error =
        !IsHostScriptRuntimeEnabled()        ? kHostScriptErrHsrDebugDisabled
        : IsLoading(domain) && !from_binding ? kHostScriptErrRuntimeLoading
        : !IsValidDomain(domain)             ? kHostScriptErrInvalidDomain
        : !generation || generation->State() != ProcessState::kRunning
            ? kHostScriptErrRuntimeNotRunning
        : !generation->IsLazy() && !generation->IsReady()
            ? kHostScriptErrRuntimeNotReady
            : nullptr;
    auto identity = generation ? generation->Snapshot() : Result{};
    identity.domain = HostScriptDomainName(domain);
    if (error) {
      if (completion) completion(WithError(std::move(identity), error));
      return;
    }
    if (!NormalizeScriptSource(source) || url.empty()) {
      if (completion)
        completion(
            WithError(std::move(identity), kHostScriptErrInvalidScriptSource));
      return;
    }
    if (!generation->Post([&] {
          return [expected_id = identity.runtime_id, source = std::move(source),
                  url = std::move(url), completion = std::move(completion),
                  guard = std::move(guard), from_binding,
                  debug](auto& owner) mutable {
            owner->Evaluate(expected_id, source, url, std::move(completion),
                            guard, CompletionValue::kJSON, from_binding, debug);
          };
        }) &&
        completion) {
      completion(
          WithError(std::move(identity), kHostScriptErrRuntimeNotRunning));
    }
  }

  void Shutdown(Completion completion) {
    std::array<std::shared_ptr<RuntimeGeneration>, kHostScriptDomainCount>
        domains;
    std::shared_ptr<Load> load;
    uint64_t process_id;
    {
      std::lock_guard<std::mutex> lock(lifecycle_mutex_);
      load = load_;
      if (load) load->cancelled = true;
      runners_ = {};
      binding_factory_ = {};
      bootstrap_.clear();
      process_id = process_id_;
      for (size_t i = 0; i < domains.size(); ++i) {
        domains[i] = Current(static_cast<Domain>(i));
        if (domains[i]) domains[i]->Close();
      }
      if (domains[0]) state_ = ProcessState::kStopping;
    }
    if (!domains[0]) {
      if (completion) completion(ShutdownResult());
      return;
    }
    // Every domain acknowledges on the same lifecycle runner.
    auto remaining = std::make_shared<size_t>(domains.size());
    auto done = std::make_shared<Completion>(std::move(completion));
    for (const auto& domain : domains) {
      domain->Shutdown([this, load, remaining, done, process_id](Result) {
        if (--*remaining != 0) return;
        {
          std::lock_guard<std::mutex> lock(lifecycle_mutex_);
          if (process_id_ == process_id) {
            state_ = ProcessState::kStopped;
            for (auto& domain : current_)
              std::atomic_store(&domain, std::shared_ptr<RuntimeGeneration>{});
          }
        }
        if (load)
          FinishLoad(load, WithError({}, kHostScriptErrRuntimeShutdown));
        if (*done) {
          auto completion = std::move(*done);
          completion(ShutdownResult());
        }
      });
    }
  }

  void LoadScript(Domain domain, std::string source, std::string url,
                  Completion completion, LoadGuard guard) {
    if (!IsValidDomain(domain)) {
      if (completion) completion(WithError({}, kHostScriptErrInvalidDomain));
      return;
    }
    if (!NormalizeScriptSource(source, true) || url.empty()) {
      if (completion)
        completion(WithError({}, kHostScriptErrInvalidScriptSource));
      return;
    }
    auto load = std::make_shared<Load>();
    load->domain = domain;
    load->source = std::move(source);
    load->url = std::move(url);
    load->completion = std::move(completion);
    load->guard = std::move(guard);
    std::shared_ptr<RuntimeGeneration> generation;
    const char* error = nullptr;
    {
      std::lock_guard<std::mutex> lock(lifecycle_mutex_);
      generation = Current(domain);
      error = !IsHostScriptRuntimeEnabled() ? kHostScriptErrHsrDebugDisabled
              : load_                       ? kHostScriptErrRuntimeLoading
              : state_ != ProcessState::kRunning || !generation
                  ? kHostScriptErrRuntimeNotRunning
                  : nullptr;
      if (!error) {
        load_ = load;
        loading_domain_.store(static_cast<int>(domain),
                              std::memory_order_release);
      }
    }
    if (error) {
      if (load->completion) load->completion(WithError({}, error));
      return;
    }
    const auto id = next_runtime_id_.fetch_add(1) + 1;
    if (!generation->Post([this, load, id] {
          return [this, load, id](auto& owner) {
            auto result = owner->Load(id, load->source, load->url, load->guard);
            FinishLoad(load, std::move(result));
          };
        }))
      FinishLoad(load, WithError({}, kHostScriptErrRuntimeShutdown));
  }

 private:
  struct Load {
    Domain domain = Domain::kBTS;
    std::string source;
    std::string url;
    Completion completion;
    LoadGuard guard;
    bool cancelled = false;
  };

  std::shared_ptr<RuntimeGeneration> MakeDomain(Domain domain,
                                                const Completion& ready,
                                                InitializationMode mode) {
    const Owners owners{runners_.bts, runners_.mts, runners_.ui};
    return std::make_shared<RuntimeGeneration>(
        domain, owners[HostScriptDomainIndex(domain)], runners_.ui,
        next_runtime_id_.fetch_add(1) + 1, ready, binding_factory_, bootstrap_,
        mode);
  }

  void FinishLoad(const std::shared_ptr<Load>& load, Result result) {
    Completion completion;
    {
      std::lock_guard<std::mutex> lock(lifecycle_mutex_);
      if (load_ != load) return;
      if (load->cancelled)
        result = WithError(std::move(result), kHostScriptErrRuntimeShutdown);
      completion = std::move(load->completion);
      load_.reset();
      loading_domain_.store(-1, std::memory_order_release);
    }
    if (completion) completion(std::move(result));
  }

  bool IsLoading(Domain domain) const {
    return IsValidDomain(domain) &&
           loading_domain_.load(std::memory_order_acquire) ==
               static_cast<int>(domain);
  }

  std::shared_ptr<RuntimeGeneration> Current(Domain domain) const {
    return IsValidDomain(domain)
               ? std::atomic_load(&current_[HostScriptDomainIndex(domain)])
               : nullptr;
  }

  std::array<std::shared_ptr<RuntimeGeneration>, kHostScriptDomainCount>
      current_;
  std::atomic<uint64_t> next_runtime_id_{0};
  // Serializes replacement with explicit initialization/shutdown, never JS.
  std::mutex lifecycle_mutex_;
  ProcessState state_ = ProcessState::kStopped;
  uint64_t process_id_ = 0;
  std::atomic<int> loading_domain_{-1};
  std::shared_ptr<Load> load_;
  Runners runners_;
  BindingFactory binding_factory_;
  std::string bootstrap_;
};

ProcessRuntime& ProcessRuntime::GetInstance() {
  // Process lifetime avoids destroying VM state from a static destructor.
  static auto* runtime = new ProcessRuntime();
  return *runtime;
}

ProcessRuntime::ProcessRuntime() : impl_(std::make_unique<Impl>()) {}
ProcessRuntime::~ProcessRuntime() = default;

bool ProcessRuntime::Initialize(Runners runners, Completion per_domain_ready,
                                BindingFactory binding_factory,
                                std::string bootstrap,
                                InitializationMode mode) {
  return impl_->Initialize(std::move(runners), std::move(per_domain_ready),
                           std::move(binding_factory), std::move(bootstrap),
                           mode);
}

void ProcessRuntime::InitializeBindings() { impl_->InitializeBindings(); }

bool ProcessRuntime::IsReady(Domain domain) const {
  return impl_->IsReady(domain);
}

void ProcessRuntime::Evaluate(Domain domain, std::string source,
                              std::string url, Completion completion,
                              bool debug, Guard guard) {
  impl_->Evaluate(domain, std::move(source), std::move(url),
                  std::move(completion), std::move(guard), false, debug);
}

void ProcessRuntime::RunOnThread(Domain domain, std::string source,
                                 std::string url, Completion completion,
                                 Guard guard) {
  impl_->Evaluate(domain, std::move(source), std::move(url),
                  std::move(completion), std::move(guard), true);
}

void ProcessRuntime::LoadScript(std::string source, std::string url,
                                Completion completion, Domain domain) {
  LoadScript(std::move(source), std::move(url), std::move(completion), domain,
             {});
}

void ProcessRuntime::LoadScript(std::string source, std::string url,
                                Completion completion, Domain domain,
                                LoadGuard guard) {
  impl_->LoadScript(domain, std::move(source), std::move(url),
                    std::move(completion), std::move(guard));
}

void ProcessRuntime::Shutdown(Completion completion) {
  impl_->Shutdown(std::move(completion));
}

}  // namespace shell
}  // namespace lynx

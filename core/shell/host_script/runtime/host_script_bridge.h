// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_BRIDGE_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_BRIDGE_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "base/include/fml/task_runner.h"
#include "base/include/thread/timed_task.h"
#include "base/include/value/base_value.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_domain.h"
#include "core/shell/host_script/runtime/host_script_napi_value.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "third_party/binding/napi/shim/shim_napi.h"

namespace lynx::shell {

// Single native bridge for one Host Script domain. Owns the domain's native
// Interceptor registration, LynxViewRegistry observation, timers, resources,
// cross-thread eval, and cross-realm dispatch to sibling Tool Realms.
class HostScriptBridge final
    : public Interceptor,
      public LynxViewRegistry::Observer,
      public HostScriptPlatformRegistry::Observer,
      public std::enable_shared_from_this<HostScriptBridge> {
 public:
  using Domain = HostScriptDomain;
  using Guard = std::function<bool()>;
  using ThreadEvalCompletion = std::function<void(
      bool success, bool has_value, std::string value_json, std::string error)>;
  using ThreadEvalHandler =
      std::function<void(Domain target, std::string source, std::string url,
                         ThreadEvalCompletion completion, Guard guard)>;
  using ResourceReadCompletion =
      std::function<void(std::string error, std::string bytes)>;
  using ResourceReader = std::function<void(std::string path, bool as_text,
                                            ResourceReadCompletion completion)>;

  struct Config {
    Domain domain = Domain::kBTS;
    bool enable_interceptor = false;
    bool enable_views = false;
    bool enable_threads = false;
    bool enable_resources = false;
    fml::RefPtr<fml::TaskRunner> runner;
    Guard alive;
    Guard runtime_enabled;
    ThreadEvalHandler thread_eval;
    ResourceReader resource_reader;
  };

  static std::shared_ptr<HostScriptBridge> Create(Napi::Env env, Config config);
  ~HostScriptBridge() override;

  void EnableInterceptor(std::string resource_root = {});
  void EnableInterceptor(std::string resource_root, Guard resource_access);
  bool InterceptorEnabled() const { return config_.enable_interceptor; }
  bool Activate();
  void Deactivate();
  bool Bootstrap();
  void Detach();

  // Attaches, commits, or detaches a replaceable Tool Realm for this domain.
  bool AttachTool(uint64_t tool_id, Napi::Env tool_env);
  void CommitTool(uint64_t tool_id);
  void DetachTool(uint64_t tool_id);

  // Thin lifecycle notifications into the Framework Realm debug ledger.
  void NotifyScriptBegin(const std::string& op, uint64_t tool_id,
                         uint64_t prev_tool_id, const std::string& url,
                         const std::string& source);
  void NotifyScriptEnd(uint64_t tool_id, bool committed, bool success,
                       const std::string& error);

  // Interceptor overrides.
  void Uninstall() override { Detach(); }
  bool HasHandlers(InterceptKind kind) const override;
  bool IsTraceEnabled(InterceptKind kind) const override;
  InterceptResult Dispatch(InterceptKind kind,
                           const lepus::Value& event) override;
  void RecordPassiveTrace(InterceptKind kind,
                          const lepus::Value& event) override;
  void ReportError(const std::string& message) override;
  uint64_t Generation() const override { return active_tool_id_; }
  void OnViewDestroyed(base::LynxEntityId view) override;

  // LynxViewRegistry::Observer override.
  void OnViewEvent(const LynxViewEvent& event) override;

  // HostScriptPlatformRegistry::Observer override.
  void OnPlatformEvent(const HostScriptPlatformEvent& event) override;

  Napi::Env Env() const { return env_; }
  Napi::Object CreateObject();
  bool IsActive() const;

 private:
  struct CallbackData;
  struct ToolCallbackData;
  struct TimerEntry {
    Napi::FunctionReference callback;
    uint32_t native_id = 0;
  };
  struct Pending {
    InterceptCompletion complete;
    InterceptKind kind = InterceptKind::kCallback;
    uint64_t handler_id = 0;
    std::string view_id;
    uint64_t tool_id = 0;
  };
  struct Token {};
  struct ToolSlot {
    Napi::Env env{nullptr};
    std::shared_ptr<std::atomic<bool>> alive;
    NapiValueIntrinsics intrinsics;
    Napi::FunctionReference on_framework_call;
    Napi::FunctionReference teardown;
  };

  HostScriptBridge(Napi::Env env, Config config);
  bool RunCore(Napi::Env target_env, Napi::Object port, const char* mode,
               Napi::FunctionReference* teardown_out);
  static Napi::Value QueryEntry(const Napi::CallbackInfo& info);
  static Napi::Value DispatchEntry(const Napi::CallbackInfo& info);
  static Napi::Value SetCallbacksEntry(const Napi::CallbackInfo& info);
  static Napi::Value ToolCallEntry(const Napi::CallbackInfo& info);
  static Napi::Value ToolSetHandlerEntry(const Napi::CallbackInfo& info);

  Napi::Value HandleQuery(const Napi::CallbackInfo& info);
  Napi::Value HandleDispatch(const Napi::CallbackInfo& info);
  Napi::Value HandleSetCallbacks(const Napi::CallbackInfo& info);
  Napi::Value HandleToolCall(uint64_t tool_id, const Napi::CallbackInfo& info);
  Napi::Value InvokeTool(Napi::Object payload);

  Napi::Value DispatchViewCommand(const std::string& op, Napi::Object payload,
                                  Napi::Value callback_val);
  Napi::Value DispatchPlatformCommand(const std::string& op,
                                      Napi::Object payload,
                                      Napi::Value callback_val);
  Napi::Value DispatchThreadEval(Napi::Object payload, Napi::Function callback);
  Napi::Value DispatchTimerSet(Napi::Object payload, Napi::Function callback);
  Napi::Value DispatchResourceRead(Napi::Object payload,
                                   Napi::Function callback);

  bool IsRuntimeEnabled() const;
  Guard MakeToolGuard(uint64_t tool_id) const;
  void Post(std::function<void()> task);
  void PostAsync(uint64_t cb_id, std::optional<std::string> err,
                 std::function<Napi::Value(Napi::Env)> make_result);
  void CompleteAsyncCallback(uint64_t id, const std::optional<std::string>& err,
                             std::function<Napi::Value(Napi::Env)> make_result);
  void EmitEvent(const std::string& type,
                 std::function<void(Napi::Env, Napi::Object&)> populate);

  void SetKindActive(InterceptKind kind, bool active);
  std::function<void(InterceptCompletion)> MakePendingBinder(
      InterceptKind kind, uint64_t async_id, uint64_t handler_id,
      std::string view_id, uint64_t tool_id);
  void DropUnarmed(uint64_t async_id);
  void CompletePending(uint64_t pending_id, bool is_final,
                       Napi::Value outcome_val);
  void CancelPendingById(uint64_t pending_id);
  void CancelPending(uint64_t handler_id = 0, const std::string& view_id = {},
                     uint64_t tool_id = 0);

  Napi::Env env_;
  Config config_;
  std::thread::id owner_thread_id_;
  std::shared_ptr<std::atomic<bool>> alive_;
  std::atomic<bool> trace_enabled_{false};
  bool bootstrapped_ = false;
  bool observing_views_ = false;
  bool observing_platform_ = false;
  bool dispatching_ = false;
  uint64_t next_async_id_ = 1;
  uint32_t next_timer_id_ = 1;
  uint64_t next_token_ = 1;
  uint64_t next_pending_ = 1;
  uint64_t active_tool_id_ = 0;

  std::array<bool, static_cast<size_t>(InterceptKind::kCount)> active_kinds_{};
  std::unordered_map<uint64_t, std::shared_ptr<Token>> tokens_;
  std::unordered_map<uint64_t, Pending> pending_;
  std::unordered_map<uint64_t, ToolSlot> tools_;
  std::unique_ptr<base::TimedTaskManager> timers_;
  std::unordered_map<uint32_t, TimerEntry> timer_callbacks_;
  std::unordered_map<uint64_t, Napi::FunctionReference> posted_callbacks_;
  std::unordered_map<uint64_t, Napi::FunctionReference> async_callbacks_;

  NapiValueIntrinsics framework_intrinsics_;
  Napi::FunctionReference on_intercept_;
  Napi::FunctionReference on_event_;
  Napi::FunctionReference on_tool_call_;
  Napi::FunctionReference teardown_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_BRIDGE_H_

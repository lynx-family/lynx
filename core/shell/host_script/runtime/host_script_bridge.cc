// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_bridge.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include "base/include/fml/memory/js_memory_track_scope.h"
#include "base/include/log/logging.h"
#include "base/include/value/base_string.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_napi_value.h"
#include "core/shell/host_script/runtime/host_script_resources.h"
#include "core/shell/host_script/runtime/hsr_core_js_embedded.h"
#include "third_party/binding/napi/callback_helper.h"

namespace lynx::shell {
namespace {
using Kind = InterceptKind;

const auto kRequest = BASE_STATIC_STRING(kHostScriptKeyRequest);
const auto kViewId = BASE_STATIC_STRING(kHostScriptKeyViewId);
const auto kUrl = BASE_STATIC_STRING(kHostScriptKeyUrl);

constexpr int kStatusProceed = 0;
constexpr int kStatusMock = 1;
constexpr int kStatusPending = 2;

uint64_t ReadUInt64(Napi::Value v) {
  if (!v.IsNumber()) return 0;
  double n = v.As<Napi::Number>().DoubleValue();
  return n > 0 ? static_cast<uint64_t>(n) : 0;
}

bool ReadOptionalGeneration(Napi::Object o, uint64_t* out) {
  auto v = o.Get("generation");
  if (v.IsEmpty() || v.IsUndefined() || v.IsNull()) {
    *out = 0;
    return true;
  }
  if (!v.IsNumber()) return false;
  double n = v.As<Napi::Number>().DoubleValue();
  if (!std::isfinite(n) || std::floor(n) != n || n < 1.0 ||
      n > 9007199254740991.0) {
    return false;
  }
  *out = static_cast<uint64_t>(n);
  return true;
}

int32_t ReadInt(Napi::Object o, const char* k, int32_t def = 0) {
  auto v = o.Get(k);
  return v.IsNumber() ? v.As<Napi::Number>().Int32Value() : def;
}

bool ReadBool(Napi::Object o, const char* k) {
  auto v = o.Get(k);
  return v.IsBoolean() && v.As<Napi::Boolean>().Value();
}

std::string ReadStr(Napi::Object o, const char* k, std::string def = {}) {
  auto v = o.Get(k);
  return v.IsString() ? v.As<Napi::String>().Utf8Value() : std::move(def);
}

void ClearPending(Napi::Env env) {
  if (env.IsExceptionPending()) env.GetAndClearPendingException();
}

void ReportPending(Napi::Env env) {
  if (env.IsExceptionPending()) {
    binding::CallbackHelper::ReportException(
        env.GetAndClearPendingException().As<Napi::Object>());
  }
}

bool ParseViewId(const std::string& text, base::LynxEntityId* out) {
  if (text.empty()) return false;
  char* end = nullptr;
  long long parsed = std::strtoll(text.c_str(), &end, 10);
  if (!end || *end != '\0' || parsed < 0 ||
      parsed > std::numeric_limits<base::LynxEntityId>::max()) {
    return false;
  }
  *out = static_cast<base::LynxEntityId>(parsed);
  return true;
}

bool ParseDomain(const std::string& text, HostScriptDomain* out) {
  if (text == "bts") {
    *out = HostScriptDomain::kBTS;
  } else if (text == "mts") {
    *out = HostScriptDomain::kMTS;
  } else if (text == "ui") {
    *out = HostScriptDomain::kUI;
  } else {
    return false;
  }
  return true;
}

std::string ReadExceptionMessage(Napi::Env env, Napi::Value ex) {
  if (ex.IsObject()) {
    auto msg = ex.As<Napi::Object>().Get("message");
    if (env.IsExceptionPending()) {
      env.GetAndClearPendingException();
    } else if (msg.IsString()) {
      return msg.As<Napi::String>().Utf8Value();
    }
  }
  auto text = ex.ToString();
  if (env.IsExceptionPending()) {
    env.GetAndClearPendingException();
    return "Host Script error";
  }
  return text.Utf8Value();
}

template <typename Data>
Napi::Function MakeCb(Napi::Env env, const char* name,
                      Napi::Value (*cb)(const Napi::CallbackInfo&),
                      Data* data) {
  auto fn = Napi::Function::New(env, cb, name, data);
  fn.AddFinalizer(
      data, [](auto, void* ptr, void*) { delete static_cast<Data*>(ptr); });
  return fn;
}

struct ParsedOutcome {
  InterceptResult result;
  uint64_t async_id = 0;
  uint64_t handler_id = 0;
  uint64_t tool_id = 0;
  uint64_t token_id = 0;
  std::string error;
};

ParsedOutcome ParseOutcome(Napi::Env env, Napi::Value val, bool allow_pending,
                           const NapiValueIntrinsics* intrinsics) {
  ParsedOutcome out;
  if (val.IsEmpty() || val.IsUndefined() || val.IsNull()) return out;
  if (!val.IsObject()) {
    out.result.failed = true;
    out.error = "Invalid synchronous interceptor decision";
    return out;
  }
  auto obj = val.As<Napi::Object>();
  const int status = ReadInt(obj, "status", 3);
  auto payload = obj.Get("payload");
  if (status == kStatusProceed) {
    if (!payload.IsEmpty() && !payload.IsUndefined() && !payload.IsNull()) {
      auto snap = SnapshotNapiValue(payload, intrinsics);
      if (!snap || !snap->IsTable()) {
        ClearPending(env);
        out.result.failed = true;
        out.error = "Invalid interceptor patch";
      } else {
        out.result.patch = std::move(*snap);
      }
    }
  } else if (status == kStatusMock) {
    auto snap = SnapshotNapiValue(payload, intrinsics);
    if (!snap || !snap->IsTable()) {
      ClearPending(env);
      out.result.failed = true;
      out.error = "Invalid interceptor mock";
    } else {
      out.result.mock = std::move(*snap);
      auto patch = obj.Get("patch");
      if (!patch.IsEmpty() && !patch.IsUndefined() && !patch.IsNull()) {
        auto patch_snap = SnapshotNapiValue(patch, intrinsics);
        if (!patch_snap || !patch_snap->IsTable()) {
          ClearPending(env);
          out.result.mock = lepus::Value();
          out.result.failed = true;
          out.error = "Invalid interceptor patch";
        } else {
          out.result.patch = std::move(*patch_snap);
        }
      }
      if (!out.result.failed) {
        out.token_id = ReadUInt64(obj.Get("tokenId"));
        if (allow_pending) {
          out.async_id = ReadUInt64(obj.Get("asyncId"));
          out.handler_id = ReadUInt64(obj.Get("handlerId"));
        }
      }
    }
  } else if (allow_pending && status == kStatusPending) {
    out.async_id = ReadUInt64(obj.Get("asyncId"));
    out.handler_id = ReadUInt64(obj.Get("handlerId"));
    if (out.async_id == 0) {
      out.result.failed = true;
      out.error = "Invalid async interceptor state";
    }
  } else {
    out.result.failed = true;
    out.error =
        ReadStr(obj, "message", "Invalid synchronous interceptor decision");
  }
  if (out.async_id != 0) out.tool_id = ReadUInt64(obj.Get("toolId"));
  if (env.IsExceptionPending()) {
    env.GetAndClearPendingException();
    out.result.failed = true;
  }
  return out;
}

struct CrossRealmReply {
  bool ok = false;
  bool threw = false;
  std::string error;
  std::optional<lepus::Value> value;
};

template <typename Arg, typename Rest>
Arg DeduceRawNapiValue(Napi::Value (binding::CallbackHelper::*)(Arg, Rest));
using RawNapiValue =
    decltype(DeduceRawNapiValue(&binding::CallbackHelper::CallWithThis));

CrossRealmReply CallAcrossRealm(Napi::Env dst_env, Napi::Function fn,
                                const std::vector<lepus::Value>& args,
                                const NapiValueIntrinsics* dst_intrinsics) {
  CrossRealmReply out;
  Napi::ContextScope ctx(dst_env);
  Napi::HandleScope scope(dst_env);
  std::vector<RawNapiValue> napi_args;
  napi_args.reserve(args.size());
  for (const auto& arg : args) {
    auto restored = RestoreNapiValue(dst_env, arg);
    if (dst_env.IsExceptionPending() || restored.IsEmpty()) {
      ClearPending(dst_env);
      out.error = "Unsupported cross-realm value";
      return out;
    }
    napi_args.push_back(restored);
  }
  auto raw = fn.Call(napi_args);
  if (dst_env.IsExceptionPending()) {
    out.threw = true;
    out.error =
        ReadExceptionMessage(dst_env, dst_env.GetAndClearPendingException());
    return out;
  }
  out.value = SnapshotNapiValue(raw, dst_intrinsics);
  if (!out.value) {
    ClearPending(dst_env);
    out.error = "Unsupported cross-realm value";
    return out;
  }
  out.ok = true;
  return out;
}

}  // namespace

struct HostScriptBridge::CallbackData {
  std::weak_ptr<HostScriptBridge> bridge;
};

struct HostScriptBridge::ToolCallbackData {
  std::weak_ptr<HostScriptBridge> bridge;
  uint64_t tool_id = 0;
};

std::shared_ptr<HostScriptBridge> HostScriptBridge::Create(Napi::Env env,
                                                           Config config) {
  return std::shared_ptr<HostScriptBridge>(
      new HostScriptBridge(env, std::move(config)));
}

HostScriptBridge::HostScriptBridge(Napi::Env env, Config config)
    : env_(env),
      config_(std::move(config)),
      owner_thread_id_(std::this_thread::get_id()),
      alive_(std::make_shared<std::atomic<bool>>(true)) {
  if (config_.runner) {
    timers_ = std::make_unique<base::TimedTaskManager>(true, config_.runner);
  }
}

HostScriptBridge::~HostScriptBridge() { Detach(); }

void HostScriptBridge::EnableInterceptor(std::string resource_root) {
  EnableInterceptor(std::move(resource_root), {});
}

void HostScriptBridge::EnableInterceptor(std::string resource_root,
                                         Guard resource_access) {
  config_.enable_interceptor = true;
  config_.enable_views = true;
  config_.enable_resources = true;
  config_.resource_reader = CreateHostScriptResourceReader(
      std::move(resource_root), std::move(resource_access));
}

bool HostScriptBridge::Activate() {
  if (Interceptor::IsAttached()) return true;
  if (!Interceptor::Attach(shared_from_this(), config_.domain)) return false;
  for (size_t i = 0; i < active_kinds_.size(); ++i) {
    if (active_kinds_[i]) HandlerAdded(static_cast<Kind>(i), config_.domain);
  }
  return true;
}

void HostScriptBridge::Deactivate() {
  if (!Interceptor::IsAttached()) return;
  Interceptor::Detach(this);
  for (size_t i = 0; i < active_kinds_.size(); ++i) {
    if (active_kinds_[i]) HandlerRemoved(static_cast<Kind>(i), config_.domain);
  }
}

bool HostScriptBridge::IsActive() const {
  return alive_->load() && (!config_.alive || config_.alive());
}

bool HostScriptBridge::IsRuntimeEnabled() const {
  return !config_.runtime_enabled || config_.runtime_enabled();
}

Napi::Object HostScriptBridge::CreateObject() {
  auto obj = Napi::Object::New(env_);
  obj.Set("query", MakeCb(env_, "query", QueryEntry,
                          new CallbackData{weak_from_this()}));
  obj.Set("dispatch", MakeCb(env_, "dispatch", DispatchEntry,
                             new CallbackData{weak_from_this()}));
  obj.Set("setCallbacks", MakeCb(env_, "setCallbacks", SetCallbacksEntry,
                                 new CallbackData{weak_from_this()}));
  return obj;
}

bool HostScriptBridge::RunCore(Napi::Env target_env, Napi::Object port,
                               const char* mode,
                               Napi::FunctionReference* teardown_out) {
  auto cfg = Napi::Object::New(target_env);
  cfg.Set("mode", Napi::String::New(target_env, mode));
  cfg.Set("domain",
          Napi::String::New(target_env, HostScriptDomainName(config_.domain)));
  cfg.Set("enableInterceptor",
          Napi::Boolean::New(target_env, config_.enable_interceptor));
  cfg.Set("enableViews", Napi::Boolean::New(target_env, config_.enable_views));
  cfg.Set("enableThreads",
          Napi::Boolean::New(target_env, config_.enable_threads));
  cfg.Set("enableResources",
          Napi::Boolean::New(target_env, config_.enable_resources));

  auto core_js = GetHsrCoreJs();
  auto factory =
      target_env.RunScript(core_js.data(), core_js.size(), "hsr_core.js");
  if (target_env.IsExceptionPending() || !factory.IsFunction()) {
    ClearPending(target_env);
    return false;
  }
  auto exported = factory.As<Napi::Function>().Call({port, cfg});
  if (target_env.IsExceptionPending() || !exported.IsObject()) {
    ClearPending(target_env);
    return false;
  }
  auto teardown = exported.As<Napi::Object>().Get("teardown");
  if (teardown_out && teardown.IsFunction()) {
    *teardown_out = Napi::Persistent(teardown.As<Napi::Function>());
  }
  return true;
}

bool HostScriptBridge::Bootstrap() {
  if (bootstrapped_) return true;
  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  framework_intrinsics_ = NapiValueIntrinsics::Capture(env_);
  if (config_.enable_views && !observing_views_) {
    LynxViewRegistry::GetInstance().AddObserver(shared_from_this());
    observing_views_ = true;
  }
  if (!observing_platform_) {
    HostScriptPlatformRegistry::GetInstance().AddObserver(shared_from_this());
    observing_platform_ = true;
  }
  bootstrapped_ = RunCore(env_, CreateObject(), "framework", &teardown_);
  return bootstrapped_;
}

void HostScriptBridge::Detach() {
  if (!alive_->exchange(false)) return;
  trace_enabled_.store(false, std::memory_order_release);
  if (observing_views_) {
    LynxViewRegistry::GetInstance().RemoveObserver(this);
    observing_views_ = false;
  }
  if (observing_platform_) {
    HostScriptPlatformRegistry::GetInstance().RemoveObserver(this);
    observing_platform_ = false;
  }
  Deactivate();
  active_kinds_.fill(false);
  tokens_.clear();
  CancelPending();
  if (timers_) timers_->StopAllTasks();
  config_.thread_eval = {};
  config_.resource_reader = {};
  realm_handler_ = {};

  auto tools = std::move(tools_);
  tools_.clear();
  tool_gens_.clear();
  active_tool_id_ = 0;
  generation_ = 0;
  for (auto& [id, slot] : tools) {
    slot.alive->store(false);
    Napi::ContextScope tool_scope(slot.env);
    Napi::HandleScope handle_scope(slot.env);
    if (!slot.teardown.IsEmpty()) {
      slot.teardown.Value().Call({});
      ClearPending(slot.env);
    }
    slot.teardown.Reset();
    slot.on_framework_call.Reset();
    slot.intrinsics.Reset();
  }

  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  timer_callbacks_.clear();
  posted_callbacks_.clear();
  auto pending = std::move(async_callbacks_);
  async_callbacks_.clear();
  for (auto& [id, cb] : pending) {
    if (!cb.IsEmpty()) {
      cb.Value().Call({Napi::String::New(env_, kHostScriptErrInvalidState)});
      ClearPending(env_);
    }
  }
  if (!teardown_.IsEmpty()) {
    teardown_.Value().Call({});
    ClearPending(env_);
  }
  teardown_.Reset();
  on_intercept_.Reset();
  on_event_.Reset();
  on_tool_call_.Reset();
  on_control_.Reset();
  framework_intrinsics_.Reset();
}

bool HostScriptBridge::AttachTool(uint64_t tool_id, Napi::Env tool_env,
                                  Str ns) {
  if (!IsActive() || !bootstrapped_ || tool_id == 0) return false;
  ToolSlot slot;
  slot.env = tool_env;
  slot.alive = std::make_shared<std::atomic<bool>>(true);
  auto [it, inserted] = tools_.emplace(tool_id, std::move(slot));
  if (!inserted) return false;

  {
    Napi::ContextScope ctx(tool_env);
    Napi::HandleScope scope(tool_env);
    it->second.intrinsics = NapiValueIntrinsics::Capture(tool_env);
    auto port = Napi::Object::New(tool_env);
    port.Set("call", MakeCb(tool_env, "call", ToolCallEntry,
                            new ToolCallbackData{weak_from_this(), tool_id}));
    port.Set("setHandler",
             MakeCb(tool_env, "setHandler", ToolSetHandlerEntry,
                    new ToolCallbackData{weak_from_this(), tool_id}));
    if (!RunCore(tool_env, port, "tool", &it->second.teardown)) {
      it->second.intrinsics.Reset();
      tools_.erase(tool_id);
      return false;
    }
  }

  EmitEvent("tool.attach", [tool_id, &ns](Napi::Env env, Napi::Object& p) {
    p.Set("toolId", Napi::Number::New(env, static_cast<double>(tool_id)));
    if (!ns.empty()) p.Set("namespace", Napi::String::New(env, ns));
  });
  return true;
}

void HostScriptBridge::CommitTool(uint64_t id, std::optional<uint64_t> prev) {
  if (!IsActive()) return;
  const uint64_t prev_tool_id = prev.value_or(active_tool_id_);
  if (prev_tool_id != 0 && prev_tool_id != id) {
    if (auto it = tools_.find(prev_tool_id); it != tools_.end()) {
      it->second.alive->store(false);
    }
    tool_gens_.erase(prev_tool_id);
    CancelPending(0, {}, prev_tool_id);
  }
  const uint64_t gen = ++generation_;
  active_tool_id_ = id;
  tool_gens_[id] = gen;
  EmitEvent("tool.commit", [=](Napi::Env env, Napi::Object& p) {
    auto n = [&](double v) { return Napi::Number::New(env, v); };
    p.Set("toolId", n(id));
    p.Set("prevToolId", n(prev_tool_id));
    p.Set("generation", n(gen));
  });
}

void HostScriptBridge::DetachTool(uint64_t tool_id) {
  auto it = tools_.find(tool_id);
  if (it == tools_.end()) return;
  auto slot = std::move(it->second);
  tools_.erase(it);
  slot.alive->store(false);
  if (tool_gens_.erase(tool_id)) ++generation_;
  if (active_tool_id_ == tool_id)
    active_tool_id_ = tool_gens_.empty() ? 0 : tool_gens_.begin()->first;
  CancelPending(0, {}, tool_id);

  {
    Napi::ContextScope ctx(slot.env);
    Napi::HandleScope scope(slot.env);
    if (!slot.teardown.IsEmpty()) {
      slot.teardown.Value().Call({});
      ClearPending(slot.env);
    }
    slot.teardown.Reset();
    slot.on_framework_call.Reset();
    slot.intrinsics.Reset();
  }
  if (IsActive()) {
    EmitEvent("tool.detach", [tool_id](Napi::Env env, Napi::Object& p) {
      p.Set("toolId", Napi::Number::New(env, static_cast<double>(tool_id)));
    });
  }
}

void HostScriptBridge::NotifyScriptBegin(const std::string& op,
                                         uint64_t tool_id,
                                         uint64_t prev_tool_id,
                                         const std::string& url,
                                         const std::string& source) {
  if (!IsActive()) return;
  EmitEvent("script.begin", [&](Napi::Env env, Napi::Object& p) {
    p.Set("op", Napi::String::New(env, op));
    p.Set("toolId", Napi::Number::New(env, static_cast<double>(tool_id)));
    p.Set("prevToolId",
          Napi::Number::New(env, static_cast<double>(prev_tool_id)));
    p.Set("url", Napi::String::New(env, url));
    p.Set("source", Napi::String::New(env, source.data(), source.size()));
  });
}

void HostScriptBridge::NotifyScriptEnd(uint64_t tool_id, bool committed,
                                       bool success, const std::string& error) {
  if (!IsActive()) return;
  EmitEvent("script.end", [&](Napi::Env env, Napi::Object& p) {
    p.Set("toolId", Napi::Number::New(env, static_cast<double>(tool_id)));
    p.Set("committed", Napi::Boolean::New(env, committed));
    p.Set("status", Napi::String::New(env, success ? "ok" : "failed"));
    if (!error.empty()) p.Set("error", Napi::String::New(env, error));
  });
}

auto HostScriptBridge::RunControl(Str op, uint64_t id, Str src, Str url,
                                  Str boot, Str ns) -> RealmResult {
  if (!IsActive() || on_control_.IsEmpty())
    return {false, kHostScriptErrFrameworkInitFailed};
  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  RealmResult cap, *prev = std::exchange(active_control_eval_, &cap);
  auto req = Napi::Object::New(env_);
  req.Set("op", Napi::String::New(env_, op));
  req.Set("id", Napi::Number::New(env_, static_cast<double>(id)));
  req.Set("source", Napi::String::New(env_, src.data(), src.size()));
  req.Set("url", Napi::String::New(env_, url));
  if (!ns.empty()) req.Set("namespace", Napi::String::New(env_, ns));
  if (!boot.empty()) req.Set("bootstrap", Napi::String::New(env_, boot));
  auto val = on_control_.Value().Call({req});
  active_control_eval_ = prev;
  if (env_.IsExceptionPending())
    return {false,
            ReadExceptionMessage(env_, env_.GetAndClearPendingException())};
  if (!val.IsObject()) return {false, kHostScriptErrJavaScriptCallFailed};
  auto obj = val.As<Napi::Object>();
  cap.ok = ReadBool(obj, "ok");
  cap.error = ReadStr(obj, "error");
  cap.tool_id = ReadUInt64(obj.Get("toolId"));
  cap.shutdown = ReadBool(obj, "shutdown");
  return cap;
}

void HostScriptBridge::SetKindActive(Kind kind, bool active) {
  const auto index = static_cast<size_t>(kind);
  if (index >= active_kinds_.size() || active_kinds_[index] == active) return;
  active_kinds_[index] = active;
  if (Interceptor::IsAttached()) {
    if (active)
      HandlerAdded(kind, config_.domain);
    else
      HandlerRemoved(kind, config_.domain);
  }
}

bool HostScriptBridge::HasHandlers(Kind kind) const {
  const auto index = static_cast<size_t>(kind);
  return IsActive() && IsRuntimeEnabled() && index < active_kinds_.size() &&
         active_kinds_[index];
}

bool HostScriptBridge::IsTraceEnabled(Kind kind) const {
  if (!config_.enable_interceptor || !IsActive() || !IsRuntimeEnabled() ||
      !Interceptor::IsTracingEnabled() ||
      !trace_enabled_.load(std::memory_order_acquire)) {
    return false;
  }
  if (config_.domain == Domain::kUI) {
    return kind == Kind::kLoadTemplate || kind == Kind::kUpdateMetaData ||
           kind == Kind::kCreate || kind == Kind::kUpdateViewport ||
           kind == Kind::kResourceFetch;
  }
  if (config_.domain == Domain::kBTS) {
    return kind == Kind::kCall || kind == Kind::kResult ||
           kind == Kind::kCallback || kind == Kind::kResolveModule;
  }
  return false;
}

void HostScriptBridge::ReportError(const std::string& message) {
  LOGE("Host Script interceptor: " << message);
}

void HostScriptBridge::OnViewDestroyed(base::LynxEntityId view) {
  if (!IsActive()) return;
  auto view_id = std::to_string(view);
  if (config_.runner) {
    Post([weak = weak_from_this(), view_id = std::move(view_id)] {
      if (auto self = weak.lock()) {
        self->CancelPending(0, view_id);
      }
    });
  } else if (std::this_thread::get_id() == owner_thread_id_) {
    // A page memory slot belongs to its VM, not the Host Script VM.
    fml::JSMemoryTrackAsCommon memory_scope;
    Napi::ContextScope context_scope(env_);
    Napi::HandleScope scope(env_);
    CancelPending(0, view_id);
  }
}

void HostScriptBridge::DropUnarmed(uint64_t async_id) {
  if (!IsActive() || async_id == 0) return;
  auto emit = [async_id](HostScriptBridge* self) {
    if (!self->IsActive()) return;
    self->EmitEvent("interceptor.dropUnarmed", [async_id](Napi::Env env,
                                                          Napi::Object& p) {
      p.Set("asyncId", Napi::Number::New(env, static_cast<double>(async_id)));
    });
  };
  if (config_.runner) {
    if (config_.runner->RunsTasksOnCurrentThread()) {
      emit(this);
    } else {
      Post([weak = weak_from_this(), emit] {
        if (auto self = weak.lock()) emit(self.get());
      });
    }
  } else if (std::this_thread::get_id() == owner_thread_id_) {
    emit(this);
  }
}

std::function<void(InterceptCompletion)> HostScriptBridge::MakePendingBinder(
    Kind kind, uint64_t async_id, uint64_t handler_id, std::string view_id,
    uint64_t tool_id) {
  struct UnarmedGuard {
    UnarmedGuard(std::weak_ptr<HostScriptBridge> b, uint64_t id)
        : bridge(std::move(b)), async_id(id) {}
    UnarmedGuard(const UnarmedGuard&) = delete;
    UnarmedGuard& operator=(const UnarmedGuard&) = delete;
    std::weak_ptr<HostScriptBridge> bridge;
    uint64_t async_id = 0;
    bool armed = false;
    ~UnarmedGuard() {
      if (armed) return;
      if (auto self = bridge.lock()) {
        self->DropUnarmed(async_id);
      }
    }
  };
  auto guard = std::make_shared<UnarmedGuard>(weak_from_this(), async_id);
  return [weak = weak_from_this(), guard, kind, async_id, handler_id,
          view_id = std::move(view_id),
          tool_id](InterceptCompletion complete) mutable {
    if (guard->armed) return;
    guard->armed = true;
    auto self = weak.lock();
    if (!self || !self->IsActive() || !self->IsRuntimeEnabled() ||
        !self->IsAttached()) {
      if (self && self->IsActive()) self->DropUnarmed(async_id);
      InterceptResult cancelled;
      cancelled.failed = cancelled.cancelled = true;
      complete(std::move(cancelled));
      return;
    }
    const uint64_t pending_id = self->next_pending_++;
    self->pending_.emplace(pending_id, Pending{std::move(complete), kind,
                                               handler_id, view_id, tool_id});
    self->EmitEvent("interceptor.armPending", [async_id, pending_id](
                                                  Napi::Env env,
                                                  Napi::Object& p) {
      p.Set("asyncId", Napi::Number::New(env, static_cast<double>(async_id)));
      p.Set("pendingId",
            Napi::Number::New(env, static_cast<double>(pending_id)));
    });
  };
}

void HostScriptBridge::CompletePending(uint64_t pending_id, bool is_final,
                                       Napi::Value outcome_val) {
  auto found = pending_.find(pending_id);
  if (found == pending_.end()) return;
  InterceptCompletion complete = found->second.complete;
  const Kind kind = found->second.kind;
  if (is_final) pending_.erase(found);
  if (!IsActive() || !IsRuntimeEnabled() || !IsAttached()) {
    InterceptResult failed;
    failed.failed = true;
    complete(std::move(failed));
    return;
  }
  auto parsed = ParseOutcome(env_, outcome_val, false, &framework_intrinsics_);
  if (parsed.result.failed) {
    ReportCoverageGap(kind, parsed.error.empty()
                                ? "Invalid async interceptor decision"
                                : parsed.error.c_str());
  }
  complete(std::move(parsed.result));
}

void HostScriptBridge::CancelPendingById(uint64_t pending_id) {
  auto found = pending_.find(pending_id);
  if (found == pending_.end()) return;
  auto complete = std::move(found->second.complete);
  pending_.erase(found);
  if (IsActive()) {
    EmitEvent("interceptor.dropPending",
              [pending_id](Napi::Env env, Napi::Object& p) {
                p.Set("pendingId",
                      Napi::Number::New(env, static_cast<double>(pending_id)));
              });
  }
  InterceptResult result;
  result.failed = result.cancelled = true;
  complete(std::move(result));
}

void HostScriptBridge::CancelPending(uint64_t handler_id,
                                     const std::string& view_id,
                                     uint64_t tool_id) {
  std::vector<uint64_t> ids;
  for (const auto& [id, pending] : pending_) {
    if ((!handler_id || pending.handler_id == handler_id) &&
        (view_id.empty() || pending.view_id == view_id) &&
        (!tool_id || pending.tool_id == tool_id)) {
      ids.push_back(id);
    }
  }
  for (auto id : ids) CancelPendingById(id);
}

void HostScriptBridge::RecordPassiveTrace(Kind kind,
                                          const lepus::Value& event) {
  if (!IsTraceEnabled(kind) || !IsAttached() || on_intercept_.IsEmpty()) {
    return;
  }
  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  const auto view_id_val = event.GetProperty(kViewId);
  const std::string view_id =
      view_id_val.IsString() ? view_id_val.StdString() : std::string();
  const base::LynxEntityId view =
      view_id.empty() ? base::kUnavailableLynxEntityId
                      : static_cast<base::LynxEntityId>(
                            std::strtoll(view_id.c_str(), nullptr, 10));
  const std::string view_url = view >= 0 ? ViewUrl(view) : std::string();
  on_intercept_.Value().Call(
      {Napi::Number::New(env_, static_cast<int>(kind)),
       RestoreNapiValue(env_, event), Napi::String::New(env_, view_id),
       Napi::String::New(env_, view_url), Napi::Boolean::New(env_, true)});
  ClearPending(env_);
}

bool HostScriptBridge::MatchesGeneration(uint64_t generation) const {
  for (const auto& [tid, gen] : tool_gens_)
    if (gen <= generation) return true;
  return generation == 0 && tool_gens_.empty();
}

InterceptResult HostScriptBridge::DispatchForGeneration(
    Kind kind, const lepus::Value& event, uint64_t generation) {
  if (generation != 0 && !MatchesGeneration(generation)) return {};
  InterceptResult result;
  if (!IsActive() || !IsRuntimeEnabled() || !IsAttached() ||
      kind == Kind::kCreated || (!HasHandlers(kind) && !IsTraceEnabled(kind)) ||
      on_intercept_.IsEmpty()) {
    return result;
  }
  if (dispatching_) {
    ReportCoverageGap(kind, "Reentrant interceptor dispatch is not supported");
    result.failed = true;
    return result;
  }
  dispatching_ = true;
  struct Reset {
    bool& flag;
    ~Reset() { flag = false; }
  } reset{dispatching_};

  // A page memory slot belongs to its VM, not the Host Script VM.
  fml::JSMemoryTrackAsCommon memory_scope;
  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  const auto view_id_val = event.GetProperty(kViewId);
  const std::string view_id =
      view_id_val.IsString() ? view_id_val.StdString() : std::string();
  const base::LynxEntityId view =
      view_id.empty() ? base::kUnavailableLynxEntityId
                      : static_cast<base::LynxEntityId>(
                            std::strtoll(view_id.c_str(), nullptr, 10));
  std::string view_url;
  if (kind == Kind::kLoadTemplate) {
    const auto url = event.GetProperty(kRequest).GetProperty(kUrl);
    if (url.IsString()) view_url = url.StdString();
  } else if (view >= 0) {
    view_url = ViewUrl(view);
  }

  auto outcome = on_intercept_.Value().Call(
      {Napi::Number::New(env_, static_cast<int>(kind)),
       RestoreNapiValue(env_, event), Napi::String::New(env_, view_id),
       Napi::String::New(env_, view_url), Napi::Boolean::New(env_, false),
       Napi::Number::New(env_, static_cast<double>(generation))});
  if (env_.IsExceptionPending()) {
    auto msg = ReadExceptionMessage(env_, env_.GetAndClearPendingException());
    ReportCoverageGap(kind, msg.c_str());
    result.failed = true;
    return result;
  }
  auto parsed = ParseOutcome(env_, outcome, true, &framework_intrinsics_);
  if (parsed.result.failed) {
    ReportCoverageGap(kind, parsed.error.empty()
                                ? "Invalid synchronous interceptor decision"
                                : parsed.error.c_str());
    return parsed.result;
  }
  if (parsed.token_id != 0) {
    if (auto it = tokens_.find(parsed.token_id); it != tokens_.end()) {
      parsed.result.subscription = it->second;
    }
  }
  if (parsed.async_id != 0) {
    parsed.result.pending =
        MakePendingBinder(kind, parsed.async_id, parsed.handler_id, view_id,
                          parsed.tool_id ? parsed.tool_id : active_tool_id_);
  }
  return std::move(parsed.result);
}

void HostScriptBridge::OnViewEvent(const LynxViewEvent& event) {
  Post([weak = weak_from_this(), event] {
    auto self = weak.lock();
    if (!self || !self->IsActive()) return;
    const auto view_id = std::to_string(event.view);
    const double generation = static_cast<double>(event.generation);
    if (event.type == LynxViewEvent::Type::kCreated) {
      self->EmitEvent("view.created", [&](Napi::Env env, Napi::Object& p) {
        p.Set("viewId", Napi::String::New(env, view_id));
        p.Set("generation", Napi::Number::New(env, generation));
      });
    } else if (event.type == LynxViewEvent::Type::kLifecycle) {
      self->EmitEvent("view.lifecycle", [&](Napi::Env env, Napi::Object& p) {
        p.Set("viewId", Napi::String::New(env, view_id));
        p.Set("generation", Napi::Number::New(env, generation));
        p.Set("name", Napi::String::New(env, event.name));
        p.Set("code", Napi::Number::New(env, event.code));
        p.Set("message", Napi::String::New(env, event.message));
      });
    } else if (event.type == LynxViewEvent::Type::kDestroyed) {
      self->CancelPending(0, view_id);
      self->EmitEvent("view.destroyed", [&](Napi::Env env, Napi::Object& p) {
        p.Set("viewId", Napi::String::New(env, view_id));
        p.Set("generation", Napi::Number::New(env, generation));
      });
    }
  });
}

void HostScriptBridge::OnPlatformEvent(const HostScriptPlatformEvent& event) {
  Post([weak = weak_from_this(), event] {
    auto self = weak.lock();
    if (!self || !self->IsActive()) return;
    self->EmitEvent(
        "platform." + event.type, [&](Napi::Env env, Napi::Object& p) {
          p.Set("type", Napi::String::New(env, event.type));
          p.Set("payloadJson", Napi::String::New(env, event.payload_json));
        });
  });
}

void HostScriptBridge::Post(std::function<void()> task) {
  if (!config_.runner) return;
  config_.runner->PostTask([weak = weak_from_this(), task = std::move(task)] {
    auto self = weak.lock();
    if (!self || !self->IsActive()) return;
    Napi::ContextScope context_scope(self->env_);
    Napi::HandleScope scope(self->env_);
    task();
  });
}

void HostScriptBridge::PostAsync(
    uint64_t cb_id, std::optional<std::string> err,
    std::function<Napi::Value(Napi::Env)> make_result) {
  Post([weak = weak_from_this(), cb_id, err = std::move(err),
        make_result = std::move(make_result)]() mutable {
    if (auto self = weak.lock()) {
      self->CompleteAsyncCallback(cb_id, err, std::move(make_result));
    }
  });
}

void HostScriptBridge::CompleteAsyncCallback(
    uint64_t id, const std::optional<std::string>& err,
    std::function<Napi::Value(Napi::Env)> make_result) {
  auto found = async_callbacks_.find(id);
  if (found == async_callbacks_.end()) return;
  auto cb = std::move(found->second);
  async_callbacks_.erase(found);
  if (cb.IsEmpty()) return;
  if (err) {
    cb.Value().Call({Napi::String::New(env_, *err)});
  } else {
    cb.Value().Call(
        {env_.Null(), make_result ? make_result(env_) : env_.Undefined()});
  }
  ReportPending(env_);
}

void HostScriptBridge::EmitEvent(
    const std::string& type,
    std::function<void(Napi::Env, Napi::Object&)> populate) {
  if (!IsActive() || on_event_.IsEmpty()) return;
  // A page memory slot belongs to its VM, not the Host Script VM.
  fml::JSMemoryTrackAsCommon memory_scope;
  Napi::ContextScope context_scope(env_);
  Napi::HandleScope scope(env_);
  auto payload = Napi::Object::New(env_);
  if (populate) populate(env_, payload);
  on_event_.Value().Call({Napi::String::New(env_, type), payload});
  ReportPending(env_);
}

HostScriptBridge::Guard HostScriptBridge::MakeToolGuard(
    uint64_t tool_id) const {
  std::shared_ptr<std::atomic<bool>> tool_alive;
  if (tool_id != 0) {
    auto it = tools_.find(tool_id);
    if (it == tools_.end() || !it->second.alive->load())
      return [] { return false; };
    tool_alive = it->second.alive;
  }
  return [alive = alive_, guard = config_.alive,
          runtime_enabled = config_.runtime_enabled,
          tool_alive = std::move(tool_alive)] {
    return alive->load() && (!tool_alive || tool_alive->load()) &&
           (!guard || guard()) && (!runtime_enabled || runtime_enabled());
  };
}

Napi::Value HostScriptBridge::QueryEntry(const Napi::CallbackInfo& info) {
  auto self = static_cast<CallbackData*>(info.Data())->bridge.lock();
  return self ? self->HandleQuery(info) : info.Env().Null();
}

Napi::Value HostScriptBridge::DispatchEntry(const Napi::CallbackInfo& info) {
  auto self = static_cast<CallbackData*>(info.Data())->bridge.lock();
  return self ? self->HandleDispatch(info) : info.Env().Undefined();
}

Napi::Value HostScriptBridge::SetCallbacksEntry(
    const Napi::CallbackInfo& info) {
  auto self = static_cast<CallbackData*>(info.Data())->bridge.lock();
  return self ? self->HandleSetCallbacks(info) : info.Env().Undefined();
}

Napi::Value HostScriptBridge::ToolCallEntry(const Napi::CallbackInfo& info) {
  auto* data = static_cast<ToolCallbackData*>(info.Data());
  auto self = data->bridge.lock();
  if (!self) {
    Napi::Error::New(info.Env(), "Host Script runtime is no longer active")
        .ThrowAsJavaScriptException();
    return info.Env().Undefined();
  }
  return self->HandleToolCall(data->tool_id, info);
}

Napi::Value HostScriptBridge::ToolSetHandlerEntry(
    const Napi::CallbackInfo& info) {
  auto* data = static_cast<ToolCallbackData*>(info.Data());
  auto self = data->bridge.lock();
  if (!self) return info.Env().Undefined();
  if (auto it = self->tools_.find(data->tool_id); it != self->tools_.end()) {
    if (info.Length() >= 1 && info[0].IsFunction()) {
      it->second.on_framework_call =
          Napi::Persistent(info[0].As<Napi::Function>());
    } else {
      it->second.on_framework_call.Reset();
    }
  }
  return info.Env().Undefined();
}

Napi::Value HostScriptBridge::HandleToolCall(uint64_t tool_id,
                                             const Napi::CallbackInfo& info) {
  auto tool_env = info.Env();
  auto it = tools_.find(tool_id);
  if (!IsActive() || it == tools_.end() || !it->second.alive->load() ||
      on_tool_call_.IsEmpty()) {
    Napi::Error::New(tool_env, "Host Script runtime is no longer active")
        .ThrowAsJavaScriptException();
    return tool_env.Undefined();
  }
  if (info.Length() < 1 || !info[0].IsString()) {
    Napi::TypeError::New(tool_env, "Expected a method name")
        .ThrowAsJavaScriptException();
    return tool_env.Undefined();
  }
  lepus::Value payload;
  payload.SetUndefined();
  if (info.Length() >= 2) {
    auto snap = SnapshotNapiValue(info[1], &it->second.intrinsics);
    if (!snap) {
      ClearPending(tool_env);
      Napi::TypeError::New(tool_env, "Unsupported Host Script payload")
          .ThrowAsJavaScriptException();
      return tool_env.Undefined();
    }
    payload = std::move(*snap);
  }
  auto reply =
      CallAcrossRealm(env_, on_tool_call_.Value(),
                      {lepus::Value(static_cast<double>(tool_id)),
                       lepus::Value(info[0].As<Napi::String>().Utf8Value()),
                       std::move(payload)},
                      &framework_intrinsics_);
  if (!reply.ok) {
    Napi::Error::New(tool_env, reply.error.empty() ? "Framework call failed"
                                                   : reply.error.c_str())
        .ThrowAsJavaScriptException();
    return tool_env.Undefined();
  }
  return RestoreNapiValue(tool_env, *reply.value);
}

Napi::Value HostScriptBridge::InvokeTool(Napi::Object payload) {
  auto result = Napi::Object::New(env_);
  const uint64_t tool_id = ReadUInt64(payload.Get("toolId"));
  auto it = tools_.find(tool_id);
  if (it == tools_.end() || !it->second.alive->load() ||
      it->second.on_framework_call.IsEmpty()) {
    result.Set("ok", Napi::Boolean::New(env_, false));
    result.Set("detached", Napi::Boolean::New(env_, true));
    return result;
  }
  auto arg_snap =
      SnapshotNapiValue(payload.Get("payload"), &framework_intrinsics_);
  if (!arg_snap) {
    ClearPending(env_);
    result.Set("ok", Napi::Boolean::New(env_, false));
    result.Set("invalid", Napi::Boolean::New(env_, true));
    return result;
  }
  auto reply = CallAcrossRealm(
      it->second.env, it->second.on_framework_call.Value(),
      {lepus::Value(ReadStr(payload, "op")), std::move(*arg_snap)},
      &it->second.intrinsics);
  if (!reply.ok) {
    result.Set("ok", Napi::Boolean::New(env_, false));
    result.Set(reply.threw ? "threw" : "invalid",
               Napi::Boolean::New(env_, true));
    if (reply.threw)
      result.Set("message", Napi::String::New(env_, reply.error));
    return result;
  }
  auto restored = RestoreNapiValue(env_, *reply.value);
  if (env_.IsExceptionPending() || restored.IsEmpty()) {
    ClearPending(env_);
    result.Set("ok", Napi::Boolean::New(env_, false));
    result.Set("invalid", Napi::Boolean::New(env_, true));
    return result;
  }
  result.Set("ok", Napi::Boolean::New(env_, true));
  result.Set("value", restored);
  return result;
}

Napi::Value HostScriptBridge::HandleQuery(const Napi::CallbackInfo& info) {
  auto env = info.Env();
  if (info.Length() < 1 || !info[0].IsString()) return env.Null();
  const auto key = info[0].As<Napi::String>().Utf8Value();
  Napi::Object params = info.Length() >= 2 && info[1].IsObject()
                            ? info[1].As<Napi::Object>()
                            : Napi::Object::New(env);

  if (key == "runtime.domain") {
    return Napi::String::New(env, HostScriptDomainName(config_.domain));
  }
  if (key == "runtime.enabled") {
    return Napi::Boolean::New(
        env, !config_.runtime_enabled || config_.runtime_enabled());
  }
  if (key == "debug.tracingEnabled") {
    return Napi::Boolean::New(env, Interceptor::IsTracingEnabled());
  }
  if (key == "runtime.views") {
    auto list = LynxViewRegistry::GetInstance().List();
    auto array = Napi::Array::New(env, list.size());
    for (size_t i = 0; i < list.size(); ++i) {
      array.Set(static_cast<uint32_t>(i),
                Napi::String::New(env, std::to_string(list[i].view)));
    }
    return array;
  }
  if (key.compare(0, 5, "view.") == 0) {
    base::LynxEntityId view = base::kUnavailableLynxEntityId;
    if (!ParseViewId(ReadStr(params, "viewId"), &view)) {
      if (key == "view.available") return Napi::Boolean::New(env, false);
      if (key == "view.generation") return Napi::Number::New(env, 0);
      return env.Null();
    }
    const auto prop = key.substr(5);
    if (prop == "generation") {
      uint64_t generation =
          IsActive() ? LynxViewRegistry::GetInstance().GetGeneration(view) : 0;
      return Napi::Number::New(env, static_cast<double>(generation));
    }
    uint64_t expected_generation = 0;
    if (!ReadOptionalGeneration(params, &expected_generation)) {
      return prop == "available" ? Napi::Boolean::New(env, false) : env.Null();
    }
    if (prop == "available") {
      return Napi::Boolean::New(
          env, IsActive() && LynxViewRegistry::GetInstance().IsRegistered(
                                 view, expected_generation));
    }
    auto value =
        LynxViewRegistry::GetInstance().Query(view, prop, expected_generation);
    return value ? Napi::String::New(env, *value) : env.Null();
  }
  if (key.compare(0, 9, "platform.") == 0) {
    const auto prop = key.substr(9);
    if (prop.empty()) return env.Null();
    auto value = HostScriptPlatformRegistry::GetInstance().Query(
        prop, ReadStr(params, "paramsJson", "{}"));
    return value ? Napi::String::New(env, *value) : env.Null();
  }
  return env.Null();
}

Napi::Value HostScriptBridge::HandleDispatch(const Napi::CallbackInfo& info) {
  auto env = info.Env();
  if (info.Length() < 1 || !info[0].IsString()) return env.Undefined();
  const auto op = info[0].As<Napi::String>().Utf8Value();
  Napi::Object payload = info.Length() >= 2 && info[1].IsObject()
                             ? info[1].As<Napi::Object>()
                             : Napi::Object::New(env);
  Napi::Value cb_val = info.Length() >= 3 ? info[2] : Napi::Value(env, nullptr);

  if (op == "tool.invoke") return InvokeTool(payload);
  if (op.compare(0, 6, "realm.") == 0 && realm_handler_) {
    auto r = realm_handler_(op.substr(6), ReadUInt64(payload.Get("toolId")),
                            ReadUInt64(payload.Get("prevToolId")),
                            ReadStr(payload, "namespace"),
                            ReadStr(payload, "source"), ReadStr(payload, "url"),
                            ReadInt(payload, "mode"));
    if (r.has_value && active_control_eval_ && op == "realm.eval")
      *active_control_eval_ = {true, {}, std::move(r.value_json), 0, true};
    auto out = Napi::Object::New(env);
    out.Set("ok", Napi::Boolean::New(env, r.ok));
    if (r.shutdown) out.Set("shutdown", Napi::Boolean::New(env, true));
    out.Set("toolId", Napi::Number::New(env, static_cast<double>(r.tool_id)));
    if (!r.error.empty()) out.Set("error", Napi::String::New(env, r.error));
    return out;
  }
  if (op.compare(0, 5, "view.") == 0) {
    return DispatchViewCommand(op.substr(5), payload, cb_val);
  }
  if (op.compare(0, 9, "platform.") == 0) {
    return DispatchPlatformCommand(op.substr(9), payload, cb_val);
  }
  if (op == "runtime.post") {
    if (!IsActive() || !config_.runner) return Napi::Boolean::New(env, false);
    Napi::Function cb;
    if (info.Length() == 2 && info[1].IsFunction()) {
      cb = info[1].As<Napi::Function>();
    } else if (info.Length() == 3 && info[1].IsUndefined() &&
               info[2].IsFunction()) {
      cb = info[2].As<Napi::Function>();
    } else {
      return Napi::Boolean::New(env, false);
    }
    const uint64_t id = next_async_id_++;
    posted_callbacks_.emplace(id, Napi::Persistent(cb));
    Post([weak = weak_from_this(), id] {
      auto self = weak.lock();
      if (!self) return;
      auto entry = self->posted_callbacks_.extract(id);
      if (entry.empty()) return;
      entry.mapped().Value().Call({});
      ReportPending(self->env_);
    });
    return Napi::Boolean::New(env, true);
  }
  if (op == "views.reportError") {
    if (auto msg = ReadStr(payload, "message"); !msg.empty()) {
      binding::CallbackHelper::ReportException(
          Napi::Error::New(env, msg.c_str()).As<Napi::Object>());
    }
    return env.Undefined();
  }
  if (op == "interceptor.setActive") {
    SetKindActive(static_cast<Kind>(ReadInt(payload, "kind")),
                  ReadBool(payload, "active"));
    return env.Undefined();
  }
  if (op == "interceptor.setDispatching") {
    dispatching_ = ReadBool(payload, "active");
    return env.Undefined();
  }
  if (op == "interceptor.createToken") {
    const uint64_t id = next_token_++;
    tokens_.emplace(id, std::make_shared<Token>());
    return Napi::Number::New(env, static_cast<double>(id));
  }
  if (op == "interceptor.revokeToken") {
    tokens_.erase(ReadUInt64(payload.Get("tokenId")));
    return env.Undefined();
  }
  if (op == "interceptor.completePending") {
    CompletePending(ReadUInt64(payload.Get("pendingId")),
                    ReadBool(payload, "final"), payload.Get("outcome"));
    return env.Undefined();
  }
  if (op == "interceptor.cancelPending") {
    CancelPendingById(ReadUInt64(payload.Get("pendingId")));
    return env.Undefined();
  }
  if (op == "interceptor.cancelHandlerPending") {
    CancelPending(ReadUInt64(payload.Get("handlerId")));
    return env.Undefined();
  }
  if (op == "interceptor.rebindPending") {
    if (auto it = pending_.find(ReadUInt64(payload.Get("pendingId")));
        it != pending_.end()) {
      it->second.handler_id = ReadUInt64(payload.Get("handlerId"));
      if (auto t = ReadUInt64(payload.Get("toolId"))) it->second.tool_id = t;
    }
    return env.Undefined();
  }
  if (op == "interceptor.reportError") {
    auto kind = static_cast<Kind>(ReadInt(payload, "kind"));
    auto message = ReadStr(payload, "message", "Interceptor error");
    Interceptor::ReportCoverageGap(kind, message.c_str());
    return env.Undefined();
  }
  if (op == "thread.eval" && cb_val.IsFunction()) {
    return DispatchThreadEval(payload, cb_val.As<Napi::Function>());
  }
  if (op == "timer.set" && cb_val.IsFunction()) {
    return DispatchTimerSet(payload, cb_val.As<Napi::Function>());
  }
  if (op == "timer.clear") {
    uint64_t id = ReadUInt64(payload.Get("id"));
    if (timers_ && id > 0 && id <= std::numeric_limits<uint32_t>::max()) {
      if (auto it = timer_callbacks_.find(static_cast<uint32_t>(id));
          it != timer_callbacks_.end()) {
        if (it->second.native_id != 0) timers_->StopTask(it->second.native_id);
        timer_callbacks_.erase(it);
      }
    }
    return env.Undefined();
  }
  if (op == "resources.read" && cb_val.IsFunction()) {
    return DispatchResourceRead(payload, cb_val.As<Napi::Function>());
  }
  if (op == "debug.setTracing") {
    const bool enabled = ReadBool(payload, "enabled");
    Interceptor::SetTracingEnabled(enabled);
    return Napi::Boolean::New(env, enabled);
  }
  return env.Undefined();
}

Napi::Value HostScriptBridge::HandleSetCallbacks(
    const Napi::CallbackInfo& info) {
  if (!IsActive()) return info.Env().Undefined();
  if (info.Length() < 2 || info.Length() > 4 ||
      !(info[0].IsNull() || info[0].IsFunction()) ||
      !(info[1].IsNull() || info[1].IsFunction()) ||
      (info.Length() >= 3 &&
       !(info[2].IsNull() || info[2].IsUndefined() || info[2].IsFunction())) ||
      (info.Length() == 4 &&
       !(info[3].IsNull() || info[3].IsUndefined() || info[3].IsFunction()))) {
    Napi::TypeError::New(info.Env(), "Expected callback functions or null")
        .ThrowAsJavaScriptException();
    return info.Env().Undefined();
  }
  auto assign = [](Napi::FunctionReference& target, Napi::Value val) {
    if (val.IsFunction())
      target = Napi::Persistent(val.As<Napi::Function>());
    else
      target.Reset();
  };
  assign(on_intercept_, info[0]);
  trace_enabled_.store(!on_intercept_.IsEmpty(), std::memory_order_release);
  assign(on_event_, info[1]);
  if (info.Length() >= 3) assign(on_tool_call_, info[2]);
  if (info.Length() == 4) assign(on_control_, info[3]);
  return info.Env().Undefined();
}

Napi::Value HostScriptBridge::DispatchViewCommand(const std::string& op,
                                                  Napi::Object payload,
                                                  Napi::Value cb_val) {
  auto env = env_;
  base::LynxEntityId view = base::kUnavailableLynxEntityId;
  uint64_t expected_generation = 0;
  if (!IsActive() || !ParseViewId(ReadStr(payload, "viewId"), &view) ||
      !ReadOptionalGeneration(payload, &expected_generation) ||
      !LynxViewRegistry::GetInstance().IsRegistered(view,
                                                    expected_generation)) {
    ClearPending(env);
    return Napi::Boolean::New(env, false);
  }
  ViewCommandPayload cmd;
  auto params_json = payload.Get("paramsJson");
  if (params_json.IsString()) {
    cmd.params_json = params_json.As<Napi::String>().Utf8Value();
  } else if (params_json.IsUndefined() || params_json.IsNull()) {
    cmd.params_json = "{}";
  } else {
    return Napi::Boolean::New(env, false);
  }
  auto binary = payload.Get("binary");
  if (!binary.IsUndefined() && !binary.IsNull()) {
    if (!binary.IsArrayBuffer()) return Napi::Boolean::New(env, false);
    auto buf = binary.As<Napi::ArrayBuffer>();
    if (buf.ByteLength() >
        static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
      return Napi::Boolean::New(env, false);
    }
    auto* begin = static_cast<const uint8_t*>(buf.Data());
    cmd.binary.assign(begin, begin + buf.ByteLength());
  }

  uint64_t cb_id = 0;
  LynxViewRefProxy::CommandCallback cmd_cb;
  if (cb_val.IsFunction()) {
    cb_id = next_async_id_++;
    async_callbacks_.emplace(cb_id,
                             Napi::Persistent(cb_val.As<Napi::Function>()));
    cmd_cb = [weak = weak_from_this(), cb_id](
                 std::optional<std::string> err,
                 std::optional<std::string> res_json) {
      if (auto self = weak.lock()) {
        self->PostAsync(cb_id, std::move(err),
                        [res_json = std::move(res_json)](Napi::Env env) {
                          return res_json ? Napi::String::New(env, *res_json)
                                          : env.Undefined();
                        });
      }
    };
  }
  bool accepted = LynxViewRegistry::GetInstance().PostCommand(
      view, op, std::move(cmd),
      MakeToolGuard(ReadUInt64(payload.Get("toolId"))), std::move(cmd_cb),
      expected_generation);
  if (!accepted && cb_id != 0) async_callbacks_.erase(cb_id);
  return Napi::Boolean::New(env, accepted);
}

Napi::Value HostScriptBridge::DispatchPlatformCommand(const std::string& op,
                                                      Napi::Object payload,
                                                      Napi::Value cb_val) {
  auto env = env_;
  auto reject_sync = [&](const char* code) {
    if (cb_val.IsFunction()) {
      cb_val.As<Napi::Function>().Call({Napi::String::New(env, code)});
      ClearPending(env);
    }
    return Napi::Boolean::New(env, false);
  };
  if (!IsActive()) return reject_sync(kHostScriptErrInvalidState);
  if (op.empty()) return reject_sync(kHostScriptErrInvalidArgument);

  PlatformCommandPayload cmd;
  auto params_json = payload.Get("paramsJson");
  if (params_json.IsString()) {
    cmd.params_json = params_json.As<Napi::String>().Utf8Value();
  } else if (params_json.IsUndefined() || params_json.IsNull()) {
    cmd.params_json = "{}";
  } else {
    return reject_sync(kHostScriptErrInvalidArgument);
  }
  auto binary = payload.Get("binary");
  if (!binary.IsUndefined() && !binary.IsNull()) {
    if (!binary.IsArrayBuffer()) {
      return reject_sync(kHostScriptErrInvalidArgument);
    }
    auto buf = binary.As<Napi::ArrayBuffer>();
    if (buf.ByteLength() >
        static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
      return reject_sync(kHostScriptErrInvalidArgument);
    }
    cmd.has_binary = true;
    if (buf.ByteLength() > 0) {
      auto* begin = static_cast<const uint8_t*>(buf.Data());
      if (!begin || env.IsExceptionPending()) {
        ClearPending(env);
        return reject_sync(kHostScriptErrInvalidArgument);
      }
      cmd.binary.assign(begin, begin + buf.ByteLength());
    }
  }

  uint64_t cb_id = 0;
  HostScriptPlatformProxy::CommandCallback cmd_cb;
  if (cb_val.IsFunction()) {
    cb_id = next_async_id_++;
    async_callbacks_.emplace(cb_id,
                             Napi::Persistent(cb_val.As<Napi::Function>()));
    cmd_cb = [weak = weak_from_this(), cb_id](
                 std::optional<std::string> err,
                 std::optional<PlatformCommandResult> res) {
      if (auto self = weak.lock()) {
        self->PostAsync(
            cb_id, std::move(err),
            [res = std::move(res)](Napi::Env env) -> Napi::Value {
              if (!res) return env.Undefined();
              auto obj = Napi::Object::New(env);
              obj.Set("resultJson", Napi::String::New(env, res->result_json));
              if (res->has_binary) {
                auto buf = Napi::ArrayBuffer::New(env, res->binary.size());
                if (!env.IsExceptionPending() && !buf.IsEmpty()) {
                  if (!res->binary.empty() && buf.Data()) {
                    memcpy(buf.Data(), res->binary.data(), res->binary.size());
                  }
                  obj.Set("binary", buf);
                }
              }
              return obj;
            });
      }
    };
  }
  bool accepted = HostScriptPlatformRegistry::GetInstance().Dispatch(
      op, std::move(cmd), MakeToolGuard(ReadUInt64(payload.Get("toolId"))),
      std::move(cmd_cb));
  if (!accepted) {
    if (cb_id != 0) async_callbacks_.erase(cb_id);
    return reject_sync(kHostScriptErrInvalidState);
  }
  return Napi::Boolean::New(env, true);
}

Napi::Value HostScriptBridge::DispatchThreadEval(Napi::Object payload,
                                                 Napi::Function callback) {
  if (!IsActive() || !config_.thread_eval) {
    callback.Call({Napi::String::New(env_, kHostScriptErrInvalidState)});
    return env_.Undefined();
  }
  HostScriptDomain target = HostScriptDomain::kBTS;
  auto source = payload.Get("source");
  auto url = payload.Get(kHostScriptKeyUrl);
  if (!ParseDomain(ReadStr(payload, "domain"), &target) || !source.IsString() ||
      !url.IsString()) {
    callback.Call({Napi::String::New(env_, kHostScriptErrInvalidArgument)});
    return env_.Undefined();
  }
  const uint64_t cb_id = next_async_id_++;
  async_callbacks_.emplace(cb_id, Napi::Persistent(callback));
  config_.thread_eval(
      target, source.As<Napi::String>().Utf8Value(),
      url.As<Napi::String>().Utf8Value(),
      [weak = weak_from_this(), cb_id](
          bool ok, bool has_value, std::string value_json, std::string err) {
        if (auto self = weak.lock()) {
          self->PostAsync(
              cb_id, ok ? std::nullopt : std::optional<std::string>(err),
              [has_value, value_json = std::move(value_json)](Napi::Env env) {
                auto obj = Napi::Object::New(env);
                obj.Set("hasValue", Napi::Boolean::New(env, has_value));
                if (has_value) {
                  obj.Set("valueJson", Napi::String::New(env, value_json));
                }
                return obj;
              });
        }
      },
      MakeToolGuard(ReadUInt64(payload.Get("toolId"))),
      ReadStr(payload, "namespace"));
  return env_.Undefined();
}

Napi::Value HostScriptBridge::DispatchTimerSet(Napi::Object payload,
                                               Napi::Function callback) {
  if (!IsActive() || !timers_) return Napi::Number::New(env_, 0);
  int64_t delay_ms =
      payload.Get("delayMs").IsNumber()
          ? static_cast<int64_t>(
                payload.Get("delayMs").As<Napi::Number>().DoubleValue())
          : 0;
  uint32_t timer_id = next_timer_id_++;
  if (timer_id == 0) timer_id = next_timer_id_++;
  auto& entry =
      timer_callbacks_
          .emplace(timer_id, TimerEntry{Napi::Persistent(callback), 0})
          .first->second;
  entry.native_id = timers_->SetTimeout(
      [weak = weak_from_this(), timer_id] {
        auto self = weak.lock();
        if (!self || !self->IsActive()) return;
        auto found = self->timer_callbacks_.find(timer_id);
        if (found == self->timer_callbacks_.end()) return;
        auto cb = std::move(found->second.callback);
        self->timer_callbacks_.erase(found);
        Napi::ContextScope ctx(self->env_);
        Napi::HandleScope scope(self->env_);
        if (!cb.IsEmpty()) {
          cb.Value().Call({});
          ReportPending(self->env_);
        }
      },
      delay_ms);
  return Napi::Number::New(env_, static_cast<double>(timer_id));
}

Napi::Value HostScriptBridge::DispatchResourceRead(Napi::Object payload,
                                                   Napi::Function callback) {
  if (!IsActive() || !config_.resource_reader) {
    callback.Call({Napi::String::New(env_, kHostScriptErrInvalidState)});
    return env_.Undefined();
  }
  auto path = payload.Get("path");
  if (!path.IsString()) {
    callback.Call({Napi::String::New(env_, kHostScriptErrInvalidArgument)});
    return env_.Undefined();
  }
  const bool as_text = ReadBool(payload, "asText");
  const uint64_t cb_id = next_async_id_++;
  async_callbacks_.emplace(cb_id, Napi::Persistent(callback));
  auto guard = MakeToolGuard(ReadUInt64(payload.Get("toolId")));
  config_.resource_reader(
      path.As<Napi::String>().Utf8Value(), as_text,
      [weak = weak_from_this(), cb_id, as_text, guard = std::move(guard)](
          std::string err, std::string bytes) mutable {
        auto self = weak.lock();
        if (!self) return;
        self->Post([weak, cb_id, as_text, guard = std::move(guard),
                    err = std::move(err), bytes = std::move(bytes)]() mutable {
          auto self = weak.lock();
          if (!self || !self->IsActive()) return;
          if (!guard() || (self->config_.runtime_enabled &&
                           !self->config_.runtime_enabled())) {
            err = kHostScriptErrInvalidState;
            bytes.clear();
          }
          self->CompleteAsyncCallback(
              cb_id,
              err.empty() ? std::nullopt : std::optional<std::string>(err),
              [as_text,
               bytes = std::move(bytes)](Napi::Env env) -> Napi::Value {
                if (as_text)
                  return Napi::String::New(env, bytes.data(), bytes.size());
                auto buf = Napi::ArrayBuffer::New(env, bytes.size());
                if (!bytes.empty())
                  memcpy(buf.Data(), bytes.data(), bytes.size());
                return buf;
              });
        });
      });
  return env_.Undefined();
}

}  // namespace lynx::shell

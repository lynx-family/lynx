// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_module_interceptor.h"

#include <atomic>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/auto_reset.h"
#include "base/include/value/array.h"
#include "base/include/value/table.h"
#include "core/public/jsb/lynx_native_module.h"
#include "core/runtime/js/bindings/modules/lynx_jsi_module_callback.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/runtime/js/bindings/modules/module_interceptor_registry.h"
#include "core/shell/host_script/runtime/host_script_value_snapshot.h"
#include "core/shell/host_script/runtime/interceptor.h"
#if defined(LYNX_HOST_SCRIPT_STANDALONE)
#include "core/shell/host_script/runtime/process_runtime_standalone.h"
#endif
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx::shell {
namespace {
using runtime::CallbackMap;
using runtime::LynxNativeModule;
using runtime::js::Function;
using runtime::js::LynxModule;
using runtime::js::MissingNativeModuleRequest;
using runtime::js::ModuleCallback;
using runtime::js::ModuleCallContext;
using runtime::js::ModuleDelegate;
using runtime::js::ModuleInterceptorResult;
using runtime::js::NativeModuleInfoCollectorPtr;
using runtime::js::Object;
using runtime::js::PropNameID;
using runtime::js::Runtime;
using runtime::js::Value;
using Kind = InterceptKind;

BASE_STATIC_STRING_DECL(kModule, "module");
BASE_STATIC_STRING_DECL(kMethod, "method");
BASE_STATIC_STRING_DECL(kViewId, "viewId");
BASE_STATIC_STRING_DECL(kInvocationId, "invocationId");
BASE_STATIC_STRING_DECL(kContext, "context");
BASE_STATIC_STRING_DECL(kArgs, "args");
BASE_STATIC_STRING_DECL(kCallback, "callback");
BASE_STATIC_STRING_DECL(kOpaque, "opaque");
BASE_STATIC_STRING_DECL(kCallbackIndices, "callbackIndices");
BASE_STATIC_STRING_DECL(kOpaqueIndices, "opaqueIndices");
BASE_STATIC_STRING_DECL(kValue, "value");
BASE_STATIC_STRING_DECL(kArgumentIndex, "argumentIndex");
BASE_STATIC_STRING_DECL(kReturnValue, "returnValue");
BASE_STATIC_STRING_DECL(kCallbacks, "callbacks");
BASE_STATIC_STRING_DECL(kMissingModule, "missingModule");
BASE_STATIC_STRING_DECL(kMocked, "mocked");
BASE_STATIC_STRING_DECL(kMethods, "methods");

constexpr std::initializer_list<Kind> kStages = {Kind::kCall, Kind::kResult,
                                                 Kind::kCallback};
struct ReplayInvocation {
  const LynxModule* module = nullptr;
  bool active = false;
};
thread_local ReplayInvocation current_replay;

#if !defined(LYNX_HOST_SCRIPT_STANDALONE)
std::unique_ptr<runtime::js::ModuleInterceptor> Create() {
  return std::make_unique<HostScriptModuleInterceptor>();
}
#endif

class MockOnlyNativeModule final : public LynxNativeModule {
 public:
  MockOnlyNativeModule(const lepus::Value& methods,
                       const std::shared_ptr<ModuleDelegate>& delegate)
      : module_delegate_(delegate) {
    if (!methods.IsArray()) return;
    for (int i = 0; i < methods.GetLength(); ++i) {
      auto entry = methods.GetProperty(i);
      if (!entry.IsString()) continue;
      auto method = entry.StdString();
      if (!method.empty()) methods_.try_emplace(method, method, 0);
    }
  }

  base::expected<std::unique_ptr<pub::Value>, std::string> InvokeMethod(
      const std::string& method, std::unique_ptr<pub::Value>, size_t,
      const CallbackMap& callbacks) override {
    if (auto delegate = module_delegate_.lock()) {
      for (const auto& [index, callback] : callbacks) {
        delegate->CallJSCallback(nullptr, nullptr, callback->CallbackId());
      }
    }
    return base::unexpected("No replay mock handled method: " + method);
  }

 private:
  std::weak_ptr<ModuleDelegate> module_delegate_;
};

bool IsFunction(Runtime& rt, const Value& value) {
  return value.isObject() && value.getObject(rt).isFunction(rt);
}

Value CopyValue(Runtime& rt, const Value& value) {
#if defined(LYNX_HOST_SCRIPT_STANDALONE)
  if (value.isUndefined()) return Value::undefined();
  if (value.isNull()) return Value::null();
  if (value.isBool()) return Value(value.getBool());
  if (value.isNumber()) return Value(value.getNumber());
  if (value.isSymbol()) return Value(value.getSymbol(rt));
  if (value.isString()) return Value(value.getString(rt));
  return Value(value.getObject(rt));
#else
  return Value(rt, value);
#endif
}

lepus::Value ToLepusValue(const pub::Value& value) {
#if defined(LYNX_HOST_SCRIPT_STANDALONE)
  lepus::Value result;
  GetHostScriptEngineOps()->pub_to_lepus(&value, &result);
  return result;
#else
  return pub::ValueUtils::ConvertValueToLepusValue(value);
#endif
}

// The patched field, or nil when the decision leaves it unchanged.
lepus::Value Patched(const InterceptResult& decision,
                     const base::String& field) {
  if (decision.failed || !decision.patch.IsTable() ||
      !decision.patch.Contains(field)) {
    return lepus::Value();
  }
  return decision.patch.GetProperty(field);
}
}  // namespace

// One BTS native module invocation, shared with the callbacks it registers.
class HostScriptModuleInterceptor::Call final : public ModuleCallContext {
 public:
  explicit Call(bool mock_only) : mock_only_(mock_only) {}
  Call(std::shared_ptr<Interceptor> provider, base::LynxEntityId view,
       std::string module, std::string method, bool mock_only)
      : generation_(provider ? provider->Generation() : 0),
        provider_(std::move(provider)),
        id_(next_id_.fetch_add(1, std::memory_order_relaxed)),
        view_(view),
        module_(std::move(module)),
        mock_only_(mock_only) {
    method_name = std::move(method);
  }

  // The provider selected at the start, while it still handles `kind` under the
  // same script generation.
  std::shared_ptr<Interceptor> Provider(Kind kind) const {
    auto provider = provider_.lock();
    if (!provider || !provider->IsAttached() ||
        !provider->MatchesGeneration(generation_) ||
        !Interceptor::IsViewAlive(view_) ||
        (!provider->HasHandlers(kind) && !provider->IsTraceEnabled(kind))) {
      return nullptr;
    }
    return provider;
  }
  uint64_t generation() const { return generation_; }

  lepus::Value Event() const {
    auto event = lepus::Value(lepus::Dictionary::Create());
    event.SetProperty(kModule, lepus::Value(module_));
    event.SetProperty(kMethod, lepus::Value(method_name));
    event.SetProperty(kViewId, lepus::Value(std::to_string(view_)));
    event.SetProperty(kInvocationId, lepus::Value(std::to_string(id_)));
    if (mock_only_) event.SetProperty(kMissingModule, lepus::Value(true));
    if (mocked_) event.SetProperty(kMocked, lepus::Value(true));
    if (!context.IsUndefined()) event.SetProperty(kContext, context);
    return event;
  }

  // Marks invocations answered by a mock in jsb.call.
  bool mocked() const { return mocked_; }
  bool mock_only() const { return mock_only_; }
  void SetMock(lepus::Value mock) {
    mocked_ = mock.IsTable();
    mock_ = std::move(mock);
  }
  // Consumed once before callback delivery so callbacks never retain the mock.
  lepus::Value TakeMock() { return std::exchange(mock_, lepus::Value()); }
  // Stashed briefly between InterceptModuleMethod and AfterInvokeMethod so
  // mocked return values reach jsb.result without re-snapshotting page JS.
  void SetMockResult(lepus::Value value) { mock_result_ = std::move(value); }
  std::optional<lepus::Value> TakeMockResult() {
    return std::exchange(mock_result_, std::nullopt);
  }

  std::function<void(InterceptCompletion)> pending_callbacks;
  // Copied data owned by this invocation and its callbacks, not JS handles.
  lepus::Value context{lepus::Value::kCreateAsUndefinedTag};
  std::weak_ptr<ModuleDelegate> delegate;
  std::unordered_map<int64_t, std::weak_ptr<ModuleCallback>> callbacks;
  bool call_dispatched = false;

 private:
  static inline std::atomic<int64_t> next_id_{1};
  uint64_t generation_ = 0;
  std::weak_ptr<Interceptor> provider_;
  int64_t id_ = 0;
  base::LynxEntityId view_ = -1;
  std::string module_;
  bool mock_only_;
  bool mocked_ = false;
  lepus::Value mock_;
  std::optional<lepus::Value> mock_result_;
};

#if !defined(LYNX_HOST_SCRIPT_STANDALONE)
void HostScriptModuleInterceptor::Register() {
  runtime::js::ModuleInterceptorRegistry::RegisterLeading(&Create);
  runtime::js::LynxModuleManager::SetMissingModuleResolver(
      &ResolveMissingModule);
}
#endif

HostScriptModuleInterceptor::Call* HostScriptModuleInterceptor::GetCall(
    ModuleCallContext* context) {
  // BeforeConvertArgs always supplies a Call, including when HSR is inactive.
  return static_cast<Call*>(context);
}

void HostScriptModuleInterceptor::ResolveMissingModule(
    const MissingNativeModuleRequest& request, Value& value) {
  if (!Interceptor::IsEnabled()) return;
  const auto view = request.view;
  auto provider =
      Interceptor::Current({Kind::kResolveModule}, Interceptor::Domain::kBTS);
  if (!provider || !Interceptor::IsViewAlive(view)) return;
  auto event = lepus::Value(lepus::Dictionary::Create());
  event.SetProperty(kModule, lepus::Value(request.name));
  event.SetProperty(kViewId, lepus::Value(std::to_string(view)));
  auto result = provider->Dispatch(Kind::kResolveModule, event);
  if (result.failed || result.subscription.expired() || !result.mock.IsTable())
    return;
  const auto& methods = result.mock.GetProperty(kMethods);
  if (!methods.IsArray() || methods.GetLength() == 0 ||
      !Interceptor::IsViewAlive(view))
    return;

  auto native =
      std::make_shared<MockOnlyNativeModule>(methods, request.delegate);
  // Reuse the engine's argument conversion and callback handling.
  auto module = request.wrap(request, native);
  Runtime& runtime = request.runtime;
  Object replay(runtime);
  for (const auto& named_method : native->GetMethodList()) {
    const auto& name = named_method.first;
    const auto property = PropNameID::forUtf8(runtime, name);
    auto method = Function::createFromHostFunction(
        runtime, property, 0,
        [module, method = LynxModule::MethodMetadata(0, name), view,
         provider = std::weak_ptr<Interceptor>(provider),
         subscription = result.subscription](Runtime& rt, const Value&,
                                             const Value* args, size_t count) {
          auto owner = provider.lock();
          const bool active = owner && owner->IsAttached() &&
                              !subscription.expired() &&
                              Interceptor::IsViewAlive(view);
          base::AutoReset<ReplayInvocation> scope(
              &current_replay, ReplayInvocation{module.get(), active});
          return module->invokeMethod(method, &rt, args, count);
        });
    if (!replay.setProperty(runtime, property, std::move(method))) return;
  }
  value = Value(std::move(replay));
}

std::shared_ptr<ModuleCallContext>
HostScriptModuleInterceptor::BeforeConvertArgs(
    const std::shared_ptr<LynxModule>& module,
    const LynxModule::MethodMetadata& method, Runtime* runtime,
    const Value* args, size_t count, std::vector<Value>& rewritten) {
  const bool mock_only = current_replay.module == module.get();
  if ((mock_only && !current_replay.active) || !Interceptor::IsEnabled())
    return std::make_shared<Call>(mock_only);
  auto provider = Interceptor::Current(kStages, Interceptor::Domain::kBTS);
  if (!provider) return std::make_shared<Call>(mock_only);
  auto view = module->GetLogContext().view_id;
  if (!Interceptor::IsViewAlive(view)) {
    for (auto kind : kStages) {
      if (provider->HasHandlers(kind)) {
        Interceptor::ReportCoverageGap(kind,
                                       "NativeModule has no registered view");
        break;
      }
    }
    return std::make_shared<Call>(mock_only);
  }
  auto owned = std::make_shared<Call>(provider, view, module->name_,
                                      method.name, mock_only);
  auto& call = *owned;

  auto handler = call.Provider(Kind::kCall);
  if (!handler || !handler->HasHandlers(Kind::kCall)) return owned;
  call.call_dispatched = true;
  // Callbacks and values that cannot be copied are shown as placeholders and
  // always keep their original value.
  auto& rt = *runtime;
  auto values = lepus::CArray::Create();
  auto callbacks = lepus::CArray::Create();
  auto opaque = lepus::CArray::Create();
  std::vector<bool> kept(count, false);
  for (size_t i = 0; i < count; ++i) {
    const bool is_callback = IsFunction(rt, args[i]);
    auto copy = is_callback ? std::nullopt : SnapshotJSValue(rt, args[i]);
    if (copy) {
      values->push_back(std::move(*copy));
      continue;
    }
    kept[i] = true;
    auto index = lepus::Value(static_cast<double>(i));
    auto placeholder = lepus::Value(lepus::Dictionary::Create());
    placeholder.SetProperty(is_callback ? kCallback : kOpaque, index);
    (is_callback ? callbacks : opaque)->push_back(index);
    values->push_back(std::move(placeholder));
  }
  auto event = call.Event();
  event.SetProperty(kArgs, lepus::Value(std::move(values)));
  event.SetProperty(kCallbackIndices, lepus::Value(std::move(callbacks)));
  event.SetProperty(kOpaqueIndices, lepus::Value(std::move(opaque)));
  auto decision = handler->Dispatch(Kind::kCall, event);
  if (decision.failed) return owned;
  auto target_method = Patched(decision, kMethod);
  if (target_method.IsString()) call.method_name = target_method.StdString();
  if (decision.patch.IsTable() && decision.patch.Contains(kContext)) {
    call.context = decision.patch.GetProperty(kContext);
  }

  auto patched = Patched(decision, kArgs);
  if (patched.IsArray()) {
    const size_t patched_len = static_cast<size_t>(patched.GetLength());
    std::vector<Value> replaced;
    replaced.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      replaced.push_back(
          kept[i] || i >= patched_len
              ? CopyValue(rt, args[i])
              : RestoreJSValue(rt,
                               patched.GetProperty(static_cast<uint32_t>(i))));
    }
    rewritten = std::move(replaced);
  }
  call.pending_callbacks = std::move(decision.pending);
  call.SetMock(std::move(decision.mock));
  return owned;
}

ModuleInterceptorResult HostScriptModuleInterceptor::InterceptModuleMethod(
    const std::shared_ptr<LynxModule>& module,
    const LynxModule::MethodMetadata& method, Runtime* rt,
    const std::shared_ptr<ModuleDelegate>& delegate, const Value* args,
    size_t count, const std::unique_ptr<pub::Value>& pub_args,
    const CallbackMap& callbacks, NativeModuleInfoCollectorPtr timing_collector,
    ModuleCallContext* context) const {
  auto* call = GetCall(context);
  if (!call) return {false, Value::null()};
  call->delegate = delegate;
  for (const auto& [index, callback] : callbacks)
    call->callbacks[index] = std::static_pointer_cast<ModuleCallback>(callback);
  if (!call->mocked()) {
    if (!call->call_dispatched) {
      if (auto provider = call->Provider(Kind::kCall);
          provider && !provider->HasHandlers(Kind::kCall) &&
          provider->IsTraceEnabled(Kind::kCall)) {
        auto values = lepus::CArray::Create();
        if (pub_args && pub_args->IsArray()) {
          pub_args->ForeachArray([&](int64_t index, const pub::Value& child) {
            if (callbacks.find(index) != callbacks.end()) {
              auto placeholder = lepus::Value(lepus::Dictionary::Create());
              placeholder.SetProperty(kCallback,
                                      lepus::Value(static_cast<double>(index)));
              values->push_back(std::move(placeholder));
            } else if (CanSnapshot(child)) {
              values->push_back(ToLepusValue(child));
            } else {
              auto placeholder = lepus::Value(lepus::Dictionary::Create());
              placeholder.SetProperty(kOpaque,
                                      lepus::Value(static_cast<double>(index)));
              values->push_back(std::move(placeholder));
            }
          });
        }
        auto event = call->Event();
        event.SetProperty(kArgs, lepus::Value(std::move(values)));
        provider->RecordPassiveTrace(Kind::kCall, event);
      }
    }
    return {false, Value::null()};
  }
  auto mock = call->TakeMock();

  struct Delivery {
    std::shared_ptr<ModuleDelegate> delegate;
    CallbackMap callbacks;
    base::LynxEntityId view;
    ~Delivery() {
      for (const auto& [index, callback] : callbacks)
        delegate->CallJSCallback(nullptr, nullptr, callback->CallbackId());
    }
    void Deliver(const lepus::Value& mock) {
      if (!Interceptor::IsViewAlive(view) || !mock.IsTable()) return;
      auto deliveries = mock.GetProperty(kCallbacks);
      for (int i = 0; deliveries.IsArray() && i < deliveries.GetLength(); ++i) {
        auto delivery = deliveries.GetProperty(i);
        if (!delivery.IsTable()) continue;
        auto index_val = delivery.GetProperty(kArgumentIndex);
        auto delivery_args = delivery.GetProperty(kArgs);
        if (!index_val.IsNumber() || !delivery_args.IsArray()) continue;
        auto index = static_cast<int64_t>(index_val.Number());
        auto entry = callbacks.find(index);
        if (entry == callbacks.end()) continue;
        auto callback = std::static_pointer_cast<ModuleCallback>(entry->second);
        callbacks.erase(entry);
        callback->SetArgs(
            std::make_unique<pub::ValueImplLepus>(std::move(delivery_args)));
        if (callback->timing_collector_) {
#if defined(LYNX_HOST_SCRIPT_STANDALONE)
          GetHostScriptEngineOps()->callback_thread_switch_start(
              callback->timing_collector_.get());
#else
          callback->timing_collector_->CallbackThreadSwitchStart();
#endif
        }
        delegate->CallJSCallback(callback, nullptr,
                                 ModuleCallback::kInvalidCallbackId, true);
      }
    }
  };
  auto delivery = std::make_shared<Delivery>();
  delivery->delegate = delegate;
  delivery->callbacks = callbacks;
  delivery->view = module->GetLogContext().view_id;
  delivery->Deliver(mock);
  auto pending = std::move(call->pending_callbacks);
  if (pending) {
    pending([delivery](InterceptResult result) {
      if (!result.failed) delivery->Deliver(result.mock);
    });
  }
  auto value = mock.Table()->GetValueOrUndefined(kReturnValue);
  call->SetMockResult(*value);
  return {true, value.IsUndefined() ? Value::undefined()
                                    : RestoreJSValue(*rt, *value)};
}

bool HostScriptModuleInterceptor::AfterInvokeMethod(Runtime* runtime,
                                                    ModuleCallContext* context,
                                                    Value& result) {
  auto* call = GetCall(context);
  if (!call) return false;
  auto mock_result = call->TakeMockResult();
  auto handler = call->Provider(Kind::kResult);
  if (!handler) return false;
  auto& rt = *runtime;
  auto copy =
      mock_result ? std::move(mock_result) : SnapshotJSValue(rt, result);
  if (!copy) return false;
  auto event = call->Event();
  event.SetProperty(kValue, std::move(*copy));
  auto decision =
      handler->DispatchForGeneration(Kind::kResult, event, call->generation());
  if (!decision.failed && decision.patch.IsTable() &&
      decision.patch.Contains(kValue)) {
    result = RestoreJSValue(rt, decision.patch.GetProperty(kValue));
    return true;
  }
  return false;
}

void HostScriptModuleInterceptor::OnInvokeMethodEnd(
    ModuleCallContext* context, const std::shared_ptr<ModuleDelegate>& delegate,
    const CallbackMap& callbacks, bool args_converted) {
  // A mock whose arguments failed to convert never reaches interception.
  // Nothing will invoke the callbacks registered before the failure.
  auto* call = GetCall(context);
  if (!call || (!call->mocked() && !call->mock_only())) return;
  call->TakeMock();
  call->TakeMockResult();
  if (args_converted) return;
  call->pending_callbacks = {};
  for (const auto& [index, callback] : callbacks) {
    delegate->CallJSCallback(nullptr, nullptr, callback->CallbackId());
  }
}

void HostScriptModuleInterceptor::WillInvokeCallback(
    ModuleCallback& callback, std::unique_ptr<pub::Value>& args) {
  auto* call = GetCall(callback.call_context().get());
  if (!call) return;
  auto handler = call->Provider(Kind::kCallback);
  if (!handler || !args->IsArray() || !CanSnapshot(*args)) return;
  auto event = call->Event();
  event.SetProperty(kArgumentIndex, lepus::Value(callback.argument_index()));
  event.SetProperty(kArgs, ToLepusValue(*args));
  auto decision = handler->DispatchForGeneration(Kind::kCallback, event,
                                                 call->generation());
  if (decision.pending) {
    auto delegate = call->delegate.lock();
    auto owned = call->callbacks[callback.argument_index()].lock();
    if (!delegate || !owned) return;
    callback.interception_pending = true;
    decision.pending([owned, delegate,
                      original = ToLepusValue(*args)](InterceptResult result) {
      if (result.cancelled) {
        delegate->CallJSCallback(nullptr, nullptr, owned->callback_id());
        return;
      }
      owned->interception_resumed = true;
      auto replacement = Patched(result, kArgs);
      owned->SetArgs(std::make_unique<pub::ValueImplLepus>(
          replacement.IsArray() ? std::move(replacement) : original));
      delegate->CallJSCallback(owned, nullptr,
                               ModuleCallback::kInvalidCallbackId, true);
    });
    return;
  }
  auto patched = Patched(decision, kArgs);
  if (patched.IsArray()) {
    args = std::make_unique<pub::ValueImplLepus>(std::move(patched));
  }
}

}  // namespace lynx::shell

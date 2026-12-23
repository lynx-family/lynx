// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/headless_native_module_bridge.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/debug/lynx_error.h"
#include "base/include/value/array.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/public/jsb/lynx_module_callback.h"
#include "core/public/jsb/lynx_native_module.h"
#include "core/public/jsb/native_module_factory.h"
#include "core/runtime/js/bindings/modules/lynx_jsi_module_callback.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/runtime/js/bindings/modules/module_delegate.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "oliver/node-lynx/native/napi_lepus_converter.h"

namespace lynx::node {

struct NativeModuleBridgeState {
  std::mutex mutex;
  std::condition_variable cv;
  napi_env env = nullptr;
  napi_ref modules_ref = nullptr;
  std::weak_ptr<runtime::js::ModuleDelegate> module_delegate;
  std::function<bool()> runs_on_node_thread;
  std::function<void(std::function<void()>)> post_to_node_thread;
};

namespace {

constexpr auto kCallTimeout = std::chrono::seconds(10);

using BridgePtr = std::shared_ptr<NativeModuleBridgeState>;
using PubValuePtr = std::unique_ptr<pub::Value>;
using InvokeResult = base::expected<PubValuePtr, std::string>;
using WeakNativeDelegate = std::weak_ptr<runtime::LynxNativeModule::Delegate>;

struct CallContext {
  BridgePtr bridge;
  std::string module_name;
  std::string method_name;
  WeakNativeDelegate delegate;
  std::string Label() const {
    return "NativeModule: " + module_name + "." + method_name;
  }
};

// Owns a BTS callback and releases its registered JS function if never invoked.
// The destructor may run on any thread, so it must not take bridge->mutex.
struct JsCallback : CallContext {
  std::shared_ptr<runtime::js::ModuleCallback> callback;
  JsCallback(CallContext ctx, std::shared_ptr<runtime::js::ModuleCallback> cb)
      : CallContext(std::move(ctx)), callback(std::move(cb)) {}
  JsCallback(const JsCallback&) = delete;
  JsCallback& operator=(const JsCallback&) = delete;
  ~JsCallback() {
    auto module_delegate = callback ? bridge->module_delegate.lock() : nullptr;
    if (module_delegate) {
      module_delegate->CallJSCallback(
          nullptr, nullptr, static_cast<int64_t>(callback->CallbackId()));
    }
  }
};

using JsCallbackMap = std::unordered_map<int64_t, std::shared_ptr<JsCallback>>;

bool GetTypedProperty(napi_env env, napi_value obj, const std::string& name,
                      napi_valuetype expected, napi_value* out) {
  napi_value key = nullptr;
  return obj &&
         napi_create_string_utf8(env, name.data(), name.size(), &key) ==
             napi_ok &&
         napi_get_property(env, obj, key, out) == napi_ok &&
         NapiIsType(env, *out, expected);
}

template <typename T>
napi_value MakeManagedFunction(napi_env env, const char* name, napi_callback cb,
                               T data) {
  auto owned = std::make_unique<T>(std::move(data));
  napi_value fn = nullptr;
  auto finalize = [](napi_env, void* raw, void*) {
    delete static_cast<T*>(raw);
  };
  if (napi_create_function(env, name, NAPI_AUTO_LENGTH, cb, owned.get(), &fn) ==
          napi_ok &&
      fn &&
      napi_add_finalizer(env, fn, owned.get(), finalize, nullptr, nullptr) ==
          napi_ok) {
    owned.release();
    return fn;
  }
  TakePendingException(env);
  return nullptr;
}

napi_value JsCallbackTrampoline(napi_env env, napi_callback_info info) {
  size_t argc = 0;
  void* raw = nullptr;
  if (napi_get_cb_info(env, info, &argc, nullptr, nullptr, &raw) != napi_ok ||
      !raw) {
    TakePendingException(env);
    return nullptr;
  }
  // Unless the callback is consumed below, ~JsCallback releases it.
  auto& data = **static_cast<std::shared_ptr<JsCallback>*>(raw);
  auto delegate = data.callback && data.bridge->modules_ref
                      ? data.delegate.lock()
                      : nullptr;
  if (!delegate) return nullptr;
  std::vector<napi_value> args(argc, nullptr);
  if (napi_get_cb_info(env, info, &argc, args.data(), nullptr, nullptr) !=
      napi_ok) {
    TakePendingException(env);
    return nullptr;
  }
  auto callback = std::move(data.callback);
  auto lepus_args = lepus::CArray::Create();
  lepus_args->reserve(argc);
  std::string error_message;
  for (napi_value arg : args) {
    lepus::Value converted;
    std::string arg_error;
    if (!ConvertNapiToLepus(env, arg, &converted, &arg_error) &&
        error_message.empty()) {
      error_message = std::move(arg_error);
    }
    lepus_args->push_back(std::move(converted));
  }
  callback->SetArgs(
      std::make_unique<pub::ValueImplLepus>(lepus::Value(lepus_args)));
  if (!error_message.empty()) {
    callback->GetErrorsRef().push_back(base::LynxError{
        error::E_NATIVE_MODULES_COMMON_RETURN_ERROR,
        data.Label() + ": " + error_message,
        "Remove cycles or reduce data nesting.", base::LynxErrorLevel::Error});
  }
  delegate->InvokeCallback(callback);
  return nullptr;
}

napi_value PromiseRejectTrampoline(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value reason_val = nullptr;
  void* raw = nullptr;
  if (napi_get_cb_info(env, info, &argc, &reason_val, nullptr, &raw) !=
          napi_ok ||
      !raw) {
    TakePendingException(env);
    return nullptr;
  }
  const auto& ctx = *static_cast<CallContext*>(raw);
  auto module_delegate = ctx.bridge->module_delegate.lock();
  if (ctx.bridge->modules_ref && module_delegate) {
    module_delegate->OnErrorOccurred(base::LynxError{
        error::E_NATIVE_MODULES_EXCEPTION,
        ctx.Label() + " rejected: " +
            ExtractErrorMessage(env, reason_val,
                                "native module promise rejected"),
        "Handle rejections inside the async NativeModule method.",
        base::LynxErrorLevel::Error});
  }
  return nullptr;
}

void ReportPromiseRejection(napi_env env, napi_value promise,
                            const CallContext& ctx) {
  napi_value then_fn = nullptr;
  napi_value undefined = nullptr;
  napi_value ignored = nullptr;
  napi_get_undefined(env, &undefined);
  if (GetTypedProperty(env, promise, "then", napi_function, &then_fn)) {
    if (napi_value on_reject = MakeManagedFunction(
            env, "nativeModulePromiseReject", PromiseRejectTrampoline, ctx)) {
      napi_value args[] = {undefined, on_reject};
      napi_call_function(env, promise, then_fn, 2, args, &ignored);
    }
  }
  TakePendingException(env);
}

// Runs on the Node thread, the only one that changes env and modules_ref.
InvokeResult CallModuleMethod(const CallContext& ctx,
                              const lepus::Value& lepus_args, size_t count,
                              const JsCallbackMap& callbacks) {
  napi_env env = ctx.bridge->env;
  napi_value modules_obj = nullptr;
  napi_value mod_obj = nullptr;
  napi_value fn = nullptr;
  if (napi_get_reference_value(env, ctx.bridge->modules_ref, &modules_obj) !=
          napi_ok ||
      !GetTypedProperty(env, modules_obj, ctx.module_name, napi_object,
                        &mod_obj) ||
      !GetTypedProperty(env, mod_obj, ctx.method_name, napi_function, &fn)) {
    TakePendingException(env);
    return base::unexpected("NativeModule method not found: " +
                            ctx.module_name + "." + ctx.method_name);
  }

  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  std::vector<napi_value> argv(count, undefined);
  const auto args = lepus_args.IsArray() ? lepus_args.Array() : nullptr;
  for (size_t i = 0; i < count; ++i) {
    std::string error;
    if (auto it = callbacks.find(static_cast<int64_t>(i));
        it != callbacks.end()) {
      argv[i] = MakeManagedFunction(env, "nativeModuleCallback",
                                    JsCallbackTrampoline, it->second);
      if (!argv[i]) return base::unexpected("Failed to create callback");
    } else if (args && i < args->size() &&
               !ConvertLepusToNapi(env, args->get(i), &argv[i], &error)) {
      return base::unexpected(std::move(error));
    }
  }

  napi_value result = nullptr;
  napi_status status =
      napi_call_function(env, mod_obj, fn, count, argv.data(), &result);
  if (status != napi_ok) {
    return base::unexpected(
        ConsumeNapiError(env, status, "native module call failed"));
  }
  bool is_promise = false;
  napi_is_promise(env, result, &is_promise);
  if (is_promise) {
    ReportPromiseRejection(env, result, ctx);
    return PubValuePtr(nullptr);
  }
  if (NapiIsType(env, result, napi_undefined)) return PubValuePtr(nullptr);
  lepus::Value lepus_result;
  std::string error;
  if (!ConvertNapiToLepus(env, result, &lepus_result, &error)) {
    return base::unexpected(std::move(error));
  }
  return PubValuePtr(
      std::make_unique<pub::ValueImplLepus>(std::move(lepus_result)));
}

class NodeLynxNativeModule final : public runtime::LynxNativeModule {
 public:
  NodeLynxNativeModule(std::string name, BridgePtr bridge,
                       const std::vector<std::string>& methods)
      : module_name_(std::move(name)), bridge_(std::move(bridge)) {
    for (const auto& method : methods) {
      methods_.emplace(method, runtime::NativeModuleMethod(method, 0));
    }
  }

  InvokeResult InvokeMethod(const std::string& method_name, PubValuePtr args,
                            size_t count,
                            const runtime::CallbackMap& callbacks) override {
    if (delegate_.expired()) return PubValuePtr(nullptr);
    CallContext ctx{bridge_, module_name_, method_name, delegate_};
    lepus::Value lepus_args =
        args ? pub::ValueUtils::ConvertValueToLepusValue(*args)
             : lepus::Value();
    JsCallbackMap js_callbacks;
    for (const auto& [index, callback] : callbacks) {
      js_callbacks.emplace(
          index, std::make_shared<JsCallback>(
                     ctx, std::static_pointer_cast<runtime::js::ModuleCallback>(
                              callback)));
    }
    // Guarded by bridge->mutex. Set once the call completes or is abandoned.
    auto result = std::make_shared<std::optional<InvokeResult>>();

    std::unique_lock<std::mutex> lock(bridge_->mutex);
    if (!bridge_->modules_ref) return PubValuePtr(nullptr);
    if (bridge_->runs_on_node_thread()) {
      return base::unexpected(
          "NativeModule cannot block Node event loop thread");
    }
    bridge_->post_to_node_thread(
        [ctx, result, count, js_callbacks, lepus_args = std::move(lepus_args)] {
          {
            std::lock_guard<std::mutex> lock(ctx.bridge->mutex);
            if (result->has_value() || !ctx.bridge->modules_ref) return;
          }
          auto value = CallModuleMethod(ctx, lepus_args, count, js_callbacks);
          {
            std::lock_guard<std::mutex> lock(ctx.bridge->mutex);
            if (!result->has_value()) result->emplace(std::move(value));
          }
          ctx.bridge->cv.notify_all();
        });
    bridge_->cv.wait_for(lock, kCallTimeout, [&] {
      return result->has_value() || !bridge_->modules_ref;
    });
    if (!result->has_value()) {
      result->emplace(
          bridge_->modules_ref
              ? InvokeResult(base::unexpected("NativeModule call timed out: " +
                                              module_name_ + "." + method_name))
              : InvokeResult(PubValuePtr(nullptr)));
    }
    return std::move(**result);
  }

 private:
  std::string module_name_;
  BridgePtr bridge_;
};

}  // namespace

BridgePtr CreateNativeModuleBridge(
    napi_env env, napi_value native_modules, napi_value module_methods,
    const std::shared_ptr<runtime::js::LynxModuleManager>& module_manager,
    std::function<bool()> runs_on_node_thread,
    std::function<void(std::function<void()>)> post_to_node_thread) {
  lepus::Value rows;
  auto delegate =
      module_manager ? module_manager->GetModuleDelegate() : nullptr;
  if (!delegate || !NapiIsType(env, native_modules, napi_object) ||
      !ConvertNapiToLepus(env, module_methods, &rows, nullptr) ||
      !rows.IsArray() || rows.Array()->size() == 0) {
    return nullptr;
  }
  auto bridge = std::make_shared<NativeModuleBridgeState>();
  if (napi_create_reference(env, native_modules, 1, &bridge->modules_ref) !=
      napi_ok) {
    return nullptr;
  }
  bridge->env = env;
  bridge->module_delegate = delegate;
  bridge->runs_on_node_thread = std::move(runs_on_node_thread);
  bridge->post_to_node_thread = std::move(post_to_node_thread);

  auto factory = std::make_unique<runtime::NativeModuleFactory>();
  for (size_t i = 0; i < rows.Array()->size(); ++i) {
    const auto& row = rows.Array()->get(i);
    if (!row.IsArray() || row.Array()->size() == 0) continue;
    std::vector<std::string> methods;
    for (size_t j = 1; j < row.Array()->size(); ++j) {
      methods.push_back(row.Array()->get(j).StdString());
    }
    const std::string name = row.Array()->get(0).StdString();
    factory->Register(name, [bridge, name, methods = std::move(methods)] {
      return std::make_shared<NodeLynxNativeModule>(name, bridge, methods);
    });
  }
  // Install once on BTS, before the view can enqueue its first template.
  delegate->RunOnJSThread(
      [module_manager, factory = std::move(factory)]() mutable {
        module_manager->SetModuleFactory(std::move(factory));
      });
  return bridge;
}

void DestroyNativeModuleBridge(const BridgePtr& bridge) {
  if (!bridge) return;
  napi_env env = nullptr;
  napi_ref modules_ref = nullptr;
  {
    std::lock_guard<std::mutex> lock(bridge->mutex);
    env = std::exchange(bridge->env, nullptr);
    modules_ref = std::exchange(bridge->modules_ref, nullptr);
    bridge->runs_on_node_thread = nullptr;
    bridge->post_to_node_thread = nullptr;
  }
  bridge->cv.notify_all();
  if (env && modules_ref) napi_delete_reference(env, modules_ref);
}

}  // namespace lynx::node

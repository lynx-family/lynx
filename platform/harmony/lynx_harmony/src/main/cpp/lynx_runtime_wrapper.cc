// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_runtime_wrapper.h"

#include <js_native_api.h>

#include <cstdint>
#include <memory>
#include <utility>

#include "base/harmony/napi_convert_helper.h"
#include "base/include/fml/message_loop.h"
#include "base/include/fml/platform/harmony/message_loop_harmony.h"
#include "base/include/platform/harmony/napi_util.h"
#include "core/renderer/data/harmony/template_data_harmony.h"
#include "core/renderer/dom/harmony/lynx_template_bundle_harmony.h"
#include "core/renderer/ui_wrapper/common/harmony/prop_bundle_harmony.h"
#include "core/resource/lynx_resource_loader_harmony.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/shell/common/platform_call_back.h"
#include "core/shell/runtime/common/module_delegate_impl.h"

namespace lynx {
namespace harmony {

namespace {

// Check napi_unwrap object, print error message if failed.
// Do not throw if failed because we have not defined the exceptions for js api.
bool CheckNapiUnwrapObject(napi_status status, void* obj, const char* message) {
  if (status != napi_ok) {
    LOGE("napi unwrap status error: " << base::NapiUtil::StatusToString(status)
                                      << ", " << message);
    return false;
  }
  if (!obj) {
    LOGE("napi unwrap object is null: " << message);
    return false;
  }
  return true;
}

}  // namespace

// NativeRuntimeFacadeHarmony
void NativeRuntimeFacadeHarmony::ReportError(const base::LynxError& error) {
  if (!runtime_wrapper_) {
    return;
  }
  base::NapiHandleScope scope(runtime_wrapper_->env_);
  std::string level_str =
      base::LynxError::GetLevelString(static_cast<int32_t>(error.error_level_));
  napi_value param[7];
  napi_create_string_utf8(runtime_wrapper_->env_, level_str.c_str(),
                          level_str.length(), &param[0]);
  napi_create_int32(runtime_wrapper_->env_, error.error_code_, &param[1]);
  napi_create_string_utf8(runtime_wrapper_->env_, error.error_message_.c_str(),
                          error.error_message_.length(), &param[2]);
  napi_create_string_utf8(runtime_wrapper_->env_, error.fix_suggestion_.c_str(),
                          error.fix_suggestion_.length(), &param[3]);
  param[4] =
      base::NapiUtil::CreateMap(runtime_wrapper_->env_, error.custom_info_);
  napi_get_boolean(runtime_wrapper_->env_, error.is_logbox_only_, &param[5]);
  napi_create_string_utf8(runtime_wrapper_->env_, error.root_cause_.c_str(),
                          error.root_cause_.length(), &param[6]);
  base::NapiUtil::AsyncInvokeJsMethod(runtime_wrapper_->env_,
                                      runtime_wrapper_->runtime_wrapper_ref_,
                                      "onErrorOccurred", 7, param);
}

void NativeRuntimeFacadeHarmony::OnModuleMethodInvoked(
    const std::string& module, const std::string& method, int32_t code) {
  if (!runtime_wrapper_) {
    return;
  }
  base::NapiHandleScope scope(runtime_wrapper_->env_);
  int argc = 3;
  napi_value param[argc];
  napi_create_string_utf8(runtime_wrapper_->env_, module.c_str(),
                          module.length(), &param[0]);
  napi_create_string_utf8(runtime_wrapper_->env_, method.c_str(),
                          method.length(), &param[1]);
  napi_create_int32(runtime_wrapper_->env_, code, &param[2]);
  base::NapiUtil::AsyncInvokeJsMethod(runtime_wrapper_->env_,
                                      runtime_wrapper_->runtime_wrapper_ref_,
                                      "onModuleMethodInvoked", argc, param);
}

void NativeRuntimeFacadeHarmony::OnEvaluateJavaScriptEnd(
    const std::string& url) {
  if (!runtime_wrapper_) {
    return;
  }
  base::NapiHandleScope scope(runtime_wrapper_->env_);
  int argc = 1;
  napi_value param[argc];
  napi_create_string_utf8(runtime_wrapper_->env_, url.c_str(), url.length(),
                          &param[0]);
  base::NapiUtil::AsyncInvokeJsMethod(runtime_wrapper_->env_,
                                      runtime_wrapper_->runtime_wrapper_ref_,
                                      "onEvaluateJavaScriptEnd", argc, param);
}

// RuntimeLifecycleListenerDelegateHarmony
RuntimeLifecycleListenerDelegateHarmony::
    RuntimeLifecycleListenerDelegateHarmony(
        const LynxRuntimeLifecycleListener& listener, void (*on_release)(void*))
    : RuntimeLifecycleListenerDelegate(
          RuntimeLifecycleListenerDelegate::DelegateType::PART),
      listener_(listener),
      on_release_(on_release) {}

RuntimeLifecycleListenerDelegateHarmony::
    ~RuntimeLifecycleListenerDelegateHarmony() {
  if (on_release_) on_release_(listener_.user_data);
}

void RuntimeLifecycleListenerDelegateHarmony::OnRuntimeAttach(
    void* env_ptr, const char* runtime_type) {
  if (detached_ || !listener_.on_runtime_attach) return;
  void* platform_loop = nullptr;
  auto& loop_impl = fml::MessageLoop::GetCurrent().GetLoopImpl();
  if (loop_impl) {
    platform_loop = static_cast<fml::MessageLoopHarmony*>(loop_impl.get())
                        ->GetPlatformLoop();
  }
  listener_.on_runtime_attach(listener_.user_data, env_ptr, runtime_type,
                              platform_loop);
}

void RuntimeLifecycleListenerDelegateHarmony::OnRuntimeDetach() {
  if (detached_) return;
  detached_ = true;
  if (listener_.on_runtime_detach) {
    listener_.on_runtime_detach(listener_.user_data);
  }
}

// LynxRuntimeWrapper
LynxRuntimeWrapper::LynxRuntimeWrapper(
    napi_env env, napi_value js_this,
    const std::shared_ptr<LynxResourceLoaderHarmony>& resource_loader,
    std::string group_id, std::string js_group_thread_name, bool use_quickjs,
    bool enable_js_group_thread, std::vector<std::string> preload_js_paths,
    bool enable_bytecode, std::string bytecode_source_url,
    std::unique_ptr<ModuleFactoryHarmony> module_factory,
    lepus::Value global_props, bool enable_new_share_group, bool debuggable)
    : env_(env), resource_loader_(resource_loader) {
  napi_create_reference(env, js_this, 0, &runtime_wrapper_ref_);

  const std::string group_name =
      enable_js_group_thread ? js_group_thread_name : "";
  auto native_facade_runtime =
      std::make_unique<NativeRuntimeFacadeHarmony>(this);
  auto bundle_creator = std::make_shared<tasm::PropBundleCreatorHarmony>();

  napi_value param[1];
  param[0] =
      base::NapiUtil::CreatePtrArray(env, reinterpret_cast<uintptr_t>(this));
  base::NapiUtil::InvokeJsMethod(env_, runtime_wrapper_ref_, "createDevTool", 1,
                                 param, nullptr);
  std::shared_ptr<lynx::runtime::js::InspectorRuntimeObserverNG>
      inspector_observer;
  if (inspector_owner_ != nullptr) {
    inspector_observer =
        inspector_owner_->OnBackgroundRuntimeCreated(group_name);
  }

  // Keep the standalone runtime's module manager alive through runtime init,
  // but expose it to attach-time callers only as a weak reference.
  auto module_manager = std::make_shared<runtime::js::LynxModuleManager>();
  module_manager_ = module_manager;
  module_manager->SetModuleFactory(std::move(module_factory));

  auto on_runtime_actor_created = [this, module_manager](auto& actor,
                                                         auto& facade_actor) {
    module_manager->initBindingPtr(
        module_manager,
        std::make_shared<shell::ModuleDelegateImpl>(actor, facade_actor));
    runtime_proxy_ =
        std::make_shared<shell::LynxBTSRuntimeProxyImpl>(actor, true);
    module_manager->runtime_proxy = runtime_proxy_;
  };
  std::shared_ptr<lynx::tasm::WhiteBoard> white_board = nullptr;

  auto runtime_flags = shell::CalcRuntimeFlags(
      false, use_quickjs, false, enable_bytecode, enable_new_share_group);

  runtime_standalone_ =
      lynx::shell::BTSRuntimeStandalone::InitRuntimeStandalone(
          group_name, group_id, std::move(native_facade_runtime),
          std::move(inspector_observer), resource_loader, module_manager,
          bundle_creator, white_board, on_runtime_actor_created,
          std::move(preload_js_paths), bytecode_source_url, runtime_flags,
          &global_props, debuggable);
}

LynxRuntimeWrapper::~LynxRuntimeWrapper() { DestroyRuntime(); }

void LynxRuntimeWrapper::DestroyRuntime() {
  if (destroyed_) return;
  for (auto& it : session_storage_callback_refs_) {
    napi_delete_reference(env_, it.second);
  }
  session_storage_callback_refs_.clear();
  if (is_attached_) return;
  destroyed_ = true;
  runtime_standalone_->DestroyRuntime();
}

void LynxRuntimeWrapper::SetAttached(bool is_attached) {
  is_attached_ = is_attached;
}

void LynxRuntimeWrapper::AddLifecycleListener(
    std::unique_ptr<runtime::RuntimeLifecycleListenerDelegate> delegate) {
  if (!delegate) {
    LOGE("AddLifecycleListener failed: delegate is null");
    return;
  }
  if (delegate->Type() !=
      runtime::RuntimeLifecycleListenerDelegate::DelegateType::PART) {
    LOGE("AddLifecycleListener failed: only PART delegate is supported");
    return;
  }
  if (!runtime_proxy_) {
    LOGE("AddLifecycleListener failed: runtime proxy is null");
    return;
  }
  runtime_proxy_->AddLifecycleListener(std::move(delegate));
}

napi_value LynxRuntimeWrapper::Init(napi_env env, napi_value exports) {
#define DECLARE_NAPI_FUNCTION(name, func) \
  {(name), nullptr, (func), nullptr, nullptr, nullptr, napi_default, nullptr}
  napi_property_descriptor properties[] = {
      DECLARE_NAPI_FUNCTION("nativeCreate", NativeCreate),
      DECLARE_NAPI_FUNCTION("nativeEvaluateScript", NativeEvaluateScript),
      DECLARE_NAPI_FUNCTION("nativeDestroy", NativeDestroy),
      DECLARE_NAPI_FUNCTION("nativeEvaluateBundleScript",
                            NativeEvaluateTemplateBundle),
      DECLARE_NAPI_FUNCTION("nativeTransitionToFullRuntime",
                            NativeTransitionToFullRuntime),
      DECLARE_NAPI_FUNCTION("nativeCallJSFunction", NativeCallJSFunction),
      DECLARE_NAPI_FUNCTION("nativeSetSessionStorageItem",
                            NativeSetSessionStorageItem),
      DECLARE_NAPI_FUNCTION("nativeGetSessionStorageItem",
                            NativeGetSessionStorageItem),
      DECLARE_NAPI_FUNCTION("nativeSubscribeSessionStorage",
                            NativeSubscribeSessionStorage),
      DECLARE_NAPI_FUNCTION("nativeUnsubscribeSessionStorage",
                            NativeUnsubscribeSessionStorage),
  };
#undef DECLARE_NAPI_FUNCTION
  napi_value cons;
  std::string class_name = "LynxRuntimeWrapper";
  napi_define_class(env, class_name.c_str(), NAPI_AUTO_LENGTH, New, nullptr,
                    sizeof(properties) / sizeof(properties[0]), properties,
                    &cons);

  napi_set_named_property(env, exports, class_name.c_str(), cons);

  return exports;
}

napi_value LynxRuntimeWrapper::New(napi_env env, napi_callback_info info) {
  napi_value js_this;
  napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
  return js_this;
}

napi_value LynxRuntimeWrapper::NativeCreate(napi_env env,
                                            napi_callback_info info) {
  napi_value js_this;
  size_t argc = 16;
  napi_value args[16] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  // providers
  auto resource_loader =
      std::make_shared<LynxResourceLoaderHarmony>(env, args[0]);
  resource_loader->SetUITaskRunner(base::UIThread::GetRunner());

  // runtime options
  // js group
  std::string group_id = base::NapiUtil::ConvertToString(env, args[1]);
  std::string js_group_thread_name =
      base::NapiUtil::ConvertToString(env, args[2]);
  bool use_quickjs;
  napi_get_value_bool(env, args[3], &use_quickjs);
  bool enable_js_group_thread;
  napi_get_value_bool(env, args[4], &enable_js_group_thread);
  std::vector<std::string> preload_js_paths;
  base::NapiUtil::ConvertToArrayString(env, args[5], preload_js_paths);

  // bytecode
  bool enable_bytecode = false;
  napi_get_value_bool(env, args[6], &enable_bytecode);
  std::string bytecode_source_url =
      base::NapiUtil::ConvertToString(env, args[7]);

  // module
  static constexpr uint32_t kArgsSize = 5;
  napi_value module_args[kArgsSize];
  base::NapiUtil::ConvertToArray(env, args[8], module_args, kArgsSize);
  napi_value sendable_module_args[kArgsSize];
  base::NapiUtil::ConvertToArray(env, args[9], sendable_module_args, kArgsSize);
  auto module_factory = std::make_unique<ModuleFactoryHarmony>(
      env, module_args, sendable_module_args);

  lepus::Value preset_data;
  if (argc > 12 && args[11] != nullptr) {
    preset_data = tasm::TemplateDataHarmony::GenerateLepusValue(env, args[11]);
    if (!preset_data.IsNil()) {
      bool read_only = false;
      napi_valuetype read_only_type;
      if (args[12] != nullptr &&
          napi_typeof(env, args[12], &read_only_type) == napi_ok &&
          read_only_type == napi_boolean) {
        napi_get_value_bool(env, args[12], &read_only);
      }
      if (!read_only) {
        preset_data = lepus::Value::Clone(preset_data);
      }
    }
  }

  lepus_value global_props =
      tasm::TemplateDataHarmony::GenerateLepusValue(env, args[13]);

  bool enable_new_share_group = false;
  if (argc > 14) {
    napi_get_value_bool(env, args[14], &enable_new_share_group);
  }

  bool debuggable = false;
  if (argc > 15) {
    napi_get_value_bool(env, args[15], &debuggable);
  }

  // LynxTemplateRenderer
  LynxRuntimeWrapper* wrapper = new LynxRuntimeWrapper(
      env, js_this, resource_loader, std::move(group_id),
      std::move(js_group_thread_name), use_quickjs, enable_js_group_thread,
      std::move(preload_js_paths), enable_bytecode,
      std::move(bytecode_source_url), std::move(module_factory),
      std::move(global_props), enable_new_share_group, debuggable);

  static auto finalizer = [](napi_env env, void* data, void* hint) {
    if (data != nullptr) {
      auto* wrapper = static_cast<LynxRuntimeWrapper*>(data);
      delete wrapper;
    }
  };

  napi_status status =
      napi_wrap(env, js_this, wrapper, finalizer, nullptr, nullptr);

  NAPI_THROW_IF_FAILED_NULL(env, status,
                            "NativeCreate failed due to napi_wrap failed!");
  if (!preset_data.IsNil()) {
    wrapper->RuntimeStandalone().SetPresetData(std::move(preset_data));
  }
  napi_value wrapper_ptr = nullptr;
  napi_create_bigint_uint64(env, reinterpret_cast<uintptr_t>(wrapper),
                            &wrapper_ptr);
  return wrapper_ptr;
}

napi_value LynxRuntimeWrapper::NativeEvaluateScript(napi_env env,
                                                    napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeEvaluateScript failed")) {
    return nullptr;
  }
  std::string url = base::NapiUtil::ConvertToString(env, args[0]);
  std::string sources = base::NapiUtil::ConvertToString(env, args[1]);
  if (obj->inspector_owner_) {
    obj->inspector_owner_->OnLoaded(url);
  }
  obj->RuntimeStandalone().EvaluateScript(std::move(url), std::move(sources));
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeDestroy(napi_env env,
                                             napi_callback_info info) {
  napi_value self;
  napi_get_cb_info(env, info, nullptr, nullptr, &self, nullptr);
  LynxRuntimeWrapper* wrapper = nullptr;
  napi_unwrap(env, self, reinterpret_cast<void**>(&wrapper));
  if (!wrapper) return nullptr;
  if (wrapper->is_attached_) {
    napi_throw_error(env, "INVALID_STATE",
                     "Cannot destroy an attached runtime");
    return nullptr;
  }
  // Release the runtime explicitly; the platform owns the wrapped allocation
  // until finalization. Removing a wrap may itself invoke its finalizer.
  wrapper->DestroyRuntime();
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeEvaluateTemplateBundle(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "NativeEvaluateTemplateBundle failed")) {
    return nullptr;
  }
  std::string url = base::NapiUtil::ConvertToString(env, args[0]);
  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, args[1], reinterpret_cast<void**>(&bundle));
  if (bundle == nullptr) {
    LOGE("get template bundle nullptr");
    return nullptr;
  }
  std::string js_file = base::NapiUtil::ConvertToString(env, args[2]);
  if (obj->inspector_owner_) {
    obj->inspector_owner_->OnLoaded(url);
  }
  obj->RuntimeStandalone().EvaluateScript(
      std::move(url), &(bundle->GetBundle()), std::move(js_file));
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeTransitionToFullRuntime(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  LynxRuntimeWrapper* wrapper = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&wrapper));
  if (!CheckNapiUnwrapObject(status, wrapper,
                             "NativeTransitionToFullRuntime failed")) {
    return nullptr;
  }
  wrapper->RuntimeStandalone().TransitionToFullRuntime();
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeCallJSFunction(napi_env env,
                                                    napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string module_id = base::NapiUtil::ConvertToShortString(env, args[0]);
  std::string method = base::NapiUtil::ConvertToShortString(env, args[1]);

  auto lepus_value = base::NapiConvertHelper::ConvertToLepusValue(env, args[2]);
  auto params = std::make_unique<pub::ValueImplLepus>(std::move(lepus_value));

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "CallJSFunction failed")) {
    return nullptr;
  }
  obj->runtime_proxy_->CallJSFunction(module_id, method, std::move(params));
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeSetSessionStorageItem(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "NativeSetSessionStorageItem failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    return nullptr;
  }
  napi_value undefined_value = nullptr;
  napi_get_undefined(env, &undefined_value);
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[1], undefined_value, undefined_value);
  if (!template_data) {
    return nullptr;
  }
  obj->RuntimeStandalone().SetSessionStorageItem(std::move(key), template_data);
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeGetSessionStorageItem(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "NativeGetSessionStorageItem failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    return nullptr;
  }
  napi_valuetype callback_type;
  napi_typeof(env, args[1], &callback_type);
  if (callback_type != napi_function) {
    return nullptr;
  }

  napi_ref callback_ref = nullptr;
  napi_create_reference(env, args[1], 1, &callback_ref);
  auto callback = std::make_unique<shell::PlatformCallBack>(
      [env, callback_ref](const lepus::Value& value) {
        base::NapiHandleScope scope(env);
        napi_value callback_fn = nullptr;
        napi_get_reference_value(env, callback_ref, &callback_fn);
        if (callback_fn == nullptr) {
          napi_delete_reference(env, callback_ref);
          return;
        }
        napi_value js_this = nullptr;
        napi_get_undefined(env, &js_this);
        napi_value arg = base::NapiConvertHelper::CreateNapiValue(env, value);
        napi_call_function(env, js_this, callback_fn, 1, &arg, nullptr);
        napi_delete_reference(env, callback_ref);
      });
  obj->RuntimeStandalone().GetSessionStorageItem(std::move(key),
                                                 std::move(callback));
  return nullptr;
}

napi_value LynxRuntimeWrapper::NativeSubscribeSessionStorage(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "NativeSubscribeSessionStorage failed")) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  napi_valuetype callback_type;
  napi_typeof(env, args[1], &callback_type);
  if (callback_type != napi_function) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  napi_ref callback_ref = nullptr;
  napi_create_reference(env, args[1], 1, &callback_ref);
  auto callback = std::make_unique<shell::PlatformCallBack>(
      [env, callback_ref](const lepus::Value& value) {
        base::NapiHandleScope scope(env);
        napi_value callback_fn = nullptr;
        napi_get_reference_value(env, callback_ref, &callback_fn);
        if (callback_fn == nullptr) {
          return;
        }
        napi_value js_this = nullptr;
        napi_get_undefined(env, &js_this);
        napi_value arg = base::NapiConvertHelper::CreateNapiValue(env, value);
        napi_call_function(env, js_this, callback_fn, 1, &arg, nullptr);
      });
  int32_t callback_id = obj->RuntimeStandalone().SubscribeSessionStorage(
      std::move(key), std::move(callback));
  if (callback_id < 0) {
    napi_delete_reference(env, callback_ref);
  } else {
    obj->session_storage_callback_refs_[callback_id] = callback_ref;
  }
  napi_value listener_id;
  napi_create_int32(env, callback_id, &listener_id);
  return listener_id;
}

napi_value LynxRuntimeWrapper::NativeUnsubscribeSessionStorage(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxRuntimeWrapper* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "NativeUnsubscribeSessionStorage failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[1]);
  if (key.empty() || callback_id < 0) {
    return nullptr;
  }
  obj->RuntimeStandalone().UnSubscribeSessionStorage(std::move(key),
                                                     callback_id);
  auto it = obj->session_storage_callback_refs_.find(callback_id);
  if (it != obj->session_storage_callback_refs_.end()) {
    napi_delete_reference(env, it->second);
    obj->session_storage_callback_refs_.erase(it);
  }
  return nullptr;
}

}  // namespace harmony
}  // namespace lynx

extern "C" LYNX_RUNTIME_C_API void LynxRuntimeWrapperAddLifecycleListener(
    uint64_t wrapper, LynxRuntimeLifecycleListener* listener) {
  if (!wrapper) {
    LOGE("LynxRuntimeWrapperAddLifecycleListener failed: wrapper is null");
    return;
  }
  if (!listener) {
    LOGE("LynxRuntimeWrapperAddLifecycleListener failed: listener is null");
    return;
  }
  if (listener->size != static_cast<int32_t>(sizeof(*listener))) {
    LOGE("LynxRuntimeWrapperAddLifecycleListener failed: listener size "
         << listener->size << " does not match ABI size " << sizeof(*listener));
    return;
  }
  reinterpret_cast<lynx::harmony::LynxRuntimeWrapper*>(wrapper)
      ->AddLifecycleListener(
          std::make_unique<
              lynx::harmony::RuntimeLifecycleListenerDelegateHarmony>(
              *listener));
}

extern "C" LYNX_RUNTIME_C_API int32_t
LynxRuntimeWrapperAddOwnedLifecycleListener(
    uint64_t wrapper, const LynxRuntimeLifecycleListener* listener,
    void (*on_release)(void*)) {
  if (!wrapper || !listener || !on_release ||
      listener->size != static_cast<int32_t>(sizeof(*listener))) {
    return 0;
  }
  auto* runtime = reinterpret_cast<lynx::harmony::LynxRuntimeWrapper*>(wrapper);
  if (!runtime->GetRuntimeProxy()) return 0;
  runtime->AddLifecycleListener(
      std::make_unique<lynx::harmony::RuntimeLifecycleListenerDelegateHarmony>(
          *listener, on_release));
  return 1;
}

// Copyright 2017 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_RUNTIME_BTS_BTS_RUNTIME_H_
#define CORE_SHELL_RUNTIME_BTS_BTS_RUNTIME_H_

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/debug/lynx_assert.h"
#include "base/include/debug/lynx_error.h"
#include "base/include/log/log_context.h"
#include "base/include/vector.h"
#include "core/base/memory/unsafe_owning_ptr.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/public/jsb/native_module_factory.h"
#include "core/public/page_options.h"
#include "core/public/prop_bundle.h"
#include "core/runtime/js/bindings/api_call_back.h"
#include "core/runtime/js/bindings/js_app.h"
#include "core/runtime/js/bindings/modules/lynx_jsi_module_callback.h"
#include "core/runtime/js/bindings/modules/lynx_module_timing.h"
#include "core/runtime/js/js_bundle.h"
#include "core/runtime/js/js_bundle_holder.h"
#include "core/runtime/js/js_executor.h"
#include "core/runtime/js/lynx_api_handler.h"
#include "core/runtime/js/runtime_lifecycle_listener_delegate.h"
#include "core/runtime/js/runtime_lifecycle_observer_impl.h"
#include "core/runtime/js/template_delegate.h"
#include "core/runtime/lepus/lepus_global.h"
#include "core/shell/lynx_actor_specialization.h"
#include "core/template_bundle/template_codec/ttml_constant.h"
#include "third_party/rapidjson/document.h"

namespace lynx {
namespace runtime {
namespace js {
class NapiEnvironment;
}  // namespace js
}  // namespace runtime

/*
 * now only run on js thread
 */
namespace shell {

enum LynxRuntimeFlags : uint32_t {
  INIT = 0,
  ENABLE_USER_BYTECODE = 1 << 0,
  ENABLE_JS_GROUP_THREAD = 1 << 1,
  FORCE_RELOAD_CORE_JS = 1 << 2,
  FORCE_USE_LIGHT_WEIGHT_JS_ENGINE = 1 << 3,
  PENDING_CORE_JS_LOAD = 1 << 4,
  PENDING_JS_TASK = 1 << 5,
  // Use the new "shared Isolate/VM + per-page isolated Context" scheme.
  ENABLE_NEW_SHARE_GROUP = 1 << 6,
};

void SetRuntimeFlags(uint32_t& flags, bool enable, LynxRuntimeFlags flag);
uint32_t CalcRuntimeFlags(bool force_reload_js_core, bool use_quickjs_engine,
                          bool pending_js_task, bool enable_user_bytecode,
                          bool enable_new_share_group = false,
                          bool* enable_js_group_thread = nullptr,
                          bool* pending_core_js_load = nullptr);

class BTSRuntime final {
 public:
  BTSRuntime(const std::string& group_id,
             const base::LogContext& initial_context, int32_t instance_id,
             std::unique_ptr<runtime::TemplateDelegate> delegate,
             const std::string& bytecode_source_url, uint32_t runtime_flags,
             const tasm::PageOptions& page_options);
  ~BTSRuntime();
  BTSRuntime(const BTSRuntime&) = delete;
  BTSRuntime& operator=(const BTSRuntime&) = delete;

  // now can ensure Init the first task for LynxRuntime
  void Init(const std::shared_ptr<lynx::pub::LynxNativeModuleManager>&
                native_module_manager,
            const std::shared_ptr<runtime::js::InspectorRuntimeObserverNG>&
                runtime_observer,
            std::vector<std::string> preload_js_paths);

  void CallJSCallback(
      const std::shared_ptr<runtime::js::ModuleCallback>& callback,
      int64_t id_to_delete);
  void CallJSApiCallback(runtime::js::ApiCallBack callback);
  void CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                  const lepus::Value& value,
                                  bool persist = false);
  void CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                  runtime::js::Value value);
  void EraseJSApiCallback(runtime::js::ApiCallBack callback);
  int64_t RegisterJSCallbackFunction(runtime::js::Function func);

  void CallJSFunction(const std::string& module_id,
                      const std::string& method_id,
                      const lepus::Value& arguments);

  void DeliverIntersectionObservers(
      tasm::IntersectionObserverNotifications notifications);
  void ResetPlatformIntersectionObservers();
  void CallIntersectionObserver(int32_t observer_id, int32_t callback_id,
                                runtime::js::Value data);

  void CallFunction(const std::string& module_id, const std::string& method_id,
                    const runtime::js::Array& arguments);
  void FlushJSBTiming(runtime::js::NativeModuleInfo timing);
  void SendSsrGlobalEvent(const std::string& name, const lepus::Value& info);
  void OnJSSourcePrepared(
      tasm::TasmRuntimeBundle bundle, const lepus::Value& global_props,
      const std::string& page_name, tasm::PackageInstanceDSL dsl,
      tasm::PackageInstanceBundleModuleMode bundle_module_mode,
      const std::string& url,
      const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
      uint64_t trace_flow_id);
  void OnGlobalPropsUpdated(const lepus::Value& props);

  void Call(base::closure func);
  void OnAppReload(
      tasm::TemplateData data,
      const std::shared_ptr<tasm::PipelineOptions>& pipeline_options);
  void EvaluateScript(const std::string& url, std::string script,
                      runtime::js::ApiCallBack callback);
  void EvaluateScriptStandalone(
      std::string url, runtime::js::JsContent script,
      std::shared_ptr<const runtime::js::JsBundle> bundle,
      tasm::PackageInstanceDSL runtime_type, uint64_t trace_flow_id);

  void OnScriptLoaded(const std::string& url, std::string script,
                      std::string err_msg, runtime::js::ApiCallBack callback);

  void NotifyJSUpdatePageData(uint64_t trace_flow_id);
  void NotifyJSUpdateCardConfigData();

  void OnJSIException(const runtime::js::JSIException& exception);

  void OnErrorOccurred(base::LynxError error) {
    delegate_->OnErrorOccurred(std::move(error));
  }

  void OnModuleMethodInvoked(const std::string& module,
                             const std::string& method, int32_t error_code);

  base::UnsafeWeakPtr<runtime::js::Runtime> GetJSRuntimeWeak();
  int64_t GetRuntimeId() const { return instance_id_; }

  void SetLogContext(const base::LogContext& context);
  const base::LogContext& GetLogContext() const { return log_context_; }

  std::unique_ptr<runtime::js::Buffer> TakeHeapSnapshot(bool page_only,
                                                        const char*& error);

#if ENABLE_NAPI_BINDING
  runtime::js::NapiEnvironment* GetNapiEnvironment() const {
    return napi_environment_.get();
  }
#endif

  void SetRecordId(int64_t record_id) { record_id_ = record_id; }

  void I18nResourceChanged(const std::string& msg);

  std::shared_ptr<runtime::IVSyncObserver> GetVSyncObserver() {
    return delegate_->GetVSyncObserver();
  }

  void AddLifecycleListener(
      std::unique_ptr<runtime::RuntimeLifecycleListenerDelegate> listener);

  void SetEnableBytecode(bool enable, const std::string& bytecode_source_url);

  void SetMonitoringGroupLabel(std::string monitoring_group_label);
  void SetPageOptions(const tasm::PageOptions& page_options);
  const tasm::PageOptions& GetPageOptions() { return page_options_; }

  // Pause or resume timers, microtasks, and requestAnimationFrame of the
  // background thread.
  void SetPaused(bool paused);

  void OnReceiveMessageEvent(fml::RefPtr<runtime::MessageEvent> event);

  void OnSetPresetData(lepus::Value data);
  void OnComponentDecoded(tasm::TasmRuntimeBundle bundle);
  void OnCardConfigDataChanged(const lepus::Value& data);

  // Don't store this raw ptr
  // Used in LynxShell::AttachRuntime only
  runtime::TemplateDelegate* GetDelegate() { return delegate_.get(); }

  bool IsRuntimeReady() { return state_ == State::kRuntimeReady; }

  void SetJsBundleHolder(
      const std::weak_ptr<runtime::js::JsBundleHolder>& weak_js_bundle_holder);

  void TransitionToFullRuntime();

  void AddModuleFactory(
      std::unique_ptr<runtime::NativeModuleFactory> native_factory);

  void OnRuntimeActorCreate();

  void TriggerVmGC() {
    if (js_executor_) {
      js_executor_->TriggerVmGC();
    }
  }

  const std::string& GetGroupId() const { return group_id_; }

  lynx::runtime::js::JSExecutor* GetJSExecutor() const {
    return js_executor_.get();
  }

#if ENABLE_NAPI_BINDING
  void NotifyRuntimeReady(void* env, void* lynx);
#endif

 private:
  enum class State {
    kNotStarted,       // only LynxRuntime created
    kJsCoreLoaded,     // js core is loaded
    kRuntimeReady,     // js runtime is ready
    kDestroying,       // js runtime is destroying
    KPending,          // js instance changed
    kSsrRuntimeReady,  // SSR scripts is evaluated, this state will not exist
                       // when CSR.
  };

  enum class JsAppLoadState {
    kNotLoaded,
    kLoadedByJsPrepare,
    kLoadedByParallelEval,
  };

  void DestroyAppAndNapi();
  void Destroy();
  void ReadPreloadJSSource(
      std::vector<std::string> preload_js_paths,
      std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>&
          ret);
  void ReadCoreJS(
      std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>&
          ret);
  void InitExecutor(bool is_full_runtime,
                    std::vector<std::string> preload_js_paths);
  void UpdateState(State state);
  void OnRuntimeReady();
  void OnSsrRuntimeReady();
  void TryLoadSsrScript(const std::string& ssr_script);
  void OnJsCoreLoaded();
  void ProcessGlobalEventForSsr(const std::string& name,
                                const lepus::Value& info);

  void AddEventListeners();

  // return true means abort message dispatch.
  bool OnReceiveMessageEventForSSR(const runtime::MessageEvent& event);
  void QueueOrExecTask(base::closure&& task);
  void QueueOrExecAppTask(base::closure&& task);

#if ENABLE_NAPI_BINDING
  void PrepareNapiEnvironment();
  void PrepareRestrictedNapiEnvironment();
  void RegisterNapiModules();
#endif

  static int64_t GenerateRuntimeId();

  base::LogContext log_context_;
  std::string monitoring_group_label_;
  const std::string group_id_;
  const int32_t instance_id_;
  const std::unique_ptr<runtime::TemplateDelegate> delegate_;
  std::unique_ptr<lynx::runtime::js::JSExecutor> js_executor_;
  base::UnsafeOwningPtr<runtime::js::App> app_;
#if ENABLE_NAPI_BINDING
  std::unique_ptr<runtime::js::NapiEnvironment> napi_environment_;
  std::unique_ptr<runtime::js::NapiEnvironment> napi_restricted_environment_;
#else
  std::unique_ptr<bool> napi_environment_placeholder_;
#endif

  int64_t record_id_ = 0;

  // Once the dynamic delivery of core.js is complete, lynx_thread_local should
  // be reset.
  static thread_local std::string* js_core_source_;

  State state_ = State::kNotStarted;

  // store tasks will run after runtime ready
  std::vector<base::closure> cached_tasks_;
  std::vector<base::closure> js_core_state_tasks_;

  std::vector<base::closure> ssr_global_event_cached_tasks_;

  std::unordered_map<int64_t, runtime::js::ModuleCallbackFunctionHolder>
      callbacks_;
  int64_t callback_id_index_ = 0;
  std::string bytecode_source_url_;
  uint32_t runtime_flags_;
  std::unique_ptr<runtime::RuntimeLifecycleObserverImpl> lifecycle_observer_;
  tasm::PageOptions page_options_;
  bool paused_{false};
  JsAppLoadState js_app_load_state_ = JsAppLoadState::kNotLoaded;
  lepus::Value init_global_props_;
  base::InlineVector<std::unique_ptr<runtime::NativeModuleFactory>, 4>
      cached_native_factories_;
  std::string template_url_;
  std::shared_ptr<runtime::js::JSRuntimeDelegate> runtime_delegate_;
#if OS_IOS
  std::shared_ptr<bool> is_running_foreground_;
#endif  // OS_IOS
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_RUNTIME_BTS_BTS_RUNTIME_H_

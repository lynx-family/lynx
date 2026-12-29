// Copyright 2017 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_JS_BINDINGS_JS_APP_H_
#define CORE_RUNTIME_JS_BINDINGS_JS_APP_H_

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/log/logging.h"
#include "core/base/memory/unsafe_owning_ptr.h"
#include "core/public/page_options.h"
#include "core/renderer/data/template_data.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/renderer/template_entry.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/resource/lazy_bundle/bundle_resource_info.h"
#include "core/runtime/common/bindings/resource/response_promise.h"
#include "core/runtime/common/js_call_native_frequency_monitor.h"
#include "core/runtime/common/js_error_reporter.h"
#include "core/runtime/js/bindings/api_call_back.h"
#include "core/runtime/js/bindings/event/context_proxy_in_js.h"
#include "core/runtime/js/bindings/js_intersection_observer_manager.h"
#include "core/runtime/js/bindings/js_task_adapter.h"
#include "core/runtime/js/js_bundle_holder.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/js/jsi_object_wrapper.h"
#include "core/runtime/js/lynx_api_handler.h"
#include "core/runtime/js/template_delegate.h"
#include "core/services/fluency/fluency_tracer.h"
#include "core/template_bundle/template_codec/ttml_constant.h"
#include "third_party/rapidjson/document.h"

namespace lynx {

namespace runtime {
class LynxApiHandler;
class AnimationFrameTaskHandler;
}  // namespace runtime
namespace runtime {
namespace js {
class Runtime;
class App;
class LynxProxy;
class NativeModuleRecordObserver;

// now this do nothing!
class AppProxy : public HostObject {
 public:
  AppProxy(base::UnsafeWeakPtr<Runtime> rt, base::UnsafeWeakPtr<App> app)
      : rt_(std::move(rt)), native_app_(std::move(app)) {}
  ~AppProxy() { LOGI("LYNX ~AppProxy destroy"); }

  virtual Value get(Runtime*, const PropNameID& name) override;
  virtual void set(Runtime*, const PropNameID& name,
                   const Value& value) override;
  virtual std::vector<PropNameID> getPropertyNames(Runtime& rt) override;
  enum AnimationOperation : int32_t { START = 0, PLAY, PAUSE, CANCEL, FINISH };

 protected:
  base::UnsafeWeakPtr<Runtime> rt_;
  base::UnsafeWeakPtr<App> native_app_;
};

class App {
 public:
  static base::UnsafeOwningPtr<App> Create(
      int64_t rt_id, base::UnsafeWeakPtr<Runtime> rt,
      runtime::TemplateDelegate* delegate,
      std::shared_ptr<JSRuntimeDelegate> runtime_delegate,
      Object nativeModuleProxy,
      std::unique_ptr<lynx::runtime::LynxApiHandler> api_handler,
      const std::string& group_id, const tasm::PageOptions& page_options) {
    auto app = base::UnsafeOwningPtr<App>(
        new App(rt_id, std::move(rt), delegate, runtime_delegate,
                std::move(nativeModuleProxy), std::move(api_handler), group_id,
                page_options));
    // Expose a weak self-reference so App internals can hand out observers
    // without relying on enable_shared_from_this.
    app->weak_self_ = app.GetWeakPtr();
    app->Init();
    return app;
  }

  base::UnsafeWeakPtr<App> GetWeakPtr() const { return weak_self_; }

  const base::LogContext& GetLogContext() const {
    return delegate_->GetLogContext();
  }

  ~App() {
    DCHECK(destroyed_)
        << "App::Destroy() must be called before App destruction";
  }
  void Destroy();
  void CallDestroyLifetimeFun();

  void SetJsAppObj(Object&& obj);
  std::string GetAppGUID() { return app_guid_; }

  const std::string& GetPageUrl() const { return url_; }

  // load the app
  void LoadApp(tasm::TasmRuntimeBundle bundle, const lepus::Value& global_props,
               tasm::PackageInstanceDSL dsl,
               tasm::PackageInstanceBundleModuleMode bundle_module_mode,
               const std::string& url, uint64_t trace_flow_id);

  void QueryComponent(const std::string& url, ApiCallBack callback,
                      const std::vector<std::string>& ids);

  void AddFont(const lepus::Value& font, ApiCallBack callback);

  // evaluate script from client
  void EvaluateScript(const std::string& url, std::string script,
                      ApiCallBack callback);

  // native call to js
  void OnAppReload(tasm::TemplateData init_data);
  void ResetPlatformIntersectionObservers();
  void UpdateIntersectionObserver(Runtime& rt, const Value* args, size_t count);
  void DeliverIntersectionObserver(
      tasm::IntersectionObserverNotification notification);
  void NotifyUpdatePageData(uint64_t trace_flow_id);
  void NotifyUpdateCardConfigData();
  void CallFunction(const std::string& module_id, const std::string& method_id,
                    const Array& arguments);
  void SendSsrGlobalEvent(const std::string& name,
                          const lepus::Value& arguments);
  void LoadSsrScript(const std::string& script);
  void SetupSsrJsEnv();
  void InvokeApiCallBack(ApiCallBack id);
  void InvokeApiCallBackWithValue(ApiCallBack id, const lepus::Value& value,
                                  bool persist = false);
  void InvokeApiCallBackWithValue(ApiCallBack id, Value value);
  ApiCallBack CreateCallBack(Function func);
  void EraseApiCallBack(ApiCallBack callback);

  void OnIntersectionObserverEvent(int32_t observer_id, int32_t callback_id,
                                   Value data);

  // component
  void UpdateComponentData(const std::string& component_id, lepus_value&& data,
                           ApiCallBack callback,
                           runtime::UpdateDataType update_data_type);
  void SelectComponent(const std::string& component_id,
                       const std::string& id_selector, const bool single,
                       ApiCallBack callBack);
  void InvokeUIMethod(tasm::NodeSelectRoot root,
                      tasm::NodeSelectOptions options, std::string method,
                      const Value* params, ApiCallBack callback);
  void GetPathInfo(tasm::NodeSelectRoot root, tasm::NodeSelectOptions options,
                   ApiCallBack callBack);
  void GetFields(tasm::NodeSelectRoot root, tasm::NodeSelectOptions options,
                 std::vector<std::string> fields, ApiCallBack call_back);
  void SetNativeProps(tasm::NodeSelectRoot root,
                      tasm::NodeSelectOptions options,
                      lepus::Value native_props);
  void GetSessionStorageItem(const base::String& key,
                             const ApiCallBack& callback);
  void SubscribeSessionStorage(const base::String& key, double listener_id,
                               const ApiCallBack& callback);
  void ElementAnimate(const std::string& component_id,
                      const std::string& id_selector, const lepus::Value& args);
  void ElementAnimateV2(const std::string& component_id,
                        const std::string& id_selector,
                        const lepus::Value& args);
  void TriggerComponentEvent(const std::string& event_name, lepus_value&& msg);

  void TriggerLepusGlobalEvent(const std::string& event_name,
                               lepus_value&& msg);

  void TriggerWorkletFunction(std::string component_id,
                              std::string worklet_module_name,
                              std::string method_name, lepus::Value properties,
                              ApiCallBack callback);

  // js call to native
  void AppDataChange(lepus_value&& data, ApiCallBack callback,
                     runtime::UpdateDataType update_data_type);
  std::optional<JSINativeException> BatchedUpdateData(const Value& data);

  void OnAppJSError(const JSIException& exception);

  base::expected<Value, JSINativeException> LoadScript(
      const std::string entry_name, const std::string& url, long timeout);
  base::expected<Value, JSINativeException> ReadScript(
      const std::string entry_name, const std::string& url, long timeout);
  Value SetTimeout(Function func, int time);
  Value SetInterval(Function func, int time);
  void ClearTimeout(double task);
  Value NativeModuleProxy();

  void RunOnJSThreadWhenIdle(base::closure closure);

  std::optional<Value> GetInitGlobalProps();
  std::optional<Value> GetPresetData();
  Value GetI18nResource();
  void GetContextDataAsync(const std::string& component_id,
                           const std::string& key, ApiCallBack callback);

  void LoadScriptAsync(const std::string& url, ApiCallBack callback);

  void OnScriptLoaded(const std::string& url, std::string script,
                      std::string err_msg, ApiCallBack callback);

  void SetCSSVariable(const std::string& component_id,
                      const std::string& id_selector,
                      const lepus::Value& properties);

  void OnPiperInvoked(const std::string& module_name,
                      const std::string& method_name);

  void ReloadFromJS(const lepus::Value& value, ApiCallBack callback);
  void StartRecording(const lepus::Value& value);
  void StopRecording(const lepus::Value& value);

  void ReportException(runtime::JSErrorInfo error_info);
  void AddReporterCustomInfo(
      const std::unordered_map<std::string, std::string>& info);

  base::UnsafeWeakPtr<Runtime> GetRuntimeWeak();
  std::optional<lepus_value> ParseJSValueToLepusValue(
      const Value& data, const std::string& component_id);

  void I18nResourceChanged(const std::string& msg);

  bool IsDestroying() { return state_ == State::kDestroying; }

  lepus::Value GetCustomSectionSync(const std::string& key,
                                    const std::string& bundle_name);

  base::expected<Value, JSINativeException> LoadCustomSectionScript(
      const std::string& key, const std::string& bundle_name,
      bool use_module_wrapper);

  void FetchBundle(
      const std::string& bundle_url,
      const std::shared_ptr<runtime::ResponsePromise<tasm::BundleResourceInfo>>&
          promise);

  // For fiber
  void CallLepusMethod(const std::string& method_name, lepus::Value args,
                       const ApiCallBack& callback, std::string stacks);
  // TODO(kechenglong): remove this api
  void MarkTimingWithTimingFlag(const std::string& timing_flag,
                                const std::string& key);

  static std::string GenerateDynamicComponentSourceUrl(
      const std::string& entry_name, const std::string& source_url);

  ContextProxyInJSImpl* GetOrCreateContextProxyImpl(
      runtime::ContextProxy::Type type);

  JSIObjectWrapperManager* GetJSIObjectWrapperManager() {
    return jsi_object_wrapper_manager_ ? jsi_object_wrapper_manager_.get()
                                       : nullptr;
  }

  void PauseGcSuppressionMode();
  void ResumeGcSuppressionMode();

  void OnStandaloneScriptAdded(const std::string& url, JsContent script,
                               const std::shared_ptr<const JsBundle>& bundle);
  void OnSetPresetData(lepus::Value data);
  // from LynxDataDispatcher
  void OnComponentDecoded(tasm::TasmRuntimeBundle bundle);
  void OnCardConfigDataChanged(const lepus::Value& data);
  JsContent GetJSContent(const std::string& bundle_name,
                         const std::string& name, long timeout);

  // For Runtime Timing API
  void MarkPipelineTiming(const tasm::PipelineID& pipeline_id,
                          const tasm::TimingKey& timing_key);
  void OnPipelineStart(const tasm::PipelineID& pipeline_id,
                       const tasm::PipelineOrigin& pipeline_origin);
  void BindPipelineIDWithTimingFlag(
      const tasm::PipelineID& pipeline_id,
      const tasm::timing::TimingFlag& timing_flag);
  void SetFrameworkExtraTimingInfo(const tasm::PipelineID& pipeline_id,
                                   const std::string& extra_info_key,
                                   const std::string& extra_info_value);

  void SetSourceMapRelease(runtime::JSErrorInfo error_info);
  std::string GetSourceMapRelease(const std::string url);

  // raf
  Value RequestAnimationFrame(Function func);
  void CancelAnimationFrame(int64_t id);
  void DoFrame(int64_t time_stamp);
  void PauseAnimationFrame();
  void ResumeAnimationFrame();

  // Pause or resume timers, microtasks, and requestAnimationFrame of this app
  // explicitly, independent of the foreground/background state.
  void Pause();
  void Resume();
  void SetPausedFromJS(bool paused);

  void SetJsBundleHolder(const std::weak_ptr<JsBundleHolder>& holder);

  void QueueMicrotask(Function func);

  void SetPageOptions(const tasm::PageOptions& options);
  const tasm::PageOptions& GetPageOptions() { return page_options_; }
  runtime::TemplateDelegate& GetDelegate() { return *delegate_; }

  void SetNativeModuleRecordObserver(
      std::weak_ptr<NativeModuleRecordObserver> observer) {
    native_module_record_observer_ = std::move(observer);
  }
  void RecordGlobalEvent(const std::string& name,
                         const lepus::Value& arguments);

  void SetRecordId(int64_t record_id) { record_id_ = record_id; }
  int64_t GetRecordId() const { return record_id_; }

 private:
  App(int64_t rt_id, base::UnsafeWeakPtr<Runtime> rt,
      runtime::TemplateDelegate* delegate,
      std::shared_ptr<JSRuntimeDelegate> runtime_delegate,
      Object nativeModuleProxy,
      std::unique_ptr<lynx::runtime::LynxApiHandler> api_handler,
      const std::string& group_id, const tasm::PageOptions& page_options)
      : app_guid_(std::to_string(rt_id)),
        rt_(std::move(rt)),
        js_app_(),
        delegate_(delegate),
        runtime_delegate_(std::move(runtime_delegate)),
        js_task_adapter_(std::make_unique<JsTaskAdapter>(rt_, page_options)),
        nativeModuleProxy_(std::move(nativeModuleProxy)),
        api_handler_(std::move(api_handler)),
        jsi_object_wrapper_manager_(
            std::make_shared<JSIObjectWrapperManager>()),
        app_dsl_(tasm::PackageInstanceDSL::TT),
        bundle_module_mode_(
            tasm::PackageInstanceBundleModuleMode::EVAL_REQUIRE_MODE),
        page_options_(page_options),
        animation_frame_handler_(
            std::make_unique<runtime::AnimationFrameTaskHandler>()) {
    auto& env = tasm::LynxEnv::GetInstance();
    if (env.EnableJSCallNativeFrequencyMonitor()) {
      js_call_native_frequency_monitor_ =
          std::make_unique<JsCallNativeFrequencyMonitor>(
              env.GetJSCallNativeFrequencyMonitorThresholdCommon());
    }
  }

  void Init();
  std::optional<Value> SendPageEvent(const std::string& page_name,
                                     const std::string& handler,
                                     const lepus::Value& info);
  void CallJSFunctionInLepusEvent(const std::string& component_id,
                                  const std::string& name,
                                  const lepus::Value& params);
  void SendGlobalEvent(const std::string& name, const lepus::Value& arguments);
  std::optional<Value> PublishComponentEvent(const std::string& component_id,
                                             const std::string& handler,
                                             const lepus::Value& info);
  enum class State {
    kNotStarted,     // only app created
    kStarted,        // app started loadApp
    kAppLoaded,      // app has been loaded successfully
    kAppLoadFailed,  // app load failed
    kDestroying,     // app is destroying
  };
  State state_ = State::kNotStarted;
  bool destroyed_{false};

  base::UnsafeWeakPtr<App> weak_self_;
  std::string app_guid_;
  int64_t record_id_ = 0;
  base::UnsafeWeakPtr<Runtime> rt_;
  std::string i18_resource_;
  Value js_app_;
  runtime::TemplateDelegate* const delegate_;
  std::shared_ptr<JSRuntimeDelegate> runtime_delegate_;
  std::unique_ptr<JsTaskAdapter> js_task_adapter_;
  Object nativeModuleProxy_;
  ApiCallBackManager api_callback_manager_;
  JSIntersectionObserverManager intersection_observer_manager_;
  std::unique_ptr<lynx::runtime::LynxApiHandler> api_handler_;
  std::shared_ptr<JSIObjectWrapperManager> jsi_object_wrapper_manager_;
  tasm::PackageInstanceDSL app_dsl_;
  tasm::PackageInstanceBundleModuleMode bundle_module_mode_;
  std::shared_ptr<LynxProxy> lynx_proxy_;
  std::string url_;
  tasm::PageOptions page_options_;
  bool first_timeout_consumed_{false};
  Value ssr_global_event_emitter_;
  std::unique_ptr<GCPauseSuppressionMode> gc_pause_suppression_mode_{nullptr};

  std::unique_ptr<ContextProxyInJSImpl>
      context_proxy_vector_[static_cast<int32_t>(
          runtime::ContextProxy::Type::kUnknown)] = {nullptr};

  tasm::TasmRuntimeBundle card_bundle_;
  std::unordered_map<std::string, tasm::TasmRuntimeBundle> component_bundles_;
  std::unordered_map<std::string, JsBundle> js_bundles_;
  lepus::Value card_config_;  // cache the init card config data
  lepus::Value init_global_props_;
  JsBundle standalone_js_bundle_;
  std::weak_ptr<JsBundleHolder> weak_js_bundle_holder_;

  // This is set by LynxRuntimeStandalone, once set, it cannot be modified.
  lepus::Value preset_data_;

  runtime::JSErrorReporter js_error_reporter_;

  std::unique_ptr<JsCallNativeFrequencyMonitor>
      js_call_native_frequency_monitor_;

  std::weak_ptr<NativeModuleRecordObserver> native_module_record_observer_;

  bool IsJsAppStateValid() {
    return (js_app_.isObject() && state_ != State::kAppLoadFailed);
  }

  void HandleLoadAppFailed(std::string error_msg);

  void OnBTSConsoleEvent(const lepus::Value& args);

  void RequestVSyncForAnimationFrame();

  std::unique_ptr<runtime::AnimationFrameTaskHandler> animation_frame_handler_;
  // Paused by entering background.
  bool has_paused_animation_frame_{false};
  // Paused by Pause().
  bool paused_{false};
  lynx::tasm::FluencyTracer fluency_tracer_;
};

}  // namespace js

}  // namespace runtime
}  // namespace lynx
#endif  // CORE_RUNTIME_JS_BINDINGS_JS_APP_H_

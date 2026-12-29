// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RUNTIME_JS_TEMPLATE_DELEGATE_H_
#define CORE_RUNTIME_JS_TEMPLATE_DELEGATE_H_
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/log/log_context.h"
#include "core/public/pipeline_option.h"
#include "core/public/prop_bundle.h"
#include "core/public/vsync_observer_interface.h"
#include "core/renderer/dom/fragment/event/platform_intersection_observer.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/resource/lazy_bundle/bundle_resource_info.h"
#include "core/runtime/common/bindings/event/context_proxy.h"
#include "core/runtime/common/bindings/resource/response_handler_proxy.h"
#include "core/runtime/js/bindings/api_call_back.h"
#include "core/runtime/js/bindings/modules/module_delegate.h"
#include "core/runtime/js/js_bundle.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/js/update_data_type.h"
#include "core/runtime/lepus/lepus_global.h"
#include "core/services/timing_handler/timing.h"
#include "core/services/timing_handler/timing_handler.h"
#include "core/shell/lynx_card_cache_data_op.h"
#include "core/template_bundle/lynx_template_bundle.h"
#include "third_party/rapidjson/document.h"

namespace lynx {

namespace base {
struct LynxError;
}
namespace tasm {
class WhiteBoardDelegate;
}

namespace pub {
class ValueImplLepus;
}  // namespace pub

namespace runtime {

// just constructor and move
struct UpdateDataTask {
  UpdateDataTask(bool card, const std::string& component_id,
                 const lepus::Value& data, runtime::js::ApiCallBack callback,
                 UpdateDataType type,
                 std::shared_ptr<tasm::PipelineOptions> pipeline_options,
                 std::string stacks = "")
      : is_card_(card),
        component_id_(component_id),
        data_(data),
        callback_(callback),
        type_(std::move(type)),
        pipeline_options_(std::move(pipeline_options)),
        stacks_(std::move(stacks)) {}

  UpdateDataTask(const UpdateDataTask&) = delete;
  UpdateDataTask& operator=(const UpdateDataTask&) = delete;
  UpdateDataTask(UpdateDataTask&&) = default;
  UpdateDataTask& operator=(UpdateDataTask&&) = default;

  bool is_card_;
  std::string component_id_;
  lepus::Value data_;
  runtime::js::ApiCallBack callback_;
  UpdateDataType type_;
  std::shared_ptr<tasm::PipelineOptions> pipeline_options_;
  // stacks of setState/setData tasks, only use for debug mode
  std::string stacks_;
};

class TemplateDelegate : public ContextProxy::Delegate,
                         public ResponseHandlerProxy::Delegate,
                         public runtime::js::JSIObserver {
 public:
  TemplateDelegate() {}
  virtual ~TemplateDelegate() override = default;

  void SetLogContext(const base::LogContext& context) {
    log_context_ = context;
  }
  const base::LogContext& GetLogContext() const { return log_context_; }

  virtual void OnRuntimeGC(
      std::unordered_map<std::string, std::string> mem_info) override = 0;

  virtual void UpdateDataByJS(UpdateDataTask task) = 0;
  virtual void UpdateBatchedDataByJS(std::vector<UpdateDataTask> tasks,
                                     uint64_t update_task_id) = 0;
  virtual std::vector<lynx::shell::CacheDataOp> FetchUpdatedCardData() = 0;
  virtual runtime::js::JsContent GetJSContentFromExternal(
      const std::string& entry_name, const std::string& name, long timeout) = 0;
  virtual std::string GetLynxJSAsset(const std::string& name) = 0;

  virtual void GetComponentContextDataAsync(
      const std::string& component_id, const std::string& key,
      runtime::js::ApiCallBack callback) = 0;
  virtual bool LoadDynamicComponentFromJS(
      const std::string& url, const runtime::js::ApiCallBack& callback,
      const std::vector<std::string>& ids,
      std::optional<tasm::LynxTemplateBundle> template_bundle) = 0;
  virtual void LoadScriptAsync(const std::string& url,
                               runtime::js::ApiCallBack callback) = 0;

  virtual void AddFont(const lepus::Value& font,
                       const runtime::js::ApiCallBack& callback) = 0;

  virtual void FetchBundle(
      const std::string& url,
      const std::shared_ptr<runtime::ResponsePromise<tasm::BundleResourceInfo>>&
          response_promise) = 0;

  virtual void OnRuntimeReady() = 0;
  virtual void UpdateIntersectionObserver(
      tasm::IntersectionObserverCommand command) {}

  virtual void OnErrorOccurred(base::LynxError error) = 0;

  virtual void OnModuleMethodInvoked(const std::string& module,
                                     const std::string& method,
                                     int32_t code) = 0;
  virtual void OnEvaluateJavaScriptEnd(const std::string& url) = 0;

  virtual void OnCoreJSUpdated(std::string core_js) = 0;

  // for component
  virtual void UpdateComponentData(UpdateDataTask task) = 0;
  virtual void SelectComponent(const std::string& component_id,
                               const std::string& id_selector,
                               const bool single,
                               runtime::js::ApiCallBack callBack) = 0;

  // for SelectorQuery
  virtual void InvokeUIMethod(tasm::NodeSelectRoot root,
                              tasm::NodeSelectOptions options,
                              std::string method,
                              fml::RefPtr<tasm::PropBundle> params,
                              runtime::js::ApiCallBack call_back) = 0;
  virtual void InvokeUIMethod(tasm::NodeSelectRoot root,
                              tasm::NodeSelectOptions options,
                              std::string method,
                              const pub::ValueImplLepus& params,
                              runtime::js::ApiCallBack call_back) = 0;
  virtual void GetPathInfo(tasm::NodeSelectRoot root,
                           tasm::NodeSelectOptions options,
                           runtime::js::ApiCallBack call_back) = 0;
  virtual void GetFields(tasm::NodeSelectRoot root,
                         tasm::NodeSelectOptions options,
                         std::vector<std::string> fields,
                         runtime::js::ApiCallBack call_back) = 0;

  // for element.animate
  virtual void ElementAnimate(const std::string& component_id,
                              const std::string& id_selector,
                              const lepus::Value& args) = 0;
  virtual void ElementAnimateV2(const std::string& component_id,
                                const std::string& id_selector,
                                const lepus::Value& args) = 0;
  virtual void TriggerComponentEvent(const std::string& event_name,
                                     const lepus::Value& msg) = 0;
  virtual void TriggerLepusGlobalEvent(const std::string& event_name,
                                       const lepus::Value& msg) = 0;
  virtual void TriggerWorkletFunction(std::string component_id,
                                      std::string worklet_module_name,
                                      std::string method_name,
                                      lepus::Value args,
                                      runtime::js::ApiCallBack callback) = 0;
  virtual void RunOnJSThread(base::closure closure) = 0;
  virtual void RunOnJSThreadWhenIdle(base::closure closure) = 0;

  // for performance
  virtual void SetTiming(tasm::Timing timing) = 0;
  virtual void SetTimingWithTimingFlag(
      const tasm::timing::TimingFlag& timing_flag,
      const std::string& timestamp_key,
      tasm::timing::TimestampUs timestamp) = 0;
  virtual void SetFrameworkExtraTimingInfo(const tasm::PipelineID& pipeline_id,
                                           const std::string& key,
                                           const std::string& value) = 0;
  virtual void FlushJSBTiming(runtime::js::NativeModuleInfo timing) = 0;
  virtual void ResetTimingBeforeReload() = 0;

  virtual void OnPipelineStart(
      const tasm::PipelineID& pipeline_id,
      const tasm::PipelineOrigin& pipeline_origin,
      tasm::timing::TimestampUs pipeline_start_timestamp) = 0;

  virtual void BindPipelineIDWithTimingFlag(
      const tasm::PipelineID& pipeline_id,
      const tasm::timing::TimingFlag& timing_flag) = 0;
  virtual void AddJSBlockingTime(uint64_t enqueue_time) = 0;

  // for lepus event
  virtual void InvokeLepusComponentCallback(const int64_t callback_id,
                                            const std::string& entry_name,
                                            const lepus::Value& data) = 0;
  // for vsync
  virtual std::shared_ptr<runtime::IVSyncObserver> GetVSyncObserver() = 0;

  virtual void SetCSSVariables(
      const std::string& component_id, const std::string& id_selector,
      const lepus::Value& properties,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options) = 0;

  virtual void SetNativeProps(
      tasm::NodeSelectRoot root, const tasm::NodeSelectOptions& options,
      const lepus::Value& native_props,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options) = 0;

  virtual void ReloadFromJS(UpdateDataTask task) = 0;
  virtual void StartRecording(const lepus::Value& value) = 0;
  virtual void StopRecording(const lepus::Value& value) = 0;

  // Requests the owning renderer to pause or resume main-thread timers,
  // requestAnimationFrame callbacks, and animation VSync.
  virtual void SetPausedFromJS(bool paused) {}

  // for Fiber
  virtual void CallLepusMethod(const std::string& method_name,
                               lepus::Value value,
                               const runtime::js::ApiCallBack& callback) = 0;

  virtual fml::RefPtr<tasm::PropBundle> CreatePropBundle() = 0;

  virtual void SetPropBundleCreator(
      const std::shared_ptr<tasm::PropBundleCreator>& creator) = 0;

  virtual void SetWhiteBoardDelegate(
      const std::shared_ptr<tasm::WhiteBoardDelegate>&
          white_board_delegate) = 0;

  virtual void AddEventListenersToWhiteBoard(
      runtime::ContextProxy* js_context_proxy) = 0;

  virtual std::string LoadJSSource(const std::string& name) = 0;
  virtual std::shared_ptr<runtime::js::Buffer> LoadBytecode(
      const std::string& url) = 0;

  virtual void GetSessionStorageItem(
      const std::string& key, const runtime::js::ApiCallBack& callback) = 0;

  virtual void SubscribeSessionStorage(
      const std::string&, double listener_id,
      const runtime::js::ApiCallBack& callback) = 0;

  virtual fml::RefPtr<fml::TaskRunner> GetJSRunner() = 0;

 private:
  base::LogContext log_context_;
};
}  // namespace runtime
}  // namespace lynx
#endif  // CORE_RUNTIME_JS_TEMPLATE_DELEGATE_H_

// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_LYNX_ENGINE_H_
#define CORE_SHELL_LYNX_ENGINE_H_

#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/log/log_context.h"
#include "base/include/no_destructor.h"
#include "core/event/event_dispatch_result.h"
#include "core/public/prop_bundle.h"
#include "core/public/pub_value.h"
#include "core/renderer/data/template_data.h"
#include "core/renderer/dom/fragment/event/platform_intersection_observer.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/renderer/layout_scheduler/layout_scheduler.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/ui_wrapper/layout/list_node.h"
#include "core/runtime/js/template_delegate.h"
#include "core/runtime/js/update_data_type.h"
#include "core/shell/common/platform_call_back.h"
#include "core/shell/lynx_card_cache_data_manager.h"
#include "core/shell/tasm_operation_queue.h"
#include "core/shell/update_mode.h"
#include "core/template_bundle/template_codec/binary_decoder/page_config.h"

namespace lynx {
namespace shell {

class LynxEngine {
 public:
  class Delegate : public tasm::ElementManager::Delegate,
                   public tasm::TemplateAssembler::Delegate,
                   public tasm::LayoutScheduler::LayoutSchedulerImpl {
   public:
    Delegate() = default;
    ~Delegate() override = default;

    using tasm::TemplateAssembler::Delegate::InvokeUIMethod;
    virtual void DeliverIntersectionObservers(
        tasm::IntersectionObserverNotifications notifications) {}

    virtual void StopVsync() {}
    virtual void NotifyJSUpdatePageData() = 0;
    virtual void BindPipelineIDWithTimingFlag(
        const tasm::PipelineID& pipeline_id,
        const tasm::timing::TimingFlag& timing_flag) override = 0;
    virtual void OnPipelineStart(
        const tasm::PipelineID& pipeline_id,
        const tasm::PipelineOrigin& pipeline_origin,
        tasm::timing::TimestampUs pipeline_start_timestamp) override = 0;

    virtual void InvokeUIMethod(tasm::LynxGetUIResult ui_result,
                                const std::string& method,
                                const pub::Value& params,
                                runtime::js::ApiCallBack callback) = 0;

    virtual void StartRecording(const lepus::Value& value) = 0;
    virtual void StopRecording(const lepus::Value& value) = 0;
  };

  LynxEngine(
      std::unique_ptr<tasm::TemplateAssembler> tasm,
      std::unique_ptr<Delegate> delegate,
      const std::shared_ptr<LynxCardCacheDataManager>& card_cached_data_mgr,
      const base::LogContext& initial_context, int32_t instance_id);
  ~LynxEngine();

  void SetLogContext(const base::LogContext& context);
  const base::LogContext& GetLogContext() const { return log_context_; }

  void Init();

  void LoadTemplate(const std::string& url, std::vector<uint8_t> source,
                    const std::shared_ptr<tasm::TemplateData>& template_data,
                    std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void LoadTemplate(const std::string& url,
                    std::shared_ptr<const std::vector<uint8_t>> source,
                    const std::shared_ptr<tasm::TemplateData>& template_data,
                    std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void LoadLynxML(const std::string& url, std::string source,
                  const std::shared_ptr<tasm::TemplateData>& template_data,
                  std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void LoadTemplateBundle(
      const std::string& url, tasm::LynxTemplateBundle template_bundle,
      const std::shared_ptr<tasm::TemplateData>& template_data,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void LoadSSRData(std::vector<uint8_t> source,
                   const std::shared_ptr<tasm::TemplateData>& template_data,
                   std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void UpdateDataByParsedData(
      const std::shared_ptr<tasm::TemplateData>& data,
      uint32_t native_update_data_order,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void ResetDataByParsedData(
      const std::shared_ptr<tasm::TemplateData>& data,
      uint32_t native_update_data_order,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void UpdateMetaData(const std::shared_ptr<tasm::TemplateData>& data,
                      const lepus::Value& global_props,
                      uint32_t native_update_data_order,
                      LynxUpdateMode update_mode,
                      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void ReloadTemplate(const std::shared_ptr<tasm::TemplateData>& data,
                      const lepus::Value& global_props,
                      uint32_t native_update_data_order,
                      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void UpdateConfig(const lepus::Value& config,
                    std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void UpdateGlobalProps(
      const lepus::Value& global_props,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void SetFontScale(float scale);

  void SetContextHasAttached();

  void SetPlatformConfig(std::string platform_config_json_string);

  void SetAnimationsPending(bool need_pending_ui_op);

  // Forward pause state to the main-thread runtime.
  void SetPaused(bool paused);

  void UpdateFontScale(float scale);

  void UpdateColorScheme(int scheme);

  void UpdateScreenMetrics(float width, float height, float device_pixel_ratio);

  void UpdateViewport(float width, int32_t width_mode, float height,
                      int32_t height_mode, bool need_layout = true);

  void SyncFetchLayoutResult();

  void SendEvent(int32_t target_id, fml::RefPtr<event::Event> event);

  void SendGlobalEvent(const std::string& name, const lepus::Value& params);

  void SendAirPageEvent(const std::string& name, const lepus_value& params);

  void SendCustomEvent(const std::string& name, int32_t tag,
                       const lepus::Value& params,
                       const std::string& params_name);

  void SendTouchEvent(const std::string& name, const tasm::EventInfo& info);

  void SendGestureEvent(int tag, int gesture_id, std::string name,
                        const lepus::Value& params);

  void OnPseudoStatusesChanged(
      const std::vector<event::PseudoStatusChange>& changes);

  void StartEventGenerate(const lepus::Value& event_params);

  void StartEventCapture(int64_t event_id);

  void StartEventBubble(int64_t event_id);

  void StartEventFire(bool is_stop, int64_t event_id);

  void SendBubbleEvent(const std::string& name, int32_t tag,
                       lepus::DictionaryPtr dict);

  void SendGlobalEventToLepus(const std::string& name,
                              const lepus_value& params);

  void TriggerEventBus(const std::string& name, const lepus_value& params);

  void DidLoadComponentFromJS(
      tasm::LazyBundleLoader::CallBackInfo callback_info);

  void DidLoadComponent(lynx::tasm::LazyBundleLoader::CallBackInfo);

  /**
   * Receive bundle resource, only support frame bundle currently
   * TODO(zhoupeng.z): collapse interface with `DidLoadComponent`
   */
  void DidFetchBundle(lynx::tasm::LazyBundleLoader::CallBackInfo);

  std::unique_ptr<lepus_value> GetCurrentData();

  lepus::Value GetPageDataByKey(const std::vector<std::string>& keys);

  tasm::ListNode* GetListNode(int32_t tag);

  // This function constructs and returns a list of element tags synchronized
  // that represent the specified element and its ancestor elements in the DOM
  // hierarchy. The elements should not affected by the z-index attribute.
  std::list<int32_t> GetAncestorElements(int32_t tag);

  void ScrollByListContainer(int32_t tag, float content_offset_x,
                             float content_offset_y, float original_x,
                             float original_y);

  void ScrollToPosition(int32_t tag, int index, float offset, int align,
                        bool smooth);

  void ScrollStopped(int32_t tag);

  std::unordered_map<std::string, std::string> GetAllJsSource();

  int32_t GetLynxElementRootSign();

  std::string GetLynxElementTreeAsJSONString(int32_t sign);

  void UpdateDataByJS(runtime::UpdateDataTask task);

  void UpdateBatchedDataByJS(std::vector<runtime::UpdateDataTask> tasks,
                             uint64_t update_task_id);

  void TriggerComponentEvent(const std::string& event_name,
                             const lepus::Value& msg);

  void TriggerLepusGlobalEvent(const std::string& event_name,
                               const lepus::Value& msg);
  void TriggerWorkletFunction(std::string component_id,
                              std::string worklet_module_name,
                              std::string method_name, lepus::Value args,
                              runtime::js::ApiCallBack callback);

  void CallJSFunctionInLepusEvent(const std::string& component_id,
                                  const std::string& name,
                                  const lepus::Value& params);

  void InvokeLepusCallback(const int32_t callback_id,
                           const std::string& entry_name,
                           const lepus::Value& data,
                           bool from_mts_module = false);

  void InvokeLepusComponentCallback(const int64_t callback_id,
                                    const std::string& entry_name,
                                    const lepus::Value& data);

  void UpdateComponentData(runtime::UpdateDataTask task);

  void SelectComponent(const std::string& component_id,
                       const std::string& id_selector, const bool single,
                       runtime::js::ApiCallBack callBack);

  void ElementAnimate(const std::string& component_id,
                      const std::string& id_selector, const lepus::Value& args);
  void ElementAnimateV2(const std::string& component_id,
                        const std::string& id_selector,
                        const lepus::Value& args);

  void UpdateCoreJS(std::string core_js);

  void GetComponentContextDataAsync(const std::string& component_id,
                                    const std::string& key,
                                    runtime::js::ApiCallBack callBack);

  tasm::TemplateAssembler* GetTasm();

  void SetCSSVariables(const std::string& component_id,
                       const std::string& id_selector,
                       const lepus::Value& properties,
                       std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void SetNativeProps(const tasm::NodeSelectRoot& root,
                      const tasm::NodeSelectOptions& options,
                      const lepus::Value& native_props,
                      std::shared_ptr<tasm::PipelineOptions> pipeline_options);

  void ReloadFromJS(runtime::UpdateDataTask task);

  void StartRecording(const lepus::Value& value);
  void StopRecording(const lepus::Value& value);

  void AddFont(const lepus::Value& font, runtime::js::ApiCallBack callback);

  void FetchBundle(
      const std::string& url,
      const std::shared_ptr<runtime::ResponsePromise<tasm::BundleResourceInfo>>&
          response_promise);

  void SetRecordID(int64_t record_id);

  void UpdateI18nResource(const std::string& key, const std::string& new_data);

  void Flush();

  void UpdateIntersectionObserver(tasm::IntersectionObserverCommand command);
  void ResetIntersectionObservers();
  void DeliverIntersectionObservers(
      tasm::IntersectionObserverNotifications notifications);

  void InvokeUIMethod(const tasm::NodeSelectRoot& root,
                      const tasm::NodeSelectOptions& options,
                      const std::string& method,
                      fml::RefPtr<tasm::PropBundle> params,
                      runtime::js::ApiCallBack callback);
  void InvokeUIMethod(const tasm::NodeSelectRoot& root,
                      const tasm::NodeSelectOptions& options,
                      const std::string& method, const pub::Value& params,
                      runtime::js::ApiCallBack callback);

  void GetPathInfo(const tasm::NodeSelectRoot& root,
                   const tasm::NodeSelectOptions& options,
                   runtime::js::ApiCallBack call_back);

  void GetFields(const tasm::NodeSelectRoot& root,
                 const tasm::NodeSelectOptions& options,
                 const std::vector<std::string>& fields,
                 runtime::js::ApiCallBack call_back);

  tasm::LynxGetUIResult GetLynxUI(const tasm::NodeSelectRoot& root,
                                  const tasm::NodeSelectOptions& options);

  void SetInspectorElementObserver(
      const std::shared_ptr<tasm::InspectorElementObserver>&
          inspector_element_observer);

  void SetInspectorAnimationObserver(
      const std::shared_ptr<tasm::InspectorAnimationObserver>&
          inspector_animation_observer);

  // For Fiber
  void CallLepusMethod(const std::string& method_name, lepus::Value args,
                       const runtime::js::ApiCallBack& callback);

  inline void SetOperationQueue(
      const std::shared_ptr<TASMOperationQueue>& tasm_operation_queue) {
    operation_queue_ = tasm_operation_queue;
  }

  void PreloadLazyBundles(const std::vector<std::string>& urls);

  void InsertLynxTemplateBundle(const std::string& url,
                                lynx::tasm::LynxTemplateBundle bundle);

  event::DispatchEventResult DispatchMessageEvent(
      fml::RefPtr<runtime::MessageEvent> event);

  void OnReceiveMessageEvent(fml::RefPtr<runtime::MessageEvent> event);

  void GetJSSessionStorage(const std::string&,
                           const runtime::js::ApiCallBack& callback);

  void SubscribeJSSessionStorage(const std::string&, double listener_id,
                                 const runtime::js::ApiCallBack& callback);

  void SetClientSessionStorage(const std::string& key,
                               const lepus::Value& data);

  void GetClientSessionStorage(
      const std::string& key,
      const std::shared_ptr<shell::PlatformCallBackHolder>& callback);

  void SubscribeClientSessionStorage(
      const std::string& key,
      const std::shared_ptr<shell::PlatformCallBackHolder>& callback);

  void UnsubscribeClientSessionStorage(const std::string& key,
                                       double callback_id);

  void TriggerVmGC() { tasm_->TriggerVmGC(); }

 private:
  base::LogContext log_context_;
  std::unique_ptr<Delegate> delegate_;
  std::shared_ptr<LynxCardCacheDataManager> card_cached_data_mgr_;
  // tasm thread and layout thread is same one
  // when strategy is {ALL_ON_UI, MOST_ON_TASM}
  std::shared_ptr<TASMOperationQueue> operation_queue_;
  const int32_t instance_id_;
  // Keep tasm_ last so it is destroyed first. Its teardown can call delegate_.
  std::unique_ptr<tasm::TemplateAssembler> tasm_;
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_LYNX_ENGINE_H_

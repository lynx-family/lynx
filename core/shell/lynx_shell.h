// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_LYNX_SHELL_H_
#define CORE_SHELL_LYNX_SHELL_H_

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/log/log_context.h"
#include "base/include/lynx_actor.h"
#include "base/include/memory/memory_pressure_level.h"
#include "base/include/notification_center.h"
#include "base/include/value/base_value.h"
#include "core/base/lynx_export.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/inspector/observer/inspector_runtime_observer_ng.h"
#include "core/public/list_engine_proxy.h"
#include "core/public/lynx_resource_loader.h"
#include "core/public/page_options.h"
#include "core/public/ui_delegate.h"
#include "core/renderer/data/template_data.h"
#include "core/renderer/lynx_env_config.h"
#include "core/renderer/ui_wrapper/common/prop_bundle_creator_default.h"
#include "core/runtime/common/heap_snapshot.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/runtime/js/template_delegate.h"
#include "core/services/performance/performance_controller.h"
#include "core/services/performance/performance_mediator.h"
#include "core/services/timing_handler/timing_handler.h"
#include "core/services/timing_handler/timing_mediator.h"
#include "core/shell/dynamic_ui_operation_queue.h"
#include "core/shell/engine_thread_switch.h"
#include "core/shell/layout_mediator.h"
#include "core/shell/lynx_actor_specialization.h"
#include "core/shell/lynx_card_cache_data_manager.h"
#include "core/shell/lynx_engine.h"
#include "core/shell/lynx_engine_wrapper.h"
#include "core/shell/native_facade.h"
#include "core/shell/runtime/bts/bts_runtime.h"
#include "core/shell/tasm_mediator.h"
#include "core/shell/tasm_operation_queue.h"
#include "core/shell/update_mode.h"

namespace lynx {

namespace air {
class AirModuleHandler;
}  // namespace air
namespace tasm {
class LynxTemplateBundle;
class LazyBundleLoader;
class WhiteBoard;
class InspectorAnimationObserver;
}  // namespace tasm
namespace runtime {
class NativeModuleFactory;
}  // namespace runtime
namespace runtime {
class RuntimeLifecycleObserver;
}

namespace shell {

struct ShellOption {
  bool enable_js_{true};
  bool enable_multi_tasm_thread_{true};
  bool enable_multi_layout_thread_{true};
  bool enable_js_group_thread_{false};
  bool enable_vsync_aligned_msg_loop_{false};
  bool enable_async_hydration_{false};
  base::LynxEntityId view_id_{base::kUnavailableLynxEntityId};
  int32_t instance_id_{kUnknownInstanceId};
  std::string js_group_thread_name_;
  tasm::PageOptions page_options_;
};

struct LynxEngineBuildOptions {
  tasm::LynxEnvConfig lynx_env_config_{0, 0, 1, 1};
  std::shared_ptr<lynx::tasm::LazyBundleLoader> lazy_bundle_loader_;
  std::shared_ptr<lynx::tasm::WhiteBoard> white_board_;
  std::shared_ptr<base::VSyncMonitor> element_manager_vsync_monitor_;
  std::shared_ptr<base::VSyncMonitorPlatformImpl> vsync_monitor_platform_impl_;
  bool enable_new_animator_{false};
  bool enable_native_list_{false};
  bool enable_pre_update_data_{false};
  bool enable_unified_pipeline_{false};
  bool use_invoke_ui_method_func_{false};
  bool force_layout_on_background_thread_{false};
  bool enable_layout_only_{true};
  std::string locale_;
};

// support create and destroy in any thread
class LynxShell {
 public:
  virtual ~LynxShell();

  void RebuildLynxEngine(
      std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl> layout_context,
      std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context,
      std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
      std::unique_ptr<lynx::pub::LynxNativeModuleManager>
          native_module_manager);

  // This is needed by RuntimeStandaloneHelper to create LynxRuntime
  // outside LynxShell. Don't use this elsewhere.
  static int32_t NextInstanceId();

  virtual void InitRuntime(
      const std::string& group_id,
      const std::shared_ptr<lynx::pub::LynxResourceLoader>& resource_loader,
      const std::shared_ptr<lynx::pub::LynxNativeModuleManager>&
          native_module_manager,
      const std::function<void(const std::shared_ptr<LynxActor<BTSRuntime>>&)>&
          on_runtime_actor_created,
      std::vector<std::string> preload_js_paths, uint32_t runtime_flags,
      const std::string& bytecode_source_url,
      const std::shared_ptr<base::VSyncMonitorPlatformImpl>&
          vsync_monitor_platform_impl = nullptr,
      std::string monitoring_group_label = {});

  // This method attaches a pre-created LynxRuntime to the LynxShell:
  // so only one of `AttachRuntime` and `InitRuntime` will be called
  virtual void AttachRuntime();

  void StartJsRuntime();

  static void DestroyRuntime(int32_t instance_id,
                             std::unique_ptr<BTSRuntime>& runtime);

  // TODO(heshan): will be deleted after ios platform ready
  void Destroy();

  // TODO(heshan): will be deleted after ios platform ready
  bool IsDestroyed();

  void LoadTemplate(const std::string& url, std::vector<uint8_t> source,
                    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
                    const std::shared_ptr<tasm::TemplateData>& template_data);

  void LoadTemplate(const std::string& url,
                    std::shared_ptr<const std::vector<uint8_t>> source,
                    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
                    const std::shared_ptr<tasm::TemplateData>& template_data);

  void LoadLynxML(const std::string& url, std::string source,
                  std::shared_ptr<tasm::PipelineOptions> pipeline_options,
                  const std::shared_ptr<tasm::TemplateData>& template_data);

  void LoadTemplateBundle(
      const std::string& url, tasm::LynxTemplateBundle template_bundle,
      std::shared_ptr<tasm::PipelineOptions> pipeline_options,
      const std::shared_ptr<tasm::TemplateData>& template_data);

  void MarkDirty();

  void Flush();

  void ForceFlush();

  void SetEnableUIFlush(bool enable_ui_flush);

  void SetContextHasAttached();

  void LoadSSRData(const std::string& url, std::vector<uint8_t> source,
                   const std::shared_ptr<tasm::TemplateData>& template_data);

  void UpdateData(const std::string& data);

  void UpdateDataByParsedData(const std::shared_ptr<tasm::TemplateData>& data,
                              bool is_reuse_engine = false);

  void ResetDataByParsedData(const std::shared_ptr<tasm::TemplateData>& data);

  void ReloadTemplate(const std::shared_ptr<tasm::TemplateData>& data,
                      std::shared_ptr<tasm::PipelineOptions> pipeline_options,
                      const lepus::Value& global_props = lepus::Value());

  void SetSessionStorageItem(const std::string& key,
                             const std::shared_ptr<tasm::TemplateData>& data);
  void GetSessionStorageItem(const std::string& key,
                             std::unique_ptr<PlatformCallBack> callback);

  int32_t SubscribeSessionStorage(const std::string& key,
                                  std::unique_ptr<PlatformCallBack> callback);

  void UnSubscribeSessionStorage(const std::string& key, double callback_id);

  void UpdateConfig(const lepus::Value& config);

  void UpdateGlobalProps(const lepus::Value& global_props);

  void UpdateMetaData(const std::shared_ptr<tasm::TemplateData>& data,
                      const lepus::Value& global_props,
                      LynxUpdateMode update_mode = LynxUpdateMode::UPDATE);

  void UpdateScreenMetrics(float width, float height, float device_pixel_ratio);

  void UpdateFontScale(float scale);

  void UpdateColorScheme(int scheme, bool use_act_lite = false);

  void SetFontScale(float scale);

  void SetPlatformConfig(std::string platform_config_json_string);

  base::LogContext GetLogContextSnapshot() const { return log_context_; }

  void ReattachLynxEngineWrapper(LynxEngineWrapper* engine_wrapper);

  void PrepareEngineHandoff();

  void SetBindWithEngineWrapper(bool bind) { bind_with_engine_wrapper_ = bind; }

  void UpdateViewport(float width, int32_t width_mode, float height,
                      int32_t height_mode, bool need_layout = true);

  void SyncFetchLayoutResult();

  void LayoutImmediatelyWithUpdatedViewport(float width, int32_t width_mode,
                                            float height, int32_t height_mode);

  void SendCustomEvent(const std::string& name, int32_t tag,
                       const lepus::Value& params,
                       const std::string& params_name);

  void SendGestureEvent(int32_t tag, int32_t gesture_id, std::string name,
                        const lepus::Value& params);

  void SendTouchEvent(const std::string& name, int32_t tag, float x, float y,
                      float client_x, float client_y, float page_x,
                      float page_y);

  void SendBubbleEvent(const std::string& name, int32_t tag,
                       lepus::DictionaryPtr dict);

  void SendGlobalEventToLepus(const std::string& name,
                              const lepus_value& params);

  // A foreign thread must defer the listener check to the engine task.
  bool MayHaveMTSGlobalEventListener(const std::string& name) const;

  // params is the listener argument array supplied by the host.
  void SendGlobalEventToMTS(const std::string& name, const lepus_value& params);
  void SendGlobalEventToMTS(const std::string& name,
                            base::MoveOnlyClosure<lepus_value> make_params);

  void SendSsrGlobalEvent(const std::string& name, const lepus_value& params);

  void TriggerEventBus(const std::string& name, const lepus_value& params);

  // synchronous
  std::unique_ptr<lepus_value> GetCurrentData();

  const lepus::Value GetPageDataByKey(std::vector<std::string> keys);
  void GetPageDataByKeyAsync(std::vector<std::string> keys,
                             std::unique_ptr<PlatformCallBack> callback);

  tasm::ListNode* GetListNode(int32_t tag);

  // list methods
  void RenderListChild(int32_t tag, uint32_t index, int64_t operation_id);

  void UpdateListChild(int32_t tag, uint32_t sign, uint32_t index,
                       int64_t operation_id);

  void RemoveListChild(int32_t tag, uint32_t sign);

  int32_t ObtainListChild(int32_t tag, uint32_t index, int64_t operation_id,
                          bool enable_reuse_notification);

  void RecycleListChild(int32_t tag, uint32_t sign);

  void ScrollByListContainer(int32_t tag, float offset_x, float offset_y,
                             float original_x, float original_y);

  void ScrollToPosition(int32_t tag, int index, float offset, int align,
                        bool smooth);

  void ScrollStopped(int32_t tag);

  void AssembleListPlatformInfo(
      int32_t tag, base::MoveOnlyClosure<void, tasm::ListNode*> assembler);

  void LoadListNode(int32_t tag, uint32_t index, int64_t operationId,
                    bool enable_reuse_notification);

  void EnqueueListNode(int32_t tag, uint32_t component_tag);

  void OnEnterForeground();

  void OnEnterBackground();

  // Pause or resume timers, requestAnimationFrame and animation vsync of both
  // the main thread and the background thread, without triggering lifecycle
  // events.
  void Pause();

  void Resume();

#ifdef OS_ANDROID
  void PageOutJSRuntimeMemory();
#endif

  void UpdateI18nResource(const std::string& key, const std::string& new_data);

  // TODO(heshan):will be deleted, pass when ReportError
  std::unordered_map<std::string, std::string> GetAllJsSource();

  void GetAllJsSourceAsync(std::unique_ptr<shell::PlatformCallBack> callback);

  void TakeHeapSnapshot(std::string output_path,
                        runtime::HeapSnapshotCallback callback,
                        const std::string& type);

  void GetLynxElementRootSignAsync(
      std::unique_ptr<shell::PlatformCallBack> callback);

  void GetLynxElementTreeAsJSONStringAsync(
      int32_t sign, std::unique_ptr<shell::PlatformCallBack> callback);

  // TODO(huangweiwu): Delete this after adding a delegate for the devtool.
  LYNX_EXPORT_FOR_DEVTOOL tasm::TemplateAssembler* GetTasm();

  LYNX_EXPORT_FOR_DEVTOOL void SetInspectorElementObserver(
      const std::shared_ptr<tasm::InspectorElementObserver>&
          inspector_element_observer);

  LYNX_EXPORT_FOR_DEVTOOL void SetInspectorAnimationObserver(
      const std::shared_ptr<tasm::InspectorAnimationObserver>&
          inspector_animation_observer);

  LYNX_EXPORT_FOR_DEVTOOL void SetInspectorRuntimeObserver(
      const std::shared_ptr<runtime::js::InspectorRuntimeObserverNG>&
          observer) {
    runtime_observer_ = observer;
  }

  LYNX_EXPORT_FOR_DEVTOOL bool IsRuntimeEnabled() { return enable_runtime_; }

  LYNX_EXPORT_FOR_DEVTOOL void SetHierarchyObserver(
      const std::shared_ptr<tasm::HierarchyObserver>& hierarchy_observer);

  int32_t GetInstanceId() { return instance_id_; }

  void SetPageOptions(const tasm::PageOptions& page_options);

  const tasm::PageOptions& GetPageOptions() { return page_options_; }

  std::shared_ptr<LynxActor<NativeFacade>> GetFacadeActor() {
    return facade_actor_;
  }

  std::shared_ptr<LynxActor<BTSRuntime>> GetRuntimeActor() {
    return runtime_actor_;
  }

  const std::shared_ptr<base::VSyncMonitorPlatformImpl>&
  GetVSyncMonitorPlatformImpl() const {
    return engine_build_options_.vsync_monitor_platform_impl_;
  }

  std::shared_ptr<LynxActor<shell::LynxEngine>> GetEngineActor() {
    return engine_actor_;
  }

  // The platform renderer owns the delegate. Resolve it on the UI thread.
  void SetPlatformUIDelegate(tasm::UIDelegate& delegate);
  void* GetPlatformViewSharedImageSink();
  void* GetCanvasNativeApp();
  void SetAudioDownstreamCallback(tasm::UIDelegate::AudioFrameCallback callback,
                                  bool replace_playback);

  std::shared_ptr<LynxActor<tasm::LayoutContext>> GetLayoutActor() {
    return layout_actor_;
  }

  std::shared_ptr<shell::ListEngineProxy> GetListEngineProxy() {
    return list_engine_proxy_;
  }

  void SetListEngineProxy(
      std::shared_ptr<shell::ListEngineProxy> list_engine_proxy) {
    list_engine_proxy_ = list_engine_proxy;
  }

  std::shared_ptr<LynxActor<tasm::performance::PerformanceController>>
  GetPerfControllerActor() {
    return perf_controller_actor_;
  }

  base::TaskRunnerManufactor* GetRunners() { return &runners_; }

  void RunOnTasmThread(std::function<void(void)>&& task);

  tasm::LynxGetUIResult GetLynxUI(const tasm::NodeSelectRoot& root,
                                  const tasm::NodeSelectOptions& options);

  /**
   * @brief get  thread strategy
   * @return one of ThreadStrategyForRendering
   */
  uint32_t ThreadStrategy();

  void PreloadLazyBundles(std::vector<std::string> urls);

  /**
   * register a dynamic component with template bundle and url
   */
  void RegisterLazyBundle(std::string url,
                          tasm::LynxTemplateBundle template_bundle);

  void SetEnableBytecode(bool enable, std::string bytecode_source_url);

  void SetAnimationsPending(bool need_pending_ui_op);

  /**
   * Dispatch MessageEvent from platform, currently only dispatching
   * MessageEvent from DevTool.
   */
  void DispatchMessageEvent(fml::RefPtr<runtime::MessageEvent> event);

  // Timing related function.
  void SetTiming(uint64_t us_timestamp, tasm::timing::TimestampKey timing_key,
                 tasm::PipelineID pipeline_id) const;

  const lepus::Value GetAllTimingInfo() const;
  const lepus::Value GetAllPerformanceEntries() const;

  // TODO(kechenglong): should find a better way to set SSR timing data?
  void SetSSRTimingData(std::string url, uint64_t data_size) const;

  // TODO(kechenglong): Temporary API, will be removed after pipelineOptions
  // finished pre-created.
  void ClearPipelineTimingInfo() const;

  void OnPipelineStart(const tasm::PipelineID& pipeline_id,
                       const tasm::PipelineOrigin& pipeline_origin,
                       tasm::timing::TimestampUs pipeline_start_timestamp);
  void ResetTimingBeforeReload() const;

  void AttachEngineToUIThread();

  void DetachEngineFromUIThread();

 protected:
  // use for record app state
  enum class AppState { kUnknown, kForeground, kBackground };

  friend class LynxShellBuilder;
  explicit LynxShell(base::ThreadStrategyForRendering strategy,
                     const ShellOption& shell_option);

  void EnsureTemplateDataThreadSafe(
      const std::shared_ptr<tasm::TemplateData>& template_data);

  void OnThreadStrategyUpdated();

  lepus::Value EnsureGlobalPropsThreadSafe(const lepus::Value& global_props);

  void ResetShouldSendEventToMainThread();

  void OnRuntimeCreate();

  void ConsumeModuleFactory(runtime::js::LynxModuleManager* module_manager);

  // Page memory callbacks can outlive the Shell on the report thread.
  const std::shared_ptr<std::atomic_bool> is_destroyed_ =
      std::make_shared<std::atomic_bool>(false);

  std::shared_ptr<LynxActor<NativeFacade>>
      facade_actor_;  // on platform UI runner

  std::shared_ptr<LynxActor<LynxEngine>> engine_actor_;  // on TASM runner

  std::unique_ptr<base::NotificationCallback> memory_pressure_callback_;

  std::shared_ptr<ListEngineProxy> list_engine_proxy_;

  std::shared_ptr<LynxActor<BTSRuntime>> runtime_actor_;  // on JS runner
  std::shared_ptr<LynxActor<tasm::LayoutContext>>
      layout_actor_;  // on Layout runner

  std::shared_ptr<LynxActor<tasm::performance::PerformanceController>>
      perf_controller_actor_;  // on Reporter runner

  base::TaskRunnerManufactor runners_;

  // TODO(heshan):will move to delegate of LynxRuntime
  std::shared_ptr<runtime::js::InspectorRuntimeObserverNG> runtime_observer_;

  const int32_t instance_id_;
  base::LogContext log_context_;

  bool enable_runtime_ = true;

  std::shared_ptr<LynxCardCacheDataManager> card_cached_data_mgr_ =
      std::make_shared<LynxCardCacheDataManager>();
  std::shared_ptr<TASMOperationQueue> tasm_operation_queue_;
  std::shared_ptr<shell::DynamicUIOperationQueue> ui_operation_queue_;
  tasm::timing::TimingMediator* timing_mediator_{nullptr};          // NOT OWNED
  TasmMediator* tasm_mediator_{nullptr};                            // NOT OWNED
  LayoutMediator* layout_mediator_{nullptr};                        // NOT OWNED
  tasm::performance::PerformanceMediator* perf_mediator_{nullptr};  // NOT OWNED

  std::function<void(std::unique_ptr<BTSRuntime>&)> start_js_runtime_task_;

  // A SSR page will be rendered when LoadSSRData is called.
  // A ssr page will be further hydrated when a load template is called.
  bool hydration_pending_{false};
  bool enable_async_hydration_{false};
  bool bind_with_engine_wrapper_{false};

  base::ThreadStrategyForRendering current_strategy_;

  std::string url_;
  std::string js_group_thread_name_;
  bool enable_js_group_thread_;
  tasm::PageOptions page_options_;
  std::condition_variable tasm_merge_cv_;
  std::mutex tasm_merge_mutex_;
  std::atomic_bool need_wait_for_merge_{false};
  std::shared_ptr<tasm::PropBundleCreator> prop_bundle_creator_ =
      std::make_shared<tasm::PropBundleCreatorDefault>();
  AppState app_state_{AppState::kUnknown};
  // Paused by Pause().
  bool paused_{false};

  std::shared_ptr<EngineThreadSwitch> engine_thread_switch_;

  // Only ref module_manager;
  std::weak_ptr<lynx::runtime::js::LynxModuleManager> weak_module_manager_;

  std::shared_ptr<LayoutResultManager> layout_result_manager_;

  std::optional<base::LogContext> runtime_creation_context_;

 private:
  friend class LynxEngineWrapper;

  // Control animation and List frame scheduling independently of runtime rAF.
  void SetElementVsyncPaused(bool paused);

  void SetPaused(bool paused);

  void SetUrl(const std::string& url);

  void ResetNativeUpdateDataOrderForLoad(
      const std::shared_ptr<tasm::PipelineOptions>& pipeline_options);

  void PublishLogContextToNonEngineHolders(const base::LogContext& context);

  void PublishLogContextIfReady();

  void BindWhiteBoardEngineActor();
  void BuildLynxEngine(
      std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
      std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl>
          platform_layout_context,
      std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context);

  void BuildLayoutActor(const base::LogContext& engine_context,
                        std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl>
                            platform_layout_context);

  void BuildEngineActor(
      const base::LogContext& engine_context,
      std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
      std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl>
          platform_layout_context,
      std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context);

  void OnLynxEngineBuilt(
      std::shared_ptr<tasm::PropBundleCreator> prop_bundle_creator,
      std::unique_ptr<lynx::pub::LynxNativeModuleManager>
          native_module_manager);

  void RegisterNotificationCallbacks();

  std::weak_ptr<runtime::js::JsBundleHolder> GetWeakJsBundleHolder();
  std::weak_ptr<tasm::UIDelegate::WeakFlag> platform_ui_delegate_;
  LynxEngineBuildOptions engine_build_options_;
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_LYNX_SHELL_H_

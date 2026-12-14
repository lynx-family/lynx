// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_LYNX_TEMPLATE_RENDERER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_LYNX_TEMPLATE_RENDERER_H_

#include <node_api.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/log/log_context.h"
#include "base/include/memory/memory_pressure_level.h"
#include "base/include/value/base_value.h"
#include "core/base/lynx_export.h"
#include "core/public/devtool/lynx_devtool_proxy.h"
#include "core/public/devtool/lynx_inspector_owner.h"
#include "core/public/lynx_extension_delegate.h"
#include "core/public/ui_delegate.h"
#include "core/renderer/data/template_data.h"
#include "core/resource/lynx_resource_loader_harmony.h"
#include "core/runtime/js/bindings/modules/harmony/module_factory_harmony.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/services/performance/harmony/performance_controller_harmony.h"
#include "core/shell/lynx_shell.h"
#include "core/shell/update_mode.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_runtime_wrapper.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_white_board_harmony.h"

namespace lynx {

namespace runtime {

namespace js {
class LynxModuleManager;
}
}  // namespace runtime
namespace shell {
class LynxEngineProxy;
class LynxRuntimeProxy;
class LynxShell;
}  // namespace shell
namespace tasm {
class LynxTemplateBundle;
class TemplateData;
class PageConfig;
namespace harmony {
class LynxContext;
}  // namespace harmony
}  // namespace tasm

namespace harmony {

class LynxTemplateRenderer : public devtool::LynxDevToolProxy {
 public:
  LynxTemplateRenderer(napi_env env, napi_value js_this,
                       double display_density);

  virtual ~LynxTemplateRenderer();

  void LoadTemplate(
      const std::string& url, std::vector<uint8_t> source,
      const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
      const std::shared_ptr<lynx::tasm::TemplateData>& template_data,
      bool enable_recycle_template_bundle);
  void ReloadTemplate(
      const std::shared_ptr<tasm::TemplateData>& data,
      const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
      lepus::Value global_props);
  void LoadTemplateBundle(
      const std::string& url, const lynx::tasm::LynxTemplateBundle& bundle,
      const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
      const std::shared_ptr<lynx::tasm::TemplateData>& template_data,
      bool enable_dump_element_tree);
  bool RegisterLazyBundle(const std::string& url,
                          const lynx::tasm::LynxTemplateBundle& bundle);
  void UpdateMetaData(const std::shared_ptr<tasm::TemplateData>& data,
                      lepus::Value global_props,
                      shell::LynxUpdateMode update_mode);
  void UpdateViewport(float width, int width_mode, float height,
                      int height_mode);
  void OnEnterForeground();
  void OnEnterBackground();
  void Pause();
  void Resume();
  void StartLynxRuntime();
  void UpdateScreenMetrics(float width, float height, float display_density);
  void SetWindowInfo(int32_t window_id, int32_t window_left_px,
                     int32_t window_top_px);
  void UpdateGlobalProps(lepus::Value value);
  lepus::Value GetAllTimingInfo() const;
  int32_t GetInstanceId() const;
  bool ShouldSendEventToMainThread() const;
  void UpdateFontScale(float font_scale);
  void UpdateColorScheme(int scheme);
  void SetEnableBytecode(bool enable, std::string source_url);
  lepus::Value GetPageDataByKey(std::vector<std::string> keys);

  void OnLoaded(const std::string& url);
  void SetEmbeddedTiming(const std::string& timing_key, uint64_t timestamp_us,
                         const std::string& pipeline_id);
  void OnLynxEvent(const lepus::Value& event_detail);
  void OnRuntimeReady();
  void OnDataUpdated();
  void OnUpdateDataWithoutChange();
  void OnPageChanged(bool is_first_screen);
  void OnFirstLoadPerfReady(
      const std::unordered_map<int32_t, double>& perf,
      const std::unordered_map<int32_t, std::string>& perf_timing);
  void OnUpdatePerfReady(
      const std::unordered_map<int32_t, double>& perf,
      const std::unordered_map<int32_t, std::string>& perf_timing);
  void OnErrorOccurred(
      int level, int32_t error_code, const std::string& message,
      const std::string& fix_suggestion,
      const std::unordered_map<std::string, std::string>& custom_info,
      bool is_logbox_only, const std::string& root_cause);
  void OnThemeUpdatedByJs(
      const std::unordered_map<std::string, std::string>& theme);
  void OnShouldSendEventToMainThreadChanged(bool enable);
  void OnReloadTemplate(const std::string& url,
                        const std::vector<uint8_t>& source,
                        const std::shared_ptr<tasm::TemplateData>& data);
  void OnTemplateBundleReady(const tasm::LynxTemplateBundle& bundle);
  void OnEventCapture(long target_id, bool is_catch, int64_t event_id);
  void OnEventBubble(long target_id, bool is_catch, int64_t event_id);
  void OnEventFire(long target_id, bool is_stop, int64_t event_id);
  void OnLogContextUpdated(const base::LogContext& context);
  void OnPageConfigDecoded(const std::shared_ptr<tasm::PageConfig>& config);
  lepus::Value TriggerLepusMethod(const std::string& method_name,
                                  const lepus::Value& args);
  void TriggerLepusMethodAsync(const std::string& method_name,
                               const lepus::Value& args);

  // LynxEmbedderProxy
  void ReloadTemplate(const std::string& url,
                      const std::vector<uint8_t>& source,
                      const std::shared_ptr<tasm::TemplateData>& data) override;
  void LoadTemplateFromURL(
      const std::string& url,
      const std::shared_ptr<tasm::TemplateData> init_data = nullptr) override;
  double GetScreenScaleFactor() override;
  void TakeSnapshot(
      size_t max_width, size_t max_height, int quality,
      const std::string& format, float screen_scale_factor,
      const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
      tasm::TakeSnapshotCompletedCallback callback) override;
  int GetNodeForLocation(int x, int y) override;
  bool SetScreenshotMode(const std::string& screen_shot_mode) override;
  std::string GetActualScreenshotMode() override;
  bool ConvertLegacyTouchPoint(double& x, double& y) override;
  std::vector<float> GetRectToWindow() override;
  std::vector<int32_t> GetViewLocationOnScreen() override;
  std::vector<float> GetTransformValue(
      int id, const std::vector<float>& pad_border_margin_layout) override;

  std::string GetLynxUITree() override;
  std::string GetUINodeInfo(int id) override;
  int SetUIStyle(int id, const std::string& name,
                 const std::string& content) override;
  void SetInspectorOwner(devtool::LynxInspectorOwner* owner) override;
  void EmulateTouch(const std::string& event_type, int x, int y,
                    const std::string& button, float delta_x, float delta_y,
                    int modifiers, int click_count) override;

  void DispatchMessageEvent(const devtool::VMEvent& message) override;

  void OnReceiveMessageEvent(const runtime::MessageEvent& event);

  void SetUpLynxShell(
      napi_env env, tasm::UIDelegate* ui_delegate,
      const std::shared_ptr<LynxResourceLoaderHarmony>& resource_loader,
      float width, float height, bool is_host_renderer,
      tasm::performance::PerformanceControllerHarmonyJSWrapper*
          js_perf_controller_wrapper,
      int32_t thread_mode, std::string group_id,
      std::string js_group_thread_name, bool use_quickjs,
      bool enable_js_group_thread, std::vector<std::string> preload_js_paths,
      bool enable_bytecode, std::string bytecode_source_url, bool enable_js,
      std::unique_ptr<ModuleFactoryHarmony> jsbridge_module_factory,
      std::unique_ptr<ModuleFactoryHarmony> main_thread_module_factory,
      LynxRuntimeWrapper* runtime_wrapper, LynxWhiteBoard* white_board,
      bool enable_multi_async_thread, base::LynxEntityId view_id,
      int32_t embedded_mode, bool enable_new_share_group = false,
      bool enable_pending_js_task = false, bool debuggable = false,
      bool has_logic_executor = false);

  static napi_value Init(napi_env env, napi_value exports);
  static napi_value GenerateViewId(napi_env env, napi_callback_info info);
  static napi_value GetBaseTraceBackend(napi_env env, napi_callback_info info);
  static napi_value InitGlobalEnv(napi_env env, napi_callback_info info);
#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
  LYNX_EXPORT_FOR_DEVTOOL static void TrimMemory(
      base::MemoryPressureLevel pressure);
#endif
  static napi_value SetJSVMInitOptions(napi_env env, napi_callback_info info);
  static napi_value SetupHarmonyMessageLoopPromiseMicrotask(
      napi_env env, napi_callback_info info);
  static napi_value RegisterImageService(napi_env env, napi_callback_info info);
  static napi_value SetEmojiResourceFetcher(napi_env env,
                                            napi_callback_info info);
  static napi_value PreloadCommonEmojiResources(napi_env env,
                                                napi_callback_info info);
  static napi_value NativeAttach(napi_env env, napi_callback_info info);
  static napi_value NativeDetach(napi_env env, napi_callback_info info);
  static napi_value NativeReset(napi_env env, napi_callback_info info);
  static napi_value NativeQueryLynxElement(napi_env env,
                                           napi_callback_info info);
  static napi_value SetCacheDirPath(napi_env env, napi_callback_info info);
  static napi_value TraceEventBegin(napi_env env, napi_callback_info info);
  static napi_value TraceEventEnd(napi_env env, napi_callback_info info);
  static napi_value TraceInstant(napi_env env, napi_callback_info info);
  static napi_value NotifyMemoryPressure(napi_env env, napi_callback_info info);
  static napi_value ParserTestBenchRecordData(napi_env env,
                                              napi_callback_info info);
  static napi_value New(napi_env env, napi_callback_info info);
  static napi_value UpdateGlobalProps(napi_env env, napi_callback_info info);
  static napi_value UpdateMetaData(napi_env env, napi_callback_info info);
  static napi_value LoadTemplate(napi_env env, napi_callback_info info);
  static napi_value ReloadTemplate(napi_env env, napi_callback_info info);
  static napi_value LoadTemplateBundle(napi_env env, napi_callback_info info);
  static napi_value RegisterLazyBundle(napi_env env, napi_callback_info info);
  static napi_value UpdateViewport(napi_env env, napi_callback_info info);
  static napi_value UpdateScreenMetrics(napi_env env, napi_callback_info info);
  static napi_value NativeSetWindowInfo(napi_env env, napi_callback_info info);
  static napi_value CallJSFunction(napi_env env, napi_callback_info info);
  static napi_value TriggerEventBus(napi_env env, napi_callback_info info);
  static napi_value SendGlobalEventToMTS(napi_env env, napi_callback_info info);
  static napi_value CallJSApiCallbackWithValue(napi_env env,
                                               napi_callback_info info);
  static napi_value CallJSIntersectionObserver(napi_env env,
                                               napi_callback_info info);
  static napi_value EvaluateScript(napi_env env, napi_callback_info info);
  static napi_value RejectDynamicComponentLoad(napi_env env,
                                               napi_callback_info info);
  static napi_value SendTouchEvent(napi_env env, napi_callback_info info);
  static napi_value SendCustomEvent(napi_env env, napi_callback_info info);
  static napi_value ScrollByListContainer(napi_env env,
                                          napi_callback_info info);
  static napi_value ScrollToPosition(napi_env env, napi_callback_info info);
  static napi_value ScrollStopped(napi_env env, napi_callback_info info);
  static napi_value GetAllTimingInfo(napi_env env, napi_callback_info info);
  static napi_value GetInstanceId(napi_env env, napi_callback_info info);
  static napi_value ShouldSendEventToMainThread(napi_env env,
                                                napi_callback_info info);
  static napi_value UpdateFontScale(napi_env env, napi_callback_info info);
  static napi_value UpdateColorScheme(napi_env env, napi_callback_info info);
  static napi_value NativeSetPlatformConfig(napi_env env,
                                            napi_callback_info info);
  static napi_value NativeSetEnableBytecode(napi_env env,
                                            napi_callback_info info);
  static napi_value GetPageDataByKey(napi_env env, napi_callback_info info);
  static napi_value GetPageDataByKeyAsync(napi_env env,
                                          napi_callback_info info);
  static napi_value SetupExtensionDelegate(napi_env env,
                                           napi_callback_info info);
  static napi_value OnEnterForeground(napi_env env, napi_callback_info info);
  static napi_value OnEnterBackground(napi_env env, napi_callback_info info);
  static napi_value Pause(napi_env env, napi_callback_info info);
  static napi_value Resume(napi_env env, napi_callback_info info);
  static napi_value StartLynxRuntime(napi_env env, napi_callback_info info);
  static napi_value SetSessionStorageItem(napi_env env,
                                          napi_callback_info info);
  static napi_value GetSessionStorageItem(napi_env env,
                                          napi_callback_info info);
  static napi_value SubscribeSessionStorage(napi_env env,
                                            napi_callback_info info);
  static napi_value UnsubscribeSessionStorage(napi_env env,
                                              napi_callback_info info);
  static napi_value GetAllJsSource(napi_env env, napi_callback_info info);
  static napi_value GetAllJsSourceAsync(napi_env env, napi_callback_info info);
  static napi_value TakeHeapSnapshot(napi_env env, napi_callback_info info);
  static napi_value TakeBtsResidualHeapSnapshot(napi_env env,
                                                napi_callback_info info);
  static napi_value InvokeLepusCallback(napi_env env, napi_callback_info info);

  struct WeakFlag : public std::enable_shared_from_this<WeakFlag> {
    explicit WeakFlag(LynxTemplateRenderer* template_renderer)
        : renderer(template_renderer) {}
    std::atomic<LynxTemplateRenderer*> renderer;
  };

 private:
  std::shared_ptr<tasm::harmony::LynxContext> GetHarmonyLynxContext();
  void SyncInspectorOwnerToLynxContext();
  void SyncWindowInfoToLynxContext();

  void MergeGlobalProps(lepus::Value global_props);
  void SetupExtensionDelegate(pub::LynxExtensionDelegate* delegate);
  std::vector<uint8_t> LoadJSSource(const std::string& url);
  std::shared_ptr<tasm::PipelineOptions> ProcessLoadTemplateTimingOption(
      napi_env env, napi_value arg, std::string pipeline_origin);
  void ResetTimingBeforeReload() const;

  napi_env env_;
  napi_ref template_renderer_ref_;
  lepus::Value global_props_;
  float display_density_{1.f};

  std::shared_ptr<shell::LynxEngineProxy> engine_proxy_;
  std::shared_ptr<shell::LynxRuntimeProxy> runtime_proxy_;
  std::shared_ptr<shell::LynxLayoutProxy> layout_proxy_;
  std::shared_ptr<shell::PerfControllerProxy> perf_controller_proxy_;
  std::shared_ptr<shell::LynxShell> shell_;
  tasm::UIDelegate* ui_delegate_{nullptr};
  bool is_host_renderer_{true};
  bool should_send_event_to_main_thread_{true};
  int32_t window_id_{-1};
  int32_t window_left_px_{0};
  int32_t window_top_px_{0};
  std::shared_ptr<LynxResourceLoaderHarmony> resource_loader_;
  std::weak_ptr<LynxResourceLoaderHarmony> runtime_resource_loader_;
  std::weak_ptr<tasm::harmony::LynxContext> lynx_context_;
  std::shared_ptr<WeakFlag> weak_flag_;
  std::recursive_mutex inspector_owner_mutex_;
  std::atomic<devtool::LynxInspectorOwner*> inspector_owner_{nullptr};
  std::unordered_map<int32_t, napi_ref> session_storage_callback_refs_;
};

}  // namespace harmony
}  // namespace lynx
#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_LYNX_TEMPLATE_RENDERER_H_

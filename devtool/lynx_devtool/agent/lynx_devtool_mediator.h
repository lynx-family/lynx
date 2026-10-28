// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_DEVTOOL_MEDIATOR_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_DEVTOOL_MEDIATOR_H_

#include <functional>
#include <memory>
#include <vector>

#include "base/include/fml/task_runner.h"
#include "core/devtool_wrapper/devtool_pool.h"
#include "core/shared_data/white_board_delegate.h"
#include "core/shell/lynx_shell.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "devtool/lynx_devtool/agent/inspector_default_executor.h"
#include "devtool/lynx_devtool/agent/inspector_tasm_executor.h"
#include "devtool/lynx_devtool/agent/inspector_ui_executor.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator_base.h"
#include "devtool/lynx_devtool/native_module/native_module_record_manager.h"
#include "devtool/lynx_devtool/shared_data/white_board_inspector_delegate.h"

namespace lynx {
namespace devtool {

class LynxDevToolNG;
class InspectorJavaScriptDebuggerImpl;
class InspectorLepusDebuggerImpl;

// Why LynxDevToolMediator and InspectorXXExecutor?
//
// 1. Thread Safety and Efficiency: In a multithreaded environment, access to
// shared resources needs to be synchronized to prevent data races and other
// thread safety issues. When Lynx enables multithreading strategies,
// LynxDevToolMediator is responsible for managing all thread dispatches,
// ensuring operations are performed on the correct thread, thus avoiding thread
// safety issues.
//
// 2. Code Readability and Stability: Without a unified thread scheduling,
// thread switching operations might be scattered throughout the code, reducing
// code readability and stability, and making future maintenance and iterations
// challenging. LynxDevToolMediator provides a unified thread scheduling, making
// it more intuitive on which thread the code runs, improving code readability
// and stability.
//
// 3. Decoupling and Modularity: The design of LynxDevToolMediator and
// InspectorXXXExecutor reduces the coupling between components and improves
// code modularity. For example, InspectorXXXAgent, which handles various domain
// CDP messages, only needs to parse CDP method json parameters and then
// dispatch them to the corresponding functions of LynxDevToolMediator for
// execution, without concerning the specific thread scheduling and execution
// details. This makes the code structure clearer and easier to understand and
// maintain.
//
// 4. Flexibility and Scalability: The design of LynxDevToolMediator and
// InspectorXXXExecutor makes the code more flexible and scalable. When new
// features need to be added or existing features need to be modified,
// modifications can be made in the corresponding executor without changing
// other parts of the code.

class LynxDevToolMediator
    : public std::enable_shared_from_this<LynxDevToolMediator>,
      public LynxDevToolMediatorBase {
 public:
  LynxDevToolMediator();
  ~LynxDevToolMediator() override = default;

 public:
  void Init(lynx::shell::LynxShell* shell,
            const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng);
  void Destroy();

  void SetDevToolPlatformFacade(
      const std::shared_ptr<DevToolPlatformFacade>& platform_facade);
  std::shared_ptr<lynx::runtime::js::InspectorRuntimeObserverNG>
  InitWhenBackgroundRuntimeCreated(
      const std::string& group_thread_name,
      const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng);
  void InitWhenMTSRuntimeCreated(
      DevToolPool* devtool_pool,
      const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng);

  void UpdateLepusDebugger(
      const std::shared_ptr<InspectorLepusDebuggerImpl>& debugger);

  void SetRuntimeEnableNeeded(bool enable);
  void OnAttached();

  void SetTag(const std::string& tag);

 public:
  // DOM domain -> tasm executor
  DECLARE_DEVTOOL_METHOD(QuerySelector);
  DECLARE_DEVTOOL_METHOD(GetAttributes);
  DECLARE_DEVTOOL_METHOD(InnerText);
  DECLARE_DEVTOOL_METHOD(QuerySelectorAll);
  DECLARE_DEVTOOL_METHOD(DOM_Enable);
  DECLARE_DEVTOOL_METHOD(DOM_Disable);
  DECLARE_DEVTOOL_METHOD(GetDocument);
  DECLARE_DEVTOOL_METHOD(DescribeNode);
  DECLARE_DEVTOOL_METHOD(GetDocumentWithBoxModel);
  DECLARE_DEVTOOL_METHOD(RequestChildNodes);
  DECLARE_DEVTOOL_METHOD(DOM_GetBoxModel);
  DECLARE_DEVTOOL_METHOD(SetAttributesAsText);
  DECLARE_DEVTOOL_METHOD(MarkUndoableState);
  DECLARE_DEVTOOL_METHOD(PushNodesByBackendIdsToFrontend);
  DECLARE_DEVTOOL_METHOD(RemoveNode);
  DECLARE_DEVTOOL_METHOD(MoveTo);
  DECLARE_DEVTOOL_METHOD(CopyTo);
  DECLARE_DEVTOOL_METHOD(GetOuterHTML);
  DECLARE_DEVTOOL_METHOD(SetOuterHTML);
  DECLARE_DEVTOOL_METHOD(SetInspectedNode);
  DECLARE_DEVTOOL_METHOD(PerformSearch);
  DECLARE_DEVTOOL_METHOD(GetSearchResults);
  DECLARE_DEVTOOL_METHOD(DiscardSearchResults);
  DECLARE_DEVTOOL_METHOD(GetOriginalNodeIndex);
  DECLARE_DEVTOOL_METHOD(GetOriginalNodeSourceInfo);
  DECLARE_DEVTOOL_METHOD(ScrollIntoViewIfNeeded);
  DECLARE_DEVTOOL_METHOD(DOM_Focus);
  DECLARE_DEVTOOL_METHOD(DOMEnableDomTree);
  DECLARE_DEVTOOL_METHOD(DOMDisableDomTree);
  DECLARE_DEVTOOL_METHOD(GetNodeForLocation);

  // CSS domain -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(CSS_Enable);
  DECLARE_DEVTOOL_CDP_METHOD(CSS_Disable);
  DECLARE_DEVTOOL_CDP_METHOD(GetMatchedStylesForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetLayersForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetComputedStyleForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetInlineStylesForNode);
  DECLARE_DEVTOOL_CDP_METHOD(SetStyleTexts);
  DECLARE_DEVTOOL_CDP_METHOD(GetStyleSheetText);
  DECLARE_DEVTOOL_CDP_METHOD(GetBackgroundColors);
  DECLARE_DEVTOOL_CDP_METHOD(SetStyleSheetText);
  DECLARE_DEVTOOL_CDP_METHOD(CreateStyleSheet);
  DECLARE_DEVTOOL_CDP_METHOD(AddRule);
  DECLARE_DEVTOOL_CDP_METHOD(StartRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(UpdateRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(StopRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(GetMediaQueries);
  DECLARE_DEVTOOL_CDP_METHOD(SetMediaText);
  DECLARE_DEVTOOL_CDP_METHOD(SetSupportsText);

  // Performance domain -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(PerformanceEnable);
  DECLARE_DEVTOOL_CDP_METHOD(PerformanceDisable);
  DECLARE_DEVTOOL_CDP_METHOD(getAllTimingInfo);
  DECLARE_DEVTOOL_CDP_METHOD(getAllPerformanceEntries);

  // Input domain -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(EmulateTouchFromMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchTouchEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchKeyEvent);
  DECLARE_DEVTOOL_CDP_METHOD(InsertText);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeTapGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizePinchGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeScrollGesture);

  // Log domain -> devtool executor
  DECLARE_DEVTOOL_CDP_METHOD(LogEnable);
  DECLARE_DEVTOOL_CDP_METHOD(LogDisable);
  DECLARE_DEVTOOL_CDP_METHOD(LogClear);
  // TODO(devtool): Inject a log-event sink in tests and remove this test-only
  // virtual hook.
  virtual void SendLogEntryAddedEvent(
      const lynx::runtime::js::ConsoleMessage& message);

  // Network domain -> devtool executor
  DECLARE_DEVTOOL_CDP_METHOD(NetworkEnable);
  DECLARE_DEVTOOL_CDP_METHOD(NetworkDisable);
  DECLARE_DEVTOOL_CDP_METHOD(NetworkGetResponseBody);
  DECLARE_DEVTOOL_CDP_METHOD(NetworkGetRequestPostData);

  // LynxNativeModule domain -> native module record manager
  DECLARE_DEVTOOL_CDP_METHOD(NativeModuleEnable);
  DECLARE_DEVTOOL_CDP_METHOD(NativeModuleDisable);
  DECLARE_DEVTOOL_CDP_METHOD(NativeModuleGetRecords);
  // Hops a NativeModule record from the JS thread to the DevTool thread and
  // stores it in the per-instance record manager.
  void AddNativeModuleRecord(const lepus::Value& record);

  // Lynx domain
  DECLARE_DEVTOOL_CDP_METHOD(LynxSetLogLevel);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetProperties);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetData);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetComponentId);
  DECLARE_DEVTOOL_CDP_METHOD(LynxSetTraceMode);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetRectToWindow);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetVersion);
  DECLARE_DEVTOOL_CDP_METHOD(LynxTransferData);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetViewLocationOnScreen);
  DECLARE_DEVTOOL_CDP_METHOD(LynxSendEventToVM);
  DECLARE_DEVTOOL_CDP_METHOD(GetScreenshot);

  // GlobalProps domain -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsEnable);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsDisable);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsGet);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsReplace);
  void GlobalPropsChanged();

  // Template domain
  // -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateData);
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateJsInfo);
  // -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateApiInfo);

  // Overlay domain -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(HighlightNode);
  DECLARE_DEVTOOL_CDP_METHOD(HideHighlight);

  // LayerTree domain -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(LayerTreeEnable);
  DECLARE_DEVTOOL_CDP_METHOD(LayerTreeDisable);
  DECLARE_DEVTOOL_CDP_METHOD(CompositingReasons);

  void LynxInvokeUIMethod(const std::shared_ptr<CDPResponder>& responder,
                          const Json::Value& params);

  // Animation domain -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(AnimationEnable);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationDisable);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationGetCurrentTime);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationSeekAnimations);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationSetPaused);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationReleaseAnimations);

  // Page domain
  // -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(StartScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(StopScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(ScreencastFrameAck);
  DECLARE_DEVTOOL_CDP_METHOD(PageEnable);
  DECLARE_DEVTOOL_CDP_METHOD(PageCanEmulate);
  DECLARE_DEVTOOL_CDP_METHOD(PageCanScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(PageGetResourceTree);
  DECLARE_DEVTOOL_CDP_METHOD(PageReload);
  DECLARE_DEVTOOL_CDP_METHOD(PageNavigate);
  // -> tasm executor
  DECLARE_DEVTOOL_CDP_METHOD(PageGetResourceContent);

#if ENABLE_CLAY_INSPECTOR
  void EndCompositingInspection();
  void SetPaintOverlay(const std::shared_ptr<CDPResponder>& responder,
                       tasm::PaintOverlay overlay, bool enabled);
  void QueryCompositing(const std::shared_ptr<CDPResponder>& responder,
                        tasm::CompositingQuery query, uint64_t layer_id = 0);
#endif

  // UITree domain - > ui executor
  DECLARE_DEVTOOL_CDP_METHOD(UITree_Enable);
  DECLARE_DEVTOOL_CDP_METHOD(UITree_Disable);
  DECLARE_DEVTOOL_CDP_METHOD(GetLynxUITree);
  DECLARE_DEVTOOL_CDP_METHOD(GetUIInfoForNode);
  DECLARE_DEVTOOL_CDP_METHOD(SetUIStyle);

  // WhiteBoard domain:
  // When tasm_executor_ is not nullptr, dispatch to tasm_executor_.
  // Otherwise, dispatch to js_debugger_.
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardEnable);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardDisable);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardSetSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardGetSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardRemoveSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardClear);

 public:
  std::shared_ptr<InspectorUIExecutor> GetUIExecutor() { return ui_executor_; }
  std::shared_ptr<InspectorTasmExecutor> GetTasmExecutor() {
    return element_executor_;
  }
  std::shared_ptr<InspectorDefaultExecutor> GetDevToolExecutor() {
    return devtool_executor_;
  }
  const lynx::fml::RefPtr<lynx::fml::TaskRunner>& GetUITaskRunner() const {
    return ui_task_runner_;
  }
  std::weak_ptr<NetworkRequestObserver> GetNetworkRequestObserver() const {
    return devtool_executor_ != nullptr
               ? devtool_executor_->GetNetworkRequestObserver()
               : std::weak_ptr<NetworkRequestObserver>();
  }
  const std::shared_ptr<lynx::devtool::InspectorJavaScriptDebuggerImpl>&
  GetJSDebugger() {
    return js_debugger_;
  }
  const std::shared_ptr<InspectorLepusDebuggerImpl>& GetLepusDebugger() {
    return lepus_debugger_;
  }

 public:
  bool RunOnUIThread(lynx::base::closure&& closure, bool run_now = true);
  void RunOnJSThread(lynx::base::closure&& closure, bool run_now = true);
  bool RunOnTASMThread(lynx::base::closure&& closure, bool run_now = true);
  bool RunOnDevToolThread(lynx::base::closure&& closure, bool run_now = true);

 public:
  void GetBoxModel(const InspectorBoxModelQuery& query,
                   std::function<void(std::vector<double>)> callback);
  void GetBoxModels(
      const std::vector<InspectorBoxModelQuery>& queries,
      std::function<void(std::vector<std::vector<double>>)> callback);
  SLNode* GetLayoutObjectById(int32_t id);
  void GetLayoutTree(int32_t id, std::function<void(std::string)> callback);
  void SendLayoutTree();
  void FlushLayoutTreeForReplayEnd(std::function<void()> callback);
  void SendCDPEvent(const Json::Value& msg);
  void SendCDPEvent(const std::string& msg);
  template <typename MsgType>
  void SendCDPEventImpl(const MsgType& msg);
  void AddCDPEventListener(const std::string& name,
                           const std::shared_ptr<MessageSender>& listener);
  void RemoveCDPEventListener(const std::string& name);
  void DispatchJSMessage(const Json::Value& message);
  void UpdateTarget();

  void SendLayerTreeDidChangeEvent();

  // implemented by ui executor
  void ScrollIntoView(int node_id);
  void Focus(int node_id);
  void PageReload(bool ignore_cache);

  void InitWhiteBoardInspector(
      const std::shared_ptr<tasm::WhiteBoardDelegate>& delegate,
      const std::shared_ptr<WhiteBoardInspectorDelegate>& inspector_delegate);

 private:
  lynx::fml::RefPtr<lynx::fml::TaskRunner> tasm_task_runner_;
  lynx::fml::RefPtr<lynx::fml::TaskRunner> ui_task_runner_;
  lynx::fml::RefPtr<lynx::fml::TaskRunner> js_task_runner_;

  std::shared_ptr<InspectorTasmExecutor> element_executor_;
  std::shared_ptr<InspectorUIExecutor> ui_executor_;
  std::shared_ptr<InspectorDefaultExecutor> devtool_executor_;
  std::shared_ptr<InspectorJavaScriptDebuggerImpl> js_debugger_;
  std::shared_ptr<InspectorLepusDebuggerImpl> lepus_debugger_;
  // Per-instance NativeModule record store; all access happens on the DevTool
  // thread.
  std::shared_ptr<NativeModuleRecordManager> native_module_record_manager_;
  std::weak_ptr<LynxDevToolNG> devtool_wp_;
  std::weak_ptr<tasm::PaintingCtxPlatformRef> painting_context_ref_;
  int view_id_{-1};
  bool fully_initialized_{false};
  bool attached_{false};

  std::unordered_map<std::string, std::shared_ptr<MessageSender>>
      cdp_event_listener_map_;
  std::mutex cdp_event_listener_mutex_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_DEVTOOL_MEDIATOR_H_

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/compiler_specific.h"
#include "base/include/log/logging.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/ui_wrapper/painting/catalyzer.h"
#include "core/renderer/ui_wrapper/painting/painting_context.h"
#include "core/services/replay/replay_controller.h"
#include "devtool/lynx_devtool/agent/hierarchy_observer_impl.h"
#include "devtool/lynx_devtool/agent/inspector_animation_observer_impl.h"
#include "devtool/lynx_devtool/agent/inspector_common_observer_impl.h"
#include "devtool/lynx_devtool/agent/inspector_element_observer_impl.h"
#include "devtool/lynx_devtool/agent/inspector_util.h"
#include "devtool/lynx_devtool/js_debug/js/inspector_java_script_debugger_impl.h"
#include "devtool/lynx_devtool/js_debug/lepus/inspector_lepus_debugger_impl.h"
#include "devtool/lynx_devtool/lynx_devtool_ng.h"
#include "devtool/lynx_devtool/tracing/devtool_trace_event_def.h"

namespace lynx {
namespace devtool {

namespace {

// Use one dispatch function per executor and argument signature. Keeping the
// dispatch and task creation out of line lets the command entry points share
// the generated task code in size-optimized builds.
#define LYNX_DEVTOOL_DECLARE_COMMAND(method) k##method,
#define LYNX_DEVTOOL_RUN_MESSAGE_COMMAND(method) \
  case decltype(command)::k##method:             \
    executor->method(sender, message);           \
    return;
#define LYNX_DEVTOOL_RUN_CDP_COMMAND(method) \
  case decltype(command)::k##method:         \
    executor->method(responder, params);     \
    return;

#define LYNX_DEVTOOL_TASM_MESSAGE_COMMANDS(V) \
  V(QuerySelector)                            \
  V(GetAttributes)                            \
  V(InnerText)                                \
  V(QuerySelectorAll)                         \
  V(DOM_Enable)                               \
  V(DOM_Disable)                              \
  V(GetDocument)                              \
  V(DescribeNode)                             \
  V(GetDocumentWithBoxModel)                  \
  V(RequestChildNodes)                        \
  V(DOM_GetBoxModel)                          \
  V(SetAttributesAsText)                      \
  V(MarkUndoableState)                        \
  V(PushNodesByBackendIdsToFrontend)          \
  V(RemoveNode)                               \
  V(MoveTo)                                   \
  V(CopyTo)                                   \
  V(GetOuterHTML)                             \
  V(SetOuterHTML)                             \
  V(SetInspectedNode)                         \
  V(PerformSearch)                            \
  V(GetSearchResults)                         \
  V(DiscardSearchResults)                     \
  V(GetOriginalNodeIndex)                     \
  V(GetOriginalNodeSourceInfo)                \
  V(ScrollIntoViewIfNeeded)                   \
  V(DOM_Focus)                                \
  V(DOMEnableDomTree)                         \
  V(DOMDisableDomTree)                        \
  V(SetStyleTexts)                            \
  V(AddRule)

enum class TasmMessageCommand : uint8_t {
  LYNX_DEVTOOL_TASM_MESSAGE_COMMANDS(LYNX_DEVTOOL_DECLARE_COMMAND)
};

NO_INLINE void DispatchCommand(InspectorTasmExecutor* executor,
                               TasmMessageCommand command,
                               const std::shared_ptr<MessageSender>& sender,
                               const Json::Value& message) {
  switch (command) {
    LYNX_DEVTOOL_TASM_MESSAGE_COMMANDS(LYNX_DEVTOOL_RUN_MESSAGE_COMMAND)
  }
}

#undef LYNX_DEVTOOL_TASM_MESSAGE_COMMANDS

#define LYNX_DEVTOOL_TASM_COMMANDS(V) \
  V(CSS_Enable)                       \
  V(CSS_Disable)                      \
  V(GetMatchedStylesForNode)          \
  V(GetLayersForNode)                 \
  V(GetComputedStyleForNode)          \
  V(GetInlineStylesForNode)           \
  V(GetStyleSheetText)                \
  V(GetBackgroundColors)              \
  V(SetStyleSheetText)                \
  V(CreateStyleSheet)                 \
  V(StartRuleUsageTracking)           \
  V(UpdateRuleUsageTracking)          \
  V(StopRuleUsageTracking)            \
  V(GetMediaQueries)                  \
  V(SetMediaText)                     \
  V(SetSupportsText)                  \
  V(HighlightNode)                    \
  V(HideHighlight)                    \
  V(LynxInvokeUIMethod)               \
  V(PageGetResourceContent)           \
  V(GlobalPropsEnable)                \
  V(GlobalPropsDisable)               \
  V(GlobalPropsGet)                   \
  V(GlobalPropsReplace)               \
  V(LayerTreeEnable)                  \
  V(LayerTreeDisable)                 \
  V(AnimationEnable)                  \
  V(AnimationDisable)                 \
  V(AnimationGetCurrentTime)          \
  V(AnimationSeekAnimations)          \
  V(AnimationSetPaused)               \
  V(AnimationReleaseAnimations)       \
  V(CompositingReasons)               \
  V(LynxGetProperties)                \
  V(LynxGetData)                      \
  V(LynxGetComponentId)               \
  V(TemplateGetTemplateApiInfo)

enum class TasmCommand : uint8_t {
  LYNX_DEVTOOL_TASM_COMMANDS(LYNX_DEVTOOL_DECLARE_COMMAND)
};

NO_INLINE void DispatchCommand(InspectorTasmExecutor* executor,
                               TasmCommand command,
                               const std::shared_ptr<CDPResponder>& responder,
                               const Json::Value& params) {
  switch (command) { LYNX_DEVTOOL_TASM_COMMANDS(LYNX_DEVTOOL_RUN_CDP_COMMAND) }
}

#undef LYNX_DEVTOOL_TASM_COMMANDS

#define LYNX_DEVTOOL_UI_COMMANDS(V) \
  V(StartScreencast)                \
  V(StopScreencast)                 \
  V(ScreencastFrameAck)             \
  V(PageEnable)                     \
  V(PageCanEmulate)                 \
  V(PageCanScreencast)              \
  V(PageGetResourceTree)            \
  V(PageReload)                     \
  V(PageNavigate)                   \
  V(GetScreenshot)                  \
  V(UITree_Enable)                  \
  V(UITree_Disable)                 \
  V(GetLynxUITree)                  \
  V(GetUIInfoForNode)               \
  V(SetUIStyle)                     \
  V(EmulateTouchFromMouseEvent)     \
  V(DispatchMouseEvent)             \
  V(DispatchTouchEvent)             \
  V(InsertText)                     \
  V(DispatchKeyEvent)               \
  V(SynthesizeTapGesture)           \
  V(SynthesizePinchGesture)         \
  V(SynthesizeScrollGesture)        \
  V(PerformanceEnable)              \
  V(PerformanceDisable)             \
  V(getAllTimingInfo)               \
  V(getAllPerformanceEntries)       \
  V(LynxSetLogLevel)                \
  V(LynxGetRectToWindow)            \
  V(LynxTransferData)               \
  V(LynxGetViewLocationOnScreen)    \
  V(LynxSendEventToVM)              \
  V(TemplateGetTemplateData)        \
  V(TemplateGetTemplateJsInfo)

enum class UICommand : uint8_t {
  LYNX_DEVTOOL_UI_COMMANDS(LYNX_DEVTOOL_DECLARE_COMMAND)
};

NO_INLINE void DispatchCommand(InspectorUIExecutor* executor, UICommand command,
                               const std::shared_ptr<CDPResponder>& responder,
                               const Json::Value& params) {
  switch (command) { LYNX_DEVTOOL_UI_COMMANDS(LYNX_DEVTOOL_RUN_CDP_COMMAND) }
}

#undef LYNX_DEVTOOL_UI_COMMANDS

#define LYNX_DEVTOOL_DEFAULT_COMMANDS(V) \
  V(LogEnable)                           \
  V(LogDisable)                          \
  V(LogClear)                            \
  V(NetworkEnable)                       \
  V(NetworkDisable)                      \
  V(NetworkGetResponseBody)              \
  V(NetworkGetRequestPostData)           \
  V(LynxSetTraceMode)                    \
  V(LynxGetVersion)

enum class DevToolCommand : uint8_t {
  LYNX_DEVTOOL_DEFAULT_COMMANDS(LYNX_DEVTOOL_DECLARE_COMMAND)
};

NO_INLINE void DispatchCommand(InspectorDefaultExecutor* executor,
                               DevToolCommand command,
                               const std::shared_ptr<CDPResponder>& responder,
                               const Json::Value& params) {
  switch (command) {
    LYNX_DEVTOOL_DEFAULT_COMMANDS(LYNX_DEVTOOL_RUN_CDP_COMMAND)
  }
}

#undef LYNX_DEVTOOL_DEFAULT_COMMANDS

#define LYNX_DEVTOOL_WHITE_BOARD_COMMANDS(V) \
  V(WhiteBoardEnable)                        \
  V(WhiteBoardDisable)                       \
  V(WhiteBoardSetSharedData)                 \
  V(WhiteBoardGetSharedData)                 \
  V(WhiteBoardRemoveSharedData)              \
  V(WhiteBoardClear)

enum class WhiteBoardCommand : uint8_t {
  LYNX_DEVTOOL_WHITE_BOARD_COMMANDS(LYNX_DEVTOOL_DECLARE_COMMAND)
};

template <typename Executor>
NO_INLINE void DispatchCommand(Executor* executor, WhiteBoardCommand command,
                               const std::shared_ptr<CDPResponder>& responder,
                               const Json::Value& params) {
  switch (command) {
    LYNX_DEVTOOL_WHITE_BOARD_COMMANDS(LYNX_DEVTOOL_RUN_CDP_COMMAND)
  }
}

#undef LYNX_DEVTOOL_WHITE_BOARD_COMMANDS

#undef LYNX_DEVTOOL_RUN_CDP_COMMAND
#undef LYNX_DEVTOOL_RUN_MESSAGE_COMMAND
#undef LYNX_DEVTOOL_DECLARE_COMMAND

enum class TasmNotification : uint8_t {
  kGlobalPropsChanged,
  kSendLayerTreeDidChangeEvent,
  kSendLayoutTree,
};

NO_INLINE void DispatchCommand(InspectorTasmExecutor* executor,
                               TasmNotification command) {
  switch (command) {
    case TasmNotification::kGlobalPropsChanged:
      executor->GlobalPropsChanged();
      return;
    case TasmNotification::kSendLayerTreeDidChangeEvent:
      executor->SendLayerTreeDidChangeEvent();
      return;
    case TasmNotification::kSendLayoutTree:
      executor->SendLayoutTree();
      return;
  }
}

enum class UIElementCommand : uint8_t {
  kScrollIntoView,
  kFocus,
};

NO_INLINE void DispatchCommand(InspectorUIExecutor* executor,
                               UIElementCommand command, int node_id) {
  switch (command) {
    case UIElementCommand::kScrollIntoView:
      executor->ScrollIntoView(node_id);
      return;
    case UIElementCommand::kFocus:
      executor->Focus(node_id);
      return;
  }
}

NO_INLINE void RunTaskOnRunner(const fml::RefPtr<fml::TaskRunner>& runner,
                               base::closure&& task, bool run_now) {
  if (run_now) {
    fml::TaskRunner::RunNowOrPostTask(runner, std::move(task));
  } else {
    runner->PostTask(std::move(task));
  }
}

template <typename Executor, typename Command, typename... Args>
NO_INLINE bool ScheduleCommandWithMode(
    const fml::RefPtr<fml::TaskRunner>& runner, bool run_now,
    const std::shared_ptr<Executor>& executor, Command command,
    const Args&... args) {
  if (!runner) {
    return false;
  }
  RunTaskOnRunner(
      runner,
      [executor = executor, command, args...] {
        DispatchCommand(executor.get(), command, args...);
      },
      run_now);
  return true;
}

template <typename Executor, typename Command, typename... Args>
bool ScheduleCommand(const fml::RefPtr<fml::TaskRunner>& runner,
                     const std::shared_ptr<Executor>& executor, Command command,
                     const Args&... args) {
  return ScheduleCommandWithMode(runner, true, executor, command, args...);
}

NO_INLINE void SendCommandError(const std::shared_ptr<CDPResponder>& responder,
                                CDPErrorCode code, const char* message) {
  responder->SendError(code, message);
}

template <typename Executor, typename Command>
NO_INLINE void ScheduleCommandOrReply(
    const fml::RefPtr<fml::TaskRunner>& runner,
    const std::shared_ptr<Executor>& executor, Command command,
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params,
    CDPErrorCode code, const char* message, bool require_executor = false) {
  if ((require_executor && !executor) ||
      !ScheduleCommand(runner, executor, command, responder, params)) {
    SendCommandError(responder, code, message);
  }
}

NO_INLINE void ScheduleWhiteBoardCommand(
    const fml::RefPtr<fml::TaskRunner>& tasm_runner,
    const std::shared_ptr<InspectorTasmExecutor>& tasm_executor,
    const fml::RefPtr<fml::TaskRunner>& js_runner,
    const std::shared_ptr<InspectorJavaScriptDebuggerImpl>& js_debugger,
    WhiteBoardCommand command, const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& params) {
  if (tasm_runner) {
    ScheduleCommand(tasm_runner, tasm_executor, command, responder, params);
  } else {
    ScheduleCommand(js_runner, js_debugger, command, responder, params);
  }
}

int GenerateViewId() {
  static base::NoDestructor<std::atomic<int>> id{1};
  return (*id)++;
}

template <typename T>
void RunCallbackOnTasmThread(
    const lynx::fml::RefPtr<lynx::fml::TaskRunner>& runner,
    std::function<void(T)> callback, T value) {
  if (!runner || runner->RunsTasksOnCurrentThread()) {
    callback(std::move(value));
    return;
  }
  runner->PostTask(
      [callback = std::move(callback), value = std::move(value)]() mutable {
        callback(std::move(value));
      });
}

}  // namespace

LynxDevToolMediator::LynxDevToolMediator() { view_id_ = GenerateViewId(); }

void LynxDevToolMediator::Init(
    lynx::shell::LynxShell* shell,
    const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng) {
  devtool_wp_ = lynx_devtool_ng;
  if (ui_executor_) {
    ui_executor_->ResetInputHandler();
  }

  auto* runners = shell->GetRunners();
  tasm::TemplateAssembler* tasm = shell->GetTasm();
  tasm_task_runner_ = runners->GetTASMTaskRunner();
  js_task_runner_ = runners->GetJSTaskRunner();

  // Capture the platform ref during initialization rather than accessing the
  // TASM-owned painting context from subsequent UI-thread queries.
  auto* painting_context = tasm->page_proxy()
                               ->element_manager()
                               ->catalyzer()
                               ->painting_context()
                               ->impl();
  painting_context_ref_ =
      painting_context ? painting_context->GetPlatformRef() : nullptr;

  ui_task_runner_ = runners->GetUITaskRunner();

  // Preserve domain enabled states across reloads.
  bool white_board_enabled = false;
  bool global_props_enabled = false;
  bool animation_enabled = false;
  uint64_t last_global_props_timestamp = 0;
  if (element_executor_ != nullptr) {
    white_board_enabled = element_executor_->IsWhiteBoardEnabled();
    global_props_enabled = element_executor_->IsGlobalPropsEnabled();
    last_global_props_timestamp =
        element_executor_->GetLastGlobalPropsTimestamp();
    animation_enabled = element_executor_->IsAnimationEnabled();
  }
  element_executor_ = std::make_shared<InspectorTasmExecutor>(
      shared_from_this(), tasm, view_id_);
  element_executor_->SetLastGlobalPropsTimestamp(last_global_props_timestamp);
  element_executor_->SetGlobalPropsEnabled(global_props_enabled);
  element_executor_->SetAnimationEnabled(animation_enabled);
  ui_executor_ = std::make_shared<InspectorUIExecutor>(shared_from_this());
  ui_executor_->SetShell(shell);
  if (!devtool_executor_) {
    devtool_executor_ =
        std::make_shared<InspectorDefaultExecutor>(shared_from_this());
  }
  if (fully_initialized_) {
    RunOnDevToolThread([executor = devtool_executor_]() { executor->Reset(); });
  }
  if (js_debugger_ == nullptr) {
    js_debugger_ = std::make_shared<InspectorJavaScriptDebuggerImpl>(
        shared_from_this(), view_id_);
  }
  if (lepus_debugger_ == nullptr) {
    lepus_debugger_ =
        std::make_shared<InspectorLepusDebuggerImpl>(shared_from_this());
    int64_t record_id = reinterpret_cast<int64_t>(shell);
    lepus_debugger_->SetRecordID(record_id);
  }
  if (native_module_record_manager_ == nullptr) {
    native_module_record_manager_ =
        std::make_shared<NativeModuleRecordManager>(shared_from_this());
  }

  // shell set element observer in tasm thread;
  shell->SetInspectorElementObserver(
      std::make_shared<InspectorElementObserverImpl>(element_executor_));
  // Install the Animation CDP observer on the TASM thread.
  shell->SetInspectorAnimationObserver(
      std::make_shared<InspectorAnimationObserverImpl>(element_executor_,
                                                       shared_from_this()));
  shell->SetHierarchyObserver(
      std::make_shared<lynx::devtool::HierarchyObserverImpl>(ui_executor_));
  auto runtime_observer = js_debugger_->GetInspectorRuntimeObserver();
  runtime_observer->SetDevToolMediator(shared_from_this());
  shell->SetInspectorRuntimeObserver(runtime_observer);
  auto lepus_observer = lepus_debugger_->GetInspectorLepusObserver();
  // A logic executor skips per-view BTS runtime creation, so the runtime flag
  // should ideally be false. Keep it unchanged for now: hosts also use
  // LynxTemplateRender's enableJSRuntime to gate global events, and changing
  // the propagated runtime flag requires auditing its internal consumers.
  // Enable direct Lepus console forwarding here to fix DevTool without changing
  // those runtime semantics.
  // TODO: Make the runtime flag reflect per-view runtime availability after
  // decoupling global-event delivery and auditing the remaining consumers.
  lepus_observer->SetConsolePostNeeded(
      !shell->IsRuntimeEnabled() || shell->GetPageOptions().HasLogicExecutor());
  lepus_observer->SetDevToolMediator(shared_from_this());
  tasm->SetLepusObserver(lepus_observer);
  auto common_observer =
      std::make_shared<lynx::devtool::InspectorCommonObserverImpl>(
          lynx_devtool_ng->GetCurrentSender(), shared_from_this());
  tasm->SetInspectorCommonObserver(common_observer);
  tasm::replay::ReplayController::SetDevToolObserver(common_observer);

  auto white_board_delegate = tasm->GetWhiteBoardDelegate();
  if (white_board_delegate != nullptr) {
    const auto& inspector_delegate =
        element_executor_->GetWhiteBoardInspectorDelegate();
    InitWhiteBoardInspector(white_board_delegate, inspector_delegate);
    element_executor_->SetWhiteBoardEnabled(white_board_enabled);
  }

  // When using background runtime, `OnAttached()` is called before `Init()`, so
  // `lepus_debugger_` is not initialized at this time. Therefore, we need to
  // call `OnAttached()` again.
  if (attached_) {
    OnAttached();
  }

  fully_initialized_ = true;
}

void LynxDevToolMediator::SetDevToolPlatformFacade(
    const std::shared_ptr<DevToolPlatformFacade>& platform_facade) {
  if (platform_facade) {
    platform_facade->SetPaintingContextRef(painting_context_ref_.lock());
  }
  if (ui_executor_) {
    ui_executor_->SetDevToolPlatformFacade(platform_facade);
  }
  if (js_debugger_) {
    js_debugger_->SetDevToolPlatformFacade(platform_facade);
  }
  if (devtool_executor_) {
    devtool_executor_->SetDevToolPlatformFacade(platform_facade);
  }
  if (lepus_debugger_) {
    lepus_debugger_->SetDevToolPlatformFacade(platform_facade);
  }
  if (element_executor_) {
    element_executor_->SetDevToolPlatformFacade(platform_facade);
  }
}

std::shared_ptr<lynx::runtime::js::InspectorRuntimeObserverNG>
LynxDevToolMediator::InitWhenBackgroundRuntimeCreated(
    const std::string& group_thread_name,
    const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng) {
  devtool_wp_ = lynx_devtool_ng;
  js_task_runner_ =
      lynx::base::TaskRunnerManufactor::GetJSRunner(group_thread_name);
  if (js_debugger_ == nullptr) {
    js_debugger_ =
        std::make_shared<lynx::devtool::InspectorJavaScriptDebuggerImpl>(
            shared_from_this(), view_id_);
  }
  if (!devtool_executor_) {
    devtool_executor_ =
        std::make_shared<InspectorDefaultExecutor>(shared_from_this());
  }
  if (native_module_record_manager_ == nullptr) {
    native_module_record_manager_ =
        std::make_shared<NativeModuleRecordManager>(shared_from_this());
  }
  auto runtime_observer = js_debugger_->GetInspectorRuntimeObserver();

  runtime_observer->SetDevToolMediator(shared_from_this());
  return runtime_observer;
}

void LynxDevToolMediator::InitWhenMTSRuntimeCreated(
    DevToolPool* devtool_pool,
    const std::shared_ptr<LynxDevToolNG>& lynx_devtool_ng) {
  devtool_wp_ = lynx_devtool_ng;
  if (lepus_debugger_ == nullptr) {
    lepus_debugger_ =
        std::make_shared<InspectorLepusDebuggerImpl>(shared_from_this());
    lepus_debugger_->SetPreExecute(true);
  }
  auto lepus_observer = lepus_debugger_->GetInspectorLepusObserver();
  lepus_observer->SetDevToolMediator(shared_from_this());
  if (devtool_pool != nullptr) {
    devtool_pool->AddLepusObserver(lepus_observer);
  }
  if (!devtool_executor_) {
    devtool_executor_ =
        std::make_shared<InspectorDefaultExecutor>(shared_from_this());
  }
}

void LynxDevToolMediator::UpdateLepusDebugger(
    const std::shared_ptr<InspectorLepusDebuggerImpl>& debugger) {
  lepus_debugger_ = debugger;
  lepus_debugger_->SetPreExecute(false);
}

void LynxDevToolMediator::OnAttached() {
  attached_ = true;
  if (js_debugger_ != nullptr) {
    js_debugger_->OnAttached();
  }
  if (lepus_debugger_ != nullptr) {
    lepus_debugger_->OnAttached();
  }
}

void LynxDevToolMediator::SetTag(const std::string& tag) {
  if (js_debugger_ != nullptr) {
    auto runtime_observer = js_debugger_->GetInspectorRuntimeObserver();
    runtime_observer->SetTag(tag);
  }
}

// DOM protocol
void LynxDevToolMediator::QuerySelector(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kQuerySelector, sender, message);
}

void LynxDevToolMediator::GetAttributes(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetAttributes, sender, message);
}

void LynxDevToolMediator::InnerText(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kInnerText, sender, message);
}

void LynxDevToolMediator::QuerySelectorAll(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kQuerySelectorAll, sender, message);
}

void LynxDevToolMediator::DOM_Enable(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOM_Enable, sender, message);
}

void LynxDevToolMediator::DOM_Disable(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOM_Disable, sender, message);
}

void LynxDevToolMediator::GetDocument(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetDocument, sender, message);
}

void LynxDevToolMediator::DescribeNode(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDescribeNode, sender, message);
}

void LynxDevToolMediator::GetDocumentWithBoxModel(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetDocumentWithBoxModel, sender,
                  message);
}

void LynxDevToolMediator::RequestChildNodes(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kRequestChildNodes, sender, message);
}

void LynxDevToolMediator::DOM_GetBoxModel(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOM_GetBoxModel, sender, message);
}

void LynxDevToolMediator::SetAttributesAsText(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kSetAttributesAsText, sender, message);
}

void LynxDevToolMediator::MarkUndoableState(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kMarkUndoableState, sender, message);
}

void LynxDevToolMediator::PushNodesByBackendIdsToFrontend(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kPushNodesByBackendIdsToFrontend, sender,
                  message);
}

void LynxDevToolMediator::RemoveNode(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kRemoveNode, sender, message);
}

void LynxDevToolMediator::MoveTo(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kMoveTo, sender, message);
}

void LynxDevToolMediator::CopyTo(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kCopyTo, sender, message);
}

void LynxDevToolMediator::GetOuterHTML(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetOuterHTML, sender, message);
}

void LynxDevToolMediator::SetOuterHTML(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kSetOuterHTML, sender, message);
}

void LynxDevToolMediator::SetInspectedNode(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kSetInspectedNode, sender, message);
}

void LynxDevToolMediator::PerformSearch(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kPerformSearch, sender, message);
}

void LynxDevToolMediator::GetSearchResults(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetSearchResults, sender, message);
}

void LynxDevToolMediator::DiscardSearchResults(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDiscardSearchResults, sender, message);
}

void LynxDevToolMediator::GetOriginalNodeIndex(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetOriginalNodeIndex, sender, message);
}

void LynxDevToolMediator::GetOriginalNodeSourceInfo(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kGetOriginalNodeSourceInfo, sender,
                  message);
}

void LynxDevToolMediator::GetNodeForLocation(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  if (ui_task_runner_) {
    RunOnTaskRunner(ui_task_runner_,
                    [ui_executor = ui_executor_, sender, message]() {
                      ui_executor->GetNodeForLocation(sender, message);
                    });
  }
}

void LynxDevToolMediator::ScrollIntoViewIfNeeded(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kScrollIntoViewIfNeeded, sender, message);
}

void LynxDevToolMediator::DOM_Focus(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOM_Focus, sender, message);
}

void LynxDevToolMediator::DOMEnableDomTree(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOMEnableDomTree, sender, message);
}

void LynxDevToolMediator::DOMDisableDomTree(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kDOMDisableDomTree, sender, message);
}

void LynxDevToolMediator::ScrollIntoView(int node_id) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UIElementCommand::kScrollIntoView, node_id);
}

void LynxDevToolMediator::Focus(int node_id) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UIElementCommand::kFocus,
                  node_id);
}

void LynxDevToolMediator::PageReload(bool ignore_cache) {
  RunOnUIThread([executor = ui_executor_, ignore_cache] {
    executor->PageReload(ignore_cache);
  });
}

// CSS protocol
void LynxDevToolMediator::CSS_Enable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor, TasmCommand::kCSS_Enable,
                         responder, params, CDPErrorCode::ServerError,
                         "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::CSS_Disable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor, TasmCommand::kCSS_Disable,
                         responder, params, CDPErrorCode::ServerError,
                         "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::GetMatchedStylesForNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kGetMatchedStylesForNode,
      responder, params, CDPErrorCode::ServerError, "CSS target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::GetLayersForNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kGetLayersForNode, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::GetComputedStyleForNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kGetComputedStyleForNode,
      responder, params, CDPErrorCode::ServerError, "CSS target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::GetInlineStylesForNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kGetInlineStylesForNode,
      responder, params, CDPErrorCode::ServerError, "CSS target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::SetStyleTexts(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kSetStyleTexts, sender, message);
}

void LynxDevToolMediator::GetStyleSheetText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kGetStyleSheetText, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::GetBackgroundColors(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kGetBackgroundColors, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::SetStyleSheetText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kSetStyleSheetText, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::CreateStyleSheet(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kCreateStyleSheet, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::AddRule(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmMessageCommand::kAddRule, sender, message);
}

void LynxDevToolMediator::StartRuleUsageTracking(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kStartRuleUsageTracking,
      responder, params, CDPErrorCode::ServerError, "CSS target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::UpdateRuleUsageTracking(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kUpdateRuleUsageTracking,
      responder, params, CDPErrorCode::ServerError, "CSS target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::StopRuleUsageTracking(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kStopRuleUsageTracking, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::GetMediaQueries(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kGetMediaQueries, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::SetMediaText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kSetMediaText, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::SetSupportsText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor,
                         TasmCommand::kSetSupportsText, responder, params,
                         CDPErrorCode::ServerError, "CSS target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::HighlightNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kHighlightNode, responder, params);
}

void LynxDevToolMediator::HideHighlight(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kHideHighlight, responder, params);
}

void LynxDevToolMediator::Destroy() {
#if ENABLE_CLAY_INSPECTOR
  EndCompositingInspection();
#endif
  if (ui_executor_) {
    ui_executor_->ResetInputHandler();
  }

  // Must be called before destructing, because in the destructor of
  // InspectorJavaScriptDebuggerImpl, we will post a task to the JS thread by
  // using the weak_ptr of LynxDevToolMediator saved in it.
  if (js_debugger_ != nullptr) {
    js_debugger_->StopDebug();
    js_debugger_.reset();
  }
}

void LynxDevToolMediator::DispatchJSMessage(const Json::Value& message) {
  if (message.isMember(kKeySessionId) && lepus_debugger_ != nullptr) {
    std::string msg = message.toStyledString();
    TRACE_EVENT(LYNX_TRACE_CATEGORY_DEVTOOL,
                LYNX_DEVTOOL_MEDIATOR_DISPATCH_MTS_MESSAGE, "msg", msg);
    lepus_debugger_->DispatchMessage(msg, message[kKeySessionId].asString());
  } else if (js_debugger_ != nullptr) {
    std::string msg = message.toStyledString();
    TRACE_EVENT(LYNX_TRACE_CATEGORY_DEVTOOL,
                LYNX_DEVTOOL_MEDIATOR_DISPATCH_BTS_MESSAGE, "msg", msg);
    js_debugger_->DispatchMessage(msg);
  }
}

void LynxDevToolMediator::UpdateTarget() {
  if (lepus_debugger_ != nullptr) {
    lepus_debugger_->UpdateTarget();
  }
}

void LynxDevToolMediator::SetRuntimeEnableNeeded(bool enable) {
  CHECK_NULL_AND_LOG_RETURN(js_debugger_, "js_debugger_ is null");
  js_debugger_->SetRuntimeEnableNeeded(enable);
}

void LynxDevToolMediator::RunOnJSThread(lynx::base::closure&& closure,
                                        bool run_now) {
  RunOnTaskRunner(js_task_runner_, std::move(closure), run_now);
}

bool LynxDevToolMediator::RunOnTASMThread(lynx::base::closure&& closure,
                                          bool run_now) {
  if (tasm_task_runner_) {
    RunOnTaskRunner(tasm_task_runner_, std::move(closure), run_now);
    return true;
  }
  return false;
}

void LynxDevToolMediator::LynxInvokeUIMethod(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kLynxInvokeUIMethod, responder,
      params, CDPErrorCode::InternalError, "The TASM thread is not available",
      /*require_executor=*/true);
}

bool LynxDevToolMediator::RunOnUIThread(lynx::base::closure&& closure,
                                        bool run_now) {
  if (ui_task_runner_) {
    RunOnTaskRunner(ui_task_runner_, std::move(closure), run_now);
    return true;
  }
  return false;
}

bool LynxDevToolMediator::RunOnDevToolThread(lynx::base::closure&& closure,
                                             bool run_now) {
  if (default_task_runner_) {
    RunOnTaskRunner(default_task_runner_, std::move(closure), run_now);
    return true;
  }
  return false;
}

void LynxDevToolMediator::StartScreencast(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kStartScreencast,
                  responder, params);
}

void LynxDevToolMediator::StopScreencast(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kStopScreencast,
                  responder, params);
}

void LynxDevToolMediator::ScreencastFrameAck(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kScreencastFrameAck,
                  responder, params);
}

void LynxDevToolMediator::PageEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kPageEnable,
                  responder, params);
}

void LynxDevToolMediator::PageCanEmulate(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kPageCanEmulate,
                  responder, params);
}

void LynxDevToolMediator::PageCanScreencast(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kPageCanScreencast,
                  responder, params);
}

void LynxDevToolMediator::PageGetResourceContent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kPageGetResourceContent, responder, params);
}

void LynxDevToolMediator::PageGetResourceTree(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kPageGetResourceTree, responder, params);
}

void LynxDevToolMediator::PageReload(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kPageReload,
                  responder, params);
}

void LynxDevToolMediator::PageNavigate(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kPageNavigate,
                  responder, params);
}

void LynxDevToolMediator::GetScreenshot(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(ui_task_runner_, executor, UICommand::kGetScreenshot,
                         responder, params, CDPErrorCode::ServerError,
                         "Lynx target is unavailable",
                         /*require_executor=*/true);
}

#if ENABLE_CLAY_INSPECTOR
void LynxDevToolMediator::EndCompositingInspection() {
  RunOnUIThread([ref = painting_context_ref_] {
    if (auto renderer = ref.lock())
      renderer->QueryCompositing(tasm::CompositingQuery::kEndInspection, 0);
  });
}

void LynxDevToolMediator::SetPaintOverlay(
    const std::shared_ptr<CDPResponder>& responder, tasm::PaintOverlay overlay,
    bool enabled) {
  if (!RunOnUIThread([ref = painting_context_ref_, responder, overlay,
                      enabled] {
        auto renderer = ref.lock();
        if (renderer && renderer->SetPaintOverlay(overlay, enabled)) {
          responder->SendSuccess();
        } else {
          responder->SendError(CDPErrorCode::ServerError,
                               "Paint overlay is unavailable on this target");
        }
      })) {
    responder->SendError(CDPErrorCode::ServerError, "UI thread unavailable");
  }
}

void LynxDevToolMediator::QueryCompositing(
    const std::shared_ptr<CDPResponder>& responder,
    tasm::CompositingQuery query, uint64_t layer_id) {
  if (!RunOnUIThread([ref = painting_context_ref_, self = shared_from_this(),
                      responder, query, layer_id] {
        auto renderer = ref.lock();
        if (!renderer) {
          responder->SendError(CDPErrorCode::ServerError,
                               "Compositing target is unavailable");
          return;
        }
        auto data = renderer->QueryCompositing(query, layer_id);
        if (data.empty()) {
          responder->SendError(
              CDPErrorCode::ServerError,
              "This renderer or SDK does not expose Clay compositing.");
          return;
        }
        // Keep JSON parsing (especially the base64 atlas) off the UI thread.
        if (!self->RunOnDevToolThread([responder, data = std::move(data)] {
              Json::Value result;
              Json::Reader reader;
              if (!reader.parse(data, result, false) || !result.isObject()) {
                responder->SendError(CDPErrorCode::InternalError,
                                     "Invalid Compositing response");
              } else if (result.isMember("error") &&
                         result["error"].isString()) {
                responder->SendError(CDPErrorCode::ServerError,
                                     result["error"].asString());
              } else {
                responder->SendSuccess(std::move(result));
              }
            })) {
          responder->SendError(CDPErrorCode::ServerError,
                               "Compositing target is unavailable");
        }
      })) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Compositing target is unavailable");
  }
}
#endif

void LynxDevToolMediator::UITree_Enable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kUITree_Enable, responder,
      params, CDPErrorCode::ServerError, "UITree target is unavailable");
}

void LynxDevToolMediator::UITree_Disable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kUITree_Disable, responder,
      params, CDPErrorCode::ServerError, "UITree target is unavailable");
}

void LynxDevToolMediator::GetLynxUITree(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kGetLynxUITree, responder,
      params, CDPErrorCode::ServerError, "UITree target is unavailable");
}

void LynxDevToolMediator::GetUIInfoForNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kGetUIInfoForNode, responder,
      params, CDPErrorCode::ServerError, "UITree target is unavailable");
}

void LynxDevToolMediator::SetUIStyle(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(ui_task_runner_, ui_executor_, UICommand::kSetUIStyle,
                         responder, params, CDPErrorCode::ServerError,
                         "UITree target is unavailable");
}

void LynxDevToolMediator::GlobalPropsEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(tasm_task_runner_, element_executor_,
                         TasmCommand::kGlobalPropsEnable, responder, params,
                         CDPErrorCode::ServerError,
                         "GlobalProps target is unavailable");
}

void LynxDevToolMediator::GlobalPropsDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(tasm_task_runner_, element_executor_,
                         TasmCommand::kGlobalPropsDisable, responder, params,
                         CDPErrorCode::ServerError,
                         "GlobalProps target is unavailable");
}

void LynxDevToolMediator::GlobalPropsGet(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(tasm_task_runner_, element_executor_,
                         TasmCommand::kGlobalPropsGet, responder, params,
                         CDPErrorCode::ServerError,
                         "GlobalProps target is unavailable");
}

void LynxDevToolMediator::GlobalPropsReplace(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(tasm_task_runner_, element_executor_,
                         TasmCommand::kGlobalPropsReplace, responder, params,
                         CDPErrorCode::ServerError,
                         "GlobalProps target is unavailable");
}

void LynxDevToolMediator::GlobalPropsChanged() {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmNotification::kGlobalPropsChanged);
}

void LynxDevToolMediator::WhiteBoardEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardEnable, responder, params);
}

void LynxDevToolMediator::WhiteBoardDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardDisable, responder, params);
}

void LynxDevToolMediator::WhiteBoardSetSharedData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardSetSharedData, responder, params);
}

void LynxDevToolMediator::WhiteBoardGetSharedData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardGetSharedData, responder, params);
}

void LynxDevToolMediator::WhiteBoardRemoveSharedData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardRemoveSharedData, responder, params);
}

void LynxDevToolMediator::WhiteBoardClear(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleWhiteBoardCommand(
      tasm_task_runner_, element_executor_, js_task_runner_, js_debugger_,
      WhiteBoardCommand::kWhiteBoardClear, responder, params);
}

void LynxDevToolMediator::SendCDPEvent(const Json::Value& msg) {
  SendCDPEventImpl(msg);
}

void LynxDevToolMediator::SendCDPEvent(const std::string& msg) {
  SendCDPEventImpl(msg);
}

template <typename MsgType>
void LynxDevToolMediator::SendCDPEventImpl(const MsgType& msg) {
  auto devtool = devtool_wp_.lock();
  CHECK_NULL_AND_LOG_RETURN(devtool, "devtool is null");
  devtool->GetMessageSender()->SendMessage("CDP", msg);

  // send cdp event message to the SDK-side listener
  std::lock_guard<std::mutex> lock(cdp_event_listener_mutex_);
  for (auto& listener : cdp_event_listener_map_) {
    listener.second->SendMessage("CDP", msg);
  }
}

void LynxDevToolMediator::AddCDPEventListener(
    const std::string& name, const std::shared_ptr<MessageSender>& listener) {
  std::lock_guard<std::mutex> lock(cdp_event_listener_mutex_);
  auto it = cdp_event_listener_map_.find(name);
  if (it != cdp_event_listener_map_.end()) {
    LOGI("CDPEventListener has exists:" << it->first);
  }
  cdp_event_listener_map_[name] = listener;
}

void LynxDevToolMediator::RemoveCDPEventListener(const std::string& name) {
  LOGI("RemoveCDPEventListener: " << name);
  std::lock_guard<std::mutex> lock(cdp_event_listener_mutex_);
  cdp_event_listener_map_.erase(name);
}

void LynxDevToolMediator::EmulateTouchFromMouseEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kEmulateTouchFromMouseEvent, responder, params);
}

void LynxDevToolMediator::DispatchMouseEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kDispatchMouseEvent,
                  responder, params);
}

void LynxDevToolMediator::DispatchTouchEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kDispatchTouchEvent, responder,
      params, CDPErrorCode::ServerError, "Input UI target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::InsertText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kInsertText,
                  responder, params);
}

void LynxDevToolMediator::DispatchKeyEvent(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_, UICommand::kDispatchKeyEvent,
                  responder, params);
}

void LynxDevToolMediator::SynthesizeTapGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kSynthesizeTapGesture, responder, params);
}

void LynxDevToolMediator::SynthesizePinchGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kSynthesizePinchGesture, responder, params);
}

void LynxDevToolMediator::SynthesizeScrollGesture(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kSynthesizeScrollGesture, responder, params);
}

void LynxDevToolMediator::PerformanceEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kPerformanceEnable, responder,
      params, CDPErrorCode::ServerError, "Performance target is unavailable");
}

void LynxDevToolMediator::PerformanceDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kPerformanceDisable, responder,
      params, CDPErrorCode::ServerError, "Performance target is unavailable");
}

void LynxDevToolMediator::getAllTimingInfo(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(
      ui_task_runner_, ui_executor_, UICommand::kgetAllTimingInfo, responder,
      params, CDPErrorCode::ServerError, "Performance target is unavailable");
}

void LynxDevToolMediator::getAllPerformanceEntries(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandOrReply(ui_task_runner_, ui_executor_,
                         UICommand::kgetAllPerformanceEntries, responder,
                         params, CDPErrorCode::ServerError,
                         "Performance target is unavailable");
}

void LynxDevToolMediator::LogEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kLogEnable, responder, params);
}

void LynxDevToolMediator::LogDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kLogDisable, responder, params);
}

void LynxDevToolMediator::LogClear(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kLogClear, responder, params);
}

void LynxDevToolMediator::SendLogEntryAddedEvent(
    const lynx::runtime::js::ConsoleMessage& message) {
  RunOnDevToolThread([message, executor = devtool_executor_] {
    executor->SendLogEntryAddedEvent(message);
  });
}

void LynxDevToolMediator::AddNativeModuleRecord(const lepus::Value& record) {
  auto manager = native_module_record_manager_;
  if (manager == nullptr) {
    return;
  }
  manager->EnqueueRecordOnJSThread(record);
}

void LynxDevToolMediator::NativeModuleEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDevToolThread([responder, manager = native_module_record_manager_] {
    if (manager != nullptr) {
      manager->Enable();
    }
    responder->SendSuccess();
  });
}

void LynxDevToolMediator::NativeModuleDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDevToolThread([responder, manager = native_module_record_manager_] {
    if (manager != nullptr) {
      manager->Disable();
    }
    responder->SendSuccess();
  });
}

void LynxDevToolMediator::NativeModuleGetRecords(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDevToolThread([responder, manager = native_module_record_manager_] {
    if (manager != nullptr) {
      manager->GetRecords(responder);
    } else {
      responder->SendSuccess();
    }
  });
}

// Network protocol
void LynxDevToolMediator::NetworkEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kNetworkEnable, responder, params);
}

void LynxDevToolMediator::NetworkDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kNetworkDisable, responder, params);
}

void LynxDevToolMediator::NetworkGetResponseBody(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kNetworkGetResponseBody, responder, params);
}

void LynxDevToolMediator::NetworkGetRequestPostData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(default_task_runner_, devtool_executor_,
                  DevToolCommand::kNetworkGetRequestPostData, responder,
                  params);
}

void LynxDevToolMediator::LayerTreeEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kLayerTreeEnable, responder, params);
}

void LynxDevToolMediator::LayerTreeDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
#if ENABLE_CLAY_INSPECTOR
  EndCompositingInspection();
#endif
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kLayerTreeDisable, responder, params);
}

// Always post Animation commands, even on TASM, so they run after animation
// lifecycle notifications already posted by worker threads.
void LynxDevToolMediator::AnimationEnable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(tasm_task_runner_, /*run_now=*/false,
                          element_executor_, TasmCommand::kAnimationEnable,
                          responder, params);
}

void LynxDevToolMediator::AnimationDisable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(tasm_task_runner_, /*run_now=*/false,
                          element_executor_, TasmCommand::kAnimationDisable,
                          responder, params);
}

void LynxDevToolMediator::AnimationGetCurrentTime(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(
      tasm_task_runner_, /*run_now=*/false, element_executor_,
      TasmCommand::kAnimationGetCurrentTime, responder, params);
}

void LynxDevToolMediator::AnimationSeekAnimations(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(
      tasm_task_runner_, /*run_now=*/false, element_executor_,
      TasmCommand::kAnimationSeekAnimations, responder, params);
}

void LynxDevToolMediator::AnimationSetPaused(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(tasm_task_runner_, /*run_now=*/false,
                          element_executor_, TasmCommand::kAnimationSetPaused,
                          responder, params);
}

void LynxDevToolMediator::AnimationReleaseAnimations(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommandWithMode(
      tasm_task_runner_, /*run_now=*/false, element_executor_,
      TasmCommand::kAnimationReleaseAnimations, responder, params);
}

void LynxDevToolMediator::SendLayerTreeDidChangeEvent() {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmNotification::kSendLayerTreeDidChangeEvent);
}

void LynxDevToolMediator::CompositingReasons(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kCompositingReasons, responder, params);
}

void LynxDevToolMediator::GetBoxModel(
    const InspectorBoxModelQuery& query,
    std::function<void(std::vector<double>)> callback) {
  if (!ui_task_runner_ || !ui_executor_) {
    RunCallbackOnTasmThread(tasm_task_runner_, std::move(callback), {});
    return;
  }
  RunOnTaskRunner(ui_task_runner_, [executor = ui_executor_, query,
                                    callback = std::move(callback),
                                    tasm_runner = tasm_task_runner_]() mutable {
    RunCallbackOnTasmThread(tasm_runner, std::move(callback),
                            executor->GetBoxModel(query));
  });
}

void LynxDevToolMediator::GetBoxModels(
    const std::vector<InspectorBoxModelQuery>& queries,
    std::function<void(std::vector<std::vector<double>>)> callback) {
  if (!ui_task_runner_ || !ui_executor_) {
    RunCallbackOnTasmThread(tasm_task_runner_, std::move(callback), {});
    return;
  }
  RunOnTaskRunner(ui_task_runner_, [executor = ui_executor_, queries,
                                    callback = std::move(callback),
                                    tasm_runner = tasm_task_runner_]() mutable {
    std::vector<std::vector<double>> box_models;
    box_models.reserve(queries.size());
    for (const auto& query : queries) {
      box_models.push_back(executor->GetBoxModel(query));
    }
    RunCallbackOnTasmThread(tasm_runner, std::move(callback),
                            std::move(box_models));
  });
}

SLNode* LynxDevToolMediator::GetLayoutObjectById(int32_t id) {
  if (!ui_task_runner_->RunsTasksOnCurrentThread()) {
    LOGE(
        "LynxDevToolMediator::GetLayoutObjectById must be called on the UI "
        "thread");
    return nullptr;
  }
  return ui_executor_->GetLayoutObjectById(id);
}

void LynxDevToolMediator::GetLayoutTree(
    int32_t id, std::function<void(std::string)> callback) {
  if (!ui_task_runner_ || !ui_executor_) {
    RunCallbackOnTasmThread(tasm_task_runner_, std::move(callback),
                            std::string());
    return;
  }
  RunOnTaskRunner(ui_task_runner_, [executor = ui_executor_, id,
                                    callback = std::move(callback),
                                    tasm_runner = tasm_task_runner_]() mutable {
    auto* layout_node = executor->GetLayoutObjectById(id);
    if (layout_node == nullptr) {
      RunCallbackOnTasmThread(tasm_runner, std::move(callback), std::string());
      return;
    }
    RunCallbackOnTasmThread(
        tasm_runner, std::move(callback),
        lynx::tasm::replay::ReplayController::GetLayoutTree(layout_node));
  });
}

void LynxDevToolMediator::SendLayoutTree() {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmNotification::kSendLayoutTree);
}

void LynxDevToolMediator::FlushLayoutTreeForReplayEnd(
    std::function<void()> callback) {
  if (!tasm_task_runner_) {
    if (callback) {
      callback();
    }
    return;
  }
  RunOnTaskRunner(
      tasm_task_runner_,
      [executor = element_executor_, callback = std::move(callback)]() mutable {
        if (executor) {
          executor->FlushLayoutTreeForReplayEnd(std::move(callback));
          return;
        }
        if (callback) {
          callback();
        }
      });
}

void LynxDevToolMediator::LynxGetProperties(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kLynxGetProperties, responder,
      params, CDPErrorCode::ServerError, "Lynx target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::LynxGetData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(tasm_task_runner_, executor, TasmCommand::kLynxGetData,
                         responder, params, CDPErrorCode::ServerError,
                         "Lynx target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::LynxGetComponentId(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = element_executor_;
  ScheduleCommandOrReply(
      tasm_task_runner_, executor, TasmCommand::kLynxGetComponentId, responder,
      params, CDPErrorCode::ServerError, "Lynx target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::LynxSetTraceMode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = devtool_executor_;
  ScheduleCommandOrReply(
      default_task_runner_, executor, DevToolCommand::kLynxSetTraceMode,
      responder, params, CDPErrorCode::ServerError,
      "Lynx target is unavailable", /*require_executor=*/true);
}

void LynxDevToolMediator::LynxSetLogLevel(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(ui_task_runner_, executor, UICommand::kLynxSetLogLevel,
                         responder, params, CDPErrorCode::ServerError,
                         "Lynx target is unavailable",
                         /*require_executor=*/true);
}

void LynxDevToolMediator::LynxGetRectToWindow(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(
      ui_task_runner_, executor, UICommand::kLynxGetRectToWindow, responder,
      params, CDPErrorCode::ServerError, "Lynx target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::LynxGetVersion(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = devtool_executor_;
  ScheduleCommandOrReply(
      default_task_runner_, executor, DevToolCommand::kLynxGetVersion,
      responder, params, CDPErrorCode::ServerError,
      "Lynx target is unavailable", /*require_executor=*/true);
}

void LynxDevToolMediator::LynxTransferData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(
      ui_task_runner_, executor, UICommand::kLynxTransferData, responder,
      params, CDPErrorCode::ServerError, "Lynx target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::LynxGetViewLocationOnScreen(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(
      ui_task_runner_, executor, UICommand::kLynxGetViewLocationOnScreen,
      responder, params, CDPErrorCode::ServerError,
      "Lynx target is unavailable", /*require_executor=*/true);
}

void LynxDevToolMediator::LynxSendEventToVM(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  auto executor = ui_executor_;
  ScheduleCommandOrReply(
      ui_task_runner_, executor, UICommand::kLynxSendEventToVM, responder,
      params, CDPErrorCode::ServerError, "Lynx target is unavailable",
      /*require_executor=*/true);
}

void LynxDevToolMediator::TemplateGetTemplateData(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kTemplateGetTemplateData, responder, params);
}

void LynxDevToolMediator::TemplateGetTemplateJsInfo(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(ui_task_runner_, ui_executor_,
                  UICommand::kTemplateGetTemplateJsInfo, responder, params);
}

void LynxDevToolMediator::TemplateGetTemplateApiInfo(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  ScheduleCommand(tasm_task_runner_, element_executor_,
                  TasmCommand::kTemplateGetTemplateApiInfo, responder, params);
}

void LynxDevToolMediator::InitWhiteBoardInspector(
    const std::shared_ptr<tasm::WhiteBoardDelegate>& delegate,
    const std::shared_ptr<WhiteBoardInspectorDelegate>& inspector_delegate) {
  if (delegate == nullptr || inspector_delegate == nullptr) {
    return;
  }
  auto inspector = std::static_pointer_cast<WhiteBoardInspectorImpl>(
      delegate->GetInspector());
  if (inspector == nullptr) {
    inspector = std::make_shared<WhiteBoardInspectorImpl>();
    delegate->SetInspector(inspector);
  }
  inspector->InsertDelegate(inspector_delegate, view_id_);
  inspector_delegate->SetInspector(inspector);
}

}  // namespace devtool
}  // namespace lynx

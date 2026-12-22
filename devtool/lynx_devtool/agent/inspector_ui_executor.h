// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_UI_EXECUTOR_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_UI_EXECUTOR_H_
#include <memory>
#include <unordered_map>

#include "base/include/closure.h"
#include "core/renderer/starlight/layout/layout_object.h"
#include "core/shell/lynx_shell.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "devtool/lynx_devtool/agent/agent_defines.h"
#include "devtool/lynx_devtool/agent/devtool_platform_facade.h"

namespace lynx {
namespace devtool {

class CDPResponder;
class InputRequestHandler;
class LynxDevToolMediator;

class InspectorUIExecutor
    : public std::enable_shared_from_this<InspectorUIExecutor> {
 public:
  explicit InspectorUIExecutor(
      const std::shared_ptr<LynxDevToolMediator>& devtool_mediator);
  ~InspectorUIExecutor();

  void SetDevToolPlatformFacade(
      const std::shared_ptr<DevToolPlatformFacade>& devtool_platform_facade);
  void ResetInputHandler();
  void SetShell(lynx::shell::LynxShell* shell);
  bool ShellIsDestroyed() { return shell_ == nullptr; }

  // dom domain
  DECLARE_DEVTOOL_METHOD(GetNodeForLocation)

  // page domain
  DECLARE_DEVTOOL_CDP_METHOD(StartScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(StopScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(ScreencastFrameAck);
  DECLARE_DEVTOOL_CDP_METHOD(PageEnable);
  DECLARE_DEVTOOL_CDP_METHOD(PageCanEmulate);
  DECLARE_DEVTOOL_CDP_METHOD(PageCanScreencast);
  DECLARE_DEVTOOL_CDP_METHOD(PageGetResourceTree);
  DECLARE_DEVTOOL_CDP_METHOD(PageReload);
  DECLARE_DEVTOOL_CDP_METHOD(PageNavigate);

  // uitree domain
  DECLARE_DEVTOOL_CDP_METHOD(UITree_Enable);
  DECLARE_DEVTOOL_CDP_METHOD(UITree_Disable);
  DECLARE_DEVTOOL_CDP_METHOD(GetLynxUITree);
  DECLARE_DEVTOOL_CDP_METHOD(GetUIInfoForNode);
  DECLARE_DEVTOOL_CDP_METHOD(SetUIStyle);

  // lynx domain
  DECLARE_DEVTOOL_CDP_METHOD(LynxSetLogLevel);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetRectToWindow);
  DECLARE_DEVTOOL_CDP_METHOD(LynxTransferData);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetViewLocationOnScreen);
  DECLARE_DEVTOOL_CDP_METHOD(LynxSendEventToVM);
  DECLARE_DEVTOOL_CDP_METHOD(GetScreenshot);

  // template domain
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateData);
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateJsInfo);

  // Performance domain
  DECLARE_DEVTOOL_CDP_METHOD(PerformanceEnable);
  DECLARE_DEVTOOL_CDP_METHOD(PerformanceDisable);
  DECLARE_DEVTOOL_CDP_METHOD(getAllTimingInfo);
  DECLARE_DEVTOOL_CDP_METHOD(getAllPerformanceEntries);

  // Input domain
  DECLARE_DEVTOOL_CDP_METHOD(EmulateTouchFromMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchMouseEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchTouchEvent);
  DECLARE_DEVTOOL_CDP_METHOD(DispatchKeyEvent);
  DECLARE_DEVTOOL_CDP_METHOD(InsertText);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeTapGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizePinchGesture);
  DECLARE_DEVTOOL_CDP_METHOD(SynthesizeScrollGesture);

  // event
 public:
  void SendPageScreencastFrameEvent(
      const std::string& data,
      std::shared_ptr<lynx::devtool::ScreenMetadata> metadata);
  void SendPageScreencastVisibilityChangedEvent(bool status);
  void SendPageFrameNavigatedEvent(const std::string& url);
  void SendLynxScreenshotCapturedEvent(const std::string& data);

 public:
  std::vector<double> GetBoxModel(const InspectorBoxModelQuery& query);

  // task run on ui thread
  void ScrollIntoView(int node_id);
  void Focus(int node_id);
  void PageReload(bool ignore_cache, const std::string& template_binary = "",
                  const std::string& reload_url = "",
                  bool from_template_fragments = false,
                  int32_t template_size = 0);

 public:
  void OnLayoutObjectCreated(int32_t id, SLNode* ptr);
  void OnLayoutObjectDestroy(int32_t id);
  void OnComponentUselessUpdate(const std::string& component_name,
                                const lepus::Value& properties);
  SLNode* GetLayoutObjectById(int32_t id);

 protected:
  lynx::shell::LynxShell* shell_{nullptr};
  bool performance_ready_{false};
  std::shared_ptr<DevToolPlatformFacade> devtool_platform_facade_;
  std::weak_ptr<LynxDevToolMediator> devtool_mediator_wp_;

 private:
  void ResetInputHandlerForFacade(
      std::shared_ptr<DevToolPlatformFacade> facade);
  // Runs `task` on the UI thread: immediately when already on the UI runner,
  // otherwise posted; falls back to running it synchronously before the UI
  // runner is ready. Used to keep the input handler's UI-thread-bound gesture
  // controller confined to the UI thread without repeating the dispatch at
  // every caller.
  void RunOnUIThreadOrNow(lynx::base::closure task);

  bool uitree_enabled_{false};
  bool uitree_use_compression_{false};
  int uitree_compression_threshold_{10240};
  std::unique_ptr<InputRequestHandler> input_request_handler_;
  std::unordered_map<int32_t, SLNode*> layout_objects_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_UI_EXECUTOR_H_

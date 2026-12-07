// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_GLOBAL_DEVTOOL_MEDIATOR_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_GLOBAL_DEVTOOL_MEDIATOR_H_

#include <memory>
#include <string>
#include <vector>

#include "base/include/notification_center.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/services/recorder/recorder_types.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "devtool/lynx_devtool/agent/agent_defines.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator_base.h"

namespace lynx {
namespace devtool {

// Why LynxDevToolMediator and LynxGlobalDevToolMediator?
// The life cycle of LynxGlobalDevToolMediator is associated with App,
// it is created once pre App. Each view contains a LynxDevToolMediator
// ,which is created after view opened. For the testbrench event that need to
// handle before view opened, LynxGlobalDevToolMediator is needed.

class LynxGlobalDevToolMediator : public LynxDevToolMediatorBase {
 public:
  static LynxGlobalDevToolMediator& GetInstance();

  void SendCDPEvent(const Json::Value& event) const;

  // Called by native replay code after the replay dump has been saved to
  // |file_path|. Remembers the path and emits the Replay.end event.
  void EndReplayTest(
      const std::shared_ptr<lynx::devtool::MessageSender>& sender,
      const std::string& file_path);

  // Recording domain -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(RecordingStart);
  DECLARE_DEVTOOL_CDP_METHOD(RecordingEnd);

  // Replay domain -> ui executor
  DECLARE_DEVTOOL_CDP_METHOD(ReplayStart);
  DECLARE_DEVTOOL_CDP_METHOD(ReplayEnd);

  // IO domain -> devtool executor
  DECLARE_DEVTOOL_CDP_METHOD(IORead);
  DECLARE_DEVTOOL_CDP_METHOD(IOClose);

  // Memory domain -> devtools executor
  DECLARE_DEVTOOL_CDP_METHOD(MemoryStartTracing);
  DECLARE_DEVTOOL_CDP_METHOD(MemoryStopTracing);
  DECLARE_DEVTOOL_CDP_METHOD(MemoryGetAllMemoryUsage);

  DECLARE_DEVTOOL_CDP_METHOD(TracingStart);
  DECLARE_DEVTOOL_CDP_METHOD(TracingEnd);
  DECLARE_DEVTOOL_CDP_METHOD(SetStartupTracingConfig);
  DECLARE_DEVTOOL_CDP_METHOD(GetStartupTracingConfig);
  DECLARE_DEVTOOL_CDP_METHOD(GetStartupTracingFile);
  DECLARE_DEVTOOL_CDP_METHOD(TakeVMSnapshotByUrl);

  // System Info domain
  DECLARE_DEVTOOL_CDP_METHOD(SystemInfoGetInfo);

 protected:
  // Whether the recorder is compiled into this build; fixture/both formats
  // are unavailable when it is not. Virtual so tests can simulate a
  // recorder-less build.
  virtual bool IsRecorderEnabled() const;

  fml::RefPtr<fml::TaskRunner> ui_task_runner_;
  int tracing_session_id_;

  friend class lynx::base::NoDestructor<LynxGlobalDevToolMediator>;
  LynxGlobalDevToolMediator();
  ~LynxGlobalDevToolMediator() override = default;

 private:
  void RunOnDefaultTaskRunnerOrSendError(
      const std::shared_ptr<CDPResponder>& responder,
      lynx::base::closure&& task);
  static const char* RecordFormatFromFiles(
      const std::vector<std::string>& files);
  static void SendReplayEndEvent(
      const std::shared_ptr<lynx::devtool::MessageSender>& sender,
      int stream_handle);

  std::unique_ptr<base::NotificationCallback> tracing_notification_callback_;
  // Path of the latest replay dump saved by native replay code. Replay.end
  // requests never provide this path. Accessed only on default_task_runner_.
  std::string last_replay_dump_path_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_LYNX_GLOBAL_DEVTOOL_MEDIATOR_H_

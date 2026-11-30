// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include <sys/wait.h>
#include <unistd.h>

#include "third_party/jsoncpp/include/json/value.h"
#define private public
#define protected public

#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "core/renderer/dom/fiber/block_element.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/services/recorder/recorder_controller.h"
#include "core/services/recorder/testbench_base_recorder.h"
#include "core/services/replay/replay_controller.h"
#include "core/services/replay/testbench_test_replay.h"
#include "devtool/base_devtool/native/public/cdp_error_code.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/test/message_sender_mock.h"
#include "devtool/base_devtool/native/test/mock_receiver.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_agent.h"
#include "devtool/lynx_devtool/agent/inspector_default_executor.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/agent/lynx_global_devtool_mediator.h"
#include "devtool/lynx_devtool/base/file_stream.h"
#include "devtool/lynx_devtool/js_debug/js/inspector_java_script_debugger_impl.h"
#include "devtool/testing/mock/cdp_event_listener_sender_mock.h"
#include "devtool/testing/mock/devtool_platform_facade_mock.h"
#include "devtool/testing/mock/lynx_devtool_ng_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace testing {

// Notice: If you find some case is not stable, Please check that the thread is
// same as mediator using
class DevToolMediatorTest : public ::testing::Test {
 public:
  DevToolMediatorTest() = default;
  ~DevToolMediatorTest() override {}

  void SetUp() override {
    base::UIThread::Init();
    devtool::MockReceiver::GetInstance().ResetAll();
    devtool_mediator_ = std::make_shared<lynx::devtool::LynxDevToolMediator>();
    devtools_ng_ = std::make_shared<lynx::testing::LynxDevToolNGMock>();
    message_sender_ = std::make_shared<devtool::MessageSenderMock>();
    devtools_ng_->message_sender_ = message_sender_;
    devtools_ng_->devtool_mediator_ = devtool_mediator_;
    devtool_mediator_->devtool_wp_ = devtools_ng_;
    ui_thread_ = std::make_unique<fml::Thread>("ui");
    tasm_thread_ = std::make_unique<fml::Thread>("tasm");
    devtool_thread_ = std::make_unique<fml::Thread>("devtools");
    cdp_event_listener_thread_ =
        std::make_unique<fml::Thread>("cdp_event_listener");
    devtool_mediator_->tasm_task_runner_ = tasm_thread_->GetTaskRunner();
    devtool_mediator_->ui_task_runner_ = ui_thread_->GetTaskRunner();
    devtool_mediator_->cdp_event_listener_runner_ =
        cdp_event_listener_thread_->GetTaskRunner();
    devtool::LynxGlobalDevToolMediator::GetInstance().ui_task_runner_ =
        ui_thread_->GetTaskRunner();
    ResetRecorder();
    devtool_mediator_->devtool_executor_ =
        std::make_shared<devtool::InspectorDefaultExecutor>(devtool_mediator_);
    devtool_mediator_->ui_executor_ =
        std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
    devtool_mediator_->element_executor_ =
        std::make_shared<devtool::InspectorTasmExecutor>(devtool_mediator_, 1);
    facade_ = std::make_shared<testing::DevToolPlatformFacadeMock>();
    devtool_mediator_->devtool_executor_->SetDevToolPlatformFacade(facade_);
    devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade_);
    devtool_mediator_->default_task_runner_ = devtool_thread_->GetTaskRunner();
  }

  // Drain all tasks queued on the tasm runner without terminating its message
  // loop (unlike tasm_thread_->Join(), which can only be called once).
  void FlushTasmTasks() {
    std::promise<void> p;
    auto f = p.get_future();
    devtool_mediator_->tasm_task_runner_->PostTask([&p]() { p.set_value(); });
    ASSERT_EQ(f.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  }

  void FlushDevToolTasks() {
    std::promise<void> p;
    auto f = p.get_future();
    devtool_mediator_->default_task_runner_->PostTask(
        [&p]() { p.set_value(); });
    ASSERT_EQ(f.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  }

  void TearDown() override { ResetRecorder(); }

 private:
  void ResetRecorder() {
    auto* recorder =
        &lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance();
    std::promise<void> p;
    auto f = p.get_future();
    recorder->thread_.GetTaskRunner()->PostTask([recorder, &p]() {
      recorder->ResetForTesting();
      p.set_value();
    });
    ASSERT_EQ(f.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  }

  std::shared_ptr<devtool::LynxDevToolMediator> devtool_mediator_;
  std::shared_ptr<devtool::MessageSender> message_sender_;
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade_;
  std::shared_ptr<testing::LynxDevToolNGMock> devtools_ng_;
  std::unique_ptr<fml::Thread> ui_thread_;
  std::unique_ptr<fml::Thread> tasm_thread_;
  std::unique_ptr<fml::Thread> devtool_thread_;
  std::unique_ptr<fml::Thread> cdp_event_listener_thread_;
};

TEST_F(DevToolMediatorTest, RecordingStartDefaultsToJson) {
  if (!lynx::tasm::recorder::RecorderController::Enable()) {
    GTEST_SKIP() << "TestBench recorder is not enabled in this build";
  }
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingStart(
      responder, Json::Value());
  ui_thread_->Join();

  auto& recorder = lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance();
  EXPECT_TRUE(recorder.IsRecordingProcess());
  EXPECT_EQ(recorder.artifact_format_.load(),
            lynx::tasm::recorder::ArtifactFormat::kJson);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, RecordingStartAcceptsBoth) {
  if (!lynx::tasm::recorder::RecorderController::Enable()) {
    GTEST_SKIP() << "TestBench recorder is not enabled in this build";
  }
  Json::Value params;
  params["format"] = "both";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 2);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingStart(responder,
                                                                   params);
  ui_thread_->Join();

  auto& recorder = lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance();
  EXPECT_TRUE(recorder.IsRecordingProcess());
  EXPECT_EQ(recorder.artifact_format_.load(),
            lynx::tasm::recorder::ArtifactFormat::kBoth);
}

TEST_F(DevToolMediatorTest, RecordingStartAcceptsFixture) {
  if (!lynx::tasm::recorder::RecorderController::Enable()) {
    GTEST_SKIP() << "TestBench recorder is not enabled in this build";
  }
  Json::Value params;
  params["format"] = "fixture";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 3);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingStart(responder,
                                                                   params);
  ui_thread_->Join();

  auto& recorder = lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance();
  EXPECT_TRUE(recorder.IsRecordingProcess());
  EXPECT_EQ(recorder.artifact_format_.load(),
            lynx::tasm::recorder::ArtifactFormat::kFixture);
}

TEST_F(DevToolMediatorTest, RecordingStartRejectsInvalidFormat) {
  Json::Value params;
  params["format"] = "zip";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 4);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingStart(responder,
                                                                   params);

  EXPECT_FALSE(lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance()
                   .IsRecordingProcess());
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"], 4);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"],
            "Invalid format: expected json, both, or fixture");
}

TEST_F(DevToolMediatorTest, RecordingStartRejectsNonStringFormat) {
  Json::Value params;
  params["format"] = true;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 5);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingStart(responder,
                                                                   params);

  EXPECT_FALSE(lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance()
                   .IsRecordingProcess());
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"], 5);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"], "Invalid format: expected string");
}

// Simulates a shipping build without the testbench recorder compiled in.
class LynxGlobalDevToolMediatorWithoutRecorder
    : public devtool::LynxGlobalDevToolMediator {
 public:
  bool recorder_enabled = false;

 protected:
  bool IsRecorderEnabled() const override { return recorder_enabled; }
};

TEST_F(DevToolMediatorTest,
       RecordingStartRejectsFixtureWhenRecorderUnavailable) {
  LynxGlobalDevToolMediatorWithoutRecorder mediator;
  Json::Value params;
  params["format"] = "fixture";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 6);
  mediator.RecordingStart(responder, params);

  EXPECT_FALSE(lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance()
                   .IsRecordingProcess());
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"],
            "Fixture artifact is not supported by this Lynx build");
}

TEST_F(DevToolMediatorTest, RecordingStartRejectsBothWhenRecorderUnavailable) {
  LynxGlobalDevToolMediatorWithoutRecorder mediator;
  Json::Value params;
  params["format"] = "both";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 7);
  mediator.RecordingStart(responder, params);

  EXPECT_FALSE(lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance()
                   .IsRecordingProcess());
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"],
            "Fixture artifact is not supported by this Lynx build");
}

TEST_F(DevToolMediatorTest,
       RecordingStartStillAcceptsJsonWhenRecorderUnavailable) {
  LynxGlobalDevToolMediatorWithoutRecorder mediator;
  mediator.ui_task_runner_ = ui_thread_->GetTaskRunner();
  Json::Value params;
  params["format"] = "json";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 8);
  mediator.RecordingStart(responder, params);
  ui_thread_->Join();

  // Historical best-effort behavior: json is never rejected, and the reply is
  // a normal result rather than an error.
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"], 8);
  EXPECT_TRUE(response["result"].isObject());
}

TEST_F(DevToolMediatorTest,
       RecordingStartAcceptsFixtureWhenCapabilityForcedOn) {
  if (!lynx::tasm::recorder::RecorderController::Enable()) {
    GTEST_SKIP() << "TestBench recorder is not enabled in this build";
  }
  LynxGlobalDevToolMediatorWithoutRecorder mediator;
  mediator.ui_task_runner_ = ui_thread_->GetTaskRunner();
  mediator.recorder_enabled = true;
  Json::Value params;
  params["format"] = "fixture";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 9);
  mediator.RecordingStart(responder, params);
  ui_thread_->Join();

  auto& recorder = lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance();
  EXPECT_TRUE(recorder.IsRecordingProcess());
  EXPECT_EQ(recorder.artifact_format_.load(),
            lynx::tasm::recorder::ArtifactFormat::kFixture);
}

TEST_F(DevToolMediatorTest, RecordingCompleteFormatMatchesFiles) {
  EXPECT_STREQ(devtool::LynxGlobalDevToolMediator::RecordFormatFromFiles(
                   {"/tmp/1.json"}),
               "json");
  EXPECT_STREQ(devtool::LynxGlobalDevToolMediator::RecordFormatFromFiles(
                   {"/tmp/1.json", "/tmp/1.zip"}),
               "both");
  EXPECT_STREQ(
      devtool::LynxGlobalDevToolMediator::RecordFormatFromFiles({"/tmp/1.zip"}),
      "fixture");
}

TEST_F(DevToolMediatorTest, RecordingStartWithoutTaskRunnerReturnsServerError) {
  auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
  auto task_runner = mediator.ui_task_runner_;
  mediator.ui_task_runner_ = nullptr;

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 10);
  mediator.RecordingStart(responder, Json::Value());
  mediator.ui_task_runner_ = task_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Cannot find ui task runner");
}

TEST_F(DevToolMediatorTest, RecordingEndReturnsSuccess) {
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 11);
  devtool::LynxGlobalDevToolMediator::GetInstance().RecordingEnd(responder,
                                                                 Json::Value());
  ui_thread_->Join();

  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 11,\n   \"result\" : {}\n}\n");
  EXPECT_FALSE(lynx::tasm::recorder::TestBenchBaseRecorder::GetInstance()
                   .IsRecordingProcess());
}

TEST_F(DevToolMediatorTest, RecordingEndWithoutTaskRunnerReturnsServerError) {
  auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
  auto task_runner = mediator.ui_task_runner_;
  mediator.ui_task_runner_ = nullptr;

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 12);
  mediator.RecordingEnd(responder, Json::Value());
  mediator.ui_task_runner_ = task_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Cannot find ui task runner");
}

namespace {

Json::Value LastReceivedMessage() {
  Json::Value res;
  Json::Reader reader;
  EXPECT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  return res;
}

std::string ReadStream(const std::string& handle) {
  char buf[64] = {0};
  int count = devtool::FileStream::Read(std::stoi(handle), buf, sizeof(buf));
  devtool::FileStream::Close(std::stoi(handle));
  return count > 0 ? std::string(buf, count) : std::string();
}

std::string WriteTempReplayDump(const std::string& content) {
  char path[] = "/tmp/lynx_replay_dump_XXXXXX";
  int fd = mkstemp(path);
  EXPECT_NE(fd, -1);
  EXPECT_EQ(write(fd, content.data(), content.size()),
            static_cast<ssize_t>(content.size()));
  close(fd);
  return path;
}

}  // namespace

TEST_F(DevToolMediatorTest, ReplayEndWithoutDumpReturnsError) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 20);
  mediator.ReplayEnd(responder, Json::Value());
  FlushDevToolTasks();

  Json::Value res = LastReceivedMessage();
  EXPECT_EQ(res["id"].asInt(), 20);
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(res["error"]["message"], "Replay dump file is not available");
}

TEST_F(DevToolMediatorTest, ReplayEndIgnoresClientSuppliedPath) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  const std::string secret = WriteTempReplayDump("not-a-replay-dump");
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 21);
  mediator.ReplayEnd(responder, Json::Value(secret));
  FlushDevToolTasks();

  // No dump has been produced by native code, so the client path is never
  // opened and no stream is returned.
  Json::Value res = LastReceivedMessage();
  EXPECT_EQ(res["id"].asInt(), 21);
  EXPECT_EQ(res["error"]["message"], "Replay dump file is not available");
  EXPECT_FALSE(res.isMember("result"));
  unlink(secret.c_str());
}

TEST_F(DevToolMediatorTest, EndReplayTestSendsReplayEndEvent) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  const std::string dump = WriteTempReplayDump("replay-dump");
  mediator.EndReplayTest(message_sender_, dump);
  FlushDevToolTasks();

  Json::Value res = LastReceivedMessage();
  EXPECT_FALSE(res.isMember("id"));
  EXPECT_EQ(res["method"].asString(), "Replay.end");
  ASSERT_TRUE(res["params"]["stream"].isString());
  EXPECT_EQ(ReadStream(res["params"]["stream"].asString()), "replay-dump");
  unlink(dump.c_str());
}

TEST_F(DevToolMediatorTest, ReplayEndOpensLatestNativeDumpOnly) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  const std::string dump = WriteTempReplayDump("replay-dump");
  const std::string secret = WriteTempReplayDump("not-a-replay-dump");
  mediator.EndReplayTest(message_sender_, dump);
  FlushDevToolTasks();
  devtool::MockReceiver::GetInstance().ResetAll();

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 22);
  mediator.ReplayEnd(responder, Json::Value(secret));
  FlushDevToolTasks();

  Json::Value res = LastReceivedMessage();
  EXPECT_FALSE(res.isMember("id"));
  EXPECT_EQ(res["method"].asString(), "Replay.end");
  ASSERT_TRUE(res["params"]["stream"].isString());
  EXPECT_EQ(ReadStream(res["params"]["stream"].asString()), "replay-dump");
  unlink(dump.c_str());
  unlink(secret.c_str());
}

TEST_F(DevToolMediatorTest, EndReplayTestWithMissingDumpSendsNothing) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  mediator.EndReplayTest(message_sender_, "/nonexistent/lynx_replay_dump");
  FlushDevToolTasks();
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.second.empty());
}

TEST_F(DevToolMediatorTest, ReplayStartCase) {
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 13);
  devtool::LynxGlobalDevToolMediator::GetInstance().ReplayStart(responder,
                                                                Json::Value());
  ui_thread_->Join();

  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 13,\n   \"result\" : {}\n}\n");
  if (lynx::tasm::replay::ReplayController::Enable()) {
    EXPECT_TRUE(
        lynx::tasm::replay::TestBenchTestReplay::GetInstance().IsStart());
  }
}

TEST_F(DevToolMediatorTest, ReplayStartWithoutTaskRunnerReturnsServerError) {
  auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
  auto task_runner = mediator.ui_task_runner_;
  mediator.ui_task_runner_ = nullptr;

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 14);
  mediator.ReplayStart(responder, Json::Value());
  mediator.ui_task_runner_ = task_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Cannot find ui task runner");
}

TEST_F(DevToolMediatorTest, ReplayEndSendsStreamEvent) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  const std::string dump = WriteTempReplayDump("replay-dump");
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  mediator.EndReplayTest(message_sender_, dump);
  FlushDevToolTasks();
  devtool::MockReceiver::GetInstance().ResetAll();

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 15);
  mediator.ReplayEnd(responder, Json::Value());
  FlushDevToolTasks();

  Json::Value res = LastReceivedMessage();
  EXPECT_FALSE(res.isMember("id"));
  EXPECT_EQ(res["method"].asString(), "Replay.end");
  ASSERT_TRUE(res["params"]["stream"].isString());
  EXPECT_EQ(ReadStream(res["params"]["stream"].asString()), "replay-dump");
  unlink(dump.c_str());
}

TEST_F(DevToolMediatorTest, ReplayEndRejectsUnavailableReplay) {
  if (lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 17);
  mediator.ReplayEnd(responder, Json::Value());

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Replay doesn't enable");
}

TEST_F(DevToolMediatorTest, ReplayEndWithoutTaskRunnerReturnsServerError) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = nullptr;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 18);
  mediator.ReplayEnd(responder, Json::Value());

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Cannot find default task runner");
}

TEST_F(DevToolMediatorTest, ReplayEndReportsMissingDump) {
  if (!lynx::tasm::replay::ReplayController::Enable()) {
    GTEST_SKIP() << "TestBench replay is not enabled in this build";
  }
  devtool::LynxGlobalDevToolMediator mediator;
  mediator.default_task_runner_ = devtool_thread_->GetTaskRunner();
  mediator.EndReplayTest(message_sender_, "/nonexistent/lynx_replay_dump");
  FlushDevToolTasks();
  devtool::MockReceiver::GetInstance().ResetAll();

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 19);
  mediator.ReplayEnd(responder, Json::Value());
  FlushDevToolTasks();

  Json::Value response = LastReceivedMessage();
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Replay dump file doesn't exist");
}

TEST_F(DevToolMediatorTest, IOReadCase) {
  Json::Value params;
  params["handle"] = "1";
  params["size"] = 1024;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["id"], 1);
  // No stream is open for this handle, so the read yields an empty end-of-file
  // chunk represented using the stream's base64 encoding.
  EXPECT_TRUE(res["result"]["base64Encoded"].asBool());
  EXPECT_EQ(res["result"]["data"].asString(), "");
  EXPECT_TRUE(res["result"]["eof"].asBool());
}

TEST_F(DevToolMediatorTest, IOReadWithoutSizeReturnsEmptyEofChunkCase) {
  Json::Value params;
  params["handle"] = "1";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["id"], 1);
  EXPECT_TRUE(res["result"]["base64Encoded"].asBool());
  EXPECT_EQ(res["result"]["data"].asString(), "");
  EXPECT_TRUE(res["result"]["eof"].asBool());
}

TEST_F(DevToolMediatorTest, IOReadInvalidStreamHandleCase) {
  Json::Value params;
  params["handle"] = "a";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(res["error"]["message"].asString(), "Invalid stream handle");
  EXPECT_EQ(res["id"], 1);
}

TEST_F(DevToolMediatorTest, IOReadNonStringStreamHandleCase) {
  // A non-string handle must be rejected rather than aborting the process in
  // the jsoncpp accessor under JSON_USE_EXCEPTION=0.
  Json::Value params;
  params["handle"] = 1;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(res["error"]["message"].asString(), "Invalid stream handle");
  EXPECT_EQ(res["id"], 1);
}

TEST_F(DevToolMediatorTest, IOReadInvalidSizeTypeCase) {
  Json::Value params;
  params["handle"] = "1";
  params["size"] = "1024";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(res["error"]["message"].asString(),
            "Invalid size: expected integer");
  EXPECT_EQ(res["id"], 1);
}

TEST_F(DevToolMediatorTest, IOReadRejectsInvalidSizeValues) {
  const std::vector<Json::Value> values = {
      Json::Value(),
      Json::Value(true),
      Json::Value(1.0),
      Json::Value(1.5),
      Json::Value(Json::arrayValue),
      Json::Value(Json::objectValue),
      Json::Value(static_cast<Json::Int64>(2147483648LL))};
  for (const auto& value : values) {
    SCOPED_TRACE(value.toStyledString());
    devtool::MockReceiver::GetInstance().ResetAll();
    Json::Value params(Json::objectValue);
    params["handle"] = "1";
    params["size"] = value;
    auto responder =
        std::make_shared<devtool::CDPResponder>(message_sender_, 1);
    devtool::LynxGlobalDevToolMediator::GetInstance().IORead(responder, params);
    responder.reset();
    Json::Value response;
    Json::Reader reader;
    ASSERT_TRUE(reader.parse(
        devtool::MockReceiver::GetInstance().received_message_.second,
        response));
    EXPECT_EQ(response["id"], 1);
    EXPECT_EQ(response["error"]["code"].asInt(),
              static_cast<int>(devtool::CDPErrorCode::InvalidParams));
    EXPECT_EQ(response["error"]["message"], "Invalid size: expected integer");
    EXPECT_FALSE(response.isMember("result"));
  }
}

TEST_F(DevToolMediatorTest, IOCommandsRejectInvalidHandleValues) {
  const std::vector<Json::Value> values = {
      Json::Value(),
      Json::Value(1),
      Json::Value(Json::arrayValue),
      Json::Value(Json::objectValue),
      Json::Value(""),
      Json::Value("-1"),
      Json::Value("1suffix"),
      Json::Value("2147483648"),
      Json::Value("999999999999999999999999")};
  for (const auto& value : values) {
    SCOPED_TRACE(value.toStyledString());
    for (bool close : {false, true}) {
      devtool::MockReceiver::GetInstance().ResetAll();
      Json::Value params(Json::objectValue);
      params["handle"] = value;
      auto responder =
          std::make_shared<devtool::CDPResponder>(message_sender_, 1);
      auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
      if (close) {
        mediator.IOClose(responder, params);
      } else {
        mediator.IORead(responder, params);
      }
      responder.reset();
      Json::Value response;
      Json::Reader reader;
      ASSERT_TRUE(reader.parse(
          devtool::MockReceiver::GetInstance().received_message_.second,
          response));
      EXPECT_EQ(response["id"], 1);
      EXPECT_EQ(response["error"]["code"].asInt(),
                static_cast<int>(devtool::CDPErrorCode::InvalidParams));
      EXPECT_EQ(response["error"]["message"], "Invalid stream handle");
      EXPECT_FALSE(response.isMember("result"));
    }
  }
}

TEST_F(DevToolMediatorTest, IOCloseCase) {
  Json::Value params;
  params["handle"] = "1";
  params["size"] = 1024;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IOClose(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["id"], 1);
}

TEST_F(DevToolMediatorTest, IOCloseInvalidStreamHandleCase) {
  Json::Value params;
  params["handle"] = "a";
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  devtool::LynxGlobalDevToolMediator::GetInstance().IOClose(responder, params);
  responder.reset();
  devtool_thread_->Join();

  sleep(1);

  Json::Value res;
  Json::Reader reader;
  bool is_valid_json = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid_json);
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(res["error"]["message"].asString(), "Invalid stream handle");
  EXPECT_EQ(res["id"], 1);
}

TEST_F(DevToolMediatorTest, LogEnable) {
  Json::Value params;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 0);
  devtool_mediator_->LogEnable(responder, params);
  devtool_thread_->Join();
  EXPECT_TRUE(
      devtool_mediator_->devtool_executor_->console_msg_manager_->enable_);
}

TEST_F(DevToolMediatorTest, GetBoxModelsRunsOnUIExecutorCase) {
  facade_->box_model_response_ = std::vector<double>(34, 12);

  std::vector<devtool::InspectorBoxModelQuery> queries(2);
  queries[0].layout_object.id = 101;
  queries[0].transform_node.id = 201;
  queries[1].layout_object.id = 102;
  queries[1].transform_node.id = 202;

  std::promise<std::vector<std::vector<double>>> promise;
  auto future = promise.get_future();
  devtool_mediator_->GetBoxModels(
      queries, [&promise](std::vector<std::vector<double>> box_models) {
        promise.set_value(std::move(box_models));
      });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  std::vector<std::vector<double>> box_models = future.get();
  ASSERT_EQ(box_models.size(), 2U);
  EXPECT_EQ(box_models[0], facade_->box_model_response_);
  EXPECT_EQ(box_models[1], facade_->box_model_response_);
  ASSERT_EQ(facade_->box_model_queries_.size(), 2U);
  EXPECT_EQ(facade_->box_model_queries_[0].layout_object.id, 101);
  EXPECT_EQ(facade_->box_model_queries_[1].transform_node.id, 202);
}

TEST_F(DevToolMediatorTest, GetBoxModelRunsOnUIExecutorCase) {
  facade_->box_model_response_ = std::vector<double>(34, 9);

  devtool::InspectorBoxModelQuery query;
  query.layout_object.id = 301;
  query.transform_node.id = 401;

  std::promise<std::vector<double>> promise;
  auto future = promise.get_future();
  devtool_mediator_->GetBoxModel(query,
                                 [&promise](std::vector<double> box_model) {
                                   promise.set_value(std::move(box_model));
                                 });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_EQ(future.get(), facade_->box_model_response_);
  ASSERT_EQ(facade_->box_model_queries_.size(), 1U);
  EXPECT_EQ(facade_->box_model_queries_[0].layout_object.id, 301);
}

TEST_F(DevToolMediatorTest, GetBoxModelRunsOnTasmThreadCase) {
  facade_->box_model_response_ = std::vector<double>(34, 9);

  devtool::InspectorBoxModelQuery query;
  query.layout_object.id = 303;
  query.transform_node.id = 403;

  auto promise = std::make_shared<std::promise<bool>>();
  auto future = promise->get_future();
  auto tasm_runner = devtool_mediator_->tasm_task_runner_;
  devtool_mediator_->GetBoxModel(
      query, [tasm_runner, promise](std::vector<double>) {
        promise->set_value(tasm_runner->RunsTasksOnCurrentThread());
      });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());
}

TEST_F(DevToolMediatorTest, GetBoxModelsRunsOnTasmThreadCase) {
  facade_->box_model_response_ = std::vector<double>(34, 12);

  std::vector<devtool::InspectorBoxModelQuery> queries(2);
  queries[0].layout_object.id = 101;
  queries[0].transform_node.id = 201;
  queries[1].layout_object.id = 102;
  queries[1].transform_node.id = 202;

  auto promise = std::make_shared<std::promise<bool>>();
  auto future = promise->get_future();
  auto tasm_runner = devtool_mediator_->tasm_task_runner_;
  devtool_mediator_->GetBoxModels(
      queries, [tasm_runner, promise](std::vector<std::vector<double>>) {
        promise->set_value(tasm_runner->RunsTasksOnCurrentThread());
      });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());
}

TEST_F(DevToolMediatorTest, GetLayoutTreeRunsOnTasmThreadCase) {
  auto promise = std::make_shared<std::promise<bool>>();
  auto future = promise->get_future();
  auto tasm_runner = devtool_mediator_->tasm_task_runner_;
  devtool_mediator_->GetLayoutTree(1, [tasm_runner, promise](std::string) {
    promise->set_value(tasm_runner->RunsTasksOnCurrentThread());
  });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());
}

TEST_F(DevToolMediatorTest, GetBoxModelHandlesMissingUIStateCase) {
  devtool::InspectorBoxModelQuery query;
  std::promise<bool> promise;
  auto ui_task_runner = devtool_mediator_->ui_task_runner_;
  auto ui_executor = devtool_mediator_->ui_executor_;

  auto future = promise.get_future();

  devtool_mediator_->ui_task_runner_ = nullptr;
  devtool_mediator_->GetBoxModel(
      query, [&promise](std::vector<double> result) mutable {
        EXPECT_TRUE(result.empty());
        promise.set_value(true);
      });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());

  promise = {};
  devtool_mediator_->ui_task_runner_ = ui_task_runner;
  devtool_mediator_->ui_executor_ = nullptr;
  future = promise.get_future();
  devtool_mediator_->GetBoxModel(
      query, [&promise](std::vector<double> result) mutable {
        EXPECT_TRUE(result.empty());
        promise.set_value(true);
      });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());
  devtool_mediator_->ui_executor_ = ui_executor;
}

TEST_F(DevToolMediatorTest, GetLayoutTreeHandlesMissingUIStateCase) {
  std::promise<bool> promise;
  auto ui_task_runner = devtool_mediator_->ui_task_runner_;
  auto ui_executor = devtool_mediator_->ui_executor_;

  auto future = promise.get_future();

  devtool_mediator_->ui_task_runner_ = nullptr;
  devtool_mediator_->GetLayoutTree(1, [&promise](std::string layout_tree) {
    EXPECT_TRUE(layout_tree.empty());
    promise.set_value(true);
  });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());

  promise = {};
  devtool_mediator_->ui_task_runner_ = ui_task_runner;
  devtool_mediator_->ui_executor_ = nullptr;
  future = promise.get_future();
  devtool_mediator_->GetLayoutTree(1, [&promise](std::string layout_tree) {
    EXPECT_TRUE(layout_tree.empty());
    promise.set_value(true);
  });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_TRUE(future.get());
  devtool_mediator_->ui_executor_ = ui_executor;
}

TEST_F(DevToolMediatorTest, BoxModelDomCommandsRunOnTASMThreadCase) {
  Json::Value res;
  Json::Reader reader;
  devtool_mediator_->GetDocumentWithBoxModel(
      std::make_shared<devtool::CDPResponder>(message_sender_, 50), {});
  FlushTasmTasks();
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 50);
  EXPECT_EQ(res["error"]["code"], -32000);

  Json::Value params;
  params["nodeId"] = 0;
  devtool_mediator_->DOM_GetBoxModel(
      std::make_shared<devtool::CDPResponder>(message_sender_, 51), params);
  FlushTasmTasks();
  FlushDevToolTasks();
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 51);
  EXPECT_EQ(res["result"]["error"]["code"], -32000);
}

TEST_F(DevToolMediatorTest, LayerTreeCommandsRunOnTASMThreadCase) {
  devtool_mediator_->LayerTreeEnable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 51),
      Json::Value());
  devtool_mediator_->LayerTreeDisable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 52),
      Json::Value());
  devtool_mediator_->SendLayerTreeDidChangeEvent();
  Json::Value params(Json::objectValue);
  params["layerId"] = "0";
  devtool_mediator_->CompositingReasons(
      std::make_shared<devtool::CDPResponder>(message_sender_, 53), params);
  FlushTasmTasks();

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"], 53);
  EXPECT_EQ(response["result"]["compositingReasons"],
            Json::Value(Json::arrayValue));
  EXPECT_EQ(response["result"]["compositingReasonsIds"],
            Json::Value(Json::arrayValue));
  EXPECT_FALSE(devtool_mediator_->element_executor_->layer_tree_enabled_);
}

TEST_F(DevToolMediatorTest, LynxGetPropertyElementNull) {
  Json::Value param;
  param["nodeId"] = 0;
  devtool_mediator_->LynxGetProperties(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0), param);
  tasm_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {\n      \"properties\" : "
            "\"\"\n   }\n}\n");
}

TEST_F(DevToolMediatorTest, LynxGetDataElementNull) {
  Json::Value param;
  param["nodeId"] = 0;
  devtool_mediator_->LynxGetData(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0), param);
  tasm_thread_->Join();
  EXPECT_EQ(
      devtool::MockReceiver::GetInstance().received_message_.second,
      "{\n   \"id\" : 0,\n   \"result\" : {\n      \"data\" : \"\"\n   }\n}\n");
}

TEST_F(DevToolMediatorTest, LynxGetComponentIdElementNull) {
  Json::Value param;
  param["nodeId"] = 0;
  devtool_mediator_->LynxGetComponentId(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0), param);
  tasm_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {\n      \"componentId\" : "
            "-1\n   }\n}\n");
}

TEST_F(DevToolMediatorTest, LynxSetTraceMode) {
  Json::Value param = Json::Value(Json::ValueType::objectValue);
  param["enableTraceMode"] = true;

  devtool_mediator_->LynxSetTraceMode(
      std::make_shared<devtool::CDPResponder>(message_sender_, 123), param);
  devtool_thread_->Join();

  // The new behavior is to log a warning and return an error object
  // to explicitly tell the client this method is dead.
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"error\" : {\n      \"code\" : -32601,\n      \"message\" "
            ": \"SetTraceMode is deprecated. Use global messages.\"\n   },\n   "
            "\"id\" : 123\n}\n");
}

TEST_F(DevToolMediatorTest, GetLynxVersion) {
  devtool_mediator_->LynxGetVersion(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  devtool_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : \"1.1.5\"\n}\n");
}

TEST_F(DevToolMediatorTest, GetRectToWindow) {
  devtool_mediator_->LynxGetRectToWindow(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {\n      \"height\" : 1.0,\n   "
            "   \"left\" : 1.0,\n      \"top\" : 1.0,\n      \"width\" : 1.0\n "
            "  }\n}\n");
}

TEST_F(DevToolMediatorTest, LynxTransferData) {
  devtool_mediator_->LynxTransferData(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, LynxGetScreenshot) {
  devtool_mediator_->GetScreenshot(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, LynxGetViewLocationOnScreen) {
  devtool_mediator_->LynxGetViewLocationOnScreen(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {\n      \"x\" : 1,\n      "
            "\"y\" : 1\n   }\n}\n");
}

TEST_F(DevToolMediatorTest, LynxSendEventToVM) {
  devtool_mediator_->LynxSendEventToVM(
      std::make_shared<devtool::CDPResponder>(message_sender_, 0),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, LynxCommandsWithoutTaskRunnersReturnServerError) {
  auto expect_server_error = [](int id) {
    Json::Value response;
    Json::Reader reader;
    ASSERT_TRUE(reader.parse(
        devtool::MockReceiver::GetInstance().received_message_.second,
        response));
    EXPECT_EQ(response["id"], id);
    EXPECT_EQ(response["error"]["code"].asInt(),
              static_cast<int>(devtool::CDPErrorCode::ServerError));
    EXPECT_EQ(response["error"]["message"], "Lynx target is unavailable");
    devtool::MockReceiver::GetInstance().ResetAll();
  };

  auto tasm_runner = devtool_mediator_->tasm_task_runner_;
  devtool_mediator_->tasm_task_runner_ = nullptr;
  devtool_mediator_->LynxGetProperties(
      std::make_shared<devtool::CDPResponder>(message_sender_, 101),
      Json::Value());
  expect_server_error(101);
  devtool_mediator_->tasm_task_runner_ = tasm_runner;

  auto ui_runner = devtool_mediator_->ui_task_runner_;
  devtool_mediator_->ui_task_runner_ = nullptr;
  devtool_mediator_->GetScreenshot(
      std::make_shared<devtool::CDPResponder>(message_sender_, 102),
      Json::Value());
  expect_server_error(102);
  devtool_mediator_->ui_task_runner_ = ui_runner;

  auto devtool_runner = devtool_mediator_->default_task_runner_;
  devtool_mediator_->default_task_runner_ = nullptr;
  devtool_mediator_->LynxGetVersion(
      std::make_shared<devtool::CDPResponder>(message_sender_, 103),
      Json::Value());
  expect_server_error(103);
  devtool_mediator_->default_task_runner_ = devtool_runner;
}

TEST_F(DevToolMediatorTest, LynxCommandsWithoutExecutorsReturnServerError) {
  auto expect_server_error = [](int id) {
    Json::Value response;
    Json::Reader reader;
    ASSERT_TRUE(reader.parse(
        devtool::MockReceiver::GetInstance().received_message_.second,
        response));
    EXPECT_EQ(response["id"], id);
    EXPECT_EQ(response["error"]["code"].asInt(),
              static_cast<int>(devtool::CDPErrorCode::ServerError));
    EXPECT_EQ(response["error"]["message"], "Lynx target is unavailable");
    devtool::MockReceiver::GetInstance().ResetAll();
  };

  auto element_executor = devtool_mediator_->element_executor_;
  devtool_mediator_->element_executor_ = nullptr;
  devtool_mediator_->LynxGetProperties(
      std::make_shared<devtool::CDPResponder>(message_sender_, 104),
      Json::Value());
  expect_server_error(104);
  devtool_mediator_->element_executor_ = element_executor;

  auto ui_executor = devtool_mediator_->ui_executor_;
  devtool_mediator_->ui_executor_ = nullptr;
  devtool_mediator_->GetScreenshot(
      std::make_shared<devtool::CDPResponder>(message_sender_, 105),
      Json::Value());
  expect_server_error(105);
  devtool_mediator_->ui_executor_ = ui_executor;

  auto devtool_executor = devtool_mediator_->devtool_executor_;
  devtool_mediator_->devtool_executor_ = nullptr;
  devtool_mediator_->LynxGetVersion(
      std::make_shared<devtool::CDPResponder>(message_sender_, 106),
      Json::Value());
  expect_server_error(106);
  devtool_mediator_->devtool_executor_ = devtool_executor;
}

TEST_F(DevToolMediatorTest, LogDisable) {
  Json::Value params;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 0);
  devtool_mediator_->LogDisable(responder, params);
  devtool_thread_->Join();
  EXPECT_FALSE(
      devtool_mediator_->devtool_executor_->console_msg_manager_->enable_);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, LogClear) {
  Json::Value params;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 0);
  devtool_mediator_->LogClear(responder, params);
  devtool_thread_->Join();
  EXPECT_TRUE(devtool_mediator_->devtool_executor_->console_msg_manager_
                  ->log_messages_.empty());
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 0,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, LogEntryAdded) {
  lynx::runtime::js::ConsoleMessage param("test", 2, 0);
  auto clear_responder =
      std::make_shared<devtool::CDPResponder>(message_sender_, 0);
  devtool_mediator_->LogClear(clear_responder, Json::Value());
  auto enable_responder =
      std::make_shared<devtool::CDPResponder>(message_sender_, 0);
  devtool_mediator_->LogEnable(enable_responder, Json::Value());
  devtool_mediator_->SendLogEntryAddedEvent(std::move(param));
  devtool_thread_->Join();
  EXPECT_FALSE(devtool_mediator_->devtool_executor_->console_msg_manager_
                   ->log_messages_.empty());
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.second.find(
          "Log.entryAdded") != std::string::npos);
}

TEST_F(DevToolMediatorTest, StartMemoryTracing) {
  Json::Value params;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  lynx::devtool::LynxGlobalDevToolMediator::GetInstance().MemoryStartTracing(
      responder, params);
  devtool_thread_->Join();
  sleep(1);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, StopMemoryTracing) {
  Json::Value params;
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  lynx::devtool::LynxGlobalDevToolMediator::GetInstance().MemoryStopTracing(
      responder, params);
  devtool_thread_->Join();
  sleep(1);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest,
       StartMemoryTracingWithoutTaskRunnerReturnsServerError) {
  auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
  auto task_runner = mediator.default_task_runner_;
  mediator.default_task_runner_ = nullptr;

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  mediator.MemoryStartTracing(responder, Json::Value());
  mediator.default_task_runner_ = task_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Cannot find default task runner");
}

TEST_F(DevToolMediatorTest,
       StopMemoryTracingWithoutTaskRunnerReturnsServerError) {
  auto& mediator = devtool::LynxGlobalDevToolMediator::GetInstance();
  auto task_runner = mediator.default_task_runner_;
  mediator.default_task_runner_ = nullptr;

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  mediator.MemoryStopTracing(responder, Json::Value());
  mediator.default_task_runner_ = task_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Cannot find default task runner");
}

TEST_F(DevToolMediatorTest, HighlightTest) {
  devtool_mediator_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  FlushTasmTasks();
  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"], 1);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"], "Invalid nodeId: expected integer");
  EXPECT_FALSE(response.isMember("result"));

  devtool_mediator_->HideHighlight(
      std::make_shared<devtool::CDPResponder>(message_sender_, 2),
      Json::Value());
  FlushTasmTasks();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 2,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, GetAllTimingInfoTest) {
  devtool_mediator_->getAllTimingInfo(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, GetAllPerformanceEntriesTest) {
  devtool_mediator_->getAllPerformanceEntries(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  ui_thread_->Join();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(DevToolMediatorTest, AddCDPEventListener) {
  auto listener_sender =
      std::make_shared<devtool::CDPEventListenerSenderMock>();
  devtools_ng_->AddCDPEventListener("test", listener_sender);
  EXPECT_TRUE(devtool_mediator_->cdp_event_listener_map_.find("test") !=
              devtool_mediator_->cdp_event_listener_map_.end());
  EXPECT_EQ(
      listener_sender.get(),
      devtool_mediator_->cdp_event_listener_map_.find("test")->second.get());
}

TEST_F(DevToolMediatorTest, RemoveCDPEventListener) {
  auto listener_sender =
      std::make_shared<devtool::CDPEventListenerSenderMock>();
  devtools_ng_->AddCDPEventListener("test", listener_sender);
  EXPECT_TRUE(devtool_mediator_->cdp_event_listener_map_.find("test") !=
              devtool_mediator_->cdp_event_listener_map_.end());
  devtools_ng_->RemoveCDPEventListener("test");
  EXPECT_TRUE(devtool_mediator_->cdp_event_listener_map_.find("test") ==
              devtool_mediator_->cdp_event_listener_map_.end());
}

TEST_F(DevToolMediatorTest, SendCDPEventJson) {
  auto listener_sender =
      std::make_shared<devtool::CDPEventListenerSenderMock>();
  devtools_ng_->AddCDPEventListener("test", listener_sender);

  Json::Value msg_json(Json::ValueType::objectValue);
  msg_json["method"] = "DOM.documentUpdated";
  devtool_mediator_->SendCDPEvent(msg_json);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"method\" : \"DOM.documentUpdated\"\n}\n");

  cdp_event_listener_thread_->Join();
  EXPECT_EQ(listener_sender->received_msg_.second,
            "{\n   \"method\" : \"DOM.documentUpdated\"\n}\n");
}

TEST_F(DevToolMediatorTest, SendCDPEventString) {
  auto listener_sender =
      std::make_shared<devtool::CDPEventListenerSenderMock>();
  devtools_ng_->AddCDPEventListener("test", listener_sender);

  Json::Value msg_json(Json::ValueType::objectValue);
  msg_json["method"] = "DOM.documentUpdated";
  std::string msg_str = msg_json.toStyledString();
  devtool_mediator_->SendCDPEvent(msg_str);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"method\" : \"DOM.documentUpdated\"\n}\n");

  cdp_event_listener_thread_->Join();
  EXPECT_EQ(listener_sender->received_msg_.second,
            "{\n   \"method\" : \"DOM.documentUpdated\"\n}\n");
}

TEST_F(DevToolMediatorTest, InspectorDisableReturnsSuccess) {
  class InspectorResponseSender : public devtool::MessageSenderMock {
   public:
    using devtool::MessageSenderMock::SendMessage;

    void SendMessage(const std::string& type,
                     const Json::Value& message) override {
      EXPECT_EQ(type, "CDP");
      messages_.push_back(message);
    }

    std::vector<Json::Value> messages_;
  };
  auto response_sender = std::make_shared<InspectorResponseSender>();
  auto listener_sender =
      std::make_shared<devtool::CDPEventListenerSenderMock>();
  devtool_mediator_->AddCDPEventListener("InspectorTest", listener_sender);
  devtool::InspectorAgent agent(devtool_mediator_);
  Json::Value message(Json::objectValue);
  message["method"] = "Inspector.disable";

  agent.CallMethod(std::make_shared<devtool::CDPResponder>(response_sender, 2),
                   message);

  ASSERT_EQ(response_sender->messages_.size(), 1u);
  const auto& response = response_sender->messages_[0];
  EXPECT_EQ(response["id"].asInt64(), 2);
  EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
  EXPECT_FALSE(response.isMember("error"));
  EXPECT_FALSE(response.isMember("method"));

  FlushDevToolTasks();
  cdp_event_listener_thread_->Join();
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.first.empty());
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.second.empty());
  EXPECT_TRUE(listener_sender->received_msg_.first.empty());
  EXPECT_TRUE(listener_sender->received_msg_.second.empty());
}

TEST_F(DevToolMediatorTest, NetworkCaptureEnqueuedAfterDisableIsDropped) {
  auto observer = devtool_mediator_->devtool_executor_->network_observer_;
  devtool::MockReceiver::GetInstance().ResetAll();

  devtool_mediator_->NetworkEnable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  FlushDevToolTasks();
  ASSERT_TRUE(observer->IsEnabled());

  // Block the DevTool runner so the queue order below is fixed.
  auto blocker_started = std::make_shared<std::promise<void>>();
  auto blocker_started_future = blocker_started->get_future();
  auto release_blocker = std::make_shared<std::promise<void>>();
  auto release_blocker_future = release_blocker->get_future().share();
  devtool_mediator_->default_task_runner_->PostTask(
      [blocker_started, release_blocker_future]() {
        blocker_started->set_value();
        release_blocker_future.wait();
      });
  ASSERT_EQ(blocker_started_future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);

  // The producer side may still pass the enabled fast-path while a disable is
  // racing: the capture is enqueued behind the disable command and must be
  // dropped by the execution-time enabled check.
  devtool_mediator_->NetworkDisable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 2),
      Json::Value());

  devtool::NetworkRequestInfo request;
  request.url = "https://example.com/network-after-disable";
  request.method = "GET";
  ASSERT_FALSE(observer->RequestWillBeSent(request).empty());

  release_blocker->set_value();
  FlushDevToolTasks();

  EXPECT_FALSE(observer->IsEnabled());
  // The disable OK response is the last message; the capture was dropped.
  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 2);
  EXPECT_TRUE(res["result"].isObject());
}

TEST_F(DevToolMediatorTest, SetTag) {
  std::string test_tag = "test";
  // Test when js_debugger_ is nullptr
  devtool_mediator_->SetTag(test_tag);

  // Test when js_debugger_ is not nullptr
  auto js_debugger = std::make_shared<devtool::InspectorJavaScriptDebuggerImpl>(
      devtool_mediator_, devtool_mediator_->view_id_);
  devtool_mediator_->js_debugger_ = js_debugger;
  devtool_mediator_->SetTag(test_tag);
  EXPECT_EQ(js_debugger->GetInspectorRuntimeObserver()->GetTag(), test_tag);
}

TEST_F(DevToolMediatorTest, GlobalPropsCommandsRunOnTasmThreadCase) {
  devtool_mediator_->GlobalPropsEnable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  FlushTasmTasks();
  EXPECT_TRUE(devtool_mediator_->element_executor_->IsGlobalPropsEnabled());
  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 1);
  EXPECT_TRUE(res["result"].isObject());

  devtool_mediator_->GlobalPropsDisable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      Json::Value());
  FlushTasmTasks();
  EXPECT_FALSE(devtool_mediator_->element_executor_->IsGlobalPropsEnabled());

  devtool_mediator_->GlobalPropsGet(
      std::make_shared<devtool::CDPResponder>(message_sender_, 2),
      Json::Value());
  FlushTasmTasks();
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 2);
  // Fixture constructs the executor without a tasm, so global props is empty.
  EXPECT_TRUE(res["result"]["globalProps"].isObject());
  EXPECT_TRUE(res["result"]["globalProps"].empty());
  EXPECT_EQ(res["result"]["timestamp"].asUInt64(), 0u);

  Json::Value replace_params(Json::ValueType::objectValue);
  replace_params["globalProps"]["key"] = "value";
  devtool_mediator_->GlobalPropsReplace(
      std::make_shared<devtool::CDPResponder>(message_sender_, 3),
      replace_params);
  FlushTasmTasks();
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 3);
  // Fixture's executor has no tasm, so replace reports the unavailable error.
  EXPECT_EQ(res["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(res["error"]["message"], "GlobalProps.replace is unavailable");
}

TEST_F(DevToolMediatorTest, GlobalPropsCommandsWhenTasmRunnerUnavailableCase) {
  auto runner = devtool_mediator_->tasm_task_runner_;
  devtool_mediator_->tasm_task_runner_ = nullptr;

  std::vector<std::function<void()>> commands = {
      [&] {
        devtool_mediator_->GlobalPropsEnable(
            std::make_shared<devtool::CDPResponder>(message_sender_, 7),
            Json::Value());
      },
      [&] {
        devtool_mediator_->GlobalPropsDisable(
            std::make_shared<devtool::CDPResponder>(message_sender_, 7),
            Json::Value());
      },
      [&] {
        devtool_mediator_->GlobalPropsGet(
            std::make_shared<devtool::CDPResponder>(message_sender_, 7),
            Json::Value());
      },
      [&] {
        devtool_mediator_->GlobalPropsReplace(
            std::make_shared<devtool::CDPResponder>(message_sender_, 7),
            Json::Value());
      },
  };

  for (auto& command : commands) {
    command();
    Json::Value res;
    Json::Reader reader;
    ASSERT_TRUE(reader.parse(
        devtool::MockReceiver::GetInstance().received_message_.second, res));
    EXPECT_EQ(res["error"]["code"].asInt(),
              static_cast<int>(devtool::CDPErrorCode::ServerError));
    EXPECT_EQ(res["error"]["message"], "GlobalProps target is unavailable");
    EXPECT_EQ(res["id"], 7);
    devtool::MockReceiver::GetInstance().ResetAll();
  }

  devtool_mediator_->tasm_task_runner_ = runner;
}

TEST_F(DevToolMediatorTest, GlobalPropsChangedUpdatesTimestampCase) {
  // The timestamp advances even when the domain is disabled.
  devtool_mediator_->GlobalPropsChanged();
  FlushTasmTasks();
  EXPECT_GT(devtool_mediator_->element_executor_->GetLastGlobalPropsTimestamp(),
            0u);

  // When enabled, a GlobalProps.changed event is emitted.
  devtool::MockReceiver::GetInstance().ResetAll();
  devtool_mediator_->element_executor_->global_props_enabled_ = true;
  devtool_mediator_->GlobalPropsChanged();
  FlushTasmTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["method"], "GlobalProps.changed");
  EXPECT_GT(res["params"]["timestamp"].asUInt64(), 0u);
  EXPECT_EQ(res["params"]["changes"].size(), 1u);
  EXPECT_EQ(res["params"]["changes"][0]["operation"], "replace");
}

}  // namespace testing
}  // namespace lynx

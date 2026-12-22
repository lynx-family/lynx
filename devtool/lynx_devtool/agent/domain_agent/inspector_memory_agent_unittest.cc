// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_memory_agent.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "base/include/application_directory.h"
#include "base/include/closure.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "base/include/fml/thread.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "devtool/base_devtool/native/public/cdp_error_code.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_io_agent.h"
#include "devtool/testing/mock/global_devtool_platform_facade_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace testing {

class TestMessageSender : public MessageSender {
 public:
  void SendMessage(const std::string& type, const Json::Value& msg) override {
    OnMessage(type, msg.toStyledString());
  }

  void SendMessage(const std::string& type, const std::string& msg) override {
    OnMessage(type, msg);
  }

  void ResetReceivedMessage() {
    std::lock_guard<std::mutex> lock(mutex_);
    received_message_ = {"", ""};
    has_received_message_ = false;
  }

  std::pair<std::string, std::string> GetReceivedMessage() {
    std::lock_guard<std::mutex> lock(mutex_);
    return received_message_;
  }

  bool WaitForMessage(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    return message_cv_.wait_for(lock, timeout,
                                [this]() { return has_received_message_; });
  }

 private:
  void OnMessage(const std::string& type, const std::string& msg) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      received_message_ = std::make_pair(type, msg);
      has_received_message_ = true;
    }
    message_cv_.notify_all();
  }

  std::mutex mutex_;
  std::condition_variable message_cv_;
  std::pair<std::string, std::string> received_message_;
  bool has_received_message_ = false;
};

class InspectorMemoryAgentTest : public ::testing::Test {
 public:
  static void SetUpTestSuite() { base::UIThread::Init(); }

  void SetUp() override {
    sender_ = std::make_shared<TestMessageSender>();
    agent_ = std::make_shared<InspectorMemoryAgent>();
    sender_->ResetReceivedMessage();
    lynx::testing::GlobalDevToolPlatformFacadeMock::MemoryUsageResultJson() =
        "{}";
    lynx::testing::GlobalDevToolPlatformFacadeMock::MemoryUsageErrorMessage() =
        "";
    lynx::testing::GlobalDevToolPlatformFacadeMock::LastMemoryUsageTimeoutMs() =
        -1;
  }

  Json::Value ReadLastMessage() {
    Json::Value value;
    Json::Reader reader;
    const auto message = sender_->GetReceivedMessage();
    EXPECT_TRUE(reader.parse(message.second, value, false));
    return value;
  }

  bool WaitForLastMessage() {
    return sender_->WaitForMessage(std::chrono::milliseconds(1000));
  }

  // Drives the agent through a CDPResponder built from the test sender and the
  // message id, mirroring how DevToolMessageDispatcher dispatches CDP requests.
  void CallMethod(const Json::Value& message) {
    auto responder =
        std::make_shared<CDPResponder>(sender_, message["id"].asInt64());
    agent_->CallMethod(responder, message);
  }

 protected:
  std::shared_ptr<InspectorMemoryAgent> agent_;
  std::shared_ptr<TestMessageSender> sender_;
};

TEST_F(InspectorMemoryAgentTest, HeapCaptureRejectsAStaleProcess) {
  Json::Value msg(Json::objectValue);
  msg["id"] = 1;
  msg["method"] = "Memory.heapSnapshot";
  msg["params"]["captureId"] = "retry";
  msg["params"]["process"] = "ended-process";
  msg["params"]["instanceId"] = 21;
  CallMethod(msg);
  ASSERT_TRUE(WaitForLastMessage());
  EXPECT_EQ(ReadLastMessage()["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  sender_->ResetReceivedMessage();
  msg["params"].removeMember("instanceId");
  CallMethod(msg);
  ASSERT_TRUE(WaitForLastMessage());
  EXPECT_EQ(ReadLastMessage()["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
}

TEST_F(InspectorMemoryAgentTest,
       HeapSnapshotRejectsUnknownReadsAndMalformedStarts) {
  Json::Value msg(Json::objectValue);
  msg["id"] = 1;
  msg["method"] = "Memory.heapSnapshot";
  CallMethod(msg);
  ASSERT_TRUE(WaitForLastMessage());
  const auto inventory = ReadLastMessage()["result"];
  ASSERT_TRUE(inventory["pages"].isArray());
  ASSERT_TRUE(inventory["process"].isString());

  auto expect_invalid = [&] {
    sender_->ResetReceivedMessage();
    CallMethod(msg);
    ASSERT_TRUE(WaitForLastMessage());
    EXPECT_EQ(ReadLastMessage()["error"]["code"].asInt(),
              static_cast<int>(CDPErrorCode::InvalidParams));
  };
  msg["params"]["process"] = inventory["process"];
  msg["params"]["captureId"] = "never-started";
  expect_invalid();
  for (const auto& id :
       {Json::Value(), Json::Value(-1), Json::Value("1"), Json::Value(1.5)}) {
    msg["params"]["instanceId"] = id;
    expect_invalid();
  }
  msg["params"]["instanceId"] = 21;
  for (const auto& key :
       {Json::Value(""), Json::Value(1), Json::Value(std::string(65, 'a'))}) {
    msg["params"]["captureId"] = key;
    expect_invalid();
  }
  msg["params"] = Json::Value(Json::arrayValue);
  expect_invalid();
}

namespace {
class SnapshotVM final : public runtime::js::VMInstance {
 public:
  runtime::js::JSRuntimeType GetRuntimeType() const override {
    return runtime::js::JSRuntimeType::quickjs;
  }
  std::string GetDebugDescription() const override { return "quickjs(gc)"; }
  std::unique_ptr<base::Buffer> TakeHeapSnapshot(int32_t slot,
                                                 const char*& error) override {
    ++captures;
    resume.Wait();
    error = nullptr;
    return std::make_unique<base::StringBuffer>("slot-" + std::to_string(slot));
  }

  fml::ManualResetWaitableEvent resume;
  std::atomic<int> captures{0};
};
}  // namespace

TEST_F(InspectorMemoryAgentTest, ReopensExitedSlotSnapshotWithoutRecapturing) {
  using tasm::performance::GlobalMemoryMonitor;
  using tasm::performance::MemoryMonitor;
  constexpr int kInstance = 1810;
  constexpr int kSlot = 4;
  const auto key =
      std::to_string(fml::TimePoint::Now().ToEpochDelta().ToNanoseconds());
  const auto dir =
      std::filesystem::temp_directory_path() / ("lynx-heap-" + key);
  ASSERT_TRUE(std::filesystem::create_directory(dir));
  const auto old_dir = base::GetApplicationDataDirectory();
  base::SetApplicationDataDirectory(dir.u8string());
  auto& settings =
      const_cast<MemoryMonitor::Settings&>(MemoryMonitor::GetSettings());
  const auto old_settings = settings;
  auto reporter = tasm::report::EventTrackerPlatformImpl::GetReportTaskRunner();
  reporter->PostSyncTask([&] {
    settings.global.enabled = 1;
    settings.page_residency.enabled = 0;
  });

  fml::Thread js("heap-test");
  auto vm = std::make_shared<SnapshotVM>();
  auto& monitor = GlobalMemoryMonitor::GetInstance();
  ::fml::ScopedCleanupClosure cleanup([&] {
    vm->resume.Signal();
    monitor.OnBtsVMDestroy(vm.get());
    reporter->PostSyncTask([&] { settings = old_settings; });
    base::SetApplicationDataDirectory(old_dir);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    EXPECT_FALSE(ec) << ec.message();
  });
  js.GetTaskRunner()->PostSyncTask([&] {
    monitor.OnBtsVMCreate("shared", "", vm);
    monitor.OnBtsVMSlotAllocate(vm.get(), kSlot);
    monitor.OnInstanceCreated(kInstance, 1, [vm](auto& page) {
      page.bts_vm = vm.get();
      page.bts_runtime_type = vm->GetRuntimeType();
      page.bts_known = true;
      page.group_id = "shared";
      page.slot = kSlot;
    });
    monitor.OnInstanceDestroyed(kInstance, 2);
  });

  auto request = [&](CDPDomainAgentBase& domain, const char* method,
                     const Json::Value& params) {
    sender_->ResetReceivedMessage();
    Json::Value msg;
    msg["method"] = method;
    msg["params"] = params;
    domain.CallMethod(std::make_shared<CDPResponder>(sender_, 1), msg);
    EXPECT_TRUE(WaitForLastMessage());
    return ReadLastMessage();
  };
  auto heap = [&](const Json::Value& params) {
    return request(*agent_, "Memory.heapSnapshot", params);
  };
  const auto inventory = heap(Json::Value())["result"];
  Json::Value target;
  for (const auto& page : inventory["pages"]) {
    if (page["instanceId"].asInt() == kInstance) target = page;
  }
  ASSERT_TRUE(target["slotTracked"].asBool());
  EXPECT_EQ(target["slot"].asInt(), kSlot);
  EXPECT_EQ(target["exitedAtMs"].asInt64(), 2);

  Json::Value read;
  read["process"] = inventory["process"];
  read["captureId"] = key;
  auto start = read;
  start["instanceId"] = kInstance;
  ASSERT_TRUE(heap(start).isMember("result"));
  EXPECT_TRUE(heap(read)["result"]["pending"].asBool());
  auto competing = start;
  competing["captureId"] = key + "-other";
  EXPECT_EQ(heap(competing)["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::ServerError));
  vm->resume.Signal();

  InspectorIOAgent io;
  for (int attempt = 0; attempt < 2; ++attempt) {
    Json::Value file;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
      auto reply = heap(read);
      ASSERT_TRUE(reply.isMember("result")) << reply;
      file = reply["result"];
      if (!file["pending"].asBool()) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    ASSERT_TRUE(file["stream"].isString());
    EXPECT_EQ(file["size"].asInt64(), 6);
    EXPECT_EQ(file["description"].asString(), "quickjs(gc)");
    // Replaying the start must leave this reader open and at byte zero.
    EXPECT_TRUE(heap(start).isMember("result"));
    Json::Value stream;
    stream["handle"] = file["stream"];
    stream["size"] = 16;
    auto chunk = request(io, "IO.read", stream)["result"];
    EXPECT_TRUE(chunk["base64Encoded"].asBool());
    EXPECT_TRUE(chunk["eof"].asBool());
    EXPECT_EQ(chunk["data"].asString(), "c2xvdC00");  // "slot-4"
    EXPECT_TRUE(request(io, "IO.close", stream).isMember("result"));
  }
  EXPECT_EQ(vm->captures.load(), 1);
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageReturnsPlatformResult) {
  lynx::testing::GlobalDevToolPlatformFacadeMock::MemoryUsageResultJson() =
      "{\"collectionStatus\":\"completed\",\"totalBytes\":1024,"
      "\"instances\":[]}";

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 1;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = 20;
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  EXPECT_EQ(sender_->GetReceivedMessage().first, "CDP");
  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 1);
  EXPECT_EQ(lynx::testing::GlobalDevToolPlatformFacadeMock::
                LastMemoryUsageTimeoutMs(),
            20);
  EXPECT_EQ(response["result"]["collectionStatus"].asString(), "completed");
  EXPECT_EQ(response["result"]["totalBytes"].asInt64(), 1024);
  EXPECT_TRUE(response["result"]["instances"].isArray());
}

TEST_F(InspectorMemoryAgentTest, WaitForLastMessageAcceptsEmptyPayload) {
  sender_->SendMessage("CDP", std::string());

  ASSERT_TRUE(WaitForLastMessage());
  const auto message = sender_->GetReceivedMessage();
  EXPECT_EQ(message.first, "CDP");
  EXPECT_TRUE(message.second.empty());
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsInvalidTimeout) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 2;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = "fast";
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 2);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid timeoutMs: expected integer milliseconds");
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageUsesDefaultTimeout) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 7;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = 0;
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 7);
  EXPECT_TRUE(response["result"].isObject());
  EXPECT_EQ(lynx::testing::GlobalDevToolPlatformFacadeMock::
                LastMemoryUsageTimeoutMs(),
            0);
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsNegativeTimeout) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 10;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = -1;
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 10);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid timeoutMs: expected non-negative integer milliseconds");
  EXPECT_EQ(lynx::testing::GlobalDevToolPlatformFacadeMock::
                LastMemoryUsageTimeoutMs(),
            -1);
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsTooLargeTimeout) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 8;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = 300001;
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 8);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid timeoutMs: expected value <= 300000");
  EXPECT_EQ(lynx::testing::GlobalDevToolPlatformFacadeMock::
                LastMemoryUsageTimeoutMs(),
            -1);
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsUint64Timeout) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 9;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"]["timeoutMs"] = Json::Value(
      static_cast<Json::UInt64>(std::numeric_limits<int64_t>::max()) + 1);
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 9);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid timeoutMs: expected value <= 300000");
  EXPECT_EQ(lynx::testing::GlobalDevToolPlatformFacadeMock::
                LastMemoryUsageTimeoutMs(),
            -1);
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsInvalidParams) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 3;
  message["method"] = "Memory.getAllMemoryUsage";
  message["params"] = 1;
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 3);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid params: expected object");
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageForwardsPlatformError) {
  lynx::testing::GlobalDevToolPlatformFacadeMock::MemoryUsageErrorMessage() =
      "platform query failed";

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 4;
  message["method"] = "Memory.getAllMemoryUsage";
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 4);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"].asString(), "platform query failed");
}

TEST_F(InspectorMemoryAgentTest, GetAllMemoryUsageRejectsInvalidPlatformJson) {
  lynx::testing::GlobalDevToolPlatformFacadeMock::MemoryUsageResultJson() =
      "not json";

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 5;
  message["method"] = "Memory.getAllMemoryUsage";
  CallMethod(message);
  ASSERT_TRUE(WaitForLastMessage());

  Json::Value response = ReadLastMessage();
  EXPECT_EQ(response["id"].asInt64(), 5);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(CDPErrorCode::InternalError));
  EXPECT_EQ(response["error"]["message"].asString(),
            "Invalid memory usage result JSON");
}

TEST_F(InspectorMemoryAgentTest, UnknownAndRemovedMethodsReturnMethodNotFound) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 6;
  for (const char* method :
       {"Memory.unknown", "Memory.startTracing", "Memory.stopTracing"}) {
    SCOPED_TRACE(method);
    sender_->ResetReceivedMessage();
    message["method"] = method;
    CallMethod(message);
    ASSERT_TRUE(WaitForLastMessage());
    const auto response = ReadLastMessage();
    EXPECT_EQ(response["id"].asInt64(), 6);
    EXPECT_EQ(response["error"]["code"].asInt(),
              static_cast<int>(CDPErrorCode::MethodNotFound));
    EXPECT_EQ(response["error"]["message"].asString(),
              std::string("'") + method + "' wasn't found");
  }
}

}  // namespace testing
}  // namespace devtool
}  // namespace lynx

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_hsr_agent.h"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "core/base/threading/task_runner_manufactor.h"
#include "devtool/base_devtool/native/public/devtool_message_dispatcher.h"
#include "devtool/base_devtool/native/test/mock_receiver.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator_base.h"
#include "devtool/testing/mock/global_devtool_platform_facade_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace testing {
namespace {

class HSRMessageSender : public MessageSender {
 public:
  void SendMessage(const std::string& type, const Json::Value& msg) override {
    EXPECT_EQ(type, "CDP");
    std::lock_guard<std::mutex> lock(mutex_);
    messages_.push_back(msg);
    response_thread_ = std::this_thread::get_id();
    condition_.notify_all();
  }

  void SendMessage(const std::string& type, const std::string& msg) override {
    Json::Value parsed;
    Json::Reader reader;
    ASSERT_TRUE(reader.parse(msg, parsed));
    SendMessage(type, parsed);
  }

  Json::Value WaitForResponse() {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!condition_.wait_for(lock, std::chrono::seconds(2),
                             [this] { return !messages_.empty(); })) {
      ADD_FAILURE() << "Missing HSR response";
      return {};
    }
    EXPECT_EQ(messages_.size(), 1u);
    auto response = messages_.front();
    messages_.clear();
    return response;
  }

  size_t MessageCount() {
    std::lock_guard<std::mutex> lock(mutex_);
    return messages_.size();
  }

  std::thread::id ResponseThread() {
    std::lock_guard<std::mutex> lock(mutex_);
    return response_thread_;
  }

 private:
  std::mutex mutex_;
  std::condition_variable condition_;
  std::vector<Json::Value> messages_;
  std::thread::id response_thread_;
};

class HSRMessageDispatcher : public DevToolMessageDispatcher {
 public:
  std::shared_ptr<MessageSender> GetSender() const override { return sender; }
  std::shared_ptr<HSRMessageSender> sender =
      std::make_shared<HSRMessageSender>();
};

class HSRFacade : public lynx::testing::GlobalDevToolPlatformFacadeMock {
 public:
  void HandleHSRScript(HSRScriptRequest request,
                       HSRScriptCallback callback) override {
    last_request = request;
    ++calls;
    request_thread = std::this_thread::get_id();
    if (handler) {
      handler(std::move(callback));
    } else {
      GlobalDevToolPlatformFacade::HandleHSRScript(std::move(request),
                                                   std::move(callback));
    }
  }

  HSRScriptRequest last_request;
  int calls = 0;
  std::thread::id request_thread;
  std::function<void(HSRScriptCallback)> handler;
};

Json::Value Parse(const char* json) {
  Json::Value value;
  Json::Reader reader;
  EXPECT_TRUE(reader.parse(json, value));
  return value;
}

}  // namespace

class InspectorHSRAgentTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() { base::UIThread::Init(); }

  void SetUp() override {
    dispatcher_.RegisterAgent("HSR",
                              std::make_unique<InspectorHSRAgent>(facade_));
  }

  void Drain() {
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    LynxDevToolMediatorBase::GetDevToolsThread().GetTaskRunner()->PostTask(
        [done] { done->set_value(); });
    ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
  }

  void Send(const std::string& method, const Json::Value& params) {
    Json::Value request(Json::objectValue);
    request["id"] = Json::Int64(4294967297LL);
    request["method"] = method;
    request["params"] = params;
    dispatcher_.DispatchMessage(dispatcher_.sender, "CDP",
                                request.toStyledString());
  }

  Json::Value Dispatch(const std::string& method, const Json::Value& params) {
    Send(method, params);
    auto response = dispatcher_.sender->WaitForResponse();
    Drain();
    EXPECT_EQ(response["id"].asInt64(), 4294967297LL);
    EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
    return response;
  }

  void ExpectError(const Json::Value& response, CDPErrorCode code) {
    EXPECT_EQ(response["error"]["code"].asInt(), static_cast<int>(code));
    EXPECT_FALSE(response.isMember("result"));
  }

  HSRFacade facade_;
  HSRMessageDispatcher dispatcher_;
};

TEST_F(InspectorHSRAgentTest, ReportsMissingRuntimeForBothMethods) {
  for (const auto& entry :
       {std::make_pair("HSR.loadScript",
                       R"({"source":{"type":"inline","script":""}})"),
        std::make_pair("HSR.evaluate", R"({"expression":"2 + 2"})")}) {
    auto response = Dispatch(entry.first, Parse(entry.second));
    ExpectError(response, CDPErrorCode::ServerError);
    EXPECT_EQ(response["error"]["message"].asString(),
              "HSR runtime is not connected");
  }
}

TEST_F(InspectorHSRAgentTest, PublishesUnsolicitedEventsFromWorkerThread) {
  for (const auto& message : std::vector<std::string>{
           "ready", "", "line 1\n\"😀\"", std::string("a\0b", 3)}) {
    auto snapshot =
        std::make_shared<std::promise<std::pair<std::string, std::string>>>();
    auto future = snapshot->get_future();
    std::thread worker([&message] {
      GlobalDevToolPlatformFacade::GetInstance().SendHSRMessageReceived(
          message);
    });
    worker.join();
    // Read and clear the global transport mock after the queued event.
    LynxDevToolMediatorBase::GetDevToolsThread().GetTaskRunner()->PostTask(
        [snapshot] {
          auto& receiver = MockReceiver::GetInstance();
          auto received = receiver.received_message_;
          receiver.ResetAll();
          snapshot->set_value(std::move(received));
        });
    ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
    const auto received = future.get();
    EXPECT_EQ(received.first, "CDP");
    auto event = Parse(received.second.c_str());
    EXPECT_EQ(event["method"].asString(), "HSR.messageReceived");
    EXPECT_EQ(event["params"]["message"].asString(), message);
    EXPECT_FALSE(event.isMember("id"));
    EXPECT_FALSE(event.isMember("result"));
    EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
  }
}

TEST_F(InspectorHSRAgentTest, PublishesEventWithoutCompletingPendingCommand) {
  auto accepted = std::make_shared<
      std::promise<GlobalDevToolPlatformFacade::HSRScriptCallback>>();
  auto future = accepted->get_future();
  facade_.handler = [accepted](auto callback) {
    // Already on the DevTool thread: the event is delivered immediately.
    auto& receiver = MockReceiver::GetInstance();
    receiver.ResetAll();
    GlobalDevToolPlatformFacade::GetInstance().SendHSRMessageReceived(
        "progress");
    EXPECT_EQ(receiver.received_message_.first, "CDP");
    auto event = Parse(receiver.received_message_.second.c_str());
    EXPECT_EQ(event["method"].asString(), "HSR.messageReceived");
    EXPECT_EQ(event["params"]["message"].asString(), "progress");
    EXPECT_FALSE(event.isMember("id"));
    receiver.ResetAll();
    accepted->set_value(std::move(callback));
  };
  Send("HSR.evaluate", Parse(R"({"expression":"2 + 2"})"));
  ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  auto callback = future.get();
  Drain();
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
  callback(Parse(R"({"valueType":"json","value":4})"), "");
  auto response = dispatcher_.sender->WaitForResponse();
  EXPECT_EQ(response["id"].asInt64(), 4294967297LL);
  EXPECT_EQ(response["result"]["value"].asInt(), 4);
  callback = nullptr;
  Drain();
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
}

TEST_F(InspectorHSRAgentTest, ForwardsAllLoadSourcesWithoutChangingText) {
  facade_.handler = [](auto callback) {
    callback(Json::Value(Json::objectValue), "");
  };
  const std::vector<std::pair<const char*, HSRScriptRequest::SourceType>> inputs =
      {{R"({"source":{"type":"inline","script":"globalThis.x = '😀';\n"}})",
        HSRScriptRequest::SourceType::kInline},
       {R"({"source":{"type":"inline","script":""}})",
        HSRScriptRequest::SourceType::kInline},
       {R"({"source":{"type":"url","url":"https://example.com/host.js?q=a%20b"}})",
        HSRScriptRequest::SourceType::kUrl},
       {R"({"source":{"type":"url","url":"file://host:/data/host.js"}})",
        HSRScriptRequest::SourceType::kUrl},
       {R"({"source":{"type":"url","url":"file:///data/host%2520script.js"}})",
        HSRScriptRequest::SourceType::kUrl},
       {R"({"source":{"type":"url","url":"assets://host.js"}})",
        HSRScriptRequest::SourceType::kUrl},
       {R"({"source":{"type":"url","url":"content://scripts/host.js"}})",
        HSRScriptRequest::SourceType::kUrl},
       // URL validity and supported schemes belong to the resource fetcher.
       {R"({"source":{"type":"url","url":"file://"}})",
        HSRScriptRequest::SourceType::kUrl}};
  for (const auto& input : inputs) {
    auto params = Parse(input.first);
    auto response = Dispatch("HSR.loadScript", params);
    EXPECT_TRUE(response["result"].isObject());
    EXPECT_TRUE(response["result"].empty());
    EXPECT_EQ(facade_.last_request.operation,
              HSRScriptRequest::Operation::kLoadScript);
    EXPECT_EQ(facade_.last_request.source_type, input.second);
    EXPECT_EQ(
        facade_.last_request.source,
        params["source"]
              [input.second == HSRScriptRequest::SourceType::kInline ? "script"
                                                                     : "url"]
                  .asString());
  }
}

TEST_F(InspectorHSRAgentTest, ReturnsJsonValuesAndUndefined) {
  for (const auto* result :
       {R"({"valueType":"json","value":4})",
        R"({"valueType":"json","value":null})",
        R"({"valueType":"json","value":{"ok":true,"items":[1,"😀"]}})",
        R"({"valueType":"undefined"})"}) {
    facade_.handler = [result](auto callback) { callback(Parse(result), ""); };
    auto response = Dispatch("HSR.evaluate",
                             Parse(R"({"expression":"globalThis.result"})"));
    EXPECT_EQ(response["result"], Parse(result));
    EXPECT_EQ(facade_.last_request.operation,
              HSRScriptRequest::Operation::kEvaluate);
    EXPECT_EQ(facade_.last_request.source, "globalThis.result");
  }
}

TEST_F(InspectorHSRAgentTest, SelectsEvaluateThreadAndDefaultsToBTS) {
  facade_.handler = [](auto callback) {
    callback(Parse(R"({"valueType":"undefined"})"), "");
  };
  Dispatch("HSR.evaluate", Parse(R"({"expression":""})"));
  EXPECT_EQ(facade_.last_request.thread, HSRScriptRequest::Thread::kBTS);
  for (const auto& entry :
       {std::make_pair("bts", HSRScriptRequest::Thread::kBTS),
        std::make_pair("mts", HSRScriptRequest::Thread::kMTS),
        std::make_pair("ui", HSRScriptRequest::Thread::kUI)}) {
    auto params = Parse(R"({"expression":"1"})");
    params["thread"] = entry.first;
    EXPECT_TRUE(Dispatch("HSR.evaluate", params).isMember("result"));
    EXPECT_EQ(facade_.last_request.thread, entry.second);
  }
  const auto calls = facade_.calls;
  for (const auto& thread :
       {Json::Value("BTS"), Json::Value(""), Json::Value(1), Json::Value(),
        Json::Value(std::string("bts\0junk", 8))}) {
    auto params = Parse(R"({"expression":"1"})");
    params["thread"] = thread;
    ExpectError(Dispatch("HSR.evaluate", params), CDPErrorCode::InvalidParams);
  }
  EXPECT_EQ(facade_.calls, calls);
}

TEST_F(InspectorHSRAgentTest, ParsesEvaluateDebugFlagAndRejectsNonBoolean) {
  facade_.handler = [](auto callback) {
    callback(Parse(R"({"valueType":"undefined"})"), "");
  };
  EXPECT_TRUE(Dispatch("HSR.evaluate", Parse(R"({"expression":"1"})"))
                  .isMember("result"));
  EXPECT_FALSE(facade_.last_request.debug);

  EXPECT_TRUE(
      Dispatch("HSR.evaluate", Parse(R"({"expression":"1","debug":true})"))
          .isMember("result"));
  EXPECT_TRUE(facade_.last_request.debug);

  EXPECT_TRUE(
      Dispatch("HSR.evaluate", Parse(R"({"expression":"1","debug":false})"))
          .isMember("result"));
  EXPECT_FALSE(facade_.last_request.debug);

  const auto calls = facade_.calls;
  for (const auto* invalid : {R"({"expression":"1","debug":1})",
                              R"({"expression":"1","debug":"true"})",
                              R"({"expression":"1","debug":null})",
                              R"({"expression":"1","debug":{}})"}) {
    ExpectError(Dispatch("HSR.evaluate", Parse(invalid)),
                CDPErrorCode::InvalidParams);
  }
  EXPECT_EQ(facade_.calls, calls);
}

TEST_F(InspectorHSRAgentTest,
       NormalizesFixedNamespacesAndRejectsNonStringNamespace) {
  facade_.handler = [](auto callback) {
    callback(Parse(R"({"valueType":"undefined"})"), "");
  };

  EXPECT_TRUE(Dispatch("HSR.evaluate", Parse(R"({"expression":"1"})"))
                  .isMember("result"));
  EXPECT_EQ(facade_.last_request.ns, "default");

  for (const auto& entry :
       {std::make_pair(std::string("default"), "default"),
        std::make_pair(std::string("agent-lynx"), "agent-lynx"),
        std::make_pair(std::string(""), "default"),
        std::make_pair(std::string("custom"), "default"),
        std::make_pair(std::string("AGENT-LYNX"), "default"),
        std::make_pair(std::string("agent-lynx/sub"), "default"),
        std::make_pair(std::string("agent-lynx\0extra", 16), "default")}) {
    auto eval_params = Parse(R"({"expression":"1"})");
    eval_params["namespace"] = entry.first;
    EXPECT_TRUE(Dispatch("HSR.evaluate", eval_params).isMember("result"));
    EXPECT_EQ(facade_.last_request.ns, entry.second);
  }

  facade_.handler = [](auto callback) {
    callback(Json::Value(Json::objectValue), "");
  };
  EXPECT_TRUE(Dispatch("HSR.loadScript",
                       Parse(R"({"source":{"type":"inline","script":"1"}})"))
                  .isMember("result"));
  EXPECT_EQ(facade_.last_request.ns, "default");

  for (const auto& entry : {std::make_pair("agent-lynx", "agent-lynx"),
                            std::make_pair("default", "default"),
                            std::make_pair("custom-tool", "default"),
                            std::make_pair("", "default")}) {
    auto load_params = Parse(R"({"source":{"type":"inline","script":"1"}})");
    load_params["namespace"] = entry.first;
    EXPECT_TRUE(Dispatch("HSR.loadScript", load_params).isMember("result"));
    EXPECT_EQ(facade_.last_request.ns, entry.second);

    auto schema_params = Parse(R"({"target":"script","script":"1"})");
    schema_params["namespace"] = entry.first;
    bool completed = false;
    facade_.LoadHSRScriptFromSchema(schema_params,
                                    [&completed](const auto&, const auto& err) {
                                      completed = true;
                                      EXPECT_TRUE(err.empty());
                                    });
    EXPECT_TRUE(completed);
    EXPECT_EQ(facade_.last_request.ns, entry.second);
  }

  const auto calls = facade_.calls;
  for (const auto* invalid_eval : {R"({"expression":"1","namespace":123})",
                                   R"({"expression":"1","namespace":true})",
                                   R"({"expression":"1","namespace":null})",
                                   R"({"expression":"1","namespace":{}})",
                                   R"({"expression":"1","namespace":[]})"}) {
    ExpectError(Dispatch("HSR.evaluate", Parse(invalid_eval)),
                CDPErrorCode::InvalidParams);
  }
  for (const auto* invalid_load :
       {R"({"namespace":1,"source":{"type":"inline","script":""}})",
        R"({"namespace":false,"source":{"type":"inline","script":""}})",
        R"({"namespace":null,"source":{"type":"inline","script":""}})",
        R"({"namespace":{},"source":{"type":"inline","script":""}})"}) {
    ExpectError(Dispatch("HSR.loadScript", Parse(invalid_load)),
                CDPErrorCode::InvalidParams);
  }
  for (const auto* invalid_schema :
       {R"({"target":"script","script":"1","namespace":42})",
        R"({"target":"script","script":"1","namespace":true})",
        R"({"target":"script","script":"1","namespace":null})"}) {
    bool completed = false;
    facade_.LoadHSRScriptFromSchema(
        Parse(invalid_schema), [&completed](const auto&, const auto& err) {
          completed = true;
          EXPECT_EQ(err, "Expected string namespace");
        });
    EXPECT_TRUE(completed);
  }
  EXPECT_EQ(facade_.calls, calls);
}

TEST_F(InspectorHSRAgentTest, RejectsInvalidLoadSourcesBeforeCallingRuntime) {
  for (
      const auto* params :
      {"null", "{}", R"({"source":0})", R"({"source":{}})",
       R"({"source":{"type":"unknown"}})",
       R"({"source":{"type":"inline","script":5}})",
       R"({"source":{"type":"inline","script":"x","url":"u"}})",
       R"({"source":{"type":"url","url":""}})",
       R"({"source":{"type":"url","url":false}})",
       R"({"source":{"type":"file","url":"file:///x.js"}})",
       R"({"source":{"type":"url","url":"https://example.com/x.js","script":""}})"}) {
    ExpectError(Dispatch("HSR.loadScript", Parse(params)),
                CDPErrorCode::InvalidParams);
  }
  EXPECT_EQ(facade_.calls, 0);
}

TEST_F(InspectorHSRAgentTest,
       RejectsInvalidExpressionsAndAllowsEmptyExpression) {
  for (const auto* params : {"null", "{}", R"({"expression":12})"}) {
    ExpectError(Dispatch("HSR.evaluate", Parse(params)),
                CDPErrorCode::InvalidParams);
  }
  EXPECT_EQ(facade_.calls, 0);
  facade_.handler = [](auto callback) {
    callback(Parse(R"({"valueType":"undefined"})"), "");
  };
  EXPECT_TRUE(Dispatch("HSR.evaluate", Parse(R"({"expression":""})"))
                  .isMember("result"));
}

TEST_F(InspectorHSRAgentTest, PreservesDispatcherValidationOfRequestEnvelope) {
  for (const auto* method : {"HSR.loadScript", "HSR.evaluate"}) {
    ExpectError(Dispatch(method, Parse("[]")), CDPErrorCode::InvalidRequest);
  }
  EXPECT_EQ(facade_.calls, 0);
}

TEST_F(InspectorHSRAgentTest, RejectsRemovedAndUnknownMethods) {
  for (const auto* method : {"HSR.sendMessage", "HSR.unknown"}) {
    ExpectError(Dispatch(method, Json::Value()), CDPErrorCode::MethodNotFound);
  }
}

TEST_F(InspectorHSRAgentTest, DoesNotAcknowledgeBeforeAsynchronousCompletion) {
  auto accepted = std::make_shared<
      std::promise<GlobalDevToolPlatformFacade::HSRScriptCallback>>();
  auto future = accepted->get_future();
  facade_.handler = [accepted](auto callback) {
    accepted->set_value(std::move(callback));
  };
  Send("HSR.evaluate", Parse(R"({"expression":"2 + 2"})"));
  ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  auto callback = future.get();
  Drain();
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
  std::thread worker([callback = std::move(callback)]() mutable {
    callback(Parse(R"({"valueType":"json","value":4})"), "");
    callback(Json::Value(), "late duplicate failure");
  });
  worker.join();
  auto response = dispatcher_.sender->WaitForResponse();
  Drain();
  EXPECT_EQ(response["id"].asInt64(), 4294967297LL);
  EXPECT_EQ(response["result"]["value"].asInt(), 4);
  EXPECT_EQ(dispatcher_.sender->ResponseThread(), facade_.request_thread);
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
}

TEST_F(InspectorHSRAgentTest, ReportsRuntimeErrorsBeforeValidatingResults) {
  facade_.handler = [](auto callback) {
    callback(Json::Value(), "Script initialization failed");
  };
  for (const auto& entry :
       {std::make_pair("HSR.loadScript",
                       R"({"source":{"type":"inline","script":"throw 1"}})"),
        std::make_pair("HSR.evaluate", R"({"expression":"throw 1"})")}) {
    auto response = Dispatch(entry.first, Parse(entry.second));
    ExpectError(response, CDPErrorCode::ServerError);
    EXPECT_EQ(response["error"]["message"].asString(),
              "Script initialization failed");
  }
}

TEST_F(InspectorHSRAgentTest, ReportsCallbackAbandonedOnWorkerThread) {
  auto accepted = std::make_shared<
      std::promise<GlobalDevToolPlatformFacade::HSRScriptCallback>>();
  auto future = accepted->get_future();
  facade_.handler = [accepted](auto callback) {
    accepted->set_value(std::move(callback));
  };
  Send("HSR.evaluate", Parse(R"({"expression":"0"})"));
  ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  auto callback = future.get();
  Drain();
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
  std::thread worker(
      [callback = std::move(callback)]() mutable { callback = nullptr; });
  worker.join();
  auto response = dispatcher_.sender->WaitForResponse();
  Drain();
  EXPECT_EQ(response["id"].asInt64(), 4294967297LL);
  ExpectError(response, CDPErrorCode::ServerError);
  EXPECT_EQ(response["error"]["message"].asString(),
            "HSR request was abandoned before completion");
  EXPECT_EQ(dispatcher_.sender->ResponseThread(), facade_.request_thread);
  EXPECT_EQ(dispatcher_.sender->MessageCount(), 0u);
}

TEST_F(InspectorHSRAgentTest, RejectsInvalidCompletionValues) {
  for (const auto* result :
       {"null", "false", "0", R"("text")", "[]", "{}",
        R"({"valueType":"json"})", R"({"valueType":"undefined","value":null})",
        R"({"valueType":0})", R"({"valueType":"promise"})"}) {
    facade_.handler = [result](auto callback) { callback(Parse(result), ""); };
    ExpectError(Dispatch("HSR.evaluate", Parse(R"({"expression":"0"})")),
                CDPErrorCode::InternalError);
  }
  for (const auto* result :
       {"null", "false", "0", R"("text")", "[]", R"({"accepted":true})"}) {
    facade_.handler = [result](auto callback) { callback(Parse(result), ""); };
    ExpectError(Dispatch("HSR.loadScript",
                         Parse(R"({"source":{"type":"inline","script":""}})")),
                CDPErrorCode::InternalError);
  }
}

TEST_F(InspectorHSRAgentTest, OwnsCompletionValuesAcrossThreads) {
  auto expected = Parse(
      R"({"valueType":"json","value":{"items":[null,true,-1,1.5,{"text":"😀"}]}})");
  expected["value"]["text"] = std::string("a\0b", 3);
  expected["value"]["integer"] = Json::Int64(-4294967297LL);
  facade_.handler = [expected](auto callback) {
    std::thread worker([expected, &callback] {
      auto result = expected;
      callback(result, "");
      result["value"] = "changed after completion";
    });
    // Queue success before destroying the callback on the DevTool thread.
    // Its destructor must not reply with an error ahead of the queued success.
    worker.join();
  };
  auto response =
      Dispatch("HSR.evaluate", Parse(R"({"expression":"globalThis.result"})"));
  EXPECT_EQ(response["result"], expected);
  EXPECT_EQ(dispatcher_.sender->ResponseThread(), facade_.request_thread);
}

TEST_F(InspectorHSRAgentTest, NormalizesSchemaIntoSameLoadRequest) {
  facade_.handler = [](auto callback) {
    callback(Json::Value(Json::objectValue), "");
  };
  for (const auto* params :
       {R"({"target":"script","script":"globalThis.x = '😀';"})",
        R"({"target":"url","url":"https://example.com/host.js"})",
        R"({"target":"url","url":"file://host:/data/host.js"})",
        R"({"target":"url","url":"file:///data/host%2520script.js"})",
        R"({"target":"url","url":"assets://host.js"})",
        R"({"target":"url","url":"content://scripts/host.js"})"}) {
    const auto input = Parse(params);
    HSRScriptRequest normalized;
    std::string error;
    ASSERT_TRUE(ParseHSRSchemaLoad(input, normalized, error));
    const bool inline_source = input["target"].asString() == "script";
    EXPECT_EQ(normalized.source_type,
              inline_source ? HSRScriptRequest::SourceType::kInline
                            : HSRScriptRequest::SourceType::kUrl);
    EXPECT_EQ(normalized.source,
              input[inline_source ? "script" : "url"].asString());
    // Exercise the host entry, not only its parser.
    bool completed = false;
    facade_.LoadHSRScriptFromSchema(
        input, [&completed](const auto& result, const auto& err) {
          completed = true;
          EXPECT_TRUE(result.isObject());
          EXPECT_TRUE(result.empty());
          EXPECT_TRUE(err.empty());
        });
    EXPECT_TRUE(completed);
    EXPECT_EQ(facade_.last_request.operation,
              HSRScriptRequest::Operation::kLoadScript);
    EXPECT_EQ(facade_.last_request.source_type, normalized.source_type);
    EXPECT_EQ(facade_.last_request.source, normalized.source);
  }
}

TEST_F(InspectorHSRAgentTest, RejectsInvalidSchemaBeforeCallingRuntime) {
  for (const auto* params :
       {"null", "{}", R"({"target":"eval","script":"1"})",
        R"({"target":"url","url":""})", R"({"target":"script","script":1})",
        R"({"target":"script","script":"1","url":"u"})",
        R"({"target":"url","url":"u","script":"1"})"}) {
    bool completed = false;
    facade_.LoadHSRScriptFromSchema(
        Parse(params), [&completed](const auto& result, const auto& error) {
          completed = true;
          EXPECT_FALSE(error.empty());
        });
    EXPECT_TRUE(completed);
  }
  EXPECT_EQ(facade_.calls, 0);
}

}  // namespace testing
}  // namespace devtool
}  // namespace lynx

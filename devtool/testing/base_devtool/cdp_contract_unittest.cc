// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/base_devtool/native/cdp_contract.h"

#include <memory>
#include <string>
#include <utility>

#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/devtool_message_dispatcher.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace cdp_contract {
namespace {

class Sink final : public MessageSender {
 public:
  void SendMessage(const std::string& type, const Json::Value& msg) override {
    ++count;
    value = msg;
  }
  void SendMessage(const std::string& type, const std::string& msg) override {
    ++count;
    raw = msg;
  }
  int count = 0;
  Json::Value value;
  std::string raw;
};

class Dispatcher final : public DevToolMessageDispatcher {
 public:
  std::shared_ptr<MessageSender> GetSender() const override { return nullptr; }
};

class LegacyAgent final : public CDPDomainAgentBase {
 public:
  void CallMethod(const std::shared_ptr<MessageSender>& sender,
                  const Json::Value& msg) override {
    saved = sender;
    request = msg;
  }
  std::shared_ptr<MessageSender> saved;
  Json::Value request;
};

TEST(CDPValidationTest, ChecksFieldsWithoutFillingDefaults) {
  Json::Value params(Json::objectValue);
  EXPECT_EQ(Status::kValid, CheckParams("Page.screencastFrameAck", params));
  EXPECT_TRUE(params.empty());
  EXPECT_EQ(Status::kMismatch, CheckParams("Runtime.evaluate", params));
  EXPECT_EQ(Status::kUnknown, CheckParams("Runtime.privateExtension", params));
  params["expression"] = false;
  EXPECT_EQ(Status::kMismatch, CheckParams("Runtime.evaluate", params));
  params["expression"] = "x";
  EXPECT_EQ(Status::kValid, CheckParams("Runtime.evaluate", params));
  params["format"] = "other";
  EXPECT_EQ(Status::kMismatch, CheckParams("Page.startScreencast", params));
  params["format"] = "png";
  params["quality"] = 101;
  EXPECT_EQ(Status::kMismatch, CheckParams("Page.startScreencast", params));
  params["quality"] = 100;
  EXPECT_EQ(Status::kValid, CheckParams("Page.startScreencast", params));
}

TEST(CDPValidationTest, LegacyAsyncReplyIsUnchangedEvenAfterMismatch) {
  Dispatcher dispatcher;
  auto sink = std::make_shared<Sink>();
  auto agent = std::make_unique<LegacyAgent>();
  auto* legacy = agent.get();
  dispatcher.RegisterAgent("DOM", std::move(agent));
  dispatcher.DispatchMessage(
      sink, "CDP",
      R"({"method":"DOM.querySelector","id":9,"params":{"selector":12}})");
  EXPECT_EQ(0, sink->count);
  EXPECT_EQ(12, legacy->request["params"]["selector"].asInt());
  ASSERT_NE(nullptr, legacy->saved);
  EXPECT_NE(sink.get(), legacy->saved.get());
  const std::string reply = R"({ "id":9, "result":{} })";
  legacy->saved->SendMessage("CDP", reply);
  EXPECT_EQ(reply, sink->raw);
  EXPECT_EQ(1, sink->count);
}

TEST(CDPValidationTest, PreservesFallbackAndOneShotReplies) {
  auto sink = std::make_shared<Sink>();
  Json::Value request(Json::objectValue);
  auto sender = ObserveRequest(sink, 3, "Lynx.getVersion", request);
  { CDPResponder fallback(sender, 3); }
  EXPECT_EQ(1, sink->count);
  EXPECT_EQ(3, sink->value["id"].asInt());
  EXPECT_TRUE(sink->value["result"].isObject());
  {
    CDPResponder responder(sender, 3);
    responder.SendSuccess("version");
    responder.SendSuccess("duplicate");
  }
  EXPECT_EQ(2, sink->count);
  EXPECT_EQ("version", sink->value["result"].asString());
  EXPECT_EQ(sink, ObserveRequest(sink, 3, "Runtime.enable", request));
  EXPECT_EQ(sink, ObserveRequest(sink, 3, "Runtime.privateExtension", request));
}

TEST(CDPValidationTest, EventsSkipResponsesCompressionAndOversizeStrings) {
  Json::Value event;
  event["method"] = "Replay.end";
  EXPECT_EQ(Status::kMismatch, ObserveEvent("CDP", event));
  event["params"]["stream"] = "1";
  EXPECT_EQ(Status::kValid, ObserveEvent("CDP", event.toStyledString()));
  EXPECT_EQ(Status::kSkipped, ObserveEvent("Other", event));
  event["params"]["compress"] = true;
  EXPECT_EQ(Status::kSkipped, ObserveEvent("CDP", event));
  event["id"] = 1;
  event.removeMember("params");
  EXPECT_EQ(Status::kSkipped, ObserveEvent("CDP", event));
  EXPECT_EQ(Status::kSkipped, ObserveEvent("CDP", std::string(65537, 'x')));
  EXPECT_EQ(Status::kSkipped, ObserveEvent("CDP", std::string(3000, '[')));
  EXPECT_EQ(Status::kSkipped, ObserveEvent("CDP", std::string("{")));
}

TEST(CDPValidationTest, EngineRepliesAreScopedAndConsumedOnce) {
  auto engine = std::make_shared<int>();
  auto other = std::make_shared<int>();
  const std::string reply = R"({"id":7,"result":{}})";
  Remember(engine, 1, 7, "Runtime.evaluate");
  Remember(engine, 2, 7, "Runtime.enable");
  Remember(other, 1, 7, "Runtime.enable");
  EXPECT_EQ(Status::kValid, ObserveReply(other, 1, 7, reply));
  EXPECT_EQ(Status::kValid, ObserveReply(engine, 2, 7, reply));
  EXPECT_EQ(Status::kMismatch, ObserveReply(engine, 1, 7, reply));
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
  Remember(engine, 1, 7, "Runtime.evaluate");
  EXPECT_EQ(
      Status::kValid,
      ObserveReply(engine, 1, 7,
                   R"({"id":7,"error":{"code":-32000,"message":"failed"}})"));
}

TEST(CDPValidationTest, NeverGuessesAfterCollisionOrReload) {
  auto engine = std::make_shared<int>();
  const std::string reply = R"({"id":7,"result":{}})";
  Remember(engine, 1, 7, "Runtime.evaluate");
  Remember(engine, 1, 7, "Runtime.privateExtension");
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
  Remember(engine, 1, 7, "Runtime.enable");
  EXPECT_EQ(Status::kValid, ObserveReply(engine, 1, 7, reply));
  Remember(engine, 1, 7, "Runtime.evaluate");
  Invalidate(engine, 1);
  Remember(engine, 1, 7, "Runtime.enable");
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
}

TEST(CDPValidationTest, CapacityAndLifetimeArePerDelegate) {
  auto engine = std::make_shared<int>();
  std::weak_ptr<void> weak = engine;
  for (int id = 1; id <= 257; ++id) Remember(engine, 1, id, "Runtime.enable");
  const std::string reply = R"({"id":7,"result":{}})";
  EXPECT_EQ(Status::kSkipped, ObserveReply(engine, 1, 7, reply));
  auto other = std::make_shared<int>();
  Remember(other, 1, 7, "Runtime.enable");
  EXPECT_EQ(Status::kValid, ObserveReply(other, 1, 7, reply));
  engine.reset();
  EXPECT_TRUE(weak.expired());
}

}  // namespace
}  // namespace cdp_contract
}  // namespace devtool
}  // namespace lynx

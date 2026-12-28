// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <chrono>
#include <future>
#include <memory>
#include <string>

#define private public
#define protected public

#include "base/include/fml/message_loop.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/jsi/quickjs/quickjs_bts_coverage.h"
#include "devtool/base_devtool/native/public/abstract_devtool.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_bts_coverage_agent.h"
#include "devtool/lynx_devtool/js_debug/helper/js_debug_helper.h"
#include "devtool/lynx_devtool/js_debug/js/quickjs/proxy/js_debug_proxy_quickjs.h"
#include "devtool/lynx_devtool/lynx_devtool_ng.h"
#include "devtool/testing/mock/element_observer_mock.h"
#include "devtool/testing/utils/devtool_env_testing.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/modp_b64/modp_b64.h"

namespace lynx {
namespace testing {

class DevToolTransitionTest : public ::testing::Test {
 public:
  DevToolTransitionTest() {}
  ~DevToolTransitionTest() override {}

  void SetUp() override {}
};

TEST_F(DevToolTransitionTest, CheckOnDomNodeAdd) {
  /* Here is an example of a unit test (UT), but it was previously placed in
  comments. The test case fails because both the new and old architectures are
  being called. Please fix this bug and enable the UT.
  auto element_manager = LynxDevToolEnvTesting::SetUpElementManager();
  auto post = std::make_shared<PostObserver>(nullptr);
  element_manager->SetInspectorElementObserver(post);
  auto pre = std::make_shared<PreObserver>();
  element_manager->SetHierarchyObserver(pre);
  element_manager->OnElementNodeAddedForInspector(nullptr);
  */
}

#if ENABLE_INSPECTOR
namespace {

class BtsCoverageTestSender final : public devtool::MessageSender {
 public:
  void SendMessage(const std::string&, const Json::Value& message) override {
    response.set_value(message);
  }

  void SendMessage(const std::string& type,
                   const std::string& message) override {
    Json::Reader reader;
    Json::Value parsed;
    EXPECT_TRUE(reader.parse(message, parsed, false));
    SendMessage(type, parsed);
  }

  std::promise<Json::Value> response;
};

Json::Value CallBtsCoverage(devtool::InspectorBtsCoverageAgent& agent,
                            const char* method, Json::Value params = {}) {
  auto sender = std::make_shared<BtsCoverageTestSender>();
  auto response = sender->response.get_future();
  Json::Value message(Json::objectValue);
  message["method"] = method;
  message["params"] = params;
  agent.CallMethod(std::make_shared<devtool::CDPResponder>(sender, 1), message);
  if (response.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
    ADD_FAILURE() << method << " did not return a CDP response";
    return {};
  }
  return response.get();
}

}  // namespace

TEST_F(DevToolTransitionTest, RegistersBtsCoverageWithDevToolDisabled) {
  auto& env = tasm::LynxEnv::GetInstance();
  if (env.IsDebugModeEnabled()) {
    GTEST_SKIP() << "Debug mode already enables global DevTool domains";
  }
  const bool enabled = env.GetBoolEnv(tasm::LynxEnv::Key::ENABLE_DEVTOOL, false,
                                      tasm::LynxEnv::EnvType::LOCAL);
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDevToolEnable, false);
  auto view_devtool = std::make_shared<devtool::LynxDevToolNG>(false);
  auto& dispatcher =
      devtool::AbstractDevTool::GetGlobalMessageDispatcherInstance();
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDevToolEnable, enabled);
  EXPECT_NE(dispatcher.GetAgent("BtsCoverage"), nullptr);
}

TEST_F(DevToolTransitionTest, BtsCoverageDetectsLateBridge) {
  auto* helper = devtool::JSDebugHelper::GetInstance();
  auto previous = std::move(helper->quickjs_proxy_);
  helper->SetQuickJSProxy(nullptr);
  devtool::InspectorBtsCoverageAgent agent;
  auto before = CallBtsCoverage(agent, "BtsCoverage.getStatus")["result"];
  EXPECT_FALSE(before["supported"].asBool());
  EXPECT_TRUE(CallBtsCoverage(agent, "BtsCoverage.start").isMember("error"));

  helper->SetQuickJSProxy(std::make_unique<devtool::JSDebugProxyQuickJS>());
  auto after = CallBtsCoverage(agent, "BtsCoverage.getStatus")["result"];
  EXPECT_EQ(after["supported"].asBool(),
            runtime::js::IsQuickjsBtsCoverageSupported());
  EXPECT_EQ(runtime::js::GetQuickjsBtsCoverageCallbacks(), nullptr);
  helper->SetQuickJSProxy(std::move(previous));
}

TEST_F(DevToolTransitionTest, BtsCoverageProtocolRoundTrip) {
  auto view_devtool = std::make_shared<devtool::LynxDevToolNG>(false);
  devtool::InspectorBtsCoverageAgent agent;
  const auto status = CallBtsCoverage(agent, "BtsCoverage.getStatus")["result"];
  ASSERT_TRUE(status["supported"].isBool());
  ASSERT_EQ(status["supported"].asBool(),
            runtime::js::IsQuickjsBtsCoverageSupported());
  EXPECT_EQ(runtime::js::GetQuickjsBtsCoverageCallbacks(), nullptr);
  if (!status["supported"].asBool()) {
    GTEST_SKIP() << "BTS coverage requires the QuickJS runtime";
  }
  EXPECT_FALSE(status["recording"].asBool());

  auto& env = tasm::LynxEnv::GetInstance();
  using Key = tasm::LynxEnv::Key;
  using EnvType = tasm::LynxEnv::EnvType;
  const bool devtool_enabled =
      env.GetBoolEnv(Key::ENABLE_DEVTOOL, false, EnvType::LOCAL);
  const bool lynx_debug_enabled =
      env.GetBoolEnv(Key::LYNX_DEBUG_ENABLED, false, EnvType::LOCAL);
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDevToolEnable, false);
  if (!env.IsDebugModeEnabled()) {
    const auto denied = CallBtsCoverage(agent, "BtsCoverage.start");
    EXPECT_EQ(denied["error"]["message"].asString(),
              "Enable Lynx DevTool to start BTS coverage");
  }
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDebugEnabled, true);
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDevToolEnable, true);
  const auto started = CallBtsCoverage(agent, "BtsCoverage.start")["result"];
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDevToolEnable, devtool_enabled);
  env.SetBoolLocalEnv(tasm::LynxEnv::kLynxDebugEnabled, lynx_debug_enabled);

  const auto recording_id = started["recordingId"].asString();
  EXPECT_TRUE(started["started"].asBool());
  EXPECT_FALSE(recording_id.empty());

  // Close the page before end to exercise the bridge's destruction snapshot.
  {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    auto runtime = devtool::JSDebugProxyQuickJS().MakeRuntime();
    runtime->InitRuntime(runtime->createContext(runtime->createVM(nullptr)));
    auto source = std::make_shared<runtime::js::StringBuffer>("let value = 1;");
    EXPECT_TRUE(runtime->evaluateJavaScript(source, "page.js").has_value());
  }
  const auto recording =
      CallBtsCoverage(agent, "BtsCoverage.getStatus")["result"];
  EXPECT_TRUE(recording["recording"].asBool());
  EXPECT_EQ(recording["runtimeCount"].asUInt64(), 1u);
  EXPECT_EQ(recording["recordingId"].asString(), recording_id);

  Json::Value params(Json::objectValue);
  params["recordingId"] = recording_id;
  params["timeoutMs"] = 0;
  const auto invalid_end = CallBtsCoverage(agent, "BtsCoverage.end", params);
  EXPECT_EQ(invalid_end["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  params.removeMember("timeoutMs");
  const auto ended =
      CallBtsCoverage(agent, "BtsCoverage.end", params)["result"];
  EXPECT_EQ(runtime::js::GetQuickjsBtsCoverageCallbacks(), nullptr);
  ASSERT_EQ(ended["recordingId"].asString(), recording_id);
  ASSERT_TRUE(ended["dataLossOccurred"].isBool());
  EXPECT_FALSE(ended["dataLossOccurred"].asBool());

  params["offset"] = 0;
  const auto read =
      CallBtsCoverage(agent, "BtsCoverage.read", params)["result"];
  EXPECT_TRUE(read["eof"].asBool());
  auto data = read["data"].asString();
  Json::Value capture;
  ASSERT_TRUE(Json::Reader().parse(lynx_modp_b64_decode(data), capture));
  const auto& script = capture["records"][0]["coverage"]["result"][0];
  EXPECT_EQ(script["url"].asString(), "page.js");
  EXPECT_FALSE(script["functions"].empty());
  params["offset"] = -1;
  const auto invalid_read = CallBtsCoverage(agent, "BtsCoverage.read", params);
  EXPECT_EQ(invalid_read["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
}
#endif  // ENABLE_INSPECTOR

}  // namespace testing
}  // namespace lynx

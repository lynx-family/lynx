// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "devtool/lynx_devtool/agent/domain_agent/inspector_dom_agent_ng.h"

#include <future>
#include <memory>

#include "base/include/fml/thread.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/renderer/ui_wrapper/painting/empty/painting_context_implementation.h"
#include "core/shell/lynx_shell_builder.h"
#include "core/shell/native_facade_empty_implementation.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/test/message_sender_mock.h"
#include "devtool/base_devtool/native/test/mock_receiver.h"
#include "devtool/lynx_devtool/agent/inspector_tasm_executor.h"
#include "devtool/lynx_devtool/agent/inspector_ui_executor.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/element/element_inspector.h"
#include "devtool/testing/mock/devtool_platform_facade_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/reader.h"
#include "third_party/jsoncpp/include/json/value.h"

namespace lynx {
namespace devtool {
namespace testing {

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;

class FocusRecordingPlatformFacade
    : public lynx::testing::DevToolPlatformFacadeMock {
 public:
  void Focus(int node_id) override { focused_node_id_ = node_id; }
  void ScrollIntoView(int node_id) override { scrolled_node_id_ = node_id; }
  int FindNodeIdForLocation(float x, float y, std::string) override {
    EXPECT_FLOAT_EQ(x, 4.f);
    EXPECT_FLOAT_EQ(y, -7.f);
    return 41;
  }
  void PageReload(bool ignore_cache, const std::string&, const std::string&,
                  bool, int32_t) override {
    ++reload_count_;
    ignore_cache_ = ignore_cache;
  }

  int focused_node_id_ = -1;
  int scrolled_node_id_ = -1;
  int reload_count_ = 0;
  bool ignore_cache_ = false;
};

class InspectorDOMAgentNGTest : public ::testing::Test {
 public:
  InspectorDOMAgentNGTest() = default;
  ~InspectorDOMAgentNGTest() override = default;

  void SetUp() override {
    lynx::tasm::LynxEnvConfig lynx_env_config(
        kWidth, kHeight, kDefaultLayoutsUnitPerPx,
        kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator_ = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    manager_ = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<lynx::tasm::MockPaintingContext>(),
        tasm_mediator_.get(), lynx_env_config);
    MockReceiver::GetInstance().ResetAll();
    devtool_mediator_ = std::make_shared<LynxDevToolMediator>();
    message_sender_ = std::make_shared<MessageSenderMock>();
    element_executor_ =
        std::make_shared<InspectorTasmExecutor>(devtool_mediator_, nullptr, 1);
    ui_executor_ = std::make_shared<InspectorUIExecutor>(devtool_mediator_);
    facade_ = std::make_shared<FocusRecordingPlatformFacade>();
    ui_executor_->SetDevToolPlatformFacade(facade_);
    tasm_thread_ = std::make_unique<fml::Thread>("tasm");
    ui_thread_ = std::make_unique<fml::Thread>("ui");
    devtool_mediator_->tasm_task_runner_ = tasm_thread_->GetTaskRunner();
    devtool_mediator_->ui_task_runner_ = ui_thread_->GetTaskRunner();
    devtool_mediator_->element_executor_ = element_executor_;
    devtool_mediator_->ui_executor_ = ui_executor_;
    agent_ = std::make_shared<InspectorDOMAgentNG>(devtool_mediator_);
  }

 protected:
  void FlushTasmTasks() {
    std::promise<void> promise;
    auto future = promise.get_future();
    devtool_mediator_->RunOnTASMThread([&promise]() { promise.set_value(); },
                                       true);
    future.wait();
  }

  void FlushUITasks() {
    std::promise<void> promise;
    auto future = promise.get_future();
    devtool_mediator_->RunOnUIThread([&promise]() { promise.set_value(); },
                                     true);
    future.wait();
  }

  Json::Value ParseLastResponse() {
    Json::Value response;
    Json::Reader reader;
    EXPECT_TRUE(reader.parse(
        MockReceiver::GetInstance().received_message_.second, response));
    return response;
  }

  Json::Value DispatchOnTasm(const char* method, const Json::Value& params,
                             int64_t id = 1) {
    MockReceiver::GetInstance().ResetAll();
    Json::Value message(Json::objectValue);
    message["id"] = Json::Int64(id);
    message["method"] = method;
    if (!params.isNull()) {
      message["params"] = params;
    }
    agent_->CallMethod(std::make_shared<CDPResponder>(message_sender_, id),
                       message);
    if (devtool_mediator_->tasm_task_runner_) {
      FlushTasmTasks();
    }
    if (devtool_mediator_->ui_task_runner_) {
      FlushUITasks();
    }
    auto response = ParseLastResponse();
    EXPECT_EQ(response["id"].asInt64(), id);
    return response;
  }

  std::shared_ptr<InspectorDOMAgentNG> agent_;
  std::shared_ptr<LynxDevToolMediator> devtool_mediator_;
  std::shared_ptr<InspectorTasmExecutor> element_executor_;
  std::shared_ptr<InspectorUIExecutor> ui_executor_;
  std::shared_ptr<MessageSenderMock> message_sender_;
  std::shared_ptr<FocusRecordingPlatformFacade> facade_;
  std::unique_ptr<lynx::tasm::ElementManager> manager_;
  std::unique_ptr<fml::Thread> tasm_thread_;
  std::unique_ptr<fml::Thread> ui_thread_;
  std::shared_ptr<::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>
      tasm_mediator_;
};

TEST_F(InspectorDOMAgentNGTest, EnableValidatesCompressionBeforeChangingState) {
  Json::Value params(Json::objectValue);
  params["useCompression"] = "yes";
  EXPECT_EQ(DispatchOnTasm("DOM.enable", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  params["useCompression"] = true;
  params["compressionThreshold"] = -1;
  EXPECT_EQ(DispatchOnTasm("DOM.enable", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  EXPECT_FALSE(element_executor_->dom_enabled_);
  EXPECT_FALSE(element_executor_->dom_use_compression_);

  params["compressionThreshold"] = 32;
  auto response = DispatchOnTasm("DOM.enable", params, 1LL << 35);
  EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
  EXPECT_TRUE(element_executor_->dom_enabled_);
  EXPECT_TRUE(element_executor_->dom_use_compression_);
  EXPECT_EQ(element_executor_->dom_compression_threshold_, 32);

  EXPECT_EQ(DispatchOnTasm("DOM.disable", {})["result"],
            Json::Value(Json::objectValue));
  EXPECT_FALSE(element_executor_->dom_enabled_);
}

TEST_F(InspectorDOMAgentNGTest, TreeSwitchesScheduleReloadWithRequestedCache) {
  auto& env = tasm::LynxEnv::GetInstance();
  auto key = tasm::LynxEnv::Key::ENABLE_DOM_TREE;
  auto local = tasm::LynxEnv::EnvType::LOCAL;
  const auto original = env.GetStringEnv(key, local);
  Json::Value params(Json::objectValue);
  params["ignoreCache"] = 1;
  EXPECT_EQ(DispatchOnTasm("DOM.enableDomTree", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  FlushUITasks();
  EXPECT_EQ(facade_->reload_count_, 0);
  params["ignoreCache"] = true;
  EXPECT_TRUE(DispatchOnTasm("DOM.enableDomTree", params)["result"].isObject());
  FlushUITasks();
  EXPECT_TRUE(env.GetBoolEnv(key, false, local));
  EXPECT_EQ(facade_->reload_count_, 1);
  EXPECT_TRUE(facade_->ignore_cache_);
  EXPECT_TRUE(DispatchOnTasm("DOM.disableDomTree", {})["result"].isObject());
  FlushUITasks();
  EXPECT_FALSE(env.GetBoolEnv(key, true, local));
  EXPECT_EQ(facade_->reload_count_, 2);
  EXPECT_FALSE(facade_->ignore_cache_);
  env.SetLocalEnv(tasm::LynxEnv::kLynxEnableDomTree, original.value_or(""));
}

TEST_F(InspectorDOMAgentNGTest, StateCommandsReplyWhenTargetIsUnavailable) {
  devtool_mediator_->tasm_task_runner_ = nullptr;
  for (const auto* method : {"DOM.enable", "DOM.disable", "DOM.enableDomTree",
                             "DOM.disableDomTree"}) {
    EXPECT_EQ(DispatchOnTasm(method, {})["error"]["code"],
              static_cast<int>(CDPErrorCode::ServerError))
        << method;
  }
}

TEST_F(InspectorDOMAgentNGTest, NodeLookupsPreserveResults) {
  auto root = manager_->CreateFiberPage("page", 0);
  auto text = manager_->CreateFiberElement("text");
  auto raw_text = manager_->CreateFiberElement("raw-text");
  auto empty_raw_text = manager_->CreateFiberElement("raw-text");
  for (auto* node : {static_cast<tasm::Element*>(root.get()),
                     static_cast<tasm::Element*>(text.get()),
                     static_cast<tasm::Element*>(raw_text.get()),
                     static_cast<tasm::Element*>(empty_raw_text.get())}) {
    ElementInspector::InitForInspector(std::make_tuple(node));
  }
  text->InsertNode(raw_text);
  text->InsertNode(empty_raw_text);
  root->InsertNode(text);
  root->FlushActionsAsRoot();
  ElementInspector::AttrMap(raw_text.get())["text"] = "hello";
  text->SetNodeIndex(9);
  element_executor_->element_root_ = root.get();
  const int text_id = ElementInspector::NodeId(text.get());

  Json::Value params(Json::objectValue);
  params["selector"] = "text";
  EXPECT_EQ(DispatchOnTasm("DOM.querySelector", params)["result"]["nodeId"],
            text_id);
  params["nodeId"] = ElementInspector::NodeId(root.get());
  auto result = DispatchOnTasm("DOM.querySelectorAll", params)["result"];
  ASSERT_EQ(result["nodeIds"].size(), 1u);
  EXPECT_EQ(result["nodeIds"][0], text_id);

  params.removeMember("selector");
  params["nodeId"] = text_id;
  EXPECT_TRUE(
      DispatchOnTasm("DOM.getAttributes", params)["result"]["attributes"]
          .isArray());
  result = DispatchOnTasm("DOM.innerText", params)["result"];
  EXPECT_EQ(result["nodeId"], text_id);
  ASSERT_EQ(result["rawTextValues"].size(), 1u);
  EXPECT_EQ(result["rawTextValues"][0]["nodeId"],
            ElementInspector::NodeId(raw_text.get()));
  EXPECT_EQ(result["rawTextValues"][0]["text"], "hello");
  EXPECT_TRUE(DispatchOnTasm("DOM.getOuterHTML", params)["result"]["outerHTML"]
                  .isString());
  EXPECT_EQ(
      DispatchOnTasm("DOM.getOriginalNodeIndex", params)["result"]["nodeIndex"],
      9);
  EXPECT_EQ(
      DispatchOnTasm("DOM.getOriginalNodeSourceInfo", params)["result"]["tag"],
      "text");
}

TEST_F(InspectorDOMAgentNGTest, LookupsRejectInvalidParamsAndReportNoMatch) {
  Json::Value params(Json::objectValue);
  params["selector"] = "view";
  params["nodeId"] = "wrong type";
  for (const auto* method :
       {"DOM.querySelector", "DOM.querySelectorAll", "DOM.getAttributes",
        "DOM.innerText", "DOM.getOuterHTML", "DOM.getOriginalNodeIndex",
        "DOM.getOriginalNodeSourceInfo"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
              static_cast<int>(CDPErrorCode::InvalidParams))
        << method;
  }
  params["nodeId"] = 99999;
  EXPECT_EQ(DispatchOnTasm("DOM.querySelector", params)["result"]["nodeId"],
            -1);
  auto node_ids =
      DispatchOnTasm("DOM.querySelectorAll", params)["result"]["nodeIds"];
  EXPECT_TRUE(node_ids.isArray());
  EXPECT_TRUE(node_ids.empty());
  for (const auto* method :
       {"DOM.getAttributes", "DOM.getOuterHTML", "DOM.getOriginalNodeIndex",
        "DOM.getOriginalNodeSourceInfo"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["result"],
              Json::Value(Json::objectValue))
        << method;
  }
}

TEST_F(InspectorDOMAgentNGTest, SearchValidatesRangeAndDiscardsResults) {
  auto root = manager_->CreateFiberElement("text");
  ElementInspector::InitForInspector(std::make_tuple(root.get()));
  element_executor_->element_root_ = root.get();

  Json::Value params(Json::objectValue);
  params["query"] = 123;
  EXPECT_EQ(DispatchOnTasm("DOM.performSearch", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  params["query"] = "text";
  auto search = DispatchOnTasm("DOM.performSearch", params)["result"];
  ASSERT_TRUE(search["searchId"].isString());
  ASSERT_EQ(search["resultCount"], 1);

  params.clear();
  params["searchId"] = search["searchId"];
  params["fromIndex"] = -1;
  params["toIndex"] = 1;
  EXPECT_EQ(DispatchOnTasm("DOM.getSearchResults", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  params["fromIndex"] = 2;
  EXPECT_EQ(DispatchOnTasm("DOM.getSearchResults", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  params["fromIndex"] = 0;
  params["toIndex"] = 10;
  auto node_ids =
      DispatchOnTasm("DOM.getSearchResults", params)["result"]["nodeIds"];
  ASSERT_EQ(node_ids.size(), 1u);
  EXPECT_EQ(node_ids[0], ElementInspector::NodeId(root.get()));
  EXPECT_TRUE(
      DispatchOnTasm("DOM.discardSearchResults", params)["result"].isObject());
  for (const auto* method :
       {"DOM.getSearchResults", "DOM.discardSearchResults"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
              static_cast<int>(CDPErrorCode::ServerError))
        << method;
  }
}

TEST_F(InspectorDOMAgentNGTest, BackendNodeIdsKeepOrderAndRejectInvalidValues) {
  constexpr auto method = "DOM.pushNodesByBackendIdsToFrontend";
  Json::Value params(Json::objectValue);
  EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  Json::Value node_ids(Json::arrayValue);
  node_ids.append(3);
  node_ids.append(0);
  node_ids.append(3);
  params["backendNodeIds"] = node_ids;
  EXPECT_EQ(DispatchOnTasm(method, params)["result"]["nodeIds"], node_ids);
  params["backendNodeIds"].append("not an id");
  EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
}

TEST_F(InspectorDOMAgentNGTest, UndoAndInspectedNodeKeepEmptyAcknowledgments) {
  for (const auto* method : {"DOM.markUndoableState", "DOM.setInspectedNode"}) {
    EXPECT_EQ(DispatchOnTasm(method, {})["result"],
              Json::Value(Json::objectValue))
        << method;
  }
}

TEST_F(InspectorDOMAgentNGTest, TreeQueriesKeepShapeAndCompression) {
  EXPECT_TRUE(DispatchOnTasm("DOM.getDocument", {})["result"].empty());

  auto root = manager_->CreateFiberElement("view");
  auto child = manager_->CreateFiberElement("view");
  ElementInspector::InitForInspector(std::make_tuple(root.get()));
  ElementInspector::InitForInspector(std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  element_executor_->element_root_ = root.get();
  const int root_id = ElementInspector::NodeId(root.get());
  const int child_id = ElementInspector::NodeId(child.get());

  Json::Value params;
  params["nodeId"] = root_id;
  const auto children =
      DispatchOnTasm("DOM.requestChildNodes", params)["result"];
  EXPECT_EQ(children["parentId"], root_id);
  ASSERT_EQ(children["nodes"].size(), 1U);
  EXPECT_EQ(children["nodes"][0]["nodeId"], child_id);

  devtool_mediator_->default_task_runner_ = nullptr;
  EXPECT_EQ(DispatchOnTasm("DOM.describeNode", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::ServerError));
  devtool_mediator_->default_task_runner_ = ui_thread_->GetTaskRunner();
  const auto document = DispatchOnTasm("DOM.getDocument", {})["result"];
  EXPECT_EQ(document["compress"], false);
  EXPECT_EQ(document["root"]["children"][0]["nodeId"], child_id);

  Json::Value compression;
  compression["useCompression"] = true;
  compression["compressionThreshold"] = 0;
  ASSERT_TRUE(DispatchOnTasm("DOM.enable", compression)["result"].isObject());
  const auto compressed = DispatchOnTasm("DOM.getDocument", {})["result"];
  EXPECT_EQ(compressed["compress"], true);
  EXPECT_TRUE(compressed["root"].isString());
  const auto described = DispatchOnTasm("DOM.describeNode", params)["result"];
  EXPECT_EQ(described["compress"], true);
  EXPECT_TRUE(described["node"].isString());
}

TEST_F(InspectorDOMAgentNGTest, TreeQueriesRejectInvalidParameters) {
  Json::Value params;
  params["depth"] = "1";
  for (const auto* method : {"DOM.getDocument", "DOM.describeNode"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
              static_cast<int>(CDPErrorCode::InvalidParams));
  }
  params.removeMember("depth");
  params["nodeId"] = -1;
  for (const auto* method : {"DOM.describeNode", "DOM.requestChildNodes"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
              static_cast<int>(CDPErrorCode::InvalidParams));
  }
}

TEST_F(InspectorDOMAgentNGTest,
       BoxModelRejectsInvalidInputAndMissingReplyThread) {
  EXPECT_EQ(DispatchOnTasm("DOM.getDocumentWithBoxModel", {})["error"]["code"],
            static_cast<int>(CDPErrorCode::ServerError));
  Json::Value params;
  params["nodeId"] = "12";
  EXPECT_EQ(DispatchOnTasm("DOM.getBoxModel", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  devtool_mediator_->default_task_runner_ = nullptr;
  params["nodeId"] = 12;
  EXPECT_EQ(DispatchOnTasm("DOM.getBoxModel", params)["error"]["code"],
            static_cast<int>(CDPErrorCode::ServerError));
}

TEST_F(InspectorDOMAgentNGTest, UnsupportedEditsReplyWithMethodNotFound) {
  for (const auto* method :
       {"DOM.removeNode", "DOM.moveTo", "DOM.copyTo", "DOM.setOuterHTML"}) {
    const auto response = DispatchOnTasm(method, {});
    EXPECT_EQ(response["error"]["code"],
              static_cast<int>(CDPErrorCode::MethodNotFound))
        << method;
    EXPECT_FALSE(response.isMember("result")) << method;
  }
}

TEST_F(InspectorDOMAgentNGTest, UnknownMethodRepliesWithMethodNotFound) {
  const auto response = DispatchOnTasm("DOM.unknownMethod", {}, 1LL << 40);
  EXPECT_EQ(response["error"]["code"],
            static_cast<int>(CDPErrorCode::MethodNotFound));
  EXPECT_FALSE(response.isMember("result"));
}

TEST_F(InspectorDOMAgentNGTest, ScrollTargetsRenderedAncestor) {
  auto page = manager_->CreateFiberPage("page", 0);
  auto child = manager_->CreateFiberElement("view");
  ElementInspector::InitForInspector(std::make_tuple(page.get()));
  ElementInspector::InitForInspector(std::make_tuple(child.get()));
  page->InsertNode(child);
  page->MarkCanBeLayoutOnly(false);
  child->is_virtual_ = true;
  element_executor_->element_root_ = page.get();

  Json::Value params;
  params["nodeId"] = ElementInspector::NodeId(child.get());
  EXPECT_TRUE(DispatchOnTasm("DOM.scrollIntoViewIfNeeded", params)["result"]
                  .isObject());
  EXPECT_EQ(facade_->scrolled_node_id_, ElementInspector::NodeId(page.get()));

  devtool_mediator_->ui_task_runner_ = nullptr;
  for (const auto* method : {"DOM.focus", "DOM.scrollIntoViewIfNeeded"}) {
    EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
              static_cast<int>(CDPErrorCode::ServerError));
  }
  params["nodeId"] = "invalid";
  EXPECT_EQ(
      DispatchOnTasm("DOM.scrollIntoViewIfNeeded", params)["error"]["code"],
      static_cast<int>(CDPErrorCode::InvalidParams));
  params["nodeId"] = 999999;
  EXPECT_EQ(
      DispatchOnTasm("DOM.scrollIntoViewIfNeeded", params)["error"]["code"],
      static_cast<int>(CDPErrorCode::ServerError));
}

TEST_F(InspectorDOMAgentNGTest, HitTestRejectsInvalidInputAndUnavailableUI) {
  const auto* method = "DOM.getNodeForLocation";
  Json::Value params;
  params["x"] = 12;
  params["y"] = "13";
  EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  params["y"] = 13;
  EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
            static_cast<int>(CDPErrorCode::ServerError));
  devtool_mediator_->ui_executor_.reset();
  EXPECT_EQ(DispatchOnTasm(method, params)["error"]["code"],
            static_cast<int>(CDPErrorCode::ServerError));
}

TEST_F(InspectorDOMAgentNGTest, HitTestReturnsBothIdsUsingLayoutCoordinates) {
  base::UIThread::Init();
  tasm::LynxEnvConfig config(kWidth, kHeight, 1.5f,
                             kDefaultPhysicalPixelsPerLayoutUnit);
  shell::ShellOption options;
  options.enable_js_ = false;
  std::unique_ptr<shell::LynxShell> shell(
      shell::LynxShellBuilder()
          .SetStrategy(base::ThreadStrategyForRendering::ALL_ON_UI)
          .SetShellOption(options)
          .SetLynxEnvConfig(config)
          .SetNativeFacade(std::make_unique<shell::NativeFacadeEmptyImpl>())
          .SetPaintingContextPlatformImpl(
              std::make_unique<tasm::PaintingContextPlatformImpl>())
          .build());
  ui_executor_->SetShell(shell.get());

  Json::Value params;
  params["x"] = 3;
  params["y"] = -5;
  ui_executor_->GetNodeForLocation(
      std::make_shared<CDPResponder>(message_sender_, 14), params);
  auto result = ParseLastResponse()["result"];
  EXPECT_EQ(result["nodeId"], 41);
  EXPECT_EQ(result["backendNodeId"], 41);

  params["x"] = 2000000000;
  ui_executor_->GetNodeForLocation(
      std::make_shared<CDPResponder>(message_sender_, 15), params);
  EXPECT_EQ(ParseLastResponse()["error"]["code"],
            static_cast<int>(CDPErrorCode::InvalidParams));
  ui_executor_->SetShell(nullptr);
}

TEST_F(InspectorDOMAgentNGTest, FocusReturnsSuccessAndFocusesNode) {
  auto input = manager_->CreateFiberElement("input");
  ElementInspector::InitForInspector(std::make_tuple(input.get()));
  input->MarkCanBeLayoutOnly(false);
  element_executor_->element_root_ = input.get();
  int node_id = ElementInspector::NodeId(input.get());

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 11;
  message["method"] = "DOM.focus";
  message["params"]["nodeId"] = node_id;

  agent_->CallMethod(std::make_shared<CDPResponder>(message_sender_, 11),
                     message);
  FlushTasmTasks();
  FlushUITasks();

  Json::Value response = ParseLastResponse();
  EXPECT_EQ(response["id"], 11);
  EXPECT_TRUE(response["error"].isNull());
  EXPECT_TRUE(response["result"].isObject());
  EXPECT_EQ(facade_->focused_node_id_, node_id);
}

TEST_F(InspectorDOMAgentNGTest, FocusMissingNodeReturnsError) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 12;
  message["method"] = "DOM.focus";
  message["params"]["nodeId"] = 99999;

  agent_->CallMethod(std::make_shared<CDPResponder>(message_sender_, 12),
                     message);
  FlushTasmTasks();

  Json::Value response = ParseLastResponse();
  EXPECT_EQ(response["id"], 12);
  EXPECT_EQ(response["error"]["code"], -32000);
  EXPECT_EQ(response["error"]["message"], "Element not found.");
  EXPECT_TRUE(response["result"].isNull());
  EXPECT_EQ(facade_->focused_node_id_, -1);
}

TEST_F(InspectorDOMAgentNGTest, FocusMissingNodeIdReturnsInvalidParams) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 13;
  message["method"] = "DOM.focus";
  message["params"] = Json::Value(Json::ValueType::objectValue);

  agent_->CallMethod(std::make_shared<CDPResponder>(message_sender_, 13),
                     message);
  FlushTasmTasks();

  Json::Value response = ParseLastResponse();
  EXPECT_EQ(response["id"], 13);
  EXPECT_EQ(response["error"]["code"], -32602);
  EXPECT_EQ(response["error"]["message"],
            "DOM.focus requires a numeric nodeId parameter.");
  EXPECT_TRUE(response["result"].isNull());
  EXPECT_EQ(facade_->focused_node_id_, -1);
}

}  // namespace testing
}  // namespace devtool
}  // namespace lynx

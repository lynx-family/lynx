// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "devtool/lynx_devtool/agent/inspector_ui_executor.h"

#include <sys/wait.h>

#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/test/message_sender_mock.h"
#include "devtool/base_devtool/native/test/mock_receiver.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/testing/mock/devtool_platform_facade_mock.h"
#include "devtool/testing/mock/lynx_devtool_ng_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/reader.h"
#include "third_party/jsoncpp/include/json/value.h"

namespace lynx {
namespace testing {

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;
static constexpr size_t kBoxModelSize = 34;
static constexpr size_t kTransformValueSize = 32;

static std::vector<float> BuildTransformValue(float start) {
  std::vector<float> transform_value(kTransformValueSize);
  for (size_t i = 0; i < transform_value.size(); ++i) {
    transform_value[i] = start + static_cast<float>(i);
  }
  return transform_value;
}

class UnavailableRectDevToolPlatformFacadeMock
    : public testing::DevToolPlatformFacadeMock {
 public:
  std::vector<float> GetRectToWindow() const override { return {}; }
};

class ClayDesktopUITreePlatformFacadeMock
    : public testing::DevToolPlatformFacadeMock {
 public:
  std::string GetLynxUITree() override { return tree_; }

  std::string GetUINodeInfo(int id) override {
    last_node_id_ = id;
    return R"({"id":2,"editableProps":{"frame":[10,20,100,50],"visible":true},"ui":{"name":"view"},"view":{"name":"ClayView"}})";
  }

  int SetUIStyle(int id, std::string name, std::string content) override {
    last_node_id_ = id;
    last_style_name_ = std::move(name);
    last_style_content_ = std::move(content);
    return set_style_result_;
  }

  int last_node_id_ = -1;
  std::string last_style_name_;
  std::string last_style_content_;
  int set_style_result_ = 0;
  std::string tree_ =
      R"({"name":"page","id":1,"frame":[0,0,800,650],"children":[{"name":"view","id":2,"frame":[10,20,100,50],"children":[]}]})";
};

class InspectorUIExecutorTest : public ::testing::Test {
 public:
  InspectorUIExecutorTest() = default;
  ~InspectorUIExecutorTest() override {}

  void SetUp() override {
    lynx::tasm::LynxEnvConfig lynx_env_config(
        kWidth, kHeight, kDefaultLayoutsUnitPerPx,
        kDefaultPhysicalPixelsPerLayoutUnit);
    devtool::MockReceiver::GetInstance().ResetAll();
    devtool_mediator_ = std::make_shared<lynx::devtool::LynxDevToolMediator>();
    devtools_ng_ = std::make_shared<lynx::testing::LynxDevToolNGMock>();
    message_sender_ = std::make_shared<devtool::MessageSenderMock>();
    devtools_ng_->message_sender_ = message_sender_;
    devtool_mediator_->devtool_wp_ = devtools_ng_;
    ui_executor_ =
        std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
    ui_thread_ = std::make_unique<fml::Thread>("ui");
    devtool_mediator_->ui_task_runner_ = ui_thread_->GetTaskRunner();
    devtool_mediator_->default_task_runner_ = ui_thread_->GetTaskRunner();
  }

  void FlushDevtoolTasks() {
    std::promise<void> promise;
    auto future = promise.get_future();
    ASSERT_TRUE(devtool_mediator_->RunOnDevToolThread(
        [&promise]() { promise.set_value(); }, true));
    ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
  }

 private:
  std::shared_ptr<devtool::InspectorUIExecutor> ui_executor_;
  std::shared_ptr<devtool::LynxDevToolMediator> devtool_mediator_;
  std::shared_ptr<devtool::MessageSender> message_sender_;
  std::shared_ptr<testing::LynxDevToolNGMock> devtools_ng_;
  std::unique_ptr<fml::Thread> ui_thread_;
};

TEST_F(InspectorUIExecutorTest, UITreeEnableUsesIntegerCompressionThreshold) {
  Json::Value params;
  params["useCompression"] = true;
  params["compressionThreshold"] = 4096;

  ui_executor_->UITree_Enable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1), params);

  EXPECT_TRUE(ui_executor_->uitree_enabled_);
  EXPECT_TRUE(ui_executor_->uitree_use_compression_);
  EXPECT_EQ(ui_executor_->uitree_compression_threshold_, 4096);
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 1,\n   \"result\" : {}\n}\n");
}

TEST_F(InspectorUIExecutorTest, PageReloadTest) {
  LOGI("InspectorUIExecutorTest PageReloadTest start");

  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  ui_executor_->SetDevToolPlatformFacade(facade);
  EXPECT_EQ(ui_executor_->devtool_platform_facade_.get(), facade.get());
  {
    // test empty value
    Json::Value message;
    message["id"] = 21;

    ui_executor_->PageReload(
        std::make_shared<devtool::CDPResponder>(message_sender_, 21),
        message["params"]);

    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 21,\n   \"result\" : {}\n}\n");
  }

  {
    // test partial value
    Json::Value message;
    message["id"] = 22;
    Json::Value params;
    params["ignoreCache"] = false;
    message["params"] = params;
    ui_executor_->PageReload(
        std::make_shared<devtool::CDPResponder>(message_sender_, 22),
        message["params"]);

    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 22,\n   \"result\" : {}\n}\n");
  }

  {
    // test normal value
    Json::Value message;
    message["id"] = 23;
    Json::Value params;
    params["ignoreCache"] = true;
    params["pageData"] = "test_template_binary_data";
    params["fromPageDataFragments"] = true;
    params["pageDataLength"] = 2048;
    params["url"] = "http://test.example.com/reload";
    message["params"] = params;
    ui_executor_->PageReload(
        std::make_shared<devtool::CDPResponder>(message_sender_, 23),
        message["params"]);

    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 23,\n   \"result\" : {}\n}\n");
  }
}

TEST_F(InspectorUIExecutorTest, StartScreencastTest) {
  LOGI("InspectorUIExecutorTest StartScreencastTest start");

  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  ui_executor_->SetDevToolPlatformFacade(facade);
  EXPECT_EQ(ui_executor_->devtool_platform_facade_.get(), facade.get());
  std::string original_screen_shot_mode =
      devtool::DevToolStatus::GetInstance().GetStatus(
          devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode);

  {
    Json::Value message;
    message["id"] = 31;
    ui_executor_->StartScreencast(
        std::make_shared<devtool::CDPResponder>(message_sender_, 31),
        message["params"]);
    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 31,\n   \"result\" : {}\n}\n");
    ASSERT_EQ(facade->screen_cast_requests_.size(), 1U);
    EXPECT_EQ(facade->screen_cast_requests_.back().format_, "jpeg");
    EXPECT_EQ(facade->screen_cast_requests_.back().quality_, 100);
    EXPECT_EQ(facade->screen_cast_requests_.back().type_,
              devtool::ScreenshotType::JPEG);
  }

  {
    Json::Value message;
    message["id"] = 32;
    Json::Value params;
    params["format"] = "jpeg";
    params["quality"] = 80;
    message["params"] = params;
    ui_executor_->StartScreencast(
        std::make_shared<devtool::CDPResponder>(message_sender_, 32),
        message["params"]);
    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 32,\n   \"result\" : {}\n}\n");
    ASSERT_EQ(facade->screen_cast_requests_.size(), 2U);
    EXPECT_EQ(facade->screen_cast_requests_.back().format_, "jpeg");
    EXPECT_EQ(facade->screen_cast_requests_.back().quality_, 80);
    EXPECT_EQ(facade->screen_cast_requests_.back().type_,
              devtool::ScreenshotType::JPEG);
  }

  {
    Json::Value message;
    message["id"] = 33;
    Json::Value params;
    params["format"] = "png";
    params["quality"] = 100;
    params["maxWidth"] = 720;
    params["maxHeight"] = 1280;
    params["everyNthFrame"] = 2;
    params["mode"] = "fullscreen";
    message["params"] = params;
    ui_executor_->StartScreencast(
        std::make_shared<devtool::CDPResponder>(message_sender_, 33),
        message["params"]);
    EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
              "{\n   \"id\" : 33,\n   \"result\" : {}\n}\n");
    ASSERT_EQ(facade->screen_cast_requests_.size(), 3U);
    EXPECT_EQ(facade->screen_cast_requests_.back().format_, "png");
    EXPECT_EQ(facade->screen_cast_requests_.back().quality_, 100);
    EXPECT_EQ(facade->screen_cast_requests_.back().max_width_, 720U);
    EXPECT_EQ(facade->screen_cast_requests_.back().max_height_, 1280U);
    EXPECT_EQ(facade->screen_cast_requests_.back().every_nth_frame_, 2);
    EXPECT_EQ(facade->screen_cast_requests_.back().type_,
              devtool::ScreenshotType::PNG);
  }

  devtool::DevToolStatus::GetInstance().SetStatus(
      devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      original_screen_shot_mode);
}

TEST_F(InspectorUIExecutorTest, ScreencastFrameEventPreservesLegacyMetadata) {
  auto metadata = std::make_shared<devtool::ScreenMetadata>();
  metadata->timestamp_ = 12.5f;
  ui_executor_->SendPageScreencastFrameEvent("image", metadata);

  Json::Value event;
  ASSERT_TRUE(Json::Reader().parse(
      devtool::MockReceiver::GetInstance().received_message_.second, event));
  EXPECT_EQ(event["method"].asString(), "Page.screencastFrame");
  const auto& params = event["params"];
  EXPECT_EQ(params["data"].asString(), "image");
  EXPECT_EQ(params["metadata"]["timestamp"].asDouble(), 12.5);
  EXPECT_FALSE(params.isMember("frameId"));
  EXPECT_FALSE(params["metadata"].isMember("screencastFrame"));
}

TEST_F(InspectorUIExecutorTest,
       ScreencastFrameEventDescribesFullFrameAndPatch) {
  auto metadata = std::make_shared<devtool::ScreenMetadata>();
  metadata->frame_id_ = 10;
  metadata->capture_timestamp_ = 1234567890.125;
  metadata->full_width_ = metadata->frame_width_ = 640;
  metadata->full_height_ = metadata->frame_height_ = 480;
  ui_executor_->SendPageScreencastFrameEvent("full", metadata);
  Json::Value event;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, event));
  const auto full = event["params"]["metadata"]["screencastFrame"];
  EXPECT_EQ(event["params"]["frameId"].asInt(), 10);
  EXPECT_EQ(full["baseFrameId"], Json::Value(0));
  EXPECT_EQ(full["isDelta"], Json::Value(false));
  EXPECT_EQ(full["width"].asInt(), 640);
  EXPECT_EQ(full["height"].asInt(), 480);

  metadata->base_frame_id_ = 10;
  metadata->frame_id_ = 11;
  metadata->frame_x_ = 17;
  metadata->frame_y_ = 23;
  metadata->frame_width_ = 64;
  metadata->frame_height_ = 32;
  ui_executor_->SendPageScreencastFrameEvent("patch", metadata);
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, event));
  const auto& params = event["params"];
  EXPECT_EQ(params["frameId"].asInt(), 11);
  EXPECT_EQ(params["data"].asString(), "patch");
  EXPECT_EQ(params["metadata"]["timestamp"].asDouble(), 1234567890.125);
  const auto& patch = params["metadata"]["screencastFrame"];
  EXPECT_EQ(patch["encoding"].asString(), "jpeg-delta-v1");
  EXPECT_EQ(patch["frameId"].asInt(), 11);
  EXPECT_EQ(patch["baseFrameId"].asInt(), 10);
  EXPECT_TRUE(patch["isDelta"].asBool());
  EXPECT_EQ(patch["fullWidth"].asInt(), 640);
  EXPECT_EQ(patch["fullHeight"].asInt(), 480);
  EXPECT_EQ(patch["x"].asInt(), 17);
  EXPECT_EQ(patch["y"].asInt(), 23);
  EXPECT_EQ(patch["width"].asInt(), 64);
  EXPECT_EQ(patch["height"].asInt(), 32);
}

TEST_F(InspectorUIExecutorTest, InsertTextTest) {
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  ui_executor_->SetDevToolPlatformFacade(facade);

  Json::Value params;
  params["text"] = "hello";

  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 41);
  ui_executor_->InsertText(responder, params);

  EXPECT_EQ(facade->inserted_text_, "hello");
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"id\" : 41,\n   \"result\" : {}\n}\n");
}

TEST_F(InspectorUIExecutorTest, ClayDesktopUITreeMethodsTest) {
  auto facade = std::make_shared<ClayDesktopUITreePlatformFacadeMock>();
  ui_executor_->SetDevToolPlatformFacade(facade);

  ui_executor_->UITree_Enable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 51),
      Json::Value());
  EXPECT_TRUE(ui_executor_->uitree_enabled_);

  devtool::MockReceiver::GetInstance().ResetAll();
  ui_executor_->GetLynxUITree(
      std::make_shared<devtool::CDPResponder>(message_sender_, 52),
      Json::Value());
  FlushDevtoolTasks();

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"].asInt(), 52);
  EXPECT_FALSE(response["result"]["compress"].asBool());
  EXPECT_EQ(response["result"]["root"]["name"].asString(), "page");
  EXPECT_EQ(response["result"]["root"]["children"][0]["id"].asInt(), 2);

  Json::Value node_params;
  node_params["UINodeId"] = 2;
  ui_executor_->GetUIInfoForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_, 53),
      node_params);
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(facade->last_node_id_, 2);
  EXPECT_EQ(response["result"]["view"]["name"].asString(), "ClayView");

  Json::Value style_params;
  style_params["UINodeId"] = 2;
  style_params["styleName"] = "visible";
  style_params["styleContent"] = "false";
  ui_executor_->SetUIStyle(
      std::make_shared<devtool::CDPResponder>(message_sender_, 54),
      style_params);
  EXPECT_EQ(facade->last_node_id_, 2);
  EXPECT_EQ(facade->last_style_name_, "visible");
  EXPECT_EQ(facade->last_style_content_, "false");
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"].asInt(), 54);
  EXPECT_FALSE(response["result"].isMember("error"));

  facade->set_style_result_ = -1;
  ui_executor_->SetUIStyle(
      std::make_shared<devtool::CDPResponder>(message_sender_, 55),
      style_params);
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["id"].asInt(), 55);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"].asString(), "Failed to set UI style");
}

TEST_F(InspectorUIExecutorTest, DefersUITreePayloadProcessingToDevToolThread) {
  auto facade = std::make_shared<ClayDesktopUITreePlatformFacadeMock>();
  facade->tree_ = "not json";
  ui_executor_->SetDevToolPlatformFacade(facade);
  ui_executor_->UITree_Enable(
      std::make_shared<devtool::CDPResponder>(message_sender_, 56),
      Json::Value());

  auto devtool_thread = std::make_unique<fml::Thread>("devtool");
  const auto original_runner = devtool_mediator_->default_task_runner_;
  devtool_mediator_->default_task_runner_ = devtool_thread->GetTaskRunner();
  std::promise<void> task_started;
  const auto started = task_started.get_future();
  std::promise<void> allow_tasks;
  auto allowed = allow_tasks.get_future();
  devtool_thread->GetTaskRunner()->PostTask([&task_started, &allowed]() {
    task_started.set_value();
    allowed.wait();
  });
  ASSERT_EQ(started.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);

  devtool::MockReceiver::GetInstance().ResetAll();
  ui_executor_->GetLynxUITree(
      std::make_shared<devtool::CDPResponder>(message_sender_, 57),
      Json::Value());
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.second.empty());

  allow_tasks.set_value();
  FlushDevtoolTasks();
  devtool_mediator_->default_task_runner_ = original_runner;

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::InternalError));
  EXPECT_EQ(response["error"]["message"].asString(), "Invalid UITree data");
}

TEST_F(InspectorUIExecutorTest, GetRectToWindowReturnsErrorWhenUnavailable) {
  auto facade = std::make_shared<UnavailableRectDevToolPlatformFacadeMock>();
  ui_executor_->SetDevToolPlatformFacade(facade);

  ui_executor_->LynxGetRectToWindow(
      std::make_shared<devtool::CDPResponder>(message_sender_, 42),
      Json::Value());

  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            "{\n   \"error\" : {\n      \"code\" : -32601,\n"
            "      \"message\" : \"Lynx.getRectToWindow is unavailable\"\n"
            "   },\n   \"id\" : 42\n}\n");
}

TEST_F(InspectorUIExecutorTest, GetBoxModelReturnsOverlaySnapshotCase) {
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->InitWithDevToolMediator(devtool_mediator_);
  facade->supports_overlay_box_model_ = true;

  std::vector<double> overlay_box_model(kBoxModelSize);
  for (size_t i = 0; i < overlay_box_model.size(); ++i) {
    overlay_box_model[i] = static_cast<double>(i);
  }

  devtool::InspectorBoxModelQuery query;
  query.is_overlay = true;
  query.overlay_box_model = overlay_box_model;

  EXPECT_EQ(facade->GetBoxModel(query), overlay_box_model);
  EXPECT_TRUE(facade->transform_value_ids_.empty());
}

TEST_F(InspectorUIExecutorTest,
       GetBoxModelFallsBackForInvalidOverlaySnapshotCase) {
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->InitWithDevToolMediator(devtool_mediator_);
  facade->supports_overlay_box_model_ = true;
  facade->transform_value_response_ = BuildTransformValue(100.f);

  devtool::InspectorBoxModelQuery query;
  query.is_overlay = true;
  query.overlay_box_model = {1.0, 2.0};
  query.has_ui_primitive = true;
  query.layout_object.id = 11;
  query.layout_object.has_snapshot = true;
  query.layout_object.border_bound_width = 50;
  query.layout_object.border_bound_height = 20;
  query.transform_node = query.layout_object;

  std::vector<double> box_model = facade->GetBoxModel(query);

  ASSERT_EQ(box_model.size(), kBoxModelSize);
  EXPECT_NE(box_model, query.overlay_box_model);
  ASSERT_EQ(facade->transform_value_ids_.size(), 1U);
  EXPECT_EQ(facade->transform_value_ids_[0], 11);
}

TEST_F(InspectorUIExecutorTest, GetBoxModelUsesLayoutOnlyOffsetSnapshotCase) {
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->InitWithDevToolMediator(devtool_mediator_);
  facade->transform_value_response_ = BuildTransformValue(100.f);

  devtool::InspectorBoxModelQuery query;
  query.has_ui_primitive = false;
  query.layout_object.id = 11;
  query.layout_object.has_snapshot = true;
  query.layout_object.border_bound_width = 50;
  query.layout_object.border_bound_height = 20;
  query.layout_object.layout_padding_left = 1;
  query.layout_object.layout_padding_top = 2;
  query.layout_object.layout_padding_right = 3;
  query.layout_object.layout_padding_bottom = 4;
  query.layout_object.layout_border_left_width = 5;
  query.layout_object.layout_border_top_width = 6;
  query.layout_object.layout_border_right_width = 7;
  query.layout_object.layout_border_bottom_width = 8;
  query.layout_object.layout_margin_left = 9;
  query.layout_object.layout_margin_top = 10;
  query.layout_object.layout_margin_right = 11;
  query.layout_object.layout_margin_bottom = 12;

  devtool::InspectorLayoutObjectInfo layout_only_node;
  layout_only_node.id = 12;
  layout_only_node.has_snapshot = true;
  layout_only_node.border_bound_left_from_parent_padding_bound = 4;
  layout_only_node.border_bound_top_from_parent_padding_bound = 6;
  query.layout_only_nodes.push_back(layout_only_node);

  query.transform_node.id = 13;
  query.transform_node.has_snapshot = true;
  query.transform_node.border_bound_width = 200;
  query.transform_node.border_bound_height = 100;
  query.transform_node.layout_border_left_width = 2;
  query.transform_node.layout_border_top_width = 3;

  std::vector<double> box_model = facade->GetBoxModel(query);

  ASSERT_EQ(box_model.size(), kBoxModelSize);
  EXPECT_DOUBLE_EQ(box_model[0], 34);
  EXPECT_DOUBLE_EQ(box_model[1], 0);
  ASSERT_EQ(facade->transform_value_ids_.size(), 1U);
  EXPECT_EQ(facade->transform_value_ids_[0], 13);
  ASSERT_EQ(facade->transform_value_inputs_.size(), 1U);
  const std::vector<float>& pad_border_margin_layout =
      facade->transform_value_inputs_[0];
  ASSERT_EQ(pad_border_margin_layout.size(), 16U);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[0], 1.f);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[11], 12.f);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[12], 6.f);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[13], 9.f);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[14], 144.f);
  EXPECT_FLOAT_EQ(pad_border_margin_layout[15], 71.f);
  EXPECT_DOUBLE_EQ(box_model[2], 100);
  EXPECT_DOUBLE_EQ(box_model[33], 131);
}

TEST_F(InspectorUIExecutorTest, GetBoxModelForwardsQueryToPlatformFacadeCase) {
  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = std::vector<double>(kBoxModelSize, 7);
  ui_executor_->SetDevToolPlatformFacade(facade);

  devtool::InspectorBoxModelQuery query;
  query.layout_object.id = 21;
  query.transform_node.id = 22;
  query.has_ui_primitive = true;

  EXPECT_EQ(ui_executor_->GetBoxModel(query), facade->box_model_response_);
  ASSERT_EQ(facade->box_model_queries_.size(), 1U);
  EXPECT_EQ(facade->box_model_queries_[0].layout_object.id, 21);
  EXPECT_EQ(facade->box_model_queries_[0].transform_node.id, 22);
}

}  // namespace testing
}  // namespace lynx

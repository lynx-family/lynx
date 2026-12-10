// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/lynx_devtool/lynx_devtool_provider.h"

#include <memory>

#include "base/include/fml/message_loop.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/template_assembler.h"
#include "devtool/embedder/core/devtool_platform_embedder.h"
#include "devtool/embedder/core/inspector_owner_embedder.h"
#include "platform/embedder/core/lynx_template_renderer.h"
#include "platform/embedder/lynx_devtool/devtool_env_embedder.h"
#include "platform/embedder/public/lynx_view.h"
#include "platform/embedder/testing/lynx_ui_renderer_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/json.h"

namespace lynx {
namespace embedder {
namespace {

class TestTemplateRenderer : public LynxTemplateRenderer {
 public:
  explicit TestTemplateRenderer(tasm::UIDelegate* delegate)
      : LynxTemplateRenderer(TestSettings(), delegate, nullptr, nullptr) {}

  EmbedderDevTool* devtools() { return devtools_.get(); }
  devtool::LynxInspectorOwner* inspector_owner() { return inspector_owner_; }
  fml::RefPtr<fml::TaskRunner> ui_runner() {
    return shell_->GetRunners()->GetUITaskRunner();
  }
  void ReleaseDevTool() { devtools_.reset(); }
  bool HasInspectorObservers() {
    return shell_->GetTasm()->page_proxy()->element_manager()->GetDevToolFlag();
  }

 private:
  static Settings TestSettings() {
    Settings settings;
    settings.screen_size = {320, 480};
    settings.viewport_size = {320, 480};
    settings.enable_js = false;
    return settings;
  }
};

class LynxDevToolProviderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    base::UIThread::Init();
    auto& env = DevToolEnvEmbedder::GetInstance();
    debug_enabled_ = env.IsLynxDebugEnabled();
    devtool_enabled_ = IsEmbedderDevToolEnabled();
    logbox_enabled_ = IsEmbedderLogBoxEnabled();
    env.EnableLynxDebug(true);
    SetEmbedderDevToolEnabled(true);
    SetEmbedderLogBoxEnabled(false);
  }

  void TearDown() override {
    fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
    SetEmbedderLogBoxEnabled(logbox_enabled_);
    SetEmbedderDevToolEnabled(devtool_enabled_);
    DevToolEnvEmbedder::GetInstance().EnableLynxDebug(debug_enabled_);
  }

  bool debug_enabled_ = false;
  bool devtool_enabled_ = false;
  bool logbox_enabled_ = false;
};

TEST_F(LynxDevToolProviderTest, BuiltinOwnerFollowsRendererLifecycle) {
  pub::LynxView::Builder builder;
  TestLynxUIRenderer ui_renderer(builder.Impl());
  TestTemplateRenderer renderer(ui_renderer.GetUIDelegate());
  SetEmbedderDevToolEnabled(false);
  renderer.Initialize();
  EXPECT_EQ(renderer.devtools(), nullptr);
  EXPECT_EQ(renderer.inspector_owner(), nullptr);

  SetEmbedderDevToolEnabled(true);
  renderer.Reset();
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  ASSERT_NE(renderer.devtools(), nullptr);
  EXPECT_EQ(renderer.inspector_owner(),
            renderer.devtools()->GetInspectorOwner());
  auto* inspector =
      static_cast<devtool::InspectorOwnerEmbedder*>(renderer.inspector_owner());
  ASSERT_NE(inspector, nullptr);
  EXPECT_EQ(inspector->GetUITaskRunner(), renderer.ui_runner());
  ASSERT_TRUE(renderer.HasInspectorObservers());

  auto* devtools = renderer.devtools();
  const auto instance_id = renderer.GetInstanceId();
  SetEmbedderDevToolEnabled(false);
  DevToolEnvEmbedder::GetInstance().EnableLynxDebug(false);
  renderer.Reset();
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_NE(renderer.GetInstanceId(), instance_id);
  EXPECT_EQ(renderer.devtools(), devtools);
  EXPECT_EQ(renderer.inspector_owner(), inspector);
  EXPECT_EQ(inspector->GetUITaskRunner(), renderer.ui_runner());
  EXPECT_TRUE(renderer.HasInspectorObservers());

  renderer.ReleaseDevTool();
  EXPECT_EQ(renderer.inspector_owner(), nullptr);
  EXPECT_EQ(renderer.GetDevtoolSessionId(), 0);
  EXPECT_TRUE(renderer.GetDevtoolTemplateUrl().empty());
}

class RectTestUIDelegate : public tasm::UIDelegate {
 public:
  explicit RectTestUIDelegate(tasm::UIDelegate* base) : base_(base) {}

  std::unique_ptr<tasm::PaintingCtxPlatformImpl> CreatePaintingContext()
      override {
    return base_->CreatePaintingContext();
  }
  std::unique_ptr<tasm::LayoutCtxPlatformImpl> CreateLayoutContext() override {
    return base_->CreateLayoutContext();
  }
  std::unique_ptr<tasm::PropBundleCreator> CreatePropBundleCreator() override {
    return base_->CreatePropBundleCreator();
  }
  std::unique_ptr<runtime::NativeModuleFactory> GetCustomModuleFactory()
      override {
    return base_->GetCustomModuleFactory();
  }
  bool UsesLogicalPixels() const override { return base_->UsesLogicalPixels(); }
  void OnLynxCreate(
      const std::shared_ptr<shell::ListEngineProxy>& list_engine_proxy,
      const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy,
      const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy,
      const std::shared_ptr<shell::LynxLayoutProxy>& layout_proxy,
      const std::shared_ptr<shell::PerfControllerProxy>& perf_controller_proxy,
      const std::shared_ptr<shell::EventTrackerProxy>& event_tracker_proxy,
      const std::shared_ptr<pub::LynxResourceLoader>& resource_loader,
      const fml::RefPtr<fml::TaskRunner>& ui_task_runner,
      const fml::RefPtr<fml::TaskRunner>& layout_task_runner,
      int32_t instance_id, bool is_embedded_mode) override {
    base_->OnLynxCreate(list_engine_proxy, engine_proxy, runtime_proxy,
                        layout_proxy, perf_controller_proxy,
                        event_tracker_proxy, resource_loader, ui_task_runner,
                        layout_task_runner, instance_id, is_embedded_mode);
  }
  std::vector<float> GetRectToWindow() override { return rect; }
  std::vector<int32_t> GetViewLocationOnScreen() override {
    return location_on_screen;
  }

  std::vector<float> rect;
  std::vector<int32_t> location_on_screen;

 private:
  tasm::UIDelegate* base_;
};

TEST_F(LynxDevToolProviderTest, GetRectToWindowPlumbsThroughEmbedderProxy) {
  pub::LynxView::Builder builder;
  TestLynxUIRenderer ui_renderer(builder.Impl());
  RectTestUIDelegate ui_delegate(ui_renderer.GetUIDelegate());
  TestTemplateRenderer renderer(&ui_delegate);
  renderer.Initialize();
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  ASSERT_NE(renderer.inspector_owner(), nullptr);

  auto invoke_cdp = [&renderer](const char* request) {
    std::string raw_response;
    renderer.InvokeCDPFromSDK(request, [&raw_response](const std::string& res) {
      raw_response = res;
    });
    for (int i = 0; i < 10 && raw_response.empty(); ++i) {
      fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
    }
    Json::Value parsed;
    Json::Reader reader;
    EXPECT_TRUE(reader.parse(raw_response, parsed)) << raw_response;
    return parsed;
  };

  auto unavailable = invoke_cdp(R"({"id":1,"method":"Lynx.getRectToWindow"})");
  EXPECT_EQ(unavailable["error"]["code"].asInt(), -32601);
  EXPECT_EQ(unavailable["error"]["message"].asString(),
            "Lynx.getRectToWindow is unavailable");

  ui_delegate.rect = {12.5f, 34.0f, 360.0f, 640.0f};
  auto response = invoke_cdp(R"({"id":1,"method":"Lynx.getRectToWindow"})");
  EXPECT_FALSE(response.isMember("error"));
  EXPECT_FLOAT_EQ(response["result"]["left"].asFloat(), 12.5f);
  EXPECT_FLOAT_EQ(response["result"]["top"].asFloat(), 34.0f);
  EXPECT_FLOAT_EQ(response["result"]["width"].asFloat(), 360.0f);
  EXPECT_FLOAT_EQ(response["result"]["height"].asFloat(), 640.0f);

  auto unavailable_loc =
      invoke_cdp(R"({"id":2,"method":"Lynx.getViewLocationOnScreen"})");
  EXPECT_FALSE(unavailable_loc.isMember("error"));
  EXPECT_EQ(unavailable_loc["result"]["x"].asInt(), -1);
  EXPECT_EQ(unavailable_loc["result"]["y"].asInt(), -1);

  ui_delegate.location_on_screen = {28, 96};
  auto loc_response =
      invoke_cdp(R"({"id":2,"method":"Lynx.getViewLocationOnScreen"})");
  EXPECT_FALSE(loc_response.isMember("error"));
  EXPECT_EQ(loc_response["result"]["x"].asInt(), 28);
  EXPECT_EQ(loc_response["result"]["y"].asInt(), 96);
}
}  // namespace
}  // namespace embedder
}  // namespace lynx

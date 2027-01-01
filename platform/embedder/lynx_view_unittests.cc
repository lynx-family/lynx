// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <chrono>
#include <future>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/public/lynx_resource_loader.h"
#include "core/public/vsync_monitor_platform_impl.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/performance_controller.h"
#include "core/shell/runtime/bts/bts_runtime.h"
#include "core/shell/runtime/bts/bts_runtime_standalone_helper.h"
#include "core/template_bundle/template_codec/binary_encoder/encoder.h"
#include "platform/embedder/core/performance/generic_info_storage.h"
#include "platform/embedder/core/performance/performance_controller_impl.h"
#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_priv.h"
#include "platform/embedder/public/capi/lynx_event_reporter_service_capi.h"
#include "platform/embedder/public/capi/lynx_service_center_capi.h"
#include "platform/embedder/public/lynx_env.h"
#include "platform/embedder/public/lynx_view.h"
#include "platform/embedder/testing/lynx_ui_renderer_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/json.h"

namespace {

class IdleVSyncSource : public lynx::base::VSyncMonitorPlatformImpl {
 public:
  void RequestVSync(Callback) override {}
};

class PreloadTestResourceLoader : public lynx::pub::LynxResourceLoader {
 protected:
  void LoadResourceInternal(
      const lynx::pub::LynxResourceRequest& request,
      lynx::base::MoveOnlyClosure<void, lynx::pub::LynxResourceResponse&>
          callback) override {
    const std::string source = request.url == "test://preload.js"
                                   ? "globalThis.__preload_reset_test = 42;"
                                   : "void 0;";
    lynx::pub::LynxResourceResponse response;
    response.data.assign(source.begin(), source.end());
    callback(response);
  }
};

class InspectableTemplateRenderer
    : public lynx::embedder::LynxTemplateRenderer {
 public:
  using LynxTemplateRenderer::LynxTemplateRenderer;
  lynx::shell::LynxShell* shell() { return shell_.get(); }
};

struct PendingTemplateFetch {
  lynx_resource_request_t* request = nullptr;
  lynx_resource_response_t* response = nullptr;

  ~PendingTemplateFetch() {
    if (response) lynx_resource_response_release(response);
    if (request) lynx_resource_request_release(request);
  }

  void Complete() {
    lynx_resource_response_callback(response);
    lynx_resource_response_release(response);
    lynx_resource_request_release(request);
    response = nullptr;
    request = nullptr;
  }
};

class RecordingViewClient : public lynx::pub::LynxViewClient {
 public:
  void OnPageStart(const char* url) override {
    events.push_back("start");
    loaded_url = url;
  }
  void OnLoadSuccess() override { events.push_back("loaded"); }
  void OnFirstScreen() override { ++first_screen_count; }
  void OnReceivedError(int code, const char* message) override {
    events.push_back("error");
    errors.push_back(std::to_string(code) + ": " + message);
  }

  std::vector<std::string> events;
  std::vector<std::string> errors;
  std::string loaded_url;
  int first_screen_count = 0;
};

void ExpectReportedUrl(int32_t instance_id, const std::string& expected_url) {
  auto result = std::make_shared<std::promise<std::string>>();
  auto future = result->get_future();
  lynx::tasm::report::EventTrackerPlatformImpl::GetReportTaskRunner()->PostTask(
      [instance_id, result]() {
        result->set_value(
            lynx::tasm::report::EventTracker::GetGenericInfoOrExtraParam(
                instance_id, "url"));
      });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_EQ(future.get(), expected_url);
}

class LynxViewTest : public ::testing::Test {
 protected:
  void BuildView(PendingTemplateFetch* pending = nullptr) {
    lynx::pub::LynxView::Builder builder;
    builder.SetScreenSize(320, 480, 1)
        .SetFrame(0, 0, 320, 480)
        .SetEnableJSRuntime(false);
    if (pending) {
      auto* fetcher = lynx_generic_resource_fetcher_create(pending);
      lynx_generic_resource_fetcher_bind_fetch_resource(
          fetcher, [](auto* fetcher, auto* request, auto* response) {
            auto* pending = static_cast<PendingTemplateFetch*>(
                lynx_generic_resource_fetcher_get_user_data(fetcher));
            pending->request = request;
            pending->response = response;
          });
      lynx_view_builder_set_generic_resource_fetcher(builder.Impl(), fetcher);
      view_ = builder.Build();
      lynx_generic_resource_fetcher_release(fetcher);
    } else {
      view_ = builder.Build();
    }
    ASSERT_NE(view_, nullptr);
    ASSERT_NE(view_->Impl(), nullptr);
  }

  void LoadUrl(const char* url = "test://template") {
    auto meta = std::make_shared<lynx::pub::LynxLoadMeta>();
    meta->SetUrl(url);
    view_->LoadTemplate(meta);
  }

  void SetUp() override {
    lynx::base::UIThread::Init();
    auto& env = lynx::pub::LynxEnv::GetInstance();
    devtool_enabled_ = env.IsDevtoolEnabled();
    logbox_enabled_ = env.IsLogboxEnabled();
    env.SetDevtoolEnabled(false);
    env.SetLogboxEnabled(false);
  }

  void TearDown() override {
    view_.reset();
    lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
    auto& env = lynx::pub::LynxEnv::GetInstance();
    env.SetLogboxEnabled(logbox_enabled_);
    env.SetDevtoolEnabled(devtool_enabled_);
  }

  std::unique_ptr<lynx::pub::LynxView> view_;
  bool devtool_enabled_ = false;
  bool logbox_enabled_ = false;
};

TEST_F(LynxViewTest, DispatchKeyEventRequiresSupportedSimulationProxy) {
  class RecordingKeyProxy : public lynx::pub::LynxEventSimulationProxy {
   public:
    void EmulateTouch(const std::string&, int, int, const std::string&, float,
                      float, int, int) override {}
    bool SupportsKeyEvents() const override { return supports_keys; }
    void DispatchKeyEvent(const std::string& type, const std::string& key,
                          const std::string&, int, bool) override {
      events.push_back(type + "|" + key);
    }
    bool supports_keys = false;
    std::vector<std::string> events;
  };

  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  lynx::embedder::LynxTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.enable_js = false;
  lynx::embedder::LynxTemplateRenderer renderer(
      settings, ui_renderer.GetUIDelegate(), nullptr, nullptr);
  EXPECT_FALSE(renderer.DispatchKeyEvent("keyDown", "A", "", 0, false));

  auto proxy = std::make_unique<RecordingKeyProxy>();
  auto* recording = proxy.get();
  renderer.SetTemplateRendererEventSimulationProxy(std::move(proxy));
  EXPECT_FALSE(renderer.DispatchKeyEvent("keyDown", "A", "", 0, false));
  EXPECT_TRUE(recording->events.empty());
  recording->supports_keys = true;
  EXPECT_TRUE(renderer.DispatchKeyEvent("keyDown", "A", "", 0, false));
  EXPECT_EQ(recording->events, std::vector<std::string>({"keyDown|A"}));

  // Legacy callbacks replace the default proxy and have no keyboard callback.
  renderer.SetEventSimulationCallbacks(
      nullptr, [](void*, int) {}, nullptr, nullptr);
  EXPECT_FALSE(renderer.DispatchKeyEvent("keyDown", "A", "", 0, false));
  renderer.SetTemplateRendererEventSimulationProxy(
      static_cast<lynx::pub::LynxEventSimulationProxy*>(nullptr));
  EXPECT_FALSE(renderer.DispatchKeyEvent("keyDown", "A", "", 0, false));
}

TEST_F(LynxViewTest, CreationFailsWithoutUIRenderer) {
  lynx::pub::LynxView::Builder builder;
  builder.SetEnableJSRuntime(false);
  lynx::embedder::TestLynxUIRenderer::SetCreationEnabled(false);
  using View = std::unique_ptr<lynx_view_t, decltype(&lynx_view_release)>;
  View view(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  lynx::embedder::TestLynxUIRenderer::SetCreationEnabled(true);
  EXPECT_EQ(view, nullptr);
}

TEST_F(LynxViewTest, InjectedRendererTakesPriorityAndBuilderCanBeReused) {
  lynx::pub::LynxView::Builder builder;
  builder.SetEnableJSRuntime(false);
  int created = 0;
  builder.Impl()->ui_renderer_context = &created;
  builder.Impl()->ui_renderer_creator = [](lynx_view_builder_t* raw)
      -> std::unique_ptr<lynx::embedder::LynxUIRenderer> {
    ++*static_cast<int*>(raw->ui_renderer_context);
    return std::make_unique<lynx::embedder::TestLynxUIRenderer>(raw);
  };
  lynx::embedder::TestLynxUIRenderer::SetCreationEnabled(false);
  using View = std::unique_ptr<lynx_view_t, decltype(&lynx_view_release)>;
  View first(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  View second(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  lynx::embedder::TestLynxUIRenderer::SetCreationEnabled(true);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(created, 2);
  EXPECT_NE(first->lynx_ui_renderer.get(), second->lynx_ui_renderer.get());
  EXPECT_EQ(first->lynx_ui_renderer->GetUIDelegate()->GetInstanceId(),
            first->lynx_template_renderer->GetInstanceId());
  EXPECT_EQ(second->lynx_ui_renderer->GetUIDelegate()->GetInstanceId(),
            second->lynx_template_renderer->GetInstanceId());
}

TEST_F(LynxViewTest, DeferredViewportSurvivesReloadUntilSized) {
  lynx::pub::LynxView::Builder builder;
  builder.SetScreenSize(320, 480, 2).SetEnableJSRuntime(false);
  builder.Impl()->has_initial_viewport = false;
  view_ = builder.Build();
  ASSERT_NE(view_->Impl(), nullptr);
  auto* view = view_->Impl();
  const auto& settings = view->lynx_template_renderer->GetSettings();
  EXPECT_FALSE(settings.has_viewport);
  view->lynx_view_clients->OnReloadTemplate("test://viewport", {}, nullptr);
  EXPECT_FALSE(settings.has_viewport);

  lynx_view_set_viewport(view, 160, 2, 240, 1);
  EXPECT_TRUE(settings.has_viewport);
  EXPECT_FLOAT_EQ(settings.viewport_size.cx, 160);
  EXPECT_EQ(settings.viewport_width_mode, 2);

  builder.SetFrame(0, 0, 100, 200);
  auto sized_view = builder.Build();
  ASSERT_NE(sized_view->Impl(), nullptr);
  const auto& sized = sized_view->Impl()->lynx_template_renderer->GetSettings();
  EXPECT_TRUE(sized.has_viewport);
  EXPECT_FLOAT_EQ(sized.viewport_size.cy, 200);
}

TEST_F(LynxViewTest, BuilderCopiesBytecodeAndEmbeddedModeForEachView) {
  lynx::pub::LynxView::Builder builder;
  builder.SetScreenSize(320, 480, 1).SetEnableJSRuntime(false);
  std::string url = "test://bytecode";
  lynx_view_builder_set_user_bytecode(builder.Impl(), true, url.c_str());
  lynx_view_builder_set_embedded_mode(builder.Impl(),
                                      lynx::tasm::EMBEDDED_MODE_BASE);
  url.clear();
  view_ = builder.Build();
  ASSERT_NE(view_->Impl(), nullptr);

  lynx_view_builder_set_user_bytecode(builder.Impl(), false, nullptr);
  lynx_view_builder_set_embedded_mode(builder.Impl(), lynx::tasm::UNSET);
  auto other = builder.Build();
  ASSERT_NE(other->Impl(), nullptr);
  const auto& cleared = other->Impl()->lynx_template_renderer->GetSettings();
  EXPECT_FALSE(cleared.enable_bytecode);
  EXPECT_TRUE(cleared.bytecode_source_url.empty());
  EXPECT_EQ(cleared.embedded_mode, lynx::tasm::UNSET);

  const auto& settings = view_->Impl()->lynx_template_renderer->GetSettings();
  EXPECT_TRUE(settings.enable_bytecode);
  EXPECT_EQ(settings.bytecode_source_url, "test://bytecode");
  EXPECT_EQ(settings.embedded_mode, lynx::tasm::EMBEDDED_MODE_BASE);
}

TEST_F(LynxViewTest, InjectedRendererFailureDoesNotFallBack) {
  lynx::pub::LynxView::Builder builder;
  builder.SetEnableJSRuntime(false);
  builder.Impl()->ui_renderer_creator = [](lynx_view_builder_t*) {
    return std::unique_ptr<lynx::embedder::LynxUIRenderer>();
  };
  using View = std::unique_ptr<lynx_view_t, decltype(&lynx_view_release)>;
  View view(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  EXPECT_EQ(view, nullptr);
  EXPECT_EQ(lynx_view_create(nullptr, nullptr), nullptr);
}

TEST_F(LynxViewTest, PreparePlatformOwnersBeforeDestroyingShellAndClients) {
  struct State {
    lynx_view_t* view = nullptr;
    bool prepared = false;
    bool destroyed = false;
  } state;
  class Renderer : public lynx::embedder::TestLynxUIRenderer {
   public:
    Renderer(lynx_view_builder_t* builder, State& state)
        : TestLynxUIRenderer(builder), state_(state) {}
    void PrepareForDestroy() override {
      EXPECT_NE(state_.view->lynx_template_renderer, nullptr);
      EXPECT_NE(state_.view->lynx_view_clients, nullptr);
      EXPECT_FALSE(state_.prepared);
      state_.prepared = true;
    }
    ~Renderer() override {
      EXPECT_TRUE(state_.prepared);
      EXPECT_EQ(state_.view->lynx_template_renderer, nullptr);
      EXPECT_EQ(state_.view->lynx_view_clients, nullptr);
      state_.destroyed = true;
    }

   private:
    State& state_;
  };
  lynx::pub::LynxView::Builder builder;
  builder.SetEnableJSRuntime(false);
  builder.Impl()->ui_renderer_context = &state;
  builder.Impl()->ui_renderer_creator = [](lynx_view_builder_t* raw)
      -> std::unique_ptr<lynx::embedder::LynxUIRenderer> {
    return std::make_unique<Renderer>(
        raw, *static_cast<State*>(raw->ui_renderer_context));
  };
  state.view = lynx_view_create(builder.Impl(), nullptr);
  ASSERT_NE(state.view, nullptr);
  lynx_view_release(state.view);
  EXPECT_TRUE(state.prepared);
  EXPECT_TRUE(state.destroyed);
}

TEST_F(LynxViewTest, SendGlobalEventReachesMTSWithAndWithoutRuntimeProxy) {
  class RecordingRuntimeProxy : public lynx::shell::LynxBTSRuntimeProxyImpl {
   public:
    RecordingRuntimeProxy() : LynxBTSRuntimeProxyImpl(nullptr) {}
    void CallJSFunction(std::string module_id, std::string method_id,
                        std::unique_ptr<lynx::pub::Value> params) override {
      EXPECT_EQ(module_id, "GlobalEventEmitter");
      EXPECT_EQ(method_id, "emit");
      arguments = lynx::pub::ValueUtils::ConvertValueToLepusValue(*params);
      ++call_count;
    }
    lynx::lepus::Value arguments;
    int call_count = 0;
  };
  class TestTemplateRenderer : public lynx::embedder::LynxTemplateRenderer {
   public:
    using LynxTemplateRenderer::LynxTemplateRenderer;
    auto GetEngineActor() { return shell_->GetEngineActor(); }
    void SetRuntimeProxy(
        const std::shared_ptr<RecordingRuntimeProxy>& runtime_proxy) {
      runtime_proxy_ = runtime_proxy;
    }
  };

  for (bool enable_runtime_proxy : {false, true}) {
    SCOPED_TRACE(enable_runtime_proxy);
    lynx::pub::LynxView::Builder builder;
    lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
    lynx::embedder::LynxTemplateRenderer::Settings settings;
    settings.screen_size = {320, 480};
    settings.viewport_size = {320, 480};
    settings.enable_js = false;
    TestTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                  nullptr, nullptr);
    renderer.Initialize();
    auto runtime_proxy = std::make_shared<RecordingRuntimeProxy>();
    if (enable_runtime_proxy) {
      renderer.SetRuntimeProxy(runtime_proxy);
    }
    auto engine_actor = renderer.GetEngineActor();
    int event_count = 0;
    lynx::lepus::Value received_args;
    engine_actor->ActSync([&](auto& engine) {
      auto* proxy = engine->GetTasm()->GetContextProxy(
          lynx::runtime::ContextProxy::Type::kNative);
      proxy->AddEventListener(
          "view-event", std::make_shared<lynx::event::ClosureEventListener>(
                            [&](lynx::lepus::Value args) {
                              ++event_count;
                              received_args =
                                  lynx::lepus::Value::ShallowCopy(args);
                            }));
    });
    auto params = lynx::lepus::CArray::Create();
    params->emplace_back("payload");
    params->emplace_back(42);
    renderer.SendGlobalEvent("view-event",
                             lynx::lepus::Value(std::move(params)));
    engine_actor->ActSync([](auto&) {});
    EXPECT_EQ(event_count, 1);
    EXPECT_EQ(received_args.GetProperty(0), lynx::lepus::Value("view-event"));
    auto received_params = received_args.GetProperty(1);
    ASSERT_TRUE(received_params.IsArray());
    ASSERT_EQ(received_params.GetLength(), 2U);
    EXPECT_EQ(received_params.GetProperty(0), lynx::lepus::Value("payload"));
    EXPECT_EQ(received_params.GetProperty(1), lynx::lepus::Value(42));
    EXPECT_EQ(runtime_proxy->call_count, enable_runtime_proxy ? 1 : 0);
    if (enable_runtime_proxy) {
      EXPECT_EQ(runtime_proxy->arguments, received_args);
    }
  }
}

TEST_F(LynxViewTest, AttachesPrefetchedRuntimeOnlyToInitialShell) {
  lynx::pub::LynxView::Builder builder;
  auto group =
      std::make_shared<lynx::pub::LynxGroup>("prewarm", LYNX_SINGLE_GROUP);
  group->SetEnableJSGroupThread(true);
  group->SetJSGroupThreadName("prefetch-thread");
  EXPECT_EQ(group->GetJSGroupThreadName(), "prefetch-thread");
  group->SetPreloadJSPaths({"test://preload.js"});
  builder.SetLynxGroup(group)
      .SetScreenSize(320, 480, 1)
      .SetFrame(0, 0, 320, 480);
  lynx_view_builder_set_custom_vsync_monitor(
      builder.Impl(),
      lynx_vsync_monitor_create_with_finalizer(nullptr, nullptr));
  auto* fetcher = lynx_generic_resource_fetcher_create(nullptr);
  lynx_generic_resource_fetcher_bind_fetch_resource(
      fetcher, [](auto*, auto* request, auto* response) {
        std::string source =
            std::string(lynx_resource_request_get_url(request)) ==
                    "test://preload.js"
                ? "globalThis.__preload_reset_test = 42;"
                : "void 0;";
        lynx_resource_response_set_data(
            response, reinterpret_cast<uint8_t*>(source.data()), source.size(),
            nullptr, nullptr);
        lynx_resource_response_callback(response);
        lynx_resource_response_release(response);
        lynx_resource_request_release(request);
      });
  using Runtime = std::unique_ptr<lynx_background_runtime_t,
                                  decltype(&lynx_background_runtime_release)>;
  Runtime runtime(lynx_background_runtime_create(group->Impl(), fetcher,
                                                 nullptr, false, nullptr),
                  lynx_background_runtime_release);
  lynx_generic_resource_fetcher_release(fetcher);
  ASSERT_NE(runtime, nullptr);
  auto actor = runtime->standalone->GetRuntimeActor();
  EXPECT_EQ(actor->GetRunner(),
            lynx::base::TaskRunnerManufactor::GetJSRunner("prefetch-thread"));
  auto id = runtime->standalone->GetRuntimeId();
  actor->ActSync([](auto& bts) {
    EXPECT_EQ(bts->GetDelegate()->CreatePropBundle(), nullptr);
    auto* rt = bts->GetJSRuntimeWeak().Lock();
    ASSERT_NE(rt, nullptr);
    lynx::runtime::js::Scope scope(*rt);
    auto marker = rt->global().getProperty(*rt, "__preload_reset_test");
    ASSERT_TRUE(marker && marker->isNumber());
    EXPECT_EQ(marker->getNumber(), 42);
  });
  lynx::pub::LynxView::Builder other;
  other.SetLynxGroup(group);
  lynx_view_builder_set_background_runtime(other.Impl(), runtime.get());
  lynx_view_builder_set_background_runtime(builder.Impl(), runtime.get());
  runtime.reset();
  builder.SetEnableJSRuntime(false);
  EXPECT_EQ(lynx_view_create(builder.Impl(), nullptr), nullptr);
  builder.SetEnableJSRuntime(true);
  using View = std::unique_ptr<lynx_view_t, decltype(&lynx_view_release)>;
  View view(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  ASSERT_NE(view, nullptr);
  EXPECT_EQ(lynx_view_create(other.Impl(), nullptr), nullptr);
  lynx_view_builder_set_background_runtime(other.Impl(), nullptr);
  EXPECT_EQ(view->lynx_template_renderer->GetInstanceId(), id);
  actor->ActSync([](auto& bts) {
    EXPECT_NE(bts->GetDelegate()->CreatePropBundle(), nullptr);
  });
  view->lynx_template_renderer->Reset();
  EXPECT_NE(view->lynx_template_renderer->GetInstanceId(), id);
  View next(lynx_view_create(builder.Impl(), nullptr), lynx_view_release);
  ASSERT_NE(next, nullptr);
  EXPECT_NE(next->lynx_template_renderer->GetInstanceId(), id);
}

TEST_F(LynxViewTest, ResetRecreatesPlatformPerformanceController) {
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  InspectableTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.enable_js = false;
  InspectableTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                       nullptr, nullptr);
  renderer.Initialize();
  ASSERT_NE(
      renderer.shell()->GetPerfControllerActor()->Impl()->GetPlatformImpl(),
      nullptr);

  renderer.Reset();
  EXPECT_NE(
      renderer.shell()->GetPerfControllerActor()->Impl()->GetPlatformImpl(),
      nullptr);
}

TEST_F(LynxViewTest, ResetPreservesEmbeddedMode) {
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  InspectableTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.enable_js = false;
  settings.embedded_mode = lynx::tasm::EMBEDDED_MODE_ALL;
  InspectableTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                       nullptr, nullptr);
  renderer.Initialize();
  EXPECT_EQ(renderer.shell()->GetPageOptions().GetEmbeddedMode(),
            lynx::tasm::EMBEDDED_MODE_ALL);
  renderer.Reset();
  EXPECT_EQ(renderer.shell()->GetPageOptions().GetEmbeddedMode(),
            lynx::tasm::EMBEDDED_MODE_ALL);
}

TEST_F(LynxViewTest, BindsNativePaintingRefToEachEngine) {
  struct NativeRef : lynx::tasm::NativePaintingCtxPlatformRef {
    NativeRef() : NativePaintingCtxPlatformRef(nullptr) {}
    using NativePaintingCtxPlatformRef::engine_actor_;
  };
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  InspectableTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.device_pixel_ratio = 3.f;
  settings.enable_js = false;
  settings.embedded_mode = lynx::tasm::EMBEDDED_MODE_ALL;
  InspectableTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                       nullptr, nullptr);
  auto ref = std::make_shared<NativeRef>();
  ui_renderer.painting_state()->platform_ref = ref;
  renderer.Initialize();
  EXPECT_EQ(ref->engine_actor_, renderer.shell()->GetEngineActor());
  EXPECT_FLOAT_EQ(ref->GetEventTargetHelper()->GetPhysicalPixelsPerLayoutUnit(),
                  3.f);

  auto next_ref = std::make_shared<NativeRef>();
  ui_renderer.painting_state()->platform_ref = next_ref;
  renderer.Reset();
  EXPECT_EQ(next_ref->engine_actor_, renderer.shell()->GetEngineActor());
  EXPECT_NE(next_ref->engine_actor_, ref->engine_actor_);
}

TEST_F(LynxViewTest, ResetReevaluatesPreloadScripts) {
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  InspectableTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.preload_js_paths = {"test://preload.js"};
  settings.use_quickjs = true;
  settings.resource_loader = std::make_shared<PreloadTestResourceLoader>();
  settings.vsync_monitor_platform_impl = std::make_shared<IdleVSyncSource>();
  {
    InspectableTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                         nullptr, nullptr);
    auto expect_preload = [&renderer](const char* phase) {
      auto actor = renderer.shell()->GetRuntimeActor();
      ASSERT_NE(actor, nullptr) << phase;
      actor->ActSync([phase](auto& bts) {
        SCOPED_TRACE(phase);
        auto* runtime = bts->GetJSRuntimeWeak().Lock();
        ASSERT_NE(runtime, nullptr);
        lynx::runtime::js::Scope scope(*runtime);
        auto marker =
            runtime->global().getProperty(*runtime, "__preload_reset_test");
        ASSERT_TRUE(marker && marker->isNumber());
        EXPECT_EQ(marker->getNumber(), 42);
      });
    };
    renderer.Initialize();
    expect_preload("initial runtime");
    renderer.Reset(true);
    expect_preload("reset runtime");
  }
  lynx::base::TaskRunnerManufactor::GetJSRunner("")->PostSyncTask([] {});
}

TEST_F(LynxViewTest, DisabledJSInitializesMTSWithoutBTS) {
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  InspectableTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.enable_js = false;
  int native_manager_count = 0;
  settings.native_module_manager_creator = [&]() {
    ++native_manager_count;
    return std::make_unique<lynx::pub::LynxNativeModuleManager>();
  };
  InspectableTemplateRenderer renderer(settings, ui_renderer.GetUIDelegate(),
                                       nullptr, nullptr);

  for (int reset_count = 1; reset_count <= 2; ++reset_count) {
    if (reset_count == 1) {
      renderer.Initialize();
    } else {
      renderer.Reset();
    }
    EXPECT_EQ(native_manager_count, reset_count);
    EXPECT_EQ(renderer.GetModuleManager(), nullptr);
    EXPECT_EQ(renderer.GetRuntimeProxy(), nullptr);
  }
}

TEST_F(LynxViewTest, PerformanceEntryIsIndependentOfEventReporter) {
  using lynx::lepus::Value;
  class LegacyClient : public lynx::embedder::TemplateRendererClient {
   public:
    void OnPerformanceEvent(const Value& report) override {
      reports.push_back(report);
    }
    std::vector<Value> reports;
  } legacy;
  BuildView();
  auto* view = view_->Impl();
  auto* renderer = view->lynx_template_renderer.get();
  renderer->AddClient(&legacy);
  std::vector<Value> entries;
  auto* client = lynx_view_client_create(&entries);
  lynx_view_add_client(view, client);
  lynx_view_client_bind_on_performance_event(
      client, [](lynx_view_client_t* client, const lynx_value* entry) {
        EXPECT_TRUE(
            lynx::base::UIThread::GetRunner()->RunsTasksOnCurrentThread());
        static_cast<std::vector<Value>*>(lynx_view_client_get_user_data(client))
            ->emplace_back(nullptr, *entry);
      });
  auto weak_flag =
      std::make_shared<lynx::embedder::LynxTemplateRenderer::WeakFlag>(
          renderer);
  lynx::embedder::PerformanceControllerImpl controller(weak_flag);
  auto report_runner =
      lynx::tasm::performance::PerformanceController::GetTaskRunner();
  Value service_report;
  auto id = renderer->GetInstanceId();
  report_runner->PostSyncTask([&] {
    auto* center = lynx_service_get_center_instance();
    ASSERT_EQ(lynx_service_get_service(center, kServiceTypeEventReporter),
              nullptr);
    auto& info = lynx::embedder::GenericInfoStorage::Instance();
    info.UpdateGenericInfo("host", "test", id);
    auto send = [&] {
      std::unique_ptr<lynx::pub::Value> entry =
          std::make_unique<lynx::pub::ValueImplLepus>(
              lynx::lepus::Dictionary::Create());
      entry->PushInt32ToMap("instanceId", id);
      controller.OnPerformanceEvent(entry);
      EXPECT_EQ(entry->GetValueForKey("host")->str(), "test");
    };
    send();

    auto* service = lynx_event_reporter_service_create(&service_report);
    lynx_event_reporter_service_bind_performance_report_func(
        service, [](auto* service, const lynx_value& report) {
          *static_cast<Value*>(lynx_event_reporter_service_get_user_data(
              service)) = Value(nullptr, report);
        });
    lynx_service_register_service(center, kServiceTypeEventReporter, service);
    send();
    lynx_service_unregister_service(center, kServiceTypeEventReporter, service);
    lynx_event_reporter_service_release(service);
    info.RemoveGenericInfo("host", id);
  });
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  lynx_view_remove_client(view, client);
  lynx_view_client_release(client);
  renderer->RemoveClient(&legacy);
  ASSERT_EQ(entries.size(), 2U);
  for (const auto& entry : entries) {
    EXPECT_EQ(entry.GetProperty("instanceId"), Value(id));
    EXPECT_FALSE(entry.Contains("host"));
  }
  ASSERT_EQ(legacy.reports.size(), 1U);
  EXPECT_EQ(legacy.reports.front().GetProperty("host"), Value("test"));
  EXPECT_EQ(service_report, legacy.reports.front());
}

TEST_F(LynxViewTest, GlobalEventValuePreservesCallerOwnership) {
  lynx::pub::LynxView::Builder builder;
  view_ = builder.SetEnableJSRuntime(false).Build();
  ASSERT_NE(view_, nullptr);
  ASSERT_NE(view_->Impl(), nullptr);
  const std::string text("text\0value", 10);
  auto object = lynx::lepus::Dictionary::Create();
  object->SetValue("text", lynx::lepus::Value(text));
  auto arguments = lynx::lepus::CArray::Create();
  arguments->emplace_back(object);
  arguments->emplace_back();
  arguments->emplace_back(std::numeric_limits<int64_t>::max());
  lynx::lepus::Value value(arguments);
  const auto references = arguments->SubtleRefCountForDebug();

  EXPECT_EQ(lynx_view_send_global_event_with_value(view_->Impl(), "event",
                                                   value.value()),
            1);
  EXPECT_EQ(arguments->SubtleRefCountForDebug(), references);
  ASSERT_EQ(arguments->size(), 3u);
  EXPECT_EQ(
      arguments->get(0).GetProperty(lynx::base::String("text")).StdString(),
      text);
  EXPECT_TRUE(arguments->get(1).IsNil());
  EXPECT_EQ(arguments->get(2).Int64(), std::numeric_limits<int64_t>::max());
}

TEST_F(LynxViewTest, GlobalEventValueValidatesArgumentsAndAcceptsEmptyArray) {
  lynx::pub::LynxView::Builder builder;
  view_ = builder.SetEnableJSRuntime(false).Build();
  ASSERT_NE(view_, nullptr);
  ASSERT_NE(view_->Impl(), nullptr);
  lynx::lepus::Value arguments(lynx::lepus::CArray::Create());
  EXPECT_EQ(lynx_view_send_global_event_with_value(view_->Impl(), "event",
                                                   arguments.value()),
            1);
  EXPECT_EQ(lynx_view_send_global_event_with_value(nullptr, "event",
                                                   arguments.value()),
            0);
  EXPECT_EQ(lynx_view_send_global_event_with_value(view_->Impl(), nullptr,
                                                   arguments.value()),
            0);
  lynx::lepus::Value object(lynx::lepus::Dictionary::Create());
  EXPECT_EQ(lynx_view_send_global_event_with_value(view_->Impl(), "event",
                                                   object.value()),
            0);
  lynx_value invalid{};
  invalid.type = lynx_value_extended;
  EXPECT_EQ(
      lynx_view_send_global_event_with_value(view_->Impl(), "event", invalid),
      0);
  invalid.type = lynx_value_array;
  EXPECT_EQ(
      lynx_view_send_global_event_with_value(view_->Impl(), "event", invalid),
      0);
}

TEST_F(LynxViewTest, RecordsExtraTimingByKey) {
  BuildView();
  auto* view = view_->Impl();
  auto extra = [&] {
    return view->lynx_template_renderer->GetAllTimingInfo().GetProperty(
        "extra_timing");
  };
  int64_t timestamp_ms = 1700000000000;
  lynx_view_set_extra_timing(
      view, std::numeric_limits<lynx_extra_timing_key_t>::max(), timestamp_ms);
  lynx_view_set_extra_timing(view, kLynxExtraTimingOpenTime, 0);
  lynx_view_set_extra_timing(view, kLynxExtraTimingPrepareTemplateEnd, -1);
  EXPECT_EQ(extra().GetLength(), 0);

  const std::pair<lynx_extra_timing_key_t, const char*> marks[] = {
      {kLynxExtraTimingOpenTime, "open_time"},
      {kLynxExtraTimingContainerInitStart, "container_init_start"},
      {kLynxExtraTimingContainerInitEnd, "container_init_end"},
      {kLynxExtraTimingPrepareTemplateStart, "prepare_template_start"},
      {kLynxExtraTimingPrepareTemplateEnd, "prepare_template_end"},
  };
  for (const auto& [key, name] : marks) {
    lynx_view_set_extra_timing(view, key, ++timestamp_ms);
    EXPECT_EQ(extra().GetProperty(name).Number(), timestamp_ms) << name;
  }
}

TEST_F(LynxViewTest, FontScaleV2UpdatesEngineAndPreservesLegacyBehavior) {
  lynx::pub::LynxView::Builder builder;
  lynx::embedder::TestLynxUIRenderer ui_renderer(builder.Impl());
  lynx::embedder::LynxTemplateRenderer::Settings settings;
  settings.screen_size = {320, 480};
  settings.viewport_size = {320, 480};
  settings.enable_js = false;
  auto renderer = std::make_unique<InspectableTemplateRenderer>(
      settings, ui_renderer.GetUIDelegate(), nullptr, nullptr);
  renderer->Initialize();
  auto engine_actor = renderer->shell()->GetEngineActor();
  lynx_view_t view;
  view.lynx_template_renderer = std::move(renderer);
  auto expect_scale = [&](float expected) {
    engine_actor->ActSync([expected](auto& engine) {
      auto& manager = engine->GetTasm()->page_proxy()->element_manager();
      ASSERT_NE(manager, nullptr);
      EXPECT_FLOAT_EQ(manager->GetLynxEnvConfig().FontScale(), expected);
    });
  };

  float scale = 1.5f;
  lynx_view_set_font_scale_v2(&view, scale);
  scale = 2.f;
  expect_scale(1.5f);
  lynx_view_set_font_scale(&view, scale);
  expect_scale(2.f);
  lynx_view_set_font_scale_v2(&view, 0.75f);
  expect_scale(0.75f);
}

TEST_F(LynxViewTest, CustomVSyncSurvivesBuilderReplacementAndViewSharing) {
  struct State {
    int requests = 0;
    int finalized = 0;
  } first, replacement;
  auto create = [](State* state) {
    auto* monitor = lynx_vsync_monitor_create_with_finalizer(
        state,
        [](auto*, void* data) { ++static_cast<State*>(data)->finalized; });
    lynx_vsync_monitor_bind_request_vsync_func(
        monitor, [](auto* monitor, auto callback, void* context) {
          auto* state =
              static_cast<State*>(lynx_vsync_monitor_get_user_data(monitor));
          ++state->requests;
          callback(context, 10, 20);
        });
    return monitor;
  };
  using View = std::unique_ptr<lynx_view_t, decltype(&lynx_view_release)>;
  View view(nullptr, lynx_view_release);
  View second_view(nullptr, lynx_view_release);
  View replacement_view(nullptr, lynx_view_release);
  {
    lynx::pub::LynxView::Builder builder;
    builder.SetEnableJSRuntime(false);
    lynx_view_builder_set_custom_vsync_monitor(builder.Impl(), create(&first));
    // Use the regular test renderer without configuring a windowless renderer.
    view.reset(lynx_view_create(builder.Impl(), nullptr));
    ASSERT_NE(view, nullptr);
    second_view.reset(lynx_view_create(builder.Impl(), nullptr));
    ASSERT_NE(second_view, nullptr);
    lynx_view_builder_set_custom_vsync_monitor(builder.Impl(),
                                               create(&replacement));
    replacement_view.reset(lynx_view_create(builder.Impl(), nullptr));
    ASSERT_NE(replacement_view, nullptr);
    lynx_view_builder_set_custom_vsync_monitor(builder.Impl(), nullptr);
  }
  EXPECT_EQ(first.finalized, 0);
  EXPECT_EQ(replacement.finalized, 0);
  int signals = 0;
  {
    auto source =
        view->lynx_template_renderer->GetSettings().vsync_monitor_platform_impl;
    auto second_source = second_view->lynx_template_renderer->GetSettings()
                             .vsync_monitor_platform_impl;
    auto replacement_source =
        replacement_view->lynx_template_renderer->GetSettings()
            .vsync_monitor_platform_impl;
    ASSERT_NE(source, nullptr);
    ASSERT_EQ(source, second_source);
    ASSERT_NE(source, replacement_source);
    ASSERT_NE(replacement_source, nullptr);
    for (const auto& monitor : {source, second_source, replacement_source}) {
      monitor->RequestVSync([&](int64_t start, int64_t target) {
        EXPECT_EQ(start, 10);
        EXPECT_EQ(target, 20);
        ++signals;
      });
    }
  }
  EXPECT_EQ(first.requests, 2);
  EXPECT_EQ(replacement.requests, 1);
  EXPECT_EQ(signals, 3);
  view.reset();
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(first.finalized, 0);
  second_view.reset();
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(first.finalized, 1);
  EXPECT_EQ(replacement.finalized, 0);
  replacement_view.reset();
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(replacement.finalized, 1);
}

std::vector<uint8_t> EncodeTestTemplate() {
  // Encode with the current build's codec instead of storing a binary fixture.
  Json::Value input;
  auto& options = input["compilerOptions"];
  options["enableFiberArch"] = true;
  options["targetSdkVersion"] = "2.8";
  options["bundleModuleMode"] = "ReturnByFunction";
  options["useLepusNG"] = true;
  input["sourceContent"]["dsl"] = "tt";
  input["sourceContent"]["appType"] = "card";
  input["sourceContent"]["config"] = Json::Value(Json::objectValue);
  input["css"]["cssMap"]["0"] = Json::Value(Json::arrayValue);
  input["css"]["cssSource"]["0"] = "index.css";
  input["manifest"] = Json::Value(Json::objectValue);
  input["lepusCode"]["root"] = R"(
    let page;
    let child;
    function processData(data) { return data; }
    function renderPage() {
      page = __CreatePage("0", 0);
      child = __CreateView(0);
      __SetInlineStyles(child, "width: 100px; height: 40px; background-color: red;");
      __AppendElement(page, child);
      __FlushElementTree(page);
    }
    function updatePage(data, options) {
      if (options.resetPageData && data.replacement === 1) {
        __SetInlineStyles(child, "width: 125px; height: 40px;");
        __FlushElementTree(page);
      }
    }
    function removeComponents() {}
    function updateGlobalProps() {}
  )";
  auto encoded = lynx::tasm::encode(Json::FastWriter().write(input));
  EXPECT_EQ(encoded.status, 0) << encoded.error_msg;
  return std::move(encoded.buffer);
}

TEST_F(LynxViewTest, LoadsBundleAndRendersFirstScreen) {
  auto binary = EncodeTestTemplate();
  ASSERT_FALSE(binary.empty());
  auto bundle = std::make_shared<lynx::pub::LynxTemplateBundle>(binary.data(),
                                                                binary.size());
  ASSERT_TRUE(bundle->IsValid()) << bundle->GetErrorMessage();

  lynx::pub::LynxView::Builder builder;
  // Exercise the main-thread rendering path without a background JS runtime.
  view_ = builder.SetScreenSize(320, 480, 1)
              .SetFrame(0, 0, 320, 480)
              .SetEnableJSRuntime(false)
              .Build();
  ASSERT_NE(view_, nullptr);
  ASSERT_NE(view_->Impl(), nullptr);
  auto client = std::make_shared<RecordingViewClient>();
  view_->AddClient(client);

  auto meta = std::make_shared<lynx::pub::LynxLoadMeta>();
  meta->SetUrl("test://lynx-view/basic");
  meta->SetTemplateBundle(bundle);
  meta->SetGlobalProps(
      std::make_shared<lynx::pub::LynxTemplateData>(R"({"previous":true})"));
  view_->LoadTemplate(meta);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();

  EXPECT_TRUE(client->errors.empty())
      << (client->errors.empty() ? "" : client->errors.front());
  EXPECT_EQ(client->events, (std::vector<std::string>{"start", "loaded"}));
  EXPECT_EQ(client->first_screen_count, 1);
  EXPECT_EQ(client->loaded_url, "test://lynx-view/basic");
  // Inspect the node tree and layout emitted by the real rendering engine.
  auto* renderer = static_cast<lynx::embedder::TestLynxUIRenderer*>(
      view_->Impl()->lynx_ui_renderer.get());
  auto painting = renderer->painting_state();
  ASSERT_EQ(painting->nodes.size(), 2u);
  int page_id = -1;
  int child_id = -1;
  for (const auto& entry : painting->nodes) {
    if (entry.second.tag == "page") page_id = entry.first;
    if (entry.second.tag == "view") child_id = entry.first;
  }
  ASSERT_NE(page_id, -1);
  ASSERT_NE(child_id, -1);
  EXPECT_FLOAT_EQ(painting->nodes.at(page_id).width, 320);
  EXPECT_FLOAT_EQ(painting->nodes.at(page_id).height, 480);
  EXPECT_EQ(painting->nodes.at(child_id).parent, page_id);
  EXPECT_FLOAT_EQ(painting->nodes.at(child_id).width, 100);
  EXPECT_FLOAT_EQ(painting->nodes.at(child_id).height, 40);

  auto replacement =
      std::make_shared<lynx::pub::LynxTemplateData>(R"({"replacement":1})");
  view_->ResetData(replacement);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_FLOAT_EQ(painting->nodes.at(child_id).width, 125);

  auto* view = view_->Impl();
  auto props = std::make_shared<lynx::pub::LynxTemplateData>(
      R"({"retained":true,"theme":{"color":"red","fontSize":14}})");
  view_->ReloadTemplate(replacement, props);
  view_->ReloadTemplate(replacement, nullptr);
  lynx_value null_value{};
  null_value.type = lynx_value_null;
  auto* null_props = lynx_template_data_create_from_value(null_value);
  ASSERT_NE(null_props, nullptr);
  lynx_view_reload_template(view, replacement->Impl(), null_props);
  lynx_template_data_release(null_props);

  auto update = std::make_shared<lynx::pub::LynxUpdateMeta>();
  update->SetGlobalProps(std::make_shared<lynx::pub::LynxTemplateData>(
      R"({"updated":true,"theme":{"color":"blue"}})"));
  view_->UpdateData(update);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  const auto cached_props = view->global_props->GetValue();
  EXPECT_TRUE(cached_props.GetProperty(lynx::base::String("retained")).Bool());
  EXPECT_TRUE(cached_props.GetProperty(lynx::base::String("updated")).Bool());
  EXPECT_FALSE(cached_props.Contains(lynx::base::String("previous")));
  const auto theme = cached_props.GetProperty(lynx::base::String("theme"));
  ASSERT_TRUE(theme.IsTable());
  EXPECT_EQ(theme.GetProperty(lynx::base::String("color")).StdString(), "blue");
  EXPECT_FALSE(theme.Contains(lynx::base::String("fontSize")));

  view_->ReloadTemplate(replacement,
                        std::make_shared<lynx::pub::LynxTemplateData>("{}"));
  const auto& empty_props = view->global_props->GetValue();
  EXPECT_TRUE(empty_props.IsTable());
  EXPECT_EQ(empty_props.GetLength(), 0);

  lynx_view_update_screen_metrics_v2(view, 360, 640, 2);
  lynx_view_set_viewport(view, 240, 2, 400, 0);
  view->lynx_view_clients->OnReloadTemplate(meta->GetUrl(), binary, nullptr);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  const auto& settings = view->lynx_template_renderer->GetSettings();
  EXPECT_FLOAT_EQ(settings.screen_size.cx, 360);
  EXPECT_FLOAT_EQ(settings.screen_size.cy, 640);
  EXPECT_FLOAT_EQ(settings.device_pixel_ratio, 2);
  EXPECT_FLOAT_EQ(settings.viewport_size.cx, 240);
  EXPECT_FLOAT_EQ(settings.viewport_size.cy, 400);
  EXPECT_EQ(settings.viewport_width_mode, 2);
  EXPECT_EQ(settings.viewport_height_mode, 0);

  EXPECT_TRUE(client->errors.empty())
      << (client->errors.empty() ? "" : client->errors.front());
}

TEST_F(LynxViewTest, PageStartV2DistinguishesSameUrlLoadAndReload) {
  BuildView();
  auto legacy = std::make_shared<RecordingViewClient>();
  view_->AddClient(legacy);
  using Starts = std::vector<std::pair<std::string, int>>;
  Starts starts;
  auto* client = lynx_view_client_create(&starts);
  lynx_view_client_bind_on_page_start(
      client, [](lynx_view_client_t*, const char*) {
        ADD_FAILURE() << "A client with V2 bound must not receive V1";
      });
  lynx_view_client_bind_on_page_start_v2(
      client, [](lynx_view_client_t* client, const char* url, int origin) {
        static_cast<Starts*>(lynx_view_client_get_user_data(client))
            ->emplace_back(url, origin);
      });
  lynx_view_add_client(view_->Impl(), client);

  const char* url = "test://same";
  auto meta = std::make_shared<lynx::pub::LynxLoadMeta>();
  meta->SetUrl(url);
  auto binary = EncodeTestTemplate();
  meta->SetBinaryData(binary);
  view_->LoadTemplate(meta);
  view_->ReloadTemplate(std::make_shared<lynx::pub::LynxTemplateData>("{}"),
                        nullptr);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(starts, (Starts{{url, 1}, {url, 2}}));
  EXPECT_EQ(std::count(legacy->events.begin(), legacy->events.end(), "start"),
            1);

  legacy->events.clear();
  starts.clear();
  view_->Impl()->lynx_template_renderer->ReloadTemplate(url, binary, nullptr);
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(starts, (Starts{{url, 1}}));
  EXPECT_EQ(std::count(legacy->events.begin(), legacy->events.end(), "start"),
            1);

  lynx_view_remove_client(view_->Impl(), client);
  lynx_view_client_release(client);
}

TEST_F(LynxViewTest, FrameResourceUsesTemplateRequestType) {
  PendingTemplateFetch pending;
  BuildView(&pending);
  auto resource_loader =
      view_->Impl()->lynx_template_renderer->GetSettings().resource_loader;
  ASSERT_NE(resource_loader, nullptr);
  bool completed = false;
  resource_loader->LoadResource(
      {.url = "test://frame", .type = lynx::pub::LynxResourceType::kFrame},
      [&completed](lynx::pub::LynxResourceResponse& response) {
        completed = true;
        EXPECT_EQ(response.err_code, 0);
      });
  EXPECT_FALSE(completed);
  ASSERT_NE(pending.request, nullptr);
  EXPECT_EQ(lynx_resource_request_get_type(pending.request),
            kLynxResourceTypeTemplate);
  lynx_resource_response_set_code(pending.response, 0);
  pending.Complete();
  EXPECT_TRUE(completed);
}

TEST_F(LynxViewTest, UrlFailureReportsOriginalErrorWithoutPageStart) {
  PendingTemplateFetch pending;
  BuildView(&pending);
  auto client = std::make_shared<RecordingViewClient>();
  view_->AddClient(client);
  std::pair<int32_t, std::string> error;
  auto* structured_client = lynx_view_client_create(&error);
  lynx_view_client_bind_on_received_error_v2(
      structured_client,
      [](lynx_view_client_t* client, const lynx_error_t* fields) {
        ASSERT_NE(fields, nullptr);
        ASSERT_GE(fields->struct_size, sizeof(lynx_error_t));
        auto* error = static_cast<std::pair<int32_t, std::string>*>(
            lynx_view_client_get_user_data(client));
        error->first = fields->error_code;
        error->second.assign(fields->root_cause, fields->cause_size);
      });
  lynx_view_add_client(view_->Impl(), structured_client);
  LoadUrl();
  ExpectReportedUrl(view_->Impl()->lynx_template_renderer->GetInstanceId(),
                    "test://template");
  EXPECT_TRUE(client->events.empty());
  ASSERT_NE(pending.response, nullptr);
  EXPECT_EQ(lynx_resource_request_get_type(pending.request),
            kLynxResourceTypeTemplate);
  std::thread worker([&] {
    lynx_resource_response_set_code(pending.response, -42);
    lynx_resource_response_set_error_message(pending.response,
                                             "network failed");
    pending.Complete();
  });
  worker.join();
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(client->events, (std::vector<std::string>{"error"}));
  ASSERT_EQ(client->errors.size(), 1u);
  EXPECT_EQ(client->errors[0],
            "-42: Failed to load template test://template: network failed");
  EXPECT_EQ(client->first_screen_count, 0);
  EXPECT_EQ(error.first, -42);
  EXPECT_EQ(error.second, "network failed");
  lynx_view_remove_client(view_->Impl(), structured_client);
  lynx_view_client_release(structured_client);
}

TEST_F(LynxViewTest, EmptyUrlResourceReportsErrorOnce) {
  PendingTemplateFetch pending;
  BuildView(&pending);
  auto client = std::make_shared<RecordingViewClient>();
  view_->AddClient(client);
  LoadUrl();
  ASSERT_NE(pending.response, nullptr);
  lynx_resource_response_set_code(pending.response, 0);
  pending.Complete();
  EXPECT_EQ(client->events, (std::vector<std::string>{"error"}));
  ASSERT_EQ(client->errors.size(), 1u);
  EXPECT_NE(client->errors[0].find("empty resource"), std::string::npos);
}

TEST_F(LynxViewTest, UrlWithoutFetcherReportsErrorOnce) {
  BuildView();
  auto client = std::make_shared<RecordingViewClient>();
  view_->AddClient(client);
  LoadUrl();
  EXPECT_EQ(client->events, (std::vector<std::string>{"error"}));
  ASSERT_EQ(client->errors.size(), 1u);
  EXPECT_NE(client->errors[0].find("unimplemented"), std::string::npos);
  ExpectReportedUrl(view_->Impl()->lynx_template_renderer->GetInstanceId(),
                    "test://template");
}

TEST_F(LynxViewTest, UrlSuccessStartsOnceForBinaryAndBundle) {
  auto binary = EncodeTestTemplate();
  ASSERT_FALSE(binary.empty());
  auto bundle = std::make_shared<lynx::pub::LynxTemplateBundle>(binary.data(),
                                                                binary.size());
  ASSERT_TRUE(bundle->IsValid());
  for (bool use_bundle : {false, true}) {
    SCOPED_TRACE(use_bundle);
    PendingTemplateFetch pending;
    BuildView(&pending);
    auto client = std::make_shared<RecordingViewClient>();
    view_->AddClient(client);
    LoadUrl();
    EXPECT_TRUE(client->events.empty());
    ASSERT_NE(pending.response, nullptr);
    lynx_resource_response_set_code(pending.response, 0);
    if (use_bundle) {
      lynx_resource_response_set_template_bundle(pending.response,
                                                 bundle->Impl());
    } else {
      lynx_resource_response_set_data(pending.response, binary.data(),
                                      binary.size(), nullptr, nullptr);
    }
    pending.Complete();
    lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
    EXPECT_EQ(client->events, (std::vector<std::string>{"start", "loaded"}));
    EXPECT_EQ(client->first_screen_count, 1);
    EXPECT_TRUE(client->errors.empty());
    view_.reset();
    lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  }
}

TEST_F(LynxViewTest, ReleasedViewIgnoresLateUrlFailure) {
  PendingTemplateFetch pending;
  BuildView(&pending);
  auto client = std::make_shared<RecordingViewClient>();
  view_->AddClient(client);
  LoadUrl();
  ASSERT_NE(pending.response, nullptr);
  view_.reset();
  lynx_resource_response_set_code(pending.response, -42);
  lynx_resource_response_set_error_message(pending.response, "late failure");
  pending.Complete();
  lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_TRUE(client->events.empty());
  EXPECT_TRUE(client->errors.empty());
}

}  // namespace

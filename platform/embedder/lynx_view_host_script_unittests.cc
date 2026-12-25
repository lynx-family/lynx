// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "core/shell/host_script/runtime/platform/embedder/process_runtime_embedder.h"
#include "core/template_bundle/template_codec/binary_encoder/encoder.h"
#include "platform/embedder/lynx_devtool/devtool_env_embedder.h"
#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_host_script.h"
#include "platform/embedder/lynx_view_priv.h"
#include "platform/embedder/public/lynx_env.h"
#include "platform/embedder/public/lynx_view.h"
#include "platform/embedder/resource/lynx_resource_loader_embedder.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/json.h"

namespace {

using Domain = lynx::shell::ProcessRuntime::Domain;
using Result = lynx::shell::ProcessRuntime::Result;

std::vector<uint8_t> EncodeTestTemplate(const std::string& bg_color) {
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
  input["lepusCode"]["root"] =
      "var page;\n"
      "var child;\n"
      "function processData(data) { return data; }\n"
      "function renderPage() {\n"
      "  page = __CreatePage(\"0\", 0);\n"
      "  child = __CreateView(0);\n"
      "  __SetInlineStyles(child, \"width: 100px; height: 40px; "
      "background-color: " +
      bg_color +
      ";\");\n"
      "  __AppendElement(page, child);\n"
      "  __FlushElementTree(page);\n"
      "}\n"
      "function updatePage(data, options) {\n"
      "  if (child) {\n"
      "    __SetInlineStyles(child, \"width: 120px; height: 40px;\");\n"
      "    __FlushElementTree(page);\n"
      "  }\n"
      "}\n"
      "function removeComponents() {}\n"
      "function updateGlobalProps() {}\n";
  auto encoded = lynx::tasm::encode(Json::FastWriter().write(input));
  EXPECT_EQ(encoded.status, 0) << encoded.error_msg;
  return std::move(encoded.buffer);
}

std::string BytesToJsArrayLiteral(const std::vector<uint8_t>& bytes) {
  std::ostringstream out;
  out << "[";
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i > 0) {
      out << ",";
    }
    out << static_cast<unsigned>(bytes[i]);
  }
  out << "]";
  return out.str();
}

class RecordingErrorClient : public lynx::pub::LynxViewClient {
 public:
  void OnReceivedError(int code, const char* message) override {
    errors.push_back(std::to_string(code) + ":" + (message ? message : ""));
  }
  std::vector<std::string> errors;
};

struct FetcherLog {
  std::mutex mutex;
  std::vector<std::string> urls;
};

class LynxViewHostScriptTest : public ::testing::Test {
 protected:
  void SetUp() override {
    lynx::base::UIThread::Init();
    auto& env = lynx::pub::LynxEnv::GetInstance();
    prev_devtool_ = env.IsDevtoolEnabled();
    prev_logbox_ = env.IsLogboxEnabled();
    prev_lifecycle_ = lynx::tasm::DevToolLifecycle::GetInstance().IsEnabled();

    env.SetLogboxEnabled(false);
    lynx::embedder::DevToolEnvEmbedder::GetInstance().EnableLynxDebug(true);
    env.SetDevtoolEnabled(true);
    lynx::shell::PrepareEmbedderHostScriptRuntime(
        lynx::base::UIThread::GetRunner(), false);
    PumpUI();
  }

  void TearDown() override {
    view_.reset();
    PumpUI();
    ShutdownRuntime();
    lynx::shell::SetEmbedderHostScriptResourceRoot("");

    auto& env = lynx::pub::LynxEnv::GetInstance();
    env.SetLogboxEnabled(prev_logbox_);
    env.SetDevtoolEnabled(prev_devtool_);
    lynx::embedder::DevToolEnvEmbedder::GetInstance().EnableLynxDebug(
        prev_lifecycle_);
    PumpUI();
  }

  void PumpUI() { lynx::fml::MessageLoop::GetCurrent().RunExpiredTasksNow(); }

  template <typename T>
  bool WaitAndPumpUI(std::future<T>& future, std::chrono::milliseconds timeout =
                                                 std::chrono::seconds(5)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      PumpUI();
      if (future.wait_for(std::chrono::milliseconds(5)) ==
          std::future_status::ready) {
        return true;
      }
    }
    PumpUI();
    return future.wait_for(std::chrono::milliseconds(0)) ==
           std::future_status::ready;
  }

  Result LoadScript(Domain domain, const std::string& source,
                    const std::string& url = "hsr://test.js") {
    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    lynx::shell::LoadEmbedderHostScriptRuntime(
        source, url,
        [promise](Result result) { promise->set_value(std::move(result)); },
        domain);
    EXPECT_TRUE(WaitAndPumpUI(future));
    return future.get();
  }

  Result EvalScript(Domain domain, const std::string& source) {
    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    lynx::shell::EvaluateEmbedderHostScriptRuntime(
        domain, source, "hsr://eval.js",
        [promise](Result result) { promise->set_value(std::move(result)); });
    EXPECT_TRUE(WaitAndPumpUI(future));
    return future.get();
  }

  void ShutdownRuntime() {
    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    lynx::shell::ShutdownEmbedderHostScriptRuntime(
        [promise](Result result) { promise->set_value(std::move(result)); });
    ASSERT_TRUE(WaitAndPumpUI(future));
  }

  std::unique_ptr<lynx::pub::LynxView> view_;
  bool prev_devtool_ = false;
  bool prev_logbox_ = false;
  bool prev_lifecycle_ = false;
};

TEST(LynxViewHostScriptMeasureSpecTest, PacksAndUnpacksModesAndClampsBounds) {
  const int32_t exact_spec =
      lynx::embedder::PackEmbedderHostScriptMeasureSpec(360.f, 1);
  EXPECT_EQ(exact_spec, 0x40000168);
  float size = 0.f;
  int32_t mode = -1;
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(exact_spec, &size, &mode);
  EXPECT_FLOAT_EQ(size, 360.f);
  EXPECT_EQ(mode, 1);

  const int32_t at_most_spec =
      lynx::embedder::PackEmbedderHostScriptMeasureSpec(795.4f, 2);
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(at_most_spec, &size,
                                                      &mode);
  EXPECT_FLOAT_EQ(size, 795.f);
  EXPECT_EQ(mode, 2);

  const int32_t unspec =
      lynx::embedder::PackEmbedderHostScriptMeasureSpec(0.f, 0);
  EXPECT_EQ(unspec, 0);
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(unspec, &size, &mode);
  EXPECT_FLOAT_EQ(size, 0.f);
  EXPECT_EQ(mode, 0);

  // Invalid modes normalize to EXACTLY (1), and negative/non-finite/overflow
  // sizes clamp safely.
  const int32_t invalid_mode =
      lynx::embedder::PackEmbedderHostScriptMeasureSpec(-25.f, 7);
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(invalid_mode, &size,
                                                      &mode);
  EXPECT_FLOAT_EQ(size, 0.f);
  EXPECT_EQ(mode, 1);

  const int32_t nan_spec = lynx::embedder::PackEmbedderHostScriptMeasureSpec(
      std::numeric_limits<float>::quiet_NaN(), -1);
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(nan_spec, &size, &mode);
  EXPECT_FLOAT_EQ(size, 0.f);
  EXPECT_EQ(mode, 1);

  const int32_t overflow_spec =
      lynx::embedder::PackEmbedderHostScriptMeasureSpec(2e9f, 1);
  lynx::embedder::UnpackEmbedderHostScriptMeasureSpec(overflow_spec, &size,
                                                      &mode);
  EXPECT_FLOAT_EQ(size, static_cast<float>(0x3fffffff));
  EXPECT_EQ(mode, 1);
}

TEST_F(LynxViewHostScriptTest, InterceptionViewCommandsAndLifecycleEndToEnd) {
  const auto red_template = EncodeTestTemplate("red");
  const auto blue_template = EncodeTestTemplate("blue");
  ASSERT_FALSE(red_template.empty());
  ASSERT_FALSE(blue_template.empty());

  const std::string ui_script =
      "const redBytes = new Uint8Array(" + BytesToJsArrayLiteral(red_template) +
      ").buffer;\n"
      "globalThis.uiLog = {\n"
      "  createReqs: [],\n"
      "  createdIds: [],\n"
      "  loads: [],\n"
      "  updates: [],\n"
      "  viewports: [],\n"
      "  lifecycle: [],\n"
      "};\n"
      "interceptor.on('view.create', (event, chain) => {\n"
      "  uiLog.createReqs.push(event.request);\n"
      "  return chain.proceed({\n"
      "    presetMeasuredSpec: { width: 0x40000190, height: -2147482948 },\n"
      "    screenSize: { width: 800, height: 1200 },\n"
      "    density: 2,\n"
      "    fontScale: 1.25,\n"
      "  });\n"
      "});\n"
      "interceptor.on('view.created', view => {\n"
      "  uiLog.createdIds.push(view.viewId);\n"
      "  view.on('loadSuccess', () => uiLog.lifecycle.push('loadSuccess'));\n"
      "  view.on('firstScreen', () => uiLog.lifecycle.push('firstScreen'));\n"
      "  view.on('dataUpdated', () => uiLog.lifecycle.push('dataUpdated'));\n"
      "  view.on('pageUpdate', () => uiLog.lifecycle.push('pageUpdate'));\n"
      "  view.on('error', (code, message) => uiLog.lifecycle.push('error:' + "
      "code + ':' + message));\n"
      "});\n"
      "interceptor.on('view.loadTemplate', (event, chain) => {\n"
      "  uiLog.loads.push({\n"
      "    origin: event.origin,\n"
      "    url: event.request.url,\n"
      "    kind: event.request.source.kind,\n"
      "  });\n"
      "  if (event.request.url === 'https://host.example/card.lynx.bundle') {\n"
      "    return chain.proceed({\n"
      "      url: 'https://patched.example/card.lynx.bundle',\n"
      "      source: { kind: 'bytes', bytes: redBytes },\n"
      "      initialData: { patchedInit: 1 },\n"
      "      globalProps: { currentTime: 1785308050064 },\n"
      "    });\n"
      "  }\n"
      "  return chain.proceed();\n"
      "});\n"
      "interceptor.on('view.updateMetaData', (event, chain) => {\n"
      "  uiLog.updates.push({\n"
      "    origin: event.origin,\n"
      "    viewURL: event.viewURL,\n"
      "    hasUpdate: Boolean(event.request.updateData),\n"
      "  });\n"
      "  return chain.proceed();\n"
      "});\n"
      "interceptor.on('view.updateViewport', (event, chain) => {\n"
      "  uiLog.viewports.push({ w: event.request.width, h: "
      "event.request.height });\n"
      "  if (event.request.width === 0x400001e0) {\n"
      "    return chain.proceed({ width: 0x40000200 });\n"
      "  }\n"
      "  return chain.proceed();\n"
      "});\n";
  ASSERT_TRUE(LoadScript(Domain::kUI, ui_script).success);

  lynx::pub::LynxView::Builder builder;
  builder.SetScreenSize(360, 640, 1)
      .SetFrame(0, 0, 360, 640)
      .SetEnableJSRuntime(false);
  view_ = builder.Build();
  ASSERT_NE(view_, nullptr);
  PumpUI();

  auto* renderer = view_->Impl()->lynx_template_renderer.get();
  const auto view_id = renderer->GetViewId();
  EXPECT_TRUE(lynx::shell::Interceptor::IsViewAlive(view_id));

  // Verify view.create patch modified settings on the constructed renderer.
  const auto& settings = renderer->GetSettings();
  EXPECT_FLOAT_EQ(settings.screen_size.cx, 800.f);
  EXPECT_FLOAT_EQ(settings.screen_size.cy, 1200.f);
  EXPECT_FLOAT_EQ(settings.device_pixel_ratio, 2.f);
  EXPECT_FLOAT_EQ(settings.viewport_size.cx, 400.f);
  EXPECT_FLOAT_EQ(settings.viewport_size.cy, 700.f);
  EXPECT_EQ(settings.viewport_width_mode, 1);
  EXPECT_EQ(settings.viewport_height_mode, 2);

  // Host URL-only load is patched into a real binary template load.
  auto load_meta = std::make_shared<lynx::pub::LynxLoadMeta>();
  load_meta->SetUrl("https://host.example/card.lynx.bundle");
  view_->LoadTemplate(load_meta);
  PumpUI();

  EXPECT_EQ(lynx::shell::Interceptor::ViewUrl(view_id),
            "https://patched.example/card.lynx.bundle");
  ASSERT_NE(view_->Impl()->global_props, nullptr);
  const auto current_time =
      view_->Impl()->global_props->GetValue().GetProperty("currentTime");
  EXPECT_TRUE(current_time.IsInt64());
  EXPECT_EQ(current_time.Int64(), 1785308050064LL);

  // Host metadata update reports origin "host" and sees committed viewURL.
  auto update_meta = std::make_shared<lynx::pub::LynxUpdateMeta>();
  update_meta->SetUpdateData(
      std::make_shared<lynx::pub::LynxTemplateData>("{\"hostStep\":1}"));
  view_->UpdateData(update_meta);
  PumpUI();

  // Drive View commands from BTS Host Script and verify "host-script" origin.
  const std::string bts_script =
      "const blueBytes = new Uint8Array(" +
      BytesToJsArrayLiteral(blue_template) +
      ").buffer;\n"
      "const v = lynxViews.get('" +
      std::to_string(view_id) +
      "');\n"
      "globalThis.btsInitialUrl = v ? v.url : null;\n"
      "globalThis.btsSessionId = v ? v.debugRouterSessionId : -1;\n"
      "globalThis.btsQueued = v ? [\n"
      "  v.updateMetaData({ updateData: { scriptStep: 2 }, globalProps: { "
      "flag: true } }),\n"
      "  v.loadTemplate({\n"
      "    template: blueBytes,\n"
      "    url: 'https://script.example/blue.lynx.bundle',\n"
      "    initialData: { color: 'blue' },\n"
      "  }),\n"
      "  v.reloadTemplate({ data: { reloaded: 1 } }),\n"
      "  v.sendGlobalEvent('hsrEvent', 1, 'ok'),\n"
      "  v.updateViewport({ width: 0x400001e0, height: 0x40000258 }),\n"
      "] : [];\n";
  auto bts_load = LoadScript(Domain::kBTS, bts_script);
  ASSERT_TRUE(bts_load.success) << bts_load.error;

  // Pump UI so BTS-queued LynxViewRegistry commands execute on UI, then flush
  // BTS.
  for (int i = 0; i < 6; ++i) {
    PumpUI();
    (void)EvalScript(Domain::kBTS, "0");
  }
  PumpUI();

  EXPECT_EQ(lynx::shell::Interceptor::ViewUrl(view_id),
            "https://script.example/blue.lynx.bundle");
  EXPECT_FLOAT_EQ(view_->Impl()->lynx_ui_renderer->GetWidth(), 512.f);
  EXPECT_FLOAT_EQ(view_->Impl()->lynx_ui_renderer->GetHeight(), 600.f);
  EXPECT_EQ(
      EvalScript(Domain::kBTS, "JSON.stringify([btsInitialUrl, btsQueued])")
          .value_json,
      "\"[\\\"https://patched.example/card.lynx.bundle\\\","
      "[true,true,true,true,true]]\"");
  EXPECT_EQ(EvalScript(Domain::kBTS,
                       "lynxViews.get('" + std::to_string(view_id) + "').url")
                .value_json,
            "\"https://script.example/blue.lynx.bundle\"");

  // Verify non-logbox error before AddClient notifies HSR once and is not
  // duplicated when AddClient replays pending errors to host clients.
  view_->Impl()->lynx_view_clients->OnErrorOccurred(
      1, 10201, "synthetic failure", "", {}, false, "");
  view_->Impl()->lynx_view_clients->OnErrorOccurred(1, 10202, "logbox only", "",
                                                    {}, true, "");
  auto error_client = std::make_shared<RecordingErrorClient>();
  view_->AddClient(error_client);
  PumpUI();
  EXPECT_EQ(error_client->errors,
            (std::vector<std::string>{"10201:synthetic failure",
                                      "10202:logbox only"}));

  auto summary = EvalScript(
      Domain::kUI,
      "JSON.stringify({\n"
      "  created: uiLog.createdIds,\n"
      "  loads: uiLog.loads,\n"
      "  updates: uiLog.updates,\n"
      "  errors: uiLog.lifecycle.filter(x => x.startsWith('error:')),\n"
      "  hasFirstScreen: uiLog.lifecycle.includes('firstScreen'),\n"
      "  hasLoadSuccess: uiLog.lifecycle.includes('loadSuccess'),\n"
      "})");
  ASSERT_TRUE(summary.success) << summary.error;
  Json::Value parsed_summary;
  Json::Value raw_str;
  ASSERT_TRUE(Json::Reader().parse(summary.value_json, raw_str));
  ASSERT_TRUE(Json::Reader().parse(raw_str.asString(), parsed_summary));
  ASSERT_EQ(parsed_summary["created"].size(), 1u);
  EXPECT_EQ(parsed_summary["created"][0].asString(), std::to_string(view_id));
  ASSERT_EQ(parsed_summary["loads"].size(), 2u);
  EXPECT_EQ(parsed_summary["loads"][0]["origin"].asString(), "host");
  EXPECT_EQ(parsed_summary["loads"][0]["kind"].asString(), "url");
  EXPECT_EQ(parsed_summary["loads"][1]["origin"].asString(), "host-script");
  EXPECT_EQ(parsed_summary["loads"][1]["kind"].asString(), "bytes");
  ASSERT_EQ(parsed_summary["updates"].size(), 2u);
  EXPECT_EQ(parsed_summary["updates"][0]["origin"].asString(), "host");
  EXPECT_EQ(parsed_summary["updates"][0]["viewURL"].asString(),
            "https://patched.example/card.lynx.bundle");
  EXPECT_EQ(parsed_summary["updates"][1]["origin"].asString(), "host-script");
  ASSERT_EQ(parsed_summary["errors"].size(), 1u);
  EXPECT_EQ(parsed_summary["errors"][0].asString(),
            "error:10201:synthetic failure");
  EXPECT_TRUE(parsed_summary["hasFirstScreen"].asBool());
  EXPECT_TRUE(parsed_summary["hasLoadSuccess"].asBool());

  // Renderer resets must keep Interceptor view liveness balanced.
  renderer->Reset(true);
  EXPECT_TRUE(lynx::shell::Interceptor::IsViewAlive(view_id));
  renderer->Reset(false);
  EXPECT_TRUE(lynx::shell::Interceptor::IsViewAlive(view_id));

  // Releasing the view unregisters it from both Interceptor and
  // LynxViewRegistry.
  view_.reset();
  PumpUI();
  (void)EvalScript(Domain::kBTS, "0");
  EXPECT_FALSE(lynx::shell::Interceptor::IsViewAlive(view_id));
  EXPECT_EQ(lynx::shell::Interceptor::ViewUrl(view_id), "");
  EXPECT_EQ(
      EvalScript(Domain::kBTS,
                 "lynxViews.get('" + std::to_string(view_id) + "') === null")
          .value_json,
      "true");
}

TEST_F(LynxViewHostScriptTest,
       ResourceLoaderInterceptsMockUrlPatchAndCoverageGap) {
  ASSERT_TRUE(
      LoadScript(
          Domain::kUI,
          "globalThis.fetchEvents = [];\n"
          "interceptor.on('resource.fetch', (event, chain) => {\n"
          "  fetchEvents.push(event.resourceType + ':' + event.request.url);\n"
          "  if (event.request.url === 'https://res.example/mock.js') {\n"
          "    return chain.mock({ bytes: new Uint8Array([65, 66, 67]).buffer "
          "});\n"
          "  }\n"
          "  if (event.request.url === "
          "'https://res.example/missing-bytes.bundle') {\n"
          "    return chain.mock({});\n"
          "  }\n"
          "  if (event.request.url === 'https://res.example/frame.bundle') {\n"
          "    return chain.proceed({ url: "
          "'https://cdn.example/frame-v2.bundle' });\n"
          "  }\n"
          "  return chain.proceed();\n"
          "});\n")
          .success);

  FetcherLog fetcher_log;
  auto* raw_fetcher = lynx_generic_resource_fetcher_create(&fetcher_log);
  lynx_generic_resource_fetcher_bind_fetch_resource(
      raw_fetcher, [](auto* fetcher, auto* req, auto* res) {
        auto* log = static_cast<FetcherLog*>(
            lynx_generic_resource_fetcher_get_user_data(fetcher));
        const char* url = lynx_resource_request_get_url(req);
        std::string payload = std::string("fetched:") + (url ? url : "");
        {
          std::lock_guard<std::mutex> lock(log->mutex);
          log->urls.push_back(url ? url : "");
        }
        lynx_resource_response_set_code(res, 0);
        lynx_resource_response_set_data(
            res, reinterpret_cast<uint8_t*>(payload.data()), payload.size(),
            nullptr, nullptr);
        lynx_resource_response_callback(res);
        lynx_resource_response_release(res);
        lynx_resource_request_release(req);
      });

  lynx::pub::LynxView::Builder builder;
  builder.SetScreenSize(320, 480, 1)
      .SetFrame(0, 0, 320, 480)
      .SetEnableJSRuntime(false);
  lynx_view_builder_set_generic_resource_fetcher(builder.Impl(), raw_fetcher);
  view_ = builder.Build();
  lynx_generic_resource_fetcher_release(raw_fetcher);
  ASSERT_NE(view_, nullptr);
  PumpUI();

  auto loader =
      std::static_pointer_cast<lynx::embedder::LynxResourceLoaderEmbedder>(
          view_->Impl()->lynx_template_renderer->GetSettings().resource_loader);
  ASSERT_NE(loader, nullptr);
  EXPECT_EQ(loader->GetViewId(),
            view_->Impl()->lynx_template_renderer->GetViewId());

  auto load_from_worker = [&](lynx::pub::LynxResourceRequest req) {
    auto promise =
        std::make_shared<std::promise<lynx::pub::LynxResourceResponse>>();
    auto future = promise->get_future();
    std::thread worker([loader, req = std::move(req), promise]() mutable {
      loader->LoadResource(req,
                           [promise](lynx::pub::LynxResourceResponse& res) {
                             promise->set_value(res);
                           });
    });
    EXPECT_TRUE(WaitAndPumpUI(future));
    worker.join();
    return future.get();
  };

  // 1. Mocked externalJs on worker thread never hits the generic fetcher.
  auto mocked =
      load_from_worker({.url = "https://res.example/mock.js",
                        .type = lynx::pub::LynxResourceType::kExternalJs});
  EXPECT_EQ(mocked.err_code, 0);
  EXPECT_EQ(std::string(mocked.data.begin(), mocked.data.end()), "ABC");

  // 2. LazyBundle with is_frame=true dispatches as "frame" and rewrites URL
  // inline when request_in_current_thread is true on UI.
  {
    auto promise =
        std::make_shared<std::promise<lynx::pub::LynxResourceResponse>>();
    auto future = promise->get_future();
    lynx::pub::LynxResourceRequest inline_req{
        .url = "https://res.example/frame.bundle",
        .type = lynx::pub::LynxResourceType::kLazyBundle,
        .request_in_current_thread = true,
        .is_frame = true};
    loader->LoadResource(inline_req,
                         [promise](lynx::pub::LynxResourceResponse& res) {
                           promise->set_value(res);
                         });
    ASSERT_TRUE(WaitAndPumpUI(future));
    auto rewritten = future.get();
    EXPECT_EQ(std::string(rewritten.data.begin(), rewritten.data.end()),
              "fetched:https://cdn.example/frame-v2.bundle");
  }

  // 3. Mock missing bytes reports a coverage gap and falls back to fetcher.
  const uint64_t failures_before = lynx::shell::Interceptor::FailureCount();
  auto fallback =
      load_from_worker({.url = "https://res.example/missing-bytes.bundle",
                        .type = lynx::pub::LynxResourceType::kLazyBundle});
  EXPECT_GT(lynx::shell::Interceptor::FailureCount(), failures_before);
  EXPECT_EQ(std::string(fallback.data.begin(), fallback.data.end()),
            "fetched:https://res.example/missing-bytes.bundle");

  // 4. Non-HSR resource types bypass interception completely.
  auto image = load_from_worker({.url = "https://res.example/icon.png",
                                 .type = lynx::pub::LynxResourceType::kImage});
  EXPECT_EQ(std::string(image.data.begin(), image.data.end()),
            "fetched:https://res.example/icon.png");

  EXPECT_EQ(EvalScript(Domain::kUI, "JSON.stringify(fetchEvents)").value_json,
            "\"[\\\"externalJs:https://res.example/mock.js\\\","
            "\\\"frame:https://res.example/frame.bundle\\\","
            "\\\"lazyBundle:https://res.example/missing-bytes.bundle\\\"]\"");
  {
    std::lock_guard<std::mutex> lock(fetcher_log.mutex);
    EXPECT_EQ(fetcher_log.urls, (std::vector<std::string>{
                                    "https://cdn.example/frame-v2.bundle",
                                    "https://res.example/missing-bytes.bundle",
                                    "https://res.example/icon.png"}));
  }
}

TEST_F(LynxViewHostScriptTest,
       StandaloneBackgroundRuntimeBindsResourceLoaderViewId) {
  lynx_background_runtime_t* bg_runtime =
      lynx_background_runtime_create(nullptr, nullptr, nullptr, false, nullptr);
  ASSERT_NE(bg_runtime, nullptr);
  auto bg_loader = bg_runtime->resource_loader;
  ASSERT_NE(bg_loader, nullptr);
  EXPECT_EQ(bg_loader->GetViewId(), lynx::base::kUnavailableLynxEntityId);

  lynx::pub::LynxView::Builder builder;
  builder.SetScreenSize(320, 480, 1)
      .SetFrame(0, 0, 320, 480)
      .SetEnableJSRuntime(true);
  builder.Impl()->background_runtime =
      lynx::fml::RefPtr<lynx_background_runtime_t>(bg_runtime);
  lynx_background_runtime_release(bg_runtime);

  view_ = builder.Build();
  ASSERT_NE(view_, nullptr);
  PumpUI();

  const auto view_id = view_->Impl()->lynx_template_renderer->GetViewId();
  EXPECT_EQ(bg_loader->GetViewId(), view_id);
}

}  // namespace

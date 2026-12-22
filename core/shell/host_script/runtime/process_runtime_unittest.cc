// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/process_runtime.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/include/fml/thread.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/renderer/utils/devtool_state.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/rapidjson/document.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace shell {
namespace {

using Domain = ProcessRuntime::Domain;
using Result = ProcessRuntime::Result;
constexpr auto kTimeout = std::chrono::seconds(10);

class Results {
 public:
  void Add(Result result) {
    std::lock_guard<std::mutex> lock(mutex_);
    results_.push_back(std::move(result));
    changed_.notify_all();
  }

  bool WaitFor(size_t count) {
    std::unique_lock<std::mutex> lock(mutex_);
    return changed_.wait_for(lock, kTimeout,
                             [&] { return results_.size() >= count; });
  }

  std::vector<Result> Values() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return results_;
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<Result> results_;
};

ProcessRuntime::Completion Collect(const std::shared_ptr<Results>& results) {
  return [results](Result result) { results->Add(std::move(result)); };
}

// Keep a lifecycle transition pending without sleeping or blocking the test's
// calling thread. Releasing in the destructor also makes failed assertions
// safe.
class RunnerBlock {
 public:
  explicit RunnerBlock(const fml::RefPtr<fml::TaskRunner>& runner)
      : release_(std::make_shared<std::promise<void>>()) {
    auto entered = std::make_shared<std::promise<void>>();
    auto entered_future = entered->get_future();
    runner->PostTask([entered, released = release_->get_future().share()] {
      entered->set_value();
      released.wait_for(kTimeout);
    });
    EXPECT_EQ(entered_future.wait_for(kTimeout), std::future_status::ready);
  }
  ~RunnerBlock() { Release(); }
  void Release() {
    if (release_) {
      release_->set_value();
      release_.reset();
    }
  }

 private:
  std::shared_ptr<std::promise<void>> release_;
};

// Records the platform operations a script requested.
class CommandLog {
 public:
  void Add(std::string command) {
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.push_back(std::move(command));
  }
  std::vector<std::string> Values() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return commands_;
  }

 private:
  mutable std::mutex mutex_;
  std::vector<std::string> commands_;
};

std::string EncodeJsonString(const std::string& text) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  writer.String(text.c_str(), static_cast<rapidjson::SizeType>(text.size()));
  return {buffer.GetString(), buffer.GetSize()};
}

class FakeLynxView final : public LynxViewRefProxy {
 public:
  explicit FakeLynxView(
      std::shared_ptr<CommandLog> log, int session_id = 0,
      std::shared_ptr<std::atomic<int>> session_queries = nullptr,
      base::LynxEntityId view_id = 0,
      std::shared_ptr<std::atomic<int>> captures = nullptr)
      : log_(std::move(log)),
        session_id_(session_id),
        session_queries_(std::move(session_queries)),
        view_id_(view_id),
        captures_(std::move(captures)) {}

  bool DispatchCommand(const std::string& op, ViewCommandPayload payload,
                       CommandCallback) override {
    rapidjson::Document params;
    params.Parse(payload.params_json.c_str(), payload.params_json.size());
    if (params.HasParseError() || !params.IsObject()) return false;
    auto read_str = [&](const char* key) -> std::string {
      auto it = params.FindMember(key);
      return (it != params.MemberEnd() && it->value.IsString())
                 ? std::string(it->value.GetString(),
                               it->value.GetStringLength())
                 : std::string();
    };
    auto read_bool = [&](const char* key, bool fallback = false) -> bool {
      auto it = params.FindMember(key);
      return (it != params.MemberEnd() && it->value.IsBool())
                 ? it->value.GetBool()
                 : fallback;
    };
    if (op == "loadTemplate") {
      std::string command = "loadTemplate:" + read_str("url");
      if (read_bool("hasTemplate") && !payload.binary.empty()) {
        command += "+bytes";
      }
      auto initial_data = read_str("initialData");
      if (!initial_data.empty()) command += " " + initial_data;
      auto processor = read_str("processor");
      if (!processor.empty()) command += " " + processor;
      if (read_bool("readOnly")) command += " ro";
      return Add(std::move(command));
    }
    if (op == "loadSSR") return Add("loadSSR:" + read_str("url"));
    if (op == "hydrateSSR") return Add("hydrateSSR:" + read_str("url"));
    if (op == "updateMetaData") {
      return Add("updateMetaData:" + read_str("updateData"));
    }
    if (op == "reloadTemplate") {
      return Add("reloadTemplate:" + read_str("data"));
    }
    if (op == "sendGlobalEvent") {
      return Add("sendGlobalEvent:" + read_str("name") + read_str("params"));
    }
    if (op == "updateViewport") {
      int width = params.HasMember("width") && params["width"].IsInt()
                      ? params["width"].GetInt()
                      : 0;
      int height = params.HasMember("height") && params["height"].IsInt()
                       ? params["height"].GetInt()
                       : 0;
      bool need_layout = read_bool("needLayout", true);
      return Add("updateViewport:" + std::to_string(width) + "," +
                 std::to_string(height) + "," + (need_layout ? "1" : "0"));
    }
    return false;
  }

  ViewObservationResult Capture(
      const ViewObservationRequest& request) const override {
    EXPECT_EQ(request.kind, ViewObservationRequest::Kind::kUITree);
    using Status = ViewObservationResult::Status;
    if (captures_) captures_->fetch_add(1);
    if (!session_id_) return LynxViewRefProxy::Capture(request);
    if (request.node_id == 7) return {Status::kUnavailable, {}};
    if (request.node_id == 8)
      return {Status::kOk, std::string(1024 * 1024 + 1, ' ')};
    if (request.node_id == 9) return {Status::kOk, "{"};
    const auto id = request.node_id.value_or(session_id_);
    return {Status::kOk, "{\"kind\":\"uitree\",\"viewId\":\"" +
                             std::to_string(view_id_) + "\",\"" +
                             (request.node_id ? "node" : "root") +
                             "\":{\"id\":" + std::to_string(id) + "}}"};
  }

  std::optional<std::string> Query(const std::string& key) const override {
    if (key == "debugRouterSessionId") {
      if (session_queries_) session_queries_->fetch_add(1);
      return session_id_ > 0 ? std::to_string(session_id_) : "null";
    }
    return std::nullopt;
  }

  void Invalidate() override {}

 private:
  bool Add(std::string command) {
    log_->Add(std::move(command));
    return true;
  }
  std::shared_ptr<CommandLog> log_;
  int session_id_ = 0;
  std::shared_ptr<std::atomic<int>> session_queries_;
  base::LynxEntityId view_id_;
  std::shared_ptr<std::atomic<int>> captures_;
};

lepus::Value LoadEvent(const std::string& view) {
  lepus::Value source(lepus::Dictionary::Create());
  source.SetProperty("kind", lepus::Value("url"));
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("url", lepus::Value("https://example.com/original"));
  request.SetProperty("source", source);
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("viewId", lepus::Value(view));
  event.SetProperty("origin", lepus::Value("host"));
  event.SetProperty("request", request);
  return event;
}

void OnRunner(const fml::RefPtr<fml::TaskRunner>& runner,
              std::function<void()> task) {
  auto done = std::make_shared<std::promise<void>>();
  auto future = done->get_future();
  runner->PostTask([task = std::move(task), done] {
    task();
    done->set_value();
  });
  EXPECT_EQ(future.wait_for(kTimeout), std::future_status::ready);
}

class ProcessRuntimeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // The platform UI thread that owns Views, separate from the UI domain.
    platform_ = std::make_unique<fml::Thread>("hsr_test_platform");
    LynxViewRegistry::GetInstance().SetUIRunner(platform_->GetTaskRunner());
    tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
        tasm::DevToolState::ENABLED);
    threads_[0] = std::make_unique<fml::Thread>("hsr_test_bts");
    threads_[1] = std::make_unique<fml::Thread>("hsr_test_mts");
    threads_[2] = std::make_unique<fml::Thread>("hsr_test_ui");
    runners_.bts = threads_[0]->GetTaskRunner();
    runners_.mts = threads_[1]->GetTaskRunner();
    runners_.ui = threads_[2]->GetTaskRunner();
  }

  void TearDown() override {
    auto stopped = std::make_shared<Results>();
    runtime_.Shutdown(Collect(stopped));
    EXPECT_TRUE(stopped->WaitFor(1));
    for (auto& thread : threads_) {
      thread->Join();
    }
    for (auto view : registered_)
      LynxViewRegistry::GetInstance().Unregister(view);
    LynxViewRegistry::GetInstance().SetUIRunner(nullptr);
    platform_->Join();
    tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
        tasm::DevToolState::UNAVAILABLE);
  }

  std::shared_ptr<Results> Initialize(const std::string& bootstrap) {
    auto ready = std::make_shared<Results>();
    EXPECT_TRUE(runtime_.Initialize(runners_, Collect(ready), {}, bootstrap));
    EXPECT_TRUE(ready->WaitFor(3));
    return ready;
  }

  std::shared_ptr<Results> Evaluate(Domain domain, const std::string& source) {
    auto results = std::make_shared<Results>();
    runtime_.Evaluate(domain, source, "host-script-test.js", Collect(results));
    EXPECT_TRUE(results->WaitFor(1));
    return results;
  }

  void InitializeWithInterceptor() {
    auto ready = std::make_shared<Results>();
    ASSERT_TRUE(runtime_.Initialize(runners_, Collect(ready),
                                    &HostScriptInterceptorBindings::Create));
    ASSERT_TRUE(ready->WaitFor(3));
    for (const auto& result : ready->Values()) ASSERT_TRUE(result.success);
  }

  // The JSON value of a successful evaluation.
  std::string Value(Domain domain, const std::string& source) {
    auto result = Evaluate(domain, source)->Values().front();
    EXPECT_TRUE(result.success) << result.error;
    return result.value_json;
  }

  std::shared_ptr<std::atomic<int>> captures_ =
      std::make_shared<std::atomic<int>>(0);

  void RegisterView(
      base::LynxEntityId view, const std::string& url, int session_id = 0,
      std::shared_ptr<std::atomic<int>> session_queries = nullptr) {
    registered_.insert(view);
    OnRunner(platform_->GetTaskRunner(),
             [this, view, url, session_id,
              session_queries = std::move(session_queries)] {
               EXPECT_TRUE(LynxViewRegistry::GetInstance().Register(
                   view,
                   std::make_shared<FakeLynxView>(
                       commands_, session_id, session_queries, view, captures_),
                   {{"url", EncodeJsonString(url)}}));
             });
  }

  // Waits for platform commands queued so far.
  void Flush() {
    OnRunner(platform_->GetTaskRunner(), [] {});
  }
  std::vector<std::string> Commands() const { return commands_->Values(); }

  Result Load(const std::string& source, Domain domain = Domain::kBTS) {
    auto results = std::make_shared<Results>();
    runtime_.LoadScript(source, "host-script-entry.js", Collect(results),
                        domain);
    EXPECT_TRUE(results->WaitFor(1));
    return results->Values().front();
  }

  ProcessRuntime& runtime_ = ProcessRuntime::GetInstance();
  std::array<std::unique_ptr<fml::Thread>, 3> threads_;
  ProcessRuntime::Runners runners_;
  std::unique_ptr<fml::Thread> platform_;
  std::set<base::LynxEntityId> registered_;
  std::shared_ptr<CommandLog> commands_ = std::make_shared<CommandLog>();
};

TEST_F(ProcessRuntimeTest,
       ViewCreatedNotifiesOnlyViewsCreatedAfterSubscription) {
  RegisterView(1, "https://example.com/🌍");
  InitializeWithInterceptor();
  for (auto domain : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    // Existing Views are not replayed; query them synchronously via lynxViews.
    EXPECT_EQ(Value(domain, R"(
      globalThis.seen = [];
      globalThis.subscription = interceptor.on('view.created', view =>
          seen.push([view.viewId, view.url, view.available]));
      const existing = lynxViews.get('1');
      [seen.length, existing ? [existing.viewId, existing.url, existing.available] : null])"),
              "[0,[\"1\",\"https://example.com/🌍\",true]]");
  }
  RegisterView(2, "");
  for (auto domain : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    EXPECT_EQ(Value(domain, "seen"), "[[\"2\",\"\",true]]");
  }

  // Disposing stops delivery and a fresh registration only sees subsequent
  // Views.
  auto subscribed = std::make_shared<Results>();
  {
    RunnerBlock blocked(runners_.ui);
    runtime_.Evaluate(Domain::kUI, R"(
      subscription.dispose();
      seen = [];
      interceptor.on('view.created', view => seen.push(view.viewId));
    )",
                      "host-script-test.js", Collect(subscribed));
    RegisterView(3, "");
  }
  ASSERT_TRUE(subscribed->WaitFor(1));
  EXPECT_EQ(Value(Domain::kUI, "seen"), "[\"3\"]");
}

TEST_F(ProcessRuntimeTest,
       LynxViewProxiesAreCachedPerContextAndPassedToDecisions) {
  RegisterView(1, "https://example.com/a");
  InitializeWithInterceptor();
  const char* save = R"(
    globalThis.saved = new Map();
    const existing = lynxViews.get('1');
    if (existing) saved.set(existing.viewId, existing);
    interceptor.on('view.created', view => saved.set(view.viewId, view));
    0)";
  ASSERT_EQ(Value(Domain::kUI, save), "0");
  ASSERT_EQ(Value(Domain::kBTS, save), "0");
  ASSERT_EQ(Value(Domain::kUI, R"(
    globalThis.log = [];
    interceptor.on('view.loadTemplate', (event, chain, view) => {
      log.push(view === null ? null : view === saved.get(event.viewId));
      if (view) {
        log.push(view.updateMetaData({updateData: {from: 'decision'}}));
        Promise.resolve().then(() => view.loadURL('https://example.com/later'));
      }
      return chain.proceed({url: 'https://example.com/patched'});
    });
    0)"),
            "0");
  for (const char* view : {"1", "99"}) {
    OnRunner(runners_.ui, [view] {
      auto provider = Interceptor::Current({InterceptKind::kLoadTemplate},
                                           Interceptor::Domain::kUI);
      ASSERT_TRUE(provider);
      auto result =
          provider->Dispatch(InterceptKind::kLoadTemplate, LoadEvent(view));
      ASSERT_FALSE(result.failed);
      EXPECT_EQ(result.patch.GetProperty("url").StdString(),
                "https://example.com/patched");
    });
  }
  // Render-only Views have no operable proxy.
  EXPECT_EQ(Value(Domain::kUI, "log"), "[true,true,null]");
  // Each context has its own object for the same View identity.
  EXPECT_EQ(Value(Domain::kBTS, "[...saved.keys()]"), "[\"1\"]");
  EXPECT_EQ(Value(Domain::kBTS, "saved.get('1').url"),
            "\"https://example.com/a\"");
  Flush();
  EXPECT_EQ(Commands(), (std::vector<std::string>{
                            "updateMetaData:{\"from\":\"decision\"}",
                            "loadTemplate:https://example.com/later"}));
}

TEST_F(ProcessRuntimeTest, LynxViewProxyValidatesAndQueuesOperations) {
  RegisterView(4, "");
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    globalThis.view = lynxViews.get('4');
    0)"),
            "0");
  EXPECT_EQ(Value(Domain::kBTS, R"(
    const bytes = new Uint8Array([1, 2]).buffer;
    [Object.isFrozen(view), view.viewId,
     view.loadTemplate({template: bytes, url: 'https://t', initialData: {a: 1},
                        processor: 'p', readOnly: true}),
     view.loadSSR({data: bytes, url: 'https://s'}),
     view.hydrateSSR({data: bytes, url: 'https://h'}),
     view.reloadTemplate(),
     view.sendGlobalEvent('evt', 1, 'two'),
     view.updateViewport({width: 0x400002d0, height: -2147482048}),
     view.updateViewport({width: 0x40000231, height: 0, needLayout: false}),
     view.on('loadSuccess', () => {}) === view])"),
            "[true,\"4\",true,true,true,true,true,true,true,true]");
  EXPECT_EQ(Value(Domain::kBTS, R"(
    const codes = [];
    const cyclic = {};
    cyclic.self = cyclic;
    for (const call of [
      () => view.loadTemplate({url: 'https://t'}),
      () => view.updateMetaData({}),
      () => view.loadURL(''),
      () => view.loadURL('https://u', {data: 1}),
      () => view.sendGlobalEvent('evt', cyclic),
      () => view.updateViewport({width: 0x400002d0}),
      () => view.updateViewport({width: -1, height: 0}),
      () => view.updateViewport({width: 2147483648, height: 0}),
      () => view.updateViewport({width: 1.5, height: 0}),
      () => view.updateViewport({width: 0, height: 0, needLayout: 1}),
      () => view.on('ready', () => {}),
    ]) {
      try { call(); codes.push('ok'); } catch (e) { codes.push(e.code); }
    }
    codes)"),
            "[\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\","
            "\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\","
            "\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\","
            "\"INVALID_ARGUMENT\",\"INVALID_ARGUMENT\"]");
  Flush();
  EXPECT_EQ(Commands(), (std::vector<std::string>{
                            "loadTemplate:https://t+bytes {\"a\":1} p ro",
                            "loadSSR:https://s",
                            "hydrateSSR:https://h",
                            "reloadTemplate:{}",
                            "sendGlobalEvent:evt[1,\"two\"]",
                            "updateViewport:1073742544,-2147482048,1",
                            "updateViewport:1073742385,0,0",
                        }));
}

TEST_F(ProcessRuntimeTest, UITreeObserversReadLiveViewsInEachDomain) {
  RegisterView(10, "a", 100);
  RegisterView(20, "b", 200);
  InitializeWithInterceptor();
  for (auto domain : {Domain::kBTS, Domain::kUI, Domain::kMTS}) {
    ASSERT_EQ(Value(domain, R"(
      globalThis.reads = [];
      interceptor.observe('uitree', (event, view) => {
        reads.push([event.kind, event.viewURL, view.viewId, event.root.id]);
      });
      interceptor.observe('uitree', e => reads.push(e.node.id),
                          {viewId: '10', nodeId: 0});
      typeof hsrFramework.observability)"),
              "\"undefined\"");
    Flush();
    EXPECT_EQ(
        Value(domain, "reads"),
        "[[\"uitree\",\"a\",\"10\",100],[\"uitree\",\"b\",\"20\",200],0]");
  }
  EXPECT_TRUE(Commands().empty());
}

TEST_F(ProcessRuntimeTest, UITreeFollowsRenderNotificationsAndDisposal) {
  InitializeWithInterceptor();
  ASSERT_TRUE(Load(R"(
    globalThis.events = [];
    globalThis.trees = interceptor.observe('uitree', (e, view) => {
      events.push([e.viewId, e.root.id, view === lynxViews.get(e.viewId)]);
    });
  )")
                  .success);
  RegisterView(10, "", 100);
  RegisterView(20, "", 200);
  const auto notify = [this](int id, const char* name) {
    LynxViewRegistry::GetInstance().NotifyLifecycle(id, name);
    // Drain the lifecycle event before waiting for its UI read.
    EXPECT_EQ(Value(Domain::kBTS, "true"), "true");
    Flush();
    return Value(Domain::kBTS, "events");
  };
  EXPECT_EQ(notify(10, "dataUpdated"), "[]");
  EXPECT_EQ(notify(10, "firstScreen"), "[[\"10\",100,true]]");
  EXPECT_EQ(notify(20, "pageUpdate"), "[[\"10\",100,true],[\"20\",200,true]]");
  EXPECT_EQ(Value(Domain::kBTS, "trees.dispose(); trees.dispose(); 1"), "1");
  EXPECT_EQ(notify(10, "pageUpdate"), "[[\"10\",100,true],[\"20\",200,true]]");
  EXPECT_TRUE(Commands().empty());
}

TEST_F(ProcessRuntimeTest, UITreeSharesReadsAndCoalescesUpdates) {
  RegisterView(10, "", 100);
  InitializeWithInterceptor();
  auto& registry = LynxViewRegistry::GetInstance();
  registry.NotifyLifecycle(10, "firstScreen");
  EXPECT_EQ(Value(Domain::kBTS, "0"), "0");
  Flush();
  EXPECT_EQ(captures_->load(), 0);
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    ASSERT_EQ(Value(Domain::kBTS, R"(
      globalThis.samples = [];
      interceptor.observe('uitree', e => samples.push(e.root.id));
      interceptor.observe('uitree', e => samples.push(e.root.id + 1),
                          {viewId:'10'});
      0)"),
              "0");
    for (int i = 0; i < 5; ++i) registry.NotifyLifecycle(10, "pageUpdate");
    EXPECT_EQ(Value(Domain::kBTS, "samples"), "[]");
  }
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "0"), "0");
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "samples"), "[100,101,100,101]");
  EXPECT_EQ(captures_->load(), 2);
}

TEST_F(ProcessRuntimeTest,
       UITreeIsolatedObserversHonorPriorityAndToolLifetime) {
  RegisterView(10, "", 100);
  RegisterView(20, "", 200);
  InitializeWithInterceptor();
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    ASSERT_EQ(Value(Domain::kBTS, R"(
      globalThis.events = [];
      const viewId = '10';
      const later = interceptor.observe('uitree', () => events.push('lost'),
                                        {viewId, priority: 'low'});
      interceptor.observe('uitree', e => events.push(e.root.id), {viewId});
      interceptor.observe('uitree', e => {
        later.dispose();
        e.root.id = 0;
        events.push('first');
        return {action:'mock'};
      }, {viewId, priority:'high'});
      interceptor.observe('uitree', () => events.push('disposed'),
                          {viewId}).dispose();
      true)"),
              "true");
  }
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "events"), "[\"first\",100]");
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    ASSERT_TRUE(Load(R"(
      interceptor.observe('uitree', (e, view) => view.sendGlobalEvent('old'));
    )")
                    .success);
    ASSERT_TRUE(Load("globalThis.events = [];").success);
  }
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "events"), "[]");
  EXPECT_TRUE(Commands().empty());
}

TEST_F(ProcessRuntimeTest, UITreeRejectsDecisionHooksAndReportsReadFailures) {
  RegisterView(10, "", 100);
  RegisterView(20, "");
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    globalThis.errors = [];
    const listen = (options) =>
      interceptor.observe('uitree', e => errors.push(e.error), options);
    const invalid = [
      () => interceptor.on('uitree', () => {}),
      () => listen({viewId:'010'}),
      () => listen({nodeId:0}),
      () => listen({viewId:'10',nodeId:-1}),
      () => listen({viewId:'10',nodeId:0.5}),
      () => listen({viewId:'10',nodeId:2147483648}),
      () => interceptor.observe('jsb.call', () => {}, {viewId:'10'})
    ];
    let count = 0;
    for (const register of invalid) {
      try { register(); } catch (e) { if (e instanceof TypeError) count++; }
    }
    try { listen({viewId:'999'}); } catch (e) { errors.push(e.code); }
    listen({viewId:'20'});
    for (const nodeId of [7,8,9]) listen({viewId:'10',nodeId});
    count)"),
            "7");
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "errors"),
            "[\"INVALID_STATE\",\"OBSERVATION_UNSUPPORTED\","
            "\"OBSERVATION_UNAVAILABLE\",\"OBSERVATION_TOO_LARGE\","
            "\"PLATFORM_ERROR\"]");
  EXPECT_TRUE(Commands().empty());
}

TEST_F(ProcessRuntimeTest, QueuedUITreeCannotReadAReplacementView) {
  RegisterView(10, "", 100);
  InitializeWithInterceptor();
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    ASSERT_EQ(Value(Domain::kBTS, R"(
      globalThis.events = [];
      interceptor.observe('uitree', e => events.push(e.viewId), {viewId:'10'});
      true)"),
              "true");
    auto& registry = LynxViewRegistry::GetInstance();
    registry.Unregister(10);
    ASSERT_TRUE(
        registry.Register(10, std::make_shared<FakeLynxView>(
                                  commands_, 200, nullptr, 10, captures_)));
  }
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, "events"), "[]");
  EXPECT_EQ(captures_->load(), 0);
}

TEST_F(ProcessRuntimeTest, DestroyedViewInvalidatesProxiesAndQueuedCommands) {
  RegisterView(5, "");
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    globalThis.events = [];
    globalThis.view = lynxViews.get('5');
    view.on('loadSuccess', () => events.push('loadSuccess'))
        .on('destroyed', () => events.push('destroyed'));
    0)"),
            "0");
  ASSERT_EQ(Value(Domain::kBTS, "view.viewId"), "\"5\"");
  OnRunner(platform_->GetTaskRunner(), [] {
    LynxViewRegistry::GetInstance().NotifyLifecycle(5, "loadSuccess");
  });
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    EXPECT_EQ(Value(Domain::kBTS, "view.loadURL('https://example.com/late')"),
              "true");
    // The queued command must not reach the destroyed View.
    LynxViewRegistry::GetInstance().Unregister(5);
    registered_.erase(5);
  }
  Flush();
  EXPECT_EQ(Value(Domain::kBTS, R"(
    let code;
    try { view.on('error', () => {}); } catch (e) { code = e.code; }
    [view.available, view.loadURL('https://example.com/after'), events, code,
     view.off('error', () => {}) === view])"),
            "[false,false,[\"loadSuccess\",\"destroyed\"],\"INVALID_STATE\","
            "true]");
  EXPECT_TRUE(Commands().empty());
}

TEST_F(ProcessRuntimeTest, ReplacedContextDropsCommandsAndReobtainsViews) {
  RegisterView(7, "");
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    globalThis.views = lynxViews.list();
    0)"),
            "0");
  ASSERT_EQ(Value(Domain::kBTS, "views.length"), "1");
  {
    RunnerBlock blocked(platform_->GetTaskRunner());
    EXPECT_EQ(Value(Domain::kBTS, "views[0].sendGlobalEvent('old')"), "true");
    auto loaded = Load(R"(
      globalThis.views = lynxViews.list();
    )");
    ASSERT_TRUE(loaded.success) << loaded.error;
  }
  Flush();
  EXPECT_TRUE(Commands().empty());
  EXPECT_EQ(Value(Domain::kBTS,
                  "[views.length, views[0].viewId, "
                  "views[0].sendGlobalEvent('new')]"),
            "[1,\"7\",true]");
  Flush();
  EXPECT_EQ(Commands(), (std::vector<std::string>{"sendGlobalEvent:new[]"}));
}

TEST_F(ProcessRuntimeTest, OldToolRemainsLiveUntilCandidateCommits) {
  RegisterView(8, "");
  InitializeWithInterceptor();
  for (auto domain : {Domain::kBTS, Domain::kUI}) {
    ASSERT_EQ(Value(domain, R"(
      globalThis.view = lynxViews.get('8');
      0)"),
              "0");
    ASSERT_EQ(Value(domain, "view.viewId"), "\"8\"");
  }
  auto blocked_platform =
      std::make_unique<RunnerBlock>(platform_->GetTaskRunner());
  EXPECT_EQ(Value(Domain::kBTS, "view.sendGlobalEvent('old')"), "true");
  EXPECT_EQ(Value(Domain::kUI, "view.sendGlobalEvent('ui')"), "true");
  auto loaded = std::make_shared<Results>();
  {
    RunnerBlock blocked_owner(runners_.bts);
    runtime_.LoadScript("0", "replacement.js", Collect(loaded));
    // A queued replacement has not committed while its owner is blocked.
    blocked_platform.reset();
    Flush();
    EXPECT_EQ(Commands(), (std::vector<std::string>{"sendGlobalEvent:old[]",
                                                    "sendGlobalEvent:ui[]"}));
  }
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_TRUE(loaded->Values().front().success);
}

TEST_F(ProcessRuntimeTest, OldToolReceivesEventsOrderedBeforeReplacement) {
  RegisterView(9, "");
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    interceptor.on('view.created', () => {});
    globalThis.view = lynxViews.get('9');
    view.on('loadSuccess', () => {
      interceptor.on('jsb.call', (event, chain) => chain.proceed());
    });
    0)"),
            "0");
  ASSERT_EQ(Value(Domain::kBTS, "view.viewId"), "\"9\"");
  std::shared_ptr<Interceptor> provider;
  OnRunner(runners_.bts, [&provider] {
    provider = Interceptor::Current({InterceptKind::kCreated}, Domain::kBTS);
  });
  ASSERT_TRUE(provider);
  auto observed = std::make_shared<std::promise<bool>>();
  auto observed_future = observed->get_future();
  auto loaded = std::make_shared<Results>();
  {
    RunnerBlock blocked_owner(runners_.bts);
    OnRunner(platform_->GetTaskRunner(), [] {
      LynxViewRegistry::GetInstance().NotifyLifecycle(9, "loadSuccess");
    });
    // The lifecycle callback was queued before the replacement.
    runners_.bts->PostTask([provider, observed] {
      observed->set_value(provider->HasHandlers(InterceptKind::kCall));
    });
    runtime_.LoadScript("0", "replacement.js", Collect(loaded));
  }
  ASSERT_EQ(observed_future.wait_for(kTimeout), std::future_status::ready);
  EXPECT_TRUE(observed_future.get());
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_TRUE(loaded->Values().front().success);
}

// A host can talk to a loaded entry by evaluating in its context: it drains
// the entry's queued requests and delivers replies that resume its Promises.
TEST_F(ProcessRuntimeTest, EvaluateSharesLoadedEntryGlobalsForHostPolling) {
  InitializeWithInterceptor();
  auto loaded = Load(R"(
    const queue = [];
    const waiting = new Map();
    let next = 1;
    globalThis.__e2e = {
      request(method, args) {
        const id = next++;
        queue.push([id, method, JSON.stringify(args)]);
        return new Promise((resolve, reject) =>
            waiting.set(id, { resolve, reject }));
      },
      drain: () => queue.splice(0),
      deliver(id, json, error) {
        const entry = waiting.get(id);
        if (!entry) return false;
        waiting.delete(id);
        if (error) entry.reject(new Error(error));
        else entry.resolve(JSON.parse(json));
        return true;
      },
    };
    globalThis.log = [];
    (async () => {
      log.push((await __e2e.request('getConfig', [])).caseId);
      try {
        await __e2e.request('fail', ['x']);
      } catch (error) {
        log.push(error.message);
      }
    })();)");
  ASSERT_TRUE(loaded.success) << loaded.error;

  EXPECT_EQ(Value(Domain::kBTS, "__e2e.drain()"), R"([[1,"getConfig","[]"]])");
  EXPECT_EQ(Value(Domain::kBTS, "__e2e.drain()"), "[]");
  EXPECT_EQ(Value(Domain::kBTS, R"(__e2e.deliver(1, '{"caseId":"c1"}'))"),
            "true");
  // The resumed entry queued its next request before the following poll.
  EXPECT_EQ(Value(Domain::kBTS, "[log, __e2e.drain()]"),
            R"([["c1"],[[2,"fail","[\"x\"]"]]])");
  EXPECT_EQ(Value(Domain::kBTS, "__e2e.deliver(2, null, 'host failed')"),
            "true");
  EXPECT_EQ(Value(Domain::kBTS, "log"), R"(["c1","host failed"])");
  EXPECT_EQ(Value(Domain::kBTS, "__e2e.deliver(2, 'null')"), "false");

  // Unloading the entry also removes its channel.
  ASSERT_TRUE(Load("").success);
  EXPECT_EQ(Value(Domain::kBTS, "typeof __e2e"), R"("undefined")");
}

TEST_F(ProcessRuntimeTest, BootstrapIgnoresSynchronousCompletionValue) {
  auto ready = Initialize("globalThis.helper = () => 42;");
  for (const auto& result : ready->Values()) {
    EXPECT_TRUE(result.success) << result.error;
    EXPECT_FALSE(result.has_value);
  }

  auto evaluated = Evaluate(Domain::kBTS, "helper()");
  ASSERT_EQ(evaluated->Values().size(), 1u);
  EXPECT_TRUE(evaluated->Values().front().success);
  EXPECT_EQ(evaluated->Values().front().value_json, "42");
}

TEST_F(ProcessRuntimeTest, BootstrapRejectsAsyncCompletionValue) {
  auto ready = Initialize("Promise.resolve(42)");
  for (const auto& result : ready->Values()) {
    EXPECT_FALSE(result.success);
    EXPECT_EQ(result.error, "ASYNC_RESULT_UNSUPPORTED");
  }
  EXPECT_FALSE(runtime_.IsReady(Domain::kBTS));
  EXPECT_FALSE(runtime_.IsReady(Domain::kMTS));
  EXPECT_FALSE(runtime_.IsReady(Domain::kUI));
}

TEST_F(ProcessRuntimeTest, EvaluateStillRejectsAsyncCompletionValue) {
  auto ready = Initialize("globalThis.helper = () => 42;");
  for (const auto& result : ready->Values()) {
    ASSERT_TRUE(result.success) << result.error;
  }

  auto evaluated = Evaluate(Domain::kBTS, "Promise.resolve(42)");
  ASSERT_EQ(evaluated->Values().size(), 1u);
  EXPECT_FALSE(evaluated->Values().front().success);
  EXPECT_EQ(evaluated->Values().front().error, "ASYNC_RESULT_UNSUPPORTED");
}

TEST_F(ProcessRuntimeTest, LoadReplacesOnlySelectedDomainAndRunsEntryThere) {
  Initialize("globalThis.helper = () => 42;");
  for (auto selected : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    SCOPED_TRACE(HostScriptDomainName(selected));
    std::array<uint64_t, 3> old_ids;
    for (size_t i = 0; i < old_ids.size(); ++i) {
      old_ids[i] =
          Evaluate(static_cast<Domain>(i),
                   "globalThis.oldState = true; delete globalThis.entry")
              ->Values()
              .front()
              .runtime_id;
    }

    auto loaded = Load("globalThis.entry = helper();", selected);
    ASSERT_TRUE(loaded.success) << loaded.error;
    EXPECT_EQ(loaded.domain, HostScriptDomainName(selected));
    EXPECT_FALSE(loaded.has_value);
    for (size_t i = 0; i < old_ids.size(); ++i) {
      auto domain = static_cast<Domain>(i);
      auto result =
          Evaluate(domain, "[typeof oldState, typeof entry, helper()]")
              ->Values()
              .front();
      EXPECT_TRUE(result.success) << result.error;
      if (domain == selected) {
        EXPECT_NE(result.runtime_id, old_ids[i]);
        EXPECT_EQ(result.value_json, "[\"undefined\",\"number\",42]");
      } else {
        EXPECT_EQ(result.runtime_id, old_ids[i]);
        EXPECT_EQ(result.value_json, "[\"boolean\",\"undefined\",42]");
      }
    }
  }
}

TEST_F(ProcessRuntimeTest, LoadIgnoresCompletionValuesAndAllowsEmptySource) {
  Initialize("");
  for (const auto& source :
       {"globalThis.helper = () => 42", "Promise.resolve(42)",
        "({ get then() { throw new Error('do not read then'); } })", ""}) {
    auto result = Load(source);
    EXPECT_TRUE(result.success) << result.error;
    EXPECT_FALSE(result.has_value);
    EXPECT_TRUE(result.value_json.empty());
  }
}

TEST_F(ProcessRuntimeTest, LoadEntryCanScheduleWorkOnOtherDomains) {
  Initialize("");
  auto loaded = Load(
      "__hostScriptThread.runOnMainThread('globalThis.fromEntry = 1');"
      "__hostScriptThread.runOnUIThread('globalThis.fromEntry = 2');");
  ASSERT_TRUE(loaded.success) << loaded.error;
  EXPECT_EQ(Evaluate(Domain::kMTS, "fromEntry")->Values().front().value_json,
            "1");
  EXPECT_EQ(Evaluate(Domain::kUI, "fromEntry")->Values().front().value_json,
            "2");
}

TEST_F(ProcessRuntimeTest, InvalidLoadSourcePreservesCurrentGeneration) {
  Initialize("");
  const auto before = Evaluate(Domain::kBTS, "globalThis.keep = 42")
                          ->Values()
                          .front()
                          .runtime_id;
  for (const auto& source :
       {std::string(1, '\xff'), std::string(16 * 1024 * 1024 + 1, ' ')}) {
    auto loaded = Load(source);
    EXPECT_FALSE(loaded.success);
    EXPECT_EQ(loaded.error, "INVALID_SCRIPT_SOURCE");
  }
  auto invalid_url = std::make_shared<Results>();
  runtime_.LoadScript("", "", Collect(invalid_url));
  ASSERT_TRUE(invalid_url->WaitFor(1));
  EXPECT_EQ(invalid_url->Values().front().error, "INVALID_SCRIPT_SOURCE");
  auto after = Evaluate(Domain::kBTS, "keep")->Values().front();
  EXPECT_EQ(after.runtime_id, before);
  EXPECT_EQ(after.value_json, "42");
  // Scripts above the old 512 KiB limit (up to 16 MiB) are accepted.
  EXPECT_TRUE(Load(std::string(600 * 1024, ' ') + "globalThis.largeOk = true;")
                  .success);
  EXPECT_EQ(Value(Domain::kBTS, "largeOk"), "true");
}

TEST_F(ProcessRuntimeTest, FailedEntryPreservesSelectedToolAndAllowsRetry) {
  Initialize("");
  for (auto selected : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    SCOPED_TRACE(HostScriptDomainName(selected));
    std::array<uint64_t, 3> old_ids;
    for (size_t i = 0; i < old_ids.size(); ++i) {
      old_ids[i] = Evaluate(static_cast<Domain>(i), "globalThis.keep = 42")
                       ->Values()
                       .front()
                       .runtime_id;
    }
    auto loaded = Load(
        "globalThis.partial = true; throw new Error('entry failed')", selected);
    EXPECT_FALSE(loaded.success);
    EXPECT_NE(loaded.error.find("entry failed"), std::string::npos);
    EXPECT_TRUE(runtime_.IsReady(selected));
    EXPECT_EQ(Value(selected, "[typeof partial, keep]"), R"(["undefined",42])");
    for (size_t i = 0; i < old_ids.size(); ++i) {
      auto domain = static_cast<Domain>(i);
      if (domain == selected) continue;
      EXPECT_TRUE(runtime_.IsReady(domain));
      auto result = Evaluate(domain, "keep")->Values().front();
      EXPECT_TRUE(result.success) << result.error;
      EXPECT_EQ(result.runtime_id, old_ids[i]);
      EXPECT_EQ(result.value_json, "42");
    }
    ASSERT_TRUE(Load("globalThis.recovered = true", selected).success);
    EXPECT_EQ(Value(selected, "[typeof partial, recovered]"),
              "[\"undefined\",true]");
  }
}

TEST_F(ProcessRuntimeTest, FailedBindingsPreserveSelectedToolAndAllowRetry) {
  class Binding final : public ProcessRuntime::RuntimeBindings {
   public:
    explicit Binding(const std::shared_ptr<std::atomic<bool>>& fail)
        : fail_(fail) {}
    bool Attach(base::UnsafeWeakPtr<runtime::js::Runtime>,
                fml::RefPtr<fml::TaskRunner>,
                ProcessRuntime::RealmAccess) override {
      return !fail_->load();
    }

   private:
    std::shared_ptr<std::atomic<bool>> fail_;
  };
  auto fail = std::make_shared<std::atomic<bool>>(false);
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(runners_, Collect(ready), [fail](Domain) {
    return std::make_unique<Binding>(fail);
  }));
  ASSERT_TRUE(ready->WaitFor(3));
  for (auto selected : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    SCOPED_TRACE(HostScriptDomainName(selected));
    std::array<uint64_t, 3> old_ids;
    for (size_t i = 0; i < old_ids.size(); ++i) {
      old_ids[i] = Evaluate(static_cast<Domain>(i), "globalThis.keep = 42")
                       ->Values()
                       .front()
                       .runtime_id;
    }
    fail->store(true);
    auto loaded = Load("42", selected);
    EXPECT_FALSE(loaded.success);
    EXPECT_EQ(loaded.error, "RUNTIME_BINDINGS_ATTACH_FAILED");
    EXPECT_TRUE(runtime_.IsReady(selected));
    EXPECT_EQ(Value(selected, "keep"), "42");
    for (size_t i = 0; i < old_ids.size(); ++i) {
      auto domain = static_cast<Domain>(i);
      if (domain == selected) continue;
      EXPECT_TRUE(runtime_.IsReady(domain));
      auto result = Evaluate(domain, "keep")->Values().front();
      EXPECT_TRUE(result.success) << result.error;
      EXPECT_EQ(result.runtime_id, old_ids[i]);
      EXPECT_EQ(result.value_json, "42");
    }
    fail->store(false);
    ASSERT_TRUE(Load("42", selected).success);
    EXPECT_TRUE(runtime_.IsReady(selected));
  }
}

TEST_F(ProcessRuntimeTest, ReplacementBlocksOnlySelectedDomainAndOtherLoads) {
  Initialize("");
  for (auto selected : {Domain::kBTS, Domain::kMTS, Domain::kUI}) {
    SCOPED_TRACE(HostScriptDomainName(selected));
    std::array<uint64_t, 3> old_ids;
    for (size_t i = 0; i < old_ids.size(); ++i) {
      old_ids[i] = Evaluate(static_cast<Domain>(i), "globalThis.keep = 42")
                       ->Values()
                       .front()
                       .runtime_id;
    }
    RunnerBlock blocked(
        threads_[HostScriptDomainIndex(selected)]->GetTaskRunner());
    auto loaded = std::make_shared<Results>();
    runtime_.LoadScript("42", "entry.js", Collect(loaded), selected);
    for (size_t i = 0; i < old_ids.size(); ++i) {
      auto domain = static_cast<Domain>(i);
      auto second = std::make_shared<Results>();
      runtime_.LoadScript("43", "entry.js", Collect(second), domain);
      ASSERT_TRUE(second->WaitFor(1));
      EXPECT_EQ(second->Values().front().error, "RUNTIME_LOADING");
      auto result = Evaluate(domain, "keep")->Values().front();
      if (domain == selected) {
        EXPECT_EQ(result.error, "RUNTIME_LOADING");
      } else {
        EXPECT_TRUE(runtime_.IsReady(domain));
        EXPECT_TRUE(result.success) << result.error;
        EXPECT_EQ(result.runtime_id, old_ids[i]);
        EXPECT_EQ(result.value_json, "42");
      }
    }
    EXPECT_FALSE(runtime_.Initialize(runners_, {}));
    runtime_.InitializeBindings();
    EXPECT_FALSE(runtime_.IsReady(selected));
    blocked.Release();
    ASSERT_TRUE(loaded->WaitFor(1));
    EXPECT_TRUE(loaded->Values().front().success);
    EXPECT_EQ(loaded->Values().size(), 1u);
  }
}

TEST_F(ProcessRuntimeTest, ShutdownCancelsReplacementWithoutRestarting) {
  Initialize("");
  RunnerBlock blocked(runners_.bts);
  auto loaded = std::make_shared<Results>();
  runtime_.LoadScript("globalThis.shouldNotRun = true", "entry.js",
                      Collect(loaded));
  auto stopped = std::make_shared<Results>();
  runtime_.Shutdown(Collect(stopped));
  blocked.Release();
  ASSERT_TRUE(stopped->WaitFor(1));
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_EQ(loaded->Values().size(), 1u);
  EXPECT_EQ(loaded->Values().front().error, "RUNTIME_SHUTDOWN");
  for (auto domain : {Domain::kBTS, Domain::kMTS, Domain::kUI})
    EXPECT_FALSE(runtime_.IsReady(domain));
  Initialize("");
  EXPECT_EQ(Evaluate(Domain::kBTS, "typeof shouldNotRun")
                ->Values()
                .front()
                .value_json,
            "\"undefined\"");
}

TEST_F(ProcessRuntimeTest, DebugDisableDuringReplacementPreventsRestart) {
  Initialize("");
  RunnerBlock blocked(runners_.bts);
  auto loaded = std::make_shared<Results>();
  runtime_.LoadScript("42", "entry.js", Collect(loaded));
  tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
      tasm::DevToolState::ATTACHED);
  blocked.Release();
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_FALSE(loaded->Values().front().success);
  EXPECT_EQ(loaded->Values().front().error, "HSR_DEBUG_DISABLED");
  tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
      tasm::DevToolState::ENABLED);
  EXPECT_EQ(Value(Domain::kBTS, "1"), "1");
}

TEST_F(ProcessRuntimeTest,
       ShutdownWhileNewBindingsAttachCleansUpNewGeneration) {
  auto block = std::make_shared<std::atomic<bool>>(false);
  auto entered = std::make_shared<std::promise<void>>();
  auto entered_future = entered->get_future();
  std::promise<void> release;
  auto released = release.get_future().share();
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(
      runners_, Collect(ready), [block, entered, released](Domain domain) {
        if (domain == Domain::kBTS && block->load()) {
          entered->set_value();
          released.wait_for(kTimeout);
        }
        return std::unique_ptr<ProcessRuntime::RuntimeBindings>{};
      }));
  ASSERT_TRUE(ready->WaitFor(3));
  block->store(true);
  auto loaded = std::make_shared<Results>();
  runtime_.LoadScript("globalThis.partial = true", "entry.js", Collect(loaded));
  ASSERT_EQ(entered_future.wait_for(kTimeout), std::future_status::ready);
  auto stopped = std::make_shared<Results>();
  runtime_.Shutdown(Collect(stopped));
  release.set_value();
  ASSERT_TRUE(stopped->WaitFor(1));
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_EQ(loaded->Values().size(), 1u);
  EXPECT_EQ(loaded->Values().front().error, "RUNTIME_SHUTDOWN");
  for (auto domain : {Domain::kBTS, Domain::kMTS, Domain::kUI})
    EXPECT_FALSE(runtime_.IsReady(domain));
}

TEST_F(ProcessRuntimeTest, ExplicitShutdownDiscardsLoadConfiguration) {
  Initialize("");
  auto stopped = std::make_shared<Results>();
  runtime_.Shutdown(Collect(stopped));
  ASSERT_TRUE(stopped->WaitFor(1));
  EXPECT_EQ(Load("42").error, "RUNTIME_NOT_RUNNING");
  Initialize("");
  EXPECT_TRUE(Load("42").success);
}

TEST_F(ProcessRuntimeTest, FrameworkViewsAndLynxViewsContract) {
  InitializeWithInterceptor();
  auto session_queries = std::make_shared<std::atomic<int>>(0);
  RegisterView(101, "https://example.com/v101", 501, session_queries);
  OnRunner(platform_->GetTaskRunner(), [] {
    for (int i = 0; i < 260; ++i) {
      LynxViewRegistry::GetInstance().NotifyLifecycle(101, "pageUpdate", 0, "");
    }
    LynxViewRegistry::GetInstance().NotifyLifecycle(101, "error", 404, "boom");
  });
  OnRunner(runners_.bts, [] {});
  // Background view.created and lifecycle events must not query sessionId.
  EXPECT_EQ(session_queries->load(), 0);

  ASSERT_TRUE(Load("globalThis.tag = 'tool-1';").success);
  // list() returns lightweight summaries by default; get() includes lifecycle
  // by default and supports includeLifecycle / lifecycleLimit options.
  EXPECT_EQ(
      Value(Domain::kBTS,
            "(() => {"
            "const l = lynxViews.list();"
            "const byId = lynxViews.get('101');"
            "const bySid = lynxViews.getByDebugRouterSessionId(501);"
            "const fwSummary = hsrFramework.views.list();"
            "const fwFull = hsrFramework.views.list({includeLifecycle: true});"
            "const oneFull = hsrFramework.views.get('101');"
            "const oneSummary = hsrFramework.views.get('101', "
            "{includeLifecycle: false});"
            "const oneTail = hsrFramework.views.get('101', {lifecycleLimit: "
            "3});"
            "const sidTail = hsrFramework.views.getByDebugRouterSessionId(501, "
            "{lifecycleLimit: 2});"
            "const counts = hsrFramework.views.count();"
            "return [l.length, byId && byId.viewId, bySid && "
            "bySid.debugRouterSessionId, fwSummary.length, "
            "('lifecycle' in fwSummary[0]), fwSummary[0].lifecycleCount, "
            "fwFull[0].lifecycle.length, oneFull.lifecycle.length, "
            "('lifecycle' in oneSummary), oneTail.lifecycle.length, "
            "oneTail.lifecycle[2].name, sidTail.lifecycle.length, "
            "fwSummary[0].lastError.code, fwSummary[0].lastError.message, "
            "counts.live, counts.destroyed];"
            "})()"),
      "[1,\"101\",501,1,false,256,256,256,false,3,\"error\",2,404,\"boom\",1,"
      "0]");

  // Pending-archive window: unregister on platform while BTS event is blocked.
  {
    RunnerBlock block_bts(runners_.bts);
    OnRunner(platform_->GetTaskRunner(),
             [] { LynxViewRegistry::GetInstance().Unregister(101); });
    block_bts.Release();
  }
  OnRunner(runners_.bts, [] {});

  // Replace Tool and verify Framework View history survives LoadScript.
  ASSERT_TRUE(Load("globalThis.tag = 'tool-2';").success);
  EXPECT_EQ(
      Value(Domain::kBTS,
            "(() => {"
            "const live = hsrFramework.views.list();"
            "const all = hsrFramework.views.list({includeDestroyed: true});"
            "const bySid = hsrFramework.views.getByDebugRouterSessionId(501, "
            "{includeLifecycle: false});"
            "const counts = hsrFramework.views.count();"
            "return [live.length, all.length, all[0].viewId, all[0].available, "
            "all[0].url, all[0].debugRouterSessionId, ('lifecycle' in all[0]), "
            "bySid && bySid.viewId, bySid && bySid.lastError.code, "
            "('lifecycle' in bySid), counts.live, counts.destroyed];"
            "})()"),
      "[0,1,\"101\",false,\"https://example.com/v101\",501,false,\"101\",404,"
      "false,0,1]");

  // Destroyed ring buffer is bounded at 1024 entries and list({limit}) returns
  // only the latest entries in ascending seq order.
  OnRunner(platform_->GetTaskRunner(), [this] {
    for (int id = 200; id < 1230; ++id) {
      LynxViewRegistry::GetInstance().Register(
          id, std::make_shared<FakeLynxView>(commands_),
          {{"url", EncodeJsonString("https://example.com/v")}});
      LynxViewRegistry::GetInstance().Unregister(id);
    }
  });
  OnRunner(runners_.bts, [] {});
  EXPECT_EQ(
      Value(Domain::kBTS,
            "(() => {"
            "const counts = hsrFramework.views.count();"
            "const latest = hsrFramework.views.list({includeDestroyed: true, "
            "limit: 3});"
            "const empty = hsrFramework.views.list({includeDestroyed: true, "
            "limit: 0});"
            "const evicted = hsrFramework.views.get('101');"
            "const kept = hsrFramework.views.get('1229', {includeLifecycle: "
            "false});"
            "return [counts.live, counts.destroyed, latest.map(v => v.viewId), "
            "empty.length, evicted === null, kept && kept.viewId];"
            "})()"),
      "[0,1024,[\"1227\",\"1228\",\"1229\"],0,true,\"1229\"]");
}

TEST_F(ProcessRuntimeTest, ViewCreatedDoesNotReplayAndIsolatesHandlerErrors) {
  InitializeWithInterceptor();
  RegisterView(301, "https://example.com/existing");
  OnRunner(runners_.bts, [] {});

  ASSERT_TRUE(Load(R"(
    globalThis.seen = [];
    globalThis.thirdArgRejected = false;
    try {
      interceptor.on('view.created', () => {}, { replay: false });
    } catch (e) {
      globalThis.thirdArgRejected = e instanceof TypeError;
    }
    interceptor.on('view.created', () => { throw Error('first-failed'); });
    interceptor.on('view.created', async () => { throw Error('async-failed'); });
    interceptor.on('view.created', (v, secondArg) => {
      seen.push('h1:' + v.viewId + ':' + typeof secondArg);
    });
    interceptor.on('view.created', (v) => {
      seen.push('h2:' + v.viewId);
    });
    interceptor.observe('view.created', (v, secondArg) => {
      seen.push('h0:' + v.viewId + ':' + typeof secondArg);
    }, {priority: 'high'});
  )")
                  .success);
  OnRunner(runners_.bts, [] {});
  EXPECT_EQ(Value(Domain::kBTS, "[thirdArgRejected, seen]"), "[true,[]]");

  const auto before = Interceptor::FailureCount();
  RegisterView(302, "https://example.com/new");
  OnRunner(runners_.bts, [] {});
  EXPECT_EQ(Value(Domain::kBTS, "seen"),
            R"(["h0:302:undefined","h1:302:undefined","h2:302"])");
  EXPECT_EQ(Interceptor::FailureCount(), before + 2);
}

TEST_F(ProcessRuntimeTest, ReadyCallbackRunsAfterCommitToolActivatesBootstrap) {
  Interceptor::RegisterView(401);
  std::atomic<bool> saw_resource_handler_in_ready{false};
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(
      runners_,
      [ready, &saw_resource_handler_in_ready](Result result) {
        if (result.domain == "ui" && result.success) {
          saw_resource_handler_in_ready.store(
              Interceptor::HasResourceFetchHandler(401));
        }
        ready->Add(std::move(result));
      },
      &HostScriptInterceptorBindings::Create,
      "if (hsrFramework.domain === 'ui') {"
      "  interceptor.on('resource.fetch', (e, c) => c.proceed());"
      "}"));
  ASSERT_TRUE(ready->WaitFor(3));
  EXPECT_TRUE(saw_resource_handler_in_ready.load());
  Interceptor::DestroyView(401);
}

TEST_F(ProcessRuntimeTest,
       DebugDisableStopsActiveInterceptorsAndQueuedCommands) {
  InitializeWithInterceptor();
  RegisterView(501, "https://example.com/v501");
  Interceptor::RegisterView(501);
  ASSERT_TRUE(Load("interceptor.on('resource.fetch', (e, c) => "
                   "c.proceed({url: 'https://example.com/mocked'}));",
                   Domain::kUI)
                  .success);
  ASSERT_TRUE(
      Load("globalThis.v = lynxViews.get('501');", Domain::kBTS).success);

  {
    RunnerBlock block_platform(platform_->GetTaskRunner());
    EXPECT_EQ(Value(Domain::kBTS, "v.loadURL('https://example.com/queued')"),
              "true");
    tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
        tasm::DevToolState::ATTACHED);
    block_platform.Release();
  }
  Flush();
  EXPECT_TRUE(Commands().empty());

  InterceptResult res;
  OnRunner(runners_.ui, [&] {
    res = Interceptor::DispatchResourceFetch(501, "https://example.com/orig",
                                             "lazyBundle");
  });
  EXPECT_FALSE(res.patch.IsTable());
  EXPECT_FALSE(res.mock.IsTable());
  Interceptor::DestroyView(501);
}

TEST_F(ProcessRuntimeTest, ProviderGenerationAdvancesAcrossToolReplacement) {
  InitializeWithInterceptor();
  ASSERT_TRUE(Load("interceptor.on('jsb.callback', (e, c) => c.proceed());",
                   Domain::kBTS)
                  .success);
  uint64_t gen1 = 0;
  OnRunner(runners_.bts, [&] {
    auto p = Interceptor::Current({InterceptKind::kCallback}, Domain::kBTS);
    ASSERT_NE(p, nullptr);
    gen1 = p->Generation();
  });
  ASSERT_TRUE(Load("interceptor.on('jsb.callback', (e, c) => c.proceed());",
                   Domain::kBTS)
                  .success);
  uint64_t gen2 = 0;
  OnRunner(runners_.bts, [&] {
    auto p = Interceptor::Current({InterceptKind::kCallback}, Domain::kBTS);
    ASSERT_NE(p, nullptr);
    gen2 = p->Generation();
  });
  EXPECT_NE(gen1, 0u);
  EXPECT_NE(gen2, 0u);
  EXPECT_NE(gen1, gen2);
}

TEST_F(ProcessRuntimeTest, BtsJsbMockOmitsUndefinedCallbacks) {
  InitializeWithInterceptor();
  auto loaded = Load(R"(
    interceptor.on('jsb.call', (e, c) =>
      c.mock({ returnValue: 7, callbacks: undefined }));
  )");
  ASSERT_TRUE(loaded.success) << loaded.error;

  OnRunner(runners_.bts, [] {
    auto provider = Interceptor::Current({InterceptKind::kCall}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("module", lepus::Value("Example"));
    event.SetProperty("method", lepus::Value("syncCall"));
    event.SetProperty("args", lepus::Value(lepus::CArray::Create()));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    auto decision = provider->Dispatch(InterceptKind::kCall, event);
    ASSERT_FALSE(decision.failed);
    ASSERT_TRUE(decision.mock.IsTable());
    EXPECT_EQ(decision.mock.GetProperty("returnValue").Number(), 7);
    EXPECT_FALSE(decision.mock.Contains("callbacks"));
  });
}

}  // namespace
}  // namespace shell
}  // namespace lynx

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
#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/renderer/utils/devtool_state.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"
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
      std::shared_ptr<std::atomic<int>> session_queries = nullptr)
      : log_(std::move(log)),
        session_id_(session_id),
        session_queries_(std::move(session_queries)) {}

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

  std::shared_ptr<Results> Evaluate(Domain domain, const std::string& source,
                                    bool debug = false) {
    auto results = std::make_shared<Results>();
    runtime_.Evaluate(domain, source, "host-script-test.js", Collect(results),
                      debug);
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
  std::string Value(Domain domain, const std::string& source,
                    bool debug = false) {
    auto result = Evaluate(domain, source, debug)->Values().front();
    EXPECT_TRUE(result.success) << result.error;
    return result.value_json;
  }

  void RegisterView(
      base::LynxEntityId view, const std::string& url, int session_id = 0,
      std::shared_ptr<std::atomic<int>> session_queries = nullptr) {
    registered_.insert(view);
    OnRunner(platform_->GetTaskRunner(),
             [this, view, url, session_id,
              session_queries = std::move(session_queries)] {
               EXPECT_TRUE(LynxViewRegistry::GetInstance().Register(
                   view,
                   std::make_shared<FakeLynxView>(commands_, session_id,
                                                  session_queries),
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

TEST_F(ProcessRuntimeTest, StagedToolCannotInvokeSynchronousHostModules) {
  class CountingPlatformProxy final : public HostScriptPlatformProxy {
   public:
    std::optional<std::string> Query(const std::string& key,
                                     const std::string&) override {
      if (key != "hostScriptNativeModules.callSync") return std::nullopt;
      ++calls;
      return R"({"ok":true,"result":"called"})";
    }

    bool Dispatch(const std::string&, PlatformCommandPayload,
                  CommandCallback) override {
      return false;
    }

    std::atomic<int> calls{0};
  };
  struct ScopedPlatformProxy {
    ~ScopedPlatformProxy() {
      HostScriptPlatformRegistry::GetInstance().SetProxy(nullptr);
    }
  } reset_proxy;

  Initialize("");
  auto proxy = std::make_shared<CountingPlatformProxy>();
  HostScriptPlatformRegistry::GetInstance().SetProxy(proxy);
  EXPECT_EQ(Value(Domain::kBTS, "globalThis.previousTool = 42"), "42");

  auto failed = Load(R"(
    let code;
    try {
      hostScriptNativeModules.callSync('HostActions', 'changeState');
    } catch (error) {
      code = error.code;
    }
    throw new Error('failed candidate: ' + code);
  )");
  EXPECT_FALSE(failed.success);
  EXPECT_NE(failed.error.find("failed candidate: INVALID_STATE"),
            std::string::npos);
  EXPECT_EQ(proxy->calls.load(), 0);
  EXPECT_EQ(Value(Domain::kBTS, "previousTool"), "42");

  ASSERT_TRUE(Load("").success);
  EXPECT_EQ(
      Value(Domain::kBTS,
            "hostScriptNativeModules.callSync('HostActions', 'changeState')"),
      R"("called")");
  EXPECT_EQ(proxy->calls.load(), 1);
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

TEST_F(ProcessRuntimeTest, QueuedDevToolRequestsCheckDebugStateOnOwner) {
  Initialize("");
  EXPECT_EQ(Value(Domain::kBTS, "globalThis.debugValue = 'initial'"),
            "\"initial\"");
  RunnerBlock bts(runners_.bts);
  RunnerBlock mts(runners_.mts);
  auto evaluated = std::make_shared<Results>();
  runtime_.EvaluateForDevTool(Domain::kBTS, "debugValue = 'changed'", "eval.js",
                              Collect(evaluated), false);
  auto loaded = std::make_shared<Results>();
  runtime_.LoadScriptForDevTool("globalThis.loaded = true", "entry.js",
                                Collect(loaded), Domain::kMTS);

  tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
      tasm::DevToolState::ATTACHED);
  bts.Release();
  mts.Release();
  ASSERT_TRUE(evaluated->WaitFor(1));
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_EQ(evaluated->Values().front().error, "HSR_DEBUG_DISABLED");
  EXPECT_EQ(loaded->Values().front().error, "HSR_DEBUG_DISABLED");

  tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
      tasm::DevToolState::ENABLED);
  EXPECT_EQ(Value(Domain::kBTS, "debugValue"), "\"initial\"");
  EXPECT_EQ(Value(Domain::kMTS, "typeof loaded"), "\"undefined\"");
}

TEST_F(ProcessRuntimeTest, QueuedViewCommandCannotCrossARebind) {
  constexpr base::LynxEntityId kView = 1;
  RegisterView(kView, "");
  auto& registry = LynxViewRegistry::GetInstance();
  const uint64_t initial_generation = registry.GetGeneration(kView);
  ASSERT_GT(initial_generation, 0u);
  auto replacement_commands = std::make_shared<CommandLog>();
  auto result = std::make_shared<std::promise<std::string>>();
  auto completed = result->get_future();
  auto runner = platform_->GetTaskRunner();
  RunnerBlock blocked(runner);
  runner->PostTask([&registry, replacement_commands] {
    registry.Unregister(kView);
    EXPECT_TRUE(registry.Register(
        kView, std::make_shared<FakeLynxView>(replacement_commands)));
  });
  EXPECT_TRUE(registry.PostCommand(
      kView, "sendGlobalEvent", {R"({"name":"stale","params":"[]"})", {}}, {},
      [result](std::optional<std::string> error, std::optional<std::string>) {
        result->set_value(error.value_or(""));
      },
      initial_generation));
  blocked.Release();
  ASSERT_EQ(completed.wait_for(kTimeout), std::future_status::ready);
  EXPECT_EQ(completed.get(), kHostScriptErrInvalidState);
  EXPECT_TRUE(Commands().empty());
  EXPECT_TRUE(replacement_commands->Values().empty());
  EXPECT_FALSE(registry.IsRegistered(kView, initial_generation));
  EXPECT_FALSE(registry.PostCommand(
      kView, "sendGlobalEvent", {R"({"name":"staleAfter","params":"[]"})", {}},
      {}, {}, initial_generation));
  const uint64_t rebound_generation = registry.GetGeneration(kView);
  EXPECT_GT(rebound_generation, initial_generation);
  EXPECT_TRUE(registry.PostCommand(kView, "sendGlobalEvent",
                                   {R"({"name":"current","params":"[]"})", {}},
                                   {}, {}, rebound_generation));
  Flush();
  EXPECT_EQ(replacement_commands->Values(),
            (std::vector<std::string>{"sendGlobalEvent:current[]"}));
}

TEST_F(ProcessRuntimeTest, ReboundViewInvalidatesPreviousProxyInstance) {
  constexpr base::LynxEntityId kView = 1;
  RegisterView(kView, "https://example.com/old", 101);
  InitializeWithInterceptor();
  ASSERT_EQ(Value(Domain::kBTS, R"(
    globalThis.oldView = lynxViews.get('1');
    globalThis.oldEvents = [];
    globalThis.newEvents = [];
    globalThis.oldView.on('destroyed', () => globalThis.oldEvents.push('destroyed'));
    globalThis.oldView.on('loadSuccess', () => globalThis.oldEvents.push('loadSuccess'));
    [globalThis.oldView.url, globalThis.oldView.debugRouterSessionId]
  )"),
            R"(["https://example.com/old",101])");

  auto& registry = LynxViewRegistry::GetInstance();
  auto replacement_commands = std::make_shared<CommandLog>();
  OnRunner(platform_->GetTaskRunner(), [&] {
    registry.Unregister(kView);
    EXPECT_TRUE(registry.Register(
        kView, std::make_shared<FakeLynxView>(replacement_commands, 202),
        {{"url", R"("https://example.com/new")"}}));
  });
  Flush();

  EXPECT_EQ(
      Value(Domain::kBTS, R"(
    (() => {
      const oldProxy = globalThis.oldView;
      const newProxy = lynxViews.get('1');
      let oldSubscribeError = '';
      try {
        oldProxy.on('loadSuccess', () => {});
      } catch (e) {
        oldSubscribeError = e.code || String(e);
      }
      newProxy.on('destroyed', () => globalThis.newEvents.push('destroyed'));
      newProxy.on('loadSuccess', () => globalThis.newEvents.push('loadSuccess'));
      return [
        oldProxy !== newProxy,
        oldProxy.available,
        oldProxy.url,
        oldProxy.debugRouterSessionId,
        oldProxy.updateMetaData({ updateData: { stale: 1 } }),
        oldProxy.sendGlobalEvent('staleEvent'),
        oldSubscribeError,
        newProxy.available,
        newProxy.url,
        newProxy.debugRouterSessionId,
        newProxy.updateMetaData({ updateData: { fresh: 2 } }),
        newProxy.sendGlobalEvent('freshEvent'),
        globalThis.oldEvents,
      ];
    })()
  )"),
      R"([true,false,"",null,false,false,"INVALID_STATE",true,"https://example.com/new",202,true,true,["destroyed"]])");

  OnRunner(platform_->GetTaskRunner(),
           [&] { registry.NotifyLifecycle(kView, "loadSuccess"); });
  Flush();

  EXPECT_EQ(Value(Domain::kBTS, "[globalThis.oldEvents, globalThis.newEvents]"),
            R"([["destroyed"],["loadSuccess"]])");
  EXPECT_TRUE(Commands().empty());
  EXPECT_EQ(replacement_commands->Values(),
            (std::vector<std::string>{R"(updateMetaData:{"fresh":2})",
                                      "sendGlobalEvent:freshEvent[]"}));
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

TEST_F(ProcessRuntimeTest, DebugScriptsTracksLoadEvaluateRunOnThreadAndErrors) {
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(runners_, Collect(ready),
                                  &HostScriptInterceptorBindings::Create,
                                  "globalThis.booted = 1;"));
  ASSERT_TRUE(ready->WaitFor(3));
  for (const auto& r : ready->Values()) ASSERT_TRUE(r.success);

  ASSERT_TRUE(Load("globalThis.v = 1;", Domain::kBTS).success);
  auto failed_load = Load("throw Error('load-boom');", Domain::kBTS);
  ASSERT_FALSE(failed_load.success);

  ASSERT_TRUE(
      Evaluate(Domain::kBTS, "globalThis.v = 2;")->Values().front().success);
  auto failed_eval =
      Evaluate(Domain::kBTS, "globalThis.v = 3; throw Error('eval-boom');")
          ->Values()
          .front();
  ASSERT_FALSE(failed_eval.success);
  EXPECT_EQ(Value(Domain::kBTS, "v"), "3");

  // Trigger a cross-thread evaluation on UI domain and wait for it.
  ASSERT_TRUE(
      Evaluate(Domain::kBTS,
               "__hostScriptThread.runOnUIThread('globalThis.uiFlag = 42;'); "
               "1;")
          ->Values()
          .front()
          .success);
  EXPECT_EQ(Value(Domain::kUI, "uiFlag"), "42");

  // Inspect BTS script history with debug=true so the query omits itself.
  auto bts_json = Value(Domain::kBTS, "hsrFramework.debug.scripts()", true);
  rapidjson::Document bts;
  bts.Parse(bts_json.c_str());
  ASSERT_FALSE(bts.HasParseError());
  ASSERT_TRUE(bts.IsObject());
  EXPECT_STREQ(bts["domain"].GetString(), "bts");
  const int64_t active_tool_id = bts["activeToolId"].GetInt64();
  EXPECT_GT(active_tool_id, 0);
  EXPECT_EQ(bts["dropped"].GetInt(), 0);
  const auto& items = bts["items"];
  // Expected BTS entries (in order):
  // 1: bootstrap (initial)
  // 2: bootstrap (during successful Load), 3: loadScript (ok)
  // 4: bootstrap (during failed Load), 5: loadScript (failed, uncommitted)
  // 6: evaluate (v = 2, ok)
  // 7: evaluate (v = 3 + throw, failed)
  // 8: evaluate (v, ok)
  // 9: evaluate (runOnUIThread, ok)
  ASSERT_EQ(items.Size(), 9u);
  EXPECT_STREQ(items[0]["op"].GetString(), "bootstrap");
  EXPECT_TRUE(items[0]["committed"].GetBool());
  EXPECT_STREQ(items[0]["status"].GetString(), "ok");
  EXPECT_STREQ(items[0]["url"].GetString(), "host-script-bootstrap.js");

  EXPECT_STREQ(items[2]["op"].GetString(), "loadScript");
  EXPECT_TRUE(items[2]["committed"].GetBool());
  EXPECT_STREQ(items[2]["status"].GetString(), "ok");
  EXPECT_EQ(items[2]["toolId"].GetInt64(), active_tool_id);
  EXPECT_NE(items[2]["toolId"].GetInt64(), items[2]["prevToolId"].GetInt64());

  EXPECT_STREQ(items[4]["op"].GetString(), "loadScript");
  EXPECT_FALSE(items[4]["committed"].GetBool());
  EXPECT_STREQ(items[4]["status"].GetString(), "failed");
  EXPECT_NE(std::string(items[4]["error"].GetString()).find("load-boom"),
            std::string::npos);

  EXPECT_STREQ(items[5]["op"].GetString(), "evaluate");
  EXPECT_TRUE(items[5]["committed"].GetBool());
  EXPECT_STREQ(items[5]["status"].GetString(), "ok");
  EXPECT_EQ(items[5]["toolId"].GetInt64(), active_tool_id);

  EXPECT_STREQ(items[6]["op"].GetString(), "evaluate");
  EXPECT_TRUE(items[6]["committed"].GetBool());
  EXPECT_STREQ(items[6]["status"].GetString(), "failed");
  EXPECT_NE(std::string(items[6]["error"].GetString()).find("eval-boom"),
            std::string::npos);

  // Verify on-demand full source lookup (found and missing).
  const int load_entry_id = items[2]["entryId"].GetInt();
  auto src_json = Value(
      Domain::kBTS,
      "hsrFramework.debug.scriptSource(" + std::to_string(load_entry_id) + ")",
      true);
  rapidjson::Document src;
  src.Parse(src_json.c_str());
  ASSERT_FALSE(src.HasParseError());
  EXPECT_TRUE(src["found"].GetBool());
  EXPECT_STREQ(src["op"].GetString(), "loadScript");
  EXPECT_STREQ(src["source"].GetString(), "globalThis.v = 1;");
  EXPECT_EQ(src["sourceLength"].GetInt(), 17);

  auto missing_json =
      Value(Domain::kBTS, "hsrFramework.debug.scriptSource(99999)", true);
  rapidjson::Document missing;
  missing.Parse(missing_json.c_str());
  ASSERT_FALSE(missing.HasParseError());
  EXPECT_FALSE(missing["found"].GetBool());
  EXPECT_EQ(missing["entryId"].GetInt(), 99999);

  // Verify UI domain recorded runOnThread.
  auto ui_json = Value(Domain::kUI,
                       "hsrFramework.debug.scripts({op: 'runOnThread'})", true);
  rapidjson::Document ui;
  ui.Parse(ui_json.c_str());
  ASSERT_FALSE(ui.HasParseError());
  EXPECT_STREQ(ui["domain"].GetString(), "ui");
  ASSERT_EQ(ui["items"].Size(), 1u);
  EXPECT_STREQ(ui["items"][0]["op"].GetString(), "runOnThread");
  EXPECT_STREQ(ui["items"][0]["status"].GetString(), "ok");
}

TEST_F(ProcessRuntimeTest,
       DebugScriptsPersistsAcrossReloadFiltersAndHonorsDebugFlag) {
  InitializeWithInterceptor();
  ASSERT_TRUE(Load("globalThis.tag = 'tool-1';", Domain::kBTS).success);
  ASSERT_TRUE(
      Evaluate(Domain::kBTS, "globalThis.a = 1;")->Values().front().success);
  ASSERT_TRUE(Load("globalThis.tag = 'tool-2';", Domain::kBTS).success);

  // debug=true omits diagnostic evaluations from history without advancing
  // entryId, including compound expressions, '=' / ';' literals, and views
  // polling.
  auto first_json = Value(Domain::kBTS, "hsrFramework.debug.scripts()", true);
  auto second_json = Value(Domain::kBTS, "hsrFramework.debug.scripts()", true);
  EXPECT_EQ(first_json, second_json);
  Value(Domain::kBTS,
        "(() => ({ views: hsrFramework.views.count(), "
        "scripts: hsrFramework.debug.scripts({limit: 2}).items, "
        "hint: 'a=1;b=2' }))()",
        true);
  Value(Domain::kBTS, "hsrFramework.views.list()", true);

  rapidjson::Document before;
  before.Parse(first_json.c_str());
  ASSERT_FALSE(before.HasParseError());
  const auto& before_items = before["items"];
  ASSERT_EQ(before_items.Size(), 3u);
  const int last_id_before = before_items[2]["entryId"].GetInt();
  EXPECT_EQ(before_items[2]["prevToolId"].GetInt64(),
            before_items[0]["toolId"].GetInt64());
  EXPECT_EQ(before["activeToolId"].GetInt64(),
            before_items[2]["toolId"].GetInt64());

  // Default debug=false records the evaluation with the next consecutive
  // entryId, even if it calls hsrFramework.debug.scripts().
  ASSERT_TRUE(
      Evaluate(Domain::kBTS, "globalThis.snap = hsrFramework.debug.scripts();")
          ->Values()
          .front()
          .success);
  auto after_json = Value(Domain::kBTS, "hsrFramework.debug.scripts()", true);
  rapidjson::Document after;
  after.Parse(after_json.c_str());
  ASSERT_FALSE(after.HasParseError());
  ASSERT_EQ(after["items"].Size(), 4u);
  EXPECT_EQ(after["items"][3]["entryId"].GetInt(), last_id_before + 1);
  EXPECT_STREQ(after["items"][3]["op"].GetString(), "evaluate");

  // Verify op, status, and limit filters (including limit: 0).
  auto loads_json =
      Value(Domain::kBTS,
            "hsrFramework.debug.scripts({op: 'loadScript', limit: 1})", true);
  rapidjson::Document loads;
  loads.Parse(loads_json.c_str());
  ASSERT_FALSE(loads.HasParseError());
  ASSERT_EQ(loads["items"].Size(), 1u);
  EXPECT_STREQ(loads["items"][0]["sourcePreview"].GetString(),
               "globalThis.tag = 'tool-2';");

  auto empty_json =
      Value(Domain::kBTS, "hsrFramework.debug.scripts({limit: 0})", true);
  rapidjson::Document empty;
  empty.Parse(empty_json.c_str());
  ASSERT_FALSE(empty.HasParseError());
  EXPECT_EQ(empty["total"].GetInt(), 4);
  EXPECT_EQ(empty["items"].Size(), 0u);
}

TEST_F(ProcessRuntimeTest, DebugTracesPersistsAcrossReloadAndLinksSourceEntry) {
  InitializeWithInterceptor();
  ASSERT_TRUE(Load(R"(
    interceptor.on('jsb.call', function fromLoad(e, c) {
      return c.next({ args: ['from-load'] });
    }, { priority: 'high' });
  )",
                   Domain::kBTS)
                  .success);
  ASSERT_TRUE(Evaluate(Domain::kBTS, R"(
    interceptor.on('jsb.call', function fromEval(e, c) {
      return c.proceed();
    });
  )")
                  ->Values()
                  .front()
                  .success);

  OnRunner(runners_.bts, [] {
    auto provider = Interceptor::Current({InterceptKind::kCall}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("invocationId", lepus::Value("inv-reload"));
    event.SetProperty("module", lepus::Value("Example"));
    event.SetProperty("method", lepus::Value("ping"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    auto decision = provider->Dispatch(InterceptKind::kCall, event);
    ASSERT_FALSE(decision.failed);
  });

  // Reload the Tool Realm and confirm prior traces survive with their original
  // toolId and script entryId links intact.
  ASSERT_TRUE(Load("globalThis.reloaded = true;", Domain::kBTS).success);

  auto snap_json = Value(Domain::kBTS,
                         "({ scripts: hsrFramework.debug.scripts(), traces: "
                         "hsrFramework.debug.traces() })",
                         true);
  rapidjson::Document snap;
  snap.Parse(snap_json.c_str());
  ASSERT_FALSE(snap.HasParseError());

  const auto& scripts = snap["scripts"]["items"];
  ASSERT_EQ(scripts.Size(), 3u);
  const int load1_id = scripts[0]["entryId"].GetInt();
  const int eval1_id = scripts[1]["entryId"].GetInt();
  const int64_t tool1_id = scripts[0]["toolId"].GetInt64();
  const int64_t tool2_id = scripts[2]["toolId"].GetInt64();
  EXPECT_NE(tool1_id, tool2_id);

  const auto& traces_res = snap["traces"];
  EXPECT_STREQ(traces_res["domain"].GetString(), "bts");
  EXPECT_EQ(traces_res["activeToolId"].GetInt64(), tool2_id);
  ASSERT_EQ(traces_res["items"].Size(), 1u);
  const auto& t = traces_res["items"][0];
  EXPECT_EQ(t["traceId"].GetInt(), 1);
  EXPECT_EQ(t["toolId"].GetInt64(), tool1_id);
  EXPECT_STREQ(t["event"].GetString(), "jsb.call");
  EXPECT_STREQ(t["invocationId"].GetString(), "inv-reload");
  EXPECT_STREQ(t["finalOutcome"].GetString(), "patched");
  ASSERT_EQ(t["steps"].Size(), 2u);
  EXPECT_EQ(t["steps"][0]["sourceEntryId"].GetInt(), load1_id);
  EXPECT_STREQ(t["steps"][0]["name"].GetString(), "fromLoad");
  EXPECT_STREQ(t["steps"][0]["action"].GetString(), "next");
  EXPECT_EQ(t["steps"][1]["sourceEntryId"].GetInt(), eval1_id);
  EXPECT_STREQ(t["steps"][1]["name"].GetString(), "fromEval");
  EXPECT_STREQ(t["steps"][1]["action"].GetString(), "proceed");

  // Confirm debug=true traces() read did not pollute scripts().
  auto scripts_after_json =
      Value(Domain::kBTS, "hsrFramework.debug.scripts()", true);
  rapidjson::Document scripts_after;
  scripts_after.Parse(scripts_after_json.c_str());
  ASSERT_FALSE(scripts_after.HasParseError());
  EXPECT_EQ(scripts_after["items"].Size(), 3u);
}

TEST_F(ProcessRuntimeTest,
       DebugPassiveTracingColdStartCreateAndInterceptorsLifecycle) {
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(runners_, Collect(ready),
                                  &HostScriptInterceptorBindings::Create, "",
                                  ProcessRuntime::InitializationMode::kLazy));

  // On UI owner thread, InitializeBindings() initializes synchronously so
  // cold-start view.create is captured passively before any script loads.
  OnRunner(runners_.ui, [this] {
    EXPECT_EQ(Interceptor::Current({InterceptKind::kCreate}, Domain::kUI),
              nullptr);
    runtime_.InitializeBindings();
    auto provider = Interceptor::Current({InterceptKind::kCreate}, Domain::kUI);
    ASSERT_NE(provider, nullptr);
    EXPECT_FALSE(provider->HasHandlers(InterceptKind::kCreate));
    EXPECT_TRUE(provider->IsTraceEnabled(InterceptKind::kCreate));

    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value(""));
    lepus::Value req(lepus::Dictionary::Create());
    req.SetProperty("url", lepus::Value("https://cold-start.example"));
    event.SetProperty("request", req);
    auto decision = provider->Dispatch(InterceptKind::kCreate, event);
    EXPECT_FALSE(decision.failed);
    EXPECT_FALSE(decision.patch.IsTable());
  });
  ASSERT_TRUE(ready->WaitFor(3));

  auto cold_json =
      Value(Domain::kUI,
            "({ traces: hsrFramework.debug.traces(), interceptors: "
            "hsrFramework.debug.interceptors() })",
            true);
  rapidjson::Document cold;
  cold.Parse(cold_json.c_str());
  ASSERT_FALSE(cold.HasParseError());
  EXPECT_EQ(cold["interceptors"]["total"].GetInt(), 0);
  ASSERT_EQ(cold["traces"]["items"].Size(), 1u);
  const auto& t = cold["traces"]["items"][0];
  EXPECT_STREQ(t["event"].GetString(), "view.create");
  EXPECT_GT(t["toolId"].GetInt64(), 0);
  EXPECT_EQ(t["toolId"].GetInt64(), cold["traces"]["activeToolId"].GetInt64());
  EXPECT_STREQ(t["finalOutcome"].GetString(), "original");
  EXPECT_EQ(t["steps"].Size(), 0u);
  EXPECT_STREQ(t["inputPreview"]["url"].GetString(),
               "https://cold-start.example");

  // Load a script with handlers and confirm interceptors() reflects them, then
  // reload to an empty script and confirm active interceptors clear.
  ASSERT_TRUE(Load(R"(
    interceptor.on('view.create', function onCreate(e, c) {
      return c.proceed();
    });
    interceptor.observe('view.create', function obsCreate(e) {});
  )",
                   Domain::kUI)
                  .success);
  auto active_json =
      Value(Domain::kUI, "hsrFramework.debug.interceptors()", true);
  rapidjson::Document active_doc;
  active_doc.Parse(active_json.c_str());
  ASSERT_FALSE(active_doc.HasParseError());
  ASSERT_EQ(active_doc["items"].Size(), 2u);
  EXPECT_STREQ(active_doc["items"][0]["name"].GetString(), "onCreate");
  EXPECT_FALSE(active_doc["items"][0]["observe"].GetBool());
  EXPECT_STREQ(active_doc["items"][1]["name"].GetString(), "obsCreate");
  EXPECT_TRUE(active_doc["items"][1]["observe"].GetBool());

  ASSERT_TRUE(Load("globalThis.clean = 1;", Domain::kUI).success);
  auto cleared_json =
      Value(Domain::kUI, "hsrFramework.debug.interceptors()", true);
  rapidjson::Document cleared_doc;
  cleared_doc.Parse(cleared_json.c_str());
  ASSERT_FALSE(cleared_doc.HasParseError());
  EXPECT_EQ(cleared_doc["total"].GetInt(), 0);
}

TEST_F(ProcessRuntimeTest, DebugSetTracingAppliesProcessWideAcrossDomains) {
  struct ResetTracing {
    ~ResetTracing() { Interceptor::SetTracingEnabled(true); }
  } reset;

  InitializeWithInterceptor();
  ASSERT_TRUE(Load(R"(
    interceptor.on('jsb.call', (e, c) => c.proceed({ args: ['patched'] }));
  )",
                   Domain::kBTS)
                  .success);

  // Turning off tracing from UI immediately disables active tracing on BTS.
  EXPECT_EQ(Value(Domain::kUI, "hsrFramework.debug.setTracing(false)", true),
            "false");
  OnRunner(runners_.bts, [] {
    auto provider = Interceptor::Current({InterceptKind::kCall}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("module", lepus::Value("Example"));
    event.SetProperty("method", lepus::Value("ping"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    auto decision = provider->Dispatch(InterceptKind::kCall, event);
    ASSERT_FALSE(decision.failed);
    EXPECT_EQ(decision.patch.GetProperty("args").GetProperty(0u).StdString(),
              "patched");
  });

  auto off_json = Value(Domain::kBTS, "hsrFramework.debug.traces()", true);
  rapidjson::Document off_doc;
  off_doc.Parse(off_json.c_str());
  ASSERT_FALSE(off_doc.HasParseError());
  EXPECT_FALSE(off_doc["tracing"].GetBool());
  EXPECT_EQ(off_doc["total"].GetInt(), 0);

  // Turning tracing back on from UI resumes recording on BTS.
  EXPECT_EQ(Value(Domain::kUI, "hsrFramework.debug.setTracing(true)", true),
            "true");
  OnRunner(runners_.bts, [] {
    auto provider = Interceptor::Current({InterceptKind::kCall}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("module", lepus::Value("Example"));
    event.SetProperty("method", lepus::Value("ping"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    ASSERT_FALSE(provider->Dispatch(InterceptKind::kCall, event).failed);
  });

  auto on_json = Value(Domain::kBTS, "hsrFramework.debug.traces()", true);
  rapidjson::Document on_doc;
  on_doc.Parse(on_json.c_str());
  ASSERT_FALSE(on_doc.HasParseError());
  EXPECT_TRUE(on_doc["tracing"].GetBool());
  EXPECT_EQ(on_doc["total"].GetInt(), 1);

  // Failed loadScript must roll back staged setTracing(false) without mutating
  // process-wide tracing state; a succeeding loadScript applies it on commit.
  auto failed_load = Load(
      "hsrFramework.debug.setTracing(false); throw new Error('load-fail');",
      Domain::kUI);
  ASSERT_FALSE(failed_load.success);
  EXPECT_TRUE(Interceptor::IsTracingEnabled());
  {
    auto ui_json = Value(Domain::kUI, "hsrFramework.debug.traces()", true);
    rapidjson::Document ui_doc;
    ui_doc.Parse(ui_json.c_str());
    ASSERT_FALSE(ui_doc.HasParseError());
    EXPECT_TRUE(ui_doc["tracing"].GetBool());
  }

  ASSERT_TRUE(
      Load("hsrFramework.debug.setTracing(false);", Domain::kUI).success);
  EXPECT_FALSE(Interceptor::IsTracingEnabled());
}

TEST_F(ProcessRuntimeTest, InterruptsStuckLoadScriptAndEvaluate) {
  Initialize("");
  ASSERT_TRUE(Load("globalThis.preserved = 'ok';").success);

  // Interrupt an infinite loop inside LoadScript and verify recovery.
  auto allow_load = std::make_shared<std::atomic<bool>>(true);
  auto loaded = std::make_shared<Results>();
  runtime_.LoadScript(
      "while (true) {}", "stuck-load.js", Collect(loaded), Domain::kBTS,
      [allow_load](ProcessRuntime::LoadStage) { return allow_load->load(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  allow_load->store(false);
  ASSERT_TRUE(loaded->WaitFor(1));
  EXPECT_FALSE(loaded->Values().front().success);
  EXPECT_EQ(loaded->Values().front().error, "RUNTIME_LOAD_CANCELLED");

  // Previous tool survives and subsequent loads do not see RUNTIME_LOADING.
  EXPECT_EQ(Value(Domain::kBTS, "globalThis.preserved"), "\"ok\"");
  ASSERT_TRUE(Load("globalThis.afterRecover = 42;").success);
  EXPECT_EQ(Value(Domain::kBTS, "globalThis.afterRecover"), "42");

  // Interrupt an infinite loop inside Evaluate on MTS and verify recovery.
  auto allow_eval = std::make_shared<std::atomic<bool>>(true);
  auto evaluated = std::make_shared<Results>();
  runtime_.Evaluate(Domain::kMTS, "while (true) {}", "stuck-eval.js",
                    Collect(evaluated), false,
                    [allow_eval]() { return allow_eval->load(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  allow_eval->store(false);
  ASSERT_TRUE(evaluated->WaitFor(1));
  EXPECT_FALSE(evaluated->Values().front().success);
  EXPECT_EQ(evaluated->Values().front().error, "RUNTIME_LOAD_CANCELLED");
  EXPECT_EQ(Value(Domain::kMTS, "1 + 2"), "3");
}

TEST_F(ProcessRuntimeTest, DualNamespaceControlLifecycleIsolationAndGuards) {
  static constexpr const char* kControlJs = R"((() => {
    const p = globalThis.__ctrlPort;
    const active = { default: 0, 'agent-lynx': 0 };
    const ensure = (ns, boot, id = 0) => {
      if (active[ns]) return { ok: true, toolId: active[ns] };
      const c = p.dispatch('realm.create', { toolId: id, namespace: ns });
      if (!c.ok) return c;
      if (boot) {
        const b = p.dispatch('realm.eval', {
          toolId: c.toolId, source: boot, url: 'host-script-bootstrap.js', mode: 1
        });
        if (!b.ok) {
          if (!b.shutdown) p.dispatch('realm.destroy', { toolId: c.toolId });
          return b;
        }
      }
      const cm = p.dispatch('realm.commit', {
        toolId: c.toolId, prevToolId: 0, namespace: ns
      });
      if (!cm.ok) {
        if (!cm.shutdown) p.dispatch('realm.destroy', { toolId: c.toolId });
        return cm;
      }
      active[ns] = c.toolId;
      return { ok: true, toolId: c.toolId };
    };
    p.setCallbacks(null, null, null, (req) => {
      const ns = req.namespace === 'agent-lynx' ? 'agent-lynx' : 'default';
      if (req.op === 'ensure') return ensure(ns, req.bootstrap);
      if (req.op === 'evaluate' || req.op === 'runOnThread') {
        if (!active[ns]) {
          const e = ensure(ns, req.bootstrap);
          if (!e.ok) return e;
        }
        if (req.id && active[ns] !== req.id) {
          return { ok: false, toolId: active[ns], error: 'TARGET_RUNTIME_DETACHED' };
        }
        return p.dispatch('realm.eval', {
          toolId: active[ns], source: req.source, url: req.url, mode: 0
        });
      }
      if (req.op === 'replace') {
        const prev = active[ns] || 0;
        const c = p.dispatch('realm.create', { toolId: req.id, namespace: ns });
        if (!c.ok) return c;
        const tid = c.toolId;
        const abort = (r) => {
          if (!r.shutdown) p.dispatch('realm.destroy', { toolId: tid });
          return r;
        };
        if (req.bootstrap) {
          const b = p.dispatch('realm.eval', {
            toolId: tid, source: req.bootstrap, url: 'host-script-bootstrap.js', mode: 1
          });
          if (!b.ok) return abort(b);
        }
        if (req.url) {
          const l = p.dispatch('realm.eval', {
            toolId: tid, source: req.source, url: req.url, mode: 2
          });
          if (!l.ok) return abort(l);
        }
        const cm = p.dispatch('realm.commit', {
          toolId: tid, prevToolId: prev, namespace: ns
        });
        if (!cm.ok) return abort(cm);
        if (prev && prev !== tid) p.dispatch('realm.destroy', { toolId: prev });
        active[ns] = tid;
        return { ok: true, toolId: tid };
      }
      return { ok: false, error: 'INVALID_ARGUMENT' };
    });
  })())";

  class ControlBindings final : public ProcessRuntime::RuntimeBindings {
   public:
    explicit ControlBindings(
        std::shared_ptr<std::array<HostScriptBridge*, 3>> bridges)
        : bridges_(std::move(bridges)) {}

    bool Attach(base::UnsafeWeakPtr<runtime::js::Runtime>,
                fml::RefPtr<fml::TaskRunner>,
                ProcessRuntime::RealmAccess access) override {
      if (access.is_framework && access.bridge) {
        auto env = access.bridge->Env();
        Napi::ContextScope ctx(env);
        Napi::HandleScope scope(env);
        env.Global().Set("__ctrlPort", access.bridge->CreateObject());
        env.RunScript(kControlJs);
        if (env.IsExceptionPending()) {
          env.GetAndClearPendingException();
          return false;
        }
      }
      return true;
    }

   private:
    std::shared_ptr<std::array<HostScriptBridge*, 3>> bridges_;
  };

  auto bridges = std::make_shared<std::array<HostScriptBridge*, 3>>();
  auto ready = std::make_shared<Results>();
  ASSERT_TRUE(runtime_.Initialize(
      runners_, Collect(ready),
      [bridges](Domain d) -> std::unique_ptr<ProcessRuntime::RuntimeBindings> {
        class DomainControlBindings final
            : public ProcessRuntime::RuntimeBindings {
         public:
          DomainControlBindings(
              Domain dom, std::shared_ptr<std::array<HostScriptBridge*, 3>> b)
              : dom_(dom), b_(std::move(b)) {}
          bool Attach(base::UnsafeWeakPtr<runtime::js::Runtime> rt,
                      fml::RefPtr<fml::TaskRunner> runner,
                      ProcessRuntime::RealmAccess access) override {
            if (access.is_framework && access.bridge) {
              (*b_)[HostScriptDomainIndex(dom_)] = access.bridge;
            }
            return ControlBindings(b_).Attach(rt, std::move(runner), access);
          }

         private:
          Domain dom_;
          std::shared_ptr<std::array<HostScriptBridge*, 3>> b_;
        };
        return std::make_unique<DomainControlBindings>(d, bridges);
      },
      "globalThis.boot = 'ok';"));
  ASSERT_TRUE(ready->WaitFor(3));
  for (const auto& r : ready->Values()) ASSERT_TRUE(r.success) << r.error;

  auto load_ns = [&](const std::string& src, Domain d, const std::string& ns,
                     ProcessRuntime::LoadGuard g = {}) {
    auto res = std::make_shared<Results>();
    runtime_.LoadScript(src, "entry.js", Collect(res), d, std::move(g), ns);
    EXPECT_TRUE(res->WaitFor(1));
    return res->Values().front();
  };
  auto eval_ns = [&](Domain d, const std::string& src, const std::string& ns,
                     bool debug = false) {
    auto res = std::make_shared<Results>();
    runtime_.Evaluate(d, src, "eval.js", Collect(res), debug, {}, ns);
    EXPECT_TRUE(res->WaitFor(1));
    return res->Values().front();
  };

  // Load both namespaces on BTS and confirm independent globals + rollback +
  // LoadGuard cancellation at both kStart and kCommit.
  ASSERT_TRUE(
      load_ns("globalThis.tag = 'def-1';", Domain::kBTS, "default").success);
  auto ag1 = load_ns("globalThis.tag = 'agent-1';", Domain::kBTS, "agent-lynx");
  ASSERT_TRUE(ag1.success) << ag1.error;
  EXPECT_EQ(eval_ns(Domain::kBTS, "[boot, tag]", "default").value_json,
            "[\"ok\",\"def-1\"]");
  EXPECT_EQ(eval_ns(Domain::kBTS, "[boot, tag]", "agent-lynx").value_json,
            "[\"ok\",\"agent-1\"]");

  // Reloading default leaves agent-lynx intact.
  ASSERT_TRUE(
      load_ns("globalThis.tag = 'def-2';", Domain::kBTS, "default").success);
  EXPECT_EQ(eval_ns(Domain::kBTS, "tag", "default").value_json, "\"def-2\"");
  EXPECT_EQ(eval_ns(Domain::kBTS, "tag", "agent-lynx").value_json,
            "\"agent-1\"");

  // Failed candidate load and LoadGuard cancellations roll back cleanly.
  EXPECT_FALSE(load_ns("globalThis.tag = 'bad'; throw new Error('boom');",
                       Domain::kBTS, "agent-lynx")
                   .success);
  EXPECT_EQ(
      load_ns("globalThis.tag = 'cancel-start';", Domain::kBTS, "agent-lynx",
              [](ProcessRuntime::LoadStage s) {
                return s != ProcessRuntime::LoadStage::kStart;
              })
          .error,
      "RUNTIME_LOAD_CANCELLED");
  EXPECT_EQ(
      load_ns("globalThis.tag = 'cancel-commit';", Domain::kBTS, "agent-lynx",
              [](ProcessRuntime::LoadStage s) {
                return s != ProcessRuntime::LoadStage::kCommit;
              })
          .error,
      "RUNTIME_LOAD_CANCELLED");
  EXPECT_EQ(eval_ns(Domain::kBTS, "tag", "agent-lynx").value_json,
            "\"agent-1\"");

  // Per-namespace IsLoading blocks same-namespace Evaluate without blocking
  // the sibling namespace.
  auto pending_load = std::make_shared<Results>();
  auto blocked_agent = std::make_shared<Results>();
  auto allowed_default = std::make_shared<Results>();
  {
    RunnerBlock hold(runners_.bts);
    runtime_.LoadScript("globalThis.tag = 'agent-2';", "entry.js",
                        Collect(pending_load), Domain::kBTS, {}, "agent-lynx");
    runtime_.Evaluate(Domain::kBTS, "tag", "eval.js", Collect(blocked_agent),
                      false, {}, "agent-lynx");
    runtime_.Evaluate(Domain::kBTS, "tag", "eval.js", Collect(allowed_default),
                      false, {}, "default");
  }
  ASSERT_TRUE(blocked_agent->WaitFor(1));
  EXPECT_EQ(blocked_agent->Values().front().error, "RUNTIME_LOADING");
  ASSERT_TRUE(pending_load->WaitFor(1));
  EXPECT_TRUE(pending_load->Values().front().success);
  ASSERT_TRUE(allowed_default->WaitFor(1));
  EXPECT_TRUE(allowed_default->Values().front().success);
  EXPECT_EQ(allowed_default->Values().front().value_json, "\"def-2\"");

  // Two concurrent RunOnThread calls onto an uninitialized lazy agent-lynx UI
  // realm both succeed on the lazily created sub-realm.
  auto ui1 = std::make_shared<Results>();
  auto ui2 = std::make_shared<Results>();
  {
    RunnerBlock hold(runners_.ui);
    runtime_.RunOnThread(Domain::kUI,
                         "globalThis.seq = (globalThis.seq || 0) + 1", "r1.js",
                         Collect(ui1), {}, "agent-lynx");
    runtime_.RunOnThread(Domain::kUI,
                         "[boot, (globalThis.seq = (globalThis.seq || 0) + 1)]",
                         "r2.js", Collect(ui2), {}, "agent-lynx");
  }
  ASSERT_TRUE(ui1->WaitFor(1));
  ASSERT_TRUE(ui2->WaitFor(1));
  EXPECT_EQ(ui1->Values().front().value_json, "1");
  EXPECT_EQ(ui2->Values().front().value_json, "[\"ok\",2]");

  // Bridge thread.eval forwards namespace to ProcessRuntime::RunOnThread.
  auto bridge_eval = std::make_shared<std::promise<std::string>>();
  auto bridge_future = bridge_eval->get_future();
  runners_.bts->PostTask([&bridges, bridge_eval,
                          tid = pending_load->Values().front().runtime_id] {
    auto* br = (*bridges)[HostScriptDomainIndex(Domain::kBTS)];
    auto env = br->Env();
    Napi::ContextScope ctx(env);
    Napi::HandleScope scope(env);
    env.Global().Set("__done",
                     Napi::Function::New(
                         env,
                         [](const Napi::CallbackInfo& info) -> Napi::Value {
                           static_cast<std::promise<std::string>*>(info.Data())
                               ->set_value(info[0].ToString().Utf8Value());
                           return info.Env().Undefined();
                         },
                         "__done", bridge_eval.get()));
    std::string js =
        "__ctrlPort.dispatch('thread.eval', { domain: 'ui', source: 'seq + 40',"
        " url: 'te.js', toolId: " +
        std::to_string(tid) +
        ", namespace: 'agent-lynx' }, (err, res) => __done(res && res.valueJson"
        " ? res.valueJson : String(err)));";
    env.RunScript(js.c_str());
  });
  ASSERT_EQ(bridge_future.wait_for(kTimeout), std::future_status::ready);
  EXPECT_EQ(bridge_future.get(), "42");

  // Debug evaluation lazily ensures agent-lynx when needed (tested on MTS
  // after verifying stale pre-load RunOnThread rejection when an explicit
  // LoadScript commits first).
  auto mts_load = std::make_shared<Results>();
  auto mts_stale = std::make_shared<Results>();
  {
    RunnerBlock hold(runners_.mts);
    runtime_.LoadScript("globalThis.m = 'loaded';", "m.js", Collect(mts_load),
                        Domain::kMTS, {}, "agent-lynx");
    runtime_.RunOnThread(Domain::kMTS, "m", "stale.js", Collect(mts_stale), {},
                         "agent-lynx");
  }
  ASSERT_TRUE(mts_load->WaitFor(1));
  ASSERT_TRUE(mts_stale->WaitFor(1));
  EXPECT_TRUE(mts_load->Values().front().success);
  EXPECT_EQ(mts_stale->Values().front().error, "TARGET_RUNTIME_DETACHED");
  EXPECT_EQ(eval_ns(Domain::kMTS, "[boot, m]", "agent-lynx", true).value_json,
            "[\"ok\",\"loaded\"]");
}

TEST_F(ProcessRuntimeTest,
       FrameworkDualNamespacesComposeInterceptorsEventsThreadsAndLedger) {
  auto& platform_registry = HostScriptPlatformRegistry::GetInstance();
  platform_registry.SetUIRunner(platform_->GetTaskRunner());
  struct ResetPlatformRunner {
    ~ResetPlatformRunner() {
      HostScriptPlatformRegistry::GetInstance().SetUIRunner(nullptr);
    }
  } reset_platform_runner;

  InitializeWithInterceptor();

  auto load_ns = [&](const std::string& src, Domain d, const std::string& ns) {
    auto res = std::make_shared<Results>();
    runtime_.LoadScript(src, "entry-" + ns + ".js", Collect(res), d, {}, ns);
    EXPECT_TRUE(res->WaitFor(1));
    return res->Values().front();
  };
  auto eval_ns = [&](Domain d, const std::string& src, const std::string& ns,
                     bool debug = false) {
    auto res = std::make_shared<Results>();
    runtime_.Evaluate(d, src, "eval-" + ns + ".js", Collect(res), debug, {},
                      ns);
    EXPECT_TRUE(res->WaitFor(1));
    auto r = res->Values().front();
    EXPECT_TRUE(r.success) << r.error;
    return r.value_json;
  };

  // Load both namespaces on BTS: test priority-ordered chain composition across
  // namespaces, native module event fan-out, view.created fan-out, cross-thread
  // runOnUIThread namespace isolation, and in-flight JSB callGen filtering.
  ASSERT_TRUE(load_ns(R"(
    globalThis.nsTag = 'default-v1';
    globalThis.viewsSeen = [];
    globalThis.modEvents = [];
    interceptor.on('view.created', v => viewsSeen.push(v.viewId));
    hostScriptNativeModules.get('Bus').on('ping', p => modEvents.push(p.n));
    interceptor.on('jsb.call', function defCall(e, c) {
      return c.next({ args: [e.args[0] + '+def1'] });
    }, { priority: 10 });
    interceptor.on('jsb.callback', function defCb(e, c) {
      return c.next({ args: [e.args[0] + '+def1cb'] });
    });
  )",
                      Domain::kBTS, "default")
                  .success);

  ASSERT_TRUE(load_ns(R"(
    globalThis.nsTag = 'agent-v1';
    globalThis.viewsSeen = [];
    globalThis.modEvents = [];
    globalThis.uiReply = null;
    interceptor.on('view.created', v => viewsSeen.push('ag:' + v.viewId));
    hostScriptNativeModules.get('Bus').on('ping', p => modEvents.push(p.n * 10));
    interceptor.on('jsb.call', function agentCall(e, c) {
      return c.proceed({ args: [e.args[0] + '+ag1'] });
    }, { priority: 20 });
    interceptor.on('jsb.callback', function agentCb(e, c) {
      return c.proceed({ args: [e.args[0] + '+ag1cb'] });
    });
    runOnUIThread("globalThis.uiSlot = 'agent-ui'; uiSlot").then(v => {
      globalThis.uiReply = v;
    });
  )",
                      Domain::kBTS, "agent-lynx")
                  .success);

  // Verify runOnUIThread from agent-lynx ran in UI's lazy agent-lynx realm,
  // leaving UI's default realm untouched.
  for (int i = 0; i < 50; ++i) {
    if (eval_ns(Domain::kBTS, "uiReply", "agent-lynx", true) ==
        "\"agent-ui\"") {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(eval_ns(Domain::kBTS, "uiReply", "agent-lynx", true),
            "\"agent-ui\"");
  EXPECT_EQ(eval_ns(Domain::kUI, "typeof globalThis.uiSlot", "default", true),
            "\"undefined\"");
  EXPECT_EQ(eval_ns(Domain::kUI, "globalThis.uiSlot", "agent-lynx", true),
            "\"agent-ui\"");

  // Both active namespaces receive view.created and hostScriptNativeModules
  // events.
  RegisterView(7, "https://example.com/dual");
  platform_registry.EmitEvent(
      "hostScriptNativeModules.event",
      R"({"module":"Bus","event":"ping","payload":{"n":3}})");
  Flush();
  OnRunner(runners_.bts, [] {});
  EXPECT_EQ(eval_ns(Domain::kBTS, "[viewsSeen, modEvents]", "default", true),
            "[[\"7\"],[3]]");
  EXPECT_EQ(eval_ns(Domain::kBTS, "[viewsSeen, modEvents]", "agent-lynx", true),
            "[[\"ag:7\"],[30]]");

  // Compose jsb.call across both namespaces (priority 10 default -> priority 20
  // agent-lynx) and capture the pre-reload generation.
  uint64_t pre_reload_gen = 0;
  OnRunner(runners_.bts, [&pre_reload_gen] {
    auto provider = Interceptor::Current({InterceptKind::kCall}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    pre_reload_gen = provider->Generation();
    lepus::Value ev(lepus::Dictionary::Create());
    ev.SetProperty("viewId", lepus::Value("7"));
    ev.SetProperty("module", lepus::Value("Demo"));
    ev.SetProperty("method", lepus::Value("fetch"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("in"));
    ev.SetProperty("args", lepus::Value(args));
    ev.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    auto res = provider->Dispatch(InterceptKind::kCall, ev);
    ASSERT_FALSE(res.failed);
    EXPECT_EQ(res.patch.GetProperty("args").GetProperty(0u).StdString(),
              "in+def1+ag1");
  });

  // Reload ONLY default: pre-existing in-flight JSB callbacks at pre_reload_gen
  // skip the newly loaded default handler while still running surviving
  // agent-lynx, whereas fresh callbacks run both.
  ASSERT_TRUE(load_ns(R"(
    globalThis.nsTag = 'default-v2';
    interceptor.on('jsb.callback', function defCbV2(e, c) {
      return c.next({ args: [e.args[0] + '+def2cb'] });
    }, { priority: -5 });
  )",
                      Domain::kBTS, "default")
                  .success);

  OnRunner(runners_.bts, [pre_reload_gen] {
    auto provider =
        Interceptor::Current({InterceptKind::kCallback}, Domain::kBTS);
    ASSERT_NE(provider, nullptr);
    ASSERT_TRUE(provider->MatchesGeneration(pre_reload_gen));
    auto make_cb = [] {
      lepus::Value ev(lepus::Dictionary::Create());
      ev.SetProperty("viewId", lepus::Value("7"));
      ev.SetProperty("module", lepus::Value("Demo"));
      ev.SetProperty("method", lepus::Value("fetch"));
      ev.SetProperty("argumentIndex", lepus::Value(0));
      auto args = lepus::CArray::Create();
      args->push_back(lepus::Value("cb"));
      ev.SetProperty("args", lepus::Value(args));
      return ev;
    };
    auto inflight = provider->DispatchForGeneration(InterceptKind::kCallback,
                                                    make_cb(), pre_reload_gen);
    ASSERT_FALSE(inflight.failed);
    EXPECT_EQ(inflight.patch.GetProperty("args").GetProperty(0u).StdString(),
              "cb+ag1cb");

    auto fresh = provider->DispatchForGeneration(
        InterceptKind::kCallback, make_cb(), provider->Generation());
    ASSERT_FALSE(fresh.failed);
    EXPECT_EQ(fresh.patch.GetProperty("args").GetProperty(0u).StdString(),
              "cb+def2cb+ag1cb");
  });

  // Debug ledger records namespace on scripts, scriptSource, interceptors, and
  // trace steps, and filters scripts/interceptors by namespace.
  auto ledger_json = eval_ns(Domain::kBTS,
                             R"(({
        agentScripts: hsrFramework.debug.scripts({ namespace: 'agent-lynx' }).items.map(s => [s.op, s.namespace, s.committed]),
        agentInterceptors: hsrFramework.debug.interceptors({ namespace: 'agent-lynx' }).items.map(i => [i.name, i.namespace]),
        firstTraceSteps: hsrFramework.debug.traces().items[0].steps.map(s => [s.name, s.namespace]),
        tracesIgnoreNs: hsrFramework.debug.traces({ namespace: 'unknown' }).activeToolId === hsrFramework.debug.traces().activeToolId && hsrFramework.debug.traces({ namespace: 'unknown' }).activeToolId > 0,
        scriptsUnknownNsToolId: hsrFramework.debug.scripts({ namespace: 'unknown' }).activeToolId,
      }))",
                             "default", true);
  EXPECT_EQ(
      ledger_json,
      R"({"agentScripts":[["loadScript","agent-lynx",true]],)"
      R"("agentInterceptors":[["",)"
      R"("agent-lynx"],["agentCall","agent-lynx"],["agentCb","agent-lynx"]],)"
      R"("firstTraceSteps":[["defCall","default"],["agentCall","agent-lynx"]],)"
      R"("tracesIgnoreNs":true,"scriptsUnknownNsToolId":0})");
}

}  // namespace
}  // namespace shell
}  // namespace lynx

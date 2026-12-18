// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "base/include/fml/memory/js_memory_track_scope.h"
#include "base/include/fml/message_loop.h"
#include "base/include/fml/task_runner.h"
#include "base/include/value/array.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "core/shell/host_script/runtime/host_script_bridge.h"
#include "core/shell/host_script/runtime/host_script_test_env.h"
#include "quickjs/include/quickjs.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace shell {
namespace {

using HostScriptInterceptor = HostScriptBridge;

class QueuedTaskRunner final : public fml::TaskRunner {
 public:
  QueuedTaskRunner() : fml::TaskRunner(nullptr) {}
  void PostTask(base::closure closure) override {
    tasks_.push_back(std::move(closure));
  }
  void PostDelayedTask(base::closure closure, fml::TimeDelta) override {
    delayed_tasks_.push_back(std::move(closure));
  }
  void PostTaskForTime(base::closure closure, fml::TimePoint) override {
    delayed_tasks_.push_back(std::move(closure));
  }
  void Flush() {
    while (!tasks_.empty()) {
      auto batch = std::move(tasks_);
      tasks_.clear();
      for (auto& task : batch) task();
    }
  }
  void FlushDelayed() {
    auto batch = std::move(delayed_tasks_);
    delayed_tasks_.clear();
    for (auto& task : batch) task();
  }

 private:
  std::vector<base::closure> tasks_;
  std::vector<base::closure> delayed_tasks_;
};

class HostScriptInterceptorEnvTest : public ::testing::Test,
                                     public HostScriptTestEnv {
 protected:
  explicit HostScriptInterceptorEnvTest(
      fml::RefPtr<QueuedTaskRunner> runner =
          fml::MakeRefCounted<QueuedTaskRunner>())
      : HostScriptTestEnv(runner), task_runner_(std::move(runner)) {}

  fml::RefPtr<QueuedTaskRunner> task_runner_;
};

class HostScriptInterceptorTest : public HostScriptInterceptorEnvTest {
 protected:
  InterceptResult Dispatch(InterceptKind kind = InterceptKind::kLoadTemplate) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    if (kind == InterceptKind::kCreated) {
      event.SetProperty("url", lepus::Value(""));
    } else {
      lepus::Value request(lepus::Dictionary::Create());
      request.SetProperty("url", lepus::Value("original"));
      event.SetProperty("request", request);
    }
    return provider_->Dispatch(kind, event);
  }
};

TEST_F(HostScriptInterceptorTest, DomainsAcceptOnlyTheirEventKinds) {
  const std::pair<Interceptor::Domain, const char*> cases[] = {
      {Interceptor::Domain::kUI,
       "[['view.created','view.create','view.loadTemplate',"
       "'view.updateMetaData','view.updateViewport','resource.fetch'],"
       "['jsb.call','jsb.result','jsb.callback','jsb.resolveModule']]"},
      {Interceptor::Domain::kBTS,
       "[['view.created','jsb.call','jsb.result','jsb.callback',"
       "'jsb.resolveModule'],"
       "['view.create','view.loadTemplate',"
       "'view.updateMetaData','view.updateViewport','resource.fetch']]"},
      {Interceptor::Domain::kMTS,
       "[['view.created'],['view.create',"
       "'view.loadTemplate','view.updateMetaData','view.updateViewport',"
       "'resource.fetch','jsb.call','jsb.result','jsb.callback',"
       "'jsb.resolveModule']]"}};
  for (const auto& [domain, names] : cases) {
    Install(domain);
    std::string script =
        "const [accepted, rejected] = " + std::string(names) + R"(;
      for (const name of accepted) interceptor.on(name,(e,c)=>c.proceed());
      for (const name of rejected) {
        let message='';
        try { interceptor.on(name,()=>{}); } catch(e) { message=e.message; }
        if(!message.includes('execution domain')) throw Error(name);
        message = '';
        try { interceptor.observe(name,()=>{}); } catch(e) { message=e.message; }
        if(!message.includes('execution domain')) throw Error(name);
      }
    )";
    Script(("(()=>{" + script + "})()").c_str());
    provider_->Uninstall();
    provider_.reset();
  }
}

TEST_F(HostScriptInterceptorTest, JsbRulesShareBridgeInRegistrationOrder) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.first = interceptor.on('jsb.call', (event, chain) => {
      if (event.module === 'bridge' && event.args[0] === 'report') {
        return chain.mock({returnValue: 'report'});
      }
      event.args[0] = 'changed';
      return chain.next();
    });
    interceptor.on('jsb.call', (event, chain) =>
      event.module === 'bridge' && event.args[0] === 'route'
        ? chain.mock({returnValue: 'route'})
        : chain.next());
  )");
  auto dispatch = [&](const char* api) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("module", lepus::Value("bridge"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value(api));
    event.SetProperty("args", lepus::Value(args));
    auto result = provider_->Dispatch(InterceptKind::kCall, event);
    EXPECT_FALSE(result.failed);
    return result.mock;
  };
  EXPECT_EQ(dispatch("report").GetProperty("returnValue").StdString(),
            "report");
  EXPECT_EQ(dispatch("route").GetProperty("returnValue").StdString(), "route");
  EXPECT_FALSE(dispatch("other").IsTable());
  Script("first.dispose(); first.dispose()");
  EXPECT_FALSE(dispatch("report").IsTable());
  EXPECT_EQ(dispatch("route").GetProperty("returnValue").StdString(), "route");
}

TEST_F(HostScriptInterceptorTest, ChainSkipsRemovedAndDefersNewHandlers) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    const first = interceptor.on('jsb.result', (event, chain) => {
      first.dispose();
      second.dispose();
      interceptor.on('jsb.result',
        (_, next) => next.proceed({value: 'new'}));
      return chain.next();
    });
    const second = interceptor.on('jsb.result',
      (_, chain) => chain.proceed({value: 'removed'}));
  )");
  auto first = Dispatch(InterceptKind::kResult);
  EXPECT_FALSE(first.failed);
  EXPECT_FALSE(first.patch.IsTable());
  auto second = Dispatch(InterceptKind::kResult);
  EXPECT_FALSE(second.failed);
  EXPECT_EQ(second.patch.GetProperty("value").StdString(), "new");
}

TEST_F(HostScriptInterceptorTest, ResolverMockFollowsItsSubscription) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.resolveModule', (event, chain) =>
      event.module === 'invalid' ? chain.mock({methods: ['']}) : chain.next());
    globalThis.replay = interceptor.on('jsb.resolveModule', (event, chain) =>
      event.module === 'resourceloader' && event.viewId === '1'
        ? chain.mock({methods: ['read', 'write']}) : chain.next());
  )");
  auto resolve = [&](const char* module, const char* view) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("module", lepus::Value(module));
    event.SetProperty("viewId", lepus::Value(view));
    return provider_->Dispatch(InterceptKind::kResolveModule, event);
  };
  auto replay = resolve("resourceloader", "1");
  ASSERT_FALSE(replay.failed);
  const auto& methods = replay.mock.GetProperty("methods");
  ASSERT_TRUE(methods.IsArray());
  ASSERT_EQ(methods.GetLength(), 2);
  EXPECT_EQ(methods.GetProperty(0u).StdString(), "read");
  EXPECT_EQ(methods.GetProperty(1u).StdString(), "write");
  EXPECT_FALSE(replay.subscription.expired());
  EXPECT_FALSE(resolve("other", "1").mock.IsTable());
  EXPECT_FALSE(resolve("resourceloader", "2").mock.IsTable());
  EXPECT_TRUE(resolve("invalid", "1").failed);
  Script("replay.dispose()");
  EXPECT_TRUE(replay.subscription.expired());
  EXPECT_FALSE(resolve("resourceloader", "1").mock.IsTable());
}

TEST_F(HostScriptInterceptorTest, DomainLookupRequiresOwnerThread) {
  Install(HostScriptInterceptor::Domain::kBTS);
  Script("interceptor.on('jsb.call',(e,c)=>c.proceed())");
  const auto before = Interceptor::FailureCount();
  EXPECT_EQ(
      Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kUI),
      nullptr);
  EXPECT_EQ(
      Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kBTS),
      provider_);
  std::thread other([] {
    EXPECT_EQ(
        Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kMTS),
        nullptr);
  });
  other.join();
  EXPECT_EQ(Interceptor::FailureCount(), before);
  std::thread unsupported([] {
    EXPECT_EQ(
        Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kBTS),
        nullptr);
  });
  unsupported.join();
  EXPECT_EQ(Interceptor::FailureCount(), before + 1);
}

TEST_F(HostScriptInterceptorTest, GuardDisablesLookupAndDispatch) {
  auto ready = std::make_shared<bool>(true);
  Install(HostScriptBridge::Domain::kUI, [ready] { return *ready; });
  Script(
      "interceptor.on('view.loadTemplate',(e,c)=>c.proceed({url:'patched-2'})"
      ")");
  EXPECT_EQ(Dispatch().patch.GetProperty("url").StdString(), "patched-2");
  *ready = false;
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            nullptr);
  EXPECT_FALSE(Dispatch().patch.IsTable());
  *ready = true;
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            provider_);
  EXPECT_EQ(Dispatch().patch.GetProperty("url").StdString(), "patched-2");
}

TEST_F(HostScriptInterceptorTest, DomainsCanShareOneOwnerThread) {
  class Provider final : public Interceptor {
   public:
    bool HasHandlers(InterceptKind) const override { return true; }
    InterceptResult Dispatch(InterceptKind, const lepus::Value&) override {
      return {};
    }
    void ReportError(const std::string&) override {}
  };
  auto ui = std::make_shared<Provider>();
  auto bts = std::make_shared<Provider>();
  auto mts = std::make_shared<Provider>();
  ASSERT_TRUE(Interceptor::Attach(ui, Interceptor::Domain::kUI));
  ASSERT_TRUE(Interceptor::Attach(bts, Interceptor::Domain::kBTS));
  ASSERT_TRUE(Interceptor::Attach(mts, Interceptor::Domain::kMTS));
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            ui);
  EXPECT_EQ(
      Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kBTS),
      bts);
  EXPECT_EQ(
      Interceptor::Current({InterceptKind::kCall}, Interceptor::Domain::kMTS),
      mts);
  ui->Uninstall();
  bts->Uninstall();
  mts->Uninstall();
}

TEST_F(HostScriptInterceptorTest, SupportsMultipleHandlersAcrossAllEventKinds) {
  for (auto domain : {Interceptor::Domain::kUI, Interceptor::Domain::kBTS,
                      Interceptor::Domain::kMTS}) {
    Install(domain);
    const char* names =
        // In InterceptKind order, which is the dispatch order below.
        domain == Interceptor::Domain::kUI
            ? "['view.created','view.loadTemplate','view.updateMetaData',"
              "'view.create','view.updateViewport','resource.fetch']"
            : (domain == Interceptor::Domain::kBTS
                   ? "['view.created','jsb.call','jsb.result',"
                     "'jsb.callback','jsb.resolveModule']"
                   : "['view.created']");
    std::string script = R"(
      globalThis.calls = [];
      globalThis.firstSubs = [];
      globalThis.names = )" +
                         std::string(names) + R"(;
      for (const name of names) {
        // Without View bindings every proxy is null and creation never fires.
        firstSubs.push(interceptor.on(name, (e, c, v) => {
          calls.push(v === null ? name + '#1' : 'proxy');
          return c.next();
        }));
        interceptor.on(name, (e, c, v) => {
          calls.push(v === null ? name + '#2' : 'proxy');
          return c.proceed();
        });
        interceptor.observe(name, (e, v) => {
          calls.push(v === null ? name + '#3' : 'unexpected');
        });
      }
    )";
    Script(script.c_str());
    for (size_t i = 0; i < static_cast<size_t>(InterceptKind::kCount); ++i) {
      auto kind = static_cast<InterceptKind>(i);
      if (provider_->HasHandlers(kind)) EXPECT_FALSE(Dispatch(kind).failed);
    }
    EXPECT_EQ(
        EvalString("calls.join(',')"),
        EvalString(
            "names.slice(1).flatMap(n => [n+'#1', n+'#2', n+'#3']).join(',')"));
    Script("calls = []; for (const sub of firstSubs) sub.dispose();");
    for (size_t i = 0; i < static_cast<size_t>(InterceptKind::kCount); ++i) {
      auto kind = static_cast<InterceptKind>(i);
      if (provider_->HasHandlers(kind)) EXPECT_FALSE(Dispatch(kind).failed);
    }
    EXPECT_EQ(
        EvalString("calls.join(',')"),
        EvalString("names.slice(1).flatMap(n => [n+'#2', n+'#3']).join(',')"));
    provider_->Uninstall();
    provider_.reset();
  }
}

TEST_F(HostScriptInterceptorTest, PriorityOrdersHandlersAndPreservesTies) {
  Install();
  Script(R"(
    globalThis.calls = [];
    function add(label, options) {
      return interceptor.on('view.loadTemplate', (_, chain) => {
        calls.push(label);
        return chain.next();
      }, options);
    }
    add('low', {priority: 'low'});
    add('default');
    add('normal', {priority: 'normal'});
    add('zero', {priority: 0});
    add('empty', {});
    const middle = add('removed', {priority: -0.5});
    add('after', {priority: 0.5});
    interceptor.on('view.loadTemplate', (_, c) => {
      calls.push('high');
      middle.dispose();
      add('late', {priority: -0.5});
      return c.next();
    }, {priority: 'high'});
    add('before', {priority: -0.5});
    add('first', {priority: -2});
  )");
  EXPECT_FALSE(Dispatch().failed);
  EXPECT_EQ(EvalString("calls.join(',')"),
            "first,high,before,default,normal,zero,empty,after,low");
  Script("calls = []");
  EXPECT_FALSE(Dispatch().failed);
  EXPECT_EQ(EvalString("calls.join(',')"),
            "first,high,before,late,default,normal,zero,empty,after,low");
}

TEST_F(HostScriptInterceptorTest, ObserversFollowPriorityAcrossProceed) {
  Install();
  Script(R"(
    globalThis.calls = [];
    const name = 'view.loadTemplate';
    interceptor.observe(name, e => calls.push('last:' + e.request.url), {priority: 'low'});
    interceptor.on(name, () => calls.push('skipped'), {priority: 0.25});
    interceptor.observe(name, e => {
      calls.push(e.request.url);
      e.request.url = 'ignored';
      return {action: 'mock'};
    });
    interceptor.on(name, (e, c) => {
      calls.push('decide:' + e.request.url);
      return c.proceed({url: 'new', source: {
        kind: 'bytes', bytes: new Uint8Array([1, 2]).buffer
      }});
    });
    interceptor.observe(name, () => { throw Error('isolated'); });
    interceptor.observe(name, e => {
      const s = e.request.source;
      calls.push([e.viewURL, s.kind, s.size, typeof s.bytes].join(':'));
      e.request.url = 'ignored';
    }, {priority: 0.5});
    interceptor.on(name, (e, c) => { calls.push('first'); return c.next(); }, {priority: 'high'});
  )");
  auto result = Dispatch();
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(result.patch.GetProperty("url").StdString(), "new");
  EXPECT_EQ(EvalString("calls.join(',')"),
            "first,original,decide:original,new:bytes:2:undefined,last:new");
}

TEST_F(HostScriptInterceptorTest, ObserverDoesNotDecideOrAwait) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.calls = [];
    globalThis.sub = interceptor.observe('jsb.call', async e => {
      calls.push(e.viewId);
      if (calls.length === 2) throw Error('observer rejected');
      return {action: 'proceed'};
    });
  )");
  auto only = Dispatch(InterceptKind::kCall);
  EXPECT_FALSE(only.failed || only.pending || only.patch.IsTable());
  Script(R"(
    interceptor.on('jsb.call', (e,c) => c.mock({returnValue: 42}), {priority: 'high'});
    interceptor.on('jsb.call', () => calls.push('skipped'), {priority: -0.5});
  )");
  const auto before = Interceptor::FailureCount();
  auto result = Dispatch(InterceptKind::kCall);
  EXPECT_EQ(result.mock.GetProperty("returnValue").Number(), 42);
  EXPECT_EQ(EvalString("calls.join(',')"), "1,1");
  DrainJobs();
  EXPECT_EQ(Interceptor::FailureCount(), before + 1);
  Script("sub.dispose(); sub.dispose()");
  EXPECT_FALSE(Dispatch(InterceptKind::kCall).failed);
  EXPECT_EQ(EvalString("calls.length"), "2");
}

TEST_F(HostScriptInterceptorTest, RejectsInvalidPriorityBeforeRegistration) {
  Install();
  Script(R"(
    for (const method of ['on', 'observe']) {
      for (const options of [0, 'high', null, [], {replay: true},
          {priority: 0, replay: false}, {priority: 'urgent'}, {priority: '1'},
          {priority: NaN}, {priority: Infinity}, {priority: -Infinity},
          {priority: null}, {priority: true}, {priority: {}}]) {
        try { interceptor[method]('view.loadTemplate', () => {}, options); }
        catch (e) { if (e instanceof TypeError) continue; }
        throw Error(method + ' accepted invalid options');
      }
    }
  )");
  EXPECT_FALSE(provider_->HasHandlers(InterceptKind::kLoadTemplate));
}

TEST_F(HostScriptInterceptorTest, FinalizeAppliesPatchAndStopsChain) {
  Install();
  Script(R"(
    globalThis.calls = [];
    interceptor.on('view.loadTemplate', (e, c) => {
      if (Object.keys(c).sort().join() !== 'finalize,mock,next,proceed')
        throw Error('unexpected chain decisions');
      calls.push('first');
      return c.finalize({url:'patched-2'});
    });
    interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('second');
      return c.proceed({url:'patched-3'});
    });
  )");
  auto result = Dispatch();
  EXPECT_FALSE(result.failed);
  EXPECT_EQ(result.patch.GetProperty("url").StdString(), "patched-2");
  EXPECT_EQ(EvalString("calls.join(',')"), "first");
}

TEST_F(HostScriptInterceptorTest, ExplicitUndefinedMeansOmission) {
  Install();
  Script(R"(
    globalThis.subscription = interceptor.on('view.loadTemplate',
        (e,c) => c.proceed(undefined));
  )");
  auto omitted = Dispatch();
  EXPECT_FALSE(omitted.failed);
  EXPECT_FALSE(omitted.patch.IsTable());
  Script(R"(
    subscription.dispose();
    interceptor.on('view.loadTemplate', (e,c) => c.proceed(
        {url:'patched-2', source:undefined, initialData:undefined}));
  )");
  auto partial = Dispatch();
  ASSERT_FALSE(partial.failed);
  EXPECT_EQ(partial.patch.GetLength(), 1);
  EXPECT_EQ(partial.patch.GetProperty("url").StdString(), "patched-2");
  provider_->Uninstall();

  Install(HostScriptInterceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.result', (e,c) => c.proceed({value:undefined}));
  )");
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("value", lepus::Value(0));
  auto result = provider_->Dispatch(InterceptKind::kResult, event);
  ASSERT_FALSE(result.failed);
  ASSERT_TRUE(result.patch.IsTable());
  EXPECT_TRUE(result.patch.GetProperty("value").IsUndefined());
}

TEST_F(HostScriptInterceptorTest,
       NextForwardsIncrementalPatchesAndRetainsBinarySource) {
  Install();
  Script(R"(
    globalThis.calls = [];
    globalThis.first = interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('h1:' + e.viewURL + ':' + e.request.source.kind);
      return c.next({
        url: 'https://example.com/v2',
        source: { kind: 'bytes', bytes: new Uint8Array([9, 8, 7]).buffer },
        globalProps: { ...e.request.globalProps, debugFlag: 1 },
      });
    });
    globalThis.second = interceptor.on('view.loadTemplate', (e, c) => {
      if (e.viewURL !== 'https://example.com/v2' ||
          e.request.url !== 'https://example.com/v2' ||
          e.request.globalProps.host !== 'keep' ||
          e.request.globalProps.debugFlag !== 1 ||
          Object.keys(e.request.source).sort().join(',') !== 'kind,size' ||
          e.request.source.kind !== 'bytes' ||
          e.request.source.size !== 3 ||
          'bytes' in e.request.source) {
        throw Error('unexpected workingEvent in h2');
      }
      calls.push('h2');
      e.request.url = 'in-place-mutation';
      return c.next({
        ...e.request,
        url: undefined,
        initialData: { seen: e.request.globalProps.debugFlag },
      });
    });
    globalThis.third = interceptor.on('view.loadTemplate', (e, c) => {
      if (e.request.url !== 'https://example.com/v2' ||
          e.viewURL !== 'https://example.com/v2' ||
          e.request.initialData.seen !== 1) {
        throw Error('unexpected workingEvent in h3');
      }
      calls.push('h3');
      return c.next(undefined);
    });
  )");
  lepus::Value source(lepus::Dictionary::Create());
  source.SetProperty("kind", lepus::Value("bundle"));
  source.SetProperty("size", lepus::Value(512));
  lepus::Value props(lepus::Dictionary::Create());
  props.SetProperty("host", lepus::Value("keep"));
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("url", lepus::Value("https://example.com/orig"));
  request.SetProperty("source", source);
  request.SetProperty("globalProps", props);
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("viewId", lepus::Value("1"));
  event.SetProperty("request", request);

  auto merged = provider_->Dispatch(InterceptKind::kLoadTemplate, event);
  ASSERT_FALSE(merged.failed);
  ASSERT_TRUE(merged.patch.IsTable());
  EXPECT_EQ(EvalString("calls.join(',')"),
            "h1:https://example.com/orig:bundle,h2,h3");
  EXPECT_EQ(merged.patch.GetProperty("url").StdString(),
            "https://example.com/v2");
  EXPECT_EQ(
      merged.patch.GetProperty("globalProps").GetProperty("host").StdString(),
      "keep");
  EXPECT_EQ(
      merged.patch.GetProperty("globalProps").GetProperty("debugFlag").Number(),
      1);
  EXPECT_EQ(
      merged.patch.GetProperty("initialData").GetProperty("seen").Number(), 1);
  auto patched_source = merged.patch.GetProperty("source");
  ASSERT_TRUE(patched_source.IsTable());
  EXPECT_EQ(patched_source.GetProperty("kind").StdString(), "bytes");
  auto bytes = patched_source.GetProperty("bytes").ByteArray();
  ASSERT_NE(bytes, nullptr);
  ASSERT_EQ(bytes->GetLength(), 3u);
  EXPECT_EQ(bytes->GetPtr()[0], 9);
  EXPECT_EQ(bytes->GetPtr()[1], 8);
  EXPECT_EQ(bytes->GetPtr()[2], 7);

  // Downstream slot can explicitly redirect source back to { kind: 'url' }.
  Script(R"(
    third.dispose();
    interceptor.on('view.loadTemplate', (e, c) =>
      c.proceed({ source: { kind: 'url' } }));
  )");
  auto redirected = provider_->Dispatch(InterceptKind::kLoadTemplate, event);
  ASSERT_FALSE(redirected.failed);
  EXPECT_EQ(
      redirected.patch.GetProperty("source").GetProperty("kind").StdString(),
      "url");
  EXPECT_FALSE(
      redirected.patch.GetProperty("source").Contains(base::String("bytes")));
}

TEST_F(HostScriptInterceptorTest,
       NextDeepMergesCreateLynxViewConfigAndSealsOnProceed) {
  Install();
  Script(R"(
    globalThis.calls = [];
    interceptor.on('view.create', (e, c) => {
      calls.push('c1');
      return c.next({
        fontScale: 1.25,
        lynxViewConfig: { slot1: '1', shared: 'from1' },
      });
    });
    interceptor.on('view.create', (e, c) => {
      if (e.request.fontScale !== 1.25 ||
          e.request.lynxViewConfig.hostKey !== 'h0' ||
          e.request.lynxViewConfig.slot1 !== '1' ||
          e.request.lynxViewConfig.shared !== 'from1') {
        throw Error('unexpected view.create workingEvent in c2');
      }
      calls.push('c2');
      return c.next({
        density: 3.0,
        lynxViewConfig: { slot2: '2', shared: 'from2' },
      });
    });
    interceptor.on('view.create', (e, c) => {
      if (e.request.density !== 3.0 ||
          e.request.lynxViewConfig.slot2 !== '2' ||
          e.request.lynxViewConfig.shared !== 'from2') {
        throw Error('unexpected view.create workingEvent in c3');
      }
      calls.push('c3');
      return c.proceed();
    });
    interceptor.on('view.create', (e, c) => {
      calls.push('c4-skipped');
      return c.next();
    });
  )");
  lepus::Value cfg(lepus::Dictionary::Create());
  cfg.SetProperty("hostKey", lepus::Value("h0"));
  cfg.SetProperty("shared", lepus::Value("h0"));
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("threadStrategy", lepus::Value(0));
  request.SetProperty("fontScale", lepus::Value(1.0));
  request.SetProperty("lynxViewConfig", cfg);
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("request", request);

  auto result = provider_->Dispatch(InterceptKind::kCreate, event);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(EvalString("calls.join(',')"), "c1,c2,c3");
  EXPECT_DOUBLE_EQ(result.patch.GetProperty("fontScale").Number(), 1.25);
  EXPECT_DOUBLE_EQ(result.patch.GetProperty("density").Number(), 3.0);
  auto merged_cfg = result.patch.GetProperty("lynxViewConfig");
  ASSERT_TRUE(merged_cfg.IsTable());
  EXPECT_EQ(merged_cfg.GetLength(), 3u);
  EXPECT_EQ(merged_cfg.GetProperty("slot1").StdString(), "1");
  EXPECT_EQ(merged_cfg.GetProperty("slot2").StdString(), "2");
  EXPECT_EQ(merged_cfg.GetProperty("shared").StdString(), "from2");
}

TEST_F(HostScriptInterceptorTest,
       NextForwardsPatchesAcrossAllRemainingDecisionKinds) {
  Install(Interceptor::Domain::kUI);
  Interceptor::RegisterView(7);
  Interceptor::UpdateViewUrl(7, "https://page.example/card");
  Script(R"(
    interceptor.on('view.updateMetaData', (e, c) =>
      c.next({ globalProps: { theme: 'dark' } }));
    interceptor.on('view.updateMetaData', (e, c) => {
      if (e.request.globalProps.theme !== 'dark') throw Error('meta props');
      return c.next({ updateData: null });
    });
    interceptor.on('view.updateViewport', (e, c) =>
      c.next({ width: 0x400002d0 }));
    interceptor.on('view.updateViewport', (e, c) => {
      if (e.request.width !== 0x400002d0) throw Error('viewport width');
      return c.proceed({ height: 0x40000500 });
    });
    globalThis.mockResource = false;
    interceptor.on('resource.fetch', (e, c) =>
      c.next({ url: 'https://mirror.example/chunk.js' }));
    interceptor.on('resource.fetch', (e, c) => {
      if (e.viewURL !== 'https://page.example/card' ||
          e.request.url !== 'https://mirror.example/chunk.js') {
        throw Error('resource workingEvent');
      }
      return mockResource
        ? c.mock({ bytes: new Uint8Array([4, 5]).buffer })
        : c.next();
    });
  )");
  auto meta = Dispatch(InterceptKind::kUpdateMetaData);
  ASSERT_FALSE(meta.failed);
  EXPECT_EQ(
      meta.patch.GetProperty("globalProps").GetProperty("theme").StdString(),
      "dark");
  EXPECT_TRUE(meta.patch.GetProperty("updateData").IsNil());

  auto vp = Dispatch(InterceptKind::kUpdateViewport);
  ASSERT_FALSE(vp.failed);
  EXPECT_EQ(vp.patch.GetProperty("width").Number(), 0x400002d0);
  EXPECT_EQ(vp.patch.GetProperty("height").Number(), 0x40000500);

  auto res_next = Interceptor::DispatchResourceFetch(7, "https://orig/chunk.js",
                                                     "externalJs");
  ASSERT_FALSE(res_next.failed);
  EXPECT_EQ(res_next.patch.GetProperty("url").StdString(),
            "https://mirror.example/chunk.js");
  Script("mockResource = true;");
  auto res_mock = Interceptor::DispatchResourceFetch(7, "https://orig/chunk.js",
                                                     "externalJs");
  ASSERT_FALSE(res_mock.failed);
  EXPECT_FALSE(res_mock.patch.IsTable());
  ASSERT_TRUE(res_mock.mock.IsTable());
  EXPECT_EQ(res_mock.mock.GetProperty("bytes").ByteArray()->GetLength(), 2u);
  Interceptor::DestroyView(7);
  Interceptor::ClearViewUrl(7);
  provider_->Uninstall();
  provider_.reset();

  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.resolveModule', (e, c) => c.next({ module: 'x' }));
    globalThis.mockCall = false;
    globalThis.failCall = false;
    interceptor.on('jsb.call', (e, c) =>
      c.next({ method: 'v2', context: { trace: 't1' } }));
    interceptor.on('jsb.call', (e, c) => {
      if (e.method !== 'v2' || e.context.trace !== 't1') {
        throw Error('jsb.call workingEvent');
      }
      if (failCall) return c.next({ unknown: 1 });
      if (mockCall) return c.mock({ returnValue: 'mocked' });
      return c.next({
        args: ['rewritten', e.args[1]],
        context: { ...e.context, step: 2 },
      });
    });
    interceptor.on('jsb.result', (e, c) => c.next({ value: undefined }));
    interceptor.on('jsb.result', (e, c) => {
      if (!('value' in e) || e.value !== undefined) {
        throw Error('jsb.result undefined value was not forwarded');
      }
      return c.next();
    });
  )");
  lepus::Value resolve_ev(lepus::Dictionary::Create());
  resolve_ev.SetProperty("module", lepus::Value("missing"));
  EXPECT_TRUE(
      provider_->Dispatch(InterceptKind::kResolveModule, resolve_ev).failed);

  auto make_call = [] {
    lepus::Value ev(lepus::Dictionary::Create());
    ev.SetProperty("module", lepus::Value("bridge"));
    ev.SetProperty("method", lepus::Value("v1"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    lepus::Value cb_slot(lepus::Dictionary::Create());
    cb_slot.SetProperty("callback", lepus::Value(1));
    args->push_back(cb_slot);
    ev.SetProperty("args", lepus::Value(args));
    auto cb_idx = lepus::CArray::Create();
    cb_idx->push_back(lepus::Value(1));
    ev.SetProperty("callbackIndices", lepus::Value(cb_idx));
    return ev;
  };
  auto call_merged = provider_->Dispatch(InterceptKind::kCall, make_call());
  ASSERT_FALSE(call_merged.failed);
  EXPECT_EQ(call_merged.patch.GetProperty("method").StdString(), "v2");
  EXPECT_EQ(call_merged.patch.GetProperty("args").GetProperty(0u).StdString(),
            "rewritten");
  EXPECT_EQ(
      call_merged.patch.GetProperty("context").GetProperty("trace").StdString(),
      "t1");
  EXPECT_EQ(
      call_merged.patch.GetProperty("context").GetProperty("step").Number(), 2);

  Script("mockCall = true;");
  auto call_mocked = provider_->Dispatch(InterceptKind::kCall, make_call());
  ASSERT_FALSE(call_mocked.failed);
  ASSERT_TRUE(call_mocked.patch.IsTable());
  EXPECT_EQ(call_mocked.patch.GetLength(), 1);
  EXPECT_FALSE(call_mocked.patch.Contains("method"));
  EXPECT_FALSE(call_mocked.patch.Contains("args"));
  EXPECT_EQ(
      call_mocked.patch.GetProperty("context").GetProperty("trace").StdString(),
      "t1");
  EXPECT_EQ(call_mocked.mock.GetProperty("returnValue").StdString(), "mocked");

  Script("mockCall = false; failCall = true;");
  const auto failures_before = Interceptor::FailureCount();
  auto call_failed = provider_->Dispatch(InterceptKind::kCall, make_call());
  EXPECT_TRUE(call_failed.failed);
  EXPECT_FALSE(call_failed.patch.IsTable());
  EXPECT_EQ(Interceptor::FailureCount(), failures_before + 1);

  lepus::Value result_ev(lepus::Dictionary::Create());
  result_ev.SetProperty("value", lepus::Value(42));
  auto res_undef = provider_->Dispatch(InterceptKind::kResult, result_ev);
  ASSERT_FALSE(res_undef.failed);
  ASSERT_TRUE(res_undef.patch.IsTable());
  EXPECT_TRUE(res_undef.patch.Contains(base::String("value")));
  EXPECT_TRUE(res_undef.patch.GetProperty("value").IsUndefined());
}

TEST_F(HostScriptInterceptorTest,
       AsyncCallbackNextForwardsAndMergesPatchesAcrossHandlers) {
  Install(Interceptor::Domain::kBTS);
  auto make_cb = [] {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    return event;
  };

  // Sync next(patch) -> async next(patch) -> async tail next().
  Script(R"(
    globalThis.s1 = interceptor.on('jsb.callback', (e, c) =>
      c.next({ args: [e.args[0] + '+s1'] }));
    globalThis.s2 = interceptor.on('jsb.callback', async (e, c) => {
      await Promise.resolve();
      return c.next({ args: [e.args[0] + '+a2'] });
    });
    globalThis.s3 = interceptor.on('jsb.callback', async (e, c) => {
      if (e.args[0] !== 'orig+s1+a2') throw Error('unexpected callback args');
      await Promise.resolve();
      return c.next();
    });
  )");
  auto res1 = provider_->Dispatch(InterceptKind::kCallback, make_cb());
  ASSERT_TRUE(res1.pending);
  InterceptResult settled1;
  res1.pending([&](InterceptResult r) { settled1 = std::move(r); });
  DrainJobs();
  ASSERT_FALSE(settled1.failed);
  EXPECT_EQ(settled1.patch.GetProperty("args").GetProperty(0u).StdString(),
            "orig+s1+a2");

  // Async next(patch) -> sync empty proceed() preserves upstream patch;
  // disposing downstream while awaiting still commits upstream async patch.
  Script(R"(
    s1.dispose(); s2.dispose(); s3.dispose();
    globalThis.a1 = interceptor.on('jsb.callback', (e, c) =>
      new Promise(resolve => {
        globalThis.finishA1 = (val) => resolve(val);
      }));
    globalThis.a2 = interceptor.on('jsb.callback', (e, c) => c.proceed());
  )");
  auto res2 = provider_->Dispatch(InterceptKind::kCallback, make_cb());
  ASSERT_TRUE(res2.pending);
  InterceptResult settled2;
  res2.pending([&](InterceptResult r) { settled2 = std::move(r); });
  Script(
      "finishA1({ action: 'next', payload: { args: ['kept-on-proceed'] } });");
  DrainJobs();
  ASSERT_FALSE(settled2.failed);
  EXPECT_EQ(settled2.patch.GetProperty("args").GetProperty(0u).StdString(),
            "kept-on-proceed");

  auto res3 = provider_->Dispatch(InterceptKind::kCallback, make_cb());
  ASSERT_TRUE(res3.pending);
  InterceptResult settled3;
  res3.pending([&](InterceptResult r) { settled3 = std::move(r); });
  Script(R"(
    a2.dispose();
    finishA1({ action: 'next', payload: { args: ['kept-after-dispose'] } });
  )");
  DrainJobs();
  ASSERT_FALSE(settled3.failed);
  EXPECT_EQ(settled3.patch.GetProperty("args").GetProperty(0u).StdString(),
            "kept-after-dispose");

  // Invalid async next(patch) fails and rolls back.
  auto res4 = provider_->Dispatch(InterceptKind::kCallback, make_cb());
  ASSERT_TRUE(res4.pending);
  InterceptResult settled4;
  res4.pending([&](InterceptResult r) { settled4 = std::move(r); });
  Script("finishA1({ action: 'next', payload: { args: 'not-array' } });");
  DrainJobs();
  EXPECT_TRUE(settled4.failed);
  EXPECT_FALSE(settled4.patch.IsTable());
}

TEST_F(HostScriptInterceptorTest, NextProjectsBytesAndFinalizeKeepsThem) {
  Install();
  Script(R"(
    const name = 'view.loadTemplate';
    globalThis.calls = [];
    interceptor.on(name, () => calls.push('skipped'), {priority: 0.5});
    interceptor.observe(name, e => calls.push(e.viewURL), {priority: 'low'});
    interceptor.on(name, (e, c) => c.finalize(), {priority: 0.25});
    interceptor.on(name, (e, c) => {
      const { source } = e.request;
      calls.push([e.viewURL, source.size, typeof source.bytes].join(':'));
      return c.next({...e.request, url: 'final', initialData: { count: 7 }});
    });
    interceptor.observe(name, e => calls.push(e.request.url), {priority: -0.5});
    interceptor.on(name, (e, c) => c.next({
      url: 'hot', source: {kind: 'bytes', bytes: new Uint8Array([1, 2]).buffer}
    }), {priority: 'high'});
  )");
  auto result = Dispatch();
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(EvalString("calls.join(',')"), "hot,hot:2:undefined,final");
  EXPECT_EQ(result.patch.GetProperty("url").StdString(), "final");
  EXPECT_EQ(
      result.patch.GetProperty("initialData").GetProperty("count").Number(), 7);
  auto bytes = result.patch.GetProperty("source").GetProperty("bytes");
  ASSERT_TRUE(bytes.IsByteArray());
  EXPECT_EQ(bytes.ByteArray()->GetLength(), 2u);
}

TEST_F(HostScriptInterceptorTest, NextFinalizesAtEndAndMergesConfigByKey) {
  Install();
  Script(R"(
    const name = 'view.create';
    interceptor.on(name, (_, c) =>
      c.next({fontScale: 1, lynxViewConfig: { a: 'a', b: 'b' }}));
    interceptor.on(name, (_, c) =>
      c.next({fontScale: 2, lynxViewConfig: { b: 'updated' }}));
    interceptor.observe(name, e => { globalThis.scale = e.request.fontScale; });
  )");
  auto result = Dispatch(InterceptKind::kCreate);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(EvalString("scale"), "2");
  EXPECT_EQ(result.patch.GetProperty("fontScale").Number(), 2);
  auto config = result.patch.GetProperty("lynxViewConfig");
  EXPECT_EQ(config.GetProperty("a").StdString(), "a");
  EXPECT_EQ(config.GetProperty("b").StdString(), "updated");
}

TEST_F(HostScriptInterceptorTest, MockDiscardsEarlierNextPatch) {
  Install();
  Script(R"(
    const name = 'resource.fetch';
    globalThis.urls = [];
    interceptor.on(name, (_, c) => c.next({url: 'redirect'}));
    interceptor.observe(name, e => urls.push(e.request.url));
    interceptor.on(name, (_, c) => c.mock({bytes: new ArrayBuffer(2)}));
    interceptor.observe(name, e => urls.push(e.request.url));
  )");
  auto result = Dispatch(InterceptKind::kResourceFetch);
  ASSERT_FALSE(result.failed);
  EXPECT_FALSE(result.patch.IsTable());
  EXPECT_TRUE(result.mock.IsTable());
  EXPECT_EQ(EvalString("urls.join(',')"), "redirect,original");
}

TEST_F(HostScriptInterceptorTest, NextRejectsInvalidPatch) {
  Install();
  Script(R"(
    globalThis.calls = [];
    globalThis.first = interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('first');
      return c.next({url: 'ignored', unknown: true});
    });
    globalThis.second = interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('second');
      return c.proceed({url: 'from-second'});
    });
  )");
  auto rejected = Dispatch();
  EXPECT_TRUE(rejected.failed);
  EXPECT_FALSE(rejected.patch.IsTable());
  EXPECT_EQ(EvalString("calls.join(',')"), "first");

  Script(R"(
    first.dispose();
    second.dispose();
    calls = [];
    interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('pass-undefined');
      return c.next(undefined);
    });
    interceptor.on('view.loadTemplate', (e, c) => {
      calls.push('final');
      return c.proceed({url: 'after-undefined'});
    });
  )");
  auto accepted = Dispatch();
  EXPECT_FALSE(accepted.failed);
  EXPECT_EQ(accepted.patch.GetProperty("url").StdString(), "after-undefined");
  EXPECT_EQ(EvalString("calls.join(',')"), "pass-undefined,final");
}

TEST_F(HostScriptInterceptorTest, RegistrationSnapshotAndDispose) {
  Install();
  Script(R"(
    globalThis.calls = [];
    globalThis.first = interceptor.on('view.loadTemplate', (e,c) => {
      calls.push('first'); first.dispose();
      interceptor.on('view.loadTemplate', (e,c) => {calls.push('late'); return c.proceed()});
      first.dispose();
      return c.proceed();
    });
  )");
  EXPECT_FALSE(Dispatch().failed);
  EXPECT_EQ(EvalString("calls.join(',')"), "first");
  Script("calls = []; first.dispose()");
  EXPECT_FALSE(Dispatch().failed);
  EXPECT_EQ(EvalString("calls.join(',')"), "late");
}

TEST_F(HostScriptInterceptorTest, InvalidDecisionsRollbackWholePhase) {
  const char* invalid[] = {
      "throw Error('failure')",
      "return Promise.resolve(c.proceed())",
      "return undefined",
      "return c.proceed({url:''})",
      "return c.proceed({url:1})",
      "return c.proceed({initialData:NaN})",
      "return c.proceed({url:'valid',globalProps:1})",
      "return c.proceed({unknown:true})",
      "return c.mock({})",
      "const x={}; x.self=x; return c.proceed({initialData:x})",
      "return c.proceed({source:{kind:'bytes',bytes:new ArrayBuffer(0)}})"};
  for (auto body : invalid) {
    Install();
    std::string source = "interceptor.on('view.loadTemplate', (e,c) => {" +
                         std::string(body) + "})";
    Script(source.c_str());
    auto before = Interceptor::FailureCount();
    auto result = Dispatch();
    EXPECT_TRUE(result.failed) << body;
    EXPECT_FALSE(result.patch.IsTable());
    EXPECT_FALSE(result.mock.IsTable());
    EXPECT_EQ(Interceptor::FailureCount(), before + 1);
    EXPECT_FALSE(env_.IsExceptionPending());
    provider_->Uninstall();
    provider_.reset();
  }
}

TEST_F(HostScriptInterceptorTest, ViewSnapshotsOnlyExposeCommittedPatches) {
  Install();
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("url", lepus::Value("original"));
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("request", request);
  Script(R"(
    globalThis.calls = 0;
    interceptor.on('view.loadTemplate', (e,c) => {
      if (++calls === 1) {
        globalThis.firstEvent = e;
        e.request.url = 'mutated';
        return c.finalize({url:'patched-2'});
      }
      if (e === firstEvent || e.request === firstEvent.request ||
          e.request.url !== 'original' || firstEvent.request.url !== 'mutated')
        throw Error('snapshots are not isolated');
      return c.proceed({url:'patched-3'});
    });
  )");
  auto first = provider_->Dispatch(InterceptKind::kLoadTemplate, event);
  ASSERT_FALSE(first.failed);
  EXPECT_EQ(first.patch.GetProperty("url").StdString(), "patched-2");
  auto second = provider_->Dispatch(InterceptKind::kLoadTemplate, event);
  ASSERT_FALSE(second.failed);
  EXPECT_EQ(second.patch.GetProperty("url").StdString(), "patched-3");
  EXPECT_EQ(first.patch.GetProperty("url").StdString(), "patched-2");
  EXPECT_EQ(request.GetProperty("url").StdString(), "original");
}

TEST_F(HostScriptInterceptorTest, DataRoundTripCopiesNestedRecordsAndBuffers) {
  Install(HostScriptInterceptor::Domain::kBTS);
  Script(R"(
    const record = Object.create(null);
    record.text = 'data';
    const shared = {n:7};
    globalThis.bytes = new Uint8Array([1,2,3]);
    globalThis.payload = [undefined, null, true, 1.5, record, bytes.buffer,
                          shared, shared];
    globalThis.subscription = interceptor.on('jsb.result', (e,c) => c.proceed({value:payload}));
  )");
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("value", lepus::Value(0));
  auto result = provider_->Dispatch(InterceptKind::kResult, event);
  ASSERT_FALSE(result.failed);
  auto value = result.patch.GetProperty("value");
  ASSERT_TRUE(value.IsArray());
  Script(R"(
    subscription.dispose();
    interceptor.on('jsb.result', (e,c) => {
      if (e.value[0] !== undefined || e.value[1] !== null ||
          e.value[2] !== true || e.value[3] !== 1.5 ||
          e.value[4].text !== 'data' || new Uint8Array(e.value[5])[1] !== 2 ||
          e.value[6].n !== 7 || e.value[7].n !== 7)
        throw Error('data did not round trip');
      e.value[4].text = 'changed';
      new Uint8Array(e.value[5])[0] = 99;
      bytes[2] = 99;
      return c.proceed();
    });
  )");
  event.SetProperty("value", value);
  auto next = provider_->Dispatch(InterceptKind::kResult, event);
  ASSERT_FALSE(next.failed);
  EXPECT_FALSE(next.patch.IsTable());
  EXPECT_TRUE(value.GetProperty(0).IsUndefined());
  EXPECT_TRUE(value.GetProperty(1).IsNil());
  EXPECT_EQ(value.GetProperty(4).GetProperty("text").StdString(), "data");
  auto bytes = value.GetProperty(5).ByteArray();
  ASSERT_EQ(bytes->GetLength(), 3);
  EXPECT_EQ(bytes->GetPtr()[0], 1);
  EXPECT_EQ(bytes->GetPtr()[2], 3);
  EXPECT_EQ(event.GetProperty("value"), value);
}

TEST_F(HostScriptInterceptorTest, SpecialNumbersRoundTrip) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.result', (e,c) => {
      if (e.value && !Object.is(e.value.nested[0], expected))
        throw Error('number changed during round trip');
      return c.proceed({value:{nested:[expected]}});
    });
  )");
  for (const char* source : {"NaN", "Infinity", "-Infinity", "-0", "0"}) {
    SCOPED_TRACE(source);
    Script((std::string("globalThis.expected = ") + source).c_str());
    const auto expected =
        env_.Global().Get("expected").As<Napi::Number>().DoubleValue();
    lepus::Value event(lepus::Dictionary::Create());
    auto result = provider_->Dispatch(InterceptKind::kResult, event);
    ASSERT_FALSE(result.failed);
    auto value = result.patch.GetProperty("value");
    auto number = value.GetProperty("nested").GetProperty(0);
    ASSERT_TRUE(number.IsNumber());
    if (std::isnan(expected)) {
      EXPECT_TRUE(std::isnan(number.Number()));
    } else {
      EXPECT_EQ(number.Number(), expected);
      EXPECT_EQ(std::signbit(number.Number()), std::signbit(expected));
    }
    event.SetProperty("value", value);
    EXPECT_FALSE(provider_->Dispatch(InterceptKind::kResult, event).failed);
  }
}

TEST_F(HostScriptInterceptorTest, SpecialNumbersInPromiseCallbacks) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.numbers = [NaN, Infinity, -Infinity, -0];
    interceptor.on('jsb.call', (e,c) => c.mock({
      returnValue: NaN,
      callbacks: [new Promise(resolve => {
        globalThis.resume = () => resolve({argumentIndex:0, args:numbers});
      })]
    }));
    interceptor.on('jsb.callback', async (e,c) => {
      await new Promise(resolve => { globalThis.resume = resolve; });
      return c.proceed({args:numbers});
    });
  )");
  lepus::Value event(lepus::Dictionary::Create());
  auto indices = lepus::CArray::Create();
  indices->push_back(lepus::Value(0));
  event.SetProperty("callbackIndices", lepus::Value(indices));
  for (auto kind : {InterceptKind::kCall, InterceptKind::kCallback}) {
    auto result = provider_->Dispatch(kind, event);
    ASSERT_FALSE(result.failed);
    if (kind == InterceptKind::kCall)
      EXPECT_TRUE(std::isnan(result.mock.GetProperty("returnValue").Number()));
    ASSERT_TRUE(result.pending);
    bool completed = false;
    result.pending([&](InterceptResult settled) {
      completed = true;
      ASSERT_FALSE(settled.failed);
      auto payload = kind == InterceptKind::kCall
                         ? settled.mock.GetProperty("callbacks").GetProperty(0)
                         : settled.patch;
      auto args = payload.GetProperty("args");
      EXPECT_TRUE(std::isnan(args.GetProperty(0).Number()));
      EXPECT_EQ(args.GetProperty(1).Number(), INFINITY);
      EXPECT_EQ(args.GetProperty(2).Number(), -INFINITY);
      EXPECT_EQ(args.GetProperty(3).Number(), 0);
      EXPECT_TRUE(std::signbit(args.GetProperty(3).Number()));
    });
    EXPECT_FALSE(completed);
    Script("resume()");
    DrainJobs();
    EXPECT_TRUE(completed);
  }
}

TEST_F(HostScriptInterceptorTest, PromiseNextResumesCallbackHandlersInOrder) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.order = [];
    interceptor.on('jsb.callback', async (event, chain) => {
      order.push('first');
      event.args[0] = 'edited';
      await new Promise(resolve => { globalThis.firstDone = resolve; });
      return chain.next();
    });
    interceptor.on('jsb.callback', async (event, chain) => {
      order.push(event.args[0] + '@' + event.viewURL);
      await new Promise(resolve => { globalThis.secondDone = resolve; });
      return chain.next();
    });
    interceptor.on('jsb.callback', (event, chain) => {
      order.push('finish@' + event.viewURL);
      return chain.proceed({args: ['patched']});
    });
    interceptor.on('jsb.callback', (_, chain) => {
      order.push('skipped');
      return chain.next();
    });
  )");
  lepus::Value event(lepus::Dictionary::Create());
  Interceptor::UpdateViewUrl(1, "before-reload");
  event.SetProperty("viewId", lepus::Value("1"));
  auto args = lepus::CArray::Create();
  args->push_back(lepus::Value("original"));
  event.SetProperty("args", lepus::Value(args));
  auto result = provider_->Dispatch(InterceptKind::kCallback, event);
  ASSERT_TRUE(result.pending);
  int completions = 0;
  result.pending([&](InterceptResult settled) {
    ++completions;
    EXPECT_FALSE(settled.failed);
    EXPECT_EQ(settled.patch.GetProperty("args").GetProperty(0u).StdString(),
              "patched");
  });
  EXPECT_EQ(EvalString("order.join(',')"), "first");
  Interceptor::UpdateViewUrl(1, "after-reload");
  Script("firstDone()");
  DrainJobs();
  EXPECT_EQ(completions, 0);
  EXPECT_EQ(EvalString("order.join(',')"), "first,original@before-reload");
  Script("secondDone()");
  DrainJobs();
  EXPECT_EQ(completions, 1);
  EXPECT_EQ(EvalString("order.join(',')"),
            "first,original@before-reload,finish@before-reload");
  Interceptor::ClearViewUrl(1);
}

TEST_F(HostScriptInterceptorTest, PromiseResumesOrderedObserverSnapshot) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.calls = [];
    const name = 'jsb.callback';
    interceptor.observe(name, e => calls.push(e.args[0]), {priority: 'low'});
    interceptor.on(name, () => calls.push('skipped'), {priority: 0.5});
    interceptor.on(name, async (e, c) => {
      calls.push('second:' + e.args[0]);
      return c.finalize();
    });
    interceptor.on(name, async (e, c) => {
      calls.push('first');
      await new Promise(resolve => { globalThis.resume = resolve; });
      return c.next({args: ['final']});
    }, {priority: 'high'});
    globalThis.removed = interceptor.observe(name, () => calls.push('gone'));
  )");
  auto result = Dispatch(InterceptKind::kCallback);
  ASSERT_TRUE(result.pending);
  int completions = 0;
  result.pending([&](InterceptResult settled) {
    ++completions;
    EXPECT_FALSE(settled.failed);
    EXPECT_EQ(settled.patch.GetProperty("args").GetProperty(0u).StdString(),
              "final");
  });
  EXPECT_EQ(EvalString("calls.join(',')"), "first");
  Script(R"(
    removed.dispose();
    interceptor.observe('jsb.callback', () => calls.push('late'));
    resume();
  )");
  DrainJobs();
  EXPECT_EQ(completions, 1);
  EXPECT_EQ(EvalString("calls.join(',')"), "first,second:final,final");
}

TEST_F(HostScriptInterceptorTest, ReentrantSettlementKeepsProceedDecision) {
  Install(Interceptor::Domain::kBTS);
  {
    Napi::ContextScope context(env_);
    Napi::HandleScope scope(env_);
    auto run_job = Napi::Function::New(
        env_,
        [](const Napi::CallbackInfo& info) -> Napi::Value {
          LEPUSContext* context = nullptr;
          auto* runtime = static_cast<LEPUSRuntime*>(info.Data());
          EXPECT_EQ(LEPUS_ExecutePendingJob(runtime, &context), 1);
          return info.Env().Undefined();
        },
        "runJob", runtime_);
    env_.Global().Set("runJob", run_job);
  }
  Script(R"(
    const name = 'jsb.callback';
    interceptor.on(name, (_, c) => new Promise(resolve => {
      globalThis.finish = () => resolve(c.proceed({args: ['final']}));
    }));
    interceptor.on(name, () => { throw Error('skipped'); });
    globalThis.removed = interceptor.observe(name, () => {});
    interceptor.on('jsb.call', (_, c) => { finish(); runJob(); return c.next(); });
  )");
  const auto before = Interceptor::FailureCount();
  for (int i = 0; i < 2; ++i) {
    auto result = Dispatch(InterceptKind::kCallback);
    ASSERT_TRUE(result.pending);
    int completions = 0;
    result.pending([&](InterceptResult settled) {
      ++completions;
      ASSERT_FALSE(settled.failed);
      EXPECT_EQ(settled.patch.GetProperty("args").GetProperty(0u).StdString(),
                "final");
    });
    EXPECT_EQ(completions, 0);
    if (i == 0) {
      Script(R"(
        removed.dispose();
        interceptor.observe('jsb.callback', () => {});
      )");
    }
    EXPECT_FALSE(Dispatch(InterceptKind::kCall).failed);
    EXPECT_EQ(completions, 1);
    // The newly added observer is eligible only on the second dispatch.
    EXPECT_EQ(Interceptor::FailureCount(), before + i);
  }
}

TEST_F(HostScriptInterceptorTest, PromiseNextKeepsOriginalHandlerWindow) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.calls = [];
    interceptor.on('jsb.callback', (_, c) => {
      calls.push('last');
      return c.next();
    }, {priority: 'low'});
    interceptor.on('jsb.callback', async (_, chain) => {
      await new Promise(resolve => { globalThis.resume = resolve; });
      return chain.next();
    }, {priority: 'high'});
    globalThis.removed = interceptor.on('jsb.callback', (_, chain) =>
      chain.proceed({args: ['removed']}));
  )");
  auto result = Dispatch(InterceptKind::kCallback);
  ASSERT_TRUE(result.pending);
  int completions = 0;
  result.pending([&](InterceptResult settled) {
    ++completions;
    EXPECT_FALSE(settled.failed);
    EXPECT_FALSE(settled.patch.IsTable());
  });
  Script(R"(
    removed.dispose();
    interceptor.on('jsb.callback', (_, chain) =>
      chain.proceed({args: ['late']}), {priority: 0.5});
    resume();
  )");
  DrainJobs();
  EXPECT_EQ(completions, 1);
  EXPECT_EQ(EvalString("calls.join()"), "last");

  result = Dispatch(InterceptKind::kCallback);
  ASSERT_TRUE(result.pending);
  result.pending([&](InterceptResult settled) {
    ++completions;
    EXPECT_FALSE(settled.failed);
    EXPECT_EQ(settled.patch.GetProperty("args").GetProperty(0u).StdString(),
              "late");
  });
  Script("resume()");
  DrainJobs();
  EXPECT_EQ(completions, 2);
}

TEST_F(HostScriptInterceptorTest,
       InvalidNestedDataRollsBackAndClearsExceptions) {
  const char* invalid[] = {
      "() => {}",
      "Promise.resolve(1)",
      "new Date(0)",
      "new Uint8Array(1)",
      "Object.create({n:1})",
      "Symbol('value')",
      "{get value() { throw Error('getter'); }}",
      "new Proxy({}, {getPrototypeOf() { throw Error('prototype'); }})",
      "new Proxy({}, {ownKeys() { throw Error('keys'); }})",
      "(() => { const a=[]; a.push(a); return a; })()",
      "(() => { let a={}; for(let i=0;i<64;i++) a={child:a}; return a; })()"};
  for (auto value : invalid) {
    SCOPED_TRACE(value);
    Install(HostScriptInterceptor::Domain::kBTS);
    std::string source =
        "interceptor.on('jsb.result', (e,c) => c.proceed({value:[" +
        std::string(value) + "]}))";
    Script(source.c_str());
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("value", lepus::Value(1));
    auto result = provider_->Dispatch(InterceptKind::kResult, event);
    EXPECT_TRUE(result.failed);
    EXPECT_FALSE(result.patch.IsTable());
    EXPECT_EQ(event.GetProperty("value").Number(), 1);
    EXPECT_FALSE(env_.IsExceptionPending());
    provider_->Uninstall();
    provider_.reset();
  }
}

TEST_F(HostScriptInterceptorTest, ThreadRegistrationAndUnload) {
  Install();
  EXPECT_EQ(EvalString("try { interceptor.on('jsb.call', ()=>{}); 'bad' } "
                       "catch(e) { 'ok' }"),
            "ok");
  Script(
      "globalThis.oldApi=interceptor; "
      "interceptor.on('view.loadTemplate',(e,c)=>c.proceed())");
  provider_->Uninstall();
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            nullptr);
  EXPECT_EQ(EvalString("try { oldApi.on('view.loadTemplate',()=>{}); 'bad' } "
                       "catch(e) { 'ok' }"),
            "ok");
  provider_.reset();
  Install();
  EXPECT_FALSE(provider_->HasHandlers(InterceptKind::kLoadTemplate));
}

TEST_F(HostScriptInterceptorTest,
       SavedCallbacksDoNotRetainOrAffectNewProvider) {
  Install();
  Script(R"(
    globalThis.savedOn = interceptor.on;
    globalThis.savedDispose = savedOn('view.loadTemplate', (e,c) => c.proceed()).dispose;
  )");
  std::weak_ptr<HostScriptInterceptor> previous = provider_;
  provider_->Uninstall();
  provider_.reset();
  EXPECT_TRUE(previous.expired());
  Script("savedDispose(); savedDispose()");
  EXPECT_EQ(EvalString("try { savedOn('view.loadTemplate',()=>{}); 'bad' } "
                       "catch(e) { 'ok' }"),
            "ok");
  Install();
  Script(R"(
    interceptor.on('view.loadTemplate', (e,c) => c.proceed({url:'patched-3'}));
    savedDispose();
  )");
  EXPECT_EQ(Dispatch().patch.GetProperty("url").StdString(), "patched-3");
}

TEST_F(HostScriptInterceptorTest,
       SavedChainFunctionsOutliveDispatchAndProvider) {
  Install();
  Script(R"(
    globalThis.subscription = interceptor.on('view.loadTemplate', (e,c) => {
      globalThis.savedProceed = c.proceed;
      globalThis.savedMock = c.mock;
      const proceed = c.proceed;
      c.proceed = () => { throw Error('modified chain leaked'); };
      return proceed();
    });
  )");
  EXPECT_FALSE(Dispatch().failed);
  Script(R"(
    subscription.dispose();
    interceptor.on('view.loadTemplate', (e,c) => c.proceed({url:'patched-2'}));
  )");
  EXPECT_EQ(Dispatch().patch.GetProperty("url").StdString(), "patched-2");
  provider_->Uninstall();
  provider_.reset();
  LEPUS_RunGC(runtime_);
  Script(R"(
    for (const [fn, action] of [[savedProceed,'proceed'], [savedMock,'mock']]) {
      const payload = {value:7};
      const result = fn(payload);
      if (result.action !== action || result.payload !== payload)
        throw Error('invalid saved decision');
      if (Object.keys(fn().payload).length !== 0)
        throw Error('invalid default payload');
    }
    delete globalThis.savedProceed;
    delete globalThis.savedMock;
  )");
  LEPUS_RunGC(runtime_);
}

TEST_F(HostScriptInterceptorTest, MockValidatesAllCallbacksBeforeCommit) {
  Install(HostScriptInterceptor::Domain::kBTS);
  lepus::Value event(lepus::Dictionary::Create());
  auto indices = lepus::CArray::Create();
  indices->push_back(lepus::Value(0));
  indices->push_back(lepus::Value(2));
  event.SetProperty("callbackIndices", lepus::Value(indices));
  Script(
      "globalThis.d = "
      "interceptor.on('jsb.call',(e,c)=>c.mock({returnValue:7,callbacks:[{"
      "argumentIndex:0,args:[1]},{argumentIndex:2,args:[2]}]}))");
  auto result = provider_->Dispatch(InterceptKind::kCall, event);
  EXPECT_FALSE(result.failed);
  EXPECT_EQ(result.mock.GetProperty("returnValue").Number(), 7);
  EXPECT_EQ(result.mock.GetProperty("callbacks").GetLength(), 2);
  Script(
      "d.dispose(); "
      "globalThis.d = "
      "interceptor.on('jsb.call',(e,c)=>c.mock({callbacks:[{argumentIndex:0,"
      "args:[]},{argumentIndex:1,args:[]}]}))");
  result = provider_->Dispatch(InterceptKind::kCall, event);
  EXPECT_TRUE(result.failed);
  EXPECT_FALSE(result.mock.IsTable());
  Script(
      "d.dispose(); "
      "interceptor.on('jsb.call',(e,c)=>c.mock({returnValue:7,callbacks:[{"
      "argumentIndex:0,args:[1]},{argumentIndex:2,args:[2]},"
      "{argumentIndex:0,args:[3]}]}))");
  result = provider_->Dispatch(InterceptKind::kCall, event);
  EXPECT_TRUE(result.failed);
  EXPECT_FALSE(result.mock.IsTable());
  EXPECT_FALSE(result.patch.IsTable());
}

TEST_F(HostScriptInterceptorTest, ObserversReceiveDeepLoadTemplatePatches) {
  Install();
  Script(R"(
    globalThis.depth = 0;
    globalThis.action = 'proceed';
    globalThis.seen = [];
    interceptor.on('view.loadTemplate', (_, chain) => {
      let data = 0;
      for (let i = 0; i < depth; ++i) data = {x: data};
      return chain[action]({initialData: data});
    });
    interceptor.observe('view.loadTemplate', event => {
      let data = event.request.initialData;
      let count = 0;
      while (data && typeof data === 'object') {
        data = data.x;
        ++count;
      }
      seen.push(count + ':' + data);
    });
  )");
  const auto before = Interceptor::FailureCount();
  for (const char* action : {"proceed", "next", "finalize"}) {
    Script((std::string("action = '") + action + "'; seen = [];").c_str());
    for (int depth : {60, 61}) {
      Script(("depth = " + std::to_string(depth)).c_str());
      auto result = Dispatch();
      ASSERT_FALSE(result.failed);
      auto data = result.patch.GetProperty("initialData");
      for (int i = 0; i < depth; ++i) {
        ASSERT_TRUE(data.IsTable());
        data = data.GetProperty("x");
      }
      ASSERT_TRUE(data.IsNumber());
      EXPECT_EQ(data.Number(), 0);
      EXPECT_EQ(Interceptor::FailureCount(), before);
    }
    EXPECT_EQ(EvalString("seen.join(',')"), "60:0,61:0");
  }
}

TEST_F(HostScriptInterceptorTest, ObserverCopyFailureIsReported) {
  Install();
  Script(R"(
    globalThis.calls = 0;
    interceptor.observe('view.loadTemplate', () => ++calls);
  )");
  lepus::Value data(0);
  for (int i = 0; i < 62; ++i) {
    lepus::Value parent(lepus::Dictionary::Create());
    parent.SetProperty("x", data);
    data = std::move(parent);
  }
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("initialData", data);
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("request", request);
  const auto before = Interceptor::FailureCount();
  EXPECT_FALSE(provider_->Dispatch(InterceptKind::kLoadTemplate, event).failed);
  EXPECT_EQ(EvalString("String(calls)"), "0");
  EXPECT_EQ(Interceptor::FailureCount(), before + 1);
}

TEST_F(HostScriptInterceptorTest, LoadTemplateUrlDoesNotUpdateStoredViewUrl) {
  const char* committed_url = "https://example.com/current";
  Interceptor::UpdateViewUrl(1, committed_url);
  Install();
  Script(R"(
    globalThis.snapshots = [];
    interceptor.on('view.loadTemplate', (e, c) => {
      snapshots.push(e);
      return c.proceed({url: 'https://example.com/redirected'});
    });
  )");
  for (const char* url :
       {"https://example.com/first", "https://example.com/next", ""}) {
    lepus::Value request(lepus::Dictionary::Create());
    request.SetProperty("url", lepus::Value(url));
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("request", request);
    auto result = provider_->Dispatch(InterceptKind::kLoadTemplate, event);
    EXPECT_FALSE(result.failed);
    EXPECT_EQ(EvalString("snapshots[snapshots.length - 1].viewURL"), url);
    EXPECT_EQ(Interceptor::ViewUrl(1), committed_url);
  }
  EXPECT_EQ(EvalString("snapshots[0].viewURL"), "https://example.com/first");
  Interceptor::ClearViewUrl(1);
}

TEST_F(HostScriptInterceptorTest,
       TracksCurrentViewUrlAcrossLoadsAndShellReplacement) {
  const char* url = "https://example.com/card?query=a%2Fb#entry";
  const char* next_url = "https://example.com/next";
  for (auto [domain, kind, name] :
       {std::tuple{Interceptor::Domain::kUI, InterceptKind::kUpdateMetaData,
                   "view.updateMetaData"},
        std::tuple{Interceptor::Domain::kBTS, InterceptKind::kCall,
                   "jsb.call"}}) {
    Install(domain);
    Script(("globalThis.urls = [];"
            "globalThis.snapshots = [];"
            "interceptor.on('" +
            std::string(name) + R"(', (e, c) => {
              const d = Object.getOwnPropertyDescriptor(e, 'viewURL');
              urls.push(d.enumerable && !d.writable && !d.configurable
                            ? e.viewURL : 'mutable');
              snapshots.push(e);
              return c.proceed();
            });)")
               .c_str());
    EXPECT_FALSE(Dispatch(kind).failed);
    EXPECT_EQ(EvalString("urls.pop()"), "");
    Interceptor::UpdateViewUrl(1, url);
    EXPECT_FALSE(Dispatch(kind).failed);
    EXPECT_EQ(EvalString("urls.pop()"), url);
    Interceptor::UpdateViewUrl(1, next_url);
    // Shell replacement preserves the latest URL associated with the View.
    Interceptor::RegisterView(1);
    Interceptor::DestroyView(1);
    EXPECT_FALSE(Dispatch(kind).failed);
    EXPECT_EQ(EvalString("urls.pop()"), next_url);
    EXPECT_EQ(EvalString("snapshots[1].viewURL"), url);
    Interceptor::UpdateViewUrl(1, "");
    EXPECT_FALSE(Dispatch(kind).failed);
    EXPECT_EQ(EvalString("urls.pop()"), "");
    Interceptor::UpdateViewUrl(1, next_url);
    Interceptor::ClearViewUrl(1);
    EXPECT_FALSE(Dispatch(kind).failed);
    EXPECT_EQ(EvalString("urls.pop()"), "");
    provider_->Uninstall();
    provider_.reset();
  }
}

TEST_F(HostScriptInterceptorTest, CreatePatchesValidateEveryField) {
  Install();
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty("threadStrategy", lepus::Value(1));
  request.SetProperty("fontScale", lepus::Value(1));
  lepus::Value device(lepus::Dictionary::Create());
  device.SetProperty("width", lepus::Value(1080));
  device.SetProperty("height", lepus::Value(2400));
  request.SetProperty("deviceScreenSize", device);
  // A View under construction has no identity.
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("request", request);
  Script(R"(
    globalThis.patch = undefined;
    interceptor.on('view.create', (e, c, v) => {
      if (e.viewURL !== '' || v !== null || 'viewId' in e)
        throw Error('unexpected View identity');
      return c.proceed(patch);
    });
  )");
  Script(R"(patch = {threadStrategy: 3, enableJSRuntime: false,
      enableAirStrictMode: true, enableMTSModule: true,
      forceDarkAllowed: true, density: 2.5, fontScale: 1.5,
      presetMeasuredSpec: {width: 0x400002d0, height: -2147482368},
      screenSize: {width: 720, height: 1280}, lynxViewConfig: {a: 'b'},
      deviceScreenSize: {width: 1080, height: 2400}})");
  auto result = provider_->Dispatch(InterceptKind::kCreate, event);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(result.patch.GetProperty("threadStrategy").Number(), 3);
  EXPECT_EQ(result.patch.GetProperty("presetMeasuredSpec").GetLength(), 2);
  EXPECT_EQ(result.patch.GetProperty("presetMeasuredSpec")
                .GetProperty("height")
                .Number(),
            -2147482368.0);
  for (const char* invalid :
       {"{threadStrategy: 4}", "{threadStrategy: 1.5}",
        "{deviceScreenSize: {width: 1, height: 2400}}",
        "{presetMeasuredSpec: {widthMode: 'fill'}}", "{presetMeasuredSpec: {}}",
        "{screenSize: {width: 0, height: 1}}", "{screenSize: {width: 1}}",
        "{density: 0}", "{fontScale: -1}", "{enableJSRuntime: 1}",
        "{lynxViewConfig: {a: 1}}", "{backgroundColor: 0xff00ff00}",
        "{independentJSContext: true}"}) {
    Script(("patch = " + std::string(invalid)).c_str());
    EXPECT_TRUE(provider_->Dispatch(InterceptKind::kCreate, event).failed)
        << invalid;
  }
}

TEST_F(HostScriptInterceptorTest, ViewportPatchesAreValidatedPerField) {
  Install();
  Script(R"(
    globalThis.patch = undefined;
    interceptor.on('view.updateViewport', (e, c) => c.proceed(patch));
  )");
  Script("patch = {height: -2147482048}");
  auto result = Dispatch(InterceptKind::kUpdateViewport);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(result.patch.GetProperty("height").Number(), -2147482048.0);
  for (const char* invalid :
       {"{width: -1}", "{width: 2147483648}", "{width: 1.5}",
        "{widthMode: 'exact'}", "{height: '1'}", "{url: 'x'}"}) {
    Script(("patch = " + std::string(invalid)).c_str());
    EXPECT_TRUE(Dispatch(InterceptKind::kUpdateViewport).failed) << invalid;
  }
}

TEST_F(HostScriptInterceptorTest, ResourceFetchRedirectsOrAnswersWithBytes) {
  Install();
  Script(R"(
    globalThis.decide = undefined;
    interceptor.on('resource.fetch', (e, c) => decide(e.request, c));
  )");
  Script("decide = (r, c) => c.proceed({...r, url: r.url + '-patched'})");
  auto result = Dispatch(InterceptKind::kResourceFetch);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(result.patch.GetProperty("url").StdString(), "original-patched");
  Script("decide = (r, c) => c.mock({bytes: new Uint8Array([1, 2]).buffer})");
  result = Dispatch(InterceptKind::kResourceFetch);
  ASSERT_FALSE(result.failed);
  EXPECT_EQ(result.mock.GetProperty("bytes").ByteArray()->GetLength(), 2u);
  for (const char* invalid :
       {"(r, c) => c.mock({bytes: new ArrayBuffer(0)})",
        "(r, c) => c.mock({bytes: new ArrayBuffer(1), url: 'x'})",
        "(r, c) => c.mock({})", "(r, c) => c.proceed({type: 'lazyBundle'})",
        "(r, c) => c.proceed({url: ''})"}) {
    Script(("decide = " + std::string(invalid)).c_str());
    result = Dispatch(InterceptKind::kResourceFetch);
    EXPECT_TRUE(result.failed) << invalid;
    EXPECT_FALSE(result.mock.IsTable()) << invalid;
  }
}

TEST_F(HostScriptInterceptorTest, ResourceFetchRechecksViewAndHandlerOnUI) {
  Install(HostScriptInterceptor::Domain::kUI);
  Interceptor::RegisterView(7);
  Interceptor::UpdateViewUrl(7, "page");
  EXPECT_FALSE(Interceptor::HasResourceFetchHandler(7));
  Script(R"(
    globalThis.seen = [];
    globalThis.subscription = interceptor.on('resource.fetch', (event, chain) => {
      seen.push([event.viewId, event.viewURL, event.request.url,
                 event.resourceType].join(' '));
      return chain.proceed({url: 'target'});
    });
  )");
  // Checking from the requester must not enter the UI provider.
  std::thread requester([] {
    EXPECT_TRUE(Interceptor::HasResourceFetchHandler(7));
    EXPECT_FALSE(Interceptor::HasResourceFetchHandler(-1));
  });
  requester.join();
  auto result = Interceptor::DispatchResourceFetch(7, "original", "externalJs");
  EXPECT_EQ(result.patch.GetProperty("url").StdString(), "target");

  Interceptor::DestroyView(7);
  Interceptor::ClearViewUrl(7);
  EXPECT_FALSE(Interceptor::DispatchResourceFetch(7, "destroyed", "lazyBundle")
                   .patch.IsTable());
  Interceptor::RegisterView(7);
  Script("subscription.dispose()");
  EXPECT_FALSE(Interceptor::HasResourceFetchHandler(7));
  EXPECT_FALSE(Interceptor::DispatchResourceFetch(7, "disposed", "lazyBundle")
                   .patch.IsTable());
  EXPECT_EQ(EvalString("seen.join(',')"), "7 page original externalJs");
  Interceptor::DestroyView(7);
}

TEST_F(HostScriptInterceptorTest, TracksExistingLogContextIDsIncludingZero) {
  Interceptor::RegisterView(-1);
  EXPECT_FALSE(Interceptor::IsViewAlive(-1));
  Interceptor::RegisterView(0);
  Interceptor::RegisterView(42);
  // A replacement engine for the same View may register before the old one
  // is destroyed.
  Interceptor::RegisterView(0);
  EXPECT_TRUE(Interceptor::IsViewAlive(0));
  Interceptor::DestroyView(0);
  EXPECT_TRUE(Interceptor::IsViewAlive(0));
  Interceptor::DestroyView(0);
  EXPECT_FALSE(Interceptor::IsViewAlive(0));
  Interceptor::DestroyView(0);
  EXPECT_FALSE(Interceptor::IsViewAlive(0));
  EXPECT_TRUE(Interceptor::IsViewAlive(42));
  Interceptor::DestroyView(42);
}

TEST_F(HostScriptInterceptorTest,
       ToolGlobalTamperingDoesNotCrashOrBreakDispatch) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.mode = 'proceed';
    globalThis.sym = Symbol('ignored');
    interceptor.on('jsb.call', (event, chain) => {
      if (mode === 'throwGetter') {
        return { action: 'proceed', payload: { get args() { throw Error('boom'); } } };
      }
      return chain.proceed({ args: ['ok'], [sym]: 1 });
    });
    interceptor.on('jsb.callback', (event, chain) =>
      Promise.resolve(chain.proceed({ args: ['async-ok'] })));
    Object.prototype.polluted = 123;
    Object.keys = null;
    Object.getPrototypeOf = null;
    globalThis.Object = null;
    Function.prototype.call = () => { throw Error('tampered-call'); };
    Promise.prototype.then = () => { throw Error('tampered-then'); };
  )");

  auto make_args_event = []() {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    return event;
  };
  auto sync_res = provider_->Dispatch(InterceptKind::kCall, make_args_event());
  ASSERT_FALSE(sync_res.failed);
  EXPECT_EQ(sync_res.patch.GetProperty("args").GetProperty(0).StdString(),
            "ok");

  Script("mode = 'throwGetter';");
  auto bad_res = provider_->Dispatch(InterceptKind::kCall, make_args_event());
  EXPECT_TRUE(bad_res.failed);

  Script("mode = 'proceed';");
  auto recovered = provider_->Dispatch(InterceptKind::kCall, make_args_event());
  ASSERT_FALSE(recovered.failed);
  EXPECT_EQ(recovered.patch.GetProperty("args").GetProperty(0).StdString(),
            "ok");

  auto cb_res =
      provider_->Dispatch(InterceptKind::kCallback, make_args_event());
  ASSERT_TRUE(cb_res.pending);
  InterceptResult completed;
  int calls = 0;
  cb_res.pending([&](InterceptResult r) {
    ++calls;
    completed = std::move(r);
  });
  DrainJobs();
  ASSERT_EQ(calls, 1);
  ASSERT_FALSE(completed.failed);
  EXPECT_EQ(completed.patch.GetProperty("args").GetProperty(0).StdString(),
            "async-ok");
}

TEST_F(HostScriptInterceptorTest,
       AsyncCallbackNextSurvivesPriorDisposeAndChecksSelfDispose) {
  Install(Interceptor::Domain::kBTS);
  auto make_event = []() {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    return event;
  };

  // Race A: handler 2 disposes handler 1 after handler 1 resolved to next().
  Script(R"(
    globalThis.sub1 = interceptor.on('jsb.callback', (e, c) =>
      Promise.resolve(c.next()));
    globalThis.sub2 = interceptor.on('jsb.callback', (e, c) => {
      sub1.dispose();
      return c.proceed({ args: ['from-h2'] });
    });
  )");
  auto res_a = provider_->Dispatch(InterceptKind::kCallback, make_event());
  ASSERT_TRUE(res_a.pending);
  InterceptResult out_a;
  int calls_a = 0;
  res_a.pending([&](InterceptResult r) {
    ++calls_a;
    out_a = std::move(r);
  });
  DrainJobs();
  ASSERT_EQ(calls_a, 1);
  EXPECT_FALSE(out_a.cancelled);
  EXPECT_FALSE(out_a.failed);
  EXPECT_EQ(out_a.patch.GetProperty("args").GetProperty(0).StdString(),
            "from-h2");
  Script("sub2.dispose();");

  // Race B: handler 2 disposes itself before returning a Promise.
  Script(R"(
    globalThis.sub1 = interceptor.on('jsb.callback', (e, c) =>
      Promise.resolve(c.next()));
    globalThis.sub2 = interceptor.on('jsb.callback', (e, c) => {
      sub2.dispose();
      return new Promise(() => {});
    });
  )");
  auto res_b = provider_->Dispatch(InterceptKind::kCallback, make_event());
  ASSERT_TRUE(res_b.pending);
  InterceptResult out_b;
  int calls_b = 0;
  res_b.pending([&](InterceptResult r) {
    ++calls_b;
    out_b = std::move(r);
  });
  DrainJobs();
  ASSERT_EQ(calls_b, 1);
  EXPECT_TRUE(out_b.cancelled);
  Script("sub1.dispose();");

  // Failure reporting: handler 2 throwing after async next() increments count.
  Script(R"(
    globalThis.sub1 = interceptor.on('jsb.callback', (e, c) =>
      Promise.resolve(c.next()));
    globalThis.sub2 = interceptor.on('jsb.callback', () => {
      throw Error('downstream-boom');
    });
  )");
  const auto before_failures = Interceptor::FailureCount();
  auto res_c = provider_->Dispatch(InterceptKind::kCallback, make_event());
  ASSERT_TRUE(res_c.pending);
  InterceptResult out_c;
  res_c.pending([&](InterceptResult r) { out_c = std::move(r); });
  DrainJobs();
  EXPECT_TRUE(out_c.failed);
  EXPECT_EQ(Interceptor::FailureCount(), before_failures + 1);
}

TEST_F(HostScriptInterceptorTest, RenderOnlyDestroyCancelsPendingCallbackOnce) {
  Install(Interceptor::Domain::kBTS);
  Interceptor::RegisterView(77);
  Script("interceptor.on('jsb.callback', () => new Promise(() => {}));");
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("viewId", lepus::Value("77"));
  event.SetProperty("args", lepus::Value(lepus::CArray::Create()));
  auto res = provider_->Dispatch(InterceptKind::kCallback, event);
  ASSERT_TRUE(res.pending);
  int calls = 0;
  bool cancelled = false;
  res.pending([&](InterceptResult r) {
    ++calls;
    cancelled = r.cancelled;
  });
  Interceptor::DestroyView(77);
  EXPECT_EQ(calls, 1);
  EXPECT_TRUE(cancelled);
  // A second destroy notification must not re-fire completion.
  Interceptor::DestroyView(77);
  EXPECT_EQ(calls, 1);
}

lepus::Value MakeJsbCall(bool with_callback = true) {
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("viewId", lepus::Value("1"));
  auto indices = lepus::CArray::Create();
  if (with_callback) indices->push_back(lepus::Value(0));
  event.SetProperty("callbackIndices", lepus::Value(indices));
  event.SetProperty("args", lepus::Value(lepus::CArray::Create()));
  return event;
}

TEST_F(HostScriptInterceptorTest,
       UnarmedAsyncBinderDropsPendingStateOnDestroy) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.call', (e, c) => c.mock({
      returnValue: 'ok',
      callbacks: [new Promise(() => {})]
    }));
  )");
  {
    auto res = provider_->Dispatch(InterceptKind::kCall, MakeJsbCall());
    ASSERT_FALSE(res.failed);
    ASSERT_TRUE(res.pending);
    // Drop res.pending without invoking it to exercise UnarmedGuard cleanup.
  }
  auto res2 = provider_->Dispatch(InterceptKind::kCall, MakeJsbCall());
  ASSERT_FALSE(res2.failed);
  EXPECT_EQ(res2.mock.GetProperty("returnValue").StdString(), "ok");
}

TEST_F(HostScriptInterceptorTest, MockCallIgnoresUndefinedOptionalFields) {
  Install(Interceptor::Domain::kBTS);
  Script("interceptor.on('jsb.call', (e, c) => c.mock(globalThis.payload));");
  auto dispatch = [&](const std::string& expr, bool with_callback = true) {
    Script(("globalThis.payload = " + expr + ";").c_str());
    return provider_->Dispatch(InterceptKind::kCall,
                               MakeJsbCall(with_callback));
  };

  auto sync = dispatch("{ returnValue: 7, callbacks: undefined }", false);
  ASSERT_FALSE(sync.failed);
  ASSERT_TRUE(sync.mock.IsTable());
  EXPECT_EQ(sync.mock.GetProperty("returnValue").Number(), 7);
  EXPECT_FALSE(sync.mock.Contains("callbacks"));
  EXPECT_FALSE(sync.pending);

  auto empty =
      dispatch("{ returnValue: undefined, callbacks: undefined }", false);
  ASSERT_FALSE(empty.failed);
  ASSERT_TRUE(empty.mock.IsTable());
  EXPECT_FALSE(empty.mock.Contains("returnValue"));
  EXPECT_FALSE(empty.mock.Contains("callbacks"));
  EXPECT_FALSE(empty.pending);

  Script("globalThis.cb = { argumentIndex: 0, args: [42] };");
  for (bool deferred : {false, true}) {
    SCOPED_TRACE(deferred);
    auto result = dispatch(
        deferred ? "{returnValue: undefined, callbacks: [Promise.resolve(cb)]}"
                 : "{returnValue: undefined, callbacks: [cb]}");
    ASSERT_FALSE(result.failed);
    ASSERT_TRUE(result.mock.IsTable());
    EXPECT_FALSE(result.mock.Contains("returnValue"));
    ASSERT_EQ(static_cast<bool>(result.pending), deferred);
    if (deferred) {
      std::vector<InterceptResult> delivered;
      result.pending(
          [&](InterceptResult r) { delivered.push_back(std::move(r)); });
      DrainJobs();
      ASSERT_EQ(delivered.size(), 1u);
      result = std::move(delivered[0]);
      ASSERT_FALSE(result.failed);
    }
    auto callbacks = result.mock.GetProperty("callbacks");
    ASSERT_EQ(callbacks.GetLength(), 1);
    auto args = callbacks.GetProperty(0).GetProperty("args");
    EXPECT_EQ(args.GetProperty(0).Number(), 42);
  }

  // Inherited callbacks must not arm mock promises.
  Script("Object.prototype.callbacks = [Promise.resolve(cb)];");
  auto inherited = dispatch("{ returnValue: 3 }");
  Script("delete Object.prototype.callbacks;");
  ASSERT_FALSE(inherited.failed);
  ASSERT_TRUE(inherited.mock.IsTable());
  EXPECT_EQ(inherited.mock.GetProperty("returnValue").Number(), 3);
  EXPECT_FALSE(inherited.mock.Contains("callbacks"));
  EXPECT_FALSE(inherited.pending);

  // Non-enumerable own callbacks must not bridge or leak mock promises.
  auto non_enum = dispatch(
      "Object.defineProperty({ returnValue: 4 }, 'callbacks', "
      "{ value: [Promise.resolve(cb)], enumerable: false })");
  ASSERT_FALSE(non_enum.failed);
  ASSERT_TRUE(non_enum.mock.IsTable());
  EXPECT_EQ(non_enum.mock.GetProperty("returnValue").Number(), 4);
  EXPECT_FALSE(non_enum.mock.Contains("callbacks"));
  EXPECT_FALSE(non_enum.pending);

  for (const char* expr :
       {"{ returnValue: 7, callbacks: null }",
        "{ returnValue: 7, callbacks: [undefined] }",
        "{ returnValue: 7, extra: undefined }", "{ unknown: undefined }"}) {
    SCOPED_TRACE(expr);
    const auto before = Interceptor::FailureCount();
    auto rejected = dispatch(expr);
    EXPECT_TRUE(rejected.failed);
    EXPECT_FALSE(rejected.mock.IsTable());
    EXPECT_FALSE(rejected.pending);
    EXPECT_EQ(Interceptor::FailureCount(), before + 1);
  }
}

TEST_F(HostScriptInterceptorTest, MockCallPreservesPriorNextContextOnly) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.nextCtx = undefined;
    interceptor.on('jsb.call', (e, c) => {
      if (e.method !== 'redirected' || e.args[0] !== 'changed') {
        throw Error('downstream handler did not see prior next patch');
      }
      return c.mock({ returnValue: 7 });
    });
    interceptor.on('jsb.call', (e, c) =>
      c.next({ method: 'redirected', args: ['changed'], context: nextCtx }),
      { priority: 'high' });
  )");

  auto make_event = [] {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));
    event.SetProperty("method", lepus::Value("original"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    return event;
  };

  Script("nextCtx = { traceId: 't1' };");
  auto with_obj = provider_->Dispatch(InterceptKind::kCall, make_event());
  ASSERT_FALSE(with_obj.failed);
  ASSERT_TRUE(with_obj.mock.IsTable());
  EXPECT_EQ(with_obj.mock.GetProperty("returnValue").Number(), 7);
  ASSERT_TRUE(with_obj.patch.IsTable());
  EXPECT_EQ(with_obj.patch.GetLength(), 1);
  EXPECT_FALSE(with_obj.patch.Contains("method"));
  EXPECT_FALSE(with_obj.patch.Contains("args"));
  EXPECT_EQ(
      with_obj.patch.GetProperty("context").GetProperty("traceId").StdString(),
      "t1");

  Script("nextCtx = null;");
  auto with_null = provider_->Dispatch(InterceptKind::kCall, make_event());
  ASSERT_FALSE(with_null.failed);
  ASSERT_TRUE(with_null.mock.IsTable());
  ASSERT_TRUE(with_null.patch.IsTable());
  EXPECT_EQ(with_null.patch.GetLength(), 1);
  EXPECT_TRUE(with_null.patch.Contains("context"));
  EXPECT_TRUE(with_null.patch.GetProperty("context").IsNil());

  Script("nextCtx = undefined;");
  auto with_undef = provider_->Dispatch(InterceptKind::kCall, make_event());
  ASSERT_FALSE(with_undef.failed);
  ASSERT_TRUE(with_undef.mock.IsTable());
  EXPECT_FALSE(with_undef.patch.IsTable());
}

TEST_F(HostScriptInterceptorTest, AsyncMockRejectsDuplicateCallbackIndices) {
  Install(Interceptor::Domain::kBTS);

  // Sync + async both targeting index 0: async settlement must fail.
  Script(R"(
    globalThis.sub = interceptor.on('jsb.call', (e, c) => c.mock({
      callbacks: [
        { argumentIndex: 0, args: ['sync'] },
        Promise.resolve({ argumentIndex: 0, args: ['dup-async'] }),
      ],
    }));
  )");
  const auto before_sync_dup = Interceptor::FailureCount();
  auto res1 = provider_->Dispatch(InterceptKind::kCall, MakeJsbCall());
  ASSERT_FALSE(res1.failed);
  ASSERT_TRUE(res1.pending);
  std::vector<InterceptResult> settled1;
  res1.pending([&](InterceptResult r) { settled1.push_back(std::move(r)); });
  DrainJobs();
  ASSERT_EQ(settled1.size(), 1u);
  EXPECT_TRUE(settled1[0].failed);
  EXPECT_EQ(Interceptor::FailureCount(), before_sync_dup + 1);
  Script("sub.dispose();");

  // Two async Promises both targeting index 0: first succeeds, second fails.
  Script(R"(
    interceptor.on('jsb.call', (e, c) => c.mock({
      callbacks: [
        Promise.resolve({ argumentIndex: 0, args: ['first'] }),
        Promise.resolve({ argumentIndex: 0, args: ['second'] }),
      ],
    }));
  )");
  const auto before_async_dup = Interceptor::FailureCount();
  auto res2 = provider_->Dispatch(InterceptKind::kCall, MakeJsbCall());
  ASSERT_FALSE(res2.failed);
  ASSERT_TRUE(res2.pending);
  std::vector<InterceptResult> settled2;
  res2.pending([&](InterceptResult r) { settled2.push_back(std::move(r)); });
  DrainJobs();
  ASSERT_EQ(settled2.size(), 2u);
  EXPECT_FALSE(settled2[0].failed);
  EXPECT_TRUE(settled2[1].failed);
  EXPECT_EQ(Interceptor::FailureCount(), before_async_dup + 1);
}

TEST_F(HostScriptInterceptorTest,
       AsyncCallbackNextBlocksReentrantDispatchAndThrowsTypeError) {
  Install(Interceptor::Domain::kBTS);
  // Unknown event and wrong domain must throw TypeError.
  EXPECT_EQ(EvalString(R"(
    (() => {
      const checks = [];
      for (const name of ['unknown.event', 'view.create']) {
        try {
          interceptor.on(name, () => {});
          checks.push('no-throw');
        } catch (e) {
          checks.push(e instanceof TypeError ? 'TypeError' : e.name);
        }
      }
      return checks.join(',');
    })()
  )"),
            "TypeError,TypeError");

  // Expose a native hook in Tool Realm that attempts reentrant Dispatch().
  bool reentrant_failed = false;
  {
    Napi::ContextScope ctx(env_);
    Napi::HandleScope scope(env_);
    struct ReenterData {
      HostScriptBridge* bridge;
      bool* failed;
    };
    auto* data = new ReenterData{provider_.get(), &reentrant_failed};
    auto trigger = Napi::Function::New(
        env_,
        [](const Napi::CallbackInfo& info) -> Napi::Value {
          auto* d = static_cast<ReenterData*>(info.Data());
          lepus::Value ev(lepus::Dictionary::Create());
          ev.SetProperty("viewId", lepus::Value("1"));
          ev.SetProperty("args", lepus::Value(lepus::CArray::Create()));
          *d->failed = d->bridge->Dispatch(InterceptKind::kCall, ev).failed;
          return info.Env().Undefined();
        },
        "reenter", data);
    trigger.AddFinalizer(data, [](napi_env, void* ptr, void*) {
      delete static_cast<ReenterData*>(ptr);
    });
    env_.Global().Set("__reenter", trigger);
  }
  Script(R"(
    interceptor.on('jsb.call', (e, c) => c.proceed());
    interceptor.on('jsb.callback', (e, c) => Promise.resolve(c.next()));
    interceptor.on('jsb.callback', (e, c) => {
      __reenter();
      return c.proceed({ args: ['done'] });
    });
  )");
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty("viewId", lepus::Value("1"));
  auto args = lepus::CArray::Create();
  args->push_back(lepus::Value("orig"));
  event.SetProperty("args", lepus::Value(args));

  const auto failures_before = Interceptor::FailureCount();
  auto res = provider_->Dispatch(InterceptKind::kCallback, event);
  ASSERT_TRUE(res.pending);
  InterceptResult out;
  res.pending([&](InterceptResult r) { out = std::move(r); });
  DrainJobs();
  EXPECT_TRUE(reentrant_failed);
  EXPECT_EQ(Interceptor::FailureCount(), failures_before + 1);
  ASSERT_FALSE(out.failed);
  EXPECT_EQ(out.patch.GetProperty("args").GetProperty(0).StdString(), "done");
}

TEST_F(HostScriptInterceptorEnvTest, PlatformChannelQueryDispatchAndEvent) {
  class FakePlatformProxy final : public HostScriptPlatformProxy {
   public:
    std::optional<std::string> Query(const std::string& key,
                                     const std::string& params_json) override {
      if (key == "appInfo") return "{\"params\":" + params_json + "}";
      return std::nullopt;
    }

    bool Dispatch(const std::string& op, PlatformCommandPayload payload,
                  CommandCallback callback) override {
      if (op != "echo") return false;
      PlatformCommandResult result;
      result.result_json = payload.params_json;
      result.has_binary = payload.has_binary;
      result.binary = std::move(payload.binary);
      if (callback) callback(std::nullopt, std::move(result));
      return true;
    }
  };

  auto ui_runner = fml::MakeRefCounted<QueuedTaskRunner>();
  auto& registry = HostScriptPlatformRegistry::GetInstance();
  registry.SetUIRunner(ui_runner);
  registry.SetProxy(std::make_shared<FakePlatformProxy>());

  HostScriptBridge::Config cfg;
  cfg.domain = HostScriptBridge::Domain::kBTS;
  cfg.runner = task_runner_;
  auto bridge = HostScriptBridge::Create(fw_env_, std::move(cfg));
  ASSERT_NE(bridge, nullptr);
  ASSERT_TRUE(bridge->Bootstrap());

  {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    fw_env_.Global().Set("__bridge", bridge->CreateObject());
    fw_env_.RunScript(R"(
      globalThis.__events = [];
      globalThis.__results = {};
      __bridge.setCallbacks(null, (type, payload) => {
        __events.push([type, payload.type, payload.payloadJson]);
      }, null);
      __results.qHit = __bridge.query('platform.appInfo', {paramsJson: '{"v":1}'});
      __results.qMiss = __bridge.query('platform.unknown');
      __results.echoAccepted = __bridge.dispatch(
        'platform.echo',
        {paramsJson: '{"msg":"hi"}', binary: new Uint8Array([3, 4]).buffer},
        (err, res) => {
          __results.echo = {
            err,
            json: res && res.resultJson,
            bytes: res && res.binary ? Array.from(new Uint8Array(res.binary)) : null
          };
        }
      );
      __results.unknownAccepted = __bridge.dispatch(
        'platform.unknown', {}, (err) => { __results.unknownErr = err; });
    )");
  }

  ui_runner->Flush();
  task_runner_->Flush();
  registry.EmitEvent("network.change", "{\"online\":true}");
  task_runner_->Flush();

  registry.SetProxy(nullptr);
  {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    fw_env_.RunScript(R"(
      __results.noProxyAccepted = __bridge.dispatch(
        'platform.echo', {}, (err) => { __results.noProxyErr = err; });
    )");
    auto summary =
        fw_env_.RunScript("JSON.stringify({r: __results, e: __events})")
            .ToString()
            .Utf8Value();
    EXPECT_EQ(
        summary,
        "{\"r\":{\"qHit\":\"{\\\"params\\\":{\\\"v\\\":1}}\",\"qMiss\":null,"
        "\"echoAccepted\":true,\"unknownAccepted\":true,"
        "\"echo\":{\"err\":null,\"json\":\"{\\\"msg\\\":\\\"hi\\\"}\","
        "\"bytes\":[3,4]},\"unknownErr\":\"UNSUPPORTED_COMMAND\","
        "\"noProxyErr\":\"INVALID_STATE\",\"noProxyAccepted\":false},"
        "\"e\":[[\"platform.network.change\",\"network.change\","
        "\"{\\\"online\\\":true}\"]]}");
  }

  bridge->Detach();
  registry.SetUIRunner(nullptr);
}

TEST_F(HostScriptInterceptorTest, DebugScriptsFifoEvictionAndPreviewCompact) {
  Install(Interceptor::Domain::kBTS);
  const std::string long_source =
      "const  payload =\n  '" + std::string(240, 'x') + "';";
  for (int i = 1; i <= 1005; ++i) {
    const std::string src = (i == 1005)
                                ? long_source
                                : ("globalThis.n = " + std::to_string(i) + ";");
    provider_->NotifyScriptBegin("evaluate", 1, 1, "eval.js", src);
    provider_->NotifyScriptEnd(1, true, true, "");
  }

  const std::string expr = std::string(R"(JSON.stringify((() => {
    const list = hsrFramework.debug.scripts({ limit: 2 });
    const evicted = hsrFramework.debug.scriptSource(1);
    const oldest = hsrFramework.debug.scriptSource(6);
    const latest = hsrFramework.debug.scriptSource(1005);
    return {
      total: list.total,
      dropped: list.dropped,
      tailIds: list.items.map(x => x.entryId),
      previewLen: list.items[1].sourcePreview.length,
      previewEndsDots: list.items[1].sourcePreview.endsWith('...'),
      sourceLen: list.items[1].sourceLength,
      evictedFound: evicted.found,
      oldestFound: oldest.found,
      oldestSource: oldest.source,
      latestExact: latest.source === )") +
                           "\"const  payload =\\n  '" + std::string(240, 'x') +
                           "';\"" + R"(
    };
  })()))";
  auto summary = EvalString(expr.c_str());
  EXPECT_EQ(summary,
            "{\"total\":1000,\"dropped\":5,\"tailIds\":[1004,1005],"
            "\"previewLen\":203,"
            "\"previewEndsDots\":true,\"sourceLen\":262,\"evictedFound\":false,"
            "\"oldestFound\":true,\"oldestSource\":\"globalThis.n = 6;\","
            "\"latestExact\":true}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesRecordsMultiStepChainObserversAndOutcomes) {
  Install(Interceptor::Domain::kBTS);
  provider_->NotifyScriptBegin("loadScript", 1, 0, "base.js",
                               "/* base handlers */");
  Script(R"(
    interceptor.on('jsb.call', function highPatch(e, c) {
      return c.next({ args: ['patched', 2] });
    }, { priority: 'high' });
    interceptor.observe('jsb.call', function callObserver(e) {}, {
      priority: 'low',
    });
    interceptor.on('jsb.call', function lowSkipped(e, c) {
      return c.proceed();
    }, { priority: 'low' });
    interceptor.observe('jsb.result', function resObserver(e) {});
  )");
  provider_->NotifyScriptEnd(1, true, true, "");

  provider_->NotifyScriptBegin("evaluate", 1, 1, "eval.js",
                               "/* mid handler */");
  Script(R"(
    interceptor.on('jsb.call', function midDecide(e, c) {
      if (e.method === 'mockMethod') return c.mock({ returnValue: 'mocked' });
      return c.proceed();
    });
  )");
  provider_->NotifyScriptEnd(1, true, true, "");

  auto dispatch_call = [&](const char* view_id, const char* inv_id,
                           const char* method) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value(view_id));
    event.SetProperty("invocationId", lepus::Value(inv_id));
    event.SetProperty("module", lepus::Value("Bridge"));
    event.SetProperty("method", lepus::Value(method));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    args->push_back(lepus::Value(1));
    event.SetProperty("args", lepus::Value(args));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    return provider_->Dispatch(InterceptKind::kCall, event);
  };

  ASSERT_FALSE(dispatch_call("v1", "inv-1", "patchMethod").failed);
  ASSERT_FALSE(dispatch_call("v2", "inv-2", "mockMethod").failed);
  {
    lepus::Value res_event(lepus::Dictionary::Create());
    res_event.SetProperty("viewId", lepus::Value("v2"));
    res_event.SetProperty("invocationId", lepus::Value("inv-2"));
    res_event.SetProperty("module", lepus::Value("Bridge"));
    res_event.SetProperty("method", lepus::Value("mockMethod"));
    res_event.SetProperty("value", lepus::Value("raw-res"));
    ASSERT_FALSE(provider_->Dispatch(InterceptKind::kResult, res_event).failed);
  }

  auto summary = EvalString(R"(JSON.stringify((() => {
    const res = hsrFramework.debug.traces();
    return {
      domain: res.domain,
      total: res.total,
      dropped: res.dropped,
      items: res.items.map(t => ({
        traceId: t.traceId,
        event: t.event,
        viewId: t.viewId,
        invocationId: t.invocationId,
        module: t.module,
        method: t.method,
        input: t.inputPreview,
        outcome: t.finalOutcome,
        output: t.finalOutputPreview,
        error: t.error,
        steps: t.steps.map(s => ({
          src: s.sourceEntryId,
          pri: s.priority,
          name: s.name,
          action: s.action,
          patch: s.patchPreview,
          mock: s.mockPreview,
        })),
      })),
    };
  })()))");

  EXPECT_EQ(
      summary,
      "{\"domain\":\"bts\",\"total\":3,\"dropped\":0,\"items\":["
      "{\"traceId\":1,\"event\":\"jsb.call\",\"viewId\":\"v1\","
      "\"invocationId\":\"inv-1\",\"module\":\"Bridge\","
      "\"method\":\"patchMethod\","
      "\"input\":{\"module\":\"Bridge\",\"method\":\"patchMethod\","
      "\"args\":[\"orig\",1]},"
      "\"outcome\":\"patched\",\"output\":{\"args\":[\"patched\",2]},"
      "\"error\":null,\"steps\":["
      "{\"src\":1,\"pri\":-1,\"name\":\"highPatch\",\"action\":\"next\","
      "\"patch\":{\"args\":[\"patched\",2]}},"
      "{\"src\":2,\"pri\":0,\"name\":\"midDecide\",\"action\":\"proceed\"},"
      "{\"src\":1,\"pri\":1,\"name\":\"callObserver\",\"action\":\"observe\"}]}"
      ","
      "{\"traceId\":2,\"event\":\"jsb.call\",\"viewId\":\"v2\","
      "\"invocationId\":\"inv-2\",\"module\":\"Bridge\","
      "\"method\":\"mockMethod\","
      "\"input\":{\"module\":\"Bridge\",\"method\":\"mockMethod\","
      "\"args\":[\"orig\",1]},"
      "\"outcome\":\"mocked\",\"output\":{\"returnValue\":\"mocked\"},"
      "\"error\":null,\"steps\":["
      "{\"src\":1,\"pri\":-1,\"name\":\"highPatch\",\"action\":\"next\","
      "\"patch\":{\"args\":[\"patched\",2]}},"
      "{\"src\":2,\"pri\":0,\"name\":\"midDecide\",\"action\":\"mock\","
      "\"mock\":{\"returnValue\":\"mocked\"}},"
      "{\"src\":1,\"pri\":1,\"name\":\"callObserver\",\"action\":\"observe\"}]}"
      ","
      "{\"traceId\":3,\"event\":\"jsb.result\",\"viewId\":\"v2\","
      "\"invocationId\":\"inv-2\",\"module\":\"Bridge\","
      "\"method\":\"mockMethod\","
      "\"input\":{\"module\":\"Bridge\",\"method\":\"mockMethod\","
      "\"value\":\"raw-res\"},"
      "\"outcome\":\"original\",\"output\":{\"value\":\"raw-res\"},"
      "\"error\":null,\"steps\":["
      "{\"src\":1,\"pri\":0,\"name\":\"resObserver\",\"action\":\"observe\"}]}]"
      "}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesRecordsErrorsInvalidDecisionsAndFilters) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.call', function handler(e, c) {
      if (e.method === 'throwErr') throw new Error('boom-handler');
      if (e.method === 'badDec') return 123;
      return c.proceed();
    });
    interceptor.observe('jsb.call', function obs(e) {
      if (e.method === 'obsErr') throw new Error('boom-obs');
    });
    interceptor.on('jsb.result', function okRes(e, c) {
      return c.proceed();
    });
  )");

  auto dispatch_call = [&](const char* view_id, const char* inv_id,
                           const char* method) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value(view_id));
    event.SetProperty("invocationId", lepus::Value(inv_id));
    event.SetProperty("module", lepus::Value("M"));
    event.SetProperty("method", lepus::Value(method));
    event.SetProperty("args", lepus::Value(lepus::CArray::Create()));
    event.SetProperty("callbackIndices", lepus::Value(lepus::CArray::Create()));
    return provider_->Dispatch(InterceptKind::kCall, event);
  };

  EXPECT_TRUE(dispatch_call("v1", "i1", "throwErr").failed);
  EXPECT_TRUE(dispatch_call("v1", "i2", "badDec").failed);
  EXPECT_FALSE(dispatch_call("v2", "i3", "obsErr").failed);
  EXPECT_FALSE(dispatch_call("v2", "i4", "cleanOk").failed);
  {
    lepus::Value res_event(lepus::Dictionary::Create());
    res_event.SetProperty("viewId", lepus::Value("v2"));
    res_event.SetProperty("invocationId", lepus::Value("i4"));
    res_event.SetProperty("module", lepus::Value("M"));
    res_event.SetProperty("method", lepus::Value("cleanOk"));
    res_event.SetProperty("value", lepus::Value(42));
    EXPECT_FALSE(provider_->Dispatch(InterceptKind::kResult, res_event).failed);
  }

  auto summary = EvalString(R"(JSON.stringify((() => {
    const errs = hsrFramework.debug.traces({ onlyErrors: true });
    const byView = hsrFramework.debug.traces({ viewId: 'v1' });
    const byInv = hsrFramework.debug.traces({ invocationId: 'i4' });
    const byEvent = hsrFramework.debug.traces({ event: 'jsb.result' });
    const lim1 = hsrFramework.debug.traces({ limit: 1 });
    const lim0 = hsrFramework.debug.traces({ limit: 0 });
    return {
      errSummaries: errs.items.map(t => ({
        id: t.traceId,
        outcome: t.finalOutcome,
        hasErr: t.error !== null,
        actions: t.steps.map(s => s.action),
        stepErrs: t.steps.filter(s => s.error).map(s => s.error.includes('boom') || s.error.includes('Invalid')),
      })),
      byViewIds: byView.items.map(t => t.traceId),
      byInvEvents: byInv.items.map(t => t.event),
      byEventIds: byEvent.items.map(t => t.traceId),
      lim1Ids: lim1.items.map(t => t.traceId),
      lim0Total: lim0.total,
      lim0Len: lim0.items.length,
    };
  })()))");

  EXPECT_EQ(summary,
            "{\"errSummaries\":["
            "{\"id\":1,\"outcome\":\"fallback_on_error\",\"hasErr\":true,"
            "\"actions\":[\"throw\",\"observe\"],\"stepErrs\":[true]},"
            "{\"id\":2,\"outcome\":\"fallback_on_error\",\"hasErr\":true,"
            "\"actions\":[\"invalid\",\"observe\"],\"stepErrs\":[true]},"
            "{\"id\":3,\"outcome\":\"proceeded\",\"hasErr\":false,"
            "\"actions\":[\"proceed\",\"throw\"],\"stepErrs\":[true]}],"
            "\"byViewIds\":[1,2],"
            "\"byInvEvents\":[\"jsb.call\",\"jsb.result\"],"
            "\"byEventIds\":[5],"
            "\"lim1Ids\":[5],"
            "\"lim0Total\":5,\"lim0Len\":0}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesSafePreviewHandlesBytesSpecialValuesAndDefaultLimit) {
  Install(Interceptor::Domain::kUI);
  const std::string long_url = "https://example.com/" + std::string(400, 'a');
  Script(R"(
    interceptor.on('resource.fetch', (e, c) =>
      c.mock({ bytes: new Uint8Array([1, 2, 3, 4]).buffer }));
    interceptor.on('view.loadTemplate', (e, c) => c.proceed());
  )");

  {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("v-bin"));
    event.SetProperty("resourceType", lepus::Value("template"));
    lepus::Value req(lepus::Dictionary::Create());
    req.SetProperty("url", lepus::Value(long_url));
    event.SetProperty("request", req);
    ASSERT_FALSE(
        provider_->Dispatch(InterceptKind::kResourceFetch, event).failed);
  }
  {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("v-bin"));
    lepus::Value req(lepus::Dictionary::Create());
    req.SetProperty("url", lepus::Value("tpl"));
    auto bytes = std::make_unique<uint8_t[]>(6);
    req.SetProperty(
        "source", lepus::Value(lepus::ByteArray::Create(std::move(bytes), 6)));
    event.SetProperty("request", req);
    ASSERT_FALSE(
        provider_->Dispatch(InterceptKind::kLoadTemplate, event).failed);
  }
  // Emit enough additional events to exceed DEFAULT_TRACE_LIMIT (200).
  for (int i = 0; i < 203; ++i) {
    ASSERT_FALSE(Dispatch(InterceptKind::kLoadTemplate).failed);
  }

  auto summary = EvalString(R"(JSON.stringify((() => {
    const def = hsrFramework.debug.traces();
    const all = hsrFramework.debug.traces({ limit: 300 });
    return {
      defTotal: def.total,
      defLen: def.items.length,
      defFirstId: def.items[0].traceId,
      allLen: all.items.length,
      resUrlLen: all.items[0].inputPreview.request.url.length,
      resMockBytes: all.items[0].finalOutputPreview.bytes,
      tplSourceBytes: all.items[1].inputPreview.source,
    };
  })()))");

  EXPECT_EQ(summary,
            "{\"defTotal\":205,\"defLen\":200,\"defFirstId\":6,\"allLen\":205,"
            "\"resUrlLen\":420,"
            "\"resMockBytes\":{\"kind\":\"bytes\",\"byteLength\":4},"
            "\"tplSourceBytes\":{\"kind\":\"bytes\",\"byteLength\":6}}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesHandlesDeepPatchProtoKeysAndUnsafeHandlerName) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    interceptor.on('jsb.result', (e, c) => {
      let deep = { leaf: 'ok' };
      for (let i = 0; i < 59; i++) deep = { n: deep };
      return c.proceed({ value: deep });
    });
    const fnGetter = (e, c) => c.next();
    Object.defineProperty(fnGetter, 'name', {
      get() {
        throw new Error('name-getter-boom');
      },
    });
    interceptor.on('jsb.call', fnGetter);
    const fnProxy = new Proxy((e, c) => c.proceed(), {
      getOwnPropertyDescriptor() {
        throw new Error('proxy-boom');
      },
    });
    interceptor.on('jsb.call', fnProxy);
  )");

  {
    lepus::Value res_event(lepus::Dictionary::Create());
    res_event.SetProperty("viewId", lepus::Value("v-deep"));
    res_event.SetProperty("module", lepus::Value("M"));
    res_event.SetProperty("method", lepus::Value("deep"));
    res_event.SetProperty("value", lepus::Value(1));
    auto res = provider_->Dispatch(InterceptKind::kResult, res_event);
    ASSERT_FALSE(res.failed);
    // Confirm the native patch retains all 60 nested levels intact.
    lepus::Value cur = res.patch.GetProperty("value");
    for (int i = 0; i < 59; ++i) {
      ASSERT_TRUE(cur.IsTable()) << "depth " << i;
      cur = cur.GetProperty("n");
    }
    ASSERT_TRUE(cur.IsTable());
    EXPECT_EQ(cur.GetProperty("leaf").StdString(), "ok");
  }

  {
    lepus::Value call_event(lepus::Dictionary::Create());
    call_event.SetProperty("viewId", lepus::Value("v-proto"));
    call_event.SetProperty("module", lepus::Value("M"));
    call_event.SetProperty("method", lepus::Value("proto"));
    auto args = lepus::CArray::Create();
    lepus::Value arg_prim(lepus::Dictionary::Create());
    arg_prim.SetProperty("__proto__", lepus::Value("raw-proto"));
    lepus::Value nested(lepus::Dictionary::Create());
    nested.SetProperty("nested", lepus::Value(42));
    lepus::Value arg_obj(lepus::Dictionary::Create());
    arg_obj.SetProperty("__proto__", nested);
    args->push_back(arg_prim);
    args->push_back(arg_obj);
    call_event.SetProperty("args", lepus::Value(args));
    call_event.SetProperty("callbackIndices",
                           lepus::Value(lepus::CArray::Create()));
    ASSERT_FALSE(provider_->Dispatch(InterceptKind::kCall, call_event).failed);
  }

  auto summary = EvalString(R"(JSON.stringify((() => {
    const items = hsrFramework.debug.traces().items;
    let node = items[0].steps[0].patchPreview.value;
    let depth = 0;
    while (node && typeof node === 'object') {
      node = node.n;
      depth++;
    }
    const a0 = items[1].inputPreview.args[0];
    const a1 = items[1].inputPreview.args[1];
    return {
      count: items.length,
      deepOutcome: items[0].finalOutcome,
      deepMarker: node,
      deepDepth: depth,
      protoPrim: Object.getOwnPropertyDescriptor(a0, '__proto__')?.value,
      protoObjNested: Object.getOwnPropertyDescriptor(a1, '__proto__')?.value?.nested,
      protoObjIsPlain: Object.getPrototypeOf(a1) === Object.prototype,
      callNames: items[1].steps.map(s => s.name),
    };
  })()))");

  EXPECT_EQ(
      summary,
      "{\"count\":2,\"deepOutcome\":\"patched\",\"deepMarker\":\"[MaxDepth]\","
      "\"deepDepth\":55,\"protoPrim\":\"raw-proto\",\"protoObjNested\":42,"
      "\"protoObjIsPlain\":true,\"callNames\":[\"\",\"\"]}");
}

TEST_F(HostScriptInterceptorTest,
       DebugInterceptorsListsActiveHandlersWithPriorityObserveAndDisposal) {
  Install(Interceptor::Domain::kBTS);
  provider_->NotifyScriptBegin("loadScript", 1, 0, "base.js", "/* base */");
  Script(R"(
    globalThis.hLow = interceptor.on('jsb.call', function lowCall(e, c) {
      return c.next();
    }, { priority: 'low' });
    interceptor.observe('jsb.call', function callObs(e) {});
    interceptor.on('jsb.result', function resFn(e, c) { return c.proceed(); });
  )");
  provider_->NotifyScriptEnd(1, true, true, "");

  provider_->NotifyScriptBegin("evaluate", 1, 1, "eval.js", "/* eval */");
  Script(R"(
    globalThis.hHigh = interceptor.on('jsb.call', function highCall(e, c) {
      return c.next();
    }, { priority: 'high' });
    globalThis.hMid = interceptor.on('jsb.call', function midCall(e, c) {
      return c.proceed();
    });
  )");
  provider_->NotifyScriptEnd(1, true, true, "");

  auto before = EvalString(R"(JSON.stringify((() => {
    const all = hsrFramework.debug.interceptors();
    const calls = hsrFramework.debug.interceptors({ event: 'jsb.call' });
    return {
      domain: all.domain,
      total: all.total,
      callItems: calls.items.map(x => ({
        event: x.event,
        pri: x.priority,
        ord: x.orderIndex,
        obs: x.observe,
        src: x.sourceEntryId,
        name: x.name,
        hasTs: x.registeredAt > 0,
      })),
    };
  })()))");

  EXPECT_EQ(before,
            "{\"domain\":\"bts\",\"total\":5,\"callItems\":["
            "{\"event\":\"jsb.call\",\"pri\":-1,\"ord\":0,\"obs\":false,"
            "\"src\":2,\"name\":\"highCall\",\"hasTs\":true},"
            "{\"event\":\"jsb.call\",\"pri\":0,\"ord\":1,\"obs\":true,"
            "\"src\":1,\"name\":\"callObs\",\"hasTs\":true},"
            "{\"event\":\"jsb.call\",\"pri\":0,\"ord\":2,\"obs\":false,"
            "\"src\":2,\"name\":\"midCall\",\"hasTs\":true},"
            "{\"event\":\"jsb.call\",\"pri\":1,\"ord\":3,\"obs\":false,"
            "\"src\":1,\"name\":\"lowCall\",\"hasTs\":true}]}");

  Script("hMid.dispose();");
  auto after = EvalString(R"(JSON.stringify(
    hsrFramework.debug.interceptors({ event: 'jsb.call' }).items.map(x => [
      x.name, x.orderIndex, x.observe
    ])))");
  EXPECT_EQ(after,
            "[[\"highCall\",0,false],[\"callObs\",1,true],[\"lowCall\",2,"
            "false]]");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesAsyncCallbackSettlementObserverRejectionAndCancellation) {
  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.resolvers = [];
    globalThis.rejectors = [];
    interceptor.on('jsb.call', function syncCall(e, c) {
      return c.proceed();
    });
    interceptor.on('jsb.callback', function asyncCb(e, c) {
      if (e.method === 'rejectCase') {
        return new Promise((_, reject) => rejectors.push(reject));
      }
      return new Promise((resolve) => resolvers.push({ resolve, c }));
    });
    interceptor.on('jsb.callback', function tailCb(e, c) {
      return c.proceed();
    });
    interceptor.observe('jsb.callback', function cbObs(e) {});
  )");

  auto make_cb = [](const char* view_id, const char* method) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value(view_id));
    event.SetProperty("module", lepus::Value("M"));
    event.SetProperty("method", lepus::Value(method));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    return event;
  };

  // 1. Start async callback, then run a sync jsb.call while pending so sync
  // finishes first (traceId=1) and late async callback gets traceId=2.
  auto res1 =
      provider_->Dispatch(InterceptKind::kCallback, make_cb("1", "lateCase"));
  ASSERT_TRUE(res1.pending);
  InterceptResult settled1;
  res1.pending([&](InterceptResult r) { settled1 = std::move(r); });

  {
    lepus::Value call_ev(lepus::Dictionary::Create());
    call_ev.SetProperty("viewId", lepus::Value("1"));
    call_ev.SetProperty("module", lepus::Value("M"));
    call_ev.SetProperty("method", lepus::Value("syncFirst"));
    call_ev.SetProperty("args", lepus::Value(lepus::CArray::Create()));
    call_ev.SetProperty("callbackIndices",
                        lepus::Value(lepus::CArray::Create()));
    ASSERT_FALSE(provider_->Dispatch(InterceptKind::kCall, call_ev).failed);
  }
  EXPECT_EQ(EvalString("JSON.stringify((() => { const r = "
                       "hsrFramework.debug.traces({ afterTraceId: 1 }); "
                       "return [r.cursor, r.hasMore, r.items.length]; })())"),
            "[1,false,0]");

  Script("resolvers[0].resolve(resolvers[0].c.next({ args: ['patched'] }));");
  DrainJobs();
  ASSERT_FALSE(settled1.failed);
  EXPECT_EQ(settled1.patch.GetProperty("args").GetProperty(0u).StdString(),
            "patched");

  // 2. Async rejection still runs downstream observer and preserves message.
  auto res2 =
      provider_->Dispatch(InterceptKind::kCallback, make_cb("1", "rejectCase"));
  ASSERT_TRUE(res2.pending);
  InterceptResult settled2;
  res2.pending([&](InterceptResult r) { settled2 = std::move(r); });
  Script("rejectors[0](new Error('async-boom'));");
  DrainJobs();
  EXPECT_TRUE(settled2.failed);

  // 3. Armed callback cancelled by view destruction.
  auto res3 = provider_->Dispatch(InterceptKind::kCallback,
                                  make_cb("99", "destroyCase"));
  ASSERT_TRUE(res3.pending);
  InterceptResult settled3;
  res3.pending([&](InterceptResult r) { settled3 = std::move(r); });
  provider_->OnViewDestroyed(99);
  task_runner_->Flush();
  EXPECT_TRUE(settled3.cancelled);

  // 4. Unarmed callback dropped without binding completion.
  {
    auto res4 = provider_->Dispatch(InterceptKind::kCallback,
                                    make_cb("1", "unarmedCase"));
    ASSERT_TRUE(res4.pending);
  }
  task_runner_->Flush();

  auto summary = EvalString(R"(JSON.stringify((() => {
    const after1 = hsrFramework.debug.traces({ afterTraceId: 1 });
    return {
      cursor: after1.cursor,
      hasMore: after1.hasMore,
      items: after1.items.map(t => ({
        id: t.traceId,
        method: t.method,
        outcome: t.finalOutcome,
        err: t.error,
        out: t.finalOutputPreview,
        steps: t.steps.map(s => [s.name, s.action, s.error || null]),
      })),
    };
  })()))");

  EXPECT_EQ(
      summary,
      "{\"cursor\":5,\"hasMore\":false,\"items\":["
      "{\"id\":2,\"method\":\"lateCase\",\"outcome\":\"patched\",\"err\":null,"
      "\"out\":{\"args\":[\"patched\"]},"
      "\"steps\":[[\"asyncCb\",\"next\",null],[\"tailCb\",\"proceed\",null],"
      "[\"cbObs\",\"observe\",null]]},"
      "{\"id\":3,\"method\":\"rejectCase\",\"outcome\":\"fallback_on_error\","
      "\"err\":\"async-boom\","
      "\"steps\":[[\"asyncCb\",\"throw\",\"async-boom\"],"
      "[\"cbObs\",\"observe\",null]]},"
      "{\"id\":4,\"method\":\"destroyCase\",\"outcome\":\"cancelled\","
      "\"err\":\"Pending callback cancelled\","
      "\"steps\":[[\"asyncCb\",\"async_wait\",null]]},"
      "{\"id\":5,\"method\":\"unarmedCase\",\"outcome\":\"cancelled\","
      "\"err\":\"Unarmed callback dropped\","
      "\"steps\":[[\"asyncCb\",\"async_wait\",null]]}]}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesCursorPaginationAndPassiveRecording) {
  Install(Interceptor::Domain::kUI);
  Interceptor::RegisterView(77);

  EXPECT_FALSE(provider_->HasHandlers(InterceptKind::kLoadTemplate));
  EXPECT_TRUE(provider_->IsTraceEnabled(InterceptKind::kLoadTemplate));
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            provider_);
  EXPECT_FALSE(Interceptor::HasResourceFetchHandler(77));
  EXPECT_TRUE(Interceptor::ShouldDispatchResourceFetch(77));

  for (int i = 0; i < 4; ++i) {
    auto res = Dispatch(InterceptKind::kLoadTemplate);
    EXPECT_FALSE(res.failed);
    EXPECT_FALSE(res.patch.IsTable());
  }
  {
    auto res = Interceptor::DispatchResourceFetch(77, "https://example.com/a",
                                                  "template");
    EXPECT_FALSE(res.failed);
    EXPECT_FALSE(res.patch.IsTable());
    EXPECT_FALSE(res.mock.IsTable());
  }

  auto summary = EvalString(R"(JSON.stringify((() => {
    const p1 = hsrFramework.debug.traces({ afterTraceId: 0, limit: 2 });
    const p2 = hsrFramework.debug.traces({ afterTraceId: p1.cursor, limit: 2 });
    const p3 = hsrFramework.debug.traces({ afterTraceId: p2.cursor, limit: 2 });
    const p4 = hsrFramework.debug.traces({ afterTraceId: p3.cursor, limit: 2 });
    const p0 = hsrFramework.debug.traces({ afterTraceId: 0, limit: 0 });
    return {
      p1: [p1.items.map(t => t.traceId), p1.cursor, p1.hasMore, p1.missed],
      p2: [p2.items.map(t => t.traceId), p2.cursor, p2.hasMore, p2.missed],
      p3: [p3.items.map(t => [t.traceId, t.event, t.finalOutcome, t.steps.length]), p3.cursor, p3.hasMore, p3.missed],
      p4: [p4.items.length, p4.cursor, p4.hasMore, p4.missed],
      p0: [p0.items.length, p0.cursor, p0.hasMore, p0.missed],
    };
  })()))");

  EXPECT_EQ(summary,
            "{\"p1\":[[1,2],2,true,false],"
            "\"p2\":[[3,4],4,true,false],"
            "\"p3\":[[[5,\"resource.fetch\",\"original\",0]],5,false,false],"
            "\"p4\":[0,5,false,false],"
            "\"p0\":[0,0,true,false]}");

  // ObserveResourceFetch records passive traces without running active handlers
  // (preventing races when a handler registers after a non-blocking handoff).
  Script(R"(
    globalThis.resourceCalls = 0;
    interceptor.on('resource.fetch', (e, c) => {
      globalThis.resourceCalls++;
      return c.proceed({ url: e.request.url + '#intercepted' });
    });
  )");
  ASSERT_TRUE(Interceptor::HasResourceFetchHandler(77));
  Interceptor::ObserveResourceFetch(77, "https://example.com/passive-only",
                                    "externalJs");
  EXPECT_EQ(EvalString("String(globalThis.resourceCalls)"), "0");

  auto obs_summary = EvalString(R"(JSON.stringify((() => {
    const r = hsrFramework.debug.traces({ afterTraceId: 5 });
    return r.items.map(t => [
      t.traceId, t.event, t.finalOutcome, t.steps.length,
      t.inputPreview.resourceType, t.inputPreview.request.url
    ]);
  })()))");
  EXPECT_EQ(obs_summary,
            "[[6,\"resource.fetch\",\"original\",0,\"externalJs\","
            "\"https://example.com/passive-only\"]]");

  // ObserveResourceFetch also honors setTracing(false).
  struct ResetTracing {
    ~ResetTracing() { Interceptor::SetTracingEnabled(true); }
  } reset_tracing;
  EXPECT_EQ(EvalString("String(hsrFramework.debug.setTracing(false))"),
            "false");
  Interceptor::ObserveResourceFetch(77, "https://example.com/suppressed",
                                    "externalJs");
  EXPECT_EQ(EvalString("String(hsrFramework.debug.traces().total)"), "6");
  EXPECT_EQ(EvalString("String(hsrFramework.debug.setTracing(true))"), "true");

  Interceptor::DestroyView(77);
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesSetTracingTogglesPassiveAndActiveRecording) {
  struct ResetTracing {
    ~ResetTracing() {
      Interceptor::SetTracingEnabled(true);
      Interceptor::DestroyView(88);
    }
  } reset;

  Install(Interceptor::Domain::kUI);
  Interceptor::RegisterView(88);

  ASSERT_TRUE(Interceptor::IsTracingEnabled());
  ASSERT_FALSE(Dispatch(InterceptKind::kLoadTemplate).failed);

  // Disabling tracing stops both passive hooks and active-handler trace
  // recording while keeping existing traces and active interception intact.
  EXPECT_EQ(EvalString("String(hsrFramework.debug.setTracing(false))"),
            "false");
  EXPECT_FALSE(Interceptor::IsTracingEnabled());
  EXPECT_FALSE(provider_->IsTraceEnabled(InterceptKind::kLoadTemplate));
  EXPECT_EQ(Interceptor::Current({InterceptKind::kLoadTemplate},
                                 Interceptor::Domain::kUI),
            nullptr);
  EXPECT_FALSE(Interceptor::ShouldDispatchResourceFetch(88));
  ASSERT_FALSE(Dispatch(InterceptKind::kLoadTemplate).failed);

  Script(R"(
    interceptor.on('view.loadTemplate', (e, c) =>
      c.proceed({ url: 'patched-while-off' }));
  )");
  auto while_off = Dispatch(InterceptKind::kLoadTemplate);
  ASSERT_FALSE(while_off.failed);
  EXPECT_EQ(while_off.patch.GetProperty("url").StdString(),
            "patched-while-off");

  EXPECT_EQ(EvalString(R"(JSON.stringify((() => {
    const off = hsrFramework.debug.traces();
    let badType = '';
    try { hsrFramework.debug.setTracing('no'); } catch (e) { badType = e.name; }
    return { tracing: off.tracing, total: off.total, badType };
  })()))"),
            "{\"tracing\":false,\"total\":1,\"badType\":\"TypeError\"}");

  EXPECT_EQ(EvalString("String(hsrFramework.debug.setTracing(true))"), "true");
  EXPECT_TRUE(Interceptor::IsTracingEnabled());
  EXPECT_TRUE(Interceptor::ShouldDispatchResourceFetch(88));
  auto while_on = Dispatch(InterceptKind::kLoadTemplate);
  ASSERT_FALSE(while_on.failed);
  EXPECT_EQ(while_on.patch.GetProperty("url").StdString(), "patched-while-off");

  EXPECT_EQ(EvalString(R"(JSON.stringify((() => {
    const on = hsrFramework.debug.traces();
    return {
      tracing: on.tracing,
      total: on.total,
      outcomes: on.items.map(t => t.finalOutcome),
    };
  })()))"),
            "{\"tracing\":true,\"total\":2,\"outcomes\":[\"original\","
            "\"patched\"]}");
}

TEST_F(HostScriptInterceptorTest,
       DebugTracesSetTracingDropsPendingCallbackDraftOnSettleAndCancel) {
  struct ResetTracing {
    ~ResetTracing() { Interceptor::SetTracingEnabled(true); }
  } reset;

  Install(Interceptor::Domain::kBTS);
  Script(R"(
    globalThis.resolvers = [];
    interceptor.on('jsb.callback', (e, c) =>
      new Promise(resolve => resolvers.push({ resolve, c })));
    interceptor.on('jsb.callback', (e, c) => c.proceed());
  )");

  auto make_cb = [](const char* view_id) {
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value(view_id));
    event.SetProperty("module", lepus::Value("M"));
    event.SetProperty("method", lepus::Value("asyncOp"));
    auto args = lepus::CArray::Create();
    args->push_back(lepus::Value("orig"));
    event.SetProperty("args", lepus::Value(args));
    return event;
  };

  // Start two pending callbacks while tracing is enabled, then disable tracing
  // before either settles or cancels.
  auto res1 = provider_->Dispatch(InterceptKind::kCallback, make_cb("1"));
  ASSERT_TRUE(res1.pending);
  InterceptResult settled1;
  res1.pending([&](InterceptResult r) { settled1 = std::move(r); });

  auto res2 = provider_->Dispatch(InterceptKind::kCallback, make_cb("99"));
  ASSERT_TRUE(res2.pending);
  InterceptResult settled2;
  res2.pending([&](InterceptResult r) { settled2 = std::move(r); });

  EXPECT_EQ(EvalString("String(hsrFramework.debug.setTracing(false))"),
            "false");

  // Callback 1 settles and still applies its patch; callback 2 cancels on view
  // destruction. Neither should publish a trace once tracing is disabled.
  Script("resolvers[0].resolve(resolvers[0].c.next({ args: ['resumed'] }));");
  DrainJobs();
  ASSERT_FALSE(settled1.failed);
  EXPECT_EQ(settled1.patch.GetProperty("args").GetProperty(0u).StdString(),
            "resumed");

  provider_->OnViewDestroyed(99);
  task_runner_->Flush();
  EXPECT_TRUE(settled2.cancelled);

  EXPECT_EQ(EvalString("JSON.stringify((() => { const r = "
                       "hsrFramework.debug.traces(); return { tracing: "
                       "r.tracing, total: r.total }; })())"),
            "{\"tracing\":false,\"total\":0}");
}

std::string DeepModuleJson() {
  std::string json;
  for (int depth = 0; depth < 40; ++depth) json += R"({"children":[)";
  json += R"({"__hsrErr":{"code":"BUSINESS","message":"leaf"}})";
  for (int depth = 0; depth < 40; ++depth) json += "]}";
  return json;
}

TEST_F(HostScriptInterceptorTest, NativeModulesListHasCallSyncAndAsync) {
  class FakeNativeModuleProxy final : public HostScriptPlatformProxy {
   public:
    std::optional<std::string> Query(const std::string& key,
                                     const std::string& params_json) override {
      if (key == "hostScriptNativeModules.list")
        return "[\"Echo\",\"HostActions\"]";
      if (key == "hostScriptNativeModules.has") {
        return params_json.find("\"HostActions\"") != std::string::npos
                   ? "true"
                   : "false";
      }
      if (key == "hostScriptNativeModules.callSync") {
        if (params_json.find("\"ping\"") != std::string::npos) {
          return "{\"ok\":true,\"result\":{\"pong\":true}}";
        }
        if (params_json.find("\"nested\"") != std::string::npos) {
          return "{\"ok\":true,\"result\":" + DeepModuleJson() + "}";
        }
        if (params_json.find("\"business\"") != std::string::npos) {
          return R"({"ok":true,"result":{"__hsrErr":{"code":"BUSINESS","message":"ok"}}})";
        }
        if (params_json.find("\"boom\"") != std::string::npos) {
          return "{\"ok\":false,\"code\":\"PLATFORM_ERROR\",\"message\":\"sync "
                 "failed\"}";
        }
        return "{\"ok\":false,\"code\":\"UNSUPPORTED_COMMAND\","
               "\"message\":\"unknown sync method\"}";
      }
      return std::nullopt;
    }

    bool Dispatch(const std::string& op, PlatformCommandPayload payload,
                  CommandCallback callback) override {
      if (op != "hostScriptNativeModules.call") return false;
      if (payload.params_json.find("\"fail\"") != std::string::npos) {
        if (callback) {
          callback("UNSUPPORTED_COMMAND:Unknown handler", std::nullopt);
        }
        return true;
      }
      PlatformCommandResult result;
      result.result_json = "{\"code\":0,\"echo\":" + payload.params_json + "}";
      result.has_binary = payload.has_binary;
      result.binary = std::move(payload.binary);
      if (callback) callback(std::nullopt, std::move(result));
      return true;
    }
  };

  auto ui_runner = fml::MakeRefCounted<QueuedTaskRunner>();
  auto& registry = HostScriptPlatformRegistry::GetInstance();
  registry.SetUIRunner(ui_runner);
  registry.SetProxy(std::make_shared<FakeNativeModuleProxy>());

  Install(Interceptor::Domain::kBTS, {}, task_runner_);
  Script(R"(
    globalThis.__nm = {
      list: hostScriptNativeModules.list(),
      hasHit: hostScriptNativeModules.has('HostActions'),
      hasMiss: hostScriptNativeModules.has('Missing'),
      syncOk: hostScriptNativeModules.callSync('HostActions', 'ping'),
      syncErr: null,
      asyncOk: null,
      asyncBin: null,
      asyncErr: null,
    };
    try {
      hostScriptNativeModules.callSync('HostActions', 'boom');
    } catch (e) {
      __nm.syncErr = { code: e.code, message: e.message };
    }
    const mod = hostScriptNativeModules.get('HostActions');
    mod.call('open', { url: 'lynx://demo' }).then((res) => {
      __nm.asyncOk = res;
    });
    let binaryReads = 0;
    hostScriptNativeModules.call(
      'Echo',
      'bytes',
      { tag: 'bin' },
      {
        get binary() {
          return ++binaryReads === 1 ? new Uint8Array([9, 8]).buffer : undefined;
        },
      }
    ).then((res) => {
      __nm.asyncBin = {
        code: res.data.code,
        bytes: Array.from(new Uint8Array(res.binary)),
      };
    });
    mod.call('fail').catch((e) => {
      __nm.asyncErr = { code: e.code, message: e.message };
    });
  )");

  ui_runner->Flush();
  task_runner_->Flush();
  DrainJobs();

  EXPECT_EQ(EvalString(R"(
    hostScriptNativeModules.callSync('HostActions', 'business').__hsrErr.message
  )"),
            "ok");
  EXPECT_EQ(EvalString(R"(
    (() => {
      let node = hostScriptNativeModules.callSync('HostActions', 'nested');
      for (let i = 0; i < 40; ++i) node = node.children[0];
      return node.__hsrErr.message;
    })()
  )"),
            "leaf");

  auto summary = EvalString("JSON.stringify(__nm)");
  EXPECT_EQ(
      summary,
      "{\"list\":[\"Echo\",\"HostActions\"],\"hasHit\":true,\"hasMiss\":false,"
      "\"syncOk\":{\"pong\":true},"
      "\"syncErr\":{\"code\":\"PLATFORM_ERROR\",\"message\":\"sync failed\"},"
      "\"asyncOk\":{\"code\":0,\"echo\":{\"module\":\"HostActions\","
      "\"method\":\"open\",\"params\":{\"url\":\"lynx://demo\"}}},"
      "\"asyncBin\":{\"code\":0,\"bytes\":[9,8]},"
      "\"asyncErr\":{\"code\":\"UNSUPPORTED_COMMAND\","
      "\"message\":\"Unknown handler\"}}");

  provider_->Uninstall();
  provider_.reset();
  registry.SetProxy(nullptr);
  registry.SetUIRunner(nullptr);
}

TEST_F(HostScriptInterceptorTest, NativeModulesEventsWaitForEventAndTimeout) {
  auto ui_runner = fml::MakeRefCounted<QueuedTaskRunner>();
  auto& registry = HostScriptPlatformRegistry::GetInstance();
  registry.SetUIRunner(ui_runner);

  Install(Interceptor::Domain::kBTS, {}, task_runner_);
  Script(R"(
    globalThis.__evt = {
      exact: [],
      wildcard: [],
      waited: null,
      timedOut: null,
      invalidDelay: null,
      invalidDelayFromGetter: null,
      nextWildcard: null,
      deep: null,
    };
    const mod = hostScriptNativeModules.get('HostActions');
    const sub = mod.on('auth.done', (payload, name, moduleName) => {
      __evt.exact.push([moduleName, name, payload.code]);
      mod.waitForEvent('*', { timeoutMs: 1000 }).then((next) => {
        __evt.nextWildcard = next.seq;
      });
    });
    globalThis.__disposeExact = () => sub.dispose();
    mod.on('*', (payload, name) => {
      __evt.wildcard.push([name, payload.seq]);
    });
    let filterReads = 0;
    mod.waitForEvent('auth.done', {
      timeoutMs: 1000,
      get filter() {
        return ++filterReads === 1 ? (p) => p && p.seq === 2 : undefined;
      },
    }).then((payload) => {
      __evt.waited = payload;
    });
    mod.waitForEvent('deep').then((node) => {
      for (let i = 0; i < 40; ++i) node = node.children[0];
      __evt.deep = node.__hsrErr.message;
    });
    mod.waitForEvent('never.fires', { timeoutMs: Number.MAX_VALUE }).catch((e) => {
      __evt.invalidDelay = e.code;
    });
    let timeoutReads = 0;
    mod.waitForEvent('never.fires', {
      get timeoutMs() {
        return ++timeoutReads === 1 ? Number.MAX_VALUE : 25;
      },
    }).catch((e) => {
      __evt.invalidDelayFromGetter = e.code;
    });
    mod.waitForEvent('never.fires', { timeoutMs: 25 }).catch((e) => {
      __evt.timedOut = e.code;
    });
  )");

  registry.EmitEvent("hostScriptNativeModules.event",
                     "{\"module\":\"HostActions\",\"event\":\"auth.done\","
                     "\"payload\":{\"code\":0,\"seq\":1}}");
  task_runner_->Flush();
  DrainJobs();

  Script("__disposeExact();");
  registry.EmitEvent("hostScriptNativeModules.event",
                     "{\"module\":\"HostActions\",\"event\":\"auth.done\","
                     "\"payload\":{\"code\":0,\"seq\":2}}");
  task_runner_->Flush();
  DrainJobs();

  registry.EmitEvent("hostScriptNativeModules.event",
                     R"({"module":"HostActions","event":"deep","payload":)" +
                         DeepModuleJson() + "}");
  task_runner_->Flush();
  DrainJobs();

  task_runner_->FlushDelayed();
  task_runner_->Flush();
  DrainJobs();

  auto summary = EvalString("JSON.stringify(__evt)");
  EXPECT_EQ(
      summary,
      "{\"exact\":[[\"HostActions\",\"auth.done\",0]],"
      "\"wildcard\":[[\"auth.done\",1],[\"auth.done\",2],[\"deep\",null]],"
      "\"waited\":{\"code\":0,\"seq\":2},"
      "\"timedOut\":\"TIMEOUT\",\"invalidDelay\":\"INVALID_ARGUMENT\","
      "\"invalidDelayFromGetter\":\"INVALID_ARGUMENT\","
      "\"nextWildcard\":2,\"deep\":\"leaf\"}");

  provider_->Uninstall();
  provider_.reset();
  registry.SetUIRunner(nullptr);
}

TEST_F(HostScriptInterceptorTest,
       NativeModuleSubscriptionsDisposeIndividually) {
  auto& registry = HostScriptPlatformRegistry::GetInstance();
  Install(Interceptor::Domain::kBTS, {}, task_runner_);
  Script(R"(
    globalThis.__subscriptionOrder = [];
    const mod = hostScriptNativeModules.get('HostActions');
    const shared = () => __subscriptionOrder.push('shared');
    const first = mod.on('done', shared);
    const middle = mod.on('done', () => __subscriptionOrder.push('middle'));
    const last = mod.on('done', shared);
    first.dispose();
    first.dispose();
    globalThis.__disposeRemaining = () => {
      middle.dispose();
      last.dispose();
      mod.on('done', () => __subscriptionOrder.push('new'));
    };
  )");

  const auto emit = [&] {
    registry.EmitEvent("hostScriptNativeModules.event",
                       R"({"module":"HostActions","event":"done"})");
    task_runner_->Flush();
    DrainJobs();
  };
  emit();
  EXPECT_EQ(EvalString("JSON.stringify(__subscriptionOrder)"),
            R"(["middle","shared"])");
  Script("__disposeRemaining();");
  emit();
  EXPECT_EQ(EvalString("JSON.stringify(__subscriptionOrder)"),
            R"(["middle","shared","new"])");
}

TEST_F(HostScriptInterceptorTest,
       ControlCallbackRealmOpsAndMultiToolGenerations) {
  Install(Interceptor::Domain::kBTS, {}, task_runner_);
  EXPECT_TRUE(provider_->HasControl());
  int unexpected_realm_ops = 0;
  provider_->SetRealmHandler([&](const std::string&, uint64_t id, uint64_t,
                                 const std::string&, const std::string&,
                                 const std::string&, int) {
    ++unexpected_realm_ops;
    return HostScriptBridge::RealmResult{true, {}, {}, id};
  });
  auto stale_eval = provider_->RunControl("evaluate", 99, "1+1", "stale.js",
                                          "boot()", "agent-lynx");
  EXPECT_FALSE(stale_eval.ok);
  EXPECT_EQ(stale_eval.error, "TARGET_RUNTIME_DETACHED");
  EXPECT_EQ(stale_eval.tool_id, 0u);
  EXPECT_EQ(unexpected_realm_ops, 0);
  EXPECT_EQ(provider_->Generation(), 1u);
  EXPECT_TRUE(provider_->MatchesGeneration(1));
  EXPECT_FALSE(provider_->MatchesGeneration(0));

  struct ExtraTool {
    LEPUSContext* ctx = nullptr;
    runtime::js::NapiEnvironment owner{
        std::make_unique<runtime::js::NapiEnvironment::Delegate>()};
    Napi::Env env{nullptr};
    ExtraTool(LEPUSRuntime* rt, const fml::RefPtr<fml::TaskRunner>& runner)
        : ctx(LEPUS_NewContext(rt)) {
      auto proxy = runtime::js::NapiRuntimeProxyQuickjs::Create(
          ctx, std::make_shared<runtime::js::DelegateObserver>(runner));
      env = proxy->Env();
      owner.SetRuntimeProxy(std::move(proxy));
      owner.Attach();
    }
    ~ExtraTool() {
      owner.Detach();
      LEPUS_FreeContext(ctx);
    }
  };

  ExtraTool tool2(runtime_, task_runner_);
  ExtraTool tool3(runtime_, task_runner_);
  struct UninstallBeforeFreeingExtraTools {
    std::shared_ptr<HostScriptBridge>& provider;
    ~UninstallBeforeFreeingExtraTools() {
      if (provider) {
        provider->Uninstall();
        provider.reset();
      }
    }
  } uninstall_guard{provider_};

  std::vector<std::string> realm_ops;
  provider_->SetRealmHandler([&](const std::string& op, uint64_t id,
                                 uint64_t prev_id, const std::string& ns,
                                 const std::string& src, const std::string&,
                                 int mode) -> HostScriptBridge::RealmResult {
    realm_ops.push_back(op + ":" + std::to_string(id) + ":" +
                        std::to_string(prev_id) + ":" + ns + ":" +
                        std::to_string(mode));
    if (op == "eval" && src == "shut") {
      return {false, "RUNTIME_SHUTDOWN", {}, id, false, true};
    }
    if (op == "eval") {
      return {true, {}, "{\"captured\":42}", id, true, false};
    }
    return {true, {}, {}, id ? id : 99, false, false};
  });

  {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    fw_env_.Global().Set("__port", provider_->CreateObject());
    auto res = fw_env_.RunScript(R"((() => {
      globalThis.__events = [];
      globalThis.__interceptGens = [];
      globalThis.__nextPending = null;
      let badFourth = '';
      try {
        __port.setCallbacks(null, null, null, 123);
      } catch (e) {
        badFourth = e.name;
      }
      __port.setCallbacks(
        (kind, event, viewId, viewUrl, passive, gen) => {
          __interceptGens.push([kind, passive, gen]);
          if (__nextPending) {
            const out = __nextPending;
            __nextPending = null;
            return out;
          }
          return { status: 0 };
        },
        (name, payload) => {
          __events.push({ name, payload });
        },
        null,
        (req) => {
          if (req.op === 'throw') throw new Error('ctrl-boom');
          if (req.op === 'nonObj') return 7;
          if (req.op === 'shut') {
            return __port.dispatch('realm.eval', {
              toolId: req.id, source: 'shut', url: req.url, mode: 2
            });
          }
          const c = __port.dispatch('realm.create', {
            toolId: req.id, namespace: req.namespace
          });
          const e = __port.dispatch('realm.eval', {
            toolId: c.toolId, source: req.source, url: req.url, mode: 0
          });
          if (!e.ok) return e;
          return __port.dispatch('realm.commit', {
            toolId: c.toolId, prevToolId: 1, namespace: req.namespace
          });
        }
      );
      __port.dispatch('interceptor.setActive', { kind: 5, active: true });
      return badFourth;
    })())");
    ASSERT_FALSE(fw_env_.IsExceptionPending());
    EXPECT_EQ(res.ToString().Utf8Value(), "TypeError");
  }

  EXPECT_TRUE(provider_->HasControl());
  auto ok =
      provider_->RunControl("replace", 7, "1+1", "u.js", "b()", "agent-lynx");
  EXPECT_TRUE(ok.ok);
  EXPECT_TRUE(ok.has_value);
  EXPECT_EQ(ok.value_json, "{\"captured\":42}");
  EXPECT_EQ(ok.tool_id, 7u);
  EXPECT_FALSE(ok.shutdown);

  auto shut = provider_->RunControl("shut", 7, "", "u.js");
  EXPECT_FALSE(shut.ok);
  EXPECT_TRUE(shut.shutdown);
  EXPECT_EQ(shut.error, "RUNTIME_SHUTDOWN");

  auto thrown = provider_->RunControl("throw", 1, "", "");
  EXPECT_FALSE(thrown.ok);
  EXPECT_NE(thrown.error.find("ctrl-boom"), std::string::npos);

  auto non_obj = provider_->RunControl("nonObj", 1, "", "");
  EXPECT_FALSE(non_obj.ok);
  EXPECT_EQ(non_obj.error, "JAVASCRIPT_CALL_FAILED");

  ASSERT_EQ(realm_ops.size(), 4u);
  EXPECT_EQ(realm_ops[0], "create:7:0:agent-lynx:0");
  EXPECT_EQ(realm_ops[1], "eval:7:0::0");
  EXPECT_EQ(realm_ops[2], "commit:7:1:agent-lynx:0");
  EXPECT_EQ(realm_ops[3], "eval:7:0::2");

  // Attach and commit tool 2 alongside tool 1 (prev_id = 0 keeps tool 1 alive).
  ASSERT_TRUE(provider_->AttachTool(2, tool2.env, "agent-lynx"));
  provider_->CommitTool(2, 0);
  EXPECT_EQ(provider_->Generation(), 2u);
  EXPECT_TRUE(provider_->MatchesGeneration(1));
  EXPECT_TRUE(provider_->MatchesGeneration(2));

  lepus::Value cb_ev(lepus::Dictionary::Create());
  cb_ev.SetProperty("viewId", lepus::Value("1"));
  auto set_next_pending = [&](const char* expr) {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    fw_env_.RunScript(expr);
    ASSERT_FALSE(fw_env_.IsExceptionPending());
  };

  set_next_pending(
      "__nextPending = { status: 2, asyncId: 101, handlerId: 11, toolId: 1 };");
  auto p1 =
      provider_->DispatchForGeneration(InterceptKind::kCallback, cb_ev, 1);
  ASSERT_TRUE(p1.pending);
  bool p1_cancelled = false;
  p1.pending([&](InterceptResult r) { p1_cancelled = r.cancelled; });

  set_next_pending(
      "__nextPending = { status: 2, asyncId: 102, handlerId: 12, toolId: 1 };");
  auto p2 =
      provider_->DispatchForGeneration(InterceptKind::kCallback, cb_ev, 2);
  ASSERT_TRUE(p2.pending);
  bool p2_cancelled = false;
  p2.pending([&](InterceptResult r) { p2_cancelled = r.cancelled; });

  // Rebind pending #2 from tool 1 to tool 2, then replace ONLY tool 1 with
  // tool 3: pending #1 cancels while pending #2 survives.
  set_next_pending(
      "__port.dispatch('interceptor.rebindPending', "
      "{ pendingId: 2, handlerId: 22, toolId: 2 });");
  ASSERT_TRUE(provider_->AttachTool(3, tool3.env, "default"));
  provider_->CommitTool(3, 1);
  EXPECT_TRUE(p1_cancelled);
  EXPECT_FALSE(p2_cancelled);
  EXPECT_FALSE(provider_->MatchesGeneration(1));
  EXPECT_TRUE(provider_->MatchesGeneration(2));
  EXPECT_TRUE(provider_->MatchesGeneration(3));

  // Detaching tool 2 cancels pending #2 and retires generation 2 while keeping
  // tool 3 active.
  provider_->DetachTool(2);
  EXPECT_TRUE(p2_cancelled);
  EXPECT_FALSE(provider_->MatchesGeneration(2));
  EXPECT_TRUE(provider_->MatchesGeneration(3));

  {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    auto summary = fw_env_
                       .RunScript(R"(JSON.stringify({
      gens: __interceptGens,
      attachNs: __events.filter(e => e.name === 'tool.attach')
                        .map(e => [e.payload.toolId, e.payload.namespace || '']),
      commits: __events.filter(e => e.name === 'tool.commit')
                       .map(e => [e.payload.toolId, e.payload.prevToolId, e.payload.generation]),
    }))")
                       .ToString()
                       .Utf8Value();
    EXPECT_EQ(summary,
              "{\"gens\":[[5,false,1],[5,false,2]],"
              "\"attachNs\":[[2,\"agent-lynx\"],[3,\"default\"]],"
              "\"commits\":[[2,0,2],[3,1,3]]}");
  }
}

TEST_F(HostScriptInterceptorEnvTest,
       DispatchAndSynchronousEventsUseCommonMemorySlot) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  auto loop_runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
  ASSERT_NE(loop_runner, nullptr);

  HostScriptBridge::Config cfg;
  cfg.domain = HostScriptBridge::Domain::kBTS;
  cfg.enable_interceptor = true;
  cfg.runner = loop_runner;
  auto bridge = HostScriptBridge::Create(fw_env_, std::move(cfg));
  ASSERT_NE(bridge, nullptr);
  ASSERT_TRUE(bridge->Activate());

  std::vector<std::pair<std::string, int32_t>> observed;
  {
    Napi::ContextScope ctx(fw_env_);
    Napi::HandleScope scope(fw_env_);
    struct RecordData {
      fml::RefPtr<fml::TaskRunner> runner;
      std::vector<std::pair<std::string, int32_t>>* observed;
    };
    auto* data = new RecordData{loop_runner, &observed};
    auto record = Napi::Function::New(
        fw_env_,
        [](const Napi::CallbackInfo& info) -> Napi::Value {
          auto* d = static_cast<RecordData*>(info.Data());
          d->observed->emplace_back(info[0].ToString().Utf8Value(),
                                    d->runner->GetCurrentAllocSlot());
          return info.Env().Undefined();
        },
        "recordSlot", data);
    record.AddFinalizer(data, [](napi_env, void* ptr, void*) {
      delete static_cast<RecordData*>(ptr);
    });
    fw_env_.Global().Set("__bridge", bridge->CreateObject());
    fw_env_.Global().Set("__recordSlot", record);
    fw_env_.RunScript(R"(
      let nextAsyncId = 1;
      __bridge.setCallbacks(
        (kind) => {
          __recordSlot('dispatch:' + kind);
          return { status: 2, asyncId: nextAsyncId++, handlerId: 1 };
        },
        (type) => {
          __recordSlot('event:' + type);
        },
        null
      );
      __bridge.dispatch('interceptor.setActive', { kind: 5, active: true });
    )");
    ASSERT_FALSE(fw_env_.IsExceptionPending());
  }

  constexpr int32_t kPageSlot = 7;
  ASSERT_TRUE(fml::IsValidInstanceSlot(kPageSlot));
  {
    fml::JSMemoryTrackSlot page_slot(loop_runner.get(), kPageSlot);
    lepus::Value event(lepus::Dictionary::Create());
    event.SetProperty("viewId", lepus::Value("1"));

    auto armed = bridge->Dispatch(InterceptKind::kCallback, event);
    EXPECT_EQ(loop_runner->GetCurrentAllocSlot(), kPageSlot);
    ASSERT_TRUE(armed.pending);
    armed.pending([](InterceptResult) {});
    EXPECT_EQ(loop_runner->GetCurrentAllocSlot(), kPageSlot);

    {
      auto unarmed = bridge->Dispatch(InterceptKind::kCallback, event);
      EXPECT_EQ(loop_runner->GetCurrentAllocSlot(), kPageSlot);
      ASSERT_TRUE(unarmed.pending);
    }
    EXPECT_EQ(loop_runner->GetCurrentAllocSlot(), kPageSlot);
  }

  ASSERT_EQ(observed.size(), 4u);
  EXPECT_EQ(observed[0],
            (std::pair<std::string, int32_t>{
                "dispatch:5", fml::JSMemoryTrackSlotType::Common}));
  EXPECT_EQ(observed[1], (std::pair<std::string, int32_t>{
                             "event:interceptor.armPending",
                             fml::JSMemoryTrackSlotType::Common}));
  EXPECT_EQ(observed[2],
            (std::pair<std::string, int32_t>{
                "dispatch:5", fml::JSMemoryTrackSlotType::Common}));
  EXPECT_EQ(observed[3], (std::pair<std::string, int32_t>{
                             "event:interceptor.dropUnarmed",
                             fml::JSMemoryTrackSlotType::Common}));
  bridge->Uninstall();
}

}  // namespace
}  // namespace shell
}  // namespace lynx

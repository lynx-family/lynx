// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/js_realm_manager.h"

#include "base/include/fml/message_loop.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "core/runtime/js/js_executor.h"
#include "core/runtime/js/jsi/quickjs/quickjs_api.h"
#include "core/runtime/js/jsi/quickjs/quickjs_runtime_wrapper.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

#if defined(OS_OSX)
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/jsi/v8/v8_api.h"
#include "v8-isolate.h"

#define private public
#include "core/renderer/utils/lynx_trail_hub.h"
#undef private
#endif

namespace lynx {
namespace runtime {
namespace {

class TrackedRealm : public SingleJSRealm {
 public:
  TrackedRealm(std::shared_ptr<js::JSIContext> context, int& destroyed)
      : SingleJSRealm(std::move(context)), destroyed_(destroyed) {}
  ~TrackedRealm() override { ++destroyed_; }

 private:
  int& destroyed_;
};

}  // namespace

class JSRealmManagerTest : public ::testing::Test {
 protected:
  void SetUp() override { manager_ = JSRealmManager::Instance(); }

  void TearDown() override {
    EXPECT_EQ(manager_->GetSharedRealm(kGroupId, false), nullptr);
    EXPECT_EQ(manager_->GetSharedRealm(kGroupId, true), nullptr);
  }

  base::UnsafeWeakPtr<JSRealm> AddRealm(
      int& destroyed, bool shared_vm, std::shared_ptr<js::JSIContext> context) {
    base::UnsafeOwningPtr<JSRealm> realm =
        base::MakeUnsafeOwning<TrackedRealm>(std::move(context), destroyed);
    auto weak = realm.GetWeakPtr();
    auto& realms = shared_vm ? manager_->shared_vm_realm_map_
                             : manager_->shared_realm_map_;
    realms.emplace(kGroupId,
                   JSRealmManager::SharedRealmEntry{std::move(realm), 0});
    return weak;
  }

  void Retain(bool shared_vm) {
    manager_->RetainSharedRealm(kGroupId, shared_vm);
  }

  void Release(bool shared_vm) {
    manager_->ReleaseSharedRealm(kGroupId, shared_vm);
  }

  void Attach(js::JSExecutor& executor, int& local_destroyed, bool shared_vm) {
    base::UnsafeOwningPtr<JSRealm> local_realm;
    if (shared_vm) {
      local_realm =
          base::MakeUnsafeOwning<TrackedRealm>(nullptr, local_destroyed);
    }
    Retain(shared_vm);
    executor.realm_state_ = std::make_unique<JSRealmState>();
    executor.realm_state_->local_realm = std::move(local_realm);
    executor.realm_state_->sharing = shared_vm
                                         ? JSRealmState::Sharing::kVM
                                         : JSRealmState::Sharing::kContext;
  }

  void AttachLocal(js::JSExecutor& executor, int& destroyed) {
    executor.realm_state_ = std::make_unique<JSRealmState>();
    executor.realm_state_->local_realm =
        base::MakeUnsafeOwning<TrackedRealm>(nullptr, destroyed);
    executor.realm_state_->sharing = JSRealmState::Sharing::kNone;
  }

  void CheckQuickJSHighMemory(bool shared_vm, bool initially_shared,
                              bool monitoring = false,
                              const std::string& monitoring_group_label = "") {
    using tasm::performance::MemoryMonitor;
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    struct RestoreSettings {
      MemoryMonitor::Settings& settings =
          const_cast<MemoryMonitor::Settings&>(MemoryMonitor::GetSettings());
      MemoryMonitor::Settings saved = settings;
      ~RestoreSettings() { settings = saved; }
    } config;
    config.settings.global.enabled = monitoring;
    config.settings.global.large_vm_threshold_mb = 0;
    auto runtime = js::makeQuickJsRuntime();
    js::JSRuntimeExternalParams params;
    params.group_id = initially_shared ? kGroupId : "-1";
    params.monitoring_group_label = monitoring_group_label;
    auto context = manager_->CreateJSIContext(*runtime, params);
    auto engine =
        std::static_pointer_cast<js::QuickjsRuntimeInstance>(context->getVM());
    void* allocation = lepus_malloc_rt(engine->Runtime(), 2 * 1024 * 1024,
                                       ALLOC_TAG_WITHOUT_PTR);
    ASSERT_NE(allocation, nullptr);
    config.settings.global.large_vm_threshold_mb = 1;
    std::vector<lepus::Value> events;
    base::NotificationCallback callback(
        tasm::performance::kHighMemoryEventNotification,
        [&](const std::string&, intptr_t data) {
          events.push_back(*reinterpret_cast<const lepus::Value*>(data));
        });
    int destroyed = 0;
    if (initially_shared) {
      AddRealm(destroyed, shared_vm, context);
      Retain(shared_vm);
    }
    const auto heap_size = LEPUS_GetHeapSize(engine->Runtime());
    // A pooled VM may predate monitoring and cannot gain slot tracking later.
    const bool slot_tracking =
        LEPUS_IsMemorySlotTrackingEnabled(engine->Runtime());
    engine->OnGC("{}");  // Any existing notification can detect high memory.
    auto drain = [&] {
      fml::AutoResetWaitableEvent barrier;
      tasm::report::EventTrackerPlatformImpl::GetReportTaskRunner()->PostTask(
          [&barrier] { barrier.Signal(); });
      barrier.Wait();
    };
    drain();
    EXPECT_EQ(events.size(), initially_shared ? 1u : 0u);
    engine->OnGC("{is_full_gc}");
    drain();
    EXPECT_EQ(events.size(), initially_shared ? 1u : 0u);
    engine->OnGC("{is_full_gc}");
    drain();
    EXPECT_EQ(events.size(), initially_shared ? 1u : 0u);
    if (!events.empty()) {
      const auto& event = events.front();
      EXPECT_EQ(event.GetProperty("type").StdString(), "large_vm");
      EXPECT_EQ(event.GetProperty("key").StdString(),
                monitoring_group_label.empty() ? params.group_id
                                               : monitoring_group_label);
      EXPECT_EQ(event.GetProperty("bytes").UInt64(),
                static_cast<uint64_t>(heap_size));
      EXPECT_EQ(event.GetProperty("vm_type").StdString(), "quickjs");
      EXPECT_EQ(event.GetProperty("slots").IsNil(),
                !(monitoring && slot_tracking));
      EXPECT_EQ(event.GetProperty("total_page_count").IsNil(), !monitoring);
    }
    if (initially_shared) {
      Release(shared_vm);
    }
    lepus_free_rt(engine->Runtime(), allocation);
    context.reset();
    engine.reset();
    drain();
  }

  // Model an automatically generated ID independently of the reporting label.
  static constexpr const char* kGroupId = "17";
  JSRealmManager* manager_ = nullptr;

#if defined(OS_OSX)
  class ManualRunner : public fml::TaskRunner {
   public:
    ManualRunner() : TaskRunner(nullptr) {}
    void PostTask(base::closure task) override { task(); }
    void PostTaskForTime(base::closure task, fml::TimePoint target) override {
      deadlines.push_back(target);
      tasks.emplace_back(std::move(task));
    }
    std::vector<fml::TimePoint> deadlines;
    std::vector<base::closure> tasks;
  };

  class IdleTimeout : public tasm::LynxTrailHub::TrailImpl {
   public:
    std::optional<std::string> value;
    std::optional<std::string> GetStringForTrailKey(
        const std::string& key) override {
      return key == "v8_idle_timeout_ms" ? value : std::nullopt;
    }
  };

  struct V8Fixture {
    explicit V8Fixture(std::optional<std::string> timeout = std::nullopt) {
      fml::MessageLoop::EnsureInitializedForCurrentThread();
      manager->memory_task_runner_ = runner;
      trail.impl_ = std::make_unique<IdleTimeout>();
      SetTimeout(std::move(timeout));
    }
    ~V8Fixture() {
      trail.impl_ = std::move(original);
      tasm::LynxEnv::GetInstance().CleanExternalCache();
    }
    void SetTimeout(std::optional<std::string> value) {
      static_cast<IdleTimeout*>(trail.impl_.get())->value = std::move(value);
      tasm::LynxEnv::GetInstance().CleanExternalCache();
    }
    std::shared_ptr<js::JSIContext> Open() {
      return manager->CreateJSIContext(*runtime, {});
    }
    void Pressure(base::MemoryPressureLevel level) {
      manager->OnMemoryPressure(level);
    }
    tasm::LynxTrailHub& trail = tasm::LynxTrailHub::GetInstance();
    std::unique_ptr<tasm::LynxTrailHub::TrailImpl> original =
        std::move(trail.impl_);
    fml::RefPtr<ManualRunner> runner = fml::MakeRefCounted<ManualRunner>();
    std::unique_ptr<JSRealmManager> manager{new JSRealmManager()};
    std::unique_ptr<js::Runtime> runtime = js::makeV8Runtime();
  };
#endif
};

#if defined(OS_OSX)
TEST_F(JSRealmManagerTest, V8IdleDeadlineStartsAtLastContextAndOnlyShortens) {
  V8Fixture v8("300000");
  auto first = v8.Open();
  auto second = v8.Open();
  auto shared = second;
  std::weak_ptr<js::VMInstance> old = first->getVM();
  EXPECT_EQ(second->getVM(), old.lock());
  first.reset();
  second.reset();
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
  EXPECT_TRUE(v8.runner->tasks.empty());

  const auto before = fml::TimePoint::Now();
  shared.reset();
  const auto after = fml::TimePoint::Now();
  ASSERT_EQ(v8.runner->tasks.size(), 1u);
  const auto normal = v8.runner->deadlines.front();
  const auto five_minutes = fml::TimeDelta::FromSeconds(300);
  EXPECT_TRUE(normal >= before + five_minutes &&
              normal <= after + five_minutes);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_MODERATE);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_MODERATE);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_MODERATE);
  ASSERT_EQ(v8.runner->tasks.size(), 3u);
  EXPECT_EQ((normal - v8.runner->deadlines[1]).ToSeconds(), 240);
  EXPECT_EQ((normal - v8.runner->deadlines[2]).ToSeconds(), 300);
  auto warm = v8.Open();
  EXPECT_EQ(warm->getVM(), old.lock());
  for (auto& task : v8.runner->tasks) task();
  warm.reset();
  EXPECT_FALSE(old.expired());
  v8.runner->tasks.back()();
  EXPECT_TRUE(old.expired());
  auto cold = v8.Open();
  EXPECT_EQ(v8.runtime->getCreatedType(), js::JSRuntimeCreatedType::vm_context);
  EXPECT_NE(cold->getVM(), nullptr);
}

TEST_F(JSRealmManagerTest, V8IdleOptOutIncludesPendingTasksAndPressure) {
  V8Fixture v8;
  auto ctx = v8.Open();
  std::weak_ptr<js::VMInstance> vm = ctx->getVM();
  ctx.reset();
  EXPECT_EQ(tasm::LynxEnv::GetInstance().GetV8IdleTimeoutMs(), -1);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_MODERATE);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
  EXPECT_TRUE(v8.runner->tasks.empty());
  EXPECT_FALSE(vm.expired());
  for (const char* disabled : {"-1", "", "-2", "1s", "2147483648"}) {
    v8.SetTimeout(disabled);
    EXPECT_EQ(tasm::LynxEnv::GetInstance().GetV8IdleTimeoutMs(), -1);
    v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
    EXPECT_TRUE(v8.runner->tasks.empty());
  }
  v8.SetTimeout("500");
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_NONE);
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_MODERATE);
  ASSERT_EQ(v8.runner->tasks.size(), 1u);
  v8.SetTimeout("-1");
  v8.runner->tasks.front()();
  EXPECT_FALSE(vm.expired());
  v8.SetTimeout("0");
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
  ASSERT_EQ(v8.runner->tasks.size(), 2u);
  v8.manager.reset();
  EXPECT_TRUE(vm.expired());
  v8.runner->tasks.back()();  // A timer must not resurrect a retired manager.
}

TEST_F(JSRealmManagerTest, V8ProfilerPinsItsIsolateAndRebindsAfterEviction) {
  V8Fixture v8("0");
  for (int cycle = 0; cycle < 2; ++cycle) {
    auto ctx = v8.Open();
    std::weak_ptr<js::VMInstance> vm = ctx->getVM();
    auto profiler = js::makeV8RuntimeProfiler(ctx);
    ASSERT_TRUE(profiler);
    profiler->SetupProfiling(1000);
    profiler->StartProfiling();
    ctx.reset();
    v8.runner->tasks.back()();
    ASSERT_FALSE(vm.expired());
    auto next = v8.Open();
    EXPECT_EQ(next->getVM(), vm.lock());
    EXPECT_EQ(profiler, js::makeV8RuntimeProfiler(next));
    EXPECT_NE(profiler->StopProfiling(), nullptr);
    profiler.reset();
    next.reset();
    v8.runner->tasks.back()();
    EXPECT_TRUE(vm.expired());
  }
}

TEST_F(JSRealmManagerTest, PendingV8CaptureCanReopenDuringIsolateTeardown) {
  V8Fixture v8("0");
  auto first = v8.Open();
  std::weak_ptr<js::VMInstance> old = first->getVM();
  std::shared_ptr<js::JSIContext> reopened;
  auto reopen = std::make_unique<::fml::ScopedCleanupClosure>(
      [&] { reopened = v8.Open(); });
  ASSERT_TRUE(first->getVM()->CaptureJavaScriptStack(
      [reopen = std::move(reopen)](std::string) {}));
  first.reset();
  v8.runner->tasks.back()();
  EXPECT_TRUE(old.expired());
  ASSERT_TRUE(reopened);
  v8.runtime->InitRuntime(reopened);
  js::Scope scope(*v8.runtime);
  // Two stack requests around another interrupt must not be coalesced.
  std::vector<int> order;
  auto vm = reopened->getVM();
  ASSERT_TRUE(
      vm->CaptureJavaScriptStack([&](std::string) { order.push_back(1); }));
  ::v8::Isolate::GetCurrent()->RequestInterrupt(
      [](::v8::Isolate*, void* p) {
        static_cast<std::vector<int>*>(p)->push_back(2);
      },
      &order);
  ASSERT_TRUE(
      vm->CaptureJavaScriptStack([&](std::string) { order.push_back(3); }));
  auto result = v8.runtime->evaluateJavaScript(
      std::make_shared<js::StringBuffer>("6 * 7"), "after-reopen.js");
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->getNumber(), 42);
  EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
}

TEST_F(JSRealmManagerTest, InspectedV8StaysCachedUnderPressure) {
  V8Fixture v8("0");
  auto ctx = v8.Open();
  std::weak_ptr<js::VMInstance> vm = ctx->getVM();
  ctx.reset();
  ASSERT_FALSE(v8.runner->tasks.empty());
  ctx = v8.Open();
  v8.manager->KeepV8ForInspector();
  ctx.reset();
  v8.Pressure(base::MEMORY_PRESSURE_LEVEL_CRITICAL);
  for (auto& task : v8.runner->tasks) task();
  ASSERT_FALSE(vm.expired());
  EXPECT_EQ(v8.Open()->getVM(), vm.lock());
}
#endif

TEST_F(JSRealmManagerTest, LastExecutorReleasesRealmDespiteExternalContextRef) {
  int destroyed = 0;
  auto context = std::make_shared<js::JSIContext>(nullptr);
  auto weak = AddRealm(destroyed, false, context);
  Retain(false);
  Retain(false);
  Release(false);
  EXPECT_FALSE(weak.Expired());
  EXPECT_EQ(destroyed, 0);
  Release(false);
  EXPECT_TRUE(weak.Expired());
  EXPECT_EQ(destroyed, 1);
  // Keeping a JSI context alive must not keep its realm/global state alive.
  EXPECT_NE(context, nullptr);
}

TEST_F(JSRealmManagerTest, QuickJSHighMemoryUsesLegacyGroupWithoutMonitoring) {
  CheckQuickJSHighMemory(false, true);
}

TEST_F(JSRealmManagerTest,
       QuickJSHighMemoryUsesSharedVMGroupWithoutMonitoring) {
  CheckQuickJSHighMemory(true, true);
}

TEST_F(JSRealmManagerTest, QuickJSHighMemoryIgnoresStandaloneVM) {
  CheckQuickJSHighMemory(true, false);
  for (bool monitoring : {false, true}) {
    SCOPED_TRACE(monitoring);
    CheckQuickJSHighMemory(true, false, monitoring, "standalone-label");
  }
}

TEST_F(JSRealmManagerTest,
       QuickJSHighMemoryUsesSameReportingNameAcrossMonitoringModes) {
  for (const char* label : {"", "business-group"}) {
    SCOPED_TRACE(label);
    for (bool shared_vm : {false, true}) {
      SCOPED_TRACE(shared_vm);
      for (bool monitoring : {false, true}) {
        SCOPED_TRACE(monitoring);
        CheckQuickJSHighMemory(shared_vm, true, monitoring, label);
      }
    }
  }
}

TEST_F(JSRealmManagerTest, SharingModesWithSameGroupIdHaveSeparateLifetimes) {
  int legacy_destroyed = 0;
  int shared_vm_destroyed = 0;
  auto legacy = AddRealm(legacy_destroyed, false, nullptr);
  auto shared_vm = AddRealm(shared_vm_destroyed, true, nullptr);
  Retain(false);
  Retain(true);
  Release(false);
  EXPECT_TRUE(legacy.Expired());
  EXPECT_FALSE(shared_vm.Expired());
  Release(true);
  EXPECT_TRUE(shared_vm.Expired());
  EXPECT_EQ(legacy_destroyed, 1);
  EXPECT_EQ(shared_vm_destroyed, 1);
}

TEST_F(JSRealmManagerTest, ExecutorDestroyIsIdempotentForSharedVM) {
  int group_destroyed = 0;
  int local_destroyed = 0;
  AddRealm(group_destroyed, true, nullptr);
  {
    js::JSExecutor first(kGroupId, nullptr, nullptr);
    js::JSExecutor second(kGroupId, nullptr, nullptr);
    Attach(first, local_destroyed, true);
    Attach(second, local_destroyed, true);
    first.Destroy();
    first.Destroy();
    EXPECT_EQ(local_destroyed, 1);
    EXPECT_EQ(group_destroyed, 0);
    second.Destroy();
    EXPECT_EQ(local_destroyed, 2);
    EXPECT_EQ(group_destroyed, 1);
  }
  EXPECT_EQ(group_destroyed, 1);
  EXPECT_EQ(local_destroyed, 2);
}

TEST_F(JSRealmManagerTest, ExternalDestroyReleasesSharedRealm) {
  int destroyed = 0;
  int unused_local_destroyed = 0;
  AddRealm(destroyed, false, nullptr);
  {
    js::JSExecutor executor(kGroupId, nullptr, nullptr);
    Attach(executor, unused_local_destroyed, false);
    EXPECT_EQ(destroyed, 0);
    executor.Destroy();
    EXPECT_EQ(destroyed, 1);
  }
  EXPECT_EQ(destroyed, 1);
}

TEST_F(JSRealmManagerTest, ExecutorOwnsIndependentRealm) {
  int destroyed = 0;
  {
    js::JSExecutor executor("-1", nullptr, nullptr);
    AttachLocal(executor, destroyed);
    executor.Destroy();
    executor.Destroy();
    EXPECT_EQ(destroyed, 1);
  }
  EXPECT_EQ(destroyed, 1);
}

}  // namespace runtime
}  // namespace lynx

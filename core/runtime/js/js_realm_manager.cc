// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/runtime/js/js_realm_manager.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "base/include/fml/memory/js_memory_track_scope.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/fml/message_loop.h"
#include "base/include/log/logging.h"
#include "base/include/no_destructor.h"
#include "base/trace/native/trace_event.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/base/trace/trace_event_def.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/bindings/global.h"
#include "core/runtime/js/js_execution_control.h"
#include "core/runtime/js/js_executor.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/js/jsi/quickjs/quickjs_runtime_wrapper.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/trace/runtime_trace_event_def.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/shell/lynx_actor_specialization.h"

#ifndef JS_ENGINE_TYPE
// Default set JS_ENGINE_TYPE if not provided.
#if defined(OS_IOS) || defined(OS_OSX) || defined(OS_TVOS)
#define JS_ENGINE_TYPE 1
#else
#define JS_ENGINE_TYPE 2
#endif
#endif  // JS_ENGINE_TYPE

#if JS_ENGINE_TYPE == 0
#include "core/runtime/js/jsi/v8/v8_api.h"
#elif JS_ENGINE_TYPE == 1 || JS_ENGINE_TYPE == 2
#include "core/runtime/js/jsi/quickjs/quickjs_api.h"
#endif  // JS_ENGINE_TYPE
#if JS_ENGINE_TYPE == 1
#include "core/runtime/js/jsi/jsc/jsc_api.h"
#endif  // JS_ENGINE_TYPE == 1
#if OS_HARMONY
#include "core/runtime/common/napi/napi_runtime_proxy_jsvm.h"
#include "core/runtime/common/napi/napi_runtime_proxy_jsvm_factory.h"
#include "core/runtime/js/jsi/jsvm/jsvm_api.h"

extern void RegisterJSVMRuntimeProxyFactory(
    lynx::runtime::js::NapiRuntimeProxyJSVMFactory* factory);
#endif  // OS_HARMONY

#ifdef OS_ANDROID
#include "core/runtime/js/bindings/modules/android/lynx_proxy_runtime_helper.h"
#include "core/runtime/profile/v8/v8_runtime_profiler.h"
#endif

#if defined(OS_WIN) || defined(OS_OSX) || defined(OS_LINUX)
#if ENABLE_NAPI_BINDING
#include "core/runtime/common/napi/napi_runtime_proxy_v8.h"

extern void RegisterV8RuntimeProxyFactory(
    lynx::runtime::js::NapiRuntimeProxyV8Factory*);
#endif  // ENABLE_NAPI_BINDING
#endif  // OS_WIN || OS_OSX || OS_LINUX

namespace lynx {
namespace runtime {

namespace {

constexpr size_t kV8Slot = static_cast<size_t>(js::JSRuntimeType::v8);

#if JS_ENGINE_TYPE == 1 || JS_ENGINE_TYPE == 2

static constexpr int kMaxVMSize = 1;

// Currently only quickjs use this.
class VMInstancePool {
 public:
  static VMInstancePool& Instance();
  std::shared_ptr<runtime::js::VMInstance> TakeVMInstance(
      runtime::js::JSRuntimeType runtime_type);

#if ENABLE_TRACE_PERFETTO
  VMInstancePool()
      : report_pool_state_(
            LYNX_ON_TRACE_BEGIN_NOTIFICATION,
            [&](const std::string& tag, intptr_t data) { ReportPoolState(); }) {
  }
  void ReportPoolState() {
    TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY, BTS_VM_POOL_STATE_EVENT,
                        [&](lynx::perfetto::EventContext ctx) {
                          int index = 0;
                          for (auto&& [type, instance_vec] : vm_instances_) {
                            for (auto&& vm_inst : instance_vec) {
                              ctx.event()->add_debug_annotations(
                                  std::string("id_") + std::to_string(index++),
                                  vm_inst->GetDebugDescription());
                            }
                          }
                        });
  }
  base::NotificationCallback report_pool_state_;
#endif

 private:
  void CreateVMInstanceAsync(runtime::js::JSRuntimeType runtime_type);
  std::shared_ptr<runtime::js::VMInstance> DoCreateVMInstance(
      runtime::js::JSRuntimeType runtime_type);
  std::mutex mtx_;
  std::unordered_map<runtime::js::JSRuntimeType,
                     std::vector<std::shared_ptr<runtime::js::VMInstance>>>
      vm_instances_;
};

VMInstancePool& VMInstancePool::Instance() {
  static base::NoDestructor<VMInstancePool> pool_;
  return *pool_;
}

// Currently only support quickjs.
// Maybe null
std::shared_ptr<runtime::js::VMInstance> VMInstancePool::TakeVMInstance(
    runtime::js::JSRuntimeType runtime_type) {
  std::shared_ptr<runtime::js::VMInstance> vm_instance = nullptr;
  if (runtime_type != runtime::js::JSRuntimeType::quickjs) {
    return vm_instance;
  }
  {
    std::unique_lock<std::mutex> lock(mtx_, std::try_to_lock);
    if (lock.owns_lock()) {
      auto it = vm_instances_.find(runtime_type);
      if (it != vm_instances_.end() && !it->second.empty()) {
        vm_instance.swap(it->second.back());
        it->second.pop_back();
      }
    }
  }

  runtime::js::BindQuickjsVMToCurrentThread(vm_instance);

  // pre create next vm instance.
  CreateVMInstanceAsync(runtime_type);
  return vm_instance;
}

void VMInstancePool::CreateVMInstanceAsync(
    runtime::js::JSRuntimeType runtime_type) {
  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [runtime_type, this]() mutable {
        std::lock_guard<std::mutex> lock{mtx_};
        if (vm_instances_[runtime_type].size() >= kMaxVMSize) {
          return;
        }
        for (auto i = vm_instances_[runtime_type].size(); i < kMaxVMSize; i++) {
          auto ret = DoCreateVMInstance(runtime_type);
          vm_instances_[runtime_type].emplace_back(std::move(ret));
        }

#if ENABLE_TRACE_PERFETTO
        ReportPoolState();
#endif
      },
      base::ConcurrentTaskType::NORMAL_PRIORITY);
}

std::shared_ptr<runtime::js::VMInstance> VMInstancePool::DoCreateVMInstance(
    runtime::js::JSRuntimeType runtime_type) {
  if (runtime_type == runtime::js::JSRuntimeType::quickjs) {
    return runtime::js::CreateQuickJsVM(nullptr, false);
  }
  // Current don't support other engine.
  return nullptr;
}

#endif  // JS_ENGINE_TYPE

void AlignRuntimeEngineWithVM(
    const std::shared_ptr<runtime::js::VMInstance>& vm,
    bool& force_use_lightweight_js_engine, const char* log_prefix) {
  if (!vm) {
    return;
  }

  const auto type = vm->GetRuntimeType();
  const bool use_non_quickjs_engine = type == runtime::js::JSRuntimeType::v8 ||
                                      type == runtime::js::JSRuntimeType::jsc ||
                                      type == runtime::js::JSRuntimeType::jsvm;
  if (use_non_quickjs_engine) {
    if (force_use_lightweight_js_engine) {
      LOGI(log_prefix << " with v8, jsc or jsvm, change "
                      << "force_use_lightweight_js_engine to false");
      force_use_lightweight_js_engine = false;
    } else {
      LOGI(log_prefix << " with v8, jsc or jsvm");
    }
    return;
  }

  if (!force_use_lightweight_js_engine) {
    LOGI(log_prefix << " with none-v8, none-jsc and none-jsvm, change "
                    << "force_use_lightweight_js_engine to true");
    force_use_lightweight_js_engine = true;
  } else {
    LOGI(log_prefix << " with none-v8, none-jsc and none-jsvm");
  }
}

void AllocateSlotForTrackableVM(
    const std::shared_ptr<runtime::js::VMInstance>& vm, int32_t instance_id) {
  if (vm->GetRuntimeType() == runtime::js::JSRuntimeType::quickjs) {
    // Allocate a memory value statistics slot for the page that is
    // about to be loaded in the virtual machine.
    auto slot = std::static_pointer_cast<js::QuickjsRuntimeInstance>(vm)
                    ->AllocatePageMemorySlot();
    const auto allocated_at_ms = tasm::performance::MemoryNowMs();
    fml::MessageLoop::GetCurrent().GetTaskRunner()->SetInstanceMemorySlot(
        instance_id, slot, allocated_at_ms);
    tasm::performance::GlobalMemoryMonitor::GetInstance().WithInstance(
        instance_id, [slot, allocated_at_ms](auto& state) {
          state.slot = slot;
          state.slot_allocated_at_ms = allocated_at_ms;
        });
  }
}

void RegisterVMForTraceAndMonitor(
    const std::shared_ptr<runtime::js::VMInstance>& vm,
    const runtime::js::JSRuntimeExternalParams& params, int32_t instance_id) {
  const auto& group_id = params.group_id;
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, LYNX_PAGE_USES_BTS_VM, "group_id", group_id,
      "monitoring_group_label", params.monitoring_group_label, "instance_id",
      instance_id, "desc", vm->GetDebugDescription(), "ptr", vm.get(), "slot",
      fml::MessageLoop::GetCurrent().GetTaskRunner()->GetCurrentAllocSlot());

  tasm::performance::GlobalMemoryMonitor::GetInstance().WithInstance(
      instance_id,
      [group_id, type = vm->GetRuntimeType(), vm_ptr = vm.get()](auto& state) {
        state.group_id = group_id;
        state.bts_runtime_type = type;
        state.bts_known = true;
        state.bts_vm = vm_ptr;
      });
}

}  // namespace

// Owner JS thread only. A shared context counts once, regardless of how many
// pages use it. External context references extend the same busy interval.
struct JSRealmManager::IdleV8 : fml::EnableWeakFromThis<IdleV8> {
  explicit IdleV8(JSRealmManager& manager) : manager(manager) {}

  std::shared_ptr<js::JSIContext> Track(std::shared_ptr<js::JSIContext> ctx) {
    ++contexts;
    deadline = fml::TimePoint::Min();
    auto* ptr = ctx.get();
    return {ptr, [ctx = std::move(ctx), self = WeakFromThis()](auto*) mutable {
              ctx.reset();
              if (self && --self->contexts == 0) {
                self->idle_since = fml::TimePoint::Now();
                self->deadline = fml::TimePoint::Max();
                self->Schedule(base::MEMORY_PRESSURE_LEVEL_NONE);
              }
            }};
  }

  void Schedule(base::MemoryPressureLevel pressure) {
    if (deadline == fml::TimePoint::Min()) return;
    int32_t ms = tasm::LynxEnv::GetInstance().GetV8IdleTimeoutMs();
    if (ms < 0) return;
    if (pressure == base::MEMORY_PRESSURE_LEVEL_CRITICAL) {
      ms = 0;
    } else if (pressure == base::MEMORY_PRESSURE_LEVEL_MODERATE) {
      ms = std::min(ms, 60000);
    }
    const auto target = idle_since + fml::TimeDelta::FromMilliseconds(ms);
    if (target >= deadline) return;
    deadline = target;
    manager.memory_task_runner_->PostTaskForTime(
        [self = WeakFromThis(), target] {
          if (!self || self->deadline != target) return;
          auto& manager = self->manager;
          if (tasm::LynxEnv::GetInstance().GetV8IdleTimeoutMs() < 0) {
            self->deadline = fml::TimePoint::Max();
            return;
          }
          // Diagnostics may already have acquired a strong reference. They
          // release it back on this thread; reuse that VM if it is still alive.
          // Detach before the last release: dropping a pending interrupt can
          // call into the embedder and synchronously create another realm.
          auto vm = std::move(manager.shared_vms_[kV8Slot]);
          self->released_vm = vm;
          self->deadline = fml::TimePoint::Min();
          UnregisterVMInstance(vm.get());
          LOGI("Releasing V8 VM "
               << vm.get() << " after "
               << (fml::TimePoint::Now() - self->idle_since).ToMilliseconds()
               << " ms idle");
        },
        target);
  }

  JSRealmManager& manager;
  size_t contexts = 0;
  fml::TimePoint idle_since;
  // Min while busy or already released; Max when idle but not scheduled.
  fml::TimePoint deadline = fml::TimePoint::Min();
  std::weak_ptr<js::VMInstance> released_vm;
};

void JSRealmManager::KeepV8ForInspector() { idle_v8_.reset(); }

JSRealmManager* JSRealmManager::Instance() {
  static thread_local JSRealmManager instance_;
  return &instance_;
}

JSRealmManager::JSRealmManager()
    : memory_pressure_callback_(base::NotificationCallback::CallbackList{
          {base::MEMORY_PRESSURE_NOTIFICATION,
           [this](const std::string& tag, intptr_t data) {
             OnMemoryPressure(static_cast<base::MemoryPressureLevel>(data));
           }}}) {}

JSRealmManager::~JSRealmManager() {
  idle_v8_.reset();
  if (const auto& vm = shared_vms_[kV8Slot]) {
    UnregisterVMInstance(vm.get());
  }
  // Release realms before the inspector delegate.
  shared_realm_map_.clear();
  shared_vm_realm_map_.clear();
  // Destroy the inspector delegate before the cached VMs.
  js_realm_manager_delegate_.reset();
}

bool JSRealmManager::IsSingleJSContext(const std::string& group_id) {
  return group_id == "-1";
}

JSRealmState JSRealmManager::CreateSharedVMRealm(
    base::MoveOnlyClosure<std::vector<
        std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>>&
        js_pre_sources_getter,
    bool force_use_lightweight_js_engine, bool ensure_console,
    runtime::js::JSExecutor& executor,
    const runtime::js::JSRuntimeExternalParams& create_params,
    const tasm::PageOptions& page_options) {
  const auto& group_id = create_params.group_id;
  auto* global_realm = EnsureNewShareGroupGlobalContext(
      force_use_lightweight_js_engine, create_params, page_options,
      js_pre_sources_getter, executor);

  auto vm = global_realm->GetVM();
  // The page runtime must use the same engine type as the shared VM, matching
  // the legacy shared-context reuse rule.
  AlignRuntimeEngineWithVM(vm, force_use_lightweight_js_engine,
                           "use new share group");
  AllocateSlotForTrackableVM(vm, page_options.GetInstanceID());

  auto page_runtime = CreateRuntime(force_use_lightweight_js_engine, true,
                                    create_params, page_options);
  page_runtime->setCreatedType(runtime::js::JSRuntimeCreatedType::context);
  auto page_context = CreateContextOnSharedVM(*page_runtime, vm);

  RegisterVMForTraceAndMonitor(page_context->getVM(), create_params,
                               page_options.GetInstanceID());

  EnsureConsolePostMan(page_context, executor, force_use_lightweight_js_engine,
                       page_options);
  page_runtime->InitRuntime(page_context);

  auto page_realm = base::MakeUnsafeOwning<SharedVMPageRealm>(page_context);
  RetainSharedRealm(group_id, true);
  std::shared_ptr<runtime::js::ConsoleMessagePostMan> page_post_man =
      page_context->GetPostMan();
  page_realm->InitGlobal(page_runtime, page_post_man, page_options);
  if (ensure_console) {
    page_realm->EnsureConsole(*page_runtime, page_post_man, page_options);
  }

  global_realm->CopyGlobalsTo(*page_runtime);

  // Each page has its own runtime, so the devtool delegate needs to be
  // notified per page just like the legacy shared-context reuse path.
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    js_realm_manager_delegate_->OnRuntimeReady(executor, *page_runtime,
                                               group_id);
  }

  return {std::move(page_runtime), std::move(page_realm),
          JSRealmState::Sharing::kVM};
}

JSRealmState JSRealmManager::CreateRealm(
    base::MoveOnlyClosure<std::vector<
        std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>>
        js_pre_sources_getter,
    bool force_use_lightweight_js_engine, bool ensure_console,
    runtime::js::JSExecutor& executor,
    const runtime::js::JSRuntimeExternalParams& create_params,
    const tasm::PageOptions& page_options) {
  const auto& group_id = create_params.group_id;
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, JS_REALM_MANAGER_CREATE_REALM,
              "group_id", group_id);
  // call inspect's prepare
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    js_realm_manager_delegate_->BeforeRuntimeCreate(
        force_use_lightweight_js_engine);
  }
  const bool is_single_context = IsSingleJSContext(group_id);
  // Use isolated page contexts only for opted-in shared groups.
  if (create_params.enable_new_share_group && !is_single_context) {
    return CreateSharedVMRealm(js_pre_sources_getter,
                               force_use_lightweight_js_engine, ensure_console,
                               executor, create_params, page_options);
  }
  base::UnsafeOwningPtr<runtime::js::Runtime> js_runtime;
  base::UnsafeOwningPtr<JSRealm> local_realm;
  std::shared_ptr<runtime::js::JSIContext> js_context;
  // This variable indicates 'false' only when it has been created previously
  // and the context is being shared.
  bool need_create_realm = true;
  if (is_single_context) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                JS_REALM_MANAGER_CREATE_SINGLE_CONTEXT_RUNTIME);
    js_runtime = CreateRuntime(force_use_lightweight_js_engine, false,
                               create_params, page_options);
    js_context = CreateJSIContext(*js_runtime, create_params);
    LOGI("create single_context:" << js_context.get());
  } else {
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                JS_REALM_MANAGER_GET_SHARED_JS_CONTEXT);
    js_context = GetSharedJSContext(group_id);
    if (js_context) {
      auto vm = js_context->getVM();
      // A page that joins an existing shared context must use the engine type
      // of that shared VM. Different runtime types on the same VM can crash.
      AlignRuntimeEngineWithVM(vm, force_use_lightweight_js_engine,
                               "use shared jscontext");
      AllocateSlotForTrackableVM(vm, page_options.GetInstanceID());
      TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                  JS_REALM_MANAGER_SHARED_CONTEXT_REUSED);
      need_create_realm = false;
      js_runtime = CreateRuntime(force_use_lightweight_js_engine, true,
                                 create_params, page_options);
      js_runtime->setCreatedType(
          runtime::js::JSRuntimeCreatedType::none_vm_none_context);
      LOGI("get shared_context success, context:" << js_context.get()
                                                  << ", group:" << group_id);
    } else {
      TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                  JS_REALM_MANAGER_CREATE_SHARED_CONTEXT_FIRST_TIME);
      // share context first create.
      js_runtime = CreateRuntime(force_use_lightweight_js_engine, false,
                                 create_params, page_options);
      js_context = CreateJSIContext(*js_runtime, create_params);
      LOGI("get shared_context failed, create context:"
           << js_context.get() << ", group:" << group_id);
    }
  }

  RegisterVMForTraceAndMonitor(js_context->getVM(), create_params,
                               page_options.GetInstanceID());

  EnsureConsolePostMan(js_context, executor, force_use_lightweight_js_engine,
                       page_options);
  js_runtime->InitRuntime(js_context);

  // The memory allocation subsequently generated in the JS VM by this method is
  // considered a shared memory overhead. Such as evaluating js_pre_sources.
  fml::JSMemoryTrackAsCommon vm_common_memory_scope;

  // none share context and first create share context.
  if (need_create_realm) {
    base::UnsafeOwningPtr<JSRealm> realm;
    base::UnsafeOwningPtr<runtime::js::Runtime> owned_global_runtime;
    if (is_single_context) {
      realm = base::MakeUnsafeOwning<SingleJSRealm>(js_context);
    } else {
      realm = base::MakeUnsafeOwning<SharedJSRealm>(js_context);
      if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
        js_realm_manager_delegate_->EnsureSharedContextRegistered(
            group_id, js_runtime->type());
      }
      // Shared contexts need a separate global runtime owned by the realm.
      auto unique_global =
          MakeRuntime(js_runtime->type() == runtime::js::JSRuntimeType::quickjs,
                      false, page_options);
      owned_global_runtime =
          base::UnsafeOwningPtr<runtime::js::Runtime>(unique_global.release());
      runtime::js::JSRuntimeExternalParams global_external_params{};
      global_external_params.group_id = group_id;
      owned_global_runtime->SetExternalParams(
          std::move(global_external_params));
      owned_global_runtime->InitRuntime(js_context);
    }
    auto& global_runtime =
        is_single_context ? js_runtime : owned_global_runtime;
#if ENABLE_TRACE_PERFETTO
    auto runtime_profiler = MakeRuntimeProfiler(
        js_context, force_use_lightweight_js_engine, page_options);
    realm->SetRuntimeProfiler(runtime_profiler);
#endif
    std::shared_ptr<runtime::js::ConsoleMessagePostMan> post_man = nullptr;
    if (!IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
      post_man = js_context->GetPostMan();
    }
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, JS_REALM_MANAGER_REALM_INIT_GLOBAL);
    auto* global_runtime_ptr = global_runtime.get();
    realm->InitGlobal(global_runtime, post_man, page_options);
    if (ensure_console) {
      realm->EnsureConsole(*global_runtime_ptr, post_man, page_options);
    }

    auto* initializing_realm = realm.get();
    if (is_single_context) {
      local_realm = std::move(realm);
    } else {
      shared_realm_map_.emplace(group_id,
                                SharedRealmEntry{std::move(realm), 0});
      RetainSharedRealm(group_id, false);
    }

    // Notify the inspector before evaluating preloaded sources.
    if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
      js_realm_manager_delegate_->OnRuntimeReady(executor, *js_runtime,
                                                 group_id);
    }

    runtime::js::GCPauseSuppressionMode mode(js_runtime.get());
    auto js_pre_sources = js_pre_sources_getter();
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                JS_REALM_MANAGER_REALM_PREPARE_JS_ENV);
    initializing_realm->PrepareJSEnv(js_runtime.GetWeakPtr(), js_pre_sources);
  } else {
    RetainSharedRealm(group_id, false);
    // Complete deferred corejs loading when a shared context is reused.
    auto* realm = GetSharedRealm(group_id);
    if (realm != nullptr && !realm->IsCoreJSLoaded()) {
      auto js_pre_sources = js_pre_sources_getter();
      realm->EnsureCoreJSLoaded(*js_runtime, js_pre_sources);
    }
    // share context also need call this, because lynx_runtime is different.
    if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
      // The shared context may have been created before JS debugging was
      // enabled. Complete the DevTool setup that was skipped during creation.
      js_realm_manager_delegate_->EnsureSharedContextRegistered(
          group_id, js_runtime->type());
      js_realm_manager_delegate_->OnRuntimeReady(executor, *js_runtime,
                                                 group_id);
    }
  }

  return {std::move(js_runtime), std::move(local_realm),
          is_single_context ? JSRealmState::Sharing::kNone
                            : JSRealmState::Sharing::kContext};
}

SharedVMGlobalRealm* JSRealmManager::EnsureNewShareGroupGlobalContext(
    bool force_use_lightweight_js_engine,
    const runtime::js::JSRuntimeExternalParams& create_params,
    const tasm::PageOptions& page_options,
    base::MoveOnlyClosure<std::vector<
        std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>>&
        js_pre_sources_getter,
    runtime::js::JSExecutor& executor) {
  const auto& group_id = create_params.group_id;
  auto it = shared_vm_realm_map_.find(group_id);
  if (it != shared_vm_realm_map_.end()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                JS_REALM_MANAGER_SHARED_CONTEXT_REUSED);
    auto* realm = static_cast<SharedVMGlobalRealm*>(it->second.realm.get());
    auto* global_runtime = realm ? realm->GetGlobalRuntime() : nullptr;
    if (realm != nullptr && global_runtime != nullptr &&
        !realm->IsCoreJSLoaded()) {
      auto js_pre_sources = js_pre_sources_getter();
      realm->JSRealm::EnsureCoreJSLoaded(*global_runtime, js_pre_sources);
    }
    return realm;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
              JS_REALM_MANAGER_CREATE_SHARED_CONTEXT_FIRST_TIME);

  // The global realm owns the shared VM; each page installs its own NAPI.
  auto unique_global =
      MakeRuntime(force_use_lightweight_js_engine, false, page_options);
  base::UnsafeOwningPtr<runtime::js::Runtime> global_runtime(
      unique_global.release());
  runtime::js::JSRuntimeExternalParams global_params{};
  global_params.group_id = group_id;
  global_params.enable_new_share_group = true;
  global_params.is_shared_global_context = true;
  global_runtime->SetExternalParams(std::move(global_params));
  auto global_context = CreateJSIContext(*global_runtime, create_params);
  global_runtime->InitRuntime(global_context);
  runtime::js::Runtime* global_rt_ptr = global_runtime.get();
  // Keep a weak handle for initialization after ownership moves to the realm.
  base::UnsafeWeakPtr<runtime::js::Runtime> global_runtime_weak =
      global_runtime.GetWeakPtr();

  auto realm =
      base::MakeUnsafeOwning<SharedVMGlobalRealm>(global_context, group_id);
  // Register the engine type for the inspector release callback.
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    js_realm_manager_delegate_->EnsureSharedContextRegistered(
        group_id, global_rt_ptr->type());
  }
#if ENABLE_TRACE_PERFETTO
  auto runtime_profiler = MakeRuntimeProfiler(
      global_context, force_use_lightweight_js_engine, page_options);
  realm->SetRuntimeProfiler(runtime_profiler);
#endif
  EnsureConsolePostMan(global_context, executor,
                       force_use_lightweight_js_engine, page_options);
  std::shared_ptr<runtime::js::ConsoleMessagePostMan> post_man = nullptr;
  if (!IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    post_man = global_context->GetPostMan();
  }

  // Initialize shared globals and transfer runtime ownership to the realm.
  realm->InitGlobal(global_runtime, post_man, page_options);
  realm->EnsureConsole(*global_rt_ptr, post_man, page_options);

  // Register corejs before evaluation without attaching a page session to
  // this group-owned runtime.
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    js_realm_manager_delegate_->OnRuntimeReady(executor, *global_rt_ptr,
                                               group_id);
  }

  runtime::js::GCPauseSuppressionMode mode(global_rt_ptr);
  auto js_pre_sources = js_pre_sources_getter();
  realm->PrepareJSEnv(global_runtime_weak, js_pre_sources);

  auto emplaced = shared_vm_realm_map_.emplace(
      group_id, SharedRealmEntry{std::move(realm), 0});
  return static_cast<SharedVMGlobalRealm*>(emplaced.first->second.realm.get());
}

base::UnsafeOwningPtr<runtime::js::Runtime> JSRealmManager::CreateRuntime(
    bool force_use_lightweight_js_engine, bool use_shared_context,
    const runtime::js::JSRuntimeExternalParams& create_params,
    const tasm::PageOptions& page_options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, JS_REALM_MANAGER_CREATE_RUNTIME);
  auto unique_runtime = MakeRuntime(force_use_lightweight_js_engine,
                                    use_shared_context, page_options);
  base::UnsafeOwningPtr<runtime::js::Runtime> js_runtime(
      unique_runtime.release());
  if (!memory_task_runner_) {
    memory_task_runner_ = fml::MessageLoop::GetCurrent().GetTaskRunner();
  }
  TrackRuntimeForMemoryPressure(js_runtime.GetWeakPtr());
  js_runtime->SetPageOptions(page_options);
  js_runtime->SetExternalParams(create_params);
  return js_runtime;
}

void JSRealmManager::TrackRuntimeForMemoryPressure(
    base::UnsafeWeakPtr<runtime::js::Runtime> runtime) {
  if (!memory_task_runner_) {
    return;
  }
  memory_task_runner_->PostTask([this, w = std::move(runtime)]() mutable {
    weak_runtimes_.emplace_back(std::move(w));
    CompactWeakRuntimes();
  });
}

void JSRealmManager::CompactWeakRuntimes() {
  std::vector<base::UnsafeWeakPtr<runtime::js::Runtime>> alive;
  alive.reserve(weak_runtimes_.size());
  for (auto& w : weak_runtimes_) {
    if (!w.Expired()) {
      alive.emplace_back(w);
    }
  }
  weak_runtimes_.swap(alive);
}

void JSRealmManager::RetainSharedRealm(const std::string& group_id,
                                       bool enable_new_share_group) {
  auto& realms =
      enable_new_share_group ? shared_vm_realm_map_ : shared_realm_map_;
  auto it = realms.find(group_id);
  DCHECK(it != realms.end());
  ++it->second.live_executors;
}

void JSRealmManager::ReleaseSharedRealm(const std::string& group_id,
                                        bool enable_new_share_group) {
  auto& realms =
      enable_new_share_group ? shared_vm_realm_map_ : shared_realm_map_;
  auto it = realms.find(group_id);
  if (it == realms.end()) {
    return;
  }
  DCHECK(it->second.live_executors > 0);
  if (--it->second.live_executors != 0) {
    return;
  }
  // Erase before teardown so callbacks cannot find a partially destroyed realm.
  auto realm = std::move(it->second.realm);
  realms.erase(it);
  if (js_realm_manager_delegate_) {
    js_realm_manager_delegate_->OnRelease(group_id);
  }
  LOGI("JSRealmManager release realm group:" << group_id);
}

JSRealm* JSRealmManager::GetSharedRealm(const std::string& group_id,
                                        bool enable_new_share_group) {
  if (enable_new_share_group) {
    auto ng_it = shared_vm_realm_map_.find(group_id);
    return ng_it == shared_vm_realm_map_.end() ? nullptr
                                               : ng_it->second.realm.get();
  }
  auto it = shared_realm_map_.find(group_id);
  return it == shared_realm_map_.end() ? nullptr : it->second.realm.get();
}

std::shared_ptr<runtime::js::JSIContext> JSRealmManager::GetSharedJSContext(
    const std::string& group_id) {
  auto it = shared_realm_map_.find(group_id);
  return it == shared_realm_map_.end() ? nullptr
                                       : it->second.realm->GetJSContext();
}

std::shared_ptr<runtime::js::JSIContext> JSRealmManager::CreateJSIContext(
    runtime::js::Runtime& rt,
    const runtime::js::JSRuntimeExternalParams& create_params) {
  std::shared_ptr<runtime::js::JSIContext> js_context;
  bool need_create_vm = false;
  const auto type = rt.type();
  if (!IsVMSharedAcrossGroups(type)) {
    need_create_vm = true;
#if JS_ENGINE_TYPE == 1 || JS_ENGINE_TYPE == 2
    auto vm_instance = VMInstancePool::Instance().TakeVMInstance(type);
    if (!vm_instance) {
      vm_instance = rt.createVM(nullptr);
    } else if (type == runtime::js::JSRuntimeType::quickjs) {
      // VM instances in the pool are created in a non-JS thread and need to be
      // bound to the current JS thread in order to track memory usage.
      std::static_pointer_cast<js::QuickjsRuntimeInstance>(vm_instance)
          ->RebindMemoryTrackSlot();
    }

    if (!IsSingleJSContext(create_params.group_id)) {
      if (type == runtime::js::JSRuntimeType::quickjs) {
        std::static_pointer_cast<js::QuickjsRuntimeInstance>(vm_instance)
            ->SetReportingName(create_params.group_id,
                               create_params.monitoring_group_label);
      }
      tasm::performance::GlobalMemoryMonitor::GetInstance().OnBtsVMCreate(
          create_params.group_id, create_params.monitoring_group_label,
          vm_instance);
    }

    if (type == runtime::js::JSRuntimeType::quickjs) {
      AllocateSlotForTrackableVM(vm_instance,
                                 rt.GetPageOptions().GetInstanceID());
      fml::JSMemoryTrackAsCommon vm_common_memory_scope;
      return rt.createContext(vm_instance);
    } else {
      return rt.createContext(vm_instance);
    }
#else
    auto vm_instance = rt.createVM(nullptr);
    if (!IsSingleJSContext(create_params.group_id)) {
      if (type == runtime::js::JSRuntimeType::quickjs) {
        std::static_pointer_cast<js::QuickjsRuntimeInstance>(vm_instance)
            ->SetReportingName(create_params.group_id,
                               create_params.monitoring_group_label);
      }
      tasm::performance::GlobalMemoryMonitor::GetInstance().OnBtsVMCreate(
          create_params.group_id, create_params.monitoring_group_label,
          vm_instance);
    }
    return rt.createContext(vm_instance);
#endif
  } else {
    auto& slot = shared_vms_[static_cast<size_t>(type)];
    need_create_vm = EnsureVM(rt, slot);
    js_context = CreateContextOnSharedVM(rt, slot);
  }
  InitJSRuntimeCreatedType(need_create_vm, rt);
  return js_context;
}

std::shared_ptr<js::JSIContext> JSRealmManager::CreateContextOnSharedVM(
    js::Runtime& rt, const std::shared_ptr<js::VMInstance>& vm) {
  auto ctx = rt.createContext(vm);
  if (rt.type() == js::JSRuntimeType::v8 && idle_v8_) {
    return idle_v8_->Track(std::move(ctx));
  }
  return ctx;
}

void JSRealmManager::InitJSRuntimeCreatedType(bool need_create_vm,
                                              runtime::js::Runtime& rt) {
  runtime::js::JSRuntimeCreatedType type =
      need_create_vm ? runtime::js::JSRuntimeCreatedType::vm_context
                     : runtime::js::JSRuntimeCreatedType::context;
  rt.setCreatedType(type);
}

bool JSRealmManager::EnsureVM(js::Runtime& rt,
                              std::shared_ptr<js::VMInstance>& slot) {
  if (!slot) {
    bool recreating_v8 = false;
    if (rt.type() == js::JSRuntimeType::v8) {
      if (idle_v8_) {
        if (auto vm = idle_v8_->released_vm.lock()) {
          RegisterVMInstance(vm);
          LOGI("Reusing V8 VM " << vm.get() << " after idle eviction");
          slot = std::move(vm);
          return false;
        }
        recreating_v8 = true;
      }
      idle_v8_ = std::make_unique<IdleV8>(*this);
    }
    slot = rt.createVM(nullptr);
    if (rt.type() == runtime::js::JSRuntimeType::v8) {
      RegisterVMInstance(slot);
      if (recreating_v8) {
        LOGI("Recreated V8 VM " << slot.get() << " after idle eviction");
      }
    }
    // This VM is shared across groups. The monitor derives its reporting
    // name from the runtime type and uses the VM object for local identity.
    tasm::performance::GlobalMemoryMonitor::GetInstance().OnBtsVMCreate("", "",
                                                                        slot);
    return true;
  }
  return false;
}

void JSRealmManager::EnsureConsolePostMan(
    std::shared_ptr<runtime::js::JSIContext>& context,
    runtime::js::JSExecutor& executor, bool force_use_lightweight_js_engine,
    const tasm::PageOptions& page_options) {
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    return;
  }
  if (context != nullptr) {
    if (context->GetPostMan() == nullptr) {
      context->SetPostMan(executor.CreateConsoleMessagePostMan());
    }
    auto postman = context->GetPostMan();
    if (postman != nullptr) {
      postman->InsertRuntimeObserver(executor.GetRuntimeObserver());
    }
  }
}

std::unique_ptr<runtime::js::Runtime> JSRealmManager::MakeRuntime(
    bool force_use_lightweight_js_engine, bool use_shared_context,
    const tasm::PageOptions& page_options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, JS_REALM_MANAGER_MAKE_RUNTIME);
  if (IsInspectEnabled(force_use_lightweight_js_engine, page_options)) {
    return js_realm_manager_delegate_->MakeRuntime(
        force_use_lightweight_js_engine, use_shared_context, page_options);
  }

#ifdef __APPLE__
#if defined(OS_IOS)
  if (force_use_lightweight_js_engine) {
    LOGI("make runtime with force_use_lightweight_js_engine = true");
    return runtime::js::makeQuickJsRuntime();
  }
#endif  // defined(OS_IOS)
#if JS_ENGINE_TYPE == 0
#if ENABLE_NAPI_BINDING
  static runtime::js::NapiRuntimeProxyV8FactoryImpl factory;
  LOGI("Setting napi proxy factory: " << &factory);
  RegisterV8RuntimeProxyFactory(&factory);
#endif
  return runtime::js::makeV8Runtime();
#elif JS_ENGINE_TYPE == 1
  LOGI("make JSC runtime");
  return runtime::js::makeJSCRuntime();
#endif
#endif  // __APPLE__

#ifdef OS_ANDROID
  if (!force_use_lightweight_js_engine) {
    auto ret = LynxProxyRuntimeHelper::Instance().MakeRuntime();
    if (ret) {
      LOGI("make runtime with proxy runtime helper.");
      return ret;
    } else {
      LOGI("make runtime LynxProxyRuntimeHelper return null");
    }
  } else {
    LOGI("make runtime with force_use_lightweight_js_engine = true");
  }

#if JS_ENGINE_TYPE == 1
  LOGI("make JSC runtime");
  return runtime::js::makeJSCRuntime();
#elif JS_ENGINE_TYPE == 2
  LOGI("make QuickJS runtime");
  return runtime::js::makeQuickJsRuntime();
#endif  // JS_ENGINE_TYPE

#endif  // OS_ANDROID

#if defined(OS_WIN) || defined(OS_LINUX)
#if JS_ENGINE_TYPE == 0

#if ENABLE_NAPI_BINDING
  static runtime::js::NapiRuntimeProxyV8FactoryImpl factory;
  LOGI("Setting napi proxy factory from none inspector: " << &factory);
  RegisterV8RuntimeProxyFactory(&factory);
#endif

  return runtime::js::makeV8Runtime();
#elif JS_ENGINE_TYPE == 2
  LOGI("make quickjs runtime");
  return runtime::js::makeQuickJsRuntime();
#endif

#endif  // OS_WIN || OS_LINUX

#if OS_HARMONY
#if JS_ENGINE_TYPE != 3
  if ((!force_use_lightweight_js_engine ||
       tasm::LynxEnv::GetInstance().EnableJSVMRuntime()) &&
      runtime::js::IsJSVMRuntimeAvailable()) {
#endif  // JS_ENGINE_TYPE != 3
#if ENABLE_NAPI_BINDING
    static runtime::js::NapiRuntimeProxyJSVMFactoryImpl factory;
    RegisterJSVMRuntimeProxyFactory(&factory);
#endif  // ENABLE_NAPI_BINDING
    LOGI("make jsvm runtime");
    return runtime::js::makeJSVMRuntime();
#if JS_ENGINE_TYPE != 3
  }
#endif  // JS_ENGINE_TYPE != 3
#endif  // OS_HARMONY

// Fit compile on other unknown platforms such as Linux.
#if JS_ENGINE_TYPE == 2
  // desktop tests may run on Linux.
  LOGI("make quickjs runtime");
  return runtime::js::makeQuickJsRuntime();
#endif

  LOGW("No runtime made");
  return nullptr;
}

#if ENABLE_TRACE_PERFETTO
std::shared_ptr<profile::RuntimeProfiler> JSRealmManager::MakeRuntimeProfiler(
    std::shared_ptr<runtime::js::JSIContext> js_context,
    bool force_use_lightweight_js_engine,
    const tasm::PageOptions& page_options) {
  if (js_realm_manager_delegate_) {
    return js_realm_manager_delegate_->MakeRuntimeProfiler(
        js_context, force_use_lightweight_js_engine, page_options);
  }
#if OS_ANDROID
  if (!force_use_lightweight_js_engine) {
    auto v8_profiler =
        LynxProxyRuntimeHelper::Instance().MakeRuntimeProfiler(js_context);
    return std::make_shared<profile::V8RuntimeProfiler>(std::move(v8_profiler));
  } else {
    return runtime::js::makeQuickJsRuntimeProfiler(js_context);
  }
#endif  // OS_ANDROID
#if OS_IOS
  if (force_use_lightweight_js_engine) {
    return runtime::js::makeQuickJsRuntimeProfiler(js_context);
  }
#endif  // defined(OS_IOS)
  return nullptr;
}
#endif  // ENABLE_TRACE_PERFETTO

bool JSRealmManager::IsInspectEnabled(bool force_use_lightweight_js_engine,
                                      const tasm::PageOptions& page_options) {
  bool debuggable = page_options.GetDebuggable();
  return js_realm_manager_delegate_ &&
         tasm::LynxEnv::GetInstance().IsJsDebugEnabled(
             force_use_lightweight_js_engine, debuggable);
}

void JSRealmManager::OnMemoryPressure(base::MemoryPressureLevel level) {
  if (!memory_task_runner_) {
    return;
  }
  memory_task_runner_->PostTask([this, level]() {
    if (idle_v8_) idle_v8_->Schedule(level);
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUN_GC_EVENT);
    std::vector<base::UnsafeWeakPtr<runtime::js::Runtime>> alive;
    std::unordered_set<std::string> seen_groups;
    for (auto& w : weak_runtimes_) {
      auto* rt = w.Lock();
      if (!rt) {
        continue;
      }
      const auto& gid = rt->getGroupId();
      if (IsSingleJSContext(gid)) {
        rt->RequestGC();
      } else {
        if (seen_groups.insert(gid).second) {
          rt->RequestGC();
        }
      }
      alive.emplace_back(w);
    }
    weak_runtimes_.swap(alive);
  });
}

#ifdef OS_ANDROID
void JSRealmManager::PageOutJSRuntimeMemory(const std::string& group_id,
                                            bool enable_new_share_group) {
  auto* realm = GetSharedRealm(group_id, enable_new_share_group);
  auto context = realm ? realm->GetJSContext() : nullptr;
  auto vm = context ? context->getVM() : nullptr;
  if (!vm || vm->GetRuntimeType() != runtime::js::JSRuntimeType::quickjs) {
    LOGW("JS page-out: not found VM, group=" << group_id);
    return;
  }
#if JS_ENGINE_TYPE == 1 || JS_ENGINE_TYPE == 2
  auto* quickjs_runtime =
      static_cast<runtime::js::QuickjsRuntimeInstance*>(vm.get());
  int result = quickjs_runtime->PageOutGCMemory();
  if (result != LEPUS_PAGE_OUT_OK) {
    LOGE("JS page-out failed, group="
         << group_id << ", code=" << result << ", reason="
         << runtime::js::QuickjsRuntimeInstance::DescribePageOutResult(result));
  }
#else
  LOGW("JS page-out: QuickJS disabled");
#endif
}
#endif

}  // namespace runtime
}  // namespace lynx

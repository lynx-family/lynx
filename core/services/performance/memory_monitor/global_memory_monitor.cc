// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/performance/memory_monitor/global_memory_monitor.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "base/include/algorithm.h"
#include "base/include/compiler_specific.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/message_loop.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "base/include/lynx_actor.h"
#include "base/include/memory/memory_pressure_level.h"
#include "base/include/memory/process_memory_info.h"
#include "base/include/no_destructor.h"
#include "base/include/value/table.h"
#include "base/include/vector.h"
#include "base/trace/native/trace_defines.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/runtime/js/js_realm_manager.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/performance/memory_page_key.h"
#include "core/shell/lynx_engine.h"
#include "core/shell/runtime/bts/bts_runtime.h"
#include "core/shell/runtime/mts/mts_runtime.h"

// cspell:ignore ebca

namespace lynx {
namespace tasm {
namespace performance {
namespace {

constexpr uint32_t kFirstPageSlot = fml::JSMemoryTrackSlotType::Overflow + 1;
constexpr uint32_t kPageSlotCapacity =
    fml::JSMemoryTrackSlotType::Count - kFirstPageSlot;
constexpr int64_t kMiB = 1024 * 1024;
constexpr int64_t kResidencyThresholdMs = 600000;

constexpr char kTotalPageCountKey[] = "total_page_count";
constexpr char kSlotsKey[] = "slots";
constexpr char kKey[] = "key";
constexpr char kBytesKey[] = "bytes";
constexpr char kInstanceIdKey[] = "instance_id";

struct VmHeapQueryResult {
  fml::AutoResetWaitableEvent event;
  std::optional<size_t> heap_size;
  int64_t measured_at_ms{0};
};

int32_t VmNameBucket(std::string_view name) {
  // A fixed FNV-1a hash plus the Murmur3 finalizer gives a portable, bounded
  // name-diversity dimension. Mix before taking low bits: case-only changes
  // would otherwise affect very few buckets. This does not classify names.
  uint32_t hash = 2166136261u;
  for (unsigned char byte : name) {
    hash = (hash ^ byte) * 16777619u;
  }
  hash ^= hash >> 16;
  hash *= 0x85ebca6bu;
  hash ^= hash >> 13;
  hash *= 0xc2b2ae35u;
  hash ^= hash >> 16;
  return static_cast<int32_t>(hash & 63u);
}

auto ReportRunner() {
  return report::EventTrackerPlatformImpl::GetReportTaskRunner();
}

void ForceEnableMemoryMonitor(const std::string&, intptr_t) {
  MemoryMonitor::ForceEnableForTesting(
      MemoryMonitor::ForceEnableMode::kPersistent);
}

bool SameOwner(const std::weak_ptr<runtime::js::VMInstance>& a,
               const std::weak_ptr<runtime::js::VMInstance>& b) {
  return !a.owner_before(b) && !b.owner_before(a);
}

struct OnDemandMemoryQuery : fml::RefCountedThreadSafe<OnDemandMemoryQuery> {
  GlobalMemoryUsage usage;
  std::unique_ptr<std::weak_ptr<runtime::js::VMInstance>[]> vms;
  GlobalMemoryMonitor::GlobalMemoryUsageCallback callback;

  NO_INLINE ~OnDemandMemoryQuery() {
    // The last task capture releases this state even if its actor is disabled
    // or its implementation has gone away. Each task writes distinct fields
    // in a fixed-size snapshot; the final ref release joins those writes.
    // Weak ownership identifies even a VM that exits during the query without
    // retaining it or confusing a newly allocated VM at the same address.
    for (size_t i = 0; i < usage.instances.size(); ++i) {
      auto& instance = usage.instances[i];
      auto& page = instance.page;
      page.total_bytes = page.element_bytes + page.mts_bytes;
      usage.total.element_bytes += page.element_bytes;
      usage.total.element_count += page.element_count;
      usage.total.mts_bytes += page.mts_bytes;
      size_t previous = 0;
      for (; previous < i; ++previous) {
        if (SameOwner(vms[previous], vms[i])) break;
      }
      if (previous == i) usage.total.bts_bytes += instance.bts_heap_bytes;
    }
    usage.total.total_bytes = usage.total.element_bytes +
                              usage.total.mts_bytes + usage.total.bts_bytes;
    fml::TaskRunner::RunNowOrPostTask(
        ReportRunner(),
        [result = std::move(usage), done = std::move(callback)]() mutable {
          done(std::move(result));
        });
  }
};

void AccumulateResidualSlots(BtsVmState& state, int64_t until_ms) {
  if (until_ms <= state.full_gc_at_ms) return;
  const double duration = until_ms - state.full_gc_at_ms;
  for (size_t slot = kFirstPageSlot; slot < state.residual_slots.size();
       ++slot) {
    auto& residual = state.residual_slots[slot];
    // The first full GC strictly after exit establishes the baseline. Late
    // exit delivery starts at the last saved GC; unavailable history is not
    // reconstructed. Same-ms capture/exit ordering cannot certify residuals.
    if (residual.exited_at_ms >= 0 &&
        state.full_gc_at_ms > residual.exited_at_ms) {
      residual.pending_byte_ms += state.full_gc_slots[slot] * duration;
    }
  }
}

void StoreSample(BtsVmState& state, const BtsMemorySample& sample) {
  // Ordinary callbacks refresh current heap/slots. Only a valid, newer full
  // GC replaces residual evidence; notification arrival order is irrelevant.
  state.heap_valid = sample.heap_valid;
  state.heap_size = sample.heap_size;
  state.measured_at_ms = sample.measured_at_ms;
  if (sample.measured_at_ms >= state.slots_measured_at_ms) {
    state.slots_measured_at_ms = sample.measured_at_ms;
    state.has_per_instance_data = sample.slots_valid;
    if (sample.slots_valid) {
      state.slot_tracking_enabled = true;
      state.memory_slots = sample.slots;
    }
  }
  if (sample.is_full_gc && sample.slots_valid && sample.heap_valid &&
      sample.measured_at_ms > state.full_gc_at_ms) {
    AccumulateResidualSlots(state, sample.measured_at_ms);
    state.full_gc_slots = sample.slots;
    state.full_gc_at_ms = sample.measured_at_ms;
  }
}

void AddQuickJSVMProps(report::MoveOnlyEvent& event, const BtsVmState& vm,
                       int64_t now_ms) {
  SetMemoryVMName(event, vm.vm_name());
  event.SetProps("vm_age_ms", now_ms - vm.created_at_ms);
  event.SetProps("vm_total_page_count", vm.total_page_count);
  event.SetProps("vm_slot_allocated_count", vm.allocated_slots);
  event.SetProps("vm_untracked_page_count", vm.untracked_page_count);
  event.SetProps("vm_heap_bytes", static_cast<uint64_t>(vm.heap_size));
}

}  // namespace

std::string BtsVmState::vm_name() const {
  const auto& raw = raw_vm_name();
  std::string result;
  size_t keep_from = 0;
  for (size_t open = raw.find('*'); open != std::string::npos;
       open = raw.find('*', keep_from)) {
    const size_t close = raw.find('*', open + 1);
    if (close == std::string::npos) break;
    result.append(raw, keep_from, open - keep_from);
    keep_from = close + 1;
  }
  result.append(raw, keep_from);
  return result;
}

void InstanceState::SetUrl(const std::string& url) {
  if (url_ == url) return;
  url_ = url;
  if (!page_key_resolved && (page_key_queries == 0 || page_key.empty())) {
    // A global sample can precede even the first nonempty URL.
    SetPageKey(NormalizeMemoryPageUrl(url_));
  }
}

void InstanceState::SetPageKey(std::string key) {
  page_key = std::move(key);
  if (memory_monitor) memory_monitor->UpdateSummaryPageKey(page_key);
}

GlobalMemoryMonitor& GlobalMemoryMonitor::GetInstance() {
  static base::NoDestructor<GlobalMemoryMonitor> monitor;
  return *monitor;
}

GlobalMemoryMonitor::GlobalMemoryMonitor()
    : force_enable_callback_(base::NotificationCallback::CallbackList{
          {LYNX_ON_DEVTOOL_CONNECTED_NOTIFICATION, ForceEnableMemoryMonitor},
          {LYNX_ON_MEMORY_TRACE_BEGIN_NOTIFICATION,
           ForceEnableMemoryMonitor}}) {}

const char* GlobalMemoryMonitor::RuntimeName(runtime::js::JSRuntimeType type) {
  switch (type) {
    case runtime::js::JSRuntimeType::quickjs:
      return "quickjs";
    case runtime::js::JSRuntimeType::v8:
      return "v8";
    case runtime::js::JSRuntimeType::jsvm:
      return "jsvm";
    case runtime::js::JSRuntimeType::jsc:
      return "jsc";
  }
  return "unknown";
}

void GlobalMemoryMonitor::Start() {
  if (poll_timer_) return;
  started_at_ms_ = MemoryNowMs();
  const auto interval = MemoryMonitor::GetSettings().global.time_interval_sec;
  next_timer_at_ms_ = interval ? started_at_ms_ + interval * int64_t{1000} : 0;
  poll_timer_ = std::make_unique<fml::RepeatingTimer>(ReportRunner());
  // Registration starts polling without an immediate snapshot. Every 8s,
  // check residency, the timer deadline (default 300s), and PSS high water.
  // An 8s poll is not an 8s event cadence. Peaks between polls can be missed.
  poll_timer_->Start(fml::TimeDelta::FromSeconds(8),
                     [this] { PollProcessMemory(); });
  pressure_callback_ = std::make_unique<base::NotificationCallback>(
      base::MEMORY_PRESSURE_NOTIFICATION,
      [this](const std::string&, intptr_t level) {
        if (level <= base::MEMORY_PRESSURE_LEVEL_NONE) return;
        // Each positive-pressure notification requests its own snapshot;
        // there is no monitor-level cooldown or timer/PSS coalescing here.
        ReportRunner()->PostTask([this] {
          Trigger trigger;
          trigger.reasons = kWarning;
          RequestReport(std::move(trigger));
        });
      });
}

void GlobalMemoryMonitor::OnInstanceCreated(int32_t id, int64_t at_ms,
                                            WithInstanceCallback&& callback) {
  if (id < 0) return;
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(),
      [this, id, at_ms, callback = std::move(callback)]() mutable {
        const auto& settings = MemoryMonitor::GetSettings();
        if (settings.global.enabled) Start();
        auto [it, inserted] = instance_state_.try_emplace(id);
        if (inserted) {
          it->second.created_at_ms = at_ms;
        }
        if (inserted && settings.global.enabled &&
            settings.page_residency.enabled) {
          // Begin at creation, including pages that never complete loading.
          // Only the first registration enrolls this instance; reload and
          // repeated updates cannot extend its observation window.
          auto observation = std::make_unique<ResidencyObservation>();
          observation->instance_id = id;
          observation->created_at_ms = at_ms;
          it->second.residency_observation = observation.get();
          residency_observations_.push_back(std::move(observation));
          const auto deadline = at_ms + kResidencyThresholdMs;
          if (!next_residency_at_ms_ || deadline < next_residency_at_ms_) {
            next_residency_at_ms_ = deadline;
          }
        }
        WithInstance(id, std::move(callback));
      });
}

BtsVmState* GlobalMemoryMonitor::FindVM(runtime::js::VMInstance* vm) {
  for (auto& state : bts_vm_state_) {
    if (state->vm_ptr == vm) return state.get();
  }
  return nullptr;
}

void GlobalMemoryMonitor::WithInstance(int32_t id, WithInstanceCallback&& cb) {
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(), [this, id, callback = std::move(cb)] {
        auto* state = GetAliveInstanceState(id);
        if (!state) return;
        const auto previous = state->bts_vm;
        callback(*state);
        if (!MemoryMonitor::Enable()) return;
        if (state->bts_vm != previous) BindInstance(id, *state, previous);
        if (auto* vm = FindVM(state->bts_vm)) {
          if (vm->sampled_page_id == id) vm->sampled_page_key = state->page_key;
          EmitSlotOverflowTrigger(*vm);
        }
      });
}

void GlobalMemoryMonitor::BindInstance(int32_t id, InstanceState& state,
                                       runtime::js::VMInstance* previous) {
  const auto now = MemoryNowMs();
  if (auto* old = FindVM(previous)) {
    if (old->sampled_page_id == id) old->sampled_page_id = -1;
    if (old->active_page_count > 0 && --old->active_page_count == 0) {
      old->idle_since_ms = now;
    }
  }
  if (auto* vm = FindVM(state.bts_vm)) {
    if (state.residency_observation) {
      state.residency_observation->vm_name =
          NormalizeMemoryVMName(vm->vm_name());
    }
    ++vm->active_page_count;
    ++vm->total_page_count;
    if (vm->total_page_count == 1 ||
        std::uniform_int_distribution<uint32_t>(
            1, vm->total_page_count)(random_) == 1) {
      vm->sampled_page_id = id;
    }
    vm->idle_since_ms = 0;
    RefreshPageBts(state, *vm);
  }
}

void GlobalMemoryMonitor::OnBtsVMCreate(
    const std::string& group_id, const std::string& monitoring_group_label,
    const std::shared_ptr<runtime::js::VMInstance>& vm) {
  if (!MemoryMonitor::Enable()) return;
  auto runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
  // Never capture the incoming strong reference into a report-thread task:
  // releasing its last reference there would destroy an engine on the wrong
  // thread. The raw pointer is identity-only; lock the weak_ptr on JS only.
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(),
      [this, group_id, monitoring_group_label,
       weak = std::weak_ptr<runtime::js::VMInstance>(vm), ptr = vm.get(),
       type = vm->GetRuntimeType(), runner, created = MemoryNowMs()] {
        if (weak.expired()) return;
        Start();
        if (auto* existing = FindVM(ptr)) {
          if (SameOwner(existing->vm, weak)) return;
          // An engine without a destroy callback can leave an expired entry
          // until the next snapshot. Address reuse must not bind new pages to
          // that old entry or carry its age/counters into this new object.
          OnBtsVMDestroy(ptr);
        }
        auto state = std::make_unique<BtsVmState>();
        state->type = type;
        state->runtime_manager_scope =
            runtime::JSRealmManager::IsVMSharedAcrossGroups(type);
        state->SetName(state->runtime_manager_scope
                           ? std::string("runtime_manager/") + RuntimeName(type)
                           : group_id);
        state->monitoring_group_label = monitoring_group_label;
        state->vm = weak;
        state->vm_ptr = ptr;
        state->js_thread_runner = runner;
        state->created_at_ms = created;
        state->idle_since_ms = created;
        bts_vm_state_.push_back(std::move(state));
      });
}

void GlobalMemoryMonitor::OnInstanceDestroyed(int32_t id, int64_t at_ms) {
  fml::TaskRunner::RunNowOrPostTask(ReportRunner(), [this, id, at_ms] {
    auto it = instance_state_.find(id);
    if (it == instance_state_.end() || it->second.destroyed) return;
#if ENABLE_TRACE_PERFETTO
    TracePageMetadata(id, it->second, "destroy");
#endif
    if (!MemoryMonitor::Enable()) {
      instance_state_.erase(it);
      return;
    }
    auto& state = it->second;
    if (state.page_key_queries != 0 && !state.page_key_resolved) {
      ResolveInstancePageKey(id, /*allow_retry=*/true);
    }
    state.engine_actor.reset();
    state.runtime_actor.reset();
    auto* vm = FindVM(state.bts_vm);
    if (vm && vm->sampled_page_id == id) {
      vm->sampled_page_key = state.page_key;
      vm->sampled_page_id = -1;
    }
    if (vm) state.bts_vm_page_count_at_exit = vm->total_page_count;
    if (vm && vm->active_page_count && --vm->active_page_count == 0) {
      vm->idle_since_ms = at_ms;
    }
    state.memory_monitor = nullptr;
    state.shell_destroyed.reset();
    state.destroyed = true;
    state.exited_at_ms = at_ms;
    // Preserve creator attribution before untracked exited pages are erased.
    for (auto& cache_vm : bts_vm_state_) {
      auto creator = cache_vm->module_cache_creators.find(id);
      if (creator != cache_vm->module_cache_creators.end()) {
        creator->second.page_key = state.page_key;
      }
    }
    if (state.residency_observation) {
      // Keep early exits until the original creation+10min deadline. Counting
      // them now would bias the denominator toward short-lived processes.
      state.residency_observation->exited_at_ms = at_ms;
      state.residency_observation->page_key = state.page_key;
      state.residency_observation = nullptr;
    }
    if (vm && !state.bts_disabled && !fml::IsValidInstanceSlot(state.slot)) {
      vm->has_untracked_exited_pages = true;
    }
    // A valid slot implies tracking, but standalone VMs are not in this table.
    // Residual events read shared VM slots, never the exited page's usage.
    // MemoryMonitor owns its planned-sample summary, so cleanup need not wait
    // for its destructor or for a telemetry flush.
    if (!vm || !fml::IsValidInstanceSlot(state.slot)) {
      instance_state_.erase(it);
      return;
    }
    if (vm->residual_slots.size() <= static_cast<size_t>(state.slot)) {
      vm->residual_slots.resize(state.slot + 1);
    }
    vm->residual_slots[state.slot].exited_at_ms = at_ms;
    if (DevToolLifecycle::GetInstance().IsEnabled()) {
      state.resources = GetMemoryPageResources(id);
    }
  });
}

void GlobalMemoryMonitor::OnBtsVMDestroy(runtime::js::VMInstance* vm,
                                         int64_t at_ms) {
  fml::TaskRunner::RunNowOrPostTask(ReportRunner(), [this, vm, at_ms] {
    const auto state = std::find_if(
        bts_vm_state_.begin(), bts_vm_state_.end(),
        [vm](const auto& candidate) { return candidate->vm_ptr == vm; });
    if (state == bts_vm_state_.end()) return;
    // VM destruction ends the last held residual segment. Emit before
    // removing the slot/page identities; no engine or page is kept alive.
    AccumulateResidualSlots(**state, at_ms);
    std::optional<report::MoveOnlyEvent> event;
    AppendResidualPersistence(event, state->get());
    if (event) {
      report::EventTracker::OnGlobalEvent(
          [event = std::move(*event)](auto& target) mutable {
            target = std::move(event);
          });
      report::EventTracker::Flush(0);
    }
    bts_vm_state_.erase(state);
    for (auto it = instance_state_.begin(); it != instance_state_.end();) {
      if (it->second.bts_vm == vm && it->second.destroyed) {
        it = instance_state_.erase(it);
      } else {
        ++it;
      }
    }
  });
}

void GlobalMemoryMonitor::AppendResidualPersistence(
    std::optional<report::MoveOnlyEvent>& event, BtsVmState* only_vm) {
  MemoryReservoir picker;
  const InstanceState* selected = nullptr;
  const BtsVmState* selected_vm = nullptr;
  for (const auto& item : instance_state_) {
    const auto& page = item.second;
    if (!page.destroyed || !fml::IsValidInstanceSlot(page.slot)) continue;
    auto* vm = only_vm ? only_vm : FindVM(page.bts_vm);
    if (!vm || vm->vm_ptr != page.bts_vm ||
        static_cast<size_t>(page.slot) >= vm->residual_slots.size()) {
      continue;
    }
    auto& area = vm->residual_slots[page.slot].pending_byte_ms;
    if (picker.Consider(area, random_)) {
      selected = &page;
      selected_vm = vm;
    }
    // Each batch samples by area, so A_i / (A_i / SUM(A)) = SUM(A).
    // Drain every candidate once, including those not selected.
    area = 0;
  }
  if (!selected) return;
  if (!event) {
    event.emplace();
    event->SetName("lynxsdk_memory_persistence");
    event->SetInstanceId(report::kUnknownInstanceId);
    event->SetProps("schema_version", kMemoryEventSchemaVersion);
  }
  event->SetProps("leak_page_key", selected->page_key);
  SetMemoryVMName(*event, selected_vm->vm_name(), "leak_page_vm_name");
  event->SetProps("leak_page_attributed_byte_ms", picker.total());
}

void GlobalMemoryMonitor::OnBtsVMMemoryUpdate(runtime::js::VMInstance* vm,
                                              BtsMemorySample sample,
                                              bool report_large_vm) {
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(), [this, vm, sample = std::move(sample), report_large_vm] {
        if (auto* state = FindVM(vm)) {
          StoreSample(*state, sample);
          if (report_large_vm) ReportLargeVM(*state);
        }
      });
}

void GlobalMemoryMonitor::OnLargeVM(std::string vm_name, size_t heap_size) {
  ReportRunner()->PostTask([vm_name = std::move(vm_name), heap_size] {
    MemoryMonitor::ReportHighMemoryEvent(MemoryMonitor::MakeHighMemoryEvent(
        "large_vm", vm_name, heap_size, "quickjs"));
  });
}

void GlobalMemoryMonitor::ReportLargeVM(const BtsVmState& vm) {
  auto event = MemoryMonitor::MakeHighMemoryEvent(
      "large_vm", vm.raw_vm_name(), vm.heap_size, RuntimeName(vm.type));
  auto dictionary = event.Table();
  dictionary->SetValue(BASE_STATIC_STRING(kTotalPageCountKey),
                       vm.total_page_count);
  if (vm.has_per_instance_data) {
    using InstanceEntry = decltype(instance_state_)::value_type;
    std::array<const InstanceEntry*, fml::JSMemoryTrackSlotType::Count> pages{};
    for (const auto& entry : instance_state_) {
      const auto& page = entry.second;
      if (page.bts_vm == vm.vm_ptr && fml::IsValidInstanceSlot(page.slot)) {
        pages[page.slot] = &entry;
      }
    }
    std::array<uint16_t, fml::JSMemoryTrackSlotType::Count> occupied;
    const auto count = std::min(vm.memory_slots.size(),
                                size_t{vm.allocated_slots} + kFirstPageSlot);
    for (size_t slot = 0; slot < count; ++slot) {
      occupied[slot] = static_cast<uint16_t>(slot);
    }
    base::InsertionSort(occupied.data(), count, [&](uint16_t a, uint16_t b) {
      return vm.memory_slots[a] != vm.memory_slots[b]
                 ? vm.memory_slots[a] > vm.memory_slots[b]
                 : a < b;
    });
    constexpr const char* reserved[kFirstPageSlot] = {"unknown", "common",
                                                      "overflow"};
    const std::string empty_name;
    auto slots = lepus::CArray::Create();
    for (size_t i = 0; i < count; ++i) {
      const auto slot = occupied[i];
      const auto* page = pages[slot];
      auto slot_info = lepus::Dictionary::Create();
      if (slot < kFirstPageSlot) {
        slot_info->SetValue(BASE_STATIC_STRING(kKey), reserved[slot]);
      } else {
        slot_info->SetValue(BASE_STATIC_STRING(kKey),
                            page ? page->second.page_key : empty_name);
      }
      slot_info->SetValue(BASE_STATIC_STRING(kBytesKey),
                          static_cast<uint64_t>(vm.memory_slots[slot]));
      if (page) {
        slot_info->SetValue(BASE_STATIC_STRING(kInstanceIdKey), page->first);
      }
      slots->emplace_back(std::move(slot_info));
    }
    dictionary->SetValue(BASE_STATIC_STRING(kSlotsKey), std::move(slots));
  }
  MemoryMonitor::ReportHighMemoryEvent(event);
}

#if ENABLE_TRACE_PERFETTO
void GlobalMemoryMonitor::RequestBtsResidualPagesForTrace(
    runtime::js::VMInstance* vm, int64_t full_gc_at_ms,
    BtsResidualPagesCallback&& callback) {
  // Always enqueue: a full GC may notify while the engine is still collecting.
  ReportRunner()->PostTask(
      [this, vm, full_gc_at_ms, callback = std::move(callback)]() mutable {
        auto* state = FindVM(vm);
        if (!state || state->type != runtime::js::JSRuntimeType::quickjs ||
            !state->js_thread_runner || state->created_at_ms >= full_gc_at_ms ||
            state->full_gc_at_ms < full_gc_at_ms) {
          return;
        }
        std::vector<BtsResidualPage> pages;
        for (const auto& [id, page] : instance_state_) {
          if (page.destroyed && page.bts_vm == vm &&
              fml::IsValidInstanceSlot(page.slot) &&
              page.exited_at_ms < full_gc_at_ms) {
            assert(state->total_page_count >= page.bts_vm_page_count_at_exit);
            pages.push_back(
                {id, page.slot,
                 state->total_page_count - page.bts_vm_page_count_at_exit});
          }
        }
        state->js_thread_runner->PostTask(
            [weak = state->vm, pages = std::move(pages),
             callback = std::move(callback)]() mutable {
              if (auto strong = weak.lock()) {
                callback(*strong, std::move(pages));
              }
            });
      });
}
#endif

void GlobalMemoryMonitor::GetHeapSnapshotTargets(
    base::MoveOnlyClosure<void, const HeapTarget*> visit) {
  ReportRunner()->PostTask([this, visit = std::move(visit)] {
    for (auto& [id, page] : instance_state_) {
      if (page.bts_disabled) continue;
      if (!page.destroyed) page.resources = GetMemoryPageResources(id);
      const auto* vm = FindVM(page.bts_vm);
      const bool tracked = vm && !vm->vm.expired() &&
                           vm->type == runtime::js::JSRuntimeType::quickjs &&
                           vm->slot_tracking_enabled &&
                           fml::IsValidInstanceSlot(page.slot);
      const HeapTarget target{
          id,
          page.slot,
          page.destroyed ? page.exited_at_ms : -1,
          page.bts_vm,
          page.group_id,
          page.url(),
          page.page_key,
          page.resources,
          page.bts_known ? RuntimeName(page.bts_runtime_type) : "unknown",
          vm && page.destroyed
              ? vm->total_page_count - page.bts_vm_page_count_at_exit
              : 0,
          vm ? vm->full_gc_at_ms : 0,
          tracked && page.destroyed && vm->full_gc_at_ms > page.exited_at_ms
              ? static_cast<int64_t>(vm->full_gc_slots[page.slot])
              : -1,
          tracked};
      visit(&target);
    }
    visit(nullptr);
  });
}

void GlobalMemoryMonitor::TakeBtsResidualHeapSnapshot(
    std::string output_path, runtime::HeapSnapshotCallback callback,
    int32_t instance_id, std::string* description) {
  auto request = std::make_unique<runtime::HeapSnapshotRequest>(
      std::move(output_path), std::move(callback));
  if (!MemoryMonitor::Enable()) {
    request->Fail("Monitor disabled");
    return;
  }
  ReportRunner()->PostTask([this, instance_id, description,
                            request = std::move(request)]() mutable {
    do {
      auto* page = GetInstanceState(instance_id);
      if (!page || !page->destroyed || !fml::IsValidInstanceSlot(page->slot)) {
        break;
      }
      auto* state = FindVM(page->bts_vm);
      if (!state || !state->js_thread_runner) break;
      state->js_thread_runner->PostTask([weak = state->vm, slot = page->slot,
                                         description,
                                         request = std::move(request)]() {
        auto vm = weak.lock();
        if (!vm) {
          request->Fail("BTS VM destroyed");
          return;
        }
        const char* error = nullptr;
        auto snapshot = vm->TakeHeapSnapshot(slot, error);
        if (snapshot && description) *description = vm->GetDebugDescription();
        request->Finish(std::move(snapshot), error);
      });
      return;
    } while (false);
    request->Fail("No residual snapshot");
  });
}

void GlobalMemoryMonitor::OnBtsVMSlotAllocate(runtime::js::VMInstance* vm,
                                              int32_t slot) {
  if (!MemoryMonitor::Enable()) return;
  fml::TaskRunner::RunNowOrPostTask(ReportRunner(), [this, vm, slot] {
    auto* state = FindVM(vm);
    if (!state) return;
    state->slot_tracking_enabled = true;
    if (slot == -1) {
      // Full capacity alone is not overflow: the first failed allocation is
      // a separate transition. Later failures only increase the count.
      ++state->untracked_page_count;
      if (!state->overflowed) state->pending_overflow = true;
      state->overflowed = true;
    } else if (fml::IsValidInstanceSlot(slot)) {
      ++state->allocated_slots;
    }
  });
}

void GlobalMemoryMonitor::OnModuleCacheUpdate(
    const std::shared_ptr<runtime::js::VMInstance>& vm, int32_t creator,
    size_t type, ModuleCacheCounts delta) {
  if (!MemoryMonitor::Enable()) return;
  ReportRunner()->PostTask([this,
                            weak = std::weak_ptr<runtime::js::VMInstance>(vm),
                            ptr = vm.get(), type, creator, delta] {
    auto* state = FindVM(ptr);
    if (!state || !SameOwner(state->vm, weak)) return;
    auto it = state->module_cache_creators.find(creator);
    if (it == state->module_cache_creators.end()) {
      // A physical VM can contain multiple independently capped corejs realms.
      if (state->module_cache_creators.size() >= 128) return;
      const auto* page = GetInstanceState(creator);
      if (!page || !delta.inserted) return;
      it = state->module_cache_creators.try_emplace(creator).first;
      it->second.page_key = page->page_key;
    }
    auto& counts = it->second.counts[type];
    counts.inserted += delta.inserted;
    counts.reused += delta.reused;
    counts.cross_app += delta.cross_app;
  });
}

void GlobalMemoryMonitor::OnMTSRuntimePoolUpdate(
    int32_t pool_instance_id, const std::string& template_url,
    runtime::ContextType context_type, int64_t created_at_ms,
    size_t runtime_count, int64_t heap_bytes) {
  if (!MemoryMonitor::Enable() || pool_instance_id < 0) {
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(),
      [this, template_url, created_at_ms, heap_bytes, pool_instance_id,
       context_type, runtime_count = static_cast<uint32_t>(runtime_count)] {
        Start();
        auto [it, inserted] =
            mts_runtime_pool_state_.try_emplace(pool_instance_id);
        auto& state = it->second;
        if (inserted) {
          state.pool_instance_id = pool_instance_id;
          state.template_url = template_url;
          state.page_key = NormalizeMemoryPageUrl(template_url);
          state.context_type = static_cast<int32_t>(context_type);
          state.created_at_ms = created_at_ms;
        }
        state.runtime_count = runtime_count;
        state.heap_bytes = std::max<int64_t>(0, heap_bytes);
      });
}

void GlobalMemoryMonitor::OnMTSRuntimePoolDestroy(int32_t pool_instance_id) {
  if (!MemoryMonitor::Enable() || pool_instance_id < 0) return;
  fml::TaskRunner::RunNowOrPostTask(ReportRunner(), [this, pool_instance_id] {
    mts_runtime_pool_state_.erase(pool_instance_id);
  });
}

void GlobalMemoryMonitor::EmitSlotOverflowTrigger(BtsVmState& vm) {
  if (!vm.pending_overflow) return;
  Trigger trigger;
  trigger.reasons = kOverflow;
  // Only capture the inputs consumed by the overflow event.
  trigger.overflow_vm = std::make_unique<BtsVmState>();
  auto& captured = *trigger.overflow_vm;
  captured.SetName(vm.raw_vm_name());
  captured.created_at_ms = vm.created_at_ms;
  captured.total_page_count = vm.total_page_count;
  captured.allocated_slots = vm.allocated_slots;
  captured.untracked_page_count = vm.untracked_page_count;
  captured.heap_size = vm.heap_size;
  vm.pending_overflow = false;
  // Queue after binding commits; do not collect in the middle of a
  // WithInstance callback. It does not merge with a timer/PSS snapshot or
  // reset the periodic deadline.
  ReportRunner()->PostTask([this, trigger = std::move(trigger)]() mutable {
    RequestReport(std::move(trigger));
  });
}

InstanceState* GlobalMemoryMonitor::ResolveInstancePageKey(
    int32_t id, bool allow_retry, int64_t now_ms, int64_t snapshot_ms) {
  constexpr uint8_t kMaxPageKeyQueries = 3;
  constexpr int64_t kMinPageKeyRetryIntervalMs = 3000;
  auto* state = GetAliveInstanceState(id);
  if (!state || state->page_key_resolved ||
      state->page_key_queries >= kMaxPageKeyQueries) {
    return state;
  }
  if (state->page_key_queries != 0 &&
      (!allow_retry ||
       now_ms - state->last_page_key_query_ms < kMinPageKeyRetryIntervalMs ||
       (snapshot_ms >= 0 && state->last_page_key_query_ms >= snapshot_ms))) {
    return state;
  }
  state->last_page_key_query_ms = now_ms;
  ++state->page_key_queries;
  auto page_id =
      report::EventTracker::GetGenericInfoOrExtraParam(id, "page_id");
  if (!page_id.empty() && page_id != "unknown") {
    state->page_key_resolved = true;
    state->SetPageKey(std::move(page_id));
    if (auto* vm = FindVM(state->bts_vm); vm && vm->sampled_page_id == id) {
      vm->sampled_page_key = state->page_key;
    }
  }
  return state;
}

#if ENABLE_TRACE_PERFETTO
void GlobalMemoryMonitor::TracePageMetadata(int32_t id, InstanceState& state,
                                            const char* phase) {
  if (state.page_metadata_trace_complete) return;
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, "LynxPageMetadata", [&](perfetto::EventContext ctx) {
        auto* event = ctx.event();
        // A late host ID can improve the trace without changing attribution.
        const auto page_id =
            report::EventTracker::GetGenericInfoOrExtraParam(id, "page_id");
        event->add_debug_annotations(kInstanceIdKey, std::to_string(id));
        event->add_debug_annotations(
            "page_id",
            page_id.empty() || page_id == "unknown" ? state.page_key : page_id);
        event->add_debug_annotations("url", state.url());
        event->add_debug_annotations("phase", phase);
        bool complete = true;
        for (const auto& [key, value] : GetMemoryPageResources(id)) {
          event->add_debug_annotations(key, value);
          complete &= !value.empty();
        }
        state.page_metadata_trace_complete = complete;
      });
}
#endif

InstanceState* GlobalMemoryMonitor::GetInstanceState(int32_t id) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  auto it = instance_state_.find(id);
  return it == instance_state_.end() ? nullptr : &it->second;
}

NO_INLINE InstanceState* GlobalMemoryMonitor::GetAliveInstanceState(
    int32_t id) {
  auto* state = GetInstanceState(id);
  return state && !state->destroyed ? state : nullptr;
}

void GlobalMemoryMonitor::ResolveMTSRuntimePoolPageKeys() {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  for (auto& item : mts_runtime_pool_state_) {
    auto& pool = item.second;
    if (pool.page_key_resolved) continue;
    int32_t matching_id = std::numeric_limits<int32_t>::max();
    for (const auto& [instance_id, page] : instance_state_) {
      if (!page.destroyed && page.url() == pool.template_url) {
        matching_id = std::min(matching_id, instance_id);
      }
    }
    if (matching_id == std::numeric_limits<int32_t>::max()) continue;
    if (const auto* page = ResolveInstancePageKey(matching_id)) {
      pool.page_key = page->page_key;
      pool.page_key_resolved = true;
    }
  }
}

std::vector<report::MoveOnlyEvent> GlobalMemoryMonitor::TakeResidencyReports(
    int64_t now_ms) {
  // Q3: exact cohort counts within selected processes, grouped by page and VM
  // name. A=SUM(alive_page_count), B=SUM(evaluated_page_count), survival=A/B.
  // Both counts require observation through creation+10min. A process that
  // ends sooner contributes neither; process age alone is insufficient.
  // If every evaluated instance survives, this ratio is 100% regardless of
  // how many unevaluated short processes existed. It is not a user UV ratio
  // or the fraction of active snapshot samples whose age exceeds 10min.
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  if (!next_residency_at_ms_ || now_ms < next_residency_at_ms_) return {};
  struct Counts {
    uint32_t evaluated{0};
    uint32_t alive{0};
  };
  // Borrow the strings until the event rows own their copies.
  std::map<std::pair<const std::string&, const std::string&>, Counts> counts;
  // Move pending unique_ptrs into a replacement vector. Pointee addresses
  // stay stable for InstanceState, and no repeated vector erases are needed.
  // Creation timestamps need not follow notification order.
  std::vector<std::unique_ptr<ResidencyObservation>> pending_observations;
  pending_observations.reserve(residency_observations_.size());
  next_residency_at_ms_ = 0;
  for (auto& observation_ptr : residency_observations_) {
    auto& observation = *observation_ptr;
    const auto deadline = observation.created_at_ms + kResidencyThresholdMs;
    if (deadline > now_ms) {
      if (!next_residency_at_ms_ || deadline < next_residency_at_ms_) {
        next_residency_at_ms_ = deadline;
      }
      pending_observations.push_back(std::move(observation_ptr));
      continue;
    }
    auto it = instance_state_.find(observation.instance_id);
    // Observation.page_key is saved only on exit, before instance cleanup.
    // Live pages read InstanceState directly without duplicating the string:
    // first load may have resolved its fallback to a host page_id since
    // creation. This lookup never queries platform storage.
    // A reused instance ID must not supply the new page's key.
    const std::string* key = &observation.page_key;
    if (it != instance_state_.end() &&
        it->second.residency_observation == &observation) {
      key = &it->second.page_key;
      it->second.residency_observation = nullptr;
    }
    auto& count = counts[{*key, observation.vm_name}];
    ++count.evaluated;
    // A late poll still evaluates the fixed deadline. Exiting exactly at
    // that deadline means not alive; visibility and memory validity do not
    // participate. Suspension or termination before delivery can lose events.
    count.alive +=
        observation.exited_at_ms < 0 || observation.exited_at_ms > deadline;
  }
  std::vector<report::MoveOnlyEvent> events;
  events.reserve(counts.size());
  // One row per due key, no memory snapshot or entity-selection fields.
  for (const auto& [key, count] : counts) {
    report::MoveOnlyEvent event;
    event.SetName("lynxsdk_memory_page_residency");
    event.SetInstanceId(report::kUnknownInstanceId);
    event.SetProps("schema_version", kMemoryEventSchemaVersion);
    event.SetProps("page_key", key.first);
    if (!key.second.empty()) event.SetProps("vm_name", key.second);
    event.SetProps("residency_threshold_ms", kResidencyThresholdMs);
    event.SetProps("evaluated_page_count", count.evaluated);
    event.SetProps("alive_page_count", count.alive);
    events.push_back(std::move(event));
  }
  residency_observations_ = std::move(pending_observations);
  return events;
}

size_t GlobalMemoryMonitor::GetInstanceBtsMemoryUsage(int32_t id) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  const auto* page = GetInstanceState(id);
  auto* vm = page ? FindVM(page->bts_vm) : nullptr;
  if (!vm) return std::numeric_limits<size_t>::max();
  return vm->has_per_instance_data && fml::IsValidInstanceSlot(page->slot)
             ? vm->memory_slots[page->slot]
             : 0;
}

void GlobalMemoryMonitor::RefreshPageBts(InstanceState& page,
                                         const BtsVmState& vm) {
  auto& usage = page.usage;
  assert(usage.total_bytes >= usage.bts_bytes);
  usage.total_bytes -= usage.bts_bytes;
  usage.bts_bytes = 0;
  usage.bts_shared = true;
  if (vm.slot_tracking_enabled && vm.has_per_instance_data &&
      fml::IsValidInstanceSlot(page.slot)) {
    const auto bytes = vm.memory_slots[page.slot];
    if (bytes <= static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
      usage.bts_bytes = static_cast<int64_t>(bytes);
    }
  }
  usage.total_bytes += usage.bts_bytes;
  page.memory_usage = static_cast<size_t>(usage.total_bytes);
}

PageMemoryUsage GlobalMemoryMonitor::UpdatePageMemory(int32_t id,
                                                      PageMemoryUsage usage) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  auto it = instance_state_.find(id);
  if (it == instance_state_.end()) return usage;
  auto& page = it->second;
  if (page.destroyed) return page.usage;
  page.usage = usage;
  if (auto* vm = FindVM(page.bts_vm)) RefreshPageBts(page, *vm);
  page.memory_usage = static_cast<size_t>(page.usage.total_bytes);
  return page.usage;
}

PageMemoryUsage GlobalMemoryMonitor::RefreshInstanceMemoryUsage(
    InstanceState& page) {
  if (page.memory_monitor) {
    return page.memory_monitor->RefreshMemoryUsage();
  }
  if (auto* vm = FindVM(page.bts_vm)) {
    RefreshPageBts(page, *vm);
  }
  return page.usage;
}

InstanceMemoryUsageResult GlobalMemoryMonitor::GetInstanceMemoryUsage(
    int32_t id) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  InstanceMemoryUsageResult result;
  if (!MemoryMonitor::Enable()) {
    result.status = MemoryUsageQueryStatus::kMonitoringDisabled;
    return result;
  }
  auto* page = GetAliveInstanceState(id);
  if (!page) {
    result.status = MemoryUsageQueryStatus::kInvalidInstance;
    return result;
  }
  Snapshot snapshot;
  RefreshInstanceMemoryUsage(*page);
  if (auto* vm = FindVM(page->bts_vm)) {
    RefreshVmHeap(*vm, snapshot, true);
    if (IsHeapAvailable(*vm, snapshot.failed_heap_vms) &&
        vm->heap_size <=
            static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
      result.bts_heap_bytes = static_cast<int64_t>(vm->heap_size);
    }
  } else {
    result.bts_heap_bytes = page->usage.bts_bytes;
  }
  result.page = page->usage;
  return result;
}

void GlobalMemoryMonitor::GetGlobalMemoryUsage(
    GlobalMemoryUsageCallback&& callback) {
  fml::TaskRunner::RunNowOrPostTask(
      ReportRunner(), [this, callback = std::move(callback)]() mutable {
        if (!MemoryMonitor::Enable()) {
          auto query = fml::MakeRefCounted<OnDemandMemoryQuery>();
          query->callback = std::move(callback);
          query->usage.status = MemoryUsageQueryStatus::kMonitoringDisabled;
          auto& instances = query->usage.instances;
          instances.reserve(instance_state_.size());
          for (const auto& [id, state] : instance_state_) {
            if (state.destroyed) continue;
            InstanceMemoryUsage instance;
            instance.instance_id = id;
            instance.url = state.url();
            const auto page_id =
                report::EventTracker::GetGenericInfoOrExtraParam(id, "page_id");
            instance.page_id = !page_id.empty() && page_id != "unknown"
                                   ? page_id
                                   : state.page_key;
            instance.bts_runtime_type = "unknown";
            instances.push_back(std::move(instance));
          }
          query->vms =
              std::make_unique<std::weak_ptr<runtime::js::VMInstance>[]>(
                  instances.size());
          // Finish sizing before dispatch: engine and BTS tasks may run
          // concurrently, but never resize or share a writable field.
          for (size_t i = 0; i < instances.size(); ++i) {
            const auto& state = instance_state_.at(instances[i].instance_id);
            if (auto actor = state.engine_actor.lock()) {
              actor->ActLite([query, i](auto& engine) {
                auto& page = query->usage.instances[i].page;
                auto* tasm = engine->GetTasm();
                if (!tasm) return;
                if (const auto& manager =
                        tasm->page_proxy()->element_manager()) {
                  auto* nodes = manager->node_manager();
                  page.element_bytes = nodes->GetTotalMemoryUsage();
                  page.element_count = static_cast<int32_t>(nodes->NodeCount());
                }
                auto entry = tasm->FindTemplateEntry(DEFAULT_ENTRY_NAME);
                if (entry && entry->GetVm()) {
                  page.mts_bytes = entry->GetVm()->GetCurrentHeapSizeBytes();
                }
              });
            }
            if (auto actor = state.runtime_actor.lock()) {
              actor->ActLite([query, i](auto& runtime) {
                auto* js_runtime = runtime->GetJSRuntimeWeak().Lock();
                if (!js_runtime) return;
                auto context = js_runtime->getSharedContext();
                auto vm = context ? context->getVM() : nullptr;
                if (!vm) return;
                auto& instance = query->usage.instances[i];
                query->vms[i] = vm;
                instance.bts_runtime_group_id = js_runtime->getGroupId();
                instance.bts_runtime_type = RuntimeName(vm->GetRuntimeType());
                const auto heap = vm->GetHeapSize();
                if (heap <=
                    static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
                  instance.bts_heap_bytes = static_cast<int64_t>(heap);
                }
              });
            }
          }
          return;
        }
        callback(BuildGlobalMemoryUsage(CollectSnapshot({}, true)));
      });
}

bool GlobalMemoryMonitor::IsHeapAvailable(
    const BtsVmState& vm,
    const std::vector<runtime::js::VMInstance*>& failed_heap_vms) const {
  return vm.type != runtime::js::JSRuntimeType::jsc && vm.heap_valid &&
         std::find(failed_heap_vms.begin(), failed_heap_vms.end(), vm.vm_ptr) ==
             failed_heap_vms.end();
}

InstanceMemoryUsage GlobalMemoryMonitor::BuildInstanceMemoryUsage(
    int32_t id, const InstanceState& page,
    const std::vector<runtime::js::VMInstance*>& failed_heap_vms) {
  InstanceMemoryUsage result;
  result.instance_id = id;
  result.page_id = page.page_key;
  result.url = page.url();
  result.page = page.usage;
  result.bts_runtime_group_id = page.group_id;
  result.bts_runtime_type =
      page.bts_known ? RuntimeName(page.bts_runtime_type) : "unknown";
  if (auto* vm = FindVM(page.bts_vm)) {
    result.bts_runtime_type = RuntimeName(vm->type);
    if (IsHeapAvailable(*vm, failed_heap_vms) &&
        vm->heap_size <=
            static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
      result.bts_heap_bytes = static_cast<int64_t>(vm->heap_size);
    }
  } else {
    result.bts_heap_bytes = result.page.bts_bytes;
  }
  return result;
}

GlobalMemoryUsage GlobalMemoryMonitor::BuildGlobalMemoryUsage(
    const Snapshot& snapshot) {
  GlobalMemoryUsage result;
  base::InlineVector<runtime::js::VMInstance*, 16> active_vms;
  result.instances.reserve(instance_state_.size());
  for (const auto& item : instance_state_) {
    const auto& page = item.second;
    if (page.destroyed) continue;
    result.instances.push_back(
        BuildInstanceMemoryUsage(item.first, page, snapshot.failed_heap_vms));
    const auto& usage = page.usage;
    result.total.element_bytes += usage.element_bytes;
    result.total.element_count += usage.element_count;
    result.total.mts_bytes += usage.mts_bytes;
    result.total.ui_bytes += usage.ui_bytes;
    result.total.graphics_bytes += usage.graphics_bytes;
    result.total.total_bytes +=
        usage.total_bytes - (usage.bts_shared ? usage.bts_bytes : 0);
    if (usage.bts_shared) {
      if (page.bts_vm && std::find(active_vms.begin(), active_vms.end(),
                                   page.bts_vm) == active_vms.end()) {
        active_vms.push_back(page.bts_vm);
      }
    } else {
      result.total.bts_bytes += usage.bts_bytes;
    }
  }
  for (const auto& entry : bts_vm_state_) {
    const auto& vm = *entry;
    const bool heap_available =
        IsHeapAvailable(vm, snapshot.failed_heap_vms) &&
        vm.heap_size <=
            static_cast<size_t>(std::numeric_limits<int64_t>::max());
    if (vm.type == runtime::js::JSRuntimeType::quickjs &&
        vm.has_per_instance_data) {
      // Insertion into five fixed slots avoids a general sorting instantiation.
      constexpr size_t kResidualPageLimit = 5;
      std::array<std::pair<int32_t, const InstanceState*>, kResidualPageLimit>
          top{};
      size_t count = 0;
      for (const auto& item : instance_state_) {
        const auto& page = item.second;
        if (!page.destroyed || page.bts_vm != vm.vm_ptr ||
            !fml::IsValidInstanceSlot(page.slot)) {
          continue;
        }
        const auto bytes = vm.memory_slots[page.slot];
        if (bytes < 1024) continue;
        size_t position = 0;
        for (; position < count; ++position) {
          const auto previous_bytes =
              vm.memory_slots[top[position].second->slot];
          if (bytes > previous_bytes) break;
        }
        if (position == top.size()) continue;
        for (size_t i = std::min(count, top.size() - 1); i > position; --i) {
          top[i] = top[i - 1];
        }
        top[position] = {item.first, &page};
        count = std::min(count + 1, top.size());
      }
      for (size_t i = 0; i < count; ++i) {
        const auto& item = top[i];
        const auto& page = *item.second;
        auto destroyed = BuildInstanceMemoryUsage(item.first, page,
                                                  snapshot.failed_heap_vms);
        destroyed.page = {};
        destroyed.bts_residual_bytes =
            static_cast<int64_t>(vm.memory_slots[page.slot]);
        result.destroyed_instances.push_back(std::move(destroyed));
      }
    }
    if (std::find(active_vms.begin(), active_vms.end(), vm.vm_ptr) ==
            active_vms.end() ||
        !heap_available) {
      continue;
    }
    const auto heap = static_cast<int64_t>(vm.heap_size);
    result.total.bts_bytes += heap;
    result.total.total_bytes += heap;
  }
  return result;
}

void GlobalMemoryMonitor::PollProcessMemory() {
  const auto now = MemoryNowMs();
  // Residency remains enabled even if timer/PSS triggers are configured off.
  // Its earliest-deadline check avoids scanning pending pages on every poll.
  for (auto& event : TakeResidencyReports(now)) {
    report::EventTracker::OnGlobalEvent(
        [event = std::move(event)](auto& target) mutable {
          target = std::move(event);
        });
  }
  Trigger trigger;
  const auto interval = MemoryMonitor::GetSettings().global.time_interval_sec;
  if (interval && next_timer_at_ms_ && now >= next_timer_at_ms_) {
    trigger.reasons |= kTimer;
    // Skip missed deadlines; do not replay historical samples after suspension.
    next_timer_at_ms_ +=
        ((now - next_timer_at_ms_) / (interval * int64_t{1000}) + 1) *
        (interval * int64_t{1000});
  }
  const auto pss = base::GetProcessPssBytes();
  const int64_t step =
      MemoryMonitor::GetSettings().global.pss_threshold_mb * kMiB;
  // The initial bucket is zero. One upward jump emits one crossing even if
  // several buckets were skipped; falling PSS never resets the high water.
  if (pss > 0 && step > 0 && pss / step > pss_high_water_bucket_) {
    trigger.reasons |= kPss;
    trigger.pss_before = pss_high_water_bucket_ * step;
    pss_high_water_bucket_ = pss / step;
    trigger.pss_after = pss_high_water_bucket_ * step;
  }
  if (trigger.reasons) {
    // Timer and PSS from this poll share one snapshot with both reason tokens.
    RequestReport(std::move(trigger));
  }
}

void GlobalMemoryMonitor::RequestReport(Trigger trigger) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  Start();
  auto snapshot = CollectSnapshot(std::move(trigger));
  const auto pss = base::GetProcessPssBytes();
  auto events = BuildEvents(snapshot, MemoryNowMs(), pss);
  previous_snapshot_at_ms_ = snapshot.started_at_ms;
  // Freeze before enqueue: flush/delivery must not read mutable state.
  // Platform arrival time can therefore be later than this observation.
  for (auto& event : events) {
    report::EventTracker::OnGlobalEvent(
        [event = std::move(event)](auto& target) mutable {
          target = std::move(event);
        });
  }
}

GlobalMemoryMonitor::Snapshot GlobalMemoryMonitor::CollectSnapshot(
    Trigger trigger, bool refresh_trackable_heaps) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  // Engine wrappers do not depend on this monitor. Expired weak refs can be
  // removed without locking or destroying the engine on this thread.
  base::InlineVector<runtime::js::VMInstance*, 16> expired;
  for (const auto& entry : bts_vm_state_) {
    const auto& vm = *entry;
    if (vm.vm.expired()) expired.push_back(vm.vm_ptr);
  }
  for (auto* vm : expired) OnBtsVMDestroy(vm);
  for (auto& item : instance_state_) {
    auto& page = item.second;
    if (page.destroyed) continue;
    RefreshInstanceMemoryUsage(page);
  }
  const auto started_at_ms = MemoryNowMs();
  ResolveMTSRuntimePoolPageKeys();
  Snapshot snapshot;
  snapshot.started_at_ms = started_at_ms;
  snapshot.trigger = std::move(trigger);
  for (auto& entry : bts_vm_state_) {
    RefreshVmHeap(*entry, snapshot, refresh_trackable_heaps);
  }
  return snapshot;
}

void GlobalMemoryMonitor::RefreshVmHeap(BtsVmState& vm, Snapshot& snapshot,
                                        bool refresh_trackable_heaps) {
  const bool heap_only = vm.type == runtime::js::JSRuntimeType::v8 ||
                         vm.type == runtime::js::JSRuntimeType::jsvm;
  if (!heap_only && !(refresh_trackable_heaps &&
                      vm.type == runtime::js::JSRuntimeType::quickjs)) {
    return;
  }
  std::optional<size_t> heap_size;
  int64_t measured_at_ms = 0;
  if (vm.js_thread_runner) {
    // The posted task may outlive this call after a timeout.
    auto result = std::make_shared<VmHeapQueryResult>();
    auto query = [weak = vm.vm, result] {
      if (auto strong = weak.lock()) {
        result->heap_size = strong->GetHeapSize();
        result->measured_at_ms = MemoryNowMs();
      }
      result->event.Signal();
    };
    vm.js_thread_runner->PostTask(std::move(query));
    if (result->event.WaitWithTimeout(fml::TimeDelta::FromSeconds(1))) {
      snapshot.partial = true;
      snapshot.failed_heap_vms.push_back(vm.vm_ptr);
      return;
    }
    heap_size = result->heap_size;
    measured_at_ms = result->measured_at_ms;
  }
  if (heap_size) {
    vm.heap_size = *heap_size;
    vm.heap_valid = true;
    vm.measured_at_ms = measured_at_ms;
    if (heap_only && MemoryMonitor::Enable() && !vm.large_vm_reported &&
        MemoryMonitor::ReachesThreshold(
            *heap_size,
            MemoryMonitor::GetSettings().global.large_vm_threshold_mb)) {
      vm.large_vm_reported = true;
      ReportLargeVM(vm);
    }
    return;
  }
  // Preserve the candidate and old cache for later recovery. Builders
  // suppress this VM's heap fields for the current snapshot.
  snapshot.partial = true;
  snapshot.failed_heap_vms.push_back(vm.vm_ptr);
}

std::vector<report::MoveOnlyEvent> GlobalMemoryMonitor::BuildEvents(
    const Snapshot& snapshot, int64_t now, int64_t pss) {
  assert(ReportRunner()->RunsTasksOnCurrentThread());
  auto make_event = [&](const char* name, bool include_ui_scope = false) {
    report::MoveOnlyEvent event;
    event.Reserve(32);
    event.SetName(name);
    event.SetInstanceId(report::kUnknownInstanceId);
    event.SetProps("schema_version", kMemoryEventSchemaVersion);
    if (include_ui_scope) {
      event.SetProps("lynx_ui_memory_enabled",
                     MemoryMonitor::GetSettings().lynx_ui.enabled != 0);
    }
    return event;
  };
  double accounted = 0, shared_heap = 0, retained = 0, mts_pool_heap = 0;
  uint32_t active_count = 0;
  uint32_t sampled_quickjs_pending_gc = 0;
  uint32_t quickjs_count = 0;
  uint32_t mts_pool_runtime_count = 0;
  const auto vm_count = static_cast<uint32_t>(bts_vm_state_.size());
  const auto mts_pool_count =
      static_cast<uint32_t>(mts_runtime_pool_state_.size());
  double sampled_quickjs_retained = 0;
  const BtsVmState* sampled_vm = nullptr;
  const BtsVmState* sampled_quickjs = nullptr;
  const MTSRuntimePoolState* sampled_mts_pool = nullptr;
  auto sampled_page = instance_state_.cend();
  const InstanceState* sampled_residual = nullptr;
  double residual_bytes = 0;
  uint32_t residual_post_exit_page_count = 0;
  MemoryReservoir page_picker, vm_picker, quickjs_picker, residual_picker,
      mts_pool_picker;
  for (const auto& entry : bts_vm_state_) {
    const auto& vm = *entry;
    if (vm_picker.Consider(1, random_)) sampled_vm = &vm;
    if (vm.type == runtime::js::JSRuntimeType::quickjs) {
      ++quickjs_count;
      if (quickjs_picker.Consider(1, random_)) sampled_quickjs = &vm;
    }
    if (IsHeapAvailable(vm, snapshot.failed_heap_vms)) {
      shared_heap += vm.heap_size;
      accounted += vm.heap_size;
    }
  }
  for (auto it = instance_state_.cbegin(); it != instance_state_.cend(); ++it) {
    const auto& page = it->second;
    // The VM registry is normally tiny; avoid a per-report hash allocation.
    const auto* vm = FindVM(page.bts_vm);
    if (page.destroyed) {
      if (vm && fml::IsValidInstanceSlot(page.slot)) {
        // Compare capture time, not reporter delivery order. A pre-exit or
        // same-ms GC cannot establish post-exit residuals.
        if (vm->full_gc_at_ms <= page.exited_at_ms) {
          sampled_quickjs_pending_gc += vm == sampled_quickjs;
          continue;
        }
        const double bytes = vm->full_gc_slots[page.slot];
        retained += bytes;
        if (vm == sampled_quickjs) sampled_quickjs_retained += bytes;
        if (residual_picker.Consider(bytes, random_)) {
          assert(vm->total_page_count >= page.bts_vm_page_count_at_exit);
          sampled_residual = &page;
          residual_bytes = bytes;
          residual_post_exit_page_count =
              vm->total_page_count - page.bts_vm_page_count_at_exit;
        }
      }
      continue;
    }
    ++active_count;
    const auto& usage = page.usage;
    // PROCESS ACCOUNTING:
    //   A = SUM(active page total - its already-included shared BTS bytes)
    //       + SUM(unique supported shared-VM heaps with valid cached values)
    //       + SUM(bundle-local MTS pool heaps).
    // Slots, including exited-page residuals, already belong to those heaps.
    // Neither page-group totals nor retained bytes may be added to A again.
    // Pool heaps are process overhead, not GlobalMemoryUsage page totals.
    // Subtract the component in this same page total, not a slot from a
    // different observation. Example: page 100MiB includes a 40MiB slot;
    // its shared VM is 200MiB -> A=100-40+200=260MiB, not 300MiB.
    accounted += usage.total_bytes - (usage.bts_shared ? usage.bts_bytes : 0);
    if (page_picker.Consider(1, random_)) {
      sampled_page = it;
    }
  }
  for (const auto& item : mts_runtime_pool_state_) {
    const auto& pool = item.second;
    mts_pool_heap += pool.heap_bytes;
    mts_pool_runtime_count += pool.runtime_count;
    if (mts_pool_picker.Consider(1, random_)) sampled_mts_pool = &pool;
  }
  accounted += mts_pool_heap;
  std::vector<report::MoveOnlyEvent> events;
  events.reserve(8);

  // Process rows are self-qualified: a positive PSS and complete synchronous
  // heap collection are required before the event exists.
  if (pss > 0 && !snapshot.partial) {
    auto event = make_event("lynxsdk_memory_process", true);
    event.SetProps("process_pss_bytes", pss);
    event.SetProps("lynx_accounted_memory_bytes", accounted);
    event.SetProps("active_page_count", active_count);
    event.SetProps("shared_vm_count", vm_count);
    event.SetProps("shared_vm_heap_bytes_sum", shared_heap);
    event.SetProps("mts_pool_count", mts_pool_count);
    event.SetProps("mts_pool_runtime_count", mts_pool_runtime_count);
    event.SetProps("mts_pool_heap_bytes_sum", mts_pool_heap);
    event.SetProps("shared_vm_tracked_exited_page_retained_bytes", retained);
    if (snapshot.trigger.reasons & kPss) {
      event.SetProps("trigger_pss_previous_milestone_bytes",
                     snapshot.trigger.pss_before);
      event.SetProps("trigger_pss_milestone_bytes", snapshot.trigger.pss_after);
    }
    events.push_back(std::move(event));
  }

  // Freeze Q7.3 before any draw retries page keys. Q7.1 uses the same
  // all-trigger interval, but its VM draw is independent of the page draw.
  std::optional<report::MoveOnlyEvent> persistence;
  if (previous_snapshot_at_ms_ > 0 &&
      snapshot.started_at_ms >= previous_snapshot_at_ms_) {
    const auto start = std::max(previous_snapshot_at_ms_,
                                snapshot.started_at_ms - int64_t{300000});
    if (sampled_vm && IsHeapAvailable(*sampled_vm, snapshot.failed_heap_vms)) {
      persistence = make_event("lynxsdk_memory_persistence");
      const auto& vm = *sampled_vm;
      const double weight = vm_count;
      const auto duration = std::max<int64_t>(
          0, snapshot.started_at_ms - std::max(start, vm.created_at_ms));
      SetMemoryVMName(*persistence, vm.vm_name());
      persistence->SetProps("vm_runtime_type", RuntimeName(vm.type));
      persistence->SetProps("vm_attributed_heap_byte_ms",
                            vm.heap_size * weight * duration);
    }
    if (sampled_page != instance_state_.cend()) {
      const auto& page = sampled_page->second;
      const auto* vm = FindVM(page.bts_vm);
      if (vm && vm->type == runtime::js::JSRuntimeType::quickjs &&
          fml::IsValidInstanceSlot(page.slot) && vm->has_per_instance_data &&
          page.slot_allocated_at_ms > 0 &&
          vm->slots_measured_at_ms > page.slot_allocated_at_ms &&
          vm->slots_measured_at_ms <= snapshot.started_at_ms) {
        const auto duration =
            snapshot.started_at_ms -
            std::max({start, page.created_at_ms, page.slot_allocated_at_ms});
        if (duration > 0) {
          if (!persistence)
            persistence = make_event("lynxsdk_memory_persistence");
          persistence->SetProps("active_page_key", page.page_key);
          SetMemoryVMName(*persistence, vm->vm_name(), "active_page_vm_name");
          persistence->SetProps(
              "active_page_attributed_byte_ms",
              static_cast<double>(vm->memory_slots[page.slot]) * duration *
                  active_count);
        }
      }
    }
  }

  const auto resolve_sampled_key = [&](int32_t id) {
    return ResolveInstancePageKey(id, /*allow_retry=*/true, now,
                                  snapshot.started_at_ms);
  };
  if ((snapshot.trigger.reasons & kTimer) &&
      sampled_page != instance_state_.cend()) {
    auto event = make_event("lynxsdk_memory_page", true);
    const auto& page = sampled_page->second;
    const auto age = snapshot.started_at_ms - page.created_at_ms;
    const double weight = active_count;
    event.SetProps("active_page_count", active_count);
    event.SetProps("page_age_ms", age);
    event.SetProps("page_memory_bytes", page.usage.total_bytes);
    event.SetProps("page_vm_shared", page.usage.bts_shared);
    event.SetProps(
        "page_vm_runtime_type",
        page.bts_known ? RuntimeName(page.bts_runtime_type) : "unknown");
    event.SetProps("page_memory_bytes_weighted",
                   page.usage.total_bytes * weight);
    event.SetProps("page_key", page.page_key);
    // N/n is the inverse draw probability only for groups fixed before the
    // draw. Freeze the row before any sampled page, VM or creator retries.
    uint32_t n = 0;
    double sum = 0, maximum = 0;
    for (const auto& [id, candidate] : instance_state_) {
      if (!candidate.destroyed && candidate.page_key == page.page_key) {
        ++n;
        const auto bytes = static_cast<double>(candidate.usage.total_bytes);
        sum += bytes;
        maximum = std::max(maximum, bytes);
      }
    }
    const double group_weight = weight / n;
    event.SetProps("page_group_instance_count", n);
    event.SetProps("page_group_memory_bytes", sum);
    event.SetProps("page_group_max_instance_bytes", maximum);
    event.SetProps("page_group_selection_weight", group_weight);
    event.SetProps("page_group_memory_bytes_weighted", sum * group_weight);
    events.push_back(std::move(event));
    resolve_sampled_key(sampled_page->first);
  }

  if ((snapshot.trigger.reasons & kTimer) && sampled_mts_pool) {
    auto event = make_event("lynxsdk_memory_mts_pool");
    const auto& pool = *sampled_mts_pool;
    const double weight = mts_pool_count;
    event.SetProps("page_key", pool.page_key);
    event.SetProps("mts_context_type", pool.context_type);
    event.SetProps(
        "mts_pool_age_ms",
        std::max<int64_t>(0, snapshot.started_at_ms - pool.created_at_ms));
    event.SetProps("mts_pool_runtime_count", pool.runtime_count);
    event.SetProps("mts_pool_runtime_count_weighted",
                   pool.runtime_count * weight);
    event.SetProps("mts_pool_selection_weight", weight);
    event.SetProps("mts_pool_heap_bytes", pool.heap_bytes);
    event.SetProps("mts_pool_heap_bytes_weighted", pool.heap_bytes * weight);
    event.SetProps("mts_pool_heap_selection_weight", weight);
    events.push_back(std::move(event));
  }

  if ((snapshot.trigger.reasons & kTimer) && sampled_residual) {
    auto event = make_event("lynxsdk_memory_page_residual");
    event.SetProps("shared_vm_tracked_exited_page_retained_bytes", retained);
    event.SetProps("leak_page_key", sampled_residual->page_key);
    event.SetProps("leak_page_retained_bytes", residual_bytes);
    event.SetProps("leak_page_selection_weight", retained / residual_bytes);
    event.SetProps("leak_page_vm_post_exit_page_count",
                   residual_post_exit_page_count);
    events.push_back(std::move(event));
  }

  if ((snapshot.trigger.reasons & kTimer) && sampled_vm) {
    auto event = make_event("lynxsdk_memory_vm_stat");
    // One VM is drawn uniformly from all registered engines. Reuse fields are
    // always emitted. Heap fields and their matching denominator are emitted
    // only when this VM has usable data for the current snapshot.
    const auto& vm = *sampled_vm;
    resolve_sampled_key(vm.sampled_page_id);
    SetMemoryVMName(event, vm.vm_name());
    // Keep the raw bucket: per-page MAX-MIN detects observed name diversity.
    // Weighting it would make one stable name vary with VM/binding counts.
    const auto& raw = vm.raw_vm_name();
    if (!raw.empty()) event.SetProps("vm_name_bucket", VmNameBucket(raw));
    if (!vm.sampled_page_key.empty()) {
      // With V VMs and N historical bindings, this key has marginal weight
      // V*N, already carried by vm_total_page_count_weighted below.
      event.SetProps("vm_page_key", vm.sampled_page_key);
    }
    event.SetProps("vm_runtime_type", RuntimeName(vm.type));
    event.SetProps("vm_age_ms", snapshot.started_at_ms - vm.created_at_ms);
    event.SetProps("vm_idle_ms", vm.idle_since_ms > 0
                                     ? snapshot.started_at_ms - vm.idle_since_ms
                                     : 0);
    const double vm_weight = vm_count;
    const bool heap_valid = IsHeapAvailable(vm, snapshot.failed_heap_vms);
    if (heap_valid) {
      event.SetProps("vm_heap_bytes", static_cast<uint64_t>(vm.heap_size));
      event.SetProps("vm_heap_bytes_weighted", vm.heap_size * vm_weight);
      event.SetProps("vm_heap_selection_weight", vm_weight);
      if (vm.measured_at_ms > 0) {
        event.SetProps("vm_heap_source_age_ms",
                       std::max<int64_t>(0, now - vm.measured_at_ms));
      }
    }
    // vm_total_page_count counts accepted page-to-VM bindings, not
    // successful loads, active pages, JS calls or reloads. Unrelated updates
    // do not increment it; leaving
    // and rebinding a VM can add another binding, so it is not a distinct-ID
    // count over the entire VM lifetime. Summing across snapshots repeats
    // historical bindings; it is not the number of new loads in the period.
    event.SetProps("vm_active_page_count", vm.active_page_count);
    event.SetProps("vm_total_page_count", vm.total_page_count);
    event.SetProps("vm_total_page_count_weighted",
                   vm.total_page_count * vm_weight);
    event.SetProps("vm_selection_weight", vm_weight);
    if (!vm.module_cache_creators.empty()) {
      // Uniform creator sampling within the uniformly selected physical VM.
      // Same-key creators need not be merged: weighted rows add by page_key.
      auto selected = vm.module_cache_creators.begin();
      std::advance(selected,
                   std::uniform_int_distribution<size_t>(
                       0, vm.module_cache_creators.size() - 1)(random_));
      const double creator_weight = vm_weight * vm.module_cache_creators.size();
      const auto* page = resolve_sampled_key(selected->first);
      event.SetProps("js_cache_page_key",
                     page ? page->page_key : selected->second.page_key);
      event.SetProps("js_cache_page_weight", creator_weight);
      for (size_t type = 0; type < 2; ++type) {
        ModuleCacheCounts total;
        for (const auto& creator : vm.module_cache_creators) {
          const auto& counts = creator.second.counts[type];
          total.inserted += counts.inserted;
          total.reused += counts.reused;
          total.cross_app += counts.cross_app;
        }
        const auto& counts = selected->second.counts[type];
        const std::string prefix =
            type == 0 ? "js_cache_factory_" : "js_cache_script_";
        const std::string page_prefix =
            type == 0 ? "js_cache_page_factory_" : "js_cache_page_script_";
        auto report_count = [&](const char* suffix, uint32_t vm_entries,
                                uint32_t creator_entries) {
          event.SetProps((prefix + suffix).c_str(), vm_entries * vm_weight);
          event.SetProps((page_prefix + suffix).c_str(),
                         creator_entries * creator_weight);
        };
        report_count("inserted", total.inserted, counts.inserted);
        report_count("reused", total.reused, counts.reused);
        report_count("cross_app", total.cross_app, counts.cross_app);
      }
    }
    events.push_back(std::move(event));
  }
  // Residual Q7 drains only closed full-GC intervals, independently of Q6's
  // current-byte draw and unrelated pages still awaiting their first GC.
  // No extrapolation at report time: a GC captured before this report may be
  // delivered afterward. Closing only at GC avoids overlap/backdating.
  AppendResidualPersistence(persistence);
  if (persistence) events.push_back(std::move(*persistence));

  // Q5.3/Q10 use a QuickJS-only uniform draw. Q9.2 reuses the event name but
  // emits an independent row for the causative VM.
  const bool sample_quickjs = (snapshot.trigger.reasons & kTimer) &&
                              sampled_quickjs &&
                              sampled_quickjs->slot_tracking_enabled &&
                              sampled_quickjs->has_per_instance_data;
  if (sample_quickjs) {
    auto event = make_event("lynxsdk_memory_vm_quickjs");
    event.SetProps("report_kind", "sample");
    const auto& vm = *sampled_quickjs;
    AddQuickJSVMProps(event, vm, snapshot.started_at_ms);
    event.SetProps("vm_unknown_bytes",
                   static_cast<uint64_t>(
                       vm.memory_slots[fml::JSMemoryTrackSlotType::Unknown]));
    event.SetProps("vm_common_bytes",
                   static_cast<uint64_t>(
                       vm.memory_slots[fml::JSMemoryTrackSlotType::Common]));
    event.SetProps("vm_overflow_bytes",
                   static_cast<uint64_t>(
                       vm.memory_slots[fml::JSMemoryTrackSlotType::Overflow]));
    if (vm.full_gc_at_ms > 0 && !sampled_quickjs_pending_gc &&
        vm.allocated_slots < kPageSlotCapacity && !vm.untracked_page_count &&
        !vm.has_untracked_exited_pages) {
      const double weight = quickjs_count;
      event.SetProps("vm_retained_bytes", sampled_quickjs_retained);
      event.SetProps("vm_retained_bytes_weighted",
                     sampled_quickjs_retained * weight);
      event.SetProps("vm_retained_selection_weight", weight);
    }
    events.push_back(std::move(event));
  }
  if (snapshot.trigger.overflow_vm) {
    auto event = make_event("lynxsdk_memory_vm_quickjs");
    event.SetProps("report_kind", "slot_overflow");
    const auto& vm = *snapshot.trigger.overflow_vm;
    AddQuickJSVMProps(event, vm, snapshot.started_at_ms);
    events.push_back(std::move(event));
  }
  return events;
}

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_GLOBAL_MEMORY_MONITOR_H_
#define CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_GLOBAL_MEMORY_MONITOR_H_

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/include/closure.h"
#include "base/include/fml/memory/js_memory_track_define.h"
#include "base/include/fml/time/timer.h"
#include "base/include/notification_center.h"
#include "core/runtime/common/heap_snapshot.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/mts_context.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/performance/memory_monitor/memory_monitor_data.h"
#include "core/services/performance/memory_page_key.h"

namespace lynx {
namespace shell {
template <typename T>
class LynxActor;
class LynxEngine;
class BTSRuntime;
}  // namespace shell
namespace tasm {
namespace performance {

class MemoryMonitor;

// One observation per creation, including pages that never finish loading.
// Early-exit metadata survives until a poll evaluates the fixed 10min window.
// No page or VM is kept alive to complete the observation.
struct ResidencyObservation {
  int32_t instance_id;
  int64_t created_at_ms;
  int64_t exited_at_ms{-1};
  // Saved on exit; live observations read the instance's current key.
  std::string page_key;
  // Copied on binding so early exits keep their VM cohort until evaluation.
  std::string vm_name;
};

struct InstanceState {
 private:
  // Preserve the host URL verbatim, including nested routes in query/fragment.
  std::string url_;

 public:
  void SetUrl(const std::string& url);
  const std::string& url() const { return url_; }
  void SetPageKey(std::string key);

  // On-demand queries also work without monitoring. Never keep a page alive.
  std::weak_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor;
  std::weak_ptr<shell::LynxActor<shell::BTSRuntime>> runtime_actor;
  std::shared_ptr<const std::atomic_bool> shell_destroyed;

  // The first lookup pins the URL fallback. A late host ID can replace it once.
  std::string page_key;
  // Page's business group, not necessarily the actual VM's name (V8/JSVM).
  std::string group_id;
  // Frozen on tracked exit before the host clears its reporting metadata.
  MemoryPageResources resources;

  // Layout: keep non-trivially-copyable members above this block. Add new
  // trivially-copyable members below so implicit copy/move operations can
  // use a single memcpy for this contiguous region. Keep zero-initialized
  // members together and group nonzero defaults at one end.

  // Reporter-thread-only observer, cleared before PerformanceController
  // teardown. Global snapshots use it to aggregate current producer records.
  MemoryMonitor* memory_monitor{nullptr};
  bool page_key_resolved{false};  // A valid host ID, not the URL fallback.
  uint8_t page_key_queries{0};
#if ENABLE_TRACE_PERFETTO
  bool page_metadata_trace_complete{false};
#endif
  // Logical shell exit excludes this page from active sampling. Only tracked
  // shared-slot metadata survives for residual attribution; page summaries
  // own their saved observations and do not hold up cleanup.
  bool destroyed{false};
  bool large_bts_reported{false};
  bool large_ui_reported{false};
  // Default enum values below are not evidence of an initialized engine.
  bool mts_known{false};
  bool bts_known{false};
  // True only when the shell explicitly disables BTS, not when it is late.
  bool bts_disabled{false};
  runtime::ContextType mts_context_type{runtime::VMContextType};
  runtime::js::JSRuntimeType bts_runtime_type{};
  int32_t slot{fml::JSMemoryTrackSlotType::Unknown};
  // Reporter-owned VM binding count saved once on logical exit. Subtract
  // from the same VM's current total when this page is sampled for residuals.
  uint32_t bts_vm_page_count_at_exit{0};
  // Lookup identity only. Never dereferenced on the reporter thread.
  runtime::js::VMInstance* bts_vm{nullptr};
  // Monotonic times: page age uses creation, not the first-load sample anchor.
  int64_t created_at_ms{0};
  int64_t exited_at_ms{0};
  // Captured on the JS thread when this page is assigned its QuickJS slot.
  int64_t slot_allocated_at_ms{0};
  // Reporter time of the last host lookup, shared by all attribution paths.
  int64_t last_page_key_query_ms{0};
  ResidencyObservation* residency_observation{nullptr};
  // Total is duplicated explicitly for the public sampling contract. `usage`
  // retains the BTS component used in that same total, allowing exact dedup.
  size_t memory_usage{0};
  PageMemoryUsage usage;
};

struct ModuleCacheCounts {
  uint32_t inserted{0};
  // Entries looked up again at least once.
  uint32_t reused{0};
  // Entries looked up by another app at least once.
  uint32_t cross_app{0};
};

struct ModuleCacheCreator {
  std::string page_key;
  // Lifetime counts: 0 = factory cache, 1 = loadScript cache.
  std::array<ModuleCacheCounts, 2> counts{};
};

struct BtsVmState {
 private:
  std::string name_;

 public:
  struct ResidualSlot {
    int64_t exited_at_ms{-1};
    double pending_byte_ms{0};
  };

  void SetName(const std::string& name) { name_ = name; }
  const std::string& raw_vm_name() const {
    return !monitoring_group_label.empty() ? monitoring_group_label : name_;
  }
  // Omit paired *...* segments from the reporting name; keep an unmatched '*'.
  std::string vm_name() const;

  // Host-provided analytics label; callers may supply unstable names.
  // Same-name VMs remain separate records, identified by vm_ptr/vm.
  std::string monitoring_group_label;
  fml::RefPtr<fml::TaskRunner> js_thread_runner;
  std::weak_ptr<runtime::js::VMInstance> vm;
  // Lazily allocated only for exited tracked slots. Full GC closes intervals
  // using the OLD confirmed bytes; reporting drains area even after zeroing.
  // No instance lookup or page-key storage is needed on the GC update path.
  std::vector<ResidualSlot> residual_slots;
  // One uniform historical binding's copied key. It survives page cleanup,
  // including pages without slots.
  std::string sampled_page_key;
  // First 128 observed creators, retained until this VM is removed.
  std::unordered_map<int32_t, ModuleCacheCreator> module_cache_creators;

  // Layout: keep non-trivially-copyable members above this block. Add new
  // trivially-copyable members below so implicit copy/move operations can
  // use a single memcpy for this contiguous region. Keep zero-initialized
  // members together and group nonzero defaults at one end.
  runtime::js::VMInstance* vm_ptr{nullptr};
  size_t heap_size{0};
  // Slots survive page exit and are never reused. This current cache serves
  // active pages and reserved-slot diagnostics.
  // Reserved slots 0/1/2 are Unknown/Common/Overflow, already included in
  // heap_size. They are VM-level categories, never individual page slots.
  std::array<size_t, fml::JSMemoryTrackSlotType::Count> memory_slots{};
  // Capture time of the latest slot update, including invalidations. A
  // heap-only query updates measured_at_ms but cannot refresh these slots.
  int64_t slots_measured_at_ms{0};
  // Preserve the last valid full-GC snapshot across ordinary updates. A page
  // qualifies only if exited_at_ms < full_gc_at_ms (equal-ms order is unknown).
  // Keeping all slots lets a delayed exit start from this saved baseline
  // without scanning the instance registry on every GC.
  std::array<size_t, fml::JSMemoryTrackSlotType::Count> full_gc_slots{};
  int64_t full_gc_at_ms{0};
  int64_t created_at_ms{0};
  int64_t measured_at_ms{0};
  // Time with zero active pages, not "no JS task has executed". Reset on bind.
  int64_t idle_since_ms{0};
  runtime::js::JSRuntimeType type{};
  // Counts accepted page-to-VM bindings, including untracked pages. Repeated
  // property updates/reload do not increment it; leaving and rebinding can.
  // It counts neither successful loads nor lifetime distinct instances.
  uint32_t total_page_count{0};
  uint32_t active_page_count{0};
  uint32_t allocated_slots{0};
  uint32_t untracked_page_count{0};
  bool runtime_manager_scope{false};
  // Valid zero heap differs from unknown JSC/uninitialized/missing data.
  bool heap_valid{false};
  // Heap-only engines are checked on the reporter thread. QuickJS owns its
  // one-shot flag in QuickjsRuntimeInstance instead.
  bool large_vm_reported{false};
  // Tracking may be enabled before its first callback has delivered slots.
  bool has_per_instance_data{false};
  bool slot_tracking_enabled{false};
  // First failed allocation; capacity reached alone does not imply overflow.
  bool overflowed{false};
  // An erased untracked exit must not turn an incomplete residual into zero.
  bool has_untracked_exited_pages{false};
  // Emission is deferred until RuntimeManager commits the failed page binding.
  bool pending_overflow{false};
  // The live ID only refreshes the sampled key; detach it on exit/rebind so
  // later ID reuse cannot change the sample.
  int32_t sampled_page_id{-1};
};

struct BtsMemorySample {
  size_t heap_size{0};
  bool heap_valid{false};
  bool slots_valid{false};
  // The engine, not the reporter, identifies a completed full GC.
  bool is_full_gc{false};
  int64_t measured_at_ms{0};
  std::array<size_t, fml::JSMemoryTrackSlotType::Count> slots{};
};

#if ENABLE_TRACE_PERFETTO
// Copied lifecycle metadata only; never retains a page or an engine context.
// Only valid page slots whose pages exited before the triggering GC qualify.
struct BtsResidualPage {
  int32_t instance_id;
  int32_t slot;
  uint32_t post_exit_page_count;
};
#endif

class GlobalMemoryMonitor {
 public:
  GlobalMemoryMonitor();
  ~GlobalMemoryMonitor() = default;

  // Monitoring starts on the first enabled page/VM/local-pool registration.
  LYNX_EXPORT_FOR_DEVTOOL static GlobalMemoryMonitor& GetInstance();
  static const char* RuntimeName(runtime::js::JSRuntimeType type);

  using WithInstanceCallback = base::MoveOnlyClosure<void, InstanceState&>;
  using GlobalMemoryUsageCallback =
      base::MoveOnlyClosure<void, GlobalMemoryUsage&&>;

  // Always register for queries; enroll only in residency-selected processes.
  // Duplicate registration does not restart the observation window.
  void OnInstanceCreated(int32_t id, int64_t at_ms,
                         WithInstanceCallback&& callback);
  // Shell-owned logical exit. Idempotently update VM counts and retain only
  // attributable shared-slot metadata, without taking an exit memory sample.
  void OnInstanceDestroyed(int32_t id, int64_t at_ms);
  // Only explicit creation can add an instance; late updates cannot resurrect
  // an exited/erased page. These entry points accept calls from any thread.
  void WithInstance(int32_t id, WithInstanceCallback&& callback);
  // group_id names QuickJS/JSC shared groups. V8/JSVM callers pass an empty
  // group; their stable reporting name is derived here from the runtime type.
  void OnBtsVMCreate(const std::string& group_id,
                     const std::string& monitoring_group_label,
                     const std::shared_ptr<runtime::js::VMInstance>& vm);
  // The engine copies values on its owning JS thread; no engine-specific
  // headers, pointer reads or GC interpretation belong in this monitor.
  void OnBtsVMMemoryUpdate(runtime::js::VMInstance* vm, BtsMemorySample sample,
                           bool report_large_vm = false);
  // QuickJS without monitoring supplies only the shared group and heap.
  void OnLargeVM(std::string vm_name, size_t heap_size);
  // Capture on the owner thread before teardown; identity is never read.
  void OnBtsVMDestroy(runtime::js::VMInstance* vm,
                      int64_t at_ms = MemoryNowMs());
  // Any-thread explicit capture. Resolve exited metadata on the reporter,
  // then lock/release the weak VM only on its owner JS thread. Optional
  // description storage must live through completion.
  LYNX_EXPORT_FOR_DEVTOOL void TakeBtsResidualHeapSnapshot(
      std::string output_path, runtime::HeapSnapshotCallback callback,
      int32_t instance_id, std::string* description = nullptr);
  // Borrowed only during the reporter-thread callback. vm is an identity,
  // not a dereferenceable pointer. No VM or page is retained for inspection.
  struct HeapTarget {
    int32_t id;
    int32_t slot;
    int64_t exited_at_ms;
    const void* vm;
    const std::string& group;
    const std::string& url;
    const std::string& page_key;
    const MemoryPageResources& resources;
    const char* engine;
    uint32_t bindings_after_exit;
    int64_t full_gc_at_ms;
    int64_t full_gc_bytes;
    bool can_capture_residual;
  };
  // Visit each target in one reporter task, then signal completion with null.
  LYNX_EXPORT_FOR_DEVTOOL void GetHeapSnapshotTargets(
      base::MoveOnlyClosure<void, const HeapTarget*> visit);
#if ENABLE_TRACE_PERFETTO
  using BtsResidualPagesCallback =
      base::MoveOnlyClosure<void, runtime::js::VMInstance&,
                            std::vector<BtsResidualPage>>;
  // Resolve exits on the reporter, then run the callback on the VM's owner
  // thread under a temporary strong reference. Never capture the raw VM in
  // the callback. The full-GC time must be strictly later than each exit.
  void RequestBtsResidualPagesForTrace(runtime::js::VMInstance* vm,
                                       int64_t full_gc_at_ms,
                                       BtsResidualPagesCallback&& callback);
#endif
  void OnBtsVMSlotAllocate(runtime::js::VMInstance* vm, int32_t slot);
  void OnModuleCacheUpdate(const std::shared_ptr<runtime::js::VMInstance>& vm,
                           int32_t creator, size_t type,
                           ModuleCacheCounts delta);
  // Bundle-local pools publish owner-thread heap snapshots. LynxGlobalPool
  // never calls these entry points.
  void OnMTSRuntimePoolUpdate(int32_t pool_instance_id,
                              const std::string& template_url,
                              runtime::ContextType context_type,
                              int64_t created_at_ms, size_t runtime_count,
                              int64_t heap_bytes);
  void OnMTSRuntimePoolDestroy(int32_t pool_instance_id);
  // Reporter-thread-only query. Invalid, missing, and destroyed instances
  // share one status. Unsupported or failed source reads still return kOk;
  // callers determine field validity from positive values.
  InstanceMemoryUsageResult GetInstanceMemoryUsage(int32_t id);
  // Refreshes every active page and returns a process-wide snapshot on the
  // reporter thread. Shared BTS heaps are counted once by VM identity.
  void GetGlobalMemoryUsage(GlobalMemoryUsageCallback&& callback);

  // Reporter-thread-only reads/updates. Missing shared VM returns SIZE_MAX:
  // use the standalone page BTS record. Zero alone does not prove validity.
  size_t GetInstanceBtsMemoryUsage(int32_t id);
  // Includes retained state for exited pages.
  InstanceState* GetInstanceState(int32_t id);
  InstanceState* GetAliveInstanceState(int32_t id);
  PageMemoryUsage UpdatePageMemory(int32_t id, PageMemoryUsage usage);

 private:
  friend class MemoryMonitor;
  friend class MemoryMonitorTest;
  GlobalMemoryMonitor(const GlobalMemoryMonitor&) = delete;
  GlobalMemoryMonitor& operator=(const GlobalMemoryMonitor&) = delete;

  enum Reason : uint32_t {
    kTimer = 1,
    kPss = 2,
    kWarning = 4,
    kOverflow = 8,
  };
  struct Trigger {
    uint32_t reasons{0};
    int64_t pss_before{0};
    int64_t pss_after{0};
    std::unique_ptr<BtsVmState> overflow_vm;
  };
  // Collection and BuildEvents run in one reporter task. overflow_vm is the
  // frozen trigger-time copy; other state remains reporter-owned.
  struct Snapshot {
    int64_t started_at_ms{0};
    Trigger trigger;
    // A missing runner or expired VM keeps its cache for later recovery, but
    // the failed VM cannot publish heap fields in this snapshot.
    bool partial{false};
    std::vector<runtime::js::VMInstance*> failed_heap_vms;
  };

  void Start();
  void PollProcessMemory();
  void RequestReport(Trigger trigger);
  // Completes within one reporter task, waiting at most one second for each
  // heap-only engine on its JS runner. Queued reporter updates cannot
  // interleave.
  Snapshot CollectSnapshot(Trigger trigger,
                           bool refresh_trackable_heaps = false);
  void RefreshVmHeap(BtsVmState& vm, Snapshot& snapshot,
                     bool refresh_trackable_heaps);
  std::vector<report::MoveOnlyEvent> BuildEvents(const Snapshot& snapshot,
                                                 int64_t now_ms, int64_t pss);
  bool IsHeapAvailable(
      const BtsVmState& vm,
      const std::vector<runtime::js::VMInstance*>& failed_heap_vms) const;
  InstanceMemoryUsage BuildInstanceMemoryUsage(
      int32_t id, const InstanceState& page,
      const std::vector<runtime::js::VMInstance*>& failed_heap_vms);
  GlobalMemoryUsage BuildGlobalMemoryUsage(const Snapshot& snapshot);
  BtsVmState* FindVM(runtime::js::VMInstance* vm);
  PageMemoryUsage RefreshInstanceMemoryUsage(InstanceState& page);
  void AppendResidualPersistence(std::optional<report::MoveOnlyEvent>& event,
                                 BtsVmState* only_vm = nullptr);
  void BindInstance(int32_t id, InstanceState& state,
                    runtime::js::VMInstance* previous);
  // Returns only live state. Failed lookups can retry at most every 3s.
  InstanceState* ResolveInstancePageKey(int32_t id, bool allow_retry = false,
                                        int64_t now_ms = MemoryNowMs(),
                                        int64_t snapshot_ms = -1);
#if ENABLE_TRACE_PERFETTO
  static void TracePageMetadata(int32_t id, InstanceState& state,
                                const char* phase);
#endif
  void ResolveMTSRuntimePoolPageKeys();
  std::vector<report::MoveOnlyEvent> TakeResidencyReports(int64_t now_ms);
  void RefreshPageBts(InstanceState& page, const BtsVmState& vm);
  void EmitSlotOverflowTrigger(BtsVmState& vm);
  void ReportLargeVM(const BtsVmState& vm);

  // All containers and timers below are reporter-thread confined. The singleton
  // outlives queued work; query tasks hold VM strong refs only on the JS
  // thread.
  std::unordered_map<int32_t, InstanceState> instance_state_;
  std::vector<std::unique_ptr<BtsVmState>> bts_vm_state_;
  std::unordered_map<int32_t, MTSRuntimePoolState> mts_runtime_pool_state_;
  // Stable pointees while pending unique_ptrs move into a replacement vector.
  // Creation notifications can arrive out of timestamp order, so scan all
  // entries when due; do not stop at the first future deadline.
  std::vector<std::unique_ptr<ResidencyObservation>> residency_observations_;
  // Earliest pending deadline, or 0. The 8s process poll skips the scan until
  // due; no per-page or dedicated residency timer is needed.
  int64_t next_residency_at_ms_{0};
  std::unique_ptr<fml::RepeatingTimer> poll_timer_;
  std::unique_ptr<base::NotificationCallback> pressure_callback_;
  base::NotificationCallback force_enable_callback_;
  std::mt19937_64 random_{std::random_device{}()};
  int64_t started_at_ms_{0};
  // Consecutive snapshot endpoint rectangle estimate, not heap * VM lifetime.
  int64_t previous_snapshot_at_ms_{0};
  int64_t next_timer_at_ms_{0};
  int64_t pss_high_water_bucket_{0};
};

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_GLOBAL_MEMORY_MONITOR_H_

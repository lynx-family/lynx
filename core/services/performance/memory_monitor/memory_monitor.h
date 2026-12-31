// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_MEMORY_MONITOR_H_
#define CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_MEMORY_MONITOR_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "base/include/fml/time/timer.h"
#include "base/include/log/log_context.h"
#include "base/include/log/logging.h"
#include "base/include/value/base_value.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/performance/memory_monitor/memory_monitor_data.h"
#include "core/services/performance/memory_monitor/memory_record.h"
#include "core/services/performance/performance_event_sender.h"

namespace lynx {
namespace tasm {
namespace performance {

class GlobalMemoryMonitor;
struct InstanceState;
inline constexpr char kRuntimeId[] = "runtimeId";
inline constexpr char kRuntimeGroupId[] = "groupId";
// Synchronous reporter-thread notification. Adapters copy the dictionary before
// posting to the platform main thread; the pointer is valid only during Notify.
inline constexpr char kHighMemoryEventNotification[] = "lynx_high_memory_event";
inline constexpr char kUIMemoryRefreshNotification[] = "lynx_ui_memory_refresh";

// Caches page memory by source and emits scheduled observations plus one
// early summary. GlobalMemoryMonitor owns process snapshots and residency.
//
// Monitoring questions and query contract (page schema 14, global schema 13):
// - lynxsdk_performance_entry_memory_v2: Q1/Q2 page observations.
// - lynxsdk_memory_page_residency: Q3.1/Q3.3 fixed 10min lifecycle cohorts.
// - lynxsdk_memory_page: Q3.2/Q4 periodic active-page samples.
// - lynxsdk_memory_vm_stat: Q5.1/Q5.2, Q9.1, Q9.3-Q9.6, Q12 (all engines).
// - lynxsdk_memory_vm_quickjs: Q5.3/Q9.2/Q10 QuickJS-only data.
// - lynxsdk_memory_page_residual: Q6 periodic positive-residual PPS samples.
// - lynxsdk_memory_persistence: Q7.1 VM and Q7.3 active slot endpoints;
// Q7.2/Q7.4 exited-slot residual integrals.
// - lynxsdk_memory_process: process accounting and Q8 PSS milestones.
// - lynxsdk_memory_mts_pool: Q11 bundle-local MTS pool samples.
// Event production owns fixed trigger and data-availability gates. Queries
// should not reconstruct those gates from quality flags.
//
// Q1 Which page keys use the most memory across the two early phases?
//    Select has_early_usage_summary=1 and require the queried field to exist.
//    Q1.1: P95 of early_sample_mean_memory_bytes, one mean per instance.
//    Q1.2: P95 of early_sample_peak_memory_bytes, one sampled peak per
//    instance.
//    Q1.3: P95 of early_sample_mean_bts_attributed_bytes.
//    Q1.4: P95 of early_sample_peak_bts_attributed_bytes.
//    Q1.5: P95 of early_sample_mean_mts_heap_bytes.
//    Q1.6: P95 of early_sample_peak_mts_heap_bytes.
//    All include short-page cohorts; keep target duration,
//    lynx_ui_memory_enabled and runtime-type cohorts fixed. BTS is page
//    attribution, not the whole shared heap. Peaks cover only planned cache
//    observations, not continuous memory measurements.
// Q2 What is memory at 5s after load? Count/AVG/PCT of
//    current_page_memory_bytes at one phase_offset_ms and completion state. The
//    value is the sum of all available page records; filter unsupported MTS/BTS
//    runtime types as needed.
// Q3 Which page keys survive 10min after creation, conditional on the process
//    completing that window? Exact alive/evaluated counts, including pages
//    that exit early; incomplete windows contribute neither count.
//    Q3.1: A=SUM(alive_page_count), B=SUM(evaluated_page_count), ratio=A/B.
//    Q3.2: separate age>=10min snapshot query; rank resident memory
//    by A=SUM(page_memory_bytes_weighted).
//    B=SUM(active_page_count) gives mean resident instance memory A/B.
//    Q3.3: filter vm_name and group by page_key. Rank A/B for survival
//    probability or A for the number of long-lived instances on that name.
//    All three questions use creation age.
// Q4 Which page keys consume memory through concurrent instances? For n
//    members of a drawn key among N instances, group bytes S: A=SUM(S*N/n),
//    B=SUM(N), C=SUM(N/n); compare A/C and B/C.
// Q5 Which shared VMs are large and long-lived?
//    Q5.1: age>=30min; A=SUM(heap*V), B=SUM(heap selection weight).
//    Heap fields and their denominator exist only for usable heap samples.
//    Rank heap contribution by A and VM means by A/B.
//    The active_page_count=0, idle>=10min subset identifies unused old VMs.
//    Q5.2: P50/P90/P95/P99 of raw heap, grouping by name/type and exact V.
//    Pooling different V needs weighted quantiles; PCT(heap*V)/PCT(V) is wrong.
//    Q5.3: report_kind=sample QuickJS VM exited-slot residuals, including zero.
//    Producer qualification requires tracking/slots/full GC, no pending
//    pages in the selected VM, slots<253 and no failed/untracked exit history.
//    The dedicated retained weight is the matching denominator.
// Q6 Which exited page keys retain memory after full GC? Use tracked QuickJS
//    slots measured strictly after exit and residual PPS.
//    A=SUM(L/p), B=SUM(selection_weight=1/p), and positive-residual mean A/B.
//    Both sums require the same rows with a present, positive weight.
//    For rows with raw L=leak_page_retained_bytes, filter by L >= threshold
//    only in C=SUM(1/p) and D=SUM(L/p). By key, C/B is the fraction of
//    positive page-snapshots above or at the threshold; D/A is their byte
//    share. Zero, pending, reserved and untracked slots never enter the
//    residual draw. Pending pages do not invalidate confirmed samples.
// Q7 Which memory persists? All questions use lynxsdk_memory_persistence;
//    field presence is the source-specific validity gate.
//    Q7.1: VM heap byte-time, grouped by vm_name/vm_runtime_type.
//    A=SUM(vm_attributed_heap_byte_ms). All-trigger snapshot endpoints are
//    capped at 5min and clipped to VM creation.
//    Q7.2: exited-page residual byte-time, grouped by leak_page_key.
//    A=SUM(leak_page_attributed_byte_ms). Integrate confirmed slot bytes from
//    the first post-exit full GC to later GCs/destruction with no cap; drain
//    each pending area once using an independent area-PPS draw. Include
//    residual-only rows emitted at VM destruction.
//    Q7.3: filter active_page_vm_name, group by active_page_key, rank by
//    SUM(active_page_attributed_byte_ms). The uniform live-page draw weighs
//    a valid shared QuickJS slot by all live instances and the clipped
//    snapshot interval since slot allocation. Missing slot data omits the
//    metric; a measured zero is valid.
//    Q7.4: filter leak_page_vm_name, group by leak_page_key, rank by
//    SUM(leak_page_attributed_byte_ms). This is Q7.2's same sample and area,
//    including VM-destruction flushes. Neither page draw uses Q7.1's vm_name.
// Q8 What is Lynx's measured share at 1/2/3GiB? Process events require positive
//    PSS and complete synchronous VM collection. Group ratios by RAM/milestone.
//    A ratio percentile is not the ratio of separate memory percentiles.
// Q9 How are shared VMs used across pages?
//    Q9.1: uniform all-engine lifetime binding counts with no heap gate;
//    A=SUM(vm_total_page_count_weighted),
//    B=SUM(vm_selection_weight); mean bindings per VM snapshot=A/B.
//    Reloads are not new bindings; a snapshot repeats prior binding history.
//    Q9.2: report_kind=slot_overflow age and load count, with no entity weight.
//    Q9.3: group by vm_page_key/runtime; A=MIN(vm_name_bucket),
//    B=MAX(vm_name_bucket), C=B-A. For C>0, filter by exact page key and
//    inspect reported vm_name groups (#number# for ASCII digit-only names).
//    Q9.4: filter by exact vm_name/runtime from Q7.1; group by vm_page_key.
//    Q9.5: filter by exact vm_page_key; group by vm_name and vm_runtime_type.
//    Rank both by SUM(vm_total_page_count_weighted). One sampled historical
//    binding represents V*N bindings at that snapshot, not PV or heap bytes.
//    Q9.6: Android runtime_manager/v8 idle snapshots and used heap.
//    A and B sum vm_selection_weight; C and D sum vm_heap_bytes_weighted;
//    E sums vm_heap_selection_weight. Filter only B, D and E to
//    vm_active_page_count=0; add vm_idle_ms>=600000 for 10min idle.
//    B/A = idle VM-snapshot share; D/C = idle share of measured heap;
//    D/E/1048576 = mean used heap in MiB per measurable idle VM-snapshot.
// Q10 Which shared QuickJS VM names have high Unknown(0)/Common(1)/Overflow(2)?
//    Use report_kind=sample.
//    Group raw slot bytes by vm_name and compare P50/P90/P95/P99.
//    Unknown indicates missing scheduler attribution, Common is shared engine
//    overhead, Overflow aggregates allocations after capacity exhaustion.
//    Keep valid zeros, never impute unknown data; all three belong to the heap.
// Q11 Which bundle-local MTS pools use the most memory?
//    Timer snapshots select one physical pool uniformly, including every
//    context type and valid zero heaps. Group by page_key/mts_context_type.
//    A=SUM(mts_pool_heap_bytes_weighted),
//    B=SUM(mts_pool_heap_selection_weight), C=SUM(
//    mts_pool_runtime_count_weighted). Rank cumulative heap by A, mean heap
//    per physical pool snapshot by A/B, and mean runtime count by C/B.
//    Pool heaps are included in process accounting, but never in
//    GlobalMemoryUsage.total.mts_bytes or page memory.
//
// Q12 Are global JS cache entries reused, and which pages created them?
//    VM samples include weighted lifetime insertion, first-reuse, and first
//    cross-app reuse counts for factory/loadScript caches. One creator is
//    sampled uniformly within the selected VM, with weight V*C and its saved
//    page_key, including after exit. Hits count at lookup; creation is not
//    reuse. Counters include their selection weights.
//    A=SUM(js_cache_page_factory_inserted),
//    B=SUM(js_cache_page_weight),
//    C=SUM(js_cache_page_factory_reused),
//    D=SUM(js_cache_page_factory_cross_app).
//    Group by js_cache_page_key; compare A, A/B, C/A, and D/A.
//    These are repeated lifetime snapshots, not live entries, retained bytes,
//    interval insertions, or a fixed-window reuse probability.
//    At most 128 creators are admitted per VM and per corejs sidecar. Weights
//    cover admitted creators only; page exit does not free capacity.
//
// Detailed field gates and estimator rationale are in the memory monitor docs.
class MemoryMonitor {
  friend class GlobalMemoryMonitor;
  friend class PerformanceController;
  friend class MemoryMonitorTest;

 public:
  // Configure MEMORY_MONITOR_CONFIG before the first GetSettings()/VM creation
  // as comma-separated key/value pairs, for example:
  // global_sample_rate,1,lynx_ui_sample_rate,1,pss_threshold_mb,256
  // global_sample_rate selects processes and enables Element, MTS, BTS and
  // QuickJS slot collection together. lynx_ui_sample_rate is the only
  // additional source draw and is conditional on global selection. Events
  // whose totals include UI memory emit lynx_ui_memory_enabled. Existing VMs
  // are not rebuilt. The default global_sample_rate is 0, disabling collection.
  // page_scheduled_sample_rate independently selects processes for scheduled
  // page-event delivery, also conditional on global selection. It does not
  // change planned observations, early summaries, or global reporting.
  // page_residency_sample_rate independently selects globally monitored
  // processes for Q3.1/Q3.3. By default 10% of them enroll every new instance.
  //
  // time_interval_sec and pss_threshold_mb choose global observations;
  // mts_threshold_mb/bts_threshold_mb configure engine cache-update thresholds.
  // They do not request a synchronous page measurement.
  // large_*_threshold_mb configure one-shot host callbacks in MiB; 0 disables
  // that event. QuickJS VM callbacks also work without memory monitoring.
  struct Settings {
    struct Entry {
      float sample_rate;
      uint32_t enabled{0};
    };

    struct GlobalEntry : public Entry {
      uint32_t time_interval_sec;
      uint32_t pss_threshold_mb;
      uint32_t mts_threshold_mb;
      uint32_t bts_threshold_mb;
      uint32_t large_vm_threshold_mb;
      uint32_t large_bts_threshold_mb;
      uint32_t large_ui_threshold_mb;
    };

    // After initialization is complete, read the `enabled` field.
    GlobalEntry global{{0.0f}, 300, 256, 1, 1, 1024, 512, 64};
    Entry lynx_ui{0.1f};
    Entry page_scheduled{0.1f};
    Entry page_residency{0.1f};

    void ApplyConfig(std::string_view config);
  };

  static const Settings& GetSettings();

  // Producer updates refresh category records. Interval checks and page
  // observations aggregate them.
  // This interface will increase the total memory usage for the category found
  // in the record.
  void AllocateMemory(MemoryRecord&& record);

  // Decrements cached memory usage.
  // This interface will decrease the total memory usage for the category found
  // in the record.
  void DeallocateMemory(MemoryRecord&& record);

  // Overwrites cached usage.
  // This interface will overwrite the record corresponding to the category in
  // the record, effectively updating the memory usage information.
  // UI records between kUIMemorySnapshotBegin and kUIMemorySnapshotEnd replace
  // the previous UI snapshot only when the end sentinel arrives.
  // Push-only collectors disable refresh requests on the end sentinel.
  void UpdateMemoryUsage(MemoryRecord&& record, bool force_report = false,
                         bool allow_ui_refresh = true);

  // Refresh at 16ms while tracing, otherwise at 60s, and emit trace counters
  // when tracing is active.
  void ReportMemoryUsage(bool force_report = false, bool is_exit = false);
#if ENABLE_TRACE_PERFETTO
  // Re-emit metadata and memory usage for this page in a new trace.
  void OnTraceBegin();
#endif
  static bool ReachesThreshold(size_t bytes, uint32_t threshold_mb) {
    return threshold_mb && bytes >= uint64_t{threshold_mb} * 1024 * 1024;
  }
  static void ReportHighMemoryEvent(const lepus::Value& event);

  // Start the six-point plan, then switch once to the full completion plan.
  // Pages without this anchor still participate in global residency.
  void OnLoadBundleEnd();
  void OnFirstLoadComplete();
  void UpdateSummaryPageKey(const std::string& page_key);
  // Bound the due scheduled points and stop platform refreshes at logical exit.
  void SetExitTime(int64_t at_ms) {
    exit_at_ms_ = at_ms;
    graphics_refresh_timer_.reset();
  }
  static void AddCommonProps(report::MoveOnlyEvent& event);

  // Checks if memory monitoring is enabled.
  // Modules can call this before collecting data to avoid unnecessary
  // collection.
  static bool Enable() { return GetSettings().global.enabled; }

  enum class ForceEnableMode {
    // Enable only this process. Used by tests and explicit host switches.
    kCurrentProcess,
    // Also persist a marker for subsequent app launches.
    // Allows users to enable monitoring without overriding sampling settings.
    kPersistent,
  };

  // Enable monitoring and all sources before creating pages/VMs. Persistent
  // mode records the choice in the application's data directory.
  static void ForceEnableForTesting(ForceEnableMode mode);

  /// @brief Generates a bitmask for scripting engine memory monitoring
  /// configuration This method combines memory monitoring status and memory
  /// increment threshold into a uint32_t bitmask:
  /// - Bits 24-31 : Memory increment threshold in MiB (capped at 255MiB)
  /// @param is_mts MTS and BTS use different threshold value
  /// @return uint32_t Combined configuration bitmask
  static uint32_t ScriptingEngineMode(bool is_mts);

  explicit MemoryMonitor(
      PerformanceEventSender* observer, const base::LogContext& log_context,
      int32_t instance_id = report::kUninitializedInstanceId);
  ~MemoryMonitor();
  MemoryMonitor(const MemoryMonitor& timing) = delete;
  MemoryMonitor& operator=(const MemoryMonitor&) = delete;
  MemoryMonitor(MemoryMonitor&& other) = delete;
  MemoryMonitor& operator=(MemoryMonitor&& other) = delete;

  void SetLogContext(const base::LogContext& log_context) {
    log_context_ = log_context;
  }

 private:
  // Page byte values have already crossed a positive threshold.
  static lepus::Value MakeHighMemoryEvent(const char* type,
                                          const std::string& key,
                                          uint64_t bytes,
                                          const char* vm_type = nullptr);
  PageMemoryUsage RefreshMemoryUsage();
  void ScheduleGraphicsRefresh(fml::TimeDelta delay);
  void StartSampling(int64_t now_ms);
  InstanceState* GetSamplingState(int64_t now_ms);
  void ScheduleNext();
  void AddLoadCompletionProps(report::MoveOnlyEvent& event) const;
  bool ReportScheduled(size_t index, int64_t now_ms);
  void ReportScheduled(size_t index, int64_t now_ms, InstanceState& state);
  // Publish a pending summary from saved observations at destruction or when
  // scheduled event delivery is disabled.
  // A summary already attached to a scheduled event consumes this budget,
  // even if invalid. No exit-time memory read or second summary is needed.
  void ReportPendingSummary(int64_t end_at_ms);
  report::MoveOnlyEvent BuildIdentityEvent(const InstanceState& state,
                                           bool bts_shared);
  report::MoveOnlyEvent BuildPageEvent(const PageMemoryUsage& usage,
                                       const InstanceState& state,
                                       size_t scheduled_index);
  void EnqueueEvent(report::MoveOnlyEvent event);
  void ObserveEarly(const PageMemoryUsage& usage, int index);
  void AddEarlySummary(report::MoveOnlyEvent& event, int64_t target_ms);
  void AddSampleProps(report::MoveOnlyEvent& event,
                      const EarlyMemorySamples& samples,
                      std::string_view memory_kind, uint32_t required_mask);

  int32_t instance_id_ = report::kUninitializedInstanceId;
  base::LogContext log_context_;
  std::unordered_map<MemoryCategory, MemoryRecord> memory_records_;
  std::optional<std::unordered_map<MemoryCategory, MemoryRecord>>
      pending_ui_records_;
  int64_t last_refresh_at_ms_{0};

  GlobalMemoryMonitor* global_;
  // Latest ownership-correct cache for normal updates. Never read to generate
  // an end-of-page summary; only scheduled observations enter that summary.
  PageMemoryUsage last_usage_;
  std::unique_ptr<fml::OneshotTimer> graphics_refresh_timer_;
  std::unique_ptr<fml::OneshotTimer> sample_timer_;
  // Shell creation time for summary eligibility after registry cleanup.
  int64_t created_at_ms_{0};
  // Report-thread start of the current phase. A negative delay means the
  // initial load pipeline has not completed.
  int64_t anchor_at_ms_{-1};
  int64_t first_load_complete_delay_ms_{-1};
  // Logical shell teardown timestamp; excludes reporter queue waiting time.
  int64_t exit_at_ms_{-1};
  size_t next_sample_{0};
  // Invalid/partial summaries also consume the budget. Retrying only failed
  // summaries would change each instance's inclusion probability.
  bool summary_published_{false};
  // Engine and schema metadata are frozen at the anchor. The pending event
  // itself receives any later page_key correction before publication.
  report::MoveOnlyEvent summary_identity_;
  // One bit per planned early observation across both phases.
  EarlyMemorySamples early_;
  EarlyMemorySamples early_bts_;
  EarlyMemorySamples early_mts_;
};

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_SERVICES_PERFORMANCE_MEMORY_MONITOR_MEMORY_MONITOR_H_

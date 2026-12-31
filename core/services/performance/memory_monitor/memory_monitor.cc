// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/performance/memory_monitor/memory_monitor.h"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <random>
#include <string_view>
#include <utility>

#include "base/include/application_directory.h"
#include "base/include/file_utils.h"
#include "base/include/string/string_number_convert.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_controller.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_graphics.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "quickjs/include/quickjs.h"
#if ENABLE_TRACE_PERFETTO
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"
#endif

namespace lynx {
namespace tasm {
namespace performance {
namespace {

constexpr char kTypeKey[] = "type";
constexpr char kKey[] = "key";
constexpr char kBytesKey[] = "bytes";
constexpr char kCountsKey[] = "counts";
constexpr char kVMTypeKey[] = "vm_type";
constexpr char kInstanceIdKey[] = "instance_id";
constexpr int64_t kMinEarlySummaryLifetimeMs = 1000;
constexpr auto kGraphicsRefreshInterval = fml::TimeDelta::FromSeconds(5);
constexpr auto kMemoryTraceGraphicsRefreshInterval =
    fml::TimeDelta::FromSeconds(1);

uint32_t DuePointsMask(size_t count, int64_t duration_ms) {
  uint32_t mask = 0;
  for (size_t i = 0; i < count && kPageMemoryOffsetsMs[i] <= duration_ms; ++i) {
    mask |= 1u << i;
  }
  return mask;
}

bool IsMemoryTracing() {
#if ENABLE_TRACE_PERFETTO
  return trace::TraceController::Instance()->GetMemoryTraceConfig() != nullptr;
#else
  return false;
#endif
}

constexpr char kForceEnableMarkerName[] = ".lynx-memory-monitor-force-enabled";

std::string ForceEnableMarkerPath() {
  auto directory = base::GetApplicationDataDirectory();
  if (directory.empty()) return {};
  if (directory.back() != '/' && directory.back() != '\\') {
    directory.push_back('/');
  }
  return directory + kForceEnableMarkerName;
}

bool HasForceEnableMarker() {
  const auto path = ForceEnableMarkerPath();
  if (path.empty()) return false;
  auto* file = base::OpenFile(path, "rb");
  if (!file) return false;
  std::fclose(file);
  return true;
}

void PersistForceEnableMarker() {
  const auto path = ForceEnableMarkerPath();
  if (path.empty()) return;
  auto* file = base::OpenFile(path, "ab");
  if (file) std::fclose(file);
}

void EnableAllMemorySources(MemoryMonitor::Settings& settings) {
  for (auto* entry :
       {static_cast<MemoryMonitor::Settings::Entry*>(&settings.global),
        &settings.lynx_ui, &settings.page_scheduled,
        &settings.page_residency}) {
    entry->enabled = 1;
    entry->sample_rate = 1.0f;
  }
}

#if ENABLE_TRACE_PERFETTO
std::string MemoryRecordToJson(const MemoryRecord& record) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  writer.StartObject();
  writer.Key(kCategory);
  writer.String(record.category_.data(),
                static_cast<rapidjson::SizeType>(record.category_.size()));
  writer.Key(kSizeBytes);
  writer.Int64(record.size_bytes_);
  writer.Key(kInstanceCount);
  writer.Int(record.instance_count_);
  if (record.detail_) {
    writer.Key(kDetail);
    writer.StartObject();
    for (const auto& [key, value] : *record.detail_) {
      writer.Key(key.data(), static_cast<rapidjson::SizeType>(key.size()));
      writer.String(value.data(),
                    static_cast<rapidjson::SizeType>(value.size()));
    }
    writer.EndObject();
  }
  writer.EndObject();
  return {buffer.GetString(), buffer.GetSize()};
}
#endif

struct InitOnceMemoryMonitorSettings : MemoryMonitor::Settings {
  InitOnceMemoryMonitorSettings() {
    auto config = LynxEnv::GetInstance().GetStringEnv(
        LynxEnv::Key::MEMORY_MONITOR_CONFIG);
    ApplyConfig(config ? std::string_view(*config) : std::string_view{});
    std::mt19937 random(std::random_device{}());
    std::uniform_real_distribution<float> distribution(0, 1);
    global.enabled = distribution(random) < global.sample_rate;
    for (auto* entry : {&lynx_ui, &page_scheduled, &page_residency}) {
      entry->enabled =
          global.enabled && distribution(random) < entry->sample_rate;
    }
  }
};

}  // namespace

void MemoryMonitor::Settings::ApplyConfig(std::string_view config) {
  while (!config.empty()) {
    const auto key_end = config.find(',');
    if (key_end == std::string_view::npos) break;
    const auto key = config.substr(0, key_end);
    config.remove_prefix(key_end + 1);

    const auto value_end = config.find(',');
    const auto value = config.substr(0, value_end);
    config = value_end == std::string_view::npos ? std::string_view{}
                                                 : config.substr(value_end + 1);

    Entry* entry = nullptr;
    if (key == "global_sample_rate") {
      entry = &global;
    } else if (key == "lynx_ui_sample_rate") {
      entry = &lynx_ui;
    } else if (key == "page_scheduled_sample_rate") {
      entry = &page_scheduled;
    } else if (key == "page_residency_sample_rate") {
      entry = &page_residency;
    }
    if (entry) {
      float rate;
      if (base::StringToFloat(std::string(value), rate, true)) {
        entry->sample_rate = rate;
      }
      continue;
    }

    int64_t parsed;
    if (!base::StringToInt(std::string(value), parsed)) {
      continue;
    }
    const auto number = static_cast<uint32_t>(parsed);
    if (key == "time_interval_sec") {
      global.time_interval_sec = number;
    } else if (key == "pss_threshold_mb") {
      global.pss_threshold_mb = number;
    } else if (key == "mts_threshold_mb") {
      global.mts_threshold_mb = number;
    } else if (key == "bts_threshold_mb") {
      global.bts_threshold_mb = number;
    } else if (key == "large_vm_threshold_mb") {
      global.large_vm_threshold_mb = number;
    } else if (key == "large_bts_threshold_mb") {
      global.large_bts_threshold_mb = number;
    } else if (key == "large_ui_threshold_mb") {
      global.large_ui_threshold_mb = number;
    }
  }
  if (HasForceEnableMarker()) EnableAllMemorySources(*this);
}

const MemoryMonitor::Settings& MemoryMonitor::GetSettings() {
  static InitOnceMemoryMonitorSettings settings;
  return settings;
}

void MemoryMonitor::ForceEnableForTesting(ForceEnableMode mode) {
  auto& settings = const_cast<Settings&>(GetSettings());
  EnableAllMemorySources(settings);
  if (mode == ForceEnableMode::kPersistent) {
    PersistForceEnableMarker();
  }
}

uint32_t MemoryMonitor::ScriptingEngineMode(bool is_mts) {
  const auto& settings = GetSettings();
  if (!settings.global.enabled) return 0;
  const uint32_t threshold_mb =
      std::min<uint32_t>(LEPUS_RUNTIME_GC_INFO_THRESHOLD_MB_MASK >>
                             LEPUS_RUNTIME_GC_INFO_THRESHOLD_MB_SHIFT,
                         is_mts ? settings.global.mts_threshold_mb
                                : settings.global.bts_threshold_mb);
  uint32_t mode = (threshold_mb << LEPUS_RUNTIME_GC_INFO_THRESHOLD_MB_SHIFT) &
                  LEPUS_RUNTIME_GC_INFO_THRESHOLD_MB_MASK;
  if (!is_mts) mode |= LEPUS_RUNTIME_ENABLE_ALLOCATION_TRACKING;
  return mode;
}

MemoryMonitor::MemoryMonitor(PerformanceEventSender* /*observer*/,
                             const base::LogContext& context, int32_t id)
    : instance_id_(id),
      log_context_(context),
      global_(&GlobalMemoryMonitor::GetInstance()) {}

MemoryMonitor::~MemoryMonitor() {
  if (sample_timer_) sample_timer_->Stop();
  if (anchor_at_ms_ >= 0) {
    ReportPendingSummary(exit_at_ms_ >= 0 ? exit_at_ms_ : MemoryNowMs());
  }
  ReportMemoryUsage(true, true);
}

void MemoryMonitor::AllocateMemory(MemoryRecord&& record) {
  if (!Enable()) {
    return;
  }
  auto it = memory_records_.find(record.category_);
  if (it == memory_records_.end()) {
    memory_records_.emplace(record.category_, std::move(record));
  } else {
    it->second += record;
  }
  ReportMemoryUsage();
}

void MemoryMonitor::DeallocateMemory(MemoryRecord&& record) {
  if (!Enable()) {
    return;
  }
  auto it = memory_records_.find(record.category_);
  if (it == memory_records_.end()) {
    return;
  }
  it->second -= record;
  ReportMemoryUsage();
}

void MemoryMonitor::UpdateMemoryUsage(MemoryRecord&& record, bool force_report,
                                      bool allow_ui_refresh) {
  if (!Enable()) {
    return;
  }
  if (record.category_ == kUIMemorySnapshotBegin) {
    pending_ui_records_.emplace();
    return;
  }
  if (record.category_ == kUIMemorySnapshotEnd) {
    if (!pending_ui_records_) {
      return;
    }
    for (auto it = memory_records_.begin(); it != memory_records_.end();) {
      if (it->second.is_ui_) {
        it = memory_records_.erase(it);
      } else {
        ++it;
      }
    }
    const bool can_refresh =
        allow_ui_refresh && GetSettings().lynx_ui.enabled && exit_at_ms_ < 0;
    bool has_graphics = false;
    for (auto& [category, pending] : *pending_ui_records_) {
      if (can_refresh && !has_graphics && pending.is_ui_ &&
          pending.instance_count_ > 0) {
        has_graphics = IsGraphicsMemoryCategory(category);
      }
      memory_records_.insert_or_assign(category, std::move(pending));
    }
    pending_ui_records_.reset();
    if (has_graphics) {
      if (!graphics_refresh_timer_) {
        graphics_refresh_timer_ = std::make_unique<fml::OneshotTimer>(
            report::EventTrackerPlatformImpl::GetReportTaskRunner());
      }
      ScheduleGraphicsRefresh(IsMemoryTracing()
                                  ? kMemoryTraceGraphicsRefreshInterval
                                  : kGraphicsRefreshInterval);
    } else {
      graphics_refresh_timer_.reset();
    }
  } else {
    auto category = record.category_;
    auto& records =
        pending_ui_records_ ? *pending_ui_records_ : memory_records_;
    records.insert_or_assign(category, std::move(record));
    if (pending_ui_records_) {
      return;
    }
  }
  ReportMemoryUsage(force_report);
}

void MemoryMonitor::ScheduleGraphicsRefresh(fml::TimeDelta delay) {
  graphics_refresh_timer_->Start(delay, [this] {
    if (global_->GetAliveInstanceState(instance_id_)) {
      base::NotificationCallback::Notify(kUIMemoryRefreshNotification,
                                         instance_id_);
    }
  });
}

PageMemoryUsage MemoryMonitor::RefreshMemoryUsage() {
  auto* state = global_->GetAliveInstanceState(instance_id_);
  if (!state) return last_usage_;
  last_refresh_at_ms_ = MemoryNowMs();
  PageMemoryUsage usage;
  for (const auto& [category, record] : memory_records_) {
    const auto bytes = record.size_bytes_;
    if (record.is_ui_) {
      usage.ui_bytes += bytes;
      if (IsGraphicsMemoryCategory(category)) {
        usage.graphics_bytes += bytes;
      }
    } else if (category == kCategoryTasmElement) {
      usage.element_bytes += bytes;
      usage.element_count += record.instance_count_;
    } else if (category == kCategoryMTSEngine) {
      usage.mts_bytes += bytes;
    } else if (category == kCategoryBTSEngine) {
      continue;  // This value is heap size of VM.
    }
    usage.total_bytes += bytes;
  }
  if (!state->bts_disabled) {
    const auto bts = global_->GetInstanceBtsMemoryUsage(instance_id_);
    usage.bts_shared = bts != std::numeric_limits<size_t>::max();
    const auto it = memory_records_.find(kCategoryBTSEngine);
    if (it != memory_records_.end()) {
      if (usage.bts_shared) {
        // Shared, replace bts usage in memory_records_ with instance attributed
        // value and usage.bts_bytes will be assigned later by UpdatePageMemory
        it->second.size_bytes_ = bts;
      } else {
        // Not shared, use heap size as instance bts usage.
        usage.bts_bytes = it->second.size_bytes_;
      }
    }
  }
  usage.total_bytes += usage.bts_bytes;
  last_usage_ = global_->UpdatePageMemory(instance_id_, usage);
  const auto& settings = GetSettings().global;
  if (!state->large_bts_reported && settings.large_bts_threshold_mb &&
      last_usage_.bts_bytes >=
          int64_t{settings.large_bts_threshold_mb} * 1024 * 1024) {
    state->large_bts_reported = true;
    auto event = MakeHighMemoryEvent(
        "large_bts", state->page_key, last_usage_.bts_bytes,
        state->bts_known
            ? GlobalMemoryMonitor::RuntimeName(state->bts_runtime_type)
            : "unknown");
    event.Table()->SetValue(BASE_STATIC_STRING(kInstanceIdKey), instance_id_);
    ReportHighMemoryEvent(event);
  }
  if (!state->large_ui_reported && settings.large_ui_threshold_mb &&
      last_usage_.ui_bytes >=
          int64_t{settings.large_ui_threshold_mb} * 1024 * 1024) {
    state->large_ui_reported = true;
    auto event =
        MakeHighMemoryEvent("large_ui", state->page_key, last_usage_.ui_bytes);
    event.Table()->SetValue(BASE_STATIC_STRING(kInstanceIdKey), instance_id_);
    auto counts = lepus::CArray::Create();
    for (const auto& [category, record] : memory_records_) {
      counts->emplace_back(category);
      counts->emplace_back(record.instance_count_);
    }
    event.Table()->SetValue(BASE_STATIC_STRING(kCountsKey), std::move(counts));
    ReportHighMemoryEvent(event);
  }
  return last_usage_;
}

lepus::Value MemoryMonitor::MakeHighMemoryEvent(const char* type,
                                                const std::string& key,
                                                uint64_t bytes,
                                                const char* vm_type) {
  auto event = lepus::Dictionary::Create();
  event->SetValue(BASE_STATIC_STRING(kTypeKey), type);
  event->SetValue(BASE_STATIC_STRING(kKey), key);
  event->SetValue(BASE_STATIC_STRING(kBytesKey), bytes);
  if (vm_type) {
    event->SetValue(BASE_STATIC_STRING(kVMTypeKey), vm_type);
  }
  return lepus::Value(std::move(event));
}

void MemoryMonitor::ReportHighMemoryEvent(const lepus::Value& event) {
  assert(report::EventTrackerPlatformImpl::GetReportTaskRunner()
             ->RunsTasksOnCurrentThread());
  base::NotificationCallback::Notify(kHighMemoryEventNotification,
                                     reinterpret_cast<intptr_t>(&event));
}

#if ENABLE_TRACE_PERFETTO
void MemoryMonitor::OnTraceBegin() {
  if (auto* state = global_->GetAliveInstanceState(instance_id_)) {
    state->page_metadata_trace_complete = false;
    GlobalMemoryMonitor::TracePageMetadata(instance_id_, *state, "trace_begin");
    // Shorten a pending wait, but let an outstanding UI request finish.
    if (graphics_refresh_timer_ && !graphics_refresh_timer_->Stopped() &&
        IsMemoryTracing()) {
      ScheduleGraphicsRefresh(kMemoryTraceGraphicsRefreshInterval);
    }
  }
  ReportMemoryUsage(true);
}
#endif

void MemoryMonitor::ReportMemoryUsage(bool force_report, bool is_exit) {
  const bool tracing = IsMemoryTracing();
  const auto now = MemoryNowMs();
  if (!force_report && now - last_refresh_at_ms_ < (tracing ? 16 : 60000)) {
    return;
  }

  PageMemoryUsage usage;
  if (!is_exit) {
    usage = RefreshMemoryUsage();
  } else {
    memory_records_.clear();
  }
#if ENABLE_TRACE_PERFETTO
  if (!tracing) return;
  TRACE_COUNTER(LYNX_TRACE_CATEGORY,
                (std::string("memory_") + std::to_string(instance_id_)).c_str(),
                usage.total_bytes,
                [this, instance_id = instance_id_,
                 size_bytes = usage.total_bytes](perfetto::EventContext ctx) {
                  ctx.event()->add_debug_annotations(
                      kSizeBytes, std::to_string(size_bytes));
                  for (const auto& [category, record] : memory_records_) {
                    ctx.event()->add_debug_annotations(
                        category, MemoryRecordToJson(record));
                  }
                  ctx.event()->add_debug_annotations(
                      INSTANCE_ID, std::to_string(instance_id));
                });
#endif
}

void MemoryMonitor::AddCommonProps(report::MoveOnlyEvent& event) {
  // Common page-event configuration:
  // - global_sample_rate selects the process. Every non-UI producer follows
  //   that decision; lynx_ui_sample_rate is the only additional source draw.
  // - Keep lynx_ui_memory_enabled fixed within a query cohort. A value of zero
  //   means page totals intentionally exclude UI records.
  // - MTS and page-attributed BTS can still be absent because an engine does
  //   not expose them. Use mts_context_type and bts_runtime_type for those
  //   cohorts instead of treating absent records as a separate validity state.
  event.SetProps("schema_version", kPageMemoryEventSchemaVersion);
  event.SetProps("lynx_ui_memory_enabled", GetSettings().lynx_ui.enabled != 0);
}

void MemoryMonitor::UpdateSummaryPageKey(const std::string& page_key) {
  if (summary_identity_.IsValidInstanceId()) {
    // Reporters apply properties in order; the last page_key wins.
    summary_identity_.SetProps("page_key", page_key);
  }
}

void MemoryMonitor::OnLoadBundleEnd() {
  // Start at template end even if the page never finishes its load pipeline.
  if (!Enable() || instance_id_ < 0 || anchor_at_ms_ >= 0) return;
  StartSampling(MemoryNowMs());
}

void MemoryMonitor::OnFirstLoadComplete() {
  if (anchor_at_ms_ < 0 || first_load_complete_delay_ms_ >= 0) return;
  StartSampling(MemoryNowMs());
}

InstanceState* MemoryMonitor::GetSamplingState(int64_t now_ms) {
  auto* state = global_->ResolveInstancePageKey(instance_id_,
                                                /*allow_retry=*/true, now_ms);
  // Destroy marks the Shell before recording logical exit. Check after
  // reading the sample timestamp, even if reporter cleanup is still queued.
  if (state && state->shell_destroyed && state->shell_destroyed->load()) {
    return nullptr;
  }
  return state;
}

void MemoryMonitor::StartSampling(int64_t now_ms) {
  auto* state = GetSamplingState(now_ms);
  if (!state) return;
  if (anchor_at_ms_ >= 0) {
    first_load_complete_delay_ms_ = now_ms - anchor_at_ms_;
    sample_timer_->Stop();
  } else {
    // A standalone runtime can create its controller before the page exists.
    state->memory_monitor = this;
    created_at_ms_ = state->created_at_ms;
    sample_timer_ = std::make_unique<fml::OneshotTimer>(
        report::EventTrackerPlatformImpl::GetReportTaskRunner());
  }
  anchor_at_ms_ = now_ms;
  ReportScheduled(0, now_ms, *state);
  next_sample_ = 1;
  ScheduleNext();
}

void MemoryMonitor::ScheduleNext() {
  const auto limit = first_load_complete_delay_ms_ < 0
                         ? kBeforeLoadCompleteSampleCount
                         : kPageMemoryOffsetsMs.size();
  if (!sample_timer_ || next_sample_ >= limit) return;
  const auto target = anchor_at_ms_ + kPageMemoryOffsetsMs[next_sample_];
  sample_timer_->Start(
      fml::TimeDelta::FromMilliseconds(
          std::max<int64_t>(1, target - MemoryNowMs())),
      [this, limit] {
        const auto now = MemoryNowMs();
        const auto index = next_sample_++;
        // Report the pending point at its actual callback time, then skip
        // further elapsed deadlines. Never backfill.
        // Visibility/app state do not pause the plan or extend its window.
        if (!ReportScheduled(index, now)) return;
        while (next_sample_ < limit &&
               anchor_at_ms_ + kPageMemoryOffsetsMs[next_sample_] <= now) {
          ++next_sample_;
        }
        ScheduleNext();
      });
}

void MemoryMonitor::ObserveEarly(const PageMemoryUsage& usage, int index) {
  early_.Observe(usage.total_bytes, index);
  early_bts_.Observe(usage.bts_bytes, index);
  early_mts_.Observe(usage.mts_bytes, index);
}

report::MoveOnlyEvent MemoryMonitor::BuildIdentityEvent(
    const InstanceState& state, bool bts_shared) {
  // Identity is shared by scheduled observations and saved early summaries.
  // Group the single-page leaderboard by page_key. Use reporter-resolved host
  // page_id when nonempty, otherwise the platform-defined URL fallback.
  // The output deliberately uses a different key from host common page_id.
  //
  // Both phase anchors use reporter receipt. Their absolute monotonic
  // timestamps stay local.
  // Use telemetry wall-clock metadata for date cohorts, allowing for delay.
  //
  // Engine types explain capability differences; unknown/-1 must not be
  // interpreted as "no engine". End summaries retain the latest phase
  // anchor's engine metadata even when a host ID replaces their fallback key.
  report::MoveOnlyEvent event;
  event.Reserve(64);
  event.SetName("lynxsdk_performance_entry_memory_v2");
  event.SetInstanceId(instance_id_);
  AddCommonProps(event);
  event.SetProps("page_key", state.page_key);
  event.SetProps("bts_group_id", state.group_id);
  event.SetProps("bts_shared", bts_shared);
  event.SetProps(
      "mts_context_type",
      state.mts_known ? static_cast<int32_t>(state.mts_context_type) : -1);
  event.SetProps("bts_runtime_type",
                 state.bts_known
                     ? GlobalMemoryMonitor::RuntimeName(state.bts_runtime_type)
                     : "unknown");
  return event;
}

void MemoryMonitor::AddLoadCompletionProps(report::MoveOnlyEvent& event) const {
  event.SetProps("has_first_load_complete", first_load_complete_delay_ms_ >= 0);
  if (first_load_complete_delay_ms_ >= 0) {
    event.SetProps("first_load_complete_delay_ms",
                   first_load_complete_delay_ms_);
  }
}

report::MoveOnlyEvent MemoryMonitor::BuildPageEvent(
    const PageMemoryUsage& usage, const InstanceState& state, size_t index) {
  // Fixed-age queries select one completion state and phase_offset_ms, then
  // aggregate current_page_memory_bytes by page_key. The total is the sum of
  // records available to this page; missing MTS/BTS contributions are
  // intentionally left as a lower value and can be filtered using the runtime
  // fields.
  auto event = BuildIdentityEvent(state, usage.bts_shared);
  AddLoadCompletionProps(event);
  event.SetProps("report_kind", "scheduled");
  const auto offset = kPageMemoryOffsetsMs[index];
  const auto prefix = std::clamp<int64_t>(first_load_complete_delay_ms_, 0,
                                          kBeforeLoadCompleteWindowMs);
  event.SetProps("phase_offset_ms", offset);
  event.SetProps("scheduled_offset_ms", prefix + offset);
  // BTS is either a private heap or this page's tracked slot in a shared
  // QuickJS VM, never a copy of the whole shared heap.
  event.SetProps("current_element_count", usage.element_count);
  event.SetProps("current_element_bytes", usage.element_bytes);
  event.SetProps("current_mts_heap_bytes", usage.mts_bytes);
  event.SetProps("current_bts_attributed_bytes", usage.bts_bytes);
  event.SetProps("current_platform_ui_bytes", usage.ui_bytes);
  event.SetProps("current_graphics_bytes", usage.graphics_bytes);
  event.SetProps("current_page_memory_bytes", usage.total_bytes);
  if (GetSettings().lynx_ui.enabled) {
    for (const auto& item : memory_records_) {
      if (item.second.is_ui_) {
        auto key = item.first + "SizeBytes";
        std::replace(key.begin(), key.end(), '-', '_');
        event.SetProps(key.c_str(), item.second.size_bytes_);
      }
    }
  }
  return event;
}

void MemoryMonitor::AddSampleProps(report::MoveOnlyEvent& event,
                                   const EarlyMemorySamples& samples,
                                   std::string_view memory_kind,
                                   uint32_t required) {
  // One summary gives each instance one vote. Mean/peak are emitted only when
  // every due point was observed. Field presence carries that gate.
  if (samples.Complete(required)) {
    std::string field_name("early_sample_mean_");
    field_name.append(memory_kind.data(), memory_kind.size()).append("_bytes");
    event.SetProps(field_name.c_str(), samples.Mean());
    field_name.replace(sizeof("early_sample_") - 1, 4, "peak");
    event.SetProps(field_name.c_str(), samples.peak_bytes);
  }
  // Peaks are maxima of these scheduled cache observations, not continuous
  // lifetime peaks. Q1.2/Q1.4/Q1.6 use the three peaks on the same summary
  // cohort to screen for early memory spikes.
  // Invalid means/peaks are omitted, not zero-filled. Long-lived pages have
  // more chances to hit a sampled peak, so compare duration/count strata.
}

void MemoryMonitor::AddEarlySummary(report::MoveOnlyEvent& event,
                                    int64_t target) {
  if (summary_published_) return;
  summary_published_ = true;  // Failure also consumes the one-summary budget.
  event.SetProps("has_early_usage_summary", true);
  uint32_t required;
  if (first_load_complete_delay_ms_ >= 0) {
    // At the exact transition deadline, keep an already observed pre-load
    // point. If completion ran first, its 0ms observation takes over.
    constexpr auto before_mask = (1u << kBeforeLoadCompleteSampleCount) - 1;
    required = DuePointsMask(kBeforeLoadCompleteSampleCount,
                             first_load_complete_delay_ms_ - 1) |
               (early_.attempted_mask & before_mask) |
               (DuePointsMask(kEarlyMemorySampleCount, target)
                << kBeforeLoadCompleteSampleCount);
    target +=
        std::min(first_load_complete_delay_ms_, kBeforeLoadCompleteWindowMs);
  } else {
    required = DuePointsMask(kBeforeLoadCompleteSampleCount, target);
  }
  event.SetProps("early_window_target_duration_ms", target);
  AddSampleProps(event, early_, "memory", required);
  AddSampleProps(event, early_bts_, "bts_attributed", required);
  AddSampleProps(event, early_mts_, "mts_heap", required);
  summary_identity_ = {};  // No end-of-page event is needed after publication.
}

bool MemoryMonitor::ReportScheduled(size_t index, int64_t now_ms) {
  auto* state = GetSamplingState(now_ms);
  if (!state) {
    // Untracked pages can already be erased by the single exit notification.
    // Stop rather than treating a missing page as eligible for more samples.
    if (sample_timer_) sample_timer_->Stop();
    next_sample_ = kPageMemoryOffsetsMs.size();
    return false;
  }
  ReportScheduled(index, now_ms, *state);
  return true;
}

void MemoryMonitor::ReportScheduled(size_t index, int64_t now_ms,
                                    InstanceState& state) {
#if ENABLE_TRACE_PERFETTO
  GlobalMemoryMonitor::TracePageMetadata(
      instance_id_, state,
      index == 0 && first_load_complete_delay_ms_ < 0 ? "template_load"
                                                      : "scheduled");
#endif
  const auto usage = RefreshMemoryUsage();
  const bool load_complete = first_load_complete_delay_ms_ >= 0;
  if (index == 0) {
    summary_identity_ = BuildIdentityEvent(state, usage.bts_shared);
  }
  if (index < (load_complete ? kEarlyMemorySampleCount
                             : kBeforeLoadCompleteSampleCount) &&
      !summary_published_) {
    ObserveEarly(
        usage,
        static_cast<int>(index +
                         (load_complete ? kBeforeLoadCompleteSampleCount : 0)));
  }
  const bool publish_summary = load_complete && !summary_published_ &&
                               (index == kEarlyMemorySampleCount - 1 ||
                                now_ms - anchor_at_ms_ >= kEarlyMemoryWindowMs);
  if (!GetSettings().page_scheduled.enabled) {
    // Sample event delivery only: every early observation still contributes.
    // Preserve the summary even when its scheduled carrier is suppressed.
    if (publish_summary) {
      ReportPendingSummary(anchor_at_ms_ + kEarlyMemoryWindowMs);
    }
    return;
  }
  auto event = BuildPageEvent(usage, state, index);
  if (publish_summary) {
    // Publish even when a delayed runner skipped the window's last point:
    // missing points still invalidate the summary, never backfill them.
    AddEarlySummary(event, kEarlyMemoryWindowMs);
  } else {
    event.SetProps("has_early_usage_summary", false);
  }
  EnqueueEvent(std::move(event));
}

void MemoryMonitor::ReportPendingSummary(int64_t end_at_ms) {
  if (anchor_at_ms_ < 0 || summary_published_ ||
      end_at_ms - created_at_ms_ <= kMinEarlySummaryLifetimeMs) {
    return;
  }
  // Do not query GlobalMemoryMonitor, records, slots or engine state here.
  // Only the saved key can have been upgraded since scheduled sampling.
  auto event = std::move(summary_identity_);
  AddLoadCompletionProps(event);
  event.SetProps("report_kind", "early_summary");
  // No exit memory measurement is made. End time only bounds the due plan.
  // Crashes or forced termination may never run this path.
  const auto window = first_load_complete_delay_ms_ < 0
                          ? kBeforeLoadCompleteWindowMs
                          : kEarlyMemoryWindowMs;
  AddEarlySummary(event,
                  std::clamp<int64_t>(end_at_ms - anchor_at_ms_, 0, window));
  EnqueueEvent(std::move(event));
}

void MemoryMonitor::EnqueueEvent(report::MoveOnlyEvent event) {
  // Event construction precedes queueing/flush/platform delivery, so arrival
  // time is not the sampling timestamp.
  report::EventTracker::OnEvent(
      [event = std::move(event)](auto& target) mutable {
        target = std::move(event);
      });
}

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

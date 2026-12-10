// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/shell/perf_controller_proxy_impl.h"

#include <string>
#include <utility>

#include "base/trace/native/trace_event.h"
#include "core/renderer/tasm/config.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/performance/memory_monitor/memory_record.h"
#include "core/services/trace/service_trace_event_def.h"

namespace lynx {
namespace shell {
void PerfControllerProxyImpl::MarkTiming(tasm::TimingKey timing_key,
                                         const tasm::PipelineID& pipeline_id) {
  if (!perf_actor_) {
    return;
  }
  auto timestamp_us = base::CurrentSystemTimeMicroseconds();
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, TIMING_MARK + std::string(timing_key),
      [timestamp_us, &pipeline_id, &timing_key,
       instance_id =
           perf_actor_->GetInstanceId()](lynx::perfetto::EventContext ctx) {
        ctx.event()->add_debug_annotations("timing_key", timing_key);
        ctx.event()->add_debug_annotations("pipeline_id", pipeline_id);
        ctx.event()->add_debug_annotations("timestamp",
                                           std::to_string(timestamp_us));
        ctx.event()->add_debug_annotations("instance_id",
                                           std::to_string(instance_id));
      });
  SetTiming(timing_key, timestamp_us, pipeline_id);
}

void PerfControllerProxyImpl::SetTiming(tasm::TimingKey timing_key,
                                        uint64_t timestamp_us,
                                        const tasm::PipelineID& pipeline_id) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync(
      [timestamp_us, pipeline_id,
       timing_key = std::move(timing_key)](auto& controller) mutable {
        controller->GetTimingHandler().SetTiming(timing_key, timestamp_us,
                                                 pipeline_id);
      });
}

void PerfControllerProxyImpl::SetHostPlatformTiming(
    tasm::TimingKey timing_key, uint64_t timestamp_us,
    const tasm::PipelineID& pipeline_id) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync(
      [timestamp_us, pipeline_id,
       timing_key = std::move(timing_key)](auto& controller) mutable {
        controller->GetTimingHandler().SetHostPlatformTiming(
            timing_key, timestamp_us, pipeline_id);
      });
}

void PerfControllerProxyImpl::SetHostPlatformType(const std::string& type) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync([type](auto& controller) mutable {
    controller->GetTimingHandler().SetHostPlatformType(type);
  });
}

std::string PerfControllerProxyImpl::GetPlatform() const {
  return lynx::tasm::Config::Platform();
}

void PerfControllerProxyImpl::RunTaskInReportThread(base::closure task) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync([task = std::move(task)](auto& controller) mutable {
    if (task) {
      task();
    }
  });
}

bool PerfControllerProxyImpl::IsUIMemoryMonitoringEnabled() const {
  return perf_actor_ &&
         tasm::performance::MemoryMonitor::GetSettings().lynx_ui.enabled;
}

void PerfControllerProxyImpl::UpdateUIMemoryUsage(
    tasm::UIMemoryUsageByTag usage) {
  if (!IsUIMemoryMonitoringEnabled()) {
    return;
  }
  perf_actor_->ActAsync([usage = std::move(usage)](auto& controller) {
    auto& monitor = controller->GetMemoryMonitor();
    monitor.UpdateMemoryUsage(tasm::performance::MemoryRecord(
        tasm::performance::kUIMemorySnapshotBegin));
    for (const auto& [tag, entry] : usage) {
      monitor.UpdateMemoryUsage(tasm::performance::MemoryRecord(
          tag, entry.size_bytes, entry.instance_count, nullptr, true));
    }
    monitor.UpdateMemoryUsage(tasm::performance::MemoryRecord(
                                  tasm::performance::kUIMemorySnapshotEnd),
                              /*force_report=*/false,
                              /*allow_ui_refresh=*/false);
  });
}

void PerfControllerProxyImpl::OnEvent(tasm::report::MoveOnlyEvent&& event) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync([event = std::move(event)](auto& controller) mutable {
    lynx::tasm::report::EventTrackerPlatformImpl::OnEvent(std::move(event));
  });
}

}  // namespace shell
}  // namespace lynx

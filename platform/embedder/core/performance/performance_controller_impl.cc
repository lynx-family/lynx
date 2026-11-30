// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/core/performance/performance_controller_impl.h"

#include "core/services/event_report/event_tracker.h"
#include "core/services/performance/performance_controller.h"
#include "platform/embedder/core/performance/lynx_event_reporter.h"
#if ENABLE_EMBEDDER_SERVICE
#include "platform/embedder/public/capi/lynx_event_reporter_service_capi.h"
#include "platform/embedder/public/capi/lynx_service_center_capi.h"
#endif

namespace lynx {
namespace embedder {

void PerformanceControllerImpl::OnPerformanceEvent(
    const std::unique_ptr<pub::Value>& entry_map) {
  auto entry = entry_map && entry_map->IsMap()
                   ? pub::ValueUtils::ConvertValueToLepusValue(*entry_map)
                   : lepus::Value(lepus::Value::kCreateAsNanTag);
  lepus::Value report(lepus::Value::kCreateAsNanTag);
  auto instance_id = entry.GetProperty("instanceId");
  if (instance_id.IsInt32()) {
    report = entry;
    if (auto info = LynxEventReporter::GetAllGenericInfosInReportThread(
            instance_id.Int32())) {
      // Keep reporter metadata out of the view callback.
      entry = lepus::Value::ShallowCopy(report);
      lepus::Value::MergeValue(
          report, pub::ValueUtils::ConvertValueToLepusValue(*info));
    }
  }
#if ENABLE_EMBEDDER_SERVICE
  lynx_service_center_t* service_center = lynx_service_get_center_instance();
  if (service_center) {
    lynx_event_reporter_service_t* reporter_service =
        reinterpret_cast<lynx_event_reporter_service_t*>(
            lynx_service_get_service(service_center,
                                     kServiceTypeEventReporter));
    if (reporter_service) {
      lynx_event_reporter_service_on_performance_event(reporter_service,
                                                       report.value());
      report = lepus::Value(lepus::Value::kCreateAsNanTag);
    }
  }
#endif
  if (entry.IsNaN()) {
    return;
  }

  fml::TaskRunner::RunNowOrPostTask(
      base::UIThread::GetRunner(),
      [weak_renderer = weak_renderer_, entry = std::move(entry),
       report = std::move(report)] {
        if (auto renderer = weak_renderer.lock()) {
          renderer->renderer->OnPerformanceEvent(entry, report);
        }
      });
}

}  // namespace embedder
}  // namespace lynx

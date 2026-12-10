// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/performance/memory_page_key.h"

#include <string_view>

#include "core/services/event_report/event_tracker.h"

namespace lynx {
namespace tasm {
namespace performance {
namespace {

bool IsDecimal(std::string_view value) {
  if (value.empty()) return false;
  for (const char ch : value) {
    if (ch < '0' || ch > '9') return false;
  }
  return true;
}

}  // namespace

std::string NormalizeMemoryPageUrl(const std::string& url) { return url; }

void SetMemoryVMName(report::MoveOnlyEvent& event, const std::string& name) {
  if (IsDecimal(name)) {
    event.SetProps("vm_name", "#number#");
  } else {
    event.SetProps("vm_name", name);
  }
}

#if ENABLE_TRACE_PERFETTO
bool AddMemoryPageResourceTraceArgs(int32_t, perfetto::TrackEvent&) {
  return true;
}
#endif

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

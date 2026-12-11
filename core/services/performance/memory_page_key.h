// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SERVICES_PERFORMANCE_MEMORY_PAGE_KEY_H_
#define CORE_SERVICES_PERFORMANCE_MEMORY_PAGE_KEY_H_

#include <cstdint>
#include <string>

namespace lynx {
namespace perfetto {
class TrackEvent;
}  // namespace perfetto
namespace tasm {
namespace report {
struct MoveOnlyEvent;
}  // namespace report
namespace performance {

// Returns the platform-defined fallback key used when host page_id is empty.
std::string NormalizeMemoryPageUrl(const std::string& url);

// Groups nonempty ASCII digit-only names as "#number#" for telemetry.
std::string NormalizeMemoryVMName(const std::string& name);

// Writes the effective VM name to telemetry, grouping ASCII decimal names.
void SetMemoryVMName(report::MoveOnlyEvent& event, const std::string& name,
                     const char* property = "vm_name");

#if ENABLE_TRACE_PERFETTO
// Returns true when every supported resource field has a nonempty value.
bool AddMemoryPageResourceTraceArgs(int32_t id, perfetto::TrackEvent& event);
#endif

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_SERVICES_PERFORMANCE_MEMORY_PAGE_KEY_H_

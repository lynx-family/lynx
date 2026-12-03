// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/performance/memory_page_key.h"

namespace lynx {
namespace tasm {
namespace performance {

std::string NormalizeMemoryPageUrl(const std::string& url) { return url; }

#if ENABLE_TRACE_PERFETTO
bool AddMemoryPageResourceTraceArgs(int32_t, perfetto::TrackEvent&) {
  return true;
}
#endif

}  // namespace performance
}  // namespace tasm
}  // namespace lynx

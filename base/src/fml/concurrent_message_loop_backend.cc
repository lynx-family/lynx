// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "base/include/fml/concurrent_message_loop_backend.h"

#include <atomic>

#include "build/build_config.h"

#if defined(OS_HARMONY) && defined(FML_ENABLE_SYSTEM_CONCURRENT_LOOP_BACKEND)
#include "base/src/fml/platform/harmony/concurrent_loop_backend_ffrt.h"
#endif

namespace lynx {
namespace fml {

namespace {
// Whether loops created from now on use the system backend. It is the
// default where one is compiled in.
std::atomic_bool& SystemBackendEnabled() {
  static std::atomic_bool enabled{true};
  return enabled;
}
}  // namespace

void SetSystemBackendEnabled(bool enabled) {
  SystemBackendEnabled().store(enabled);
}

std::unique_ptr<ConcurrentLoopBackend> CreateConcurrentLoopBackend(
    const std::string& name_prefix, Thread::ThreadPriority priority,
    size_t worker_count) {
#if defined(OS_HARMONY) && defined(FML_ENABLE_SYSTEM_CONCURRENT_LOOP_BACKEND)
  if (SystemBackendEnabled().load()) {
    return std::make_unique<ConcurrentLoopBackendFFRT>(name_prefix, priority,
                                                       worker_count);
  }
#endif
  return nullptr;
}

}  // namespace fml
}  // namespace lynx

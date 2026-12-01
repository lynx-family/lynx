// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_JS_JSI_QUICKJS_QUICKJS_BTS_COVERAGE_H_
#define CORE_RUNTIME_JS_JSI_QUICKJS_QUICKJS_BTS_COVERAGE_H_

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/base/lynx_export.h"

#if ENABLE_INSPECTOR
namespace lynx::runtime::js {
class JSIContext;
class Runtime;

struct QuickjsBtsCoverageScript {
  const char* url;
  const char* source = nullptr;
  size_t size = 0;
  const char* gap = nullptr;
};

// Called on the runtime's JS thread. DevTool owns all recording state.
struct QuickjsBtsCoverageCallbacks {
  using Dump = std::string (*)(JSIContext&, int32_t, size_t);
  int32_t (*record)(Runtime&, const QuickjsBtsCoverageScript&, Dump);
  void (*finish)(const Runtime&);
};

LYNX_EXPORT_FOR_DEVTOOL bool IsQuickjsBtsCoverageSupported();

// Pass a process-lifetime table, or null to disable both callbacks. A null
// record callback allows runtimes to finish during a pending stop.
LYNX_EXPORT_FOR_DEVTOOL void SetQuickjsBtsCoverageCallbacks(
    const QuickjsBtsCoverageCallbacks* callbacks);
const QuickjsBtsCoverageCallbacks* GetQuickjsBtsCoverageCallbacks();
}  // namespace lynx::runtime::js
#endif  // ENABLE_INSPECTOR

#endif  // CORE_RUNTIME_JS_JSI_QUICKJS_QUICKJS_BTS_COVERAGE_H_

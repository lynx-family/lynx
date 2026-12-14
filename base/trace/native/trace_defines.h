// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef BASE_TRACE_NATIVE_TRACE_DEFINES_H_
#define BASE_TRACE_NATIVE_TRACE_DEFINES_H_

static constexpr const char* const LYNX_TRACE_CATEGORY = "lynx";

static constexpr const char* const LYNX_ON_TRACE_BEGIN_NOTIFICATION =
    "lynx_on_trace_begin";

static constexpr const char* const LYNX_ON_MEMORY_TRACE_BEGIN_NOTIFICATION =
    "lynx_on_memory_trace_begin";

static constexpr const char* const LYNX_ON_DEVTOOL_CONNECTED_NOTIFICATION =
    "lynx_on_devtool_connected";

static constexpr const char* const LYNX_TRACE_MEMORY_PLUGIN_GC_NOTIFICATION =
    "lynx_trace_memory_plugin_gc";

#endif  // BASE_TRACE_NATIVE_TRACE_DEFINES_H_

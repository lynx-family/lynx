// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef OLIVER_NODE_LYNX_NATIVE_NODE_TRACE_H_
#define OLIVER_NODE_LYNX_NATIVE_NODE_TRACE_H_

#include <node_api.h>

#include <string>

namespace lynx::node {

napi_value StartNodeTrace(napi_env env, const std::string& file_path);
napi_value StopNodeTrace(napi_env env);
void CleanupNodeTrace(void* env);

}  // namespace lynx::node

#endif  // OLIVER_NODE_LYNX_NATIVE_NODE_TRACE_H_

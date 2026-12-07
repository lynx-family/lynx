// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_framework.h"

namespace lynx::shell {

HostScriptFramework::Executor HostScriptFramework::NewExecutor() {
  using runtime::js::JSExecutor;
  return {new JSExecutor("-1", nullptr, nullptr, true),
          [](JSExecutor* executor) { delete executor; }};
}

}  // namespace lynx::shell

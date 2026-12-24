// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_RESOURCES_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_RESOURCES_H_

#include <string>

#include "core/shell/host_script/runtime/host_script_bridge.h"

namespace lynx::shell {

// Creates a secure, path-validated background-thread resource reader rooted at
// `root` for HostScriptBridge::EnableResources().
HostScriptBridge::ResourceReader CreateHostScriptResourceReader(
    std::string root);
HostScriptBridge::ResourceReader CreateHostScriptResourceReader(
    std::string root, HostScriptBridge::Guard resource_access);

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_RESOURCES_H_

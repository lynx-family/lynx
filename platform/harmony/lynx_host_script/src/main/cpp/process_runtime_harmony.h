// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HOST_SCRIPT_SRC_MAIN_CPP_PROCESS_RUNTIME_HARMONY_H_
#define PLATFORM_HARMONY_LYNX_HOST_SCRIPT_SRC_MAIN_CPP_PROCESS_RUNTIME_HARMONY_H_

namespace lynx {
namespace shell {

// Registers the shared standalone runtime with the engine. commit=false only
// validates the provider.
bool InstallHarmonyHostScriptRuntime(bool commit);

}  // namespace shell
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HOST_SCRIPT_SRC_MAIN_CPP_PROCESS_RUNTIME_HARMONY_H_

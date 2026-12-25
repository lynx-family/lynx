// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_INIT_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_INIT_H_

#include "base/include/log/log_context.h"

namespace lynx {
namespace shell {

// Called during platform environment initialization on the UI thread. Prepares
// fixed process routing without creating JS contexts or bindings until a View
// is created. Repeated calls leave the generation intact.
void PrepareHostScriptRuntime();

// Reuses the native View renderer creation path. Initializes each domain's
// bindings on its owner.
void OnHostScriptViewCreated();

// Track a native engine's View identity from creation to destruction, so
// interception can tell live Views apart. Callable on any thread.
void RegisterHostScriptView(base::LynxEntityId view);
void UnregisterHostScriptView(base::LynxEntityId view);

// The standalone provider shuts down the current script contexts on an
// enabled-to-disabled transition. Direct use without DevTool stays available.
void UpdateHostScriptDebugState(bool enabled);

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_PROCESS_RUNTIME_INIT_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <utility>

#include "devtool/embedder/core/global_devtool_platform_embedder.h"

namespace lynx {
namespace devtool {

void GlobalDevtoolPlatformEmbedder::HandleHSRScript(
    HSRScriptRequest request,
    GlobalDevToolPlatformFacade::HSRScriptCallback callback) {
  (void)request;
  if (callback) {
    std::move(callback)(Json::Value(), "HSR runtime is not connected");
  }
}

void GlobalDevtoolPlatformEmbedder::InitHSRRuntime() {}

void GlobalDevtoolPlatformEmbedder::UpdateHSRDebugState() {}

}  // namespace devtool
}  // namespace lynx

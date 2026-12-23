// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_memory_agent.h"

#include <string>

#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/lynx_global_devtool_mediator.h"

namespace lynx {
namespace devtool {

void InspectorMemoryAgent::CallMethod(
    const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& content) {
  const std::string method = content["method"].asString();
  if (method == "Memory.getAllMemoryUsage") {
    LynxGlobalDevToolMediator::GetInstance().MemoryGetAllMemoryUsage(
        responder, content["params"]);
  } else if (method == "Memory.heapSnapshot") {
    LynxGlobalDevToolMediator::GetInstance().HeapSnapshot(responder,
                                                          content["params"]);
  } else {
    responder->SendError(CDPErrorCode::MethodNotFound,
                         "'" + method + "' wasn't found");
  }
}

}  // namespace devtool
}  // namespace lynx

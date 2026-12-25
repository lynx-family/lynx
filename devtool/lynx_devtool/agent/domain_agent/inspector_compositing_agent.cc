// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#if ENABLE_CLAY_INSPECTOR
#include "devtool/lynx_devtool/agent/domain_agent/inspector_compositing_agent.h"

#include <charconv>
#include <string>

#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"

namespace lynx::devtool {

void InspectorCompositingAgent::CallMethod(
    const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& message) {
  const auto method = message["method"].asString();
  if (method == "Compositing.getFrame") {
    mediator_->QueryCompositing(responder, tasm::CompositingQuery::kFrame);
  } else if (method == "Compositing.captureScene") {
    mediator_->QueryCompositing(responder, tasm::CompositingQuery::kScene);
  } else if (method == "Compositing.replayLayer") {
    const auto& params = message["params"];
    uint64_t id = 0;
    if (params.isObject() && params["layerId"].isString()) {
      const auto text = params["layerId"].asString();
      const auto end = text.data() + text.size();
      const auto parsed = std::from_chars(text.data(), end, id);
      if (parsed.ec == std::errc{} && parsed.ptr == end && id > 0) {
        mediator_->QueryCompositing(responder, tasm::CompositingQuery::kPicture,
                                    id);
        return;
      }
    }
    responder->SendError(CDPErrorCode::InvalidParams,
                         "layerId must be a positive decimal uint64 string");
  } else {
    responder->SendError(CDPErrorCode::MethodNotFound,
                         "'" + method + "' wasn't found");
  }
}

}  // namespace lynx::devtool

#endif  // ENABLE_CLAY_INSPECTOR

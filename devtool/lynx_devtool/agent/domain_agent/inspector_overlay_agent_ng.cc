// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_overlay_agent_ng.h"

#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"

namespace lynx {
namespace devtool {

InspectorOverlayAgentNG::InspectorOverlayAgentNG(
    const std::shared_ptr<LynxDevToolMediator>& devtool_mediator)
    : devtool_mediator_(devtool_mediator) {
  functions_map_["Overlay.highlightNode"] =
      &InspectorOverlayAgentNG::HighlightNode;
  functions_map_["Overlay.hideHighlight"] =
      &InspectorOverlayAgentNG::HideHighlight;
}

void InspectorOverlayAgentNG::HighlightNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->HighlightNode(responder, params);
}

void InspectorOverlayAgentNG::HideHighlight(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->HideHighlight(responder, params);
}

void InspectorOverlayAgentNG::CallMethod(
    const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& message) {
  std::string method = message["method"].asString();
#if ENABLE_CLAY_INSPECTOR
  if (method == "Overlay.disable") {
    devtool_mediator_->SetPaintOverlay(responder, tasm::PaintOverlay::kAll,
                                       false);
    return;
  }
  if (method == "Overlay.setShowDebugBorders") {
    const auto& params = message["params"];
    if (!params.isObject() || !params["show"].isBool()) {
      responder->SendError(CDPErrorCode::InvalidParams, "show must be boolean");
    } else {
      devtool_mediator_->SetPaintOverlay(responder,
                                         tasm::PaintOverlay::kLayerBorders,
                                         params["show"].asBool());
    }
    return;
  }
  if (method == "Overlay.setShowPaintRects") {
    const auto& params = message["params"];
    if (!params.isObject() || !params["result"].isBool()) {
      responder->SendError(CDPErrorCode::InvalidParams,
                           "result must be boolean");
    } else {
      devtool_mediator_->SetPaintOverlay(responder,
                                         tasm::PaintOverlay::kPaintRects,
                                         params["result"].asBool());
    }
    return;
  }
#endif

  auto iter = functions_map_.find(method);
  if (iter == functions_map_.end()) {
    responder->SendError(CDPErrorCode::MethodNotFound,
                         "'" + method + "' wasn't found");
  } else {
    (this->*(iter->second))(responder, message["params"]);
  }
}

}  // namespace devtool
}  // namespace lynx

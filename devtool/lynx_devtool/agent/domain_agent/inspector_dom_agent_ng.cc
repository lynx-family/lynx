// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_dom_agent_ng.h"

#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"

namespace lynx {
namespace devtool {

InspectorDOMAgentNG::InspectorDOMAgentNG(
    const std::shared_ptr<LynxDevToolMediator>& devtool_mediator)
    : devtool_mediator_(devtool_mediator) {
  functions_map_["DOM.enable"] = &InspectorDOMAgentNG::Enable;
  functions_map_["DOM.disable"] = &InspectorDOMAgentNG::Disable;
  functions_map_["DOM.enableDomTree"] = &InspectorDOMAgentNG::EnableDomTree;
  functions_map_["DOM.disableDomTree"] = &InspectorDOMAgentNG::DisableDomTree;
  functions_map_["DOM.getDocument"] = &InspectorDOMAgentNG::GetDocument;
  functions_map_["DOM.describeNode"] = &InspectorDOMAgentNG::DescribeNode;
  functions_map_["DOM.getDocumentWithBoxModel"] =
      &InspectorDOMAgentNG::GetDocumentWithBoxModel;
  functions_map_["DOM.requestChildNodes"] =
      &InspectorDOMAgentNG::RequestChildNodes;
  functions_map_["DOM.getBoxModel"] = &InspectorDOMAgentNG::GetBoxModel;
  functions_map_["DOM.setAttributesAsText"] =
      &InspectorDOMAgentNG::SetAttributesAsText;
  functions_map_["DOM.markUndoableState"] =
      &InspectorDOMAgentNG::MarkUndoableState;
  functions_map_["DOM.getNodeForLocation"] =
      &InspectorDOMAgentNG::GetNodeForLocation;
  functions_map_["DOM.pushNodesByBackendIdsToFrontend"] =
      &InspectorDOMAgentNG::PushNodesByBackendIdsToFrontend;
  functions_map_["DOM.removeNode"] = &InspectorDOMAgentNG::RemoveNode;
  functions_map_["DOM.moveTo"] = &InspectorDOMAgentNG::MoveTo;
  functions_map_["DOM.copyTo"] = &InspectorDOMAgentNG::CopyTo;
  functions_map_["DOM.getOuterHTML"] = &InspectorDOMAgentNG::GetOuterHTML;
  functions_map_["DOM.setOuterHTML"] = &InspectorDOMAgentNG::SetOuterHTML;
  functions_map_["DOM.setInspectedNode"] =
      &InspectorDOMAgentNG::SetInspectedNode;
  functions_map_["DOM.querySelector"] = &InspectorDOMAgentNG::QuerySelector;
  functions_map_["DOM.querySelectorAll"] =
      &InspectorDOMAgentNG::QuerySelectorAll;
  functions_map_["DOM.innerText"] = &InspectorDOMAgentNG::InnerText;
  functions_map_["DOM.getAttributes"] = &InspectorDOMAgentNG::GetAttributes;
  functions_map_["DOM.performSearch"] = &InspectorDOMAgentNG::PerformSearch;
  functions_map_["DOM.getSearchResults"] =
      &InspectorDOMAgentNG::GetSearchResults;
  functions_map_["DOM.discardSearchResults"] =
      &InspectorDOMAgentNG::DiscardSearchResults;
  functions_map_["DOM.scrollIntoViewIfNeeded"] =
      &InspectorDOMAgentNG::ScrollIntoViewIfNeeded;
  functions_map_["DOM.focus"] = &InspectorDOMAgentNG::Focus;
  functions_map_["DOM.getOriginalNodeIndex"] =
      &InspectorDOMAgentNG::GetOriginalNodeIndex;
  functions_map_["DOM.getOriginalNodeSourceInfo"] =
      &InspectorDOMAgentNG::GetOriginalNodeSourceInfo;
}

InspectorDOMAgentNG::~InspectorDOMAgentNG() = default;

void InspectorDOMAgentNG::QuerySelector(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->QuerySelector(responder, params);
}

void InspectorDOMAgentNG::GetAttributes(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetAttributes(responder, params);
}

void InspectorDOMAgentNG::InnerText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->InnerText(responder, params);
}

void InspectorDOMAgentNG::QuerySelectorAll(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->QuerySelectorAll(responder, params);
}

void InspectorDOMAgentNG::Enable(const std::shared_ptr<CDPResponder>& responder,
                                 const Json::Value& params) {
  devtool_mediator_->DOM_Enable(responder, params);
}

void InspectorDOMAgentNG::Disable(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DOM_Disable(responder, params);
}

void InspectorDOMAgentNG::EnableDomTree(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DOMEnableDomTree(responder, params);
}

void InspectorDOMAgentNG::DisableDomTree(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DOMDisableDomTree(responder, params);
}

void InspectorDOMAgentNG::GetDocument(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetDocument(responder, params);
}

void InspectorDOMAgentNG::DescribeNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DescribeNode(responder, params);
}

void InspectorDOMAgentNG::GetDocumentWithBoxModel(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetDocumentWithBoxModel(responder, params);
}

void InspectorDOMAgentNG::RequestChildNodes(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->RequestChildNodes(responder, params);
}

void InspectorDOMAgentNG::GetBoxModel(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DOM_GetBoxModel(responder, params);
}

void InspectorDOMAgentNG::SetAttributesAsText(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->SetAttributesAsText(responder, params);
}

void InspectorDOMAgentNG::MarkUndoableState(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->MarkUndoableState(responder, params);
}

void InspectorDOMAgentNG::GetNodeForLocation(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetNodeForLocation(responder, params);
}

void InspectorDOMAgentNG::PushNodesByBackendIdsToFrontend(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->PushNodesByBackendIdsToFrontend(responder, params);
}

void InspectorDOMAgentNG::RemoveNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->RemoveNode(responder, params);
}

void InspectorDOMAgentNG::MoveTo(const std::shared_ptr<CDPResponder>& responder,
                                 const Json::Value& params) {
  devtool_mediator_->MoveTo(responder, params);
}

void InspectorDOMAgentNG::CopyTo(const std::shared_ptr<CDPResponder>& responder,
                                 const Json::Value& params) {
  devtool_mediator_->CopyTo(responder, params);
}

void InspectorDOMAgentNG::GetOuterHTML(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetOuterHTML(responder, params);
}

void InspectorDOMAgentNG::SetOuterHTML(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->SetOuterHTML(responder, params);
}

void InspectorDOMAgentNG::SetInspectedNode(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->SetInspectedNode(responder, params);
}

void InspectorDOMAgentNG::PerformSearch(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->PerformSearch(responder, params);
}

void InspectorDOMAgentNG::GetSearchResults(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetSearchResults(responder, params);
}

void InspectorDOMAgentNG::DiscardSearchResults(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->DiscardSearchResults(responder, params);
}

void InspectorDOMAgentNG::ScrollIntoViewIfNeeded(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->ScrollIntoViewIfNeeded(responder, params);
}

void InspectorDOMAgentNG::Focus(const std::shared_ptr<CDPResponder>& responder,
                                const Json::Value& params) {
  devtool_mediator_->DOM_Focus(responder, params);
}

void InspectorDOMAgentNG::GetOriginalNodeIndex(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetOriginalNodeIndex(responder, params);
}

void InspectorDOMAgentNG::GetOriginalNodeSourceInfo(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  devtool_mediator_->GetOriginalNodeSourceInfo(responder, params);
}

void InspectorDOMAgentNG::CallMethod(
    const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& message) {
  std::string method = message["method"].asString();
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

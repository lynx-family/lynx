// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_DOMAIN_AGENT_INSPECTOR_DOM_AGENT_NG_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_DOMAIN_AGENT_INSPECTOR_DOM_AGENT_NG_H_

#include <map>
#include <memory>
#include <string>

#include "devtool/base_devtool/native/public/cdp_domain_agent_base.h"
#include "devtool/lynx_devtool/agent/agent_defines.h"

namespace lynx {
namespace devtool {

class LynxDevToolMediator;

class InspectorDOMAgentNG : public CDPDomainAgentBase {
 public:
  explicit InspectorDOMAgentNG(
      const std::shared_ptr<LynxDevToolMediator>& devtool_mediator);
  ~InspectorDOMAgentNG() override;
  void CallMethod(const std::shared_ptr<CDPResponder>& responder,
                  const Json::Value& message) override;

 private:
  using DOMAgentMethod = void (InspectorDOMAgentNG::*)(
      const std::shared_ptr<CDPResponder>& responder,
      const Json::Value& params);

  DECLARE_DEVTOOL_CDP_METHOD(Enable);
  DECLARE_DEVTOOL_CDP_METHOD(Disable);
  DECLARE_DEVTOOL_CDP_METHOD(EnableDomTree);
  DECLARE_DEVTOOL_CDP_METHOD(DisableDomTree);
  DECLARE_DEVTOOL_CDP_METHOD(GetDocument);
  DECLARE_DEVTOOL_CDP_METHOD(DescribeNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetDocumentWithBoxModel);
  DECLARE_DEVTOOL_CDP_METHOD(RequestChildNodes);
  DECLARE_DEVTOOL_CDP_METHOD(GetBoxModel);
  DECLARE_DEVTOOL_CDP_METHOD(SetAttributesAsText);
  DECLARE_DEVTOOL_CDP_METHOD(MarkUndoableState);
  DECLARE_DEVTOOL_CDP_METHOD(GetNodeForLocation);
  DECLARE_DEVTOOL_CDP_METHOD(PushNodesByBackendIdsToFrontend);
  DECLARE_DEVTOOL_CDP_METHOD(RemoveNode);
  DECLARE_DEVTOOL_CDP_METHOD(CopyTo);
  DECLARE_DEVTOOL_CDP_METHOD(MoveTo);
  DECLARE_DEVTOOL_CDP_METHOD(GetOuterHTML);
  DECLARE_DEVTOOL_CDP_METHOD(SetOuterHTML);
  DECLARE_DEVTOOL_CDP_METHOD(SetInspectedNode);
  DECLARE_DEVTOOL_CDP_METHOD(QuerySelector);
  DECLARE_DEVTOOL_CDP_METHOD(QuerySelectorAll);
  DECLARE_DEVTOOL_CDP_METHOD(InnerText);
  DECLARE_DEVTOOL_CDP_METHOD(GetAttributes);
  DECLARE_DEVTOOL_CDP_METHOD(PerformSearch);
  DECLARE_DEVTOOL_CDP_METHOD(GetSearchResults);
  DECLARE_DEVTOOL_CDP_METHOD(DiscardSearchResults);
  DECLARE_DEVTOOL_CDP_METHOD(ScrollIntoViewIfNeeded);
  DECLARE_DEVTOOL_CDP_METHOD(Focus);
  DECLARE_DEVTOOL_CDP_METHOD(GetOriginalNodeIndex);
  DECLARE_DEVTOOL_CDP_METHOD(GetOriginalNodeSourceInfo);

  std::map<std::string, DOMAgentMethod> functions_map_;
  const std::shared_ptr<LynxDevToolMediator> devtool_mediator_;
};
}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_DOMAIN_AGENT_INSPECTOR_DOM_AGENT_NG_H_

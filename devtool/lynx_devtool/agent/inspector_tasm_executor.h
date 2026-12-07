// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_TASM_EXECUTOR_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_TASM_EXECUTOR_H_
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/inspector/style_sheet.h"
#include "core/renderer/template_assembler.h"
#include "devtool/base_devtool/native/public/devtool_status.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "devtool/lynx_devtool/agent/agent_defines.h"
#include "devtool/lynx_devtool/agent/devtool_platform_facade.h"
#include "devtool/lynx_devtool/agent/inspector_animation_controller.h"
#include "devtool/lynx_devtool/shared_data/white_board_inspector_tasm_delegate.h"
#include "third_party/jsoncpp/include/json/json.h"

namespace lynx {
namespace lepus {
class Value;
}  // namespace lepus

namespace tasm {
class Element;
class LayoutNode;
enum CSSPropertyID : int32_t;
}  // namespace tasm

namespace animation {
class Animation;
}  // namespace animation
}  // namespace lynx

namespace lynx {
namespace devtool {

class CDPResponder;
class LynxDevToolMediator;

class InspectorTasmExecutor
    : public std::enable_shared_from_this<InspectorTasmExecutor> {
 public:
  InspectorTasmExecutor(
      const std::shared_ptr<LynxDevToolMediator>& devtool_mediator,
      int view_id);
  InspectorTasmExecutor(
      const std::shared_ptr<LynxDevToolMediator>& devtool_mediator,
      tasm::TemplateAssembler* tasm, int view_id);

  void SetDevToolPlatformFacade(
      const std::shared_ptr<DevToolPlatformFacade>& devtool_platform_facade);

  const std::shared_ptr<WhiteBoardInspectorTasmDelegate>&
  GetWhiteBoardInspectorDelegate();

 public:
  // event
  enum class DomCdpEvent {
    DOCUMENT_UPDATED,
    CHILD_NODE_REMOVED,
    ATTRIBUTE_MODIFIED,
    ATTRIBUTE_REMOVED
  };
  enum class CssCdpEvent {
    STYLE_SHEET_ADDED,
    STYLE_SHEET_REMOVED,
    STYLE_SHEET_CHANGED,
    MEDIA_QUERY_RESULT_CHANGED
  };
  void SendDOMEventMsg(const DomCdpEvent& event_name, int nodeId,
                       const std::string& name, int parentNodeId);
  void SendCSSEventMsg(const CssCdpEvent& event_name,
                       const std::string& style_sheet_id,
                       lynx::tasm::Element* ptr);

 public:
  void OnDocumentUpdated();
  void OnElementNodeAdded(lynx::tasm::Element* ptr);
  void OnElementNodeRemoved(lynx::tasm::Element* ptr);
  void OnCharacterDataModified(lynx::tasm::Element* ptr);
  void OnElementDataModelSet(lynx::tasm::Element* ptr);
  void OnElementManagerWillDestroy();
  void OnSetNativeProps(lynx::tasm::Element* ptr, const std::string& name,
                        const std::string& value, bool is_style);
  void OnAddInlineStyle(int32_t backend_node_id,
                        lynx::tasm::CSSPropertyID property_id,
                        const lynx::lepus::Value& value);
  void OnFiberFlushElementTree();
  void OnCSSStyleSheetAdded(lynx::tasm::Element* ptr);
  void OnCSSMediaQueryResultChanged();

 public:
  // Animation domain (CDP Animation). Observer-driven lifecycle callbacks and
  // CDP request handlers; all run on the TASM thread (the animations' thread).
  void OnAnimationCreated(int64_t id,
                          std::weak_ptr<animation::Animation>&& animation);
  void OnAnimationStarted(const Json::Value& snapshot);
  void OnAnimationUpdated(const Json::Value& snapshot);
  void OnAnimationCanceled(int64_t id);

  DECLARE_DEVTOOL_CDP_METHOD(AnimationEnable);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationDisable);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationGetCurrentTime);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationSeekAnimations);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationSetPaused);
  DECLARE_DEVTOOL_CDP_METHOD(AnimationReleaseAnimations);

 public:
  void SendWhiteBoardEvent(const Json::Value& msg);
  // These functions preserve domain state when reload replaces the TASM
  // executor while the CDP session remains attached.
  bool IsWhiteBoardEnabled();
  void SetWhiteBoardEnabled(bool enable);
  bool IsGlobalPropsEnabled() const;
  void SetGlobalPropsEnabled(bool enable);
  uint64_t GetLastGlobalPropsTimestamp() const;
  void SetLastGlobalPropsTimestamp(uint64_t timestamp);
  bool IsAnimationEnabled() const { return animation_controller_->enabled(); }
  void SetAnimationEnabled(bool enable) {
    animation_controller_->set_enabled(enable);
  }

 public:
  // dom related
  void DiffID(lynx::tasm::Element* ptr);
  void DiffAttr(lynx::tasm::Element* ptr);
  void DiffClass(lynx::tasm::Element* ptr);
  void DiffStyle(lynx::tasm::Element* ptr);

 public:
  // dom domain
  DECLARE_DEVTOOL_CDP_METHOD(QuerySelector);
  DECLARE_DEVTOOL_CDP_METHOD(GetAttributes);
  DECLARE_DEVTOOL_CDP_METHOD(InnerText);
  DECLARE_DEVTOOL_CDP_METHOD(QuerySelectorAll);
  DECLARE_DEVTOOL_CDP_METHOD(DOM_Enable);
  DECLARE_DEVTOOL_CDP_METHOD(DOM_Disable);
  DECLARE_DEVTOOL_CDP_METHOD(GetDocument);
  DECLARE_DEVTOOL_CDP_METHOD(DescribeNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetDocumentWithBoxModel);
  DECLARE_DEVTOOL_CDP_METHOD(RequestChildNodes);
  DECLARE_DEVTOOL_CDP_METHOD(DOM_GetBoxModel);
  DECLARE_DEVTOOL_CDP_METHOD(DOMEnableDomTree);
  DECLARE_DEVTOOL_CDP_METHOD(DOMDisableDomTree);
  DECLARE_DEVTOOL_CDP_METHOD(SetAttributesAsText);
  DECLARE_DEVTOOL_CDP_METHOD(MarkUndoableState);
  DECLARE_DEVTOOL_CDP_METHOD(PushNodesByBackendIdsToFrontend);
  DECLARE_DEVTOOL_CDP_METHOD(RemoveNode);
  DECLARE_DEVTOOL_CDP_METHOD(MoveTo);
  DECLARE_DEVTOOL_CDP_METHOD(CopyTo);
  DECLARE_DEVTOOL_CDP_METHOD(GetOuterHTML);
  DECLARE_DEVTOOL_CDP_METHOD(SetOuterHTML);
  DECLARE_DEVTOOL_CDP_METHOD(SetInspectedNode);
  DECLARE_DEVTOOL_CDP_METHOD(PerformSearch);
  DECLARE_DEVTOOL_CDP_METHOD(GetSearchResults);
  DECLARE_DEVTOOL_CDP_METHOD(DiscardSearchResults);
  DECLARE_DEVTOOL_CDP_METHOD(GetOriginalNodeIndex);
  DECLARE_DEVTOOL_CDP_METHOD(GetOriginalNodeSourceInfo);
  DECLARE_DEVTOOL_CDP_METHOD(DOM_Focus);

  // css domain
  DECLARE_DEVTOOL_CDP_METHOD(CSS_Enable);
  DECLARE_DEVTOOL_CDP_METHOD(CSS_Disable);
  DECLARE_DEVTOOL_CDP_METHOD(GetMatchedStylesForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetLayersForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetComputedStyleForNode);
  DECLARE_DEVTOOL_CDP_METHOD(GetInlineStylesForNode);
  DECLARE_DEVTOOL_CDP_METHOD(SetStyleTexts);
  DECLARE_DEVTOOL_CDP_METHOD(GetStyleSheetText);
  DECLARE_DEVTOOL_CDP_METHOD(GetBackgroundColors);
  DECLARE_DEVTOOL_CDP_METHOD(SetStyleSheetText);
  DECLARE_DEVTOOL_CDP_METHOD(CreateStyleSheet);
  DECLARE_DEVTOOL_CDP_METHOD(AddRule);
  DECLARE_DEVTOOL_CDP_METHOD(StartRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(UpdateRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(StopRuleUsageTracking);
  DECLARE_DEVTOOL_CDP_METHOD(GetMediaQueries);
  DECLARE_DEVTOOL_CDP_METHOD(SetMediaText);
  DECLARE_DEVTOOL_CDP_METHOD(SetSupportsText);

  // overlay
  DECLARE_DEVTOOL_CDP_METHOD(HighlightNode);
  DECLARE_DEVTOOL_CDP_METHOD(HideHighlight);

  // layer tree
  DECLARE_DEVTOOL_CDP_METHOD(LayerTreeEnable);
  DECLARE_DEVTOOL_CDP_METHOD(LayerTreeDisable);
  DECLARE_DEVTOOL_CDP_METHOD(CompositingReasons);

  // page domain
  DECLARE_DEVTOOL_CDP_METHOD(PageGetResourceContent);

  // Lynx domain
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetProperties);
  DECLARE_DEVTOOL_CDP_METHOD(LynxInvokeUIMethod);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetData);
  DECLARE_DEVTOOL_CDP_METHOD(LynxGetComponentId);

  // template domain
  DECLARE_DEVTOOL_CDP_METHOD(TemplateGetTemplateApiInfo);

  // DOM ScrollIntoViewIfNeeded
  DECLARE_DEVTOOL_CDP_METHOD(ScrollIntoViewIfNeeded);

  // GlobalProps domain
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsEnable);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsDisable);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsGet);
  DECLARE_DEVTOOL_CDP_METHOD(GlobalPropsReplace);
  void GlobalPropsChanged();

  // WhiteBoard domain
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardEnable);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardDisable);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardSetSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardGetSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardRemoveSharedData);
  DECLARE_DEVTOOL_CDP_METHOD(WhiteBoardClear);

 public:
  // layout domain event
  void SendLayerTreeDidChangeEvent();
  void SendLayerPaintedEvent();

  Json::Value GetLayerContentFromElement(lynx::tasm::Element* element);

  bool BuildBoxModelQuery(tasm::Element* element,
                          InspectorBoxModelQuery& query);

 public:
  lynx::tasm::Element* GetElementById(int node_id);
  lynx::tasm::Element* GetElementRoot();
  Json::Value GetUsageItem(const std::string& stylesheet_id,
                           const std::string& content,
                           const std::string& selector);
  void CollectDomTreeCssUsage(Json::Value& rule_usage_array,
                              const std::string& stylesheet_id,
                              const std::string& content);
  void SendLayoutTree();
  void FlushLayoutTreeForReplayEnd(std::function<void()> callback);
  Json::Value GetDocumentBodyFromNodeWithBoxModel(
      tasm::Element* ptr, std::vector<InspectorBoxModelQuery>& queries,
      std::vector<std::vector<Json::ArrayIndex>>& box_model_paths,
      const std::vector<Json::ArrayIndex>& node_path);
  void RestoreOriginNodeInlineStyle();
  const std::map<DevToolFunction, std::function<void(const lynx::base::any&)>>&
  GetFunctionForElementMap();

 private:
  void SetDomTreeEnabled(const std::shared_ptr<CDPResponder>& responder,
                         const Json::Value& params, bool enabled);
  void SendDOMTreeResult(const std::shared_ptr<CDPResponder>& responder,
                         Json::Value result, const char* tag, const char* key);

  void PostClearAnimations();

  void SendLayoutTreeWithCallback(std::function<void()> callback);

  bool dom_use_compression_;
  int dom_compression_threshold_;
  bool dom_enabled_{false};
  int origin_node_id_ = 0;

  bool rule_usage_tracking_ = false;
  bool layer_tree_enabled_ = false;
  bool global_props_enabled_ = false;
  uint64_t last_global_props_timestamp_ms_ = 0;
  lynx::tasm::Element* element_root_;

  // In DevTool, tasm is a raw pointer reference. It can only be accessed on the
  // tasm thread, and its alive state needs to be ensured.
  tasm::TemplateAssembler* tasm_;
  std::unordered_map<int32_t, lynx::tasm::LayoutNode*> layout_nodes_;
  std::weak_ptr<LynxDevToolMediator> devtool_mediator_wp_;
  std::unordered_map<std::string, std::vector<int>> search_results_;
  lynx::devtool::InspectorStyleSheet origin_inline_style_;
  std::shared_ptr<DevToolPlatformFacade> devtool_platform_facade_;

  std::set<std::string> css_used_selector_;

  std::map<std::pair<int32_t, lynx::tasm::CSSPropertyID>,
           std::optional<std::string>>
      pending_inline_style_updates_;

  std::unique_ptr<InspectorAnimationController> animation_controller_;

  int view_id_;
  std::shared_ptr<WhiteBoardInspectorTasmDelegate>
      white_board_inspector_delegate_;
};

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_INSPECTOR_TASM_EXECUTOR_H_

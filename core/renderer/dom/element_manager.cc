// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/element_manager.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "base/include/auto_reset.h"
#include "base/include/debug/lynx_assert.h"
#include "base/include/log/logging.h"
#include "base/include/vector.h"
#include "base/trace/native/trace_event.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/event/touch_event.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/css_color.h"
#include "core/renderer/css/css_selector_constants.h"
#include "core/renderer/css/dynamic_css_styles_manager.h"
#include "core/renderer/css/ng/style/cascade_layer_map.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/parser/length_handler.h"
#include "core/renderer/dom/element_layout_node_manager.h"
#include "core/renderer/dom/element_manager_delegate.h"
#include "core/renderer/dom/element_vsync_proxy.h"
#include "core/renderer/dom/fiber/component_element.h"
#include "core/renderer/dom/fiber/element_template_instance.h"
#include "core/renderer/dom/fiber/frame_element.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/list_element.h"
#include "core/renderer/dom/fiber/list_element_template_instance.h"
#include "core/renderer/dom/fiber/modifier_element.h"
#include "core/renderer/dom/fiber/none_element.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/vdom/radon/radon_list_base.h"
#include "core/renderer/events/touch_event_handler.h"
#include "core/renderer/lynx_env_config.h"
#include "core/renderer/pipeline/pipeline_context.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/ui_wrapper/painting/catalyzer.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/painting_context.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/services/recorder/recorder_controller.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/shell/layout_mediator.h"
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx {
namespace tasm {
namespace {

// Rule sets visited while collecting layer trees. The set is small (intrinsic
// + deps + adopted fragments), so a linear flat set with inline storage avoids
// per-collect heap allocation.
using VisitedRuleSets = base::InlineLinearFlatSet<const css::RuleSet *, 8>;

// Merges every reachable fragment's layer tree into |map|, creating |map|
// lazily on the first fragment that declares an @layer.
void CollectLayerTreesFromRuleSet(const css::RuleSet *rule_set,
                                  VisitedRuleSets &visited,
                                  std::shared_ptr<css::CascadeLayerMap> &map) {
  if (!rule_set || !visited.insert(rule_set).second) {
    // Dedup shared deps: merging a fragment twice would duplicate its anonymous
    // layers (each merge makes a new node) and skew layer order.
    return;
  }
  for (const auto *dep : rule_set->deps()) {
    CollectLayerTreesFromRuleSet(dep, visited, map);
  }
  if (auto *fragment = rule_set->fragment()) {
    if (fragment->root_layer()) {
      if (!map) {
        map = std::make_shared<css::CascadeLayerMap>();
      }
      map->MergeLayerTree(fragment->root_layer());
    }
  }
}

void PostTaskBatchToConcurrentLoop(
    const std::shared_ptr<base::Vector<base::closure>> &batch) {
  if (batch == nullptr || batch->empty()) {
    return;
  }
  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [batch]() {
        for (const auto &task : *batch) {
          if (task != nullptr) {
            task();
          }
        }
      },
      base::ConcurrentTaskType::HIGH_PRIORITY);
}

void CollectElementContainerForReplay(
    ElementContainer *container, ElementContainer *ui_parent, int &ui_index,
    std::vector<InitialLynxUITreeNodeForReplay> &nodes) {
  if (container == nullptr || container->element() == nullptr) {
    return;
  }

  Element *element = container->element();
  bool is_layout_only = element->IsLayoutOnly();
  ElementContainer *next_ui_parent = ui_parent;
  int child_ui_index = 0;
  if (!is_layout_only) {
    InitialLynxUITreeNodeForReplay node;
    node.id = element->impl_id();
    node.tag = element->GetPlatformNodeTag().str();
    node.painting_data = element->GetPropBundleForRecording();
    const auto layout = container->CalculateCurrentPlatformLayout();
    if (ui_parent != nullptr) {
      node.has_parent = true;
      node.parent = ui_parent->element()->impl_id();
      node.index = ui_index;
      ++ui_index;
    }
    node.x = layout.left;
    node.y = layout.top;
    node.width = element->width();
    node.height = element->height();
    node.paddings = element->paddings();
    node.margins = element->margins();
    node.borders = element->borders();
    node.has_sticky = element->is_sticky();
    if (node.has_sticky && element->sticky_positions().has_value()) {
      const auto &sticky_positions = *element->sticky_positions();
      node.sticky = {sticky_positions[0], sticky_positions[1],
                     sticky_positions[2], sticky_positions[3]};
    }
    node.max_height = element->max_height();
    nodes.emplace_back(std::move(node));
    next_ui_parent = container;
  }

  int &next_ui_index = is_layout_only ? ui_index : child_ui_index;
  for (auto *child : container->children()) {
    CollectElementContainerForReplay(child, next_ui_parent, next_ui_index,
                                     nodes);
  }
}

}  // namespace
#pragma mark ElementManager

ExternalMemorySnapshot NodeManager::GetExternalMemorySnapshot() const {
  ExternalMemorySnapshot snapshot;
  if (node_map_.empty()) {
    return snapshot;
  }

  int64_t element_memory_size = 0;
  int64_t live_element_count = 0;
  int64_t detached_count = 0;
  for (const auto &entry : node_map_) {
    const auto *element = entry.second;
    if (element != nullptr) {
      ++live_element_count;
      if (element->IsDetached()) {
        ++detached_count;
      }
      if (element_memory_size == 0) {
        element_memory_size = element->GetMemoryUsage();
      }
    }
  }

  if (element_memory_size == 0) {
    return snapshot;
  }

  snapshot.total_size = live_element_count * element_memory_size;
  snapshot.garbage_size = detached_count * element_memory_size;
  return snapshot;
}

event::TouchEventState *ElementManager::GetTouchEventState() {
  if (!touch_event_state_) {
    touch_event_state_ = std::make_unique<event::TouchEventState>();
  }
  return touch_event_state_.get();
}

ElementManager::ElementManager(
    std::unique_ptr<PaintingCtxPlatformImpl> platform_painting_context,
    Delegate *delegate, const LynxEnvConfig &lynx_env_config,
    const PageOptions &page_options, int32_t instance_id,
    const std::shared_ptr<base::VSyncMonitor> &vsync_monitor,
    std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl> platform_layout_context)
    : node_manager_(new NodeManager),
      component_manager_(new ComponentManager),
      catalyzer_(
          std::make_unique<Catalyzer>(std::make_unique<PaintingContext>(
                                          std::move(platform_painting_context)),
                                      instance_id)),
      instance_id_(instance_id),
      settings_enable_use_mapbuffer_for_ui_op_(
          LynxEnv::GetInstance().EnableUseMapBufferForUIProps()),
      lynx_env_config_(lynx_env_config),
      page_options_(page_options),
      delegate_(delegate),
      vsync_monitor_(vsync_monitor),
      platform_layout_context_(std::move(platform_layout_context)),
      platform_computed_css_(std::make_unique<starlight::ComputedCSSStyle>(
          lynx_env_config.LayoutsUnitPerPx(),
          lynx_env_config.PhysicalPixelsPerLayoutUnit())) {
  dom_tree_enabled_ = lynx::tasm::LynxEnv::GetInstance().IsDomTreeEnabled(
      page_options.GetDebuggable());
  platform_computed_css_->SetCSSParserConfigs(GetCSSParserConfigs());
  task_runner_ = std::make_shared<tasm::TasmWorkerTaskRunner>();
  enable_new_animator_fiber_ = LynxEnv::GetInstance().EnableNewAnimatorFiber();
  enable_pause_element_vsync_in_background_ = LynxEnv::GetInstance().GetBoolEnv(
      LynxEnv::Key::ENABLE_PAUSE_ELEMENT_VSYNC_IN_BACKGROUND, false);
  // Capture the routing policy once per page. Settings updates must not switch
  // execution backends for animations that are already running. When disabled,
  // the existing New Animator configuration continues to select the executor.
  supports_platform_animation_routing_ =
      LynxEnv::GetInstance().GetBoolEnv(LynxEnv::Key::ENABLE_ANIMATION_ROUTING,
                                        false) &&
      painting_context()->GetPlatformAnimationCapabilities().backend !=
          gfx::AnimationBackendType::kNone;
  enable_new_animator_radon_ = false;
  // TODO(songshourui.null): The following temporary configs are being
  // introduced with the responsive bugfix to avoid breaks. These configs will
  // be removed after verifying the bugfix online.
  fix_new_animator_flush_bug_ = LynxEnv::GetInstance().GetBoolEnv(
      LynxEnv::Key::FIX_NEW_ANIMATOR_FLUSH_BUG, true);
  fix_list_callback_leak_flag_ = LynxEnv::GetInstance().GetBoolEnv(
      LynxEnv::Key::FIX_LIST_CALLBACK_LEAK_BUG, false);
  enable_fiber_element_memory_reporter_ =
      LynxEnv::GetInstance().EnableFiberElementMemoryReport();
  painting_context()->SetEnableExternalMemoryReport(
      enable_fiber_element_memory_reporter_);
  fix_radon_inline_convert_bug_ =
      LynxEnv::GetInstance().FixRadonInlineConvertBug();
  fix_dynamic_update_transition_consume_bug_ =
      LynxEnv::GetInstance().FixDynamicUpdateTransitionConsumeBug();
  fix_filter_dynamic_update_bug_ =
      LynxEnv::GetInstance().FixFilterDynamicUpdateBug();
  fix_fiber_dynamic_update_transition_consume_bug_ =
      LynxEnv::GetInstance().FixFiberDynamicUpdateTransitionConsumeBug();
  fix_new_fixed_removal_bug_ = LynxEnv::GetInstance().FixNewFixedRemovalBug();
  fix_old_fixed_insert_self_use_render_parent_ =
      LynxEnv::GetInstance().FixOldFixedInsertSelfUseRenderParent();
  disable_list_callback_if_detached_ =
      LynxEnv::GetInstance().DisableListCallbackIfDetached();
  if (platform_layout_context_) {
    layout_node_manager_ = std::make_unique<ElementLayoutNodeManager>(*this);
    platform_layout_context_->SetLayoutNodeManager(layout_node_manager_.get());
  }
}

static bool EnableElementStatistic() {
  // cache the setting.
  static bool enable = tasm::LynxEnv::GetInstance().GetBoolEnv(
      tasm::LynxEnv::Key::ENABLE_ELEMENT_STATISTIC, true);
  return enable;
}

ElementManager::~ElementManager() {
  StopAnimationVsync();
  ReportElementStatistic();
  WillDestroy();
  if (platform_layout_context_) {
    platform_layout_context_->Destroy();
  }
}

void ElementManager::SetLogContext(const base::LogContext &log_context) {
  log_context_ = log_context;
  catalyzer_->SetLogContext(log_context);
}

bool ElementManager::AttachShadowRoot(Element *host) {
  // A control-flow block splices its children into its parent; it has no
  // element subtree of its own to use as a CSS scope.
  if (!host || host->element_manager() != this || !host->data_model() ||
      host->is_block() || host->HasShadowRoot()) {
    return false;
  }
  if (CSSFragmentParsingOnTASMWorkerMTSRender()) {
    GetTasmWorkerTaskRunner()->WaitForCompletion();
  }
  host->shadow_root_ = std::make_unique<StyleSheetScope>(this, host);
  host->ForEachStyleScopeDescendant(
      [host](Element *child) { child->SetStyleScopeHost(host); });
  return true;
}

static bool HasHostRules(const fml::RefPtr<SharedCSSFragmentWrapper> &sheet) {
  return sheet && sheet->fragment_ &&
         (sheet->fragment_->GetFeatureFlags() & css::RuleSet::kHasHostRules);
}

void ElementManager::AdoptStyleSheet(
    fml::RefPtr<SharedCSSFragmentWrapper> sheet, Element *host) {
  if (!IsStyleSheetTarget(host)) return;
  base::LinearFlatSet<base::String> changed_keyframes;
  auto &scope = GetStyleSheetScope(host);
  if (CSSFragmentParsingOnTASMWorkerMTSRender()) {
    GetTasmWorkerTaskRunner()->WaitForCompletion();
  }
  const bool host_rules_changed = host && HasHostRules(sheet);
  {
    std::unique_lock<std::shared_mutex> lock(scope.mutex_);
    if (sheet && sheet->fragment_) {
      scope.feature_flags_.fetch_or(sheet->fragment_->GetFeatureFlags(),
                                    std::memory_order_release);
      if (sheet->fragment_->HasTouchPseudoToken())
        UpdateTouchPseudoStatus(true);
      for (const auto &entry : sheet->fragment_->GetKeyframesRuleMap()) {
        changed_keyframes.insert(entry.first);
      }
    }
    scope.sheets_.push_back(std::move(sheet));
    scope.cascade_layer_map_cache_.clear();
  }
  InvalidateStyleSheetScope(host, changed_keyframes, host_rules_changed);
}

std::shared_ptr<const css::CascadeLayerMap> ElementManager::GetCascadeLayerMap(
    CSSFragment *intrinsic_style_sheet, const Element *host) {
  auto &scope = GetStyleSheetScope(host);
  {
    std::shared_lock<std::shared_mutex> lock(scope.mutex_);
    auto it = scope.cascade_layer_map_cache_.find(intrinsic_style_sheet);
    if (it != scope.cascade_layer_map_cache_.end()) {
      return it->second;
    }
  }

  // A cache miss upgrades to the exclusive lock. Recheck after the upgrade
  // because another reader may have built the same map first.
  std::unique_lock<std::shared_mutex> lock(scope.mutex_);
  auto it = scope.cascade_layer_map_cache_.find(intrinsic_style_sheet);
  if (it != scope.cascade_layer_map_cache_.end()) {
    return it->second;
  }

  std::shared_ptr<css::CascadeLayerMap> map;
  VisitedRuleSets visited;
  const auto collect_if_css_rule = [&visited, &map](CSSFragment *fragment) {
    if (fragment && fragment->enable_css_rule()) {
      CollectLayerTreesFromRuleSet(fragment->rule_set(), visited, map);
    }
  };
  collect_if_css_rule(intrinsic_style_sheet);
  for (const auto &wrapper : scope.sheets_) {
    if (wrapper) {
      collect_if_css_rule(wrapper->fragment_.get());
    }
  }
  if (map) {
    map->ComputeLayerOrder();
  }
  return scope.cascade_layer_map_cache_
      .emplace(intrinsic_style_sheet, std::move(map))
      .first->second;
}

void ElementManager::InvalidateCascadeLayerMapCache() {
  // Only the document has intrinsic stylesheets.
  std::unique_lock<std::shared_mutex> lock(document_style_scope_.mutex_);
  document_style_scope_.cascade_layer_map_cache_.clear();
}

bool ElementManager::RemoveStyleSheet(
    const fml::RefPtr<SharedCSSFragmentWrapper> &sheet, Element *host) {
  if (!IsStyleSheetTarget(host) || !sheet || !sheet->fragment_) {
    return false;
  }
  auto remaining = GetAdoptedStyleSheets(host);
  const auto end = std::remove(remaining.begin(), remaining.end(), sheet);
  if (end == remaining.end()) {
    return false;
  }
  remaining.erase(end, remaining.end());
  return ReplaceStyleSheets(std::move(remaining), host);
}

bool ElementManager::ReplaceStyleSheets(
    std::vector<fml::RefPtr<SharedCSSFragmentWrapper>> sheets, Element *host) {
  if (!IsStyleSheetTarget(host)) return false;
  auto &scope = GetStyleSheetScope(host);
  if (std::any_of(sheets.begin(), sheets.end(), [](const auto &sheet) {
        return !sheet || !sheet->fragment_;
      })) {
    return false;
  }
  // Deferred ID/class invalidations must finish before their borrowed pointers
  // are discarded. Wait outside the stylesheet lock used by those readers.
  if (CSSFragmentParsingOnTASMWorkerMTSRender()) {
    GetTasmWorkerTaskRunner()->WaitForCompletion();
  }
  std::vector<fml::RefPtr<SharedCSSFragmentWrapper>> previous;
  bool host_rules_changed = false;
  base::LinearFlatSet<base::String> changed_keyframes;
  const auto find_keyframes =
      [](const auto &sheets,
         const base::String &name) -> const fml::RefPtr<CSSKeyframesToken> * {
    for (auto sheet = sheets.rbegin(); sheet != sheets.rend(); ++sheet) {
      if (*sheet && (*sheet)->fragment_) {
        const auto &keyframes = (*sheet)->fragment_->GetKeyframesRuleMap();
        const auto token = keyframes.find(name);
        if (token != keyframes.end()) {
          return &token->second;
        }
      }
    }
    return nullptr;
  };
  {
    std::unique_lock<std::shared_mutex> lock(scope.mutex_);
    if (scope.sheets_ == sheets) {
      return false;
    }
    // Preserve the old owners until every borrowed invalidation pointer has
    // been discarded. Later sheets win for each keyframe name.
    previous = std::move(scope.sheets_);
    scope.sheets_ = std::move(sheets);
    if (host) {
      // Ordinary child rules cannot change the host's style. A separate
      // @layer statement can, however, reorder layered host declarations.
      const bool host_uses_layers =
          std::any_of(previous.begin(), previous.end(), [](const auto &sheet) {
            return HasHostRules(sheet) && sheet->fragment_->HasCascadeLayers();
          });
      const auto affects_host = [host_uses_layers](const auto &sheet) {
        return HasHostRules(sheet) ||
               (host_uses_layers && sheet && sheet->fragment_ &&
                sheet->fragment_->HasCascadeLayers());
      };
      auto old = previous.begin();
      auto next = scope.sheets_.begin();
      for (;;) {
        old = std::find_if(old, previous.end(), affects_host);
        next = std::find_if(next, scope.sheets_.end(), affects_host);
        if (old == previous.end() || next == scope.sheets_.end()) {
          host_rules_changed =
              (old != previous.end() || next != scope.sheets_.end());
          break;
        }
        if (*old++ != *next++) {
          host_rules_changed = true;
          break;
        }
      }
    }
    for (const auto &sheet : previous) {
      if (sheet && sheet->fragment_) {
        for (const auto &keyframe : sheet->fragment_->GetKeyframesRuleMap()) {
          const auto &name = keyframe.first;
          const auto *old = find_keyframes(previous, name);
          const auto *current = find_keyframes(scope.sheets_, name);
          if (!current || *old != *current) {
            changed_keyframes.insert(name);
          }
        }
      }
    }

    uint8_t feature_flags = css::RuleSet::kNoFeatures;
    for (const auto &sheet : scope.sheets_) {
      if (sheet && sheet->fragment_) {
        feature_flags |= sheet->fragment_->GetFeatureFlags();
        for (const auto &keyframe : sheet->fragment_->GetKeyframesRuleMap()) {
          if (!find_keyframes(previous, keyframe.first)) {
            changed_keyframes.insert(keyframe.first);
          }
        }
        if (sheet->fragment_->HasTouchPseudoToken()) {
          UpdateTouchPseudoStatus(true);
        }
      }
    }
    scope.feature_flags_.store(feature_flags, std::memory_order_release);
    scope.cascade_layer_map_cache_.clear();
  }

  InvalidateStyleSheetScope(host, changed_keyframes, host_rules_changed);
  return true;
}

void ElementManager::InvalidateStyleSheetScope(
    Element *host, const base::LinearFlatSet<base::String> &changed_keyframes,
    bool host_rules_changed) {
  if (host) {
    if (host->InvalidateReferencedKeyframes(host, &changed_keyframes)) {
      host->MarkStyleDirty();
    }
    if (host_rules_changed) host->InvalidateMatchedStyle();
    host->ForEachStyleScopeDescendant([&](Element *element) {
      element->InvalidateStyleSheet(&changed_keyframes);
      if (element->HasShadowRoot() && !changed_keyframes.empty()) {
        element->InvalidateShadowDescendantKeyframes(host, &changed_keyframes);
      }
    });
    return;
  }
  // Detached document trees can retain borrowed rule pointers too. A shadow
  // tree, even one with no adopted sheets, never borrows document rules.
  for (const auto &entry : node_manager_->GetNodes()) {
    if (!entry.second->GetStyleScopeHost()) {
      entry.second->InvalidateStyleSheet(&changed_keyframes);
    } else if (!changed_keyframes.empty() &&
               entry.second->InvalidateReferencedKeyframes(
                   nullptr, &changed_keyframes)) {
      entry.second->MarkStyleDirty();
    }
  }
}

void ElementManager::ReportElementStatistic() {
  if (EnableElementStatistic() && EnableEventReporter() && instance_id_ >= 0) {
    report::EventTracker::OnEvent(
        [element_count = element_count_.load(),
         layout_only_element_count = layout_only_element_count_.load(),
         layout_only_transition_count = layout_only_transition_count_.load(),
         wrapper_element_count = wrapper_element_count_.load(),
         component_element_count = component_element_count_.load(),
         image_element_count = image_element_count_.load(),
         text_element_count = text_element_count_.load(),
         view_element_count =
             view_element_count_.load()](report::MoveOnlyEvent &event) {
          event.SetName("lynxsdk_element_statistic");
          event.SetProps("element_count", element_count);
          event.SetProps("layout_only_element_count",
                         layout_only_element_count);
          event.SetProps("layout_only_transition_count",
                         layout_only_transition_count);
          event.SetProps("wrapper_element_count", wrapper_element_count);
          event.SetProps("component_element_count", component_element_count);
          event.SetProps("image_element_count", image_element_count);
          event.SetProps("text_element_count", text_element_count);
          event.SetProps("view_element_count", view_element_count);
          if (element_count > 0) {
            event.SetProps(
                "wrapper_element_ratio",
                static_cast<float>(wrapper_element_count) / element_count);
            event.SetProps(
                "layout_only_element_ratio",
                static_cast<float>(layout_only_element_count) / element_count);
            event.SetProps(
                "component_element_ratio",
                static_cast<float>(component_element_count) / element_count);
            event.SetProps(
                "image_element_ratio",
                static_cast<float>(image_element_count) / element_count);
            event.SetProps(
                "text_element_ratio",
                static_cast<float>(text_element_count) / element_count);
            event.SetProps(
                "view_element_ratio",
                static_cast<float>(view_element_count) / element_count);
          }
        });
    report::EventTracker::Flush(instance_id_);
  }
}

void ElementManager::WillDestroy() {
  LOGE(GetLogContext() << " ElementManager::WillDestroy this:" << this);
  node_manager_->WillDestroy();
  EXEC_EXPR_FOR_INSPECTOR({ OnElementManagerWillDestroy(); });
}

void ElementManager::OnDocumentUpdated() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_) {
      inspector_element_observer_->OnDocumentUpdated();
    }
  });
}

void ElementManager::OnElementManagerWillDestroy() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_) {
      inspector_element_observer_->OnElementManagerWillDestroy();
    }
  });
}

void ElementManager::OnElementNodeAddedForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      inspector_element_observer_->OnElementNodeAdded(element);
    }
  });
}

void ElementManager::OnElementNodeRemovedForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      inspector_element_observer_->OnElementNodeRemoved(element);
    }
  });
}

void ElementManager::OnElementNodeSetForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      inspector_element_observer_->OnElementDataModelSet(element);
    }
  });
}

void ElementManager::OnCSSStyleSheetAddedForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      inspector_element_observer_->OnCSSStyleSheetAdded(element);
    }
  });
}

void ElementManager::OnCSSMediaQueryResultChangedForInspector() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      inspector_element_observer_->OnCSSMediaQueryResultChanged();
    }
  });
}

void ElementManager::OnComponentUselessUpdate(const std::string &component_name,
                                              const lepus::Value &properties) {
  EXEC_EXPR_FOR_INSPECTOR({
    auto hierarchy_observer = hierarchy_observer_.lock();
    if (hierarchy_observer) {
      hierarchy_observer->OnComponentUselessUpdate(component_name, properties);
      TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY,
                          DEVTOOL_PREPARE_COMPONENT_USELESS_UPDATE,
                          [&component_name](lynx::perfetto::EventContext ctx) {
                            auto *debug = ctx.event()->add_debug_annotations();
                            debug->set_name("ComponentName");
                            debug->set_string_value(component_name);
                          });
    }
  });
}

void ElementManager::OnSetNativeProps(tasm::Element *ptr,
                                      const std::string &name,
                                      const lepus::Value &value,
                                      bool is_style) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (inspector_element_observer_ && IsDomTreeEnabled()) {
      std::string value_str;
      if (value.IsNumber()) {
        std::ostringstream stm;
        stm << value.Number();
        value_str = stm.str();
      } else {
        value_str = value.StdString();
      }
      inspector_element_observer_->OnSetNativeProps(ptr, name, value_str,
                                                    is_style);
    }
  });
}

void ElementManager::RunDevToolFunction(
    lynx::devtool::DevToolFunction func_enum, const base::any &data) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (!devtool_flag_ || !IsDomTreeEnabled()) {
      return;
    }
    auto iter = devtool_func_map_.find(func_enum);
    if (iter != devtool_func_map_.end()) {
      (iter->second)(data);
    } else {
      LOGE("ElementManager::RunDevToolFunction failed since can not find "
           << static_cast<int32_t>(func_enum) << " function.");
    }
  });
}

void ElementManager::FiberAttachToInspectorRecursively(Element *root) {
  EXEC_EXPR_FOR_INSPECTOR({
    if (!devtool_flag_ || !IsDomTreeEnabled()) {
      return;
    }
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_FIBER_ATTACH_TO_INSPECTOR);
    std::function<void(Element *)> prepare_and_add_node_f =
        [this, &prepare_and_add_node_f](Element *element) {
          PrepareNodeForInspector(element);
          for (const auto &child : element->children()) {
            prepare_and_add_node_f(child.get());
          }
          CheckAndProcessSlotForInspector(element);
          OnElementNodeAddedForInspector(element);
        };
    prepare_and_add_node_f(root);
  });
}

void ElementManager::PrepareNodeForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_PREPARE_NODE_FOR_INSPECTOR);
    if (devtool_flag_ && IsDomTreeEnabled()) {
      RunDevToolFunction(lynx::devtool::DevToolFunction::InitForInspector,
                         std::make_tuple(element));
      if (element->GetTag() == kElementPageTag ||
          element->GetTag() ==
              kElementComponentTag) {  // page is special component
        PrepareComponentNodeForInspector(element);
      }
    }
  });
}

void ElementManager::CheckAndProcessSlotForInspector(Element *element) {
  EXEC_EXPR_FOR_INSPECTOR({
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_CHECK_AND_PROCESS_FOR_INSPECTOR);
    // If devtool_flag_ is false or IsDomTreeEnabled() is false, return.
    if (!devtool_flag_ || !IsDomTreeEnabled()) {
      return;
    }
    // Check if element is plug.
    Element *current = element;
    // If current is nullptr, return.
    if (current == nullptr) {
      return;
    }
    Element *parent = current->parent();
    // If parent is nullptr, return.
    if (parent == nullptr) {
      return;
    }
    Element *component_element = current->GetParentComponentElement();
    // If current's component_element is nullptr, return.
    if (component_element == nullptr) {
      return;
    }

    // If parent is current's component_element, current must not be plug,
    // then return.
    if (component_element == parent) {
      return;
    }

    // If parent's component_element == current's component_element, current
    // must not be plug, then return
    Element *parent_component_element = parent->GetParentComponentElement();
    if (!parent_component_element ||
        (!parent->is_component() &&
         component_element == parent_component_element) ||
        (parent->is_component() &&
         component_element != parent_component_element)) {
      return;
    }

    RunDevToolFunction(lynx::devtool::DevToolFunction::InitPlugForInspector,
                       std::make_tuple(element));
  });
}

void ElementManager::MarkLayoutDirtyAndRequestLayout(
    int32_t id, const std::shared_ptr<PipelineOptions> &options) {
  if (IsLayoutInElementModeOn()) {
    layout_node_manager_->MarkDirtyAndRequestLayout(id);
    options->layout_requested = true;
    if (!options->enable_unified_pixel_pipeline) {
      TickLayout(options);
    }
  }
}

void ElementManager::RequestLayout(
    const std::shared_ptr<PipelineOptions> &options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_REQUEST_LAYOUT);
  // TODO(songshourui.null): we can optimize the performance here within
  // checking layout dirty.
  if (layout_node_manager_) {
    layout_node_manager_->DestroyPlatformLayoutNodes();
  }

  auto *current_context =
      element_manager_delegate_->GetCurrentPipelineContext();
  if (options->enable_unified_pixel_pipeline && current_context) {
    current_context->RequestFlushUIOperation();
  }

  PipelineLayoutData layout_data;
  if (has_viewport_ready_ && root()->is_page()) {
    static_cast<PageElement *>(root())->Layout(options);

    const bool is_first_layout = pending_first_layout_ ||
                                 options->is_first_screen ||
                                 options->is_reuse_engine;
    pending_first_layout_ = false;

    layout_data = {.layout_triggered = true,
                   .pipeline_version = options->version,
                   .is_first_layout = is_first_layout};
  } else {
    pending_first_layout_ |=
        options->is_first_screen || options->is_reuse_engine;

    // When unified pipeline is disabled, force Flush as a fallback.
    // Layout will trigger flush; this only compensates when layout is not
    // invoked.
    if (!options->enable_unified_pixel_pipeline) {
      painting_context()->Flush();
    }
    layout_data = {.layout_triggered = false,
                   .pipeline_version = options->version};
  }

  element_manager_delegate_->OnLayoutAfter(layout_data);

  if (root()->EnableFragmentLayerRender()) {
    if (layout_data.layout_triggered) {
      Repaint();
      root()->element_container()->FinishLayoutOperation(options);
    }
    root()->element_container()->Flush();
  }

  TickListIfNeeded(options);
}

std::unordered_map<int32_t, LayoutInfoArray>
ElementManager::GetSubTreeLayoutInfo(int32_t root_id, Viewport viewport) {
  return delegate_->GetSubTreeLayoutInfo(root_id, viewport);
}

void ElementManager::RequestResolve(
    std::shared_ptr<PipelineOptions> &pipeline_options) {
  if (pipeline_options->enable_unified_pixel_pipeline) {
    pipeline_options->resolve_requested = true;
  } else {
    OnPatchFinish(pipeline_options);
  }
}

bool ElementManager::EnableEventHandleRefactor() const {
  return element_manager_delegate_ != nullptr &&
         element_manager_delegate_->EnableEventHandleRefactor();
}

bool ElementManager::SupportComponentJS() const {
  return element_manager_delegate_ != nullptr &&
         element_manager_delegate_->SupportComponentJS();
}

runtime::MTSRuntime *ElementManager::GetDefaultEntryRuntime() const {
  return element_manager_delegate_ == nullptr
             ? nullptr
             : element_manager_delegate_->GetDefaultEntryRuntime();
}

runtime::MTSRuntime *ElementManager::GetEntryRuntime(
    const std::string &entry_name) const {
  return element_manager_delegate_ == nullptr
             ? nullptr
             : element_manager_delegate_->GetEntryRuntime(entry_name);
}

std::string ElementManager::GetDefaultEntryLogicalName() const {
  return element_manager_delegate_ == nullptr
             ? std::string()
             : element_manager_delegate_->GetDefaultEntryLogicalName();
}

void ElementManager::TriggerLepusBridgeAsync(
    const std::string &method_name, const lepus::Value &arguments) const {
  if (element_manager_delegate_ != nullptr) {
    element_manager_delegate_->TriggerLepusBridgeAsync(method_name, arguments);
  }
}

EventResult ElementManager::FireElementWorkletAndRequestResolve(
    const std::string &component_id, const std::string &entry_name,
    const lepus::Value &callback, const lepus::Value &script,
    const lepus::Value &event_detail, int32_t element_id,
    std::shared_ptr<PipelineOptions> &pipeline_options) const {
  return element_manager_delegate_ == nullptr
             ? EventResult::kDefault
             : element_manager_delegate_->FireElementWorkletAndRequestResolve(
                   component_id, entry_name, callback, script, event_detail,
                   element_id, pipeline_options);
}

void ElementManager::EnqueuePostMTSRenderTask(base::closure task) {
  if (task == nullptr) {
    return;
  }
  if (pending_post_mts_render_tasks_ == nullptr) {
    pending_post_mts_render_tasks_ =
        std::make_shared<PendingPostMTSRenderTasks>();
  }
  pending_post_mts_render_tasks_->emplace_back(std::move(task));
}

void ElementManager::FirePostMTSRenderTasks() {
  auto batch = pending_post_mts_render_tasks_;
  pending_post_mts_render_tasks_.reset();
  if (batch == nullptr || batch->empty()) {
    return;
  }

  PostTaskBatchToConcurrentLoop(batch);
}

void ElementManager::EnqueuePendingElementTemplateChildMounts(
    ElementTemplateInstance &instance) {
  if (instance.IsPendingChildMountsEnqueued()) {
    return;
  }
  instance.SetPendingChildMountsEnqueued(true);
  pending_element_template_child_mounts_.emplace_back(instance.WeakFromThis());
}

void ElementManager::DrainPendingElementTemplateChildMounts(
    Element *flush_root) {
  if (pending_element_template_child_mounts_.empty()) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_MANAGER_DRAIN_PENDING_ELEMENT_TEMPLATE_CHILD_MOUNTS);
  auto pending_instances = std::move(pending_element_template_child_mounts_);
  pending_element_template_child_mounts_.clear();
  base::Vector<fml::WeakPtr<ElementTemplateInstance>> out_of_scope_instances;
  while (!pending_instances.empty()) {
    for (const auto &weak_instance : pending_instances) {
      auto instance = fml::RefPtr<ElementTemplateInstance>(weak_instance.get());
      if (instance == nullptr) {
        continue;
      }
      instance->SetPendingChildMountsEnqueued(false);
      if (!instance->HasPendingChildMounts()) {
        continue;
      }
      auto result = instance->FlushPendingChildMounts(flush_root);
      if (result ==
          ElementTemplateInstance::FlushPendingChildMountsResult::kOutOfScope) {
        out_of_scope_instances.emplace_back(weak_instance);
      }
    }

    // Mounting an ancestor can bring an already-materialized subtree into
    // scope without scheduling its pending descendants. Revisit those instances
    // in this drain; leave genuinely out-of-scope instances for a later flush.
    out_of_scope_instances.erase(
        std::remove_if(
            out_of_scope_instances.begin(), out_of_scope_instances.end(),
            [this, flush_root](const auto &weak_instance) {
              auto instance =
                  fml::RefPtr<ElementTemplateInstance>(weak_instance.get());
              if (instance == nullptr || !instance->HasPendingChildMounts()) {
                return true;
              }
              if (!instance->IsMaterializedRootInFlushScope(flush_root)) {
                return false;
              }
              EnqueuePendingElementTemplateChildMounts(*instance);
              return true;
            }),
        out_of_scope_instances.end());
    pending_instances = std::move(pending_element_template_child_mounts_);
    pending_element_template_child_mounts_.clear();
  }

  for (const auto &weak_instance : out_of_scope_instances) {
    auto instance = fml::RefPtr<ElementTemplateInstance>(weak_instance.get());
    if (instance != nullptr && instance->HasPendingChildMounts()) {
      EnqueuePendingElementTemplateChildMounts(*instance);
    }
  }
}

void ElementManager::EnqueuePendingElementTemplateListUpdates(
    ListElementTemplateInstance &instance) {
  if (instance.IsPendingListUpdatesEnqueued()) {
    return;
  }
  instance.SetPendingListUpdatesEnqueued(true);
  pending_element_template_list_updates_.emplace_back(instance.WeakFromThis());
}

void ElementManager::DrainPendingElementTemplateListUpdates(
    Element *flush_root) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              ELEMENT_MANAGER_DRAIN_PENDING_ELEMENT_TEMPLATE_LIST_UPDATES);
  if (flush_root == nullptr || pending_element_template_list_updates_.empty()) {
    return;
  }
  // Process only the batch present when draining starts, without retrying
  // deferred instances during this call.
  auto pending_instances = std::move(pending_element_template_list_updates_);
  pending_element_template_list_updates_.clear();
  for (const auto &weak_instance : pending_instances) {
    // Hold a strong reference during submission; skip destroyed instances.
    auto instance = fml::RefPtr<ElementTemplateInstance>(weak_instance.get());
    if (instance == nullptr) {
      continue;
    }
    // Only List subclasses can be enqueued; WeakFromThis uses the ET base type.
    auto *list_instance =
        static_cast<ListElementTemplateInstance *>(instance.get());
    if (!list_instance->HasPendingListUpdates()) {
      // No pending records remain. Clear the enqueue flag so future updates can
      // enqueue this list again.
      list_instance->SetPendingListUpdatesEnqueued(false);
      continue;
    }
    if (!instance->IsMaterializedRootInFlushScope(flush_root)) {
      // Check only the materialized root without calling GetRoot() or
      // materializing items. Lists outside this physical subtree retain their
      // records and enqueue flag for a later flush.
      pending_element_template_list_updates_.emplace_back(weak_instance);
      continue;
    }
    // Allow later updates to enqueue another attempt if this submission fails.
    list_instance->SetPendingListUpdatesEnqueued(false);
    list_instance->FlushListUpdates();
  }
}

void ElementManager::PrepareComponentNodeForInspector(Element *component) {
  EXEC_EXPR_FOR_INSPECTOR({
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_PREPARE_COMPONENT_FOR_INSPECTOR);

    const auto &create_element = [this, component](const std::string &tag) {
      Element *element = nullptr;
      element = new Element(this, tag);
      // The additional element created by the inspector needs to
      // maintain a null data model to indicate that this element is
      // created by inspector.
      element->ResetDataModel();
      element->SetParentComponentUniqueIdForFiber(component->impl_id());
      return element;
    };

    if (component->GetTag() == kElementPageTag) {
      Element *doc = create_element("doc");
      RunDevToolFunction(lynx::devtool::DevToolFunction::InitForInspector,
                         std::make_tuple(doc));
      RunDevToolFunction(lynx::devtool::DevToolFunction::SetDocElement,
                         std::make_tuple(component, doc));
    }

    Element *style_value = create_element("stylevalue");
    RunDevToolFunction(lynx::devtool::DevToolFunction::InitForInspector,
                       std::make_tuple(style_value));

    RunDevToolFunction(lynx::devtool::DevToolFunction::InitStyleValueElement,
                       std::make_tuple(style_value, component));
    RunDevToolFunction(lynx::devtool::DevToolFunction::SetStyleValueElement,
                       std::make_tuple(component, style_value));
    style_value->set_parent(component);

    RunDevToolFunction(lynx::devtool::DevToolFunction::SetStyleRoot,
                       std::make_tuple(style_value, style_value));

    if (component->GetTag() == kElementPageTag) {
      RunDevToolFunction(lynx::devtool::DevToolFunction::SetStyleRoot,
                         std::make_tuple(component, style_value));
    }

    if (component->is_wrapper()) {
      component->inspector_attribute()->wrapper_component_ = true;
    }

    std::string style_sheet_id = std::to_string(style_value->impl_id());
    OnCSSStyleSheetAddedForInspector(style_value);
  });
}

void ElementManager::ResolveEvents(AttributeHolder *node, Element *element) {
  for (const auto &event : node->static_events()) {
    element->SetEventHandler(event.first, event.second.get());
  }

  for (const auto &lepus_event : node->lepus_events()) {
    element->SetEventHandler(lepus_event.first, lepus_event.second.get());
  }
  // handle global-bind event and store element id in order to construct
  // currentTarget object
  for (const auto &global_bind_event : node->global_bind_events()) {
    EventHandler *handler = global_bind_event.second.get();
    element->SetEventHandler(global_bind_event.first, handler);
    element->HandleDelayTask([this, name_ = handler->name(),
                              type_ = handler->type(),
                              id_ = element->impl_id()] {
      SetGlobalBindElementId(name_, type_, id_);
    });
  }
}

// resolve gesture detector from attribute holder
void ElementManager::ResolveGestures(AttributeHolder *node, Element *element) {
  element->ResetGestureDetectors();
  for (const auto &gesture : node->gesture_detectors()) {
    element->SetGestureDetector(gesture.first, gesture.second.get());
  }
}

void ElementManager::UpdateScreenMetrics(float width, float height) {
  LOGI(GetLogContext() << " ElementManager::UpdateScreenMetrics width:" << width
                       << ",height:" << height);
  GetLynxEnvConfig().UpdateScreenSize(width, height);
  if (IsFragmentLayerRenderModeOn()) {
    // Use the final page metrics, including any screen-metrics override, rather
    // than querying the physical display from the UI thread.
    painting_context()->SetEventScreenWidth(GetLynxEnvConfig().ScreenWidth());
  }
  // 0.update layout unit for computed_css_style template
  platform_computed_css_->SetLayoutUnit(
      GetLynxEnvConfig().PhysicalPixelsPerLayoutUnit(),
      GetLynxEnvConfig().LayoutsUnitPerPx());
  // 1.update layout tree
  delegate_->UpdateLynxEnvForLayoutThread(GetLynxEnvConfig());
  if (root()) {
    // 2.update element tree
    root()->UpdateDynamicElementStyle(
        DynamicCSSStylesManager::kUpdateScreenMetrics, false);
  }

  OnCSSMediaQueryResultChangedForInspector();
}

void ElementManager::UpdateFontScale(float font_scale) {
  GetLynxEnvConfig().SetFontScale(font_scale);
  // update element tree
  delegate_->UpdateLynxEnvForLayoutThread(GetLynxEnvConfig());
  if (root()) {
    root()->UpdateDynamicElementStyle(DynamicCSSStylesManager::kUpdateFontScale,
                                      false);
    delegate_->SetRootOnLayout(root_->impl_id());
  }
}

void ElementManager::UpdateColorScheme(int scheme) {
  auto value = static_cast<css::MediaPreferredColorScheme>(scheme);
  if (value != css::MediaPreferredColorScheme::kLight &&
      value != css::MediaPreferredColorScheme::kDark) {
    return;
  }
  if (value == GetLynxEnvConfig().PreferredColorScheme()) {
    return;
  }
  GetLynxEnvConfig().SetPreferredColorScheme(value);
  if (root()) {
    root()->UpdateDynamicElementStyle(
        DynamicCSSStylesManager::kUpdateColorScheme, false);
    auto options = std::make_shared<PipelineOptions>();
    RequestResolve(options);
  }

  OnCSSMediaQueryResultChangedForInspector();
}

void ElementManager::SetInspectorElementObserver(
    const std::shared_ptr<InspectorElementObserver>
        &inspector_element_observer) {
  inspector_element_observer_ = inspector_element_observer;
  devtool_func_map_ = inspector_element_observer->GetDevToolFunction();
  devtool_flag_ = true;
}

void ElementManager::SetInspectorAnimationObserver(
    const std::shared_ptr<InspectorAnimationObserver>
        &inspector_animation_observer) {
  inspector_animation_observer_ = inspector_animation_observer;
}

void ElementManager::OnFinishUpdateProps(
    Element *node, std::shared_ptr<PipelineOptions> &options) {
  // target_node is nullptr for radon by default;
  Element *target_node = nullptr;
  node->MarkPropsDirty();
  target_node = node;

  // TODO(nihao.royal): use `enable_unified_pixel_pipeline` to switch multi
  // behaviours. After `RunPixelPipeline` is unified, we may remove the
  // redundant logic here.
  if (options->enable_unified_pixel_pipeline) {
    options->resolve_requested = true;
    options->target_node = target_node ? target_node->impl_id()
                                       : PipelineOptions::kInvalidTargetNodeId;
  } else {
    OnPatchFinish(options, target_node);
  }
}

void ElementManager::PatchEventRelatedInfo() {
  if (push_touch_pseudo_flag_) {
    catalyzer_->painting_context()->UpdateEventInfo(true);
    touch_pseudo_status_pushed_ = true;
    push_touch_pseudo_flag_ = false;
  }
}

PaintingContext *ElementManager::painting_context() {
  return catalyzer_->painting_context();
}

void ElementManager::RecordCurrentLynxUITree() {
  auto finish_without_initial_tree = [this]() {
    painting_context()->RecordInitialLynxUITreeForReplay({});
    painting_context()->FlushImmediately();
  };
  if (root_ == nullptr || root_->element_container() == nullptr) {
    finish_without_initial_tree();
    return;
  }
  if (root_->EnableFragmentLayerRender()) {
    finish_without_initial_tree();
    return;
  }
  auto *root_container = root_->element_container()->CastToElementContainer();
  if (root_container == nullptr) {
    finish_without_initial_tree();
    return;
  }
  int root_index = 0;
  std::vector<InitialLynxUITreeNodeForReplay> nodes;
  CollectElementContainerForReplay(root_container, nullptr, root_index, nodes);
  if (nodes.empty()) {
    finish_without_initial_tree();
    return;
  }
  painting_context()->RecordInitialLynxUITreeForReplay(std::move(nodes));
  painting_context()->FlushImmediately();
}

void ElementManager::UpdateViewport(float width, SLMeasureMode width_mode,
                                    float height, SLMeasureMode height_mode,
                                    bool need_layout) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_UPDATE_VIEWPORT);
  auto old_env = GetLynxEnvConfig();
  GetLynxEnvConfig().UpdateViewport(width, width_mode, height, height_mode);
  if (old_env.ViewportHeight() != GetLynxEnvConfig().ViewportHeight() ||
      old_env.ViewportWidth() != GetLynxEnvConfig().ViewportWidth()) {
    delegate_->UpdateLynxEnvForLayoutThread(GetLynxEnvConfig());
  }
  if (root()) {
    // 2.update element tree
    root()->UpdateDynamicElementStyle(DynamicCSSStylesManager::kUpdateViewport,
                                      false);
  }
  OnUpdateViewport(width, width_mode, height, height_mode, need_layout);
}

/**
 * Reference {@link LayoutContext#UpdateViewport}
 */
void ElementManager::OnUpdateViewport(float width, int width_mode, float height,
                                      int height_mode, bool need_layout) {
  if (!IsLayoutInElementModeOn()) {
    delegate_->OnUpdateViewport(width, width_mode, height, height_mode,
                                need_layout);
    OnCSSMediaQueryResultChangedForInspector();
    return;
  }

  viewport_.UpdateViewport(width, width_mode, height, height_mode);
  has_viewport_ready_ = true;

  // TODO(songshourui.null): Handle a deferred initial layout when the first
  // viewport matches the page's default constraints, such as an INDEFINITE
  // viewport, and SetViewportSizeToRootNode() returns false.
  if (SetViewportSizeToRootNode()) {
    if (need_layout) {
      TickLayout(std::make_shared<PipelineOptions>());
    } else {
      need_layout_ = true;
    }
  }

  OnCSSMediaQueryResultChangedForInspector();
}

/**
 * Reference {@link LayoutContext#SetViewportSizeToRootNode }
 */
bool ElementManager::SetViewportSizeToRootNode() {
  if (!root() || !root()->is_page() || !has_viewport_ready_) {
    return false;
  }

  auto *page = static_cast<PageElement *>(root());
  bool is_dirty = false;
  switch (viewport_.width_mode) {
    case SLMeasureModeDefinite:
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetWidth(
          starlight::NLength::MakeUnitNLength(viewport_.width));
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxWidth(
          starlight::DefaultLayoutStyle::SL_DEFAULT_MAX_WIDTH());
      break;
    case SLMeasureModeAtMost:
      // When max width is set, the pre width mode must be clear
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetWidth(
          starlight::NLength::MakeAutoNLength());
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxWidth(
          starlight::NLength::MakeUnitNLength(viewport_.width));
      break;
    case SLMeasureModeIndefinite:
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetWidth(
          starlight::NLength::MakeAutoNLength());
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxWidth(
          starlight::DefaultLayoutStyle::SL_DEFAULT_MAX_WIDTH());
      break;
  }

  switch (viewport_.height_mode) {
    case SLMeasureModeDefinite:
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetHeight(
          starlight::NLength::MakeUnitNLength(viewport_.height));
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxHeight(
          starlight::DefaultLayoutStyle::SL_DEFAULT_MAX_HEIGHT());
      break;
    case SLMeasureModeAtMost:
      // When max height is set, the pre height mode must be clear
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetHeight(
          starlight::NLength::MakeAutoNLength());
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxHeight(
          starlight::NLength::MakeUnitNLength(viewport_.height));
      break;
    case SLMeasureModeIndefinite:
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetHeight(
          starlight::NLength::MakeAutoNLength());
      is_dirty |= page->slnode()->GetCSSMutableStyle()->SetMaxHeight(
          starlight::DefaultLayoutStyle::SL_DEFAULT_MAX_HEIGHT());
      break;
  }
  return is_dirty;
}

void ElementManager::SetRootOnLayout(int32_t id) {
  delegate_->SetRootOnLayout(id);
}

// delegate for class element
void ElementManager::CreateLayoutNode(int32_t id, const base::String &tag) {
  delegate_->CreateLayoutNode(id, tag);
}

void ElementManager::UpdateLayoutNodeFontSize(int32_t id,
                                              double cur_node_font_size,
                                              double root_node_font_size) {
  delegate_->UpdateLayoutNodeFontSize(id, cur_node_font_size,
                                      root_node_font_size,
                                      GetLynxEnvConfig().FontScale());
}

void ElementManager::InsertLayoutNode(int32_t parent_id, int32_t child_id,
                                      int index) {
  delegate_->InsertLayoutNode(parent_id, child_id, index);
}

void ElementManager::InsertLayoutNodeBefore(int32_t parent_id, int32_t child_id,
                                            int32_t ref_id) {
  delegate_->InsertLayoutNodeBefore(parent_id, child_id, ref_id);
}

void ElementManager::RemoveLayoutNode(int32_t parent_id, int32_t child_id) {
  delegate_->RemoveLayoutNode(parent_id, child_id);
}
void ElementManager::DestroyLayoutNode(int32_t id) {
  if (layout_node_manager_) {
    layout_node_manager_->DestroyLayoutNode(id);
  }
  delegate_->DestroyLayoutNode(id);
}

void ElementManager::SendAnimationEvent(const std::string &type, int tag,
                                        const lepus::Value &dict) {
  delegate_->SendAnimationEvent(type, tag, dict);
}

void ElementManager::SendNativeCustomEvent(const std::string &name, int tag,
                                           const lepus::Value &param_value,
                                           const std::string &param_name) {
  delegate_->SendNativeCustomEvent(name, tag, param_value, param_name);
}

void ElementManager::UpdateLayoutNodeStyle(int32_t id,
                                           tasm::CSSPropertyID css_id,
                                           const tasm::CSSValue &value) {
  SetNeedsLayout();
  delegate_->UpdateLayoutNodeStyle(id, css_id, value);
}

void ElementManager::ResetLayoutNodeStyle(int32_t id,
                                          tasm::CSSPropertyID css_id) {
  SetNeedsLayout();
  delegate_->ResetLayoutNodeStyle(id, css_id);
}

void ElementManager::UpdateLayoutNodeAttribute(int32_t id,
                                               starlight::LayoutAttribute key,
                                               const lepus::Value &value) {
  SetNeedsLayout();
  delegate_->UpdateLayoutNodeAttribute(id, key, value);
}

void ElementManager::SetFontFaces(const tasm::CSSFontFaceRuleMap &fontfaces) {
  if (IsLayoutInElementModeOn()) {
    platform_layout_context_->SetFontFaces(fontfaces);
    return;
  }

  delegate_->SetFontFaces(fontfaces);
}

void ElementManager::AddFontFace(const lepus::Value &font) {
  if (!font.IsTable()) {
    return;
  }
  BASE_STATIC_STRING_DECL(kFontFamily, "font-family");
  CSSFontFaceRuleMap map;
  auto token = std::shared_ptr<CSSFontFaceRule>(MakeCSSFontFaceToken(font));
  const std::string &key = font.Table()->GetValue(kFontFamily).StdString();
  if (key.empty()) {
    return;
  }
  map[key] = {token};
  delegate_->SetFontFaces(map);
}

bool ElementManager::HasIntrinsicFontFacesResolved(
    const tasm::CSSFragment *fragment) const {
  std::shared_lock<std::shared_mutex> lock(
      resolved_intrinsic_font_faces_mutex_);
  return resolved_intrinsic_font_face_fragments_.find(fragment) !=
         resolved_intrinsic_font_face_fragments_.end();
}

void ElementManager::MarkIntrinsicFontFacesResolved(
    const tasm::CSSFragment *fragment, bool resolved) {
  std::unique_lock<std::shared_mutex> lock(
      resolved_intrinsic_font_faces_mutex_);
  if (resolved) {
    resolved_intrinsic_font_face_fragments_.insert(fragment);
  } else {
    resolved_intrinsic_font_face_fragments_.erase(fragment);
  }
}

void ElementManager::UpdateLayoutNodeProps(
    int32_t id, const fml::RefPtr<tasm::PropBundle> &props) {
  delegate_->UpdateLayoutNodeProps(id, props);
}

void ElementManager::UpdateLayoutNodeByBundle(
    int32_t id, std::unique_ptr<LayoutBundle> bundle) {
  delegate_->UpdateLayoutNodeByBundle(id, std::move(bundle));
}

int32_t ElementManager::GetNodeInfoByTag(const base::String &tag_name) {
  auto it = node_info_recorder_.find(tag_name);
  if (it != node_info_recorder_.end()) {
    return it->second;
  }
  // TODO: Handle need_process_direction_ for other platform later
  int32_t result = painting_context()->GetTagInfo(tag_name.str());
  node_info_recorder_.emplace(tag_name, result);
  return result;
}

bool ElementManager::IsShadowNodeVirtual(const base::String &tag_name) {
  return GetNodeInfoByTag(tag_name) & LayoutNodeType::VIRTUAL;
}

LayoutResult ElementManager::MeasureText(Element *element, float width,
                                         int width_mode, float height,
                                         int height_mode) {
  return painting_context()->MeasureText(element, width, width_mode, height,
                                         height_mode);
}

std::optional<LayoutResult> ElementManager::MeasureDetached(Element *element,
                                                            float width,
                                                            int width_mode,
                                                            float height,
                                                            int height_mode) {
  return painting_context()->MeasureDetached(element, width, width_mode, height,
                                             height_mode);
}

void ElementManager::DispatchLayoutBefore(Element *element) {
  painting_context()->DispatchLayoutBefore(element);
}

void ElementManager::AlignText(Element *element) {
  painting_context()->AlignText(element);
}

void ElementManager::DestroyText(Element *element) {
  painting_context()->DestroyText(element);
}

void ElementManager::DestroyDetachedText(Element *element) {
  painting_context()->DestroyDetachedText(element);
}

void ElementManager::MarkLayoutDirty(int32_t id) {
  delegate_->MarkLayoutDirty(id);
}

void ElementManager::AttachLayoutNodeType(
    int32_t id, const base::String &tag, bool allow_inline,
    const fml::RefPtr<PropBundle> &props) {
  delegate_->AttachLayoutNodeType(id, tag, allow_inline, props);
}

void ElementManager::UpdateTouchPseudoStatus(bool value) {
  if (!touch_pseudo_status_pushed_) {
    push_touch_pseudo_flag_ = value;
  }
}

void ElementManager::SetConfig(const std::shared_ptr<PageConfig> &config) {
  config_ = config;

  if (IsFragmentLayerRenderModeOn()) {
    painting_context()->SetEventScreenWidth(GetLynxEnvConfig().ScreenWidth());
    painting_context()->SetRawInputEnabled(config_ &&
                                           config_->GetEnableRawInput());
    painting_context()->SetEventThroughConfig(
        config_ != nullptr && config_->GetEnableEventThrough(),
        config_ != nullptr && config_->GetEnableEventThroughInheritFromPage());
  }

  // Apply pagewise configs
  if (config_) {
    if (IsFragmentLayerRenderModeOn()) {
      painting_context()->SetTapSlop(config_->GetTapSlop());
      painting_context()->SetPositionEventConfig(
          config_->GetObserverFrameRate());
    }
    layout_configs_ = config_->GetLayoutConfigs();
    painting_context()->SetEnableVsyncAlignedFlush(
        config_->GetEnableVsyncAlignedFlush());
    lynx_env_config_.SetFontScaleSpOnly(layout_configs_.font_scale_sp_only_);
    delegate_->SetPageConfigForLayoutThread(config_);
    if (catalyzer() && catalyzer()->painting_context()) {
      catalyzer()->painting_context()->SetConfig(
          {.enable_native_schedule_create_view_async =
               config_->GetEnableNativeScheduleCreateViewAsyncAsBool(),
           .enable_new_sticky = config_->GetEnableNewSticky()});
    }
    enable_property_based_simple_style_ =
        config_->GetEnablePropertyBasedSimpleStyle();
    enable_simple_style_no_patch_optimization_ =
        config_->GetEnableSimpleStyleNoPatchOptimization();
    enable_animation_forward_update_preservation_ =
        config_->GetEnableAnimationForwardUpdatePreservation();
    enable_new_styling_pipeline_ = config_->GetEnableNewStylingPipeline();
  }
}

void ElementManager::AppendTimingFlag(base::String flag) {
  attribute_timing_flag_list_.Push(std::move(flag));
}

void ElementManager::BindTimingFlagToPipelineOptions(
    std::shared_ptr<PipelineOptions> &options) {
  auto timing_flag = ObtainTimingFlagList();
  if (!timing_flag.empty()) {
    options->need_timestamps = true;
    for (const auto &attribute_timing_flag : timing_flag) {
      delegate_->BindPipelineIDWithTimingFlag(options->pipeline_id,
                                              attribute_timing_flag.str());
    }
  }
}

void ElementManager::SetNeedsLayout() { need_layout_ = true; }

void ElementManager::StopAnimationVsync() {
  animation_vsync_stopped_ = true;
  if (element_vsync_proxy_) {
    element_vsync_proxy_->Invalidate();
  }
}

void ElementManager::SetElementVsyncPaused(bool paused) {
  if (!enable_pause_element_vsync_in_background_ || animation_vsync_stopped_ ||
      element_vsync_paused_ == paused) {
    return;
  }

  element_vsync_paused_ = paused;
  if (element_vsync_proxy_ && !paused) {
    element_vsync_proxy_->SetMinFrameTime(fml::TimePoint::Now());
    if (!animation_element_set_.empty()) {
      element_vsync_proxy_->RequestNextFrame();
    }
  }
}

void ElementManager::RequestNextFrame(Element *element) {
  if (animation_vsync_stopped_) {
    return;
  }
  animation_element_set_.insert(element);
  if (element_vsync_proxy_ == nullptr) {
    element_vsync_proxy_ =
        std::make_shared<ElementVsyncProxy>(this, vsync_monitor_);
  }
  element_vsync_proxy_->SetPreferredFps(config_->GetPreferredFps());
  element_vsync_proxy_->RequestNextFrame();
}

void ElementManager::NotifyElementDestroy(Element *element) {
  animation_element_set_.erase(element);
  paused_animation_element_set_.erase(element);
}

void ElementManager::TickAllElement(fml::TimePoint &frame_time) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_TICK_ALL_ELEMENT);
  if (element_vsync_proxy_ && !animation_element_set_.empty()) {
    auto options = std::make_shared<PipelineOptions>();
    // Animation callbacks can destroy other elements scheduled for this frame.
    // Snapshot IDs so each element is resolved only when it is about to tick.
    base::InlineVector<int32_t, 16> element_ids;
    element_ids.reserve(animation_element_set_.size());
    for (auto *element : animation_element_set_) {
      element_ids.push_back(element->impl_id());
    }
    animation_element_set_.clear_keep_buffer();
    bool has_layout_animated_style = false;
    for (auto id : element_ids) {
      // Keep the current element alive across callbacks that remove it.
      fml::RefPtr<Element> element(node_manager_->Get(id));
      if (!element || element->IsDetached()) {
        continue;
      }
      // tick element, for List.
      element->TickElement(frame_time);
      if (element->IsDetached()) {
        continue;
      }

      // tick element, for Animation.
      if (element->TickAllAnimation(frame_time, options)) {
        has_layout_animated_style = true;
      }
    }
    if (!has_layout_animated_style) {
      painting_context()->UpdateNodeReadyPatching();
      painting_context()->Flush();
    } else {
      // Optimization: If there is only an element need to be ticked, take
      // it as root to flush action.
      if (element_ids.size() == 1) {
        auto *element = node_manager_->Get(element_ids.front());
        OnPatchFinish(options,
                      element && !element->IsDetached() ? element : nullptr);
      } else {
        OnPatchFinish(options);
      }
    }
  }
}

void ElementManager::PauseAllAnimations() {
  LOGI("Call ElementManager::PauseAllAnimations.");
  animations_paused_ = true;
}

void ElementManager::ResumeAllAnimations() {
  LOGI("Call ElementManager::ResumeAllAnimations.");
  if (animations_paused_ == false) {
    return;
  }
  animations_paused_ = false;
  // Resume running Animations.
  if (element_vsync_proxy_) {
    element_vsync_proxy_->RequestNextFrame();
  }
  // Resume waiting animations.
  for (const auto &ele : paused_animation_element_set_) {
    ele->SetDataToNativeKeyframeAnimator(true);
  }
  paused_animation_element_set_.clear();
}

void ElementManager::SetGlobalBindElementId(const base::String &name,
                                            const base::String &type,
                                            const int node_id) {
  if (!name.empty()) {
    global_bind_name_to_ids_[name].insert(node_id);
  }
}

void ElementManager::EraseGlobalBindElementId(const EventMap &global_event_map,
                                              const int node_id) {
  for (auto &p : global_bind_name_to_ids_) {
    p.second.erase(node_id);
  }
}

const base::LinearFlatSet<int32_t> &ElementManager::GetGlobalBindElementIds(
    const base::String &name) const {
  auto iter = global_bind_name_to_ids_.find(name);
  if (iter != global_bind_name_to_ids_.end()) {
    return iter->second;
  }
  static base::LinearFlatSet<int32_t> kEmpty;
  return kEmpty;
}

bool ElementManager::Hydrate(AttributeHolder *node, Element *shadow_node) {
  if (node->static_events().empty() && node->lepus_events().empty()) {
    return false;
  }

  for (const auto &event : node->static_events()) {
    shadow_node->SetEventHandler(event.first, event.second.get());
  }

  for (const auto &lepus_event : node->lepus_events()) {
    shadow_node->SetEventHandler(lepus_event.first, lepus_event.second.get());
  }

  return true;
}

fml::RefPtr<Element> ElementManager::CreateFiberElement(
    const base::String &raw_tag) {
  return CreateFiberElement(ElementProperty::ConvertStringTagToEnumTag(raw_tag),
                            raw_tag);
}

fml::RefPtr<Element> ElementManager::CreateFiberElement(
    ElementBuiltInTagEnum enum_tag, const base::String &raw_tag) {
  auto result = StaticCreateFiberElement(enum_tag, raw_tag);
  result->AttachToElementManager(this, nullptr, false);
  return result;
}

fml::RefPtr<Element> ElementManager::StaticCreateFiberElement(
    ElementBuiltInTagEnum enum_tag, const base::String &raw_tag) {
  fml::RefPtr<Element> element = nullptr;
  switch (enum_tag) {
    case ELEMENT_VIEW:
      element = fml::AdoptRef<ViewElement>(new ViewElement(nullptr));
      break;
    case ELEMENT_IMAGE:
      element = fml::AdoptRef<ImageElement>(
          new ImageElement(nullptr, BASE_STATIC_STRING(kElementImageTag)));
      break;
    case ELEMENT_INLINE_IMAGE:
      element = fml::AdoptRef<ImageElement>(
          new ImageElement(nullptr, BASE_STATIC_STRING(kElementImageTag)));
      break;
    case ELEMENT_TEXT:
      element = fml::AdoptRef<TextElement>(
          new TextElement(nullptr, BASE_STATIC_STRING(kElementTextTag)));
      break;
    case ELEMENT_X_TEXT:
      element = fml::AdoptRef<TextElement>(
          new TextElement(nullptr, BASE_STATIC_STRING(kElementXTextTag)));
      break;
    case ELEMENT_INLINE_TEXT:
      element = fml::AdoptRef<TextElement>(
          new TextElement(nullptr, BASE_STATIC_STRING(kElementTextTag)));
      break;
    case ELEMENT_X_INLINE_TEXT:
      element = fml::AdoptRef<TextElement>(
          new TextElement(nullptr, BASE_STATIC_STRING(kElementXTextTag)));
      break;
    case ELEMENT_RAW_TEXT:
      element = fml::AdoptRef<RawTextElement>(new RawTextElement(nullptr));
      break;
    case ELEMENT_SCROLL_VIEW:
      element = fml::AdoptRef<ScrollElement>(new ScrollElement(
          nullptr, BASE_STATIC_STRING(kElementScrollViewTag)));
      break;
    case ELEMENT_X_SCROLL_VIEW:
      element = fml::AdoptRef<ScrollElement>(new ScrollElement(
          nullptr, BASE_STATIC_STRING(kElementXScrollViewTag)));
      break;
    case ELEMENT_X_NESTED_SCROLL_VIEW:
      element = fml::AdoptRef<ScrollElement>(new ScrollElement(
          nullptr, BASE_STATIC_STRING(kElementXNestedScrollViewTag)));
      break;
    case ELEMENT_X_SCROLL_VIEW_ORIGIN:
      element = fml::AdoptRef<ScrollElement>(new ScrollElement(
          nullptr, BASE_STATIC_STRING(kElementXScrollViewOriginTag)));
      break;
    case ELEMENT_LIST:
      element = fml::AdoptRef<ListElement>(
          new ListElement(nullptr, BASE_STATIC_STRING(kElementListTag),
                          lepus::Value(), lepus::Value(), lepus::Value()));
      break;
    case ELEMENT_NONE:
      element = fml::AdoptRef<NoneElement>(new NoneElement(nullptr));
      break;
    case ELEMENT_WRAPPER:
      element = fml::AdoptRef<WrapperElement>(new WrapperElement(nullptr));
      break;
    case ELEMENT_COMPONENT: {
      base::String empty_string;
      // When constructing the component element, the component ID, CSS ID,
      // and path cannot be obtained yet, so default values are assigned
      // initially. Later, during the decoding of the built-in attribute
      // section, these values within the component element will be updated.
      element = fml::AdoptRef<ComponentElement>(
          new ComponentElement(nullptr, empty_string, -1,
                               BASE_STATIC_STRING(tasm::DEFAULT_ENTRY_NAME),
                               empty_string, empty_string));
      break;
    }
    case ELEMENT_PAGE:
      // When constructing the page element, the component ID and CSS ID
      // cannot be obtained yet, so default values are assigned initially.
      // Later, during the decoding of the built-in attribute section, these
      // values within the page element will be updated.
      element = fml::AdoptRef<PageElement>(
          new PageElement(nullptr, base::String(), -1));
      break;
    default:
      element = fml::AdoptRef<Element>(new Element(nullptr, raw_tag));
  }
  return element;
}

fml::RefPtr<Element> ElementManager::CreateFiberNode(const base::String &tag) {
  auto res = fml::AdoptRef<Element>(new Element(this, tag));
  return res;
}

fml::RefPtr<PageElement> ElementManager::CreateFiberPage(
    const base::String &component_id, int32_t css_id) {
  return fml::AdoptRef<PageElement>(
      new PageElement(this, component_id, css_id));
}

fml::RefPtr<ComponentElement> ElementManager::CreateFiberComponent(
    const base::String &component_id, int32_t css_id,
    const base::String &entry_name, const base::String &name,
    const base::String &path) {
  auto res = fml::AdoptRef<ComponentElement>(
      new ComponentElement(this, component_id, css_id, entry_name, name, path));
  return res;
}

fml::RefPtr<ViewElement> ElementManager::CreateFiberView() {
  auto res = fml::AdoptRef<ViewElement>(new ViewElement(this));
  return res;
}

fml::RefPtr<ModifierElement> ElementManager::CreateFiberModifierElement() {
  return fml::AdoptRef<ModifierElement>(new ModifierElement(this));
}

fml::RefPtr<ImageElement> ElementManager::CreateFiberImage(
    const base::String &tag) {
  auto res = fml::AdoptRef<ImageElement>(new ImageElement(this, tag));
  return res;
}

fml::RefPtr<TextElement> ElementManager::CreateFiberText(
    const base::String &tag) {
  auto res = fml::AdoptRef<TextElement>(new TextElement(this, tag));
  return res;
}

fml::RefPtr<RawTextElement> ElementManager::CreateFiberRawText() {
  return fml::AdoptRef<RawTextElement>(new RawTextElement(this));
}

fml::RefPtr<ScrollElement> ElementManager::CreateFiberScrollView(
    const base::String &tag) {
  auto res = fml::AdoptRef<ScrollElement>(new ScrollElement(this, tag));
  return res;
}

fml::RefPtr<ListElement> ElementManager::CreateFiberList(
    tasm::TemplateAssembler *tasm, const base::String &tag,
    const lepus::Value &component_at_index,
    const lepus::Value &enqueue_component,
    const lepus::Value &component_at_indexes) {
  auto res = fml::AdoptRef<ListElement>(new ListElement(
      this, tag, component_at_index, enqueue_component, component_at_indexes));
  res->set_tasm(tasm);
  return res;
}

fml::RefPtr<NoneElement> ElementManager::CreateFiberNoneElement() {
  auto res = fml::AdoptRef<NoneElement>(new NoneElement(this));
  return res;
}

fml::RefPtr<WrapperElement> ElementManager::CreateFiberWrapperElement() {
  auto res = fml::AdoptRef<WrapperElement>(new WrapperElement(this));
  return res;
}

fml::RefPtr<FrameElement> ElementManager::CreateFiberFrame() {
  auto res = fml::AdoptRef<FrameElement>(new FrameElement(this));
  return res;
}

void ElementManager::TickLayout(
    const std::shared_ptr<PipelineOptions> &options) {
  if (layout_tick_ == nullptr) {
    return;
  }
  layout_tick_(options);
}

void ElementManager::TickListIfNeeded(
    const std::shared_ptr<PipelineOptions> &options) {
  for (auto id : options->updated_list_elements_) {
    if (auto *node = node_manager_->Get(id); node) {
      node->OnListElementUpdated(options);
    }
  }

  if (options->list_id_ != 0 && options->operation_id != 0 &&
      options->list_comp_id_ != 0) {
    auto *list_node = node_manager_->Get(options->list_id_);
    auto *component_node = node_manager_->Get(options->list_comp_id_);
    if (list_node) {
      list_node->OnComponentFinished(component_node, options);
    }
  } else if (options->list_id_ != 0 && !options->operation_ids_.empty() &&
             !options->list_item_ids_.empty() &&
             options->operation_ids_.size() == options->list_item_ids_.size()) {
    auto *list_element = node_manager_->Get(options->list_id_);
    if (list_element) {
      list_element->OnListItemBatchFinished(options);
    }
  }
  FlushPendingListItemUpdates(options);
}

void ElementManager::FlushPendingListItemUpdates(
    const std::shared_ptr<PipelineOptions> &options) {
  if (options->list_item_updates_.empty()) {
    return;
  }
  // Completing a binding can render more items. Detach this batch before any
  // callbacks so reentrant pipelines cannot consume it twice.
  std::vector<PipelineOptions::ListItemUpdate> updates;
  updates.swap(options->list_item_updates_);
  if (updates.size() == 1) {
    const auto &update = updates.front();
    if (auto *list = node_manager_->Get(update.list_id); list) {
      auto item_options = std::make_shared<PipelineOptions>(*options);
      item_options->ResetListRelatedFlag();
      item_options->list_id_ = update.list_id;
      item_options->list_comp_id_ = update.item_id;
      item_options->operation_id = update.operation_id;
      list->OnComponentFinished(node_manager_->Get(update.item_id),
                                item_options);
    }
    return;
  }
  std::unordered_map<int32_t, std::shared_ptr<PipelineOptions>> batches;
  std::vector<int32_t> list_order;
  for (const auto &update : updates) {
    auto &batch = batches[update.list_id];
    if (!batch) {
      batch = std::make_shared<PipelineOptions>(*options);
      batch->ResetListRelatedFlag();
      batch->list_id_ = update.list_id;
      list_order.push_back(update.list_id);
    }
    batch->operation_ids_.push_back(update.operation_id);
    batch->list_item_ids_.push_back(update.item_id);
  }
  for (auto list_id : list_order) {
    if (auto *list = node_manager_->Get(list_id); list) {
      const auto &batch = batches.at(list_id);
      if (batch->operation_ids_.size() == 1) {
        batch->operation_id = batch->operation_ids_.front();
        batch->list_comp_id_ = batch->list_item_ids_.front();
        batch->operation_ids_.clear();
        batch->list_item_ids_.clear();
        list->OnComponentFinished(node_manager_->Get(batch->list_comp_id_),
                                  batch);
      } else {
        list->OnListItemBatchFinished(batch);
      }
    }
  }
}

void ElementManager::OnPatchFinish(std::shared_ptr<PipelineOptions> &option,
                                   Element *element) {
  if (element == nullptr) {
    element = static_cast<Element *>(root());
  }
  if (!element) {
    LOGE(GetLogContext()
         << " ElementManager::OnPatchFinish failed since element is nullptr.");
    return;
  }

  // Since OnPatchFinish can be called nestedly, memory collection only needs to
  // be triggered once at the outermost call. Therefore, is_memory_collecting_
  // is used here to avoid repeated triggers.
  bool should_collect_memory = ShouldCollectMemory();
  if (should_collect_memory) {
    is_memory_collecting_ = true;
  }
  base::MoveOnlyClosure<void, bool> patch_finish_callback =
      [&option, this](bool has_patch) {
        if (has_patch) {
          TickLayout(option);
        }
      };
  // in fiber, do element style resolve and request layout;
  OnPatchFinishForFiber(option, std::move(patch_finish_callback), element);

  // TODO(@limeng.amer): Move this to Pipeline Lifecycle Observer if provided;
  if (should_collect_memory) {
    if (!option->enable_unified_pixel_pipeline && delegate_) {
      int32_t count = static_cast<int32_t>(node_manager()->NodeCount());
      int64_t mem_size_bytes = node_manager()->GetTotalMemoryUsage();
      delegate_->ReportElementMemoryInfo(mem_size_bytes, count);
    }
    is_memory_collecting_ = false;
  }
}

void ElementManager::ResolveStyle(std::shared_ptr<PipelineOptions> &option,
                                  int32_t target_node) {
  Element *element = nullptr;
  if (target_node == PipelineOptions::kInvalidTargetNodeId) {
    element = static_cast<Element *>(root());
  } else {
    element = node_manager()->Get(target_node);
    if (element == nullptr) {
      LOGE(GetLogContext()
           << " ElementManager::ResolveStyle failed since target node is gone, "
              "id:"
           << target_node);
      return;
    }
  }
  if (!element) {
    LOGE(GetLogContext()
         << " ElementManager::OnPatchFinish failed since element is nullptr.");
    return;
  }
  base::MoveOnlyClosure<void, bool> patch_finish_callback =
      [&option](bool has_patch) {
        if (has_patch) {
          option->layout_requested = true;
        } else {
          option->layout_requested = false;
        }
      };
  // in fiber, do element style resolve and request layout;
  OnPatchFinishForFiber(option, std::move(patch_finish_callback), element);
}

void ElementManager::OnPatchFinishForFiber(
    std::shared_ptr<PipelineOptions> &options,
    base::MoveOnlyClosure<void, bool> patch_finish_callback, Element *element) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_ON_PATCH_FINISH_FOR_FIBER);
  if (options->need_timestamps && EnableEventReporter()) {
    report::EventTracker::UpdateGenericInfo(
        instance_id_, "dom_size", static_cast<int64_t>(element_count_.load()));

    painting_context()->MarkUIOperationQueueFlushTiming(
        tasm::timing::kPaintingUiOperationExecuteStart, options->pipeline_id);
    // In RadonDiff-Fiber arch, we have marked resolve start at RadonPage
    // dispatch stage by now.
    // TODO(kechenglong): unify kResolveStart timing for radon & fiber arch.
    if (element->IsFiberArch()) {
      tasm::TimingCollector::Instance()->Mark(tasm::timing::kResolveStart);
    }
  }

  if (options->render_for_recreate_engine) {
    painting_context()->MarkUIOperationQueueFlushForRecreateEngine(true);
  }

  if (options->enable_report_list_item_life_statistic_ &&
      options->IsRenderListItem()) {
    options->list_item_life_option_.start_dispatch_time_ =
        base::CurrentTimeMicroseconds();
  }

  if (options->force_update_style_sheet_) {
    // When force_update_style_sheet_ is true, need recursively traverse the
    // entire tree to mark dirty and reset style sheet.
    element->ApplyFunctionRecursive([](Element *element) {
      element->ResetStyleSheet();
      element->MarkStyleDirty();
    });
  } else if (options->force_resolve_style_) {
    // When force_resolve_style_ is true, need recursively traverse the entire
    // tree to mark dirty.
    element->MarkStyleDirty(true);
  }
  if (options->is_reload_template && config_ &&
      config_->GetEnableReloadLifecycle()) {
    element->ApplyFunctionRecursive(
        [](Element *element) { element->onNodeReload(); });
    catalyzer_->painting_context()->UpdateNodeReloadPatching();
  }
  need_layout_ |= ResolveSubtree(element);

  BindTimingFlagToPipelineOptions(options);

  if (options->need_timestamps) {
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kResolveEnd);
  }
  if (options->enable_report_list_item_life_statistic_ &&
      options->IsRenderListItem()) {
    options->list_item_life_option_.end_dispatch_time_ =
        base::CurrentTimeMicroseconds();
  }

  PatchEventRelatedInfo();
  if (root() && root()->EnableFragmentLayerRender()) {
    root()->element_container()->FinishTasmOperation(options);
  } else {
    catalyzer_->painting_context()->FinishTasmOperation(options);
  }

  // Flush dirty stacking contexts before branching so NoPatch repaints also
  // see up-to-date sort orders and drawing offsets.
  UpdateDirtyStackingContexts();

  // if flush_option do not need layout or options do not need layout, skip
  // layout.
  if ((!need_layout_ || !options->trigger_layout_) &&
      !options->render_for_recreate_engine) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY,
                ELEMENT_MANAGER_ON_PATCH_FINISH_FIBER_NO_PATCH);
    LOGI("ElementManager::OnPatchFinishForFiber NoPatch!");

    // When list render a child which is obtained from pool, it may has no patch
    // and don't trigger layout, so we need to invoke OnComponentFinish to
    // notify list that child has been rendered.
    OnListComponentUpdated(options);
    if ((need_repaint_.load(std::memory_order_relaxed) ||
         NeedReconstructEventTargetTreeForExposure()) &&
        root() && root()->EnableFragmentLayerRender()) {
      Repaint();
    }
    if (root() && (root()->EnableFragmentLayerRender() ||
                   root()->EnableLayoutInElementMode())) {
      root()->element_container()->FinishLayoutOperation(options);
    } else {
      catalyzer_->painting_context()->FinishLayoutOperation(options);
    }
    // Reuse without a patch completes setup after UI work, without a new draw.
    if (options->is_reuse_engine && options->need_timestamps) {
      const auto timestamp = base::CurrentSystemTimeMicroseconds();
      auto *timing_collector = tasm::TimingCollector::Instance();
      timing_collector->Mark(tasm::timing::kLayoutStart, timestamp);
      timing_collector->Mark(tasm::timing::kLayoutEnd, timestamp);
      // Complete only this pipeline instead of waiting for a real paint.
      for (const auto *key :
           {tasm::timing::kLayoutUiOperationExecuteEnd, tasm::timing::kPaintEnd,
            tasm::timing::kPipelineEnd}) {
        painting_context()->MarkUIOperationQueueFlushTiming(
            key, options->pipeline_id);
      }
    }
    if (root() && (root()->EnableFragmentLayerRender() ||
                   root()->EnableLayoutInElementMode())) {
      // NoPatch skips layout, but still enqueues completion operations.
      // Embedded mode skips LynxEngine::Flush(), so flush here to publish
      // pending operations and notify async queue waiters. Otherwise a
      // subsequent syncFlush can time out despite rendering being finished.
      root()->element_container()->Flush();
    }
    delegate_->OnUpdateDataWithoutChange();
    patch_finish_callback(false);
  } else {
    LOGI("ElementManager::OnPatchFinishForFiber WithPatch!");
    if (need_layout_ && !(options->has_layout)) {
      options->has_layout = need_layout_;
    }
    patch_finish_callback(true);
    need_layout_ = false;
  }

  // Only when the root node of FlushActionsAsRoot is a direct child of the
  // list, calling FlushImmediately ensures that the generated operation can be
  // executed immediately.
  if (element != nullptr && element->is_list_item()) {
    painting_context()->FlushImmediately();
  }
}

bool ElementManager::ResolveSubtree(Element *root) {
  base::AutoReset<bool> layout_request(&need_layout_, need_layout_);
  FirePostMTSRenderTasks();
  // A PageElement flushes its own subtree even when its parent is dirty.
  // Let the selected element decide whether to walk up to an ancestor.
  root->FlushActionsAsRoot();
  return need_layout_;
}

void ElementManager::ResolveSubtreeForLayout(Element *root,
                                             bool prepare_for_layout) {
  // Subtree resolve waits for the parallel style work it submits.
  base::AutoReset<bool> suppress_host_layout(&suppress_host_layout_, true);
  base::AutoReset<bool> layout_request(&need_layout_, need_layout_);
  ResolveSubtree(root);
  if (prepare_for_layout) {
    root->DispatchLayoutBeforeRecursively();
  }
}

void ElementManager::Repaint() {
  UpdateDirtyStackingContexts();
  need_repaint_.store(false, std::memory_order_relaxed);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_REPAINT);
  auto *native_context = painting_context()->impl()->CastToNativeCtx();
  DCHECK(native_context != nullptr);
  auto *root_fragment = root()->element_container()->CastToFragment();
  {
    NativePaintingContext::ScopedDisplayListBatch display_list_batch(
        native_context, root_fragment->PlatformLayerCount());
    root_fragment->Draw();
  }
  // Native children are attached while applying display lists. Publish ready
  // callbacks only after the complete batch has been submitted.
  painting_context()->UpdateNodeReadyPatching();
}

void ElementManager::UpdateDirtyStackingContexts() {
  if (dirty_stacking_contexts_.empty()) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_UPDATE_Z_INDEX_LIST);
  auto contexts = std::move(dirty_stacking_contexts_);
  dirty_stacking_contexts_.clear();
  for (const auto &context : contexts) {
    context->UpdateZIndexList();
  }
}

void ElementManager::EnqueueLevelOrderTask(
    base::OnceTaskRefptr<std::list<ParallelFlushReturn>> task) {
  level_order_task_queue_.Push(std::move(task));
}

void ElementManager::FlushLevelOrderTasks() {
  while (!level_order_task_queue_.Empty()) {
    auto iter = level_order_task_queue_.ReversePopAll();
    for (auto &task : iter) {
      task->Run();
      {
        std::list<ParallelFlushReturn> future_tasks = task->GetFuture().get();
        for (auto &future_task : future_tasks) {
          future_task();
        }
      }
    }
  }
}

int32_t ElementManager::GenerateElementID() { return element_id_++; }

uint32_t ElementManager::GenerateGlobalInsertionOrder() {
  return ++next_global_insertion_order_;
}

void ElementManager::ReuseElementID(int32_t reuse_id) {
  element_id_ = element_id_ > reuse_id ? element_id_ : reuse_id + 1;
}

void ElementManager::RecordComponent(const std::string &id, Element *node) {
  if (component_manager_) {
    component_manager_->Record(id, node);
  }
}

void ElementManager::EraseComponentRecord(const std::string &id,
                                          Element *node) {
  if (component_manager_) {
    component_manager_->Erase(id, node);
  }
}

Element *ElementManager::GetComponent(const std::string &id) {
  if (id.empty() || id == PAGE_ID) {
    if (fiber_page_) {
      return fiber_page_.get();
    }
  }
  if (component_manager_) {
    return component_manager_->Get(id);
  }
  return nullptr;
}

void ElementManager::OnListComponentUpdated(
    const std::shared_ptr<PipelineOptions> &options) {
  if (options->operation_id != 0 && options->list_id_ != 0 &&
      options->list_comp_id_ != 0 && node_manager_) {
    Element *list = node_manager_->Get(options->list_id_);
    Element *component = node_manager_->Get(options->list_comp_id_);
    if (list && list->DisableListPlatformImplementation() && component) {
      list->OnComponentFinished(component, options);
    }
  }
}

void ElementManager::OnErrorOccurred(base::LynxError error) {
  delegate_->OnErrorOccurred(std::move(error));
}

bool ElementManager::CSSFragmentParsingOnTASMWorkerMTSRender() {
  return css_fragment_parsing_tasm_worker_thread_;
}

namespace {
void ClearExtremeParsedStylesRecursively(Element *cur) {
  cur->ClearExtremeParsedStyles();
  for (auto &child : cur->children()) {
    ClearExtremeParsedStylesRecursively(child.get());
  }
}
}  // namespace

void ElementManager::ClearExtremeParsedStyles() {
  if (likely(root_)) {
    ClearExtremeParsedStylesRecursively(root());
  }
}

void ElementManager::SetPageOptions(const PageOptions &options) {
  page_options_ = options;

  // If enable fragment layer render, default enable native list.
  enable_native_list_ |= page_options_.IsFragmentLayerRender();
}

void ElementManager::ScheduleLayout() {
  if (suppress_host_layout_) return;
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_MANAGER_SCHEDULE_LAYOUT);
  if (platform_layout_context_) {
    platform_layout_context_->ScheduleLayout();
  }
}

void ElementManager::SetEnableParallelElement(bool value) {
  enable_parallel_element_ = value;
  if (enable_parallel_element_ &&
      (thread_strategy_ == base::ThreadStrategyForRendering::ALL_ON_UI ||
       thread_strategy_ == base::ThreadStrategyForRendering::MOST_ON_TASM)) {
    parallel_with_sync_layout_ = true;
  }
}

}  // namespace tasm
}  // namespace lynx

// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <stack>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/include/algorithm.h"
#include "base/include/compiler_specific.h"
#include "base/include/path_utils.h"
#include "base/include/timer/time_utils.h"
#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_defines.h"
#include "base/trace/native/trace_event.h"
#include "core/animation/animation.h"
#include "core/event/event.h"
#include "core/renderer/css/computed_css_style_css_text_helper.h"
#include "core/renderer/css/css_color.h"
#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/css_property_bitset.h"
#include "core/renderer/css/css_utils.h"
#include "core/renderer/css/css_value.h"
#include "core/renderer/css/dynamic_direction_styles_manager.h"
#include "core/renderer/css/layout_property.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/parser/length_handler.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/element_manager_delegate.h"
#include "core/renderer/dom/fiber/block_element.h"
#include "core/renderer/dom/fiber/component_element.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/list_element.h"
#include "core/renderer/dom/fiber/list_item_scheduler_adapter.h"
#include "core/renderer/dom/fiber/none_element.h"
#include "core/renderer/dom/fiber/platform_layout_function_wrapper.h"
#include "core/renderer/dom/fiber/pseudo_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/tree_resolver.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/fragment/list_item_fragment_behavior.h"
#include "core/renderer/dom/fragment/platform_extended_fragment_behavior.h"
#include "core/renderer/dom/layout_bundle.h"
#include "core/renderer/dom/list_component_info.h"
#include "core/renderer/dom/style_resolver.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/renderer/dom/vdom/radon/node_selector.h"
#include "core/renderer/dom/vdom/radon/radon_node.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/events/events.h"
#include "core/renderer/events/touch_event_handler.h"
#include "core/renderer/page_proxy.h"
#include "core/renderer/pipeline/pipeline_context.h"
#include "core/renderer/simple_styling/style_object.h"
#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/style/default_layout_style.h"
#include "core/renderer/starlight/types/layout_attribute.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/renderer/utils/prop_bundle_style_writer.h"
#include "core/renderer/utils/value_utils.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/js/bindings/java_script_element.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/runtime/lepusng/napi/worklet/napi_func_callback.h"
#include "core/runtime/mts_context.h"

#if ENABLE_LEPUSNG_WORKLET
#include "core/renderer/worklet/lepus_raf_handler.h"
#include "core/runtime/lepusng/napi/worklet/napi_func_callback.h"
#endif
#include "core/services/event_report/event_tracker.h"
#include "core/services/feature_count/feature_counter.h"
#include "core/services/feature_count/global_feature_counter.h"
#if ENABLE_TESTBENCH_REPLAY
#include "core/services/replay/replay_controller.h"
#endif
#include "core/shell/runtime/mts/mts_runtime.h"
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx {
namespace tasm {

namespace {
template <typename T>
void PushBackUnique(std::vector<T> &values, const T &value) {
  if (std::find(values.begin(), values.end(), value) == values.end()) {
    values.push_back(value);
  }
}

template <typename T>
void EraseValue(std::vector<T> &values, const T &value) {
  values.erase(std::remove(values.begin(), values.end(), value), values.end());
}

#if ENABLE_TESTBENCH_REPLAY
void RecordRefactoredEventForReplay(const char *prefix,
                                    event::Event *dispatched_event,
                                    const lepus::Value &info) {
  if (dispatched_event == nullptr) {
    return;
  }

  const char *event_type = nullptr;
  switch (dispatched_event->event_type()) {
    case event::Event::EventType::kTouchEvent:
      event_type = "TouchEvent";
      break;
    case event::Event::EventType::kMouseEvent:
    case event::Event::EventType::kKeyboardEvent:
    case event::Event::EventType::kWheelEvent:
    case event::Event::EventType::kBubbleEvent:
      event_type = "BubbleEvent";
      break;
    case event::Event::EventType::kCustomEvent:
      if (dispatched_event->from_frontend()) {
        return;
      }
      event_type = "CustomEvent";
      break;
    default:
      return;
  }
  replay::ReplayController::SendFileByAgent(
      std::string(prefix) + event_type,
      replay::ReplayController::ConvertEventInfo(info));
}
#endif

void MergeAnimationSampleForNewPipeline(
    animation::AnimationSampleForNewPipeline &target,
    animation::AnimationSampleForNewPipeline sample) {
  if (sample.empty()) {
    return;
  }
  if (target.empty()) {
    target = std::move(sample);
    return;
  }
  for (const auto &[id, value] : sample.property_overrides) {
    target.property_overrides.insert_or_assign(id, value);
    EraseValue(target.property_resets, id);
  }
  for (const auto &[key, value] : sample.custom_property_overrides) {
    target.custom_property_overrides.insert_or_assign(key, value);
    EraseValue(target.custom_property_resets, key);
  }
  for (const auto &id : sample.property_resets) {
    target.property_overrides.erase(id);
    PushBackUnique(target.property_resets, id);
  }
  for (const auto &key : sample.custom_property_resets) {
    target.custom_property_overrides.erase(key);
    PushBackUnique(target.custom_property_resets, key);
  }
  target.requires_base_style_rebuild |= sample.requires_base_style_rebuild;
}

void SuppressTransitionSampleForKeyframeOverrides(
    animation::AnimationSampleForNewPipeline &transition_sample,
    const animation::AnimationSampleForNewPipeline &keyframe_sample) {
  // CSS transitions do not contribute a value for a property currently
  // animated by CSS animations on the same element.
  for (const auto &entry : keyframe_sample.property_overrides) {
    const auto &id = entry.first;
    transition_sample.property_overrides.erase(id);
    EraseValue(transition_sample.property_resets, id);
  }
  for (const auto &entry : keyframe_sample.custom_property_overrides) {
    const auto &key = entry.first;
    transition_sample.custom_property_overrides.erase(key);
    EraseValue(transition_sample.custom_property_resets, key);
  }
}

void ApplyAnimationPropertyResetsToResolvedInputs(
    const starlight::ComputedCSSStyle &base_style,
    const std::vector<CSSPropertyID> &property_resets,
    StyleMap &resolved_style_map, CSSIDBitset &variable_dependent_ids) {
  if (property_resets.empty()) {
    return;
  }

  const auto &base_resolved_values = base_style.GetResolvedValues();
  for (const auto id : property_resets) {
    auto resolved_iter = resolved_style_map.find(id);
    if (resolved_iter == resolved_style_map.end()) {
      variable_dependent_ids.Reset(id);
      continue;
    }

    auto base_iter = base_resolved_values.find(id);
    if (base_iter == base_resolved_values.end() ||
        base_iter->second != resolved_iter->second) {
      resolved_style_map.erase(resolved_iter);
      variable_dependent_ids.Reset(id);
    }
  }
}

animation::AnimationSampleForNewPipeline
ResolveDirectionAwareKeyframeSampleForNewPipeline(
    animation::AnimationSampleForNewPipeline sample,
    starlight::DirectionType direction) {
  if (sample.property_overrides.empty() && sample.property_resets.empty()) {
    return sample;
  }

  StyleMap resolved_property_overrides;
  resolved_property_overrides.reserve(sample.property_overrides.size());
  for (const auto &[id, value] : sample.property_overrides) {
    resolved_property_overrides.insert_or_assign(
        ResolveDirectionAwareProperty(id, direction), value);
  }
  sample.property_overrides = std::move(resolved_property_overrides);

  std::vector<CSSPropertyID> resolved_property_resets;
  resolved_property_resets.reserve(sample.property_resets.size());
  for (const auto &id : sample.property_resets) {
    PushBackUnique(resolved_property_resets,
                   ResolveDirectionAwareProperty(id, direction));
  }
  sample.property_resets = std::move(resolved_property_resets);
  return sample;
}

void ApplyEventResult(fml::RefPtr<event::Event> event, EventResult result) {
  if (event == nullptr) {
    return;
  }
  if (static_cast<int>(result) &
      static_cast<int>(EventResult::kStopImmediatePropagationBit)) {
    event->set_is_stop_immediate_propagation(true);
  } else if (static_cast<int>(result) &
             static_cast<int>(EventResult::kStopPropagationBit)) {
    event->set_is_stop_propagation(true);
  }
}

bool IsTransitionRelevantLayoutOnlyStyle(CSSPropertyID id) {
  return LayoutProperty::IsLayoutOnly(id) &&
         animation::IsAnimatableProperty(id) &&
         starlight::ComputedCSSStyle::SupportsCanonicalComputedValue(id);
}

void ExtractTransitionRelevantLayoutOnlyStyles(
    const StyleMap &resolved_style_map,
    StyleMap &transition_relevant_layout_only_styles_for_new_pipeline) {
  transition_relevant_layout_only_styles_for_new_pipeline.clear();
  transition_relevant_layout_only_styles_for_new_pipeline.reserve(
      resolved_style_map.size());
  for (const auto &[id, value] : resolved_style_map) {
    if (IsTransitionRelevantLayoutOnlyStyle(id)) {
      transition_relevant_layout_only_styles_for_new_pipeline.insert_or_assign(
          id, value);
    }
  }
}

template <typename MapT>
bool OptionalMapNotEqual(const MapT *old_map, const MapT *new_map) {
  if ((old_map == nullptr) != (new_map == nullptr)) {
    return true;
  }
  if (old_map == nullptr) {
    return false;
  }
  return *old_map != *new_map;
}

bool CustomPropertiesChanged(const starlight::ComputedCSSStyle *old_style,
                             const starlight::ComputedCSSStyle &new_style) {
  if (old_style == nullptr) {
    return new_style.GetRawCustomProperties() != nullptr ||
           new_style.GetCustomProperties() != nullptr;
  }
  return OptionalMapNotEqual(old_style->GetRawCustomProperties(),
                             new_style.GetRawCustomProperties()) ||
         OptionalMapNotEqual(old_style->GetCustomProperties(),
                             new_style.GetCustomProperties());
}

void CollectDirtyNodeForList(int32_t impl_id, PipelineOptions *options) {
  if (impl_id != options->list_id_) {
    // Note: We should avoid adding the parent list node to
    // options->updated_list_elements_ when rendering a list item.
    options->updated_list_elements_.emplace_back(impl_id);
  }
}

}  // namespace

Element::NewPipelineDynamicStyleInputs
Element::BuildDynamicStyleInputsForNewPipeline(
    const starlight::ComputedCSSStyle &final_style,
    const StyleMap &explicit_resolved_style_map) const {
  NewPipelineDynamicStyleInputs result;
  result.resolved_style_map = explicit_resolved_style_map;

  if (!IsCSSInheritanceEnabled()) {
    return result;
  }

  const auto explicit_style_ids =
      CSSIDBitset::FromKeys(explicit_resolved_style_map);
  const auto &css_config = element_manager()->GetDynamicCSSConfigs();
  for (const auto &[id, value] : final_style.GetResolvedValues()) {
    if (id == kPropertyIDFontSize || explicit_style_ids.Has(id) ||
        !IsInheritable(id)) {
      continue;
    }

    const auto value_flags = DynamicCSSStylesManager::GetValueFlags(
        id, value, css_config.unify_vw_vh_behavior_,
        element_manager()->FixFilterDynamicUpdateBug());
    if (value_flags == 0) {
      continue;
    }

    result.resolved_style_map.insert_or_assign(id, value);
    result.inherited_dynamic_ids.Set(id);
    result.inherited_dynamic_flags |= value_flags;
  }
  return result;
}

void Element::NewPipelineStyleMutationPlan::AddUpdate(CSSPropertyID id,
                                                      const CSSValue &value) {
  update_values.insert_or_assign(id, value);
  update_ids.Set(id);
  reset_ids.Reset(id);
  source_changed = true;
}

void Element::NewPipelineStyleMutationPlan::AddReset(CSSPropertyID id) {
  update_values.erase(id);
  update_ids.Reset(id);
  reset_ids.Set(id);
  source_changed = true;
}

bool Element::NewPipelineStyleMutationPlan::HasOperations() const {
  return update_ids.HasAny() || reset_ids.HasAny();
}

bool Element::NewPipelineStyleMutationPlan::NeedsSemanticCommit() const {
  return source_changed || custom_properties_changed ||
         font_size_context_changed || root_font_size_context_changed;
}

Element::NewPipelineStyleResolveResult Element::ResolveComputedStyles(
    const starlight::ComputedCSSStyle *previous_final_style,
    double old_font_size, double old_root_font_size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_RESOLVE_COMPUTED_STYLES);
  const bool first_render = IsNewlyCreated();
  NewPipelineStyleResolveResult resolve_result;
  resolve_result.previous_final_style = previous_final_style;
  resolve_result.parent_inheritance_style = GetParentComputedCSSStyle();
  if (IsNewlyCreated()) {
    style_resolver_.ResolveBaseStyleInPlace(
        *platform_css_style_, resolve_result.parent_inheritance_style,
        previous_final_style, &resolve_result.resolved_style_map,
        &resolve_result.variable_dependent_ids);
  } else {
    resolve_result.owned_base_style = style_resolver_.ResolveBaseStyle(
        resolve_result.parent_inheritance_style, previous_final_style,
        &resolve_result.resolved_style_map,
        &resolve_result.variable_dependent_ids);
  }

  auto *resolved_base_style = first_render
                                  ? platform_css_style_.get()
                                  : resolve_result.owned_base_style.get();
  if (UpdateAuthorAnimationDataForNewPipeline(*resolved_base_style) &&
      HasImperativeAnimations()) {
    ClearImperativeAnimationsForStyleAnimationUpdate();
  } else if (HasImperativeAnimations()) {
    ReplayImperativeAnimationsToStyle(*resolved_base_style);
  }
  const auto new_base_font_size = resolved_base_style->GetFontSize();
  const auto new_base_root_font_size = resolved_base_style->GetRootFontSize();
  const bool base_font_size_changed = base::FloatsNotEqual(
      first_render ? old_font_size : previous_final_style->GetFontSize(),
      new_base_font_size);
  const bool base_root_font_size_changed = base::FloatsNotEqual(
      first_render ? old_root_font_size
                   : previous_final_style->GetRootFontSize(),
      new_base_root_font_size);
  ExtractTransitionRelevantLayoutOnlyStyles(
      resolve_result.resolved_style_map,
      resolve_result.underlying_layout_only_styles);

  resolve_result.animation_sample = SampleAnimationOverridesForNewPipeline(
      *resolved_base_style, base_font_size_changed, base_root_font_size_changed,
      resolve_result.underlying_layout_only_styles,
      resolve_result.previous_final_style);
  const auto sample_analysis =
      AnalyzeAnimationSampleForNewPipeline(resolve_result.animation_sample);
  if (sample_analysis.has_style_effects) {
    if (first_render) {
      resolve_result.owned_base_style =
          std::make_unique<starlight::ComputedCSSStyle>(*platform_css_style_);
      resolve_result.owned_base_style->CopyFrom(*platform_css_style_);
      resolved_base_style = resolve_result.owned_base_style.get();
    }
    resolve_result.owned_final_style =
        BuildFinalStyleFromAnimationSampleForNewPipeline(
            *resolved_base_style, resolve_result.parent_inheritance_style,
            resolve_result.previous_final_style,
            resolve_result.animation_sample, resolve_result.resolved_style_map,
            resolve_result.variable_dependent_ids);
  }
  resolve_result.BindResolvedStyles(platform_css_style_.get());
  return resolve_result;
}

animation::AnimationSampleForNewPipeline
Element::SampleAnimationOverridesForNewPipeline(
    starlight::ComputedCSSStyle &new_base_style, bool base_font_size_changed,
    bool base_root_font_size_changed,
    const StyleMap &new_underlying_layout_only_styles,
    const starlight::ComputedCSSStyle *&previous_final_style) {
  if (!use_cpp_animation_builder()) {
    return {};
  }

  const auto *previous_base_style = base_css_style_.get();
  if (previous_base_style == nullptr) {
    previous_base_style = previous_final_style;
  }
  if (previous_base_style == nullptr) {
    return {};
  }

  if (css_transition_manager_ == nullptr && new_base_style.HasTransition()) {
    css_transition_manager_ =
        std::make_unique<animation::CSSTransitionManager>(this);
  }

  base::Vector<starlight::AnimationData> *animation_data = nullptr;
  if (css_keyframe_manager_ != nullptr || new_base_style.HasAnimation()) {
    animation_data = &new_base_style.animation_data();
  }
  if (css_keyframe_manager_ == nullptr && animation_data != nullptr &&
      !animation_data->empty()) {
    css_keyframe_manager_ =
        std::make_unique<animation::CSSKeyframeManager>(this);
  }
  const bool force_rebuild_keyframes = needs_keyframe_effect_rebuild_;
  if (css_keyframe_manager_ == nullptr && has_keyframe_props_changed_) {
    has_keyframe_props_changed_ = false;
    needs_keyframe_effect_rebuild_ = false;
  }
  if (css_transition_manager_ == nullptr && css_keyframe_manager_ == nullptr) {
    return {};
  }

  auto sample_time_for_new_pipeline = TakeAnimationSampleTimeForNewPipeline();
  auto sample_time = sample_time_for_new_pipeline.has_value()
                         ? *sample_time_for_new_pipeline
                         : animation::Animation::GetAnimationDummyStartTime();
  animation::AnimationSampleForNewPipeline animation_sample;
  std::unique_ptr<starlight::ComputedCSSStyle> committed_style_for_sampling;
  if (base_font_size_changed || base_root_font_size_changed) {
    committed_style_for_sampling = std::move(platform_css_style_);
    platform_css_style_ =
        std::make_unique<starlight::ComputedCSSStyle>(new_base_style);
    platform_css_style_->CopyFrom(new_base_style);
    uint32_t unit_update_mask = 0;
    if (base_font_size_changed) {
      unit_update_mask |= DynamicCSSStylesManager::kUpdateEm;
    }
    if (base_root_font_size_changed) {
      unit_update_mask |= DynamicCSSStylesManager::kUpdateRem;
    }
    NotifyUnitValuesUpdatedToAnimation(unit_update_mask);
  }

  if (css_keyframe_manager_ != nullptr) {
    css_keyframe_manager_->SyncAnimationDataForNewPipeline(
        *animation_data, force_rebuild_keyframes,
        &new_base_style.GetResolvedValues(), &new_underlying_layout_only_styles,
        new_base_style.GetCustomProperties(), &new_base_style);
    if (has_keyframe_props_changed_) {
      has_keyframe_props_changed_ = false;
      needs_keyframe_effect_rebuild_ = false;
    }
    if (css_transition_manager_) {
      css_transition_manager_->DropPendingKeyframeRestores(
          *css_keyframe_manager_);
    }
    auto keyframe_sample =
        css_keyframe_manager_->CollectAnimationUpdatesForNewPipeline(
            sample_time);
    keyframe_sample = ResolveDirectionAwareKeyframeSampleForNewPipeline(
        std::move(keyframe_sample), new_base_style.GetDirection());
    MergeAnimationSampleForNewPipeline(animation_sample,
                                       std::move(keyframe_sample));
  }

  if (css_transition_manager_ != nullptr) {
    const StyleMap empty_underlying_layout_only_styles;
    const StyleMap *committed_underlying_layout_only_styles =
        committed_underlying_layout_only_styles_for_new_pipeline_.get();
    css_transition_manager_->UpdateTransitionsForNewPipeline(
        *previous_base_style, *previous_final_style, new_base_style,
        committed_underlying_layout_only_styles != nullptr
            ? *committed_underlying_layout_only_styles
            : empty_underlying_layout_only_styles,
        new_underlying_layout_only_styles, animation_sample.property_overrides,
        css_keyframe_manager_.get());
    auto transition_sample =
        css_transition_manager_->CollectTransitionUpdatesForNewPipeline(
            sample_time);
    SuppressTransitionSampleForKeyframeOverrides(transition_sample,
                                                 animation_sample);
    MergeAnimationSampleForNewPipeline(animation_sample,
                                       std::move(transition_sample));
  }

  if (committed_style_for_sampling != nullptr) {
    previous_final_style = committed_style_for_sampling.get();
    platform_css_style_ = std::move(committed_style_for_sampling);
  }
  return animation_sample;
}

std::unique_ptr<starlight::ComputedCSSStyle>
Element::BuildFinalStyleFromAnimationSampleForNewPipeline(
    const starlight::ComputedCSSStyle &base_style,
    const starlight::ComputedCSSStyle *parent_style,
    const starlight::ComputedCSSStyle *previous_final_style,
    const animation::AnimationSampleForNewPipeline &animation_sample,
    StyleMap &resolved_style_map, CSSIDBitset &variable_dependent_ids) {
  const auto sample_analysis =
      AnalyzeAnimationSampleForNewPipeline(animation_sample);
  const StyleMap *animated_property_overrides =
      animation_sample.property_overrides.empty()
          ? nullptr
          : &animation_sample.property_overrides;
  if (!sample_analysis.changes_resolve_context) {
    ApplyAnimationPropertyResetsToResolvedInputs(
        base_style, animation_sample.property_resets, resolved_style_map,
        variable_dependent_ids);
    return style_resolver_.BuildFinalStyleFromBaseFastPath(
        base_style, animated_property_overrides, &resolved_style_map,
        &variable_dependent_ids);
  }

  const CustomPropertiesMap *animated_custom_properties =
      animation_sample.custom_property_overrides.empty()
          ? nullptr
          : &animation_sample.custom_property_overrides;
  return style_resolver_.RebuildFinalStyleFromParent(
      parent_style, previous_final_style, animated_custom_properties,
      animated_property_overrides, &resolved_style_map,
      &variable_dependent_ids);
}

Element::AnimationSampleAnalysisForNewPipeline
Element::AnalyzeAnimationSampleForNewPipeline(
    const animation::AnimationSampleForNewPipeline &animation_sample) {
  AnimationSampleAnalysisForNewPipeline analysis;
  analysis.has_style_effects =
      !animation_sample.property_overrides.empty() ||
      !animation_sample.custom_property_overrides.empty() ||
      !animation_sample.property_resets.empty() ||
      !animation_sample.custom_property_resets.empty() ||
      animation_sample.requires_base_style_rebuild;
  analysis.has_animated_font_size =
      animation_sample.property_overrides.find(kPropertyIDFontSize) !=
          animation_sample.property_overrides.end() ||
      std::find(animation_sample.property_resets.begin(),
                animation_sample.property_resets.end(),
                kPropertyIDFontSize) != animation_sample.property_resets.end();
  analysis.has_custom_property_effects =
      !animation_sample.custom_property_overrides.empty() ||
      !animation_sample.custom_property_resets.empty();
  analysis.changes_resolve_context =
      analysis.has_animated_font_size || analysis.has_custom_property_effects ||
      animation_sample.requires_base_style_rebuild;
  return analysis;
}

animation::AnimationEventRecordsForNewPipeline
Element::TakeAnimationEventsForNewPipeline() {
  animation::AnimationEventRecordsForNewPipeline event_records;
  auto append_event_records = [&event_records](auto *manager) {
    if (manager == nullptr) {
      return;
    }
    auto pending_event_records =
        manager->TakePendingAnimationEventsForNewPipeline();
    for (auto &event_record : pending_event_records) {
      event_records.push_back(std::move(event_record));
    }
  };
  append_event_records(css_keyframe_manager_.get());
  append_event_records(css_transition_manager_.get());
  return event_records;
}

bool Element::NeedsAnimationFrameForNewPipeline() const {
  if (!use_cpp_animation_builder()) {
    return false;
  }
  return (css_keyframe_manager_ != nullptr &&
          css_keyframe_manager_->NeedsFutureTickForNewPipeline()) ||
         (css_transition_manager_ != nullptr &&
          css_transition_manager_->NeedsFutureTickForNewPipeline());
}

Element::Element(ElementManager *manager, const base::String &tag)
    : Element(manager, tag, kInvalidCssId) {}

Element::Element(ElementManager *manager, const base::String &tag,
                 int32_t css_id)
    : Element(tag, manager, kInvalidNodeIndex) {
  TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSTRUCTOR, "tag",
                      tag.c_str(), "id", id_);
  dirty_ = kDirtyCreated;
  can_bind_initial_style_scope_ = manager != nullptr;
  css_id_ = css_id;
  InitLayoutBundle();
  SetAttributeHolder(fml::MakeRefCounted<AttributeHolder>(this));

  if (IsOverlay()) {
    can_has_layout_only_children_ = false;
  }

  if (manager == nullptr) {
    return;
  }

  // Set font scale and font size if needed.
  const auto &env_config = manager->GetLynxEnvConfig();

  computed_css_style()->SetFontScale(env_config.FontScale());
  if (Config::DefaultFontScale() != env_config.FontScale()) {
    SetComputedFontSize(env_config.PageDefaultFontSize(),
                        env_config.PageDefaultFontSize());
  }

  if (element_manager_->GetEnableStandardCSSSelector()) {
    MarkDirty(kDirtyStyle);
  }
}

void Element::FiberAddEvent(const base::String &type, const base::String &name,
                            const lepus::Value &callback,
                            const std::string &context_name,
                            runtime::MTSRuntime *lepus_context,
                            const lepus::Value &lepus_script) {
  auto event_options = GetEventListenerOptions(type);
  auto event_name = name.str();
  auto *manager = element_manager();
  const bool should_sync_listener =
      manager != nullptr && manager->EnableEventHandleRefactor();
  auto remove_event_listener =
      [this, &event_name,
       &event_options](event::ClosureEventListener::ClosureType closure_type) {
        RemoveEventListener(
            event_name, std::make_unique<event::ClosureEventListener>(
                            [](lepus::Value) {}, event_options, closure_type));
      };

  if (callback.IsEmpty()) {
    RemoveEvent(name, type);
    if (should_sync_listener) {
      remove_event_listener(event::ClosureEventListener::ClosureType::kJS);
      remove_event_listener(event::ClosureEventListener::ClosureType::kCore);
    }
    return;
  }

  if (callback.IsString()) {
    SetJSEventHandler(name, type, callback.String());
    if (should_sync_listener) {
      remove_event_listener(event::ClosureEventListener::ClosureType::kJS);
      AddJSEventListener(event_name, event_options, callback.StdString());
    }
    return;
  }

  if (callback.IsCallable()) {
    SetLepusEventHandler(name, type, lepus_script, callback);
    if (should_sync_listener) {
      remove_event_listener(event::ClosureEventListener::ClosureType::kCore);
#if ENABLE_LEPUSNG_WORKLET
      auto callback_value = callback;
      auto script_value = lepus_script;
      AddEventListener(
          event_name,
          std::make_unique<event::ClosureEventListener>(
              [element = this, callback_value,
               script_value](lepus::Value args) {
                const auto &args_array = args.Array();
                if (!args.IsArray() || args_array->size() != 3) {
                  return;
                }
                const auto &event_info = args_array->get(0);
                const auto &event_detail = args_array->get(1);
                auto event = fml::static_ref_ptr_cast<event::Event>(
                    args_array->get(2).RefCounted());
                const auto &event_info_array = event_info.Array();
                if (!event_info.IsArray() || event_info_array->size() != 3) {
                  return;
                }
                const auto &component_id = event_info_array->get(0).StdString();
                const auto &entry_name = event_info_array->get(1).StdString();
                int32_t element_id = event_info_array->get(2).Int32();
                auto *manager = element->element_manager();
                if (manager == nullptr) {
                  return;
                }

                auto current_option = std::make_shared<PipelineOptions>();
                EventResult result =
                    manager->FireElementWorkletAndRequestResolve(
                        component_id, entry_name, callback_value, script_value,
                        event_detail, element_id, current_option);
                ApplyEventResult(event, result);
#if ENABLE_TESTBENCH_REPLAY
                RecordRefactoredEventForReplay("Lepus", event.get(),
                                               event_detail);
#endif
              },
              event_options, event::ClosureEventListener::ClosureType::kCore));
#endif  // ENABLE_LEPUSNG_WORKLET
    }
    return;
  }

  if (callback.IsObject()) {
    BASE_STATIC_STRING_DECL(kType, "type");
    BASE_STATIC_STRING_DECL(kValue, "value");
    const auto &obj_type = callback.GetProperty(kType).StdString();
    const auto &value = callback.GetProperty(kValue);

    if (obj_type != tasm::kWorklet) {
      LOGW("FiberAddEvent's object callback type must be worklet.");
      return;
    }
    if (lepus_context != nullptr) {
      SetWorkletEventHandler(name, type, value, lepus_context);
    } else {
      SetWorkletEventHandler(name, type, value, context_name);
    }
    if (should_sync_listener) {
      auto worklet_value = value;
      remove_event_listener(event::ClosureEventListener::ClosureType::kCore);
      if (worklet_value.IsEmpty()) {
        return;
      }
      AddEventListener(
          event_name,
          std::make_unique<event::ClosureEventListener>(
              [element = this, context_name, lepus_context,
               worklet_value](lepus::Value args) {
                auto *manager = element->element_manager();
                if (manager == nullptr) {
                  return;
                }
                auto *context = lepus_context != nullptr
                                    ? lepus_context
                                    : manager->GetEntryRuntime(context_name);
                if (context == nullptr) {
                  return;
                }
                const auto &args_array = args.Array();
                if (!args.IsArray() || args_array->size() != 3) {
                  return;
                }
                const auto &event_detail = args_array->get(1);
                auto event = fml::static_ref_ptr_cast<event::Event>(
                    args_array->get(2).RefCounted());

                BASE_STATIC_STRING_DECL(kEntryFunction, "runWorklet");
                BASE_STATIC_STRING_DECL(kRunWorkletSource, "source");

                const auto worklet_function_value =
                    context->GetGlobalData(kEntryFunction);
                auto param_array = lepus::CArray::Create();
                param_array->push_back(event_detail);

                auto options = lepus::Dictionary::Create();
                options.get()->SetValue(
                    kRunWorkletSource,
                    static_cast<int>(tasm::RunWorkletType::kEvents));

                EventResult result = EventResult::kDefault;
                auto call_result_value =
                    context->CallClosure(worklet_function_value, worklet_value,
                                         lepus::Value(std::move(param_array)),
                                         lepus::Value(std::move(options)));
                BASE_STATIC_STRING_DECL(kEventResult, "eventReturnResult");
                if (call_result_value.IsObject()) {
                  result = static_cast<EventResult>(
                      call_result_value.GetProperty(kEventResult).Number());
                }
                ApplyEventResult(event, result);
#if ENABLE_TESTBENCH_REPLAY
                RecordRefactoredEventForReplay("Lepus", event.get(),
                                               event_detail);
#endif
              },
              event_options, event::ClosureEventListener::ClosureType::kCore));
    }
    return;
  }

  LOGW(
      "FiberAddEvent's 3rd parameter must be undefined, null, string or "
      "callable.");
}

void Element::AddJSEventListener(
    const std::string &event_name,
    const event::EventListener::Options &event_options,
    const std::string &handler_name) {
  if (handler_name.empty()) {
    return;
  }

  auto *manager = element_manager();
  const bool should_handle_air_fiber_event =
      !manager->IsEmbeddedModeOn() && manager->IsAirModeFiberEnabled();
  const bool support_component_js = manager->SupportComponentJS();
  auto default_entry_name = manager->GetDefaultEntryLogicalName();
  AddEventListener(
      event_name,
      std::make_unique<event::ClosureEventListener>(
          [element = this, event_name, handler_name,
           should_handle_air_fiber_event, support_component_js,
           default_entry_name](lepus::Value args) {
            const auto &args_array = args.Array();
            if (!args.IsArray() || args_array->size() != 3) {
              return;
            }
            const auto &event_info = args_array->get(0);
            const auto &event_detail = args_array->get(1);
            const auto &event_info_array = event_info.Array();
            if (!event_info.IsArray() || event_info_array->size() != 2) {
              return;
            }
            if (should_handle_air_fiber_event) {
              auto event = fml::static_ref_ptr_cast<event::Event>(
                  args_array->get(2).RefCounted());
              if (event == nullptr || !event->target() ||
                  !event->current_target()) {
                return;
              }
              // SSR can install the listener before the client VM exists.
              auto *manager = element->element_manager();
              auto *default_vm_context =
                  manager ? manager->GetDefaultEntryRuntime() : nullptr;
              if (default_vm_context == nullptr) {
                return;
              }
              auto *target = static_cast<Element *>(event->target().get());
              auto *current_target =
                  static_cast<Element *>(event->current_target().get());
              auto *parent_component =
                  current_target->GetParentComponentElement();
              if (!current_target->InComponent()) {
                if (parent_component) {
                  BASE_STATIC_STRING_DECL(kCallPageEvent, "$callPageEvent");
                  default_vm_context->Call(
                      kCallPageEvent, lepus::Value(handler_name),
                      lepus_value::ShallowCopy(event_detail),
                      lepus::Value(parent_component->impl_id()));
                }
              } else if (parent_component && target) {
                BASE_STATIC_STRING_DECL(kCallComponentEvent,
                                        "$callComponentEvent");
                default_vm_context->Call(
                    kCallComponentEvent,
                    lepus::Value(parent_component->impl_id()),
                    lepus::Value(handler_name),
                    lepus_value::ShallowCopy(event_detail),
                    lepus::Value(target->impl_id()));
              }
              return;
            }

            auto call_method_name =
                !support_component_js || event_info_array->get(0).Bool();
            auto dispatched_event = fml::static_ref_ptr_cast<event::Event>(
                args_array->get(2).RefCounted());
            auto page_name_or_component_id =
                call_method_name
                    ? (dispatched_event->event_type() ==
                               event::Event::EventType::kCustomEvent
                           ? std::string()
                           : default_entry_name)
                    : event_info_array->get(1).StdString();
            TRACE_EVENT(
                LYNX_TRACE_CATEGORY, CLOSURE_EVENT_LISTENER_CLOSURE,
                [&event_name, &handler_name,
                 &page_name_or_component_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_debug_annotations("name", event_name);
                  ctx.event()->add_debug_annotations("callback", handler_name);
                  ctx.event()->add_debug_annotations("component",
                                                     page_name_or_component_id);
                });
            LOGI("Invoke the Closure of ClosureEventListener for event: "
                 << event_name << " with callback: " << handler_name
                 << " in component: " << page_name_or_component_id)
            auto message = lepus::CArray::Create();
            message->emplace_back(page_name_or_component_id);
            message->emplace_back(handler_name);
            message->emplace_back(lepus_value::ShallowCopy(event_detail));
            auto event = fml::MakeRefCounted<runtime::MessageEvent>(
                call_method_name
                    ? runtime::kMessageEventTypeSendPageEvent
                    : runtime::kMessageEventTypePublishComponentEvent,
                runtime::ContextProxy::Type::kCoreContext,
                runtime::ContextProxy::Type::kJSContext,
                std::make_unique<pub::ValueImplLepus>(
                    lepus::Value(std::move(message))));
            element->DispatchMessageEvent(std::move(event));
#if ENABLE_TESTBENCH_REPLAY
            RecordRefactoredEventForReplay(
                call_method_name ? "Page" : "Component", dispatched_event.get(),
                event_detail);
#endif
          },
          event_options, event::ClosureEventListener::ClosureType::kJS));
}

void Element::FiberAddPiperEvent(
    const base::String &type, const base::String &name,
    std::vector<std::pair<base::String, lepus::Value>> piper_event_content) {
  data_model_->SetStaticEvent(type, name, piper_event_content);
  OnEventHandlersChanged(name);
  MarkDirty(kDirtyEvent);

  auto *manager = element_manager();
  if (manager == nullptr || !manager->EnableEventHandleRefactor()) {
    return;
  }

  const auto event_options = GetEventListenerOptions(type);
  const auto event_name = name.str();
  RemoveEventListener(event_name,
                      std::make_unique<event::ClosureEventListener>(
                          [](lepus::Value) {}, event_options,
                          event::ClosureEventListener::ClosureType::kJS));
  AddPiperEventListener(event_name, event_options,
                        std::move(piper_event_content));
}

void Element::AddPiperEventListener(
    const std::string &event_name,
    const event::EventListener::Options &event_options,
    std::vector<std::pair<base::String, lepus::Value>> piper_event_content) {
  if (piper_event_content.empty()) {
    return;
  }

  AddEventListener(
      event_name,
      std::make_unique<event::ClosureEventListener>(
          [element = this,
           piper_event_content = std::move(piper_event_content)](
              [[maybe_unused]] lepus::Value args) {
            auto *manager = element->element_manager();
            if (manager == nullptr) {
              return;
            }
#if ENABLE_TESTBENCH_REPLAY
            fml::RefPtr<event::Event> dispatched_event;
            if (args.IsArray() && args.Array()->size() == 3) {
              dispatched_event = fml::static_ref_ptr_cast<event::Event>(
                  args.Array()->get(2).RefCounted());
            }
#endif
            for (const auto &event : piper_event_content) {
              manager->TriggerLepusBridgeAsync(event.first.str(), event.second);
#if ENABLE_TESTBENCH_REPLAY
              RecordRefactoredEventForReplay("Bridge", dispatched_event.get(),
                                             event.second);
#endif
            }
          },
          event_options, event::ClosureEventListener::ClosureType::kJS));
}

void Element::RestoreSSREventListeners() {
  auto restore = [this](const EventMap &events) {
    for (const auto &[name, handler] : events) {
      if (!handler->is_js_event()) {
        continue;
      }
      const auto event_name = name.str();
      const auto event_options = GetEventListenerOptions(handler->type());
      if (const auto *listeners = GetEventListenerMap()->Find(event_name)) {
        event::ClosureEventListener binding(
            [](lepus::Value) {}, event_options,
            event::ClosureEventListener::ClosureType::kJS);
        if (std::any_of(listeners->begin(), listeners->end(),
                        [&binding](const auto &listener) {
                          return binding.Matches(listener.get());
                        })) {
          continue;
        }
      }

      if (handler->is_piper_event()) {
        const auto &piper_events = *handler->piper_event_vec();
        std::vector<std::pair<base::String, lepus::Value>> piper_event_content;
        piper_event_content.reserve(piper_events.size());
        for (const auto &event : piper_events) {
          piper_event_content.emplace_back(event.piper_func_name_,
                                           event.piper_func_args_);
        }
        AddPiperEventListener(event_name, event_options,
                              std::move(piper_event_content));
      } else {
        AddJSEventListener(event_name, event_options,
                           handler->function().str());
      }
    }
  };
  restore(event_map());
  restore(global_bind_event_map());
}

void Element::AttachToElementManager(
    ElementManager *manager,
    const std::shared_ptr<CSSStyleSheetManager> &style_manager,
    bool keep_element_id) {
  AttachToElementManagerInner(manager, style_manager, keep_element_id);

  const auto &env_config = manager->GetLynxEnvConfig();
  if (platform_css_style_ == nullptr) {
    platform_css_style_ = std::make_unique<starlight::ComputedCSSStyle>(
        *manager->platform_computed_css());
  }
  record_parent_font_size_ = env_config.PageDefaultFontSize();

  // ComputedCSSStyle
  platform_css_style_->SetScreenWidth(env_config.ScreenWidth());
  platform_css_style_->SetViewportHeight(env_config.ViewportHeight());
  platform_css_style_->SetViewportWidth(env_config.ViewportWidth());
  platform_css_style_->SetCssAlignLegacyWithW3c(
      manager->GetLayoutConfigs().css_align_with_legacy_w3c_);
  platform_css_style_->SetFontScaleOnlyEffectiveOnSp(
      manager->GetLynxEnvConfig().FontScaleSpOnly());
  platform_css_style_->SetLayoutUnit(env_config.PhysicalPixelsPerLayoutUnit(),
                                     env_config.LayoutsUnitPerPx());

  computed_css_style()->SetEnableZIndex(manager->GetEnableZIndex());

  // Create layout node and update layout styles
  InitLayoutBundle();
  UpdateLayoutNodeFontSize(GetFontSize(), GetRecordedRootFontSize());

  if (layout_styles_.has_value()) {
    for (auto &layout_style : *layout_styles_) {
      UpdateLayoutNodeStyle(layout_style.first, layout_style.second);
    }
  }

  SetFontSizeForAllElement(GetFontSize(), GetRecordedRootFontSize());

  if (Config::DefaultFontScale() != env_config.FontScale()) {
    computed_css_style()->SetFontScale(env_config.FontScale());
    SetComputedFontSize(env_config.PageDefaultFontSize(),
                        env_config.PageDefaultFontSize());
  }

  if (element_manager_->GetEnableStandardCSSSelector()) {
    MarkDirty(kDirtyStyle);
  }
}

void Element::OnNodeAdded(Element *child) {
  if (child != nullptr) {
    bool is_compatible_parent =
        !is_page() && !is_view() && !is_text() && !is_image();
    if (is_wrapper() || is_component()) {
      is_compatible_parent = is_direct_child_of_compatible_component();
    }
    child->MarkAsDirectChildOfCompatibleComponent(is_compatible_parent);
  }
  if (IsRadonArch()) {
    if (element_manager_ && element_manager_->FixRadonInlineConvertBug()) {
      if (child != nullptr && is_inline_element() &&
          (!is_component() || is_wrapper())) {
        child->ConvertToInlineElement();
      }
    } else {
      if (is_inline_element() && child != nullptr && !is_component()) {
        child->ConvertToInlineElement();
      }
    }
  } else {
    if (is_inline_element() && child != nullptr && !is_component()) {
      child->ConvertToInlineElement();
    }
  }

  UpdateRenderRootElementIfNecessary(child);
}

void Element::OnNodeRemoved(Element *child) {
  if (child != nullptr) {
    child->MarkAsDirectChildOfCompatibleComponent(false);
  }
}

Element::~Element() {
  TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_DESTRUCTOR, "id", id_);
  if (ShouldDestroy()) {
    element_manager_->EraseGlobalBindElementId(global_bind_event_map(),
                                               impl_id());
    element_manager()->NotifyElementDestroy(this);
    UpdateFixedNodeSetRecursively(false);
    if (dirty_ & kDirtyMove) DetachPendingMoveChildren();
    DestroyPlatformNode();
    if (!EnableLayoutInElementMode()) {
      EnqueueLayoutTask([manager = element_manager(), id = impl_id()]() {
        manager->DestroyLayoutNode(id);
      });
    } else if (customized_layout_node_) {
      EnqueueLayoutTask([layout_node_ = std::move(customized_layout_node_),
                         manager = element_manager(),
                         id = impl_id()]() mutable {
        manager->DestroyLayoutNode(id);
        if (layout_node_) {
          layout_node_->Destroy();
        }
      });
    }
    element_manager()->node_manager()->Erase(id_);
  }
}

const Element::InheritedProperty Element::GetParentInheritedProperty() {
  // If in a parallel flush process or if the parent is null, return empty
  // InheritedProperty indicating that inheritance logic is not needed now.
  if (this->is_greedy_parallel_flush()) {
    return {false, nullptr, nullptr,
            custom_properties_.Get() ? &custom_properties_.Get()->Value()
                                     : nullptr};
  }

  Element *real_parent = parent();
  if (real_parent == nullptr) {
    return InheritedProperty();
  }

  return real_parent->GetInheritedProperty();
}

CSSFragment *Element::GetHostRuleFragment() const {
  if (!shadow_root_) return nullptr;
  auto *fragment = shadow_root_->Fragment();
  return fragment->GetFeatureFlags() & css::RuleSet::kHasHostRules ? fragment
                                                                   : nullptr;
}

CSSFragment *Element::GetRelatedCSSFragment() {
  // The host itself belongs to the enclosing tree. Inside it, even an empty
  // shadow fragment replaces the document and component rule sets.
  if (auto *host = GetStyleScopeHost()) {
    return host->ShadowStyleScope()->Fragment();
  }
  if (css_id_ != kInvalidCssId) {
    if (style_sheet_ == nullptr || !style_sheet_->HasIntrinsicStyleSheets()) {
      if (!css_style_sheet_manager_ && GetParentComponentElement()) {
        css_style_sheet_manager_ =
            static_cast<ComponentElement *>(GetParentComponentElement())
                ->style_sheet_manager();
      }
      CSSFragment *fragment =
          css_style_sheet_manager_
              ? css_style_sheet_manager_->GetCSSStyleSheetForComponent(css_id_)
              : nullptr;
      style_sheet_ =
          std::make_unique<CSSFragmentDecorator>(fragment, element_manager());
      if (style_sheet_ &&
          style_sheet_->IntrinsicStyleSheetHasTouchPseudoToken()) {
        element_manager()->UpdateTouchPseudoStatus(true);
      }
    }
    return style_sheet_.get();
  } else {
    auto *parent_component = GetParentComponentElement();
    if (parent_component && parent_component->GetStyleScopeHost()) {
      // A logical component owner can be outside the element's current tree.
      parent_component = element_manager()->GetPageElement();
    }
    CSSFragment *result = nullptr;
    if (parent_component) {
      result =
          static_cast<ComponentElement *>(parent_component)->GetCSSFragment();
      auto css_fragment_decorator = static_cast<CSSFragmentDecorator *>(result);
      if (css_fragment_decorator &&
          css_fragment_decorator->IntrinsicStyleSheetHasTouchPseudoToken()) {
        element_manager()->UpdateTouchPseudoStatus(true);
      }
    }
    if (!result && element_manager_ &&
        element_manager_->HasAdoptedStyleSheets()) {
      if (!style_sheet_) {
        style_sheet_ =
            std::make_unique<CSSFragmentDecorator>(nullptr, element_manager());
      }
      result = style_sheet_.get();
    }
    return result;
  }
}

int32_t Element::GetCSSID() const {
  if (css_id_ != kInvalidCssId) {
    return css_id_;
  } else {
    auto *parent_component = GetParentComponentElement();
    if (parent_component) {
      return static_cast<ComponentElement *>(parent_component)
          ->GetComponentCSSID();
    } else {
      return kInvalidCssId;
    }
  }
}

bool Element::MergeInlineStyles(StyleMap &new_styles,
                                StyleMap &important_styles) {
  // Styles stored by full_raw_inline_style_ had already been parsed to
  // current_raw_inline_styles_. So we only handle current_raw_inline_styles_
  // here.
  bool res = false;
  auto &configs = element_manager_->GetCSSParserConfigs();

  auto process_inline_map = [&](const RawLepusStyleMap &src_map,
                                StyleMap &dst_map) {
    for (const auto &[id, style_value] : src_map) {
      bool process_result =
          UnitHandler::Process(id, style_value, dst_map, configs);
      if (!process_result && IsCSSInlineVariablesEnabled()) {
        base::String style_str = style_value.String();
        CSSStringParser parser{style_str.c_str(),
                               static_cast<uint32_t>(style_str.length()),
                               configs};
        CSSValue css_value = parser.ParseVariable();
        if (parser.HasMetVarToken()) {
          dst_map[id] = std::move(css_value);
          res = true;
        }
      }
    }
  };

  if (current_raw_inline_styles_.has_value()) {
    process_inline_map(*current_raw_inline_styles_, new_styles);
  }
  if (current_raw_important_inline_styles_.has_value()) {
    process_inline_map(*current_raw_important_inline_styles_, important_styles);
  }

  return res;
}

void Element::PersistAnimationFillStyles(const StyleMap &styles) {
  if (!element_manager()->EnableAnimationForwardUpdatePreservation() ||
      !use_cpp_animation_builder() || styles.empty()) {
    return;
  }
  for (const auto &[id, value] : styles) {
    animation_override_styles_map_->insert_or_assign(id, value);
  }
}

void Element::ClearPersistedAnimationFillStyle(CSSPropertyID id) {
  if (!animation_override_styles_map_.has_value()) {
    return;
  }
  animation_override_styles_map_->erase(id);
}

void Element::ProcessFullRawInlineStyle(CSSVariableMap *changed_css_vars) {
  // If self has raw inline styles, parse to current_raw_inline_styles_ but do
  // not process to final style map. Inline styles will be merged finally by
  // MergeInlineStyles.
  if (!full_raw_inline_style_.empty()) {
    ParseRawInlineStyles(changed_css_vars);
    full_raw_inline_style_ = base::String();
  }
}

void Element::DispatchAsyncResolveProperty() {
  if ((dirty_ & ~kDirtyTreeMask) != 0 && IsAttached()) {
    UpdateResolveStatus(AsyncResolveStatus::kPreparing);
    ResolveParentComponentElement();
    if (parent()) {
      parent()->EnsureTagInfo();
    }
    PostResolveTaskToThreadPool(false, element_manager()->ParallelTasks());
  }
}

#pragma region simple styling

void Element::MarkSimpleStyleDirty(uint32_t dirty_bits) {
  if (!element_manager_ ||
      !element_manager_->EnableSimpleStyleNoPatchOptimization()) {
    dirty_bits |= kDirtyForceUpdate;
  }
  MarkDirty(dirty_bits);
}

void Element::SetStyleObjects(
    std::unique_ptr<style::StyleObject *, style::StyleObjectArrayDeleter>
        style_objects) {
  last_style_objects_ = std::move(style_objects_);

  style_objects_ = std::move(style_objects);

  MarkSimpleStyleDirty(kDirtyStyleObjects);
}

void Element::ReplaceDynamicSimpleStyles(
    style::DynamicStyleObjectRef new_style_object) {
  const bool has_committed_dynamic = parsed_dynamic_styles_map_.has_value() &&
                                     !parsed_dynamic_styles_map_->empty();
  // Pure no-op: no incoming source, no current source, and no committed
  // dynamic state to clear.
  if (!new_style_object && !dynamic_simple_object_ && !has_committed_dynamic) {
    return;
  }

  dynamic_simple_object_ = std::move(new_style_object);
  MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
}

void Element::AddDynamicSimpleStyles(tasm::StyleMap &&new_styles) {
  if (new_styles.empty()) {
    return;
  }

  if (!dynamic_simple_object_ && parsed_dynamic_styles_map_.has_value() &&
      !parsed_dynamic_styles_map_->empty()) {
    // A resolved-only clone does not keep the dynamic mutation carrier.
    // Rebuild it from the committed resolved dynamic map on the first
    // post-clone mutation so incremental updates keep previous dynamic state.
    dynamic_simple_object_ =
        style::CreateDynamicStyleObjectRef(*parsed_dynamic_styles_map_);
  }

  if (!dynamic_simple_object_) {
    dynamic_simple_object_ =
        style::CreateDynamicStyleObjectRef(std::move(new_styles));
    MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
    return;
  }

  dynamic_simple_object_->MergeStyleMap(std::move(new_styles));
  MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
}

void Element::RemoveDynamicSimpleStyleKV(tasm::CSSPropertyID id) {
  if (!dynamic_simple_object_ && parsed_dynamic_styles_map_.has_value() &&
      !parsed_dynamic_styles_map_->empty()) {
    dynamic_simple_object_ =
        style::CreateDynamicStyleObjectRef(*parsed_dynamic_styles_map_);
  }
  if (!dynamic_simple_object_) {
    return;
  }

  if (!dynamic_simple_object_->RemoveStyleValue(id)) {
    return;
  }

  if (dynamic_simple_object_->Properties().empty()) {
    dynamic_simple_object_ = nullptr;
  }
  MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
}

void Element::AddDynamicSimpleStyleKV(tasm::CSSPropertyID id,
                                      tasm::CSSValue &&value) {
  if (!dynamic_simple_object_ && parsed_dynamic_styles_map_.has_value() &&
      !parsed_dynamic_styles_map_->empty()) {
    dynamic_simple_object_ =
        style::CreateDynamicStyleObjectRef(*parsed_dynamic_styles_map_);
  }

  if (!dynamic_simple_object_) {
    StyleMap dynamic_styles;
    dynamic_styles.insert_or_assign(id, std::move(value));
    dynamic_simple_object_ =
        style::CreateDynamicStyleObjectRef(std::move(dynamic_styles));
    MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
    return;
  }

  dynamic_simple_object_->UpdateStyleMap(id, std::move(value));
  MarkSimpleStyleDirty(kDirtyDynamicStyleObjects);
}

void Element::RecordSimpleStyleDirection(const CSSValue &value) {
  if (value.IsEmpty()) return;
  if (simple_style_direction_ || (dirty_ & kDirtyCreated)) {
    simple_style_direction_ = value.GetEnum<starlight::DirectionType>();
  } else {
    LOGE("SimpleStyle direction must be declared at creation.");
  }
}

void Element::CommitSimpleStyleDirection() {
  const auto old_direction = computed_css_style()->GetDirection();
  const auto new_direction = *simple_style_direction_;
  if (old_direction == new_direction) return;

  CSSIDBitset old_positions;
  CSSIDBitset new_positions;
  const auto resolve = [](const DirectionMapping &mapping,
                          starlight::DirectionType direction) {
    const bool rtl =
        IsLynxRTL(direction) || (mapping.is_logic_ && IsRTL(direction));
    return rtl ? mapping.rtl_property_ : mapping.ltr_property_;
  };
  SetStyleInternal(kPropertyIDDirection, CSSValue(new_direction));

  const auto apply = [&](const StyleMap &styles) {
    for (const auto &[id, value] : styles) {
      // Static values are applied first, so empty dynamic overrides already
      // fall back to their static values.
      if (value.IsEmpty()) continue;
      const auto mapping = CheckDirectionMapping(id);
      if (mapping.ltr_property_ == kPropertyStart &&
          mapping.rtl_property_ == kPropertyStart) {
        continue;
      }
      const auto old_id = resolve(mapping, old_direction);
      const auto new_id = resolve(mapping, new_direction);
      if (old_id != new_id) old_positions.Set(old_id);
      new_positions.Set(new_id);
      SetStyleInternal(new_id, value);
    }
  };
  if (element_manager_->EnablePropertyBasedSimpleStyle()) {
    apply(parsed_styles_map_);
    if (parsed_dynamic_styles_map_) apply(*parsed_dynamic_styles_map_);
  } else {
    // The resolver has already decoded these objects.
    for (auto **it = style_objects_.get(); it && *it; ++it) {
      apply((*it)->Properties());
    }
  }
  for (auto id : old_positions) {
    if (!new_positions.Has(id)) ResetStyleInternal(id);
  }
  MarkDirty(kDirtyForceUpdate);
}

void Element::ApplySimpleStyleWithoutTail(const tasm::CSSPropertyID id,
                                          const tasm::CSSValue &value) {
  EXEC_EXPR_FOR_INSPECTOR(
      if (element_manager_ && element_manager_->IsDomTreeEnabled()) {
        if (value.IsEmpty()) {
          data_model()->ResetInlineStyle(id);
        } else {
          data_model()->SetInlineStyle(id, value);
        }
      });
  if (id == kPropertyIDDirection) {
    RecordSimpleStyleDirection(value);
    return;
  }
  const auto resolved_id =
      simple_style_direction_ ? ConvertRtlCSSPropertyID(id).second : id;

  if (value.IsEmpty()) {
    if (id == kPropertyIDFontSize) {
      const auto previous_font_size = GetFontSize();
      ResetFontSize();
      if (base::FloatsNotEqual(previous_font_size, GetFontSize())) {
        MarkDirty(kDirtyForceUpdate);
      }
    }
    ResetStyleInternal(resolved_id);
    return;
  }

  if (id == kPropertyIDFontSize) {
    const auto previous_font_size = GetFontSize();
    SetFontSize(value);
    if (base::FloatsNotEqual(previous_font_size, GetFontSize())) {
      MarkDirty(kDirtyForceUpdate);
    }
    dirty_ &= ~kDirtyFontSize;
  } else {
    SetStyleInternal(resolved_id, value);
  }
}

void Element::ApplySimpleStylesWithoutTail(const tasm::StyleMap &style_map) {
  std::for_each(style_map.begin(), style_map.end(),
                [this](const auto &pair) -> void {
                  ApplySimpleStyleWithoutTail(pair.first, pair.second);
                });
}

void Element::ApplyDynamicSimpleStylesWithoutTail(
    const tasm::StyleMap &dynamic_style_map,
    const tasm::StyleMap &base_style_map) {
  std::for_each(dynamic_style_map.begin(), dynamic_style_map.end(),
                [this, &base_style_map](const auto &pair) -> void {
                  if (!pair.second.IsEmpty()) {
                    ApplySimpleStyleWithoutTail(pair.first, pair.second);
                    return;
                  }

                  // Empty values in the dynamic layer are tombstones: they stop
                  // the dynamic override and reveal the current static/base
                  // value, or fall back to default when base doesn't have it.
                  if (const auto it = base_style_map.find(pair.first);
                      it != base_style_map.end()) {
                    ApplySimpleStyleWithoutTail(pair.first, it->second);
                  } else {
                    ApplySimpleStyleWithoutTail(pair.first, CSSValue());
                  }
                });
}

void Element::FinalizeSimpleStyleUpdate() {
  if (simple_style_direction_ &&
      !(dirty_ & (kDirtyStyleObjects | kDirtyDynamicStyleObjects))) {
    CommitSimpleStyleDirection();
  }
  if (has_keyframe_props_changed_) {
    HandleDelayTask([this]() { HandleKeyframePropsChange(); });
    if (!use_cpp_animation_builder()) {
      PushToBundle(kPropertyIDAnimation);
    }
  }

  if (has_transition_props_changed_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_TRANSITION_PROPS,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    if (!use_cpp_animation_builder()) {
      PushToBundle(kPropertyIDTransition);
    } else {
      SetDataToNativeTransitionAnimator();
    }
    has_transition_props_changed_ = false;
  }
  EXEC_EXPR_FOR_INSPECTOR(
      element_manager()->OnElementNodeSetForInspector(this););
  if (!element_manager_->EnableSimpleStyleNoPatchOptimization() ||
      prop_bundle_ || layout_bundle_ || computed_css_style()->IsDirty()) {
    MarkDirty(kDirtyForceUpdate);
  }
}

void Element::UpdateSimpleStyles(tasm::StyleMap &&style_map) {
  parsed_styles_map_ = std::move(style_map);
  ApplySimpleStylesWithoutTail(parsed_styles_map_);
  FinalizeSimpleStyleUpdate();
}

void Element::UpdateStaticAndDynamicSimpleStyles(
    tasm::StyleMap &&style_map, tasm::StyleMap &&dynamic_style_map) {
  parsed_styles_map_ = std::move(style_map);
  if (dynamic_style_map.empty()) {
    parsed_dynamic_styles_map_.reset();
  } else {
    *parsed_dynamic_styles_map_ = std::move(dynamic_style_map);
  }

  ApplySimpleStylesWithoutTail(parsed_styles_map_);
  if (parsed_dynamic_styles_map_.has_value()) {
    ApplyDynamicSimpleStylesWithoutTail(*parsed_dynamic_styles_map_,
                                        parsed_styles_map_);
  }
  FinalizeSimpleStyleUpdate();
}

void Element::UpdateDynamicSimpleStyles(tasm::StyleMap &&style_map) {
  if (style_map.empty()) {
    parsed_dynamic_styles_map_.reset();
  } else {
    *parsed_dynamic_styles_map_ = std::move(style_map);
  }

  if (parsed_dynamic_styles_map_.has_value()) {
    ApplyDynamicSimpleStylesWithoutTail(*parsed_dynamic_styles_map_,
                                        parsed_styles_map_);
  }
  FinalizeSimpleStyleUpdate();
}

void Element::UpdateSimpleStyles(const tasm::StyleMap &style_map) {
  ApplySimpleStylesWithoutTail(style_map);
  FinalizeSimpleStyleUpdate();
}

void Element::ResetSimpleStyle(const tasm::CSSPropertyID id,
                               const tasm::CSSValue &value) {
  ApplySimpleStyleWithoutTail(id, value);
}

void Element::ResetSimpleStyle(const tasm::CSSPropertyID id) {
  ApplySimpleStyleWithoutTail(id, CSSValue());
}

#pragma endregion  // simple styling

void Element::AsyncResolveProperty() {
  if ((dirty_ & ~kDirtyTreeMask) != 0) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_ASYNC_RESOLVE_PROPERTY);
    UpdateResolveStatus(AsyncResolveStatus::kPrepareRequested);
    if (this->IsAttached()) {
      AsyncPostResolveTaskToThreadPool();
    }
  }
}

void Element::AsyncPostResolveTaskToThreadPool() {
  if ((dirty_ & ~kDirtyTreeMask) != 0) {
    UpdateResolveStatus(AsyncResolveStatus::kPrepareTriggered);
    element_manager()->GetTasmWorkerTaskRunner()->PostTask([this]() mutable {
      UpdateResolveStatus(AsyncResolveStatus::kPreparing);
      ResolveParentComponentElement();
      if (parent()) {
        parent()->EnsureTagInfo();
      }
      PostResolveTaskToThreadPool(false, element_manager()->ParallelTasks());
    });
  }
}

void Element::ReplaceElements(
    const base::Vector<fml::RefPtr<Element>> &inserted,
    const base::Vector<fml::RefPtr<Element>> &removed, Element *ref) {
  if (removed.empty()) {
    for (const auto &child : inserted) {
      InsertNodeBeforeInternal(child, ref);
    }
    return;
  }

  // 1. Make sure remove first.
  // 2. And exec InsertNodeBeforeInternal(child, ref).

  for (const auto &child : removed) {
    RemoveNode(child);
  }
  if (!inserted.empty()) {
    for (const auto &child : inserted) {
      InsertNodeBeforeInternal(child, ref);
    }
  }
}

void Element::InsertNode(const fml::RefPtr<Element> &raw_child) {
  InsertNode(raw_child, static_cast<int32_t>(scoped_children_.size()));
}

void Element::InsertLogicalChildBefore(const fml::RefPtr<Element> &child,
                                       Element *ref_node) {
  if (ref_node == nullptr) {
    logical_children_.push_back(child);
    return;
  }

  auto it = std::find_if(logical_children_.begin(), logical_children_.end(),
                         [ref_node](const fml::RefPtr<Element> &logical_child) {
                           return logical_child.get() == ref_node;
                         });
  if (it != logical_children_.end()) {
    logical_children_.insert(it, child);
    return;
  }

  logical_children_.push_back(child);
}

void Element::RemoveLogicalChild(const fml::RefPtr<Element> &child) {
  auto it = std::find_if(logical_children_.begin(), logical_children_.end(),
                         [&child](const fml::RefPtr<Element> &logical_child) {
                           return logical_child.get() == child.get();
                         });
  if (it != logical_children_.end()) {
    logical_children_.erase(it);
  }
}

void Element::InsertNode(const fml::RefPtr<Element> &raw_child, int32_t index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_INSERT_NODE);
  auto child = raw_child;

  if (index < 0 || index > static_cast<int>(scoped_children_.size())) {
    LOGE("[FiberElement] InsertNode index is out of bounds, index:"
         << index << ",size:" << scoped_children_.size());
    return;
  }
  Element *ref = (index < static_cast<int>(scoped_children_.size()))
                     ? scoped_children_[index].get()
                     : nullptr;
  // reserve parent node for block element in AirModeFiber
  if (element_manager() && element_manager()->IsAirModeFiberEnabled() &&
      child->is_block()) {
    child->set_parent(this);
    InsertLogicalChildBefore(child, ref);
    scoped_virtual_children_->push_back(child);
    return;
  }
  // ref_node: nullptr: means to append this node to the end
  InsertNodeBeforeInternal(child, ref);
}

void Element::InsertNodeBeforeInternal(const fml::RefPtr<Element> &child,
                                       Element *ref_node) {
  InsertNodeBeforeInternal(child, ref_node, true);
}

void Element::InsertNodeBeforeInternal(const fml::RefPtr<Element> &child,
                                       Element *ref_node,
                                       bool update_logical_children) {
  int index = -1;
  if (ref_node) {
    index = IndexOf(ref_node);
    if (index >= static_cast<int>(scoped_children_.size()) || index < 0) {
      LOGE("[Fiber] can not find the ref node:" << ref_node);
      return;
    }
  }
  if (child->parent() != nullptr) {
    LOGE(
        "FiberElement re-insert node, try to do remove node from old parent "
        "first");
    this->LogNodeInfo();
    child->LogNodeInfo();
    auto *old_parent = child->parent();
    old_parent->LogNodeInfo();
    old_parent->RemoveNode(child);
  }
  EnsureExplicitChildActionsForInsertion(child);
  AttachNodeToElementTree(child, ref_node, index, update_logical_children);

  // the insert Action should be inserted to Child, should make sure the child
  // has been flushed
  if (has_to_store_insert_remove_actions_) {
    action_param_list_.emplace_back(Action::kInsertChildAct, this, child, index,
                                    ref_node, child->is_fixed());
  }

  if (IsCSSInheritanceEnabled()) {
    // new inserted child should be marked to do inheritance from parent
    child->MarkDirty(kDirtyPropagateInherited);
  }

  // Invalidate ref_node for next-sibling combinator (A + B).
  if (ref_node && HasAdjacentSiblingRulesForChildren()) {
    ref_node->MarkStyleDirty(false);
  }

  MarkDirty(kDirtyTree);
}

void Element::EnsureExplicitChildActionsForInsertion(
    const fml::RefPtr<Element> &child) {
  // TODO: Handle all insertion cases, including deferred fixed-state changes,
  // so this Compose-only restriction can be removed.
  if (!child->IsComposeLayout()) {
    return;
  }
  if (has_to_store_insert_remove_actions_ || !child->render_parent()) {
    return;
  }
  // The empty-parent fast path only mounts children without a render parent.
  // Reinserted children need an explicit action to detach their old mount.
  // Preserve the initial insertions before any already queued moves, just as
  // the fast path would have done before consuming those actions.
  auto pending_actions = std::move(action_param_list_);
  for (const auto &existing : scoped_children_) {
    if (!existing->render_parent()) {
      action_param_list_.emplace_back(Action::kInsertChildAct, this, existing,
                                      -1, nullptr, existing->is_fixed());
    }
  }
  for (auto &action : pending_actions) {
    action_param_list_.push_back(std::move(action));
  }
  has_to_store_insert_remove_actions_ = true;
}

void Element::AttachNodeToElementTree(const fml::RefPtr<Element> &child,
                                      Element *ref_node, int32_t index,
                                      bool update_logical_children) {
  if (update_logical_children) {
    InsertLogicalChildBefore(child, ref_node);
  }
  // FIXME(linxs): use linked element to reduce the Element index calculation
  AddChildAt(child, index);
}

void Element::InsertNodeBefore(const fml::RefPtr<Element> &child,
                               const fml::RefPtr<Element> &reference_child) {
  InsertNodeBeforeInternal(child, reference_child.get());
}

void Element::RemovePendingMountAction(const fml::RefPtr<Element> &child) {
  auto pending_move =
      std::find_if(action_param_list_.begin(), action_param_list_.end(),
                   [&child](const ActionParam &param) {
                     return (param.type_ == Action::kMoveAct ||
                             param.type_ == Action::kInsertChildAct) &&
                            param.child_.get() == child.get();
                   });
  if (pending_move != action_param_list_.end()) {
    action_param_list_.erase(pending_move);
  }
}

void Element::MoveNodeToIndex(const fml::RefPtr<Element> &child,
                              int32_t index) {
  // Indexed moves currently support trees without fixed-position children.
  // TODO: Support fixed-position children when other DSLs need indexed moves.
  auto *old_parent = child->parent();
  const int32_t source_index = old_parent->IndexOf(child.get());
  old_parent->RemovePendingMountAction(child);
  const int32_t source_parent_id =
      child->render_parent() ? child->render_parent()->impl_id() : -1;
  if (old_parent != this) {
    // Source-first flush detaches the child; destination-first flush makes
    // this cleanup a no-op once the child has a different render parent.
    old_parent->action_param_list_.emplace_back(
        Action::kMoveOutAct, nullptr, child, source_index, nullptr, false,
        child->ZIndex() != 0, source_parent_id);
    old_parent->MarkDirty(kDirtyTree | kDirtyMove);
  }
  old_parent->DetachNodeFromElementTree(child, source_index, true, this);
  Element *ref_node = index < static_cast<int32_t>(scoped_children_.size())
                          ? scoped_children_[index].get()
                          : nullptr;
  AttachNodeToElementTree(child, ref_node, index, true);
  action_param_list_.emplace_back(Action::kMoveAct, nullptr, child, index,
                                  ref_node, false, child->ZIndex() != 0,
                                  source_parent_id);

  if (IsCSSInheritanceEnabled()) {
    child->MarkDirty(kDirtyPropagateInherited);
  }
  if (ref_node && HasAdjacentSiblingRulesForChildren()) {
    ref_node->MarkStyleDirty(false);
  }
  MarkDirty(kDirtyTree | kDirtyMove);
}

void Element::RemoveNode(const fml::RefPtr<Element> &raw_child, bool destroy) {
  RemoveNodeInternal(raw_child, destroy, true);
}

void Element::RemoveNodeInternal(const fml::RefPtr<Element> &child,
                                 bool destroy, bool update_logical_children) {
  // FIXME(linxs): to use linked node to avoid the index calculation asap!
  int index = IndexOf(child.get());
  if (index >= static_cast<int>(scoped_children_.size()) || index < 0) {
    LOGE("FiberElement RemoveNode got wrong child index!!");
    return;
  }

  // the Remove Action should be inserted to Parent, due to child has been
  // removed from element tree here
  if (has_to_store_insert_remove_actions_) {
    action_param_list_.emplace_back(Action::kRemoveChildAct, this, child, index,
                                    nullptr, child->is_fixed(),
                                    child->ZIndex() != 0);
  }

  DetachNodeFromElementTree(child, index, update_logical_children);
}

void Element::DetachNodeFromElementTree(const fml::RefPtr<Element> &child,
                                        int32_t index,
                                        bool update_logical_children,
                                        Element *move_destination) {
  // Capture next sibling before removal for next-sibling combinator (A + B).
  Element *next_sibling_of_removed = child->next_sibling();

  // take care: NotifyNodeRemoved after removeAction inserted!
  OnNodeRemoved(child.get());
  TreeResolver::NotifyNodeRemoved(this, child.get());

  Element *removed = scoped_children_[index].get();
  scoped_children_.erase(scoped_children_.begin() + index);
  if (update_logical_children) {
    RemoveLogicalChild(child);
  }
  removed->set_parent(move_destination);

  // Invalidate next sibling for next-sibling combinator (A + B).
  if (next_sibling_of_removed && HasAdjacentSiblingRulesForChildren()) {
    next_sibling_of_removed->MarkStyleDirty(false);
  }

  MarkDirty(kDirtyTree);
}

void Element::InsertedInto(Element *insertion_point) {
  MarkAttached();
  if (resolve_status_ == AsyncResolveStatus::kPrepareRequested) {
    AsyncPostResolveTaskToThreadPool();
  }
  EXEC_EXPR_FOR_INSPECTOR(if (element_manager() != nullptr) {
    element_manager()->RunDevToolFunction(
        lynx::devtool::DevToolFunction::InitStyleRoot, std::make_tuple(this));
  });
}

void Element::RemovedFrom(Element *insertion_point) {
  // We need to handle the intergenerational node which has zIndex or fixed,
  // they may be inserted to difference parent in UI/layout tree instead of dom
  // parent If the removed node's parent is the insertion_point, no need to do
  // any special action

  // Todo(kechenglong): Remove IsRadonArch.
  if (IsRadonArch()) {
    if (IsDetached()) {
      return;
    }

    // If EnableFragmentLayerRender(), we need to handle the removal and
    // insertion of descendant nodes with z-index or fixed in Fragment, so
    // should not check the action_param_list_ here.
    if (!action_param_list_.empty() && !EnableFragmentLayerRender()) {
      auto iter = action_param_list_.begin();
      while (iter != action_param_list_.end()) {
        if (iter->type_ == Action::kRemoveIntergenerationAct ||
            (iter->type_ == Action::kRemoveChildAct &&
             (iter->is_fixed_ || iter->has_z_index_))) {
          iter->type_ = Action::kRemoveIntergenerationAct;
          insertion_point->AppendActionParam(std::move(*iter));
          iter = action_param_list_.erase(iter);
        } else {
          ++iter;
        }
      }
    }
  }

  // If EnableFragmentLayerRender(), we need to handle the removal and insertion
  // of descendant nodes with z-index or fixed in Fragment, so should not check
  // the action_param_list_ here.
  if ((parent() != insertion_point) && (ZIndex() != 0 || is_fixed_) &&
      !EnableFragmentLayerRender()) {
    insertion_point->AppendActionParam(
        ActionParam(Action::kRemoveIntergenerationAct, insertion_point,
                    fml::RefPtr<Element>(this), 0, nullptr, is_fixed_));
    MarkDirty(kDirtyReAttachContainer);
  }

  MarkDetached();
}

StyleMap Element::GetStylesForWorklet() {
  if (element_manager()->EnableNewStylingPipeline()) {
    return computed_css_style()->GetResolvedValues();
  }

  if (!IsCSSInheritanceEnabled()) {
    return parsed_styles_map_;
  }

  StyleMap result;
  const auto inherited_property = GetParentInheritedProperty();
  if (inherited_property.inherited_styles_ != nullptr) {
    result = *inherited_property.inherited_styles_;
  }
  for (const auto &pair : parsed_styles_map_) {
    result.emplace_or_assign(pair.first, pair.second);
  }
  return result;
}

static bool DiffStyleImpl(StyleMap &old_map, StyleMap &new_map,
                          StyleMap &update_styles) {
  if (new_map.empty()) {
    return false;
  }
  // When the first screen is rendered, old_map must be empty, so there is no
  // need to perform the following for loop.
  if (old_map.empty()) {
    update_styles = new_map;
    return true;
  }
  update_styles.reserve(old_map.size() + new_map.size());
  bool need_update = false;
  // iterate all styles in new_map
  for (const auto &[key, value] : new_map) {
    // try to find the corresponding style in old_map
    auto it_old_map = old_map.find(key);
    // if r does not exist in lhs, r is a new style to add
    // if r exist in lhs but with different value, update it
    if (it_old_map == old_map.end() || value != it_old_map->second) {
      need_update = true;
      update_styles.insert_or_assign(key, value);
    }
    // erase old property which is already in new_map, then the remaining
    // properties in old_map need to be removed
    if (it_old_map != old_map.end()) {
      old_map.erase(it_old_map);
    }
  }
  return need_update;
}

void Element::ResetDirectionAwareProperty(const CSSPropertyID &id,
                                          const CSSValue &value) {
  auto css_id = id;
  auto direction_mapping = CheckDirectionMapping(css_id);
  auto is_direction_aware_property =
      direction_mapping.rtl_property_ != kPropertyStart ||
      direction_mapping.ltr_property_ != kPropertyStart;
  if (is_direction_aware_property) {
    auto current_direction = computed_css_style()->GetDirection();
    auto tran_css_id =
        (IsRTL(current_direction) && direction_mapping.is_logic_) ||
                IsLynxRTL(current_direction)
            ? direction_mapping.rtl_property_
            : direction_mapping.ltr_property_;
    ResetCSSValue(tran_css_id);
    (*pending_updated_direction_related_styles_)[css_id] = {
        value, direction_mapping.is_logic_};
  }
}

void Element::HandleKeyframePropsChange() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_KEYFRAME_PROPS_CHANGE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!use_cpp_animation_builder()) {
    ResolveAndFlushKeyframes();
  } else {
    SetDataToNativeKeyframeAnimator();
  }
  has_keyframe_props_changed_ = false;
  needs_keyframe_effect_rebuild_ = false;
}

void Element::FinalizeAnimationPropsChange(bool &need_update) {
  // Report when enableNewAnimator is the default value.
  if ((has_transition_props_changed_ || has_keyframe_props_changed_) &&
      !use_cpp_animation_builder()) {
    report::GlobalFeatureCounter::Count(
        report::LynxFeature::CPP_ENABLE_NEW_ANIMATOR_DEFAULT,
        element_manager()->GetInstanceId());
  }
  // keyframe props
  if (has_keyframe_props_changed_) {
    HandleDelayTask([this]() { HandleKeyframePropsChange(); });
    if (!use_cpp_animation_builder()) {
      PushToBundle(kPropertyIDAnimation);
    }
    need_update = true;
  }

  if (has_transition_props_changed_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_TRANSITION_PROPS,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    if (!use_cpp_animation_builder()) {
      PushToBundle(kPropertyIDTransition);
    } else {
      SetDataToNativeTransitionAnimator();
    }
    has_transition_props_changed_ = false;
    need_update = true;
  }
}

Element::AnimationPropertyChangeAnalysisForLegacyAnimator
Element::AnalyzeAnimationPropChangesForLegacyAnimator(
    const starlight::ComputedCSSStyle &final_style,
    const starlight::ComputedCSSStyle *previous_final_style,
    const StyleMap &resolved_style_map) const {
  AnimationPropertyChangeAnalysisForLegacyAnimator analysis;
  const bool is_first_render = IsNewlyCreated();
  auto analyze_property = [&analysis](CSSPropertyID id) {
    if (CSSProperty::IsTransitionProps(id)) {
      analysis.has_transition_props_changed = true;
    }
    if (CSSProperty::IsKeyframeProps(id)) {
      analysis.has_keyframe_props_changed = true;
    }
  };

  if (is_first_render) {
    for (const auto &[id, _] : resolved_style_map) {
      analyze_property(id);
    }
  } else {
    final_style.ForEachChangedProperty(analyze_property);
    final_style.ForEachResetProperty(analyze_property);
    // Computed animation/transition data changes are intentionally tracked
    // outside the generic platform dirty bits. Setting those dirty bits for
    // the new animator path would make both C++ animator and platform receive
    // the same animation update. This function is called only from the legacy
    // animator branch, where FinalizeAnimationPropsChange() owns bundle
    // writing.
    if (previous_final_style != nullptr) {
      const auto *new_animation_data = final_style.animation_data_or_null();
      const auto *old_animation_data =
          previous_final_style->animation_data_or_null();
      if ((new_animation_data == nullptr) != (old_animation_data == nullptr) ||
          (new_animation_data != nullptr && old_animation_data != nullptr &&
           *new_animation_data != *old_animation_data)) {
        analysis.has_keyframe_props_changed = true;
      }
      if (final_style.HasTransition() !=
              previous_final_style->HasTransition() ||
          (final_style.HasTransition() &&
           final_style.transition_data() !=
               previous_final_style->transition_data())) {
        analysis.has_transition_props_changed = true;
      }
    }
  }

  if (dirty_ & kDirtyCloned) {
    for (const auto &[id, _] : parsed_styles_map_) {
      analyze_property(id);
    }
  }

  return analysis;
}

void Element::HandleDelayTask(base::MoveOnlyClosure<void> operation) {
  if (this->is_parallel_flush()) {
    parallel_reduce_tasks_->emplace_back(std::move(operation));
  } else {
    operation();
  }
}

void Element::ResolveSimpleStyles() {
  const bool static_dirty = (dirty_ & kDirtyStyleObjects) != 0;
  const bool dynamic_dirty = (dirty_ & kDirtyDynamicStyleObjects) != 0;
  if (!static_dirty && !dynamic_dirty) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_STYLE_OBJECTS);
  if (element_manager_->EnablePropertyBasedSimpleStyle()) {
    StyleResolver::ResolveStyleObjectsBasedOnExistingMap(
        parsed_styles_map_, style_objects_ ? style_objects_.get() : nullptr,
        parsed_dynamic_styles_map_.has_value() ? &*parsed_dynamic_styles_map_
                                               : nullptr,
        dynamic_simple_object_.get(), static_dirty, dynamic_dirty, this);
  } else if (static_dirty) {
    DCHECK(!dynamic_dirty)
        << "dynamic simple style requires property-based simple style";
    StyleResolver::ResolveStyleObjects(
        last_style_objects_ ? last_style_objects_.get() : nullptr,
        style_objects_ ? style_objects_.get() : nullptr, this);
  }
  if (simple_style_direction_) CommitSimpleStyleDirection();
  dirty_ &= ~(kDirtyStyleObjects | kDirtyDynamicStyleObjects);
}

DynamicCSSStylesManager::StyleUpdateFlags
Element::CollectDynamicFlagsForNewPipeline(
    const StyleMap &resolved_style_map) const {
  DynamicCSSStylesManager::StyleUpdateFlags flags = 0;
  const auto &css_config = element_manager()->GetDynamicCSSConfigs();
  for (const auto &[id, value] : resolved_style_map) {
    flags |= DynamicCSSStylesManager::GetValueFlags(
        id, value, css_config.unify_vw_vh_behavior_,
        element_manager()->FixFilterDynamicUpdateBug());
  }
  return flags;
}

Element::NewPipelineResolveOutcome Element::ResolveCSSStylesNewPipelineCore(
    const NewPipelineResolveRequest &request) {
  NewPipelineResolveOutcome outcome;
  const bool has_cached_styles_from_attributes =
      PeekCachedStylesFromAttributes() != nullptr;
  const bool should_resolve =
      (dirty_ & (kDirtyStyle | kDirtyRefreshCSSVariables |
                 kDirtyPropagateInherited | kDirtyFontSize)) ||
      has_cached_styles_from_attributes ||
      HasPendingImperativeAnimationCleanupProperties() || request.force_resolve;
  if (should_resolve) {
    const auto *old_final_style = computed_css_style();
    const auto old_font_size = old_final_style->GetFontSize();
    const auto old_root_font_size = old_final_style->GetRootFontSize();
    bool first_render = (dirty_ & kDirtyCreated) > 0;
    std::unique_ptr<starlight::ComputedCSSStyle> first_render_baseline;
    if (first_render) {
      first_render_baseline =
          std::make_unique<starlight::ComputedCSSStyle>(*platform_css_style_);
      first_render_baseline->CopyFrom(*platform_css_style_);
      first_render_baseline->ClearDirtyBits();
    }
    auto resolved_styles = ResolveComputedStyles(old_final_style, old_font_size,
                                                 old_root_font_size);

    // Resolve pseudo-element styles for the new pipeline.
    style_resolver_.ResolvePseudoElementsForNewPipeline(
        GetRelatedCSSFragment());

    const auto dynamic_style_inputs = BuildDynamicStyleInputsForNewPipeline(
        *resolved_styles.final_style, resolved_styles.resolved_style_map);
    const auto resolved_dynamic_style_flags = CollectDynamicFlagsForNewPipeline(
        dynamic_style_inputs.resolved_style_map);
    outcome.dynamic_style_flags = resolved_dynamic_style_flags;
    const bool dynamic_refresh_needed =
        request.force_platform_update ||
        ((request.dynamic_update_flags & resolved_dynamic_style_flags) != 0);
    auto mutation_plan = BuildNewPipelineStyleMutationPlan(
        resolved_styles, dynamic_style_inputs, request.dynamic_update_flags,
        first_render, old_font_size, old_root_font_size);
    const auto &mutation_baseline = first_render
                                        ? *first_render_baseline
                                        : *resolved_styles.previous_final_style;
    const bool has_materialized_dirty_bits =
        MaterializeNewPipelineStyleMutationPlan(
            mutation_plan, mutation_baseline, *resolved_styles.final_style);

    AnimationPropertyChangeAnalysisForLegacyAnimator
        animation_prop_change_analysis_for_legacy_animator;
    if (!use_cpp_animation_builder()) {
      // Animation/transition props are a special split point for the legacy
      // animator. Generic ComputedCSSStyle dirty bits are later consumed by
      // PushStyleToBundle(), so marking animation_data_ or transition_data_
      // dirty there would make the new animator send duplicate platform
      // animation props. Detect legacy-only animation changes separately and
      // use the result only to commit the resolved style before
      // FinalizeAnimationPropsChange() writes the legacy animation bundle.
      animation_prop_change_analysis_for_legacy_animator =
          AnalyzeAnimationPropChangesForLegacyAnimator(
              *resolved_styles.final_style,
              resolved_styles.previous_final_style,
              resolved_styles.resolved_style_map);
    }
    const bool legacy_animation_changed =
        animation_prop_change_analysis_for_legacy_animator
            .has_transition_props_changed ||
        animation_prop_change_analysis_for_legacy_animator
            .has_keyframe_props_changed;
    const bool should_commit = mutation_plan.NeedsSemanticCommit() ||
                               dynamic_refresh_needed ||
                               legacy_animation_changed;
    const bool needs_element_update =
        has_materialized_dirty_bits || mutation_plan.HasOperations() ||
        dynamic_refresh_needed || legacy_animation_changed;

    if (!first_render) {
      const bool font_size_changed = mutation_plan.font_size_context_changed;
      const bool root_font_size_changed =
          mutation_plan.root_font_size_context_changed;
      const bool inherited_dynamic_refresh_needed =
          (request.dynamic_update_flags &
           dynamic_style_inputs.inherited_dynamic_flags) != 0;
      const bool inherited_property_changed =
          HasInheritedPropertyMutation(mutation_plan);
      outcome.force_children = mutation_plan.custom_properties_changed ||
                               font_size_changed || root_font_size_changed ||
                               inherited_dynamic_refresh_needed ||
                               inherited_property_changed;
      if (font_size_changed) {
        outcome.child_update_flags |= DynamicCSSStylesManager::kUpdateEm;
      }
      if (root_font_size_changed) {
        outcome.child_update_flags |= DynamicCSSStylesManager::kUpdateRem;
      }

      if (mutation_plan.custom_properties_changed) {
        HandleBeforeFlushActionsTask(
            [this]() { RecursivelyMarkCustomPropertiesDirty(); },
            kFlagGreedyParallel);
      }
      if (font_size_changed) {
        HandleBeforeFlushActionsTask(
            [this]() { InvalidateChildrenFontSizeRecursively(); },
            kFlagGreedyParallel);
      }
      if (inherited_property_changed) {
        HandleBeforeFlushActionsTask(
            [this]() {
              MarkDirectChildrenStyleDirtyForInheritedPropertyMutation();
            },
            kFlagGreedyParallel);
      }
    }

    CSSIDBitset replayed_ids;
    if (should_commit) {
      outcome.need_update = needs_element_update;
      resolved_styles.CommitPlatformStyleIfNeeded(platform_css_style_,
                                                  should_commit);
      if (EnableLayoutInElementMode()) {
        auto *sl_node = slnode();
        auto *layout_style = platform_css_style_->GetLayoutComputedStyle();
        if (sl_node != nullptr && sl_node->GetCSSStyle() != layout_style) {
          sl_node->SetLayoutStyle(layout_style);
        }
      }
      // Commit font context unconditionally from final computed style.
      // This ensures layout bundle root_node_font_size is in sync
      // before any rem/em-sensitive layout styles are replayed.
      CommitFontContext(*platform_css_style_, old_font_size,
                        old_root_font_size);
      if (has_materialized_dirty_bits) {
        ReplayMaterializedStyleSideEffects(*platform_css_style_, &replayed_ids,
                                           &mutation_plan);
      }
      if (mutation_plan.HasOperations()) {
        ReplayNewPipelineStyleMutationPlanSideEffects(mutation_plan,
                                                      &replayed_ids);
      }
      if (dynamic_refresh_needed) {
        ReplayDynamicResolvedStyleSideEffects(
            dynamic_style_inputs.resolved_style_map,
            request.dynamic_update_flags, replayed_ids,
            &mutation_plan.source_style_ids,
            &dynamic_style_inputs.inherited_dynamic_ids);
      }
    }
    FlushImperativeAnimationCleanupForNewPipeline(
        *resolved_styles.final_style, outcome.need_update, &replayed_ids,
        &mutation_plan.source_style_ids);

    if (!use_cpp_animation_builder()) {
      has_transition_props_changed_ |=
          animation_prop_change_analysis_for_legacy_animator
              .has_transition_props_changed;
      has_keyframe_props_changed_ |=
          animation_prop_change_analysis_for_legacy_animator
              .has_keyframe_props_changed;
      FinalizeAnimationPropsChange(outcome.need_update);
    }

    if (resolved_styles.underlying_layout_only_styles.empty()) {
      committed_underlying_layout_only_styles_for_new_pipeline_.reset();
    } else {
      *committed_underlying_layout_only_styles_for_new_pipeline_ =
          std::move(resolved_styles.underlying_layout_only_styles);
    }
    DispatchAnimationEventsForNewPipeline(TakeAnimationEventsForNewPipeline());
    resolved_styles.PersistBaseStyle(base_css_style_, should_commit);
    dynamic_style_flags_ = resolved_dynamic_style_flags;

    dirty_ &= ~(kDirtyStyle | kDirtyRefreshCSSVariables |
                kDirtyPropagateInherited | kDirtyFontSize);

    if (NeedsAnimationFrameForNewPipeline()) {
      RequestNextFrame();
    }

    if (has_cached_styles_from_attributes) {
      ClearCachedStylesFromAttributes();
    }
  } else {
    FinalizeAnimationPropsChange(outcome.need_update);
    if (platform_css_style_ != nullptr) {
      FlushImperativeAnimationCleanupForNewPipeline(
          *platform_css_style_, outcome.need_update, nullptr);
    }
  }
  // Style resolution can request painting without changing CSS values.
  outcome.need_update |= (dirty_ & kDirtyForceUpdate) != 0;
  return outcome;
}

void Element::ResolveCSSStylesNewPipeline(bool &need_update) {
  NewPipelineResolveRequest request;
  auto outcome = ResolveCSSStylesNewPipelineCore(request);
  need_update |= outcome.need_update;
}

void Element::ResolveCSSStyles(
    StyleMap &parsed_styles,
    base::InlineVector<CSSPropertyID, 16> &reset_style_ids, bool &need_update,
    bool &force_use_current_parsed_style_map) {
  StyleMap changed_inherited_styles;
  const bool enable_new_styling_pipeline =
      element_manager()->EnableNewStylingPipeline();
  if (enable_new_styling_pipeline) {
    ResolveCSSStylesNewPipeline(need_update);
    return;
  }

  if (dirty_ & kDirtyStyle) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_STYLE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });

    RefreshStyle(parsed_styles, reset_style_ids,
                 force_use_current_parsed_style_map);

    // TODO(songshourui.null): This tricky logic can be removed after
    // hierarchical parallel full-update is implemented. Currently, a situation
    // like this might occur: <parent class="a1"> <child class="b1"> changes to
    // <parent class="a1 a2"> <child class="b1 b2">. If the style for 'b1 b2' is
    // affected by both a descendant selector (from 'a1 a2') and a CSS variable,
    // the child will be marked with both kDirtyStyle and
    // kDirtyRefreshCSSVariables.
    if (!this->is_greedy_parallel_flush()) {
      dirty_ &= ~kDirtyRefreshCSSVariables;
    }
    dirty_ &= ~kDirtyStyle;
  } else if (dirty_ & kDirtyRefreshCSSVariables) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_STYLE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    RefreshStyle(parsed_styles, reset_style_ids);

    dirty_ &= ~kDirtyRefreshCSSVariables;
  }

  if (!this->is_greedy_parallel_flush() && IsCSSInheritanceEnabled()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_PROPAGATE_INHERITED,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });

    const auto inherited_property = GetParentInheritedProperty();
    // process inherit related
    // quick check if any id in reset_style_ids is in parent inherited styles
    if (inherited_property.inherited_styles_) {
      for (auto it = reset_style_ids.begin(); it != reset_style_ids.end();) {
        // do not reset style if it's parent inherited_styles contains it
        const auto &parent_inherited_styles =
            *(inherited_property.inherited_styles_);
        if (parent_inherited_styles.find(*it) !=
            parent_inherited_styles.end()) {
          // we need to mark flag to do self recalculation for inherited
          // styles, if the style is updated instead of reset
          MarkDirtyLite(kDirtyPropagateInherited);
          it = reset_style_ids.erase(it);
        } else {
          ++it;
        }
      }
    }

    if (dirty_ & kDirtyPropagateInherited) {
      // comes here means parent propagates this change
      // there are two status:
      // 1. parent inherited style deleted; 2.parent inherited style changed;
      // #1 parent inherited style deleted
      if (inherited_property.reset_inherited_ids_ &&
          updated_inherited_styles_.has_value()) {
        for (const auto reset_id : *(inherited_property.reset_inherited_ids_)) {
          auto it = parsed_styles_map_.find(reset_id);
          if (it == parsed_styles_map_.end()) {
            if (updated_inherited_styles_->find(reset_id) !=
                updated_inherited_styles_->end()) {
              reset_style_ids.push_back(reset_id);
            }
          }
        }
      }

      // #2.parent inherited style changed
      // Keep updated_inherited_styles_ as the complete inherited-style
      // snapshot. In LayoutInElement mode, changed_inherited_styles only
      // contains values that need to be consumed in this pass.
      updated_inherited_styles_->clear();
      if (inherited_property.inherited_styles_) {
        updated_inherited_styles_->reserve(
            inherited_property.inherited_styles_->size());
        for (auto &pair : *(inherited_property.inherited_styles_)) {
          auto it = parsed_styles_map_.find(pair.first);
          if (it == parsed_styles_map_.end()) {
            updated_inherited_styles_->insert_or_assign(pair.first,
                                                        pair.second);
            if (EnableLayoutInElementMode()) {
              auto inherited_it = inherited_styles_->find(pair.first);
              if (inherited_it != inherited_styles_->end() &&
                  inherited_it->second == pair.second) {
                continue;
              }
              changed_inherited_styles.insert_or_assign(pair.first,
                                                        pair.second);
            }
            need_update = true;
          }
        }
      }
    }

    // kDirtyPropagateInherited flag is expected to be consumed in above logic
    // Special case: When PrepareForCreateOrUpdate function is executing
    // parallel flush pass, and CSS Inheritance is enabled, CSS Styles
    // inherited from parent element cannot be fully resolved in parallel
    // flush pass, thus only in such scenario, kDirtyPropagateInherited flag
    // need to preserved to force refresh in next pass
    dirty_ &= ~kDirtyPropagateInherited;
  }

  // Process update_map for cloned elements.
  if (dirty_ & kDirtyCloned) {
    // Because cloned elements typically do not undergo style changes,
    // animation-related styles must be reapplied to initiate keyframe or
    // transition animations.
    for (const auto &pair : parsed_styles_map_) {
      if (CSSProperty::IsTransitionProps(pair.first) ||
          CSSProperty::IsKeyframeProps(pair.first)) {
        parsed_styles.insert_or_assign(pair.first, pair.second);
      }
    }
    dirty_ &= ~kDirtyCloned;
  }

  // Process reset before update styles.

  // If the new animator is activated and this element has been created
  // before, we need to reset the transition styles in advance. Additionally,
  // the transition manager should verify each property to decide whether to
  // intercept the reset. Therefore, we break down the operations related to
  // the transition reset process into three steps:
  // 1. We check whether we need to reset transition styles in advance.
  // 2. If these styles have been reset beforehand, we can skip the transition
  // styles in the later steps.
  // 3. We review each property to determine whether the reset should be
  // intercepted.
  bool should_consume_trans_styles_in_advance =
      ShouldConsumeTransitionStylesInAdvance();
  // #1. Consume all transition styles in advance, either update_map or
  // reset_map.
  if (should_consume_trans_styles_in_advance) {
    has_transition_props_ |= ResetTransitionStylesInAdvance(reset_style_ids);
  }
  auto &update_map =
      force_use_current_parsed_style_map ? parsed_styles_map_ : parsed_styles;
  if (should_consume_trans_styles_in_advance) {
    has_transition_props_ |= ConsumeTransitionStylesInAdvance(update_map);
  }

  // #2. Check whether direction need reset
  bool direction_reset = false;
  bool text_align_reset = false;
  for (const auto &id : reset_style_ids) {
    // #2. If these transition styles have been reset beforehand, skip them
    // here.
    if (should_consume_trans_styles_in_advance &&
        CSSProperty::IsTransitionProps(id)) {
      continue;
    }
    // #3. Review each property to determine whether the reset should be
    // intercepted.
    if (ShouldUseLegacyTransitionInterception() && css_transition_manager_ &&
        css_transition_manager_->ConsumeCSSProperty(id, CSSValue())) {
      continue;
    }

    if (id == kPropertyIDDirection) {
      direction_reset = true;
    }

    // #4. If it is text-align property, delay reset to next step.
    if (id == kPropertyIDTextAlign) {
      text_align_reset = true;
      continue;
    }

    // Since the previous element styles cannot be accessed in element, we
    // need to record some necessary styles which New Animator transition
    // needs, and it needs to be saved before rtl converted logic.
    ResetElementPreviousStyle(id);
    auto direction_aware_pair = ConvertRtlCSSPropertyID(id);
    ResetStyleInternal(direction_aware_pair.second);
    need_update = true;
  }

  // #5. Reset text_align property depending on whether direction is changed
  if (text_align_reset) {
    // #5.1 Remove id from inherited_styles_
    CSSPropertyID text_align_id = CSSPropertyID::kPropertyIDTextAlign;
    WillResetCSSValue(text_align_id);
    // #5.2 Check whether direction property is changed
    auto direction_updated =
        update_map.find(CSSPropertyID::kPropertyIDDirection) !=
        update_map.end();
    auto direction_changed = direction_reset || direction_updated;
    // #5.3 Update element text_align depending on whether direction is
    // changed
    ResetTextAlign(update_map, direction_changed);
  }

  // process direction: rtl/lynx-rtl firstly
  if (IsDirectionChangedEnabled()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_DIRECTION_CHANGED,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    do {
      // case 1: direction changed, trigger to re calculate all direction
      // related styles case 2: only direction related style updated, just do
      // rtl for this style
      auto get_direction = [](const auto &update_map,
                              const auto &updated_inherited_map,
                              const auto &pre_direction) {
        auto update_map_it =
            update_map.find(CSSPropertyID::kPropertyIDDirection);
        if (update_map_it != update_map.end()) {
          return std::make_pair(update_map_it->second,
                                static_cast<starlight::DirectionType>(
                                    update_map_it->second.GetNumber()));
        }
        if (updated_inherited_map.has_value()) {
          auto updated_inherited_map_it =
              updated_inherited_map->find(CSSPropertyID::kPropertyIDDirection);
          if (updated_inherited_map_it != updated_inherited_map->end()) {
            return std::make_pair(
                updated_inherited_map_it->second,
                static_cast<starlight::DirectionType>(
                    updated_inherited_map_it->second.GetNumber()));
          }
        }
        return std::make_pair(CSSValue(), pre_direction);
      };

      auto previous_direction = computed_css_style()->GetDirection();
      auto new_direction = get_direction(update_map, updated_inherited_styles_,
                                         previous_direction);
      if (new_direction.second == previous_direction) {
        break;
      }

      // Reset all direction related styles when not switching between normal
      // and ltr
      if (IsAnyRTL(new_direction.second) || IsAnyRTL(previous_direction)) {
        if (updated_inherited_styles_.has_value()) {
          for (const auto &css_pair : *updated_inherited_styles_) {
            ResetDirectionAwareProperty(css_pair.first, css_pair.second);
          }
        }
        for (const auto &css_pair : parsed_styles_map_) {
          ResetDirectionAwareProperty(css_pair.first, css_pair.second);
        }
      }
      if (is_text() || NeedProcessDirection()) {
        auto current_text_align = CSSValue(starlight::TextAlignType::kStart);
        current_text_align =
            ResolveCurrentStyleValue(kPropertyIDTextAlign, current_text_align);
        DynamicCSSStylesManager::UpdateDirectionAwareDefaultStyles(
            this, new_direction.second, current_text_align);
      }
      SetStyleInternal(kPropertyIDDirection, new_direction.first);
    } while (false);
  }

  bool root_font_size_changed =
      GetCurrentRootFontSize() != GetRecordedRootFontSize();
  if (root_font_size_changed) {
    SetFontSizeForAllElement(GetFontSize(), GetCurrentRootFontSize());
    UpdateLayoutNodeFontSize(GetFontSize(), GetCurrentRootFontSize());
  }

  // TODO: A refactor of the animation-related style handling is needed later,
  // once the correct dependencies between animation and other special CSS
  // property changes are identified. set updated Styles to element in the end
  const StyleMap *inherited_styles_to_consume =
      EnableLayoutInElementMode() ? &changed_inherited_styles
                                  : updated_inherited_styles_.get();
  if (!update_map.empty() ||
      (inherited_styles_to_consume != nullptr &&
       !inherited_styles_to_consume->empty()) ||
      (styles_from_attributes_.has_value() &&
       !styles_from_attributes_->empty())) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_SET_STYLE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    // if kDirtyPropagateInherited, need to delay to SetStyle in inherit
    // process
    ConsumeStyle(update_map, IsCSSInheritanceEnabled()
                                 ? inherited_styles_to_consume
                                 : nullptr);
    need_update = true;
  }

  // direction change: we always handle direction change after all styles
  // resolved
  if (pending_updated_direction_related_styles_.has_value()) {
    for (const auto &style_pair : *pending_updated_direction_related_styles_) {
      TryDoDirectionRelatedCSSChange(style_pair.first, style_pair.second.first,
                                     style_pair.second.second);
    }
  }

  // Handle font size change
  // TODO: A refactor of the font-size-related style handling is needed later,
  // once the correct dependencies between font-size and other special CSS
  // property(text-align, direction) changes are identified.
  if (dirty_ & kDirtyFontSize) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_FONT_SIZE_CHANGE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    do {
      // If `dirty_ & kDirtyCreated`, the `parsed_styles_map_` has already
      // been fully consumed, so there is no possibility of `update_map` being
      // different from `parsed_styles_map_`. Therefore, skip this logic.
      if (dirty_ & kDirtyCreated) {
        break;
      }

      // If `dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateEm ==
      // false` and `root_font_size_changed` and `dynamic_style_flags_ &
      // DynamicCSSStylesManager::kUpdateRem == false`, it indicates that the
      // current `parsed_styles_map_` does not contain any font size-sensitive
      // styles, and thus this part of the processing logic can be skipped.
      if (!(dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateEm) &&
          !(root_font_size_changed &&
            dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateRem)) {
        break;
      }

      // We need to reset the styles for the following style pairs because
      // they are possibly font size-sensitive:
      // 1. If the unit of the style property value is EM, CALC, MAP or ARRAY
      // 2. If the unit of the style property value is REM and
      // `root_font_size_changed`
      // 3. If the style property ID is `kPropertyIDTransform` or
      // `kPropertyIDLineHeight`
      auto should_update_em_rem_style = [](const auto &style_pair,
                                           bool root_font_size_changed) {
        return style_pair.second.GetPattern() == CSSValuePattern::EM ||
               style_pair.second.GetPattern() == CSSValuePattern::CALC ||
               style_pair.second.GetPattern() == CSSValuePattern::MAP ||
               style_pair.second.GetPattern() == CSSValuePattern::ARRAY ||
               (style_pair.second.GetPattern() == CSSValuePattern::REM &&
                root_font_size_changed) ||
               style_pair.first == CSSPropertyID::kPropertyIDTransform ||
               style_pair.first == CSSPropertyID::kPropertyIDLineHeight;
      };

      // If the style pair is font size-sensitive and the current `update_map`
      // does not include this style pair, then force the reset of this style
      // pair. And process kPropertyIDFontSize first.
      auto iter = parsed_styles_map_.find(CSSPropertyID::kPropertyIDFontSize);
      if (iter != parsed_styles_map_.end() &&
          should_update_em_rem_style(*iter, root_font_size_changed) &&
          update_map.find(CSSPropertyID::kPropertyIDFontSize) ==
              update_map.end()) {
        SetFontSize(iter->second);
        need_update = true;
      }

      for (const auto &style : parsed_styles_map_) {
        bool need_handle_pending_updated_direction_related_style =
            pending_updated_direction_related_styles_.has_value() &&
            pending_updated_direction_related_styles_->find(style.first) !=
                pending_updated_direction_related_styles_->end();
        if (style.first != CSSPropertyID::kPropertyIDFontSize &&
            should_update_em_rem_style(style, root_font_size_changed) &&
            update_map.find(style.first) == update_map.end()) {
          if (need_handle_pending_updated_direction_related_style) {
            auto style_pair =
                *pending_updated_direction_related_styles_->find(style.first);
            TryDoDirectionRelatedCSSChange(style.first, style_pair.second.first,
                                           style_pair.second.second);
          } else {
            SetStyleInternal(style.first, style.second);
          }
          need_update = true;
        }
      }
    } while (false);
    dirty_ &= ~kDirtyFontSize;
  }

  if (pending_updated_direction_related_styles_.has_value()) {
    // reset cached style map impacted by direction
    pending_updated_direction_related_styles_.reset();
  }

  FinalizeAnimationPropsChange(need_update);
}

ParallelFlushReturn Element::PrepareForCreateOrUpdate() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PREPARE_FOR_CRATE_OR_UPDATE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  bool need_update = false;

  // Need process attributes first.
  need_update = ConsumeAllAttributes();

  need_update |= FlushCustomLayoutFunctions();

  // If it's the first flush of the element and parsed_styles_map_ is empty, we
  // can take the fast path, directly using parsed_styles_map_ as the updated
  // style. If the element is cloned, its parsed_styles_map_ may not be empty
  // and be in the kDirtyCreated state at the same time.
  bool force_use_current_parsed_style_map =
      (dirty_ & kDirtyCreated) && parsed_styles_map_.empty();
  StyleMap parsed_styles;
  base::InlineVector<CSSPropertyID, 16> reset_style_ids;

  if (this->is_greedy_parallel_flush() && IsCSSInheritanceEnabled()) {
    MarkDirtyLite(kDirtyPropagateInherited);
  }

  const bool keyframe_events_changed =
      (dirty_ & kDirtyEvent) && css_keyframe_manager_ &&
      css_keyframe_manager_->InvalidatePlatformKeyframesForIterationEvents();
  has_keyframe_props_changed_ |= keyframe_events_changed;
  if (element_manager()->EnableSimpleStyle()) {
    ResolveSimpleStyles();
    if (has_keyframe_props_changed_) {
      HandleDelayTask([this]() { HandleKeyframePropsChange(); });
    }
  } else {
    if (keyframe_events_changed &&
        element_manager()->EnableNewStylingPipeline()) {
      MarkDirtyLite(kDirtyStyle);
    }
    ResolveCSSStyles(parsed_styles, reset_style_ids, need_update,
                     force_use_current_parsed_style_map);
  }

  // Pseudo-element resolution can emit platform attributes, including resets.
  // Consume them in this flush before parallel resolve validates dirty bits.
  if (dirty_ & kDirtyAttr) {
    need_update |= ConsumeAllAttributes();
  }

  // Removing a layer hook resets the resolved CSS properties. Install drawing
  // bindings after style resolution so it cannot overwrite those dirty bits.
  need_update |= FlushCustomDrawHandler();

  // If props, styles or custom layout functions changed, this patch needs to
  // trigger layout.
  if (need_update || dirty_ & kDirtyCreated || dirty_ & kDirtyForceUpdate) {
    RequestLayout();
  }

  // events
  if (dirty_ & kDirtyEvent) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_EVENTS,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    // OPTME(linxs): pass event diff result later?
    // Rebuild Fragment event names from the current handlers so removed
    // events are cleared.
    auto *fragment = EnableFragmentLayerRender() ? fragment_impl() : nullptr;
    if (fragment != nullptr) {
      fragment->ClearEventNames();
    }
    element_manager_->ResolveEvents(data_model_.get(), this);
    dirty_ &= ~kDirtyEvent;
  }

  // gestures
  if (dirty_ & kDirtyGesture) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_GESTURES,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    PreparePropBundleIfNeed();
    element_manager_->ResolveGestures(data_model_.get(), this);
    dirty_ &= ~kDirtyGesture;
    need_update = true;
  }

  // dataset
  if (dirty_ & kDirtyDataset) {
    // Pass the element's dataset as an attribute, with the key 'dataset', into
    // the propbundle for LynxUI.
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_DATASET);
    PreparePropBundleIfNeed();
    lepus::Value dataset_val(lepus::Dictionary::Create());
    for (const auto &pair : data_model()->dataset()) {
      dataset_val.SetProperty(pair.first, pair.second);
    }
    if (EnableFragmentLayerRender()) {
      if (auto fragment = fragment_impl()) {
        fragment->SetEventProp(PlatformEventPropName::kDataset, dataset_val);
      }
    }
    prop_bundle_->SetProps("dataset", pub::ValueImplLepus(dataset_val));
    dirty_ &= ~kDirtyDataset;
    need_update = true;
  }

  {
    // FIXME(linxs): [workaround]!!!!!to be removed later, current layout has an
    // issue: inline node can not mark parent dirty when only layout property
    // updated!
    if (need_update && !prop_bundle_ && is_inline_element()) {
      PreparePropBundleIfNeed();
    }
  }

  // Commit Create or Update UI Ops
  PerformElementContainerCreateOrUpdate(need_update, true);

  if (ShouldProcessParallelTasks()) {
    return CreateParallelTaskHandler();
  }

  FlushPendingInvokeTasks();
  VerifyKeyframePropsChangedHandling();

  return []() {};
}

bool Element::ShouldPreserveLayoutOnlyForInheritedPlatformStyle(
    CSSPropertyID id, const CSSIDBitset &source_style_ids) {
  // Legacy inheritance consumes platform text props through InheritValue(),
  // which avoids the normal non-layout style path that invalidates layout-only.
  const bool layout_only_relevant = can_be_layout_only_ || is_layout_only_;
  return layout_only_relevant && IsCSSInheritanceEnabled() &&
         GetParentComputedCSSStyle() != nullptr && IsInheritable(id) &&
         starlight::ComputedCSSStyle::IsPlatformInheritableProperty(id) &&
         !source_style_ids.Has(id);
}

void Element::ReplayChangedStyleSideEffect(CSSPropertyID id,
                                           const CSSValue &value,
                                           StyleSideEffectReplayMode mode) {
  CheckDynamicUnit(id, value, false);
  MarkLayoutInElementTextMeasurerPropertyIfNeeded(id);
  const bool preserve_layout_only =
      mode == StyleSideEffectReplayMode::kPreserveLayoutOnly;

  const bool is_layout_only = LayoutProperty::IsLayoutOnly(id);
  const bool need_layout = is_layout_only || LayoutProperty::IsLayoutWanted(id);
  if (need_layout) {
    const bool was_fixed = is_fixed_;
    CheckFixedSticky(id, value);
    if (id == kPropertyIDPosition && was_fixed != is_fixed_) {
      UpdateFixedNodeSet();
    }
    UpdateLayoutNodeStyle(id, value);
    if (element_manager()->GetEnableDumpElementTree()) {
      (*layout_styles_)[id] = value;
    }
  }

  if (is_layout_only) {
    if (EnableLayoutInElementMode()) {
      RequestLayout();
    }
    return;
  }

  if (EnableFragmentLayerRender()) {
    if (IsSubtreeProperty(id)) {
      element_container()->InvalidateForSubtreeProperty();
    } else {
      element_container()->InvalidateForRedraw();
    }
  }

  ReplayElementSpecificStyleSideEffect(id);

  if (id == kPropertyIDOverflow || id == kPropertyIDOverflowX ||
      id == kPropertyIDOverflowY) {
    if (!preserve_layout_only && !computed_css_style()->IsOverflowXY()) {
      has_layout_only_props_ = false;
    }
    return;
  }

  if (!preserve_layout_only &&
      (!enable_extended_layout_only_opt_ || !IsExtendedLayoutOnlyProps(id))) {
    has_layout_only_props_ = false;
  }
  if (CSSProperty::IsTransitionProps(id) || CSSProperty::IsKeyframeProps(id)) {
    has_non_flatten_attrs_ = true;
  } else {
    CheckHasNonFlattenCSSProps(id);
  }
}

void Element::ReplayResetStyleSideEffect(CSSPropertyID id,
                                         StyleSideEffectReplayMode mode) {
  MarkLayoutInElementTextMeasurerPropertyIfNeeded(id);
  if (id == kPropertyIDFontSize) {
    return;
  }
  const bool preserve_layout_only =
      mode == StyleSideEffectReplayMode::kPreserveLayoutOnly;

  const bool is_layout_only = LayoutProperty::IsLayoutOnly(id);
  const bool need_layout = is_layout_only || LayoutProperty::IsLayoutWanted(id);
  if (need_layout) {
    ResetLayoutNodeStyle(id);
    if (element_manager()->GetEnableDumpElementTree() &&
        layout_styles_.has_value()) {
      layout_styles_->erase(id);
    }
    if (is_layout_only && EnableLayoutInElementMode()) {
      RequestLayout();
    }
  }

  if (id == kPropertyIDPosition) {
    const bool was_fixed = is_fixed_;
    if (was_fixed) {
      fixed_changed_ = true;
    }
    is_sticky_ = false;
    is_fixed_ = false;
    if (was_fixed) {
      UpdateFixedNodeSet();
    }
  }

  if (is_layout_only) {
    return;
  }

  if (EnableFragmentLayerRender()) {
    if (IsSubtreeProperty(id)) {
      element_container()->InvalidateForSubtreeProperty();
    } else {
      element_container()->InvalidateForRedraw();
    }
  }

  ReplayElementSpecificStyleSideEffect(id);

  if (!preserve_layout_only) {
    has_layout_only_props_ = false;
  }
  if (CSSProperty::IsTransitionProps(id) || CSSProperty::IsKeyframeProps(id)) {
    has_non_flatten_attrs_ = true;
  }
}

void Element::CommitFontContext(
    const starlight::ComputedCSSStyle &computed_style, double old_font_size,
    double old_root_font_size) {
  const auto new_font_size = computed_style.GetFontSize();
  const auto new_root_font_size = computed_style.GetRootFontSize();

  if (base::FloatsNotEqual(old_font_size, new_font_size)) {
    NotifyUnitValuesUpdatedToAnimation(DynamicCSSStylesManager::kUpdateEm);
  }
  if (base::FloatsNotEqual(old_root_font_size, new_root_font_size)) {
    NotifyUnitValuesUpdatedToAnimation(DynamicCSSStylesManager::kUpdateRem);
  }

  SetFontSizeForAllElement(new_font_size, new_root_font_size);
  UpdateLayoutNodeFontSize(new_font_size, new_root_font_size);
}

Element::NewPipelineStyleMutationPlan
Element::BuildNewPipelineStyleMutationPlan(
    const NewPipelineStyleResolveResult &resolved_styles,
    const NewPipelineDynamicStyleInputs &dynamic_inputs,
    DynamicCSSStylesManager::StyleUpdateFlags requested_dynamic_flags,
    bool first_render, double old_font_size, double old_root_font_size) const {
  NewPipelineStyleMutationPlan plan;
  plan.first_render = first_render;
  plan.source_style_ids =
      CSSIDBitset::FromKeys(resolved_styles.resolved_style_map);

  const auto *previous_final_style =
      first_render ? nullptr : resolved_styles.previous_final_style;
  const auto &current_values = resolved_styles.final_style->GetResolvedValues();
  static const StyleMap empty_style_map;
  const auto &previous_values = previous_final_style != nullptr
                                    ? previous_final_style->GetResolvedValues()
                                    : empty_style_map;

  if (previous_values.empty()) {
    for (const auto &[id, value] : current_values) {
      plan.AddUpdate(id, value);
    }
  } else if (current_values.empty()) {
    for (const auto &[id, _] : previous_values) {
      plan.AddReset(id);
    }
  } else {
    std::array<const CSSValue *, kCSSPropertyCount> previous_values_by_id{};
    for (const auto &[id, value] : previous_values) {
      DCHECK(CSSProperty::IsPropertyValid(id));
      previous_values_by_id[static_cast<size_t>(id)] = &value;
    }

    CSSIDBitset current_value_ids;
    for (const auto &[id, value] : current_values) {
      DCHECK(CSSProperty::IsPropertyValid(id));
      current_value_ids.Set(id);
      const auto *old_value = previous_values_by_id[static_cast<size_t>(id)];
      if (old_value == nullptr || *old_value != value) {
        plan.AddUpdate(id, value);
      }
    }

    for (const auto &[id, _] : previous_values) {
      if (!current_value_ids.Has(id)) {
        plan.AddReset(id);
      }
    }
  }

  plan.custom_properties_changed = CustomPropertiesChanged(
      previous_final_style, *resolved_styles.final_style);
  if (plan.custom_properties_changed) {
    for (const auto id : resolved_styles.variable_dependent_ids) {
      auto it = current_values.find(id);
      auto old_it = previous_values.find(id);
      if (it != current_values.end() &&
          (old_it == previous_values.end() || old_it->second != it->second)) {
        plan.AddUpdate(id, it->second);
      }
    }
  }

  plan.font_size_context_changed = base::FloatsNotEqual(
      old_font_size, resolved_styles.final_style->GetFontSize());
  plan.root_font_size_context_changed = base::FloatsNotEqual(
      old_root_font_size, resolved_styles.final_style->GetRootFontSize());

  auto effective_dynamic_flags = requested_dynamic_flags;
  if (plan.font_size_context_changed) {
    effective_dynamic_flags |= DynamicCSSStylesManager::kUpdateEm;
  }
  if (plan.root_font_size_context_changed) {
    effective_dynamic_flags |= DynamicCSSStylesManager::kUpdateRem;
  }

  if (effective_dynamic_flags != 0) {
    const auto &css_config = element_manager()->GetDynamicCSSConfigs();
    for (const auto &[id, value] : dynamic_inputs.resolved_style_map) {
      const auto value_flags = DynamicCSSStylesManager::GetValueFlags(
          id, value, css_config.unify_vw_vh_behavior_,
          element_manager()->FixFilterDynamicUpdateBug());
      if ((value_flags & effective_dynamic_flags) != 0) {
        plan.AddUpdate(id, value);
      }
    }
  }

  return plan;
}

bool Element::MaterializeNewPipelineStyleMutationPlan(
    const NewPipelineStyleMutationPlan &plan,
    const starlight::ComputedCSSStyle &baseline_style,
    starlight::ComputedCSSStyle &final_style) const {
  auto should_materialize_dirty_bit = [this](CSSPropertyID id) {
    // Layout-only changes are replayed to layout bundles from the mutation
    // plan. Generic style dirty bits are consumed by the platform prop bundle.
    // In layout-in-element mode, the legacy pipeline also wrote supported
    // layout-only properties through ComputedCSSStyle, which could create an
    // empty prop bundle and drive UpdatePaintingNode().
    return !LayoutProperty::IsLayoutOnly(id) || EnableLayoutInElementMode();
  };
  const auto &baseline_context = baseline_style.GetMeasureContext();
  starlight::ComputedCSSStyle replay_style(
      baseline_context.layouts_unit_per_px_,
      baseline_context.physical_pixels_per_layout_unit_);
  replay_style.CopyFrom(baseline_style);
  replay_style.ClearDirtyBits();

  if (plan.reset_ids.Has(kPropertyIDFontSize)) {
    replay_style.SetFontSize(final_style.GetFontSize(),
                             final_style.GetRootFontSize());
    replay_style.ResetValue(kPropertyIDFontSize);
  }
  if (plan.update_ids.Has(kPropertyIDFontSize)) {
    auto it = plan.update_values.find(kPropertyIDFontSize);
    if (it != plan.update_values.end()) {
      replay_style.SetFontSize(final_style.GetFontSize(),
                               final_style.GetRootFontSize());
      replay_style.SetValue(kPropertyIDFontSize, it->second);
    }
  }

  for (const auto id : plan.reset_ids) {
    if (id == kPropertyIDFontSize || !should_materialize_dirty_bit(id)) {
      continue;
    }
    replay_style.ResetValue(id);
  }

  for (const auto id : plan.update_ids) {
    if (id == kPropertyIDFontSize || !should_materialize_dirty_bit(id)) {
      continue;
    }
    auto it = plan.update_values.find(id);
    if (it != plan.update_values.end()) {
      replay_style.SetValue(id, it->second);
    }
  }

  final_style.CopyDirtyBitsFrom(replay_style);
  return final_style.IsDirty();
}

bool Element::HasInheritedPropertyMutation(
    const NewPipelineStyleMutationPlan &plan) const {
  const auto &configs = element_manager()->GetDynamicCSSConfigs();
  const auto &inheritable_props =
      !configs.custom_inherit_list_.empty()
          ? configs.custom_inherit_list_
          : DynamicCSSStylesManager::GetInheritableProps();
  bool result = false;
  auto check_property = [&result, &inheritable_props](const auto id) {
    result |= id != kPropertyIDFontSize &&
              inheritable_props.find(id) != inheritable_props.end();
  };
  for (const auto id : plan.update_ids) {
    check_property(id);
  }
  for (const auto id : plan.reset_ids) {
    check_property(id);
  }
  return result;
}

void Element::ReplayMaterializedStyleSideEffects(
    const starlight::ComputedCSSStyle &computed_style,
    CSSIDBitset *replayed_ids, const NewPipelineStyleMutationPlan *plan) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              FIBER_ELEMENT_REPLAY_MATERIALIZED_STYLE_SIDE_EFFECTS);
  auto mark_replayed = [replayed_ids](CSSPropertyID id) {
    if (replayed_ids != nullptr) {
      replayed_ids->Set(id);
    }
  };
  auto replay_mode = [this, plan](CSSPropertyID id) {
    return plan != nullptr && ShouldPreserveLayoutOnlyForInheritedPlatformStyle(
                                  id, plan->source_style_ids)
               ? StyleSideEffectReplayMode::kPreserveLayoutOnly
               : StyleSideEffectReplayMode::kNormal;
  };

  computed_style.ForEachResetProperty([&](const auto id) {
    ReplayResetStyleSideEffect(id, replay_mode(id));
    mark_replayed(id);
  });

  const auto &resolved_values = computed_style.GetResolvedValues();
  computed_style.ForEachChangedProperty([&](const auto id) {
    if (id == kPropertyIDFontSize) {
      return;
    }
    auto it = resolved_values.find(id);
    if (it == resolved_values.end()) {
      return;
    }
    ReplayChangedStyleSideEffect(id, it->second, replay_mode(id));
    mark_replayed(id);
  });
}

void Element::ReplayNewPipelineStyleMutationPlanSideEffects(
    const NewPipelineStyleMutationPlan &plan, CSSIDBitset *replayed_ids) {
  auto already_replayed = [replayed_ids](CSSPropertyID id) {
    return replayed_ids != nullptr && replayed_ids->Has(id);
  };
  auto mark_replayed = [replayed_ids](CSSPropertyID id) {
    if (replayed_ids != nullptr) {
      replayed_ids->Set(id);
    }
  };

  for (const auto id : plan.reset_ids) {
    if (already_replayed(id)) {
      continue;
    }
    const auto mode = ShouldPreserveLayoutOnlyForInheritedPlatformStyle(
                          id, plan.source_style_ids)
                          ? StyleSideEffectReplayMode::kPreserveLayoutOnly
                          : StyleSideEffectReplayMode::kNormal;
    ReplayResetStyleSideEffect(id, mode);
    mark_replayed(id);
  }

  for (const auto &[id, value] : plan.update_values) {
    if (already_replayed(id) || id == kPropertyIDFontSize) {
      continue;
    }
    const auto mode = ShouldPreserveLayoutOnlyForInheritedPlatformStyle(
                          id, plan.source_style_ids)
                          ? StyleSideEffectReplayMode::kPreserveLayoutOnly
                          : StyleSideEffectReplayMode::kNormal;
    ReplayChangedStyleSideEffect(id, value, mode);
    mark_replayed(id);
  }
}

void Element::ReplayDynamicResolvedStyleSideEffects(
    const StyleMap &resolved_style_map,
    DynamicCSSStylesManager::StyleUpdateFlags update_flags,
    const CSSIDBitset &replayed_ids, const CSSIDBitset *source_style_ids,
    const CSSIDBitset *inherited_dynamic_ids) {
  if (update_flags == 0) {
    return;
  }
  const auto &css_config = element_manager()->GetDynamicCSSConfigs();
  for (const auto &[id, value] : resolved_style_map) {
    if (replayed_ids.Has(id) || id == kPropertyIDFontSize ||
        CSSProperty::IsTransitionProps(id) ||
        CSSProperty::IsKeyframeProps(id)) {
      continue;
    }
    const auto value_flags = DynamicCSSStylesManager::GetValueFlags(
        id, value, css_config.unify_vw_vh_behavior_,
        element_manager()->FixFilterDynamicUpdateBug());
    if ((value_flags & update_flags) == 0) {
      continue;
    }
    const bool preserve_layout_only =
        source_style_ids != nullptr && inherited_dynamic_ids != nullptr &&
        inherited_dynamic_ids->Has(id) &&
        ShouldPreserveLayoutOnlyForInheritedPlatformStyle(id,
                                                          *source_style_ids);
    ReplayChangedStyleSideEffect(
        id, value,
        preserve_layout_only ? StyleSideEffectReplayMode::kPreserveLayoutOnly
                             : StyleSideEffectReplayMode::kNormal);
  }
}

void Element::FlushActionsAsRoot() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_FLUSH_ACTIONS_AS_ROOT,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (parent() == nullptr) {
    LOGE("Element::FlushActionsAsRoot failed since parent is nullptr");
    return;
  }

  // find the first non wrapper && non dirty parent to get the flush option
  auto *flush_parent = parent();

  // find the first non dirty parent to do flush,if flush from subtree
  if (flush_parent->dirty()) {
    LOGW("Element::FlushActionsAsRoot maybe from a wrong parent, this tag:"
         << tag_.str() << ",component:" << ParentComponentEntryName());
    return flush_parent->FlushActionsAsRoot();
  }

  // find the first non block parent to get the flush option for AirModeFiber
  if (element_manager()->IsAirModeFiberEnabled() && is_block() &&
      flush_parent) {
    return flush_parent->FlushActionsAsRoot();
  }

  // find the first non wrapper parent to get the flush option
  while (flush_parent && flush_parent->is_wrapper()) {
    flush_parent = flush_parent->parent();
  }

  if (!flush_parent) {
    LOGE(
        "Element::FlushActionsAsRoot failed since can not find a clean "
        "flush parent!");
    return;
  }

  if (IsDetached()) {
    LOGE(
        "Element::FlushActionsAsRoot failed since current node is "
        "detached!");
    return;
  }

  element_manager()->SetCurrentEngineThreadId(std::this_thread::get_id());
  ParallelFlushAsRoot();
  element_manager()->DrainPendingElementTemplateChildMounts(this);
  // Flush only Lists in the current physical subtree; leave other instances
  // in the pending queue.
  element_manager()->DrainPendingElementTemplateListUpdates(this);
  FlushActions();
}

void Element::FlushSelf() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_FLUSH_SELF,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (parallel_before_flush_action_tasks_.has_value()) {
    for (const auto &task : *parallel_before_flush_action_tasks_) {
      task();
    }
    parallel_before_flush_action_tasks_.reset();
  }

  if ((dirty_ & ~kDirtyTreeMask) != 0) {
    // create or update Platform Op
    PrepareForCreateOrUpdate();
  }

  // handle fixed style changed if needed
  if (fixed_changed_) {
    HandleSelfFixedChange();
    fixed_changed_ = false;
  }
}

// need parent's option
void Element::FlushActions() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_FLUSH_ACTIONS,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!flush_required_) {
    return;
  }

  // Step I: Handle Action for current element: Prepare&HandleFixedChange
  FlushSelf();

  // Step II: process insert or remove related actions
  PrepareAndGenerateChildrenActions();

  // Throw exception on purpose to catch logic flaw
  DCHECK(dirty_ == 0);

  InvalidateChildrenIfNeeded();

  // Step III: recursively call FlushActions for each child
  for (const auto &child : scoped_children_) {
    child->InvalidateFollowingSiblingsIfNeeded();
    if (NeedPropagateInheritedDirtyFlag(false)) {
      child->MarkDirtyLite(kDirtyPropagateInherited);
    }
    child->FlushActions();
  }
  // below flags should be delayed until children flushed
  children_propagate_inherited_styles_flag_ = false;
  reset_inherited_ids_.reset();

  flush_required_ = false;
  is_async_flush_root_ = false;
}

void Element::OnParallelFlushAsRoot(PerfStatistic &stats) {
  stats.enable_report_stats_ =
      element_manager()->GetEnableReportThreadedElementFlushStatistic();
  stats.total_processing_start_ = base::CurrentTimeMicroseconds();
}

void Element::PrepareSelfForThreadedElementResolution() {
  EnsureTagInfo();
  GetRelatedCSSFragment();
  if (is_component()) {
    static_cast<ComponentElement *>(this)->GetCSSFragment();
  }
}

bool Element::ShouldFallbackToSerialForNewStylingPipeline() const {
  return element_manager()->GetEnableParallelElement() &&
         element_manager()->EnableNewStylingPipeline() &&
         !element_manager()->EnableLevelOrderTraversing();
}

void Element::ParallelFlushAsRoot() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PARALLEL_FLUSH_AS_ROOT);
  if (!element_manager()->GetEnableParallelElement()) {
    return;
  }
  if (ShouldFallbackToSerialForNewStylingPipeline()) {
    return;
  }
  if (element_manager()->GetEnableParallelElement() &&
      element_manager()->EnableLevelOrderTraversing()) {
    TreeResolver::TraverseDom(this, TreeResolver::kWorkUnitSize);
    element_manager()->FlushLevelOrderTasks();
    element_manager()->WaitForAllLevelOrderResolveTasks();
    return;
  }
  {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_TASK_RUNNER_WAIT_FOR_COMPLETION);
    element_manager()->GetTasmWorkerTaskRunner()->WaitForCompletion();
  }
  ParallelFlushRecursively();

  auto &task_queue = element_manager()->ParallelTasks();
  if (task_queue.empty()) {
    return;
  }

  uint32_t total_task_count = static_cast<uint32_t>(task_queue.size());

  PerfStatistic perf_stats(total_task_count);
  OnParallelFlushAsRoot(perf_stats);

  while (!task_queue.empty()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSUME_PARALLEL_TASK);
    if (task_queue.front().get()->GetFuture().wait_for(
            std::chrono::seconds(element_manager()->GetTaskWaitTimeout())) ==
        std::future_status::ready) {
      TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSUME_LEFT_ITER);
      task_queue.front().get()->GetFuture().get()();
      task_queue.pop_front();
    } else if (task_queue.back().get()->Run()) {
      TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSUME_RIGHT_ITER);
      task_queue.back().get()->GetFuture().get()();
      task_queue.pop_back();
      ++perf_stats.engine_thread_task_count_;
    } else {
      TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_WAIT_LEFT_ITER);
      ParallelFlushReturn task;
      if (perf_stats.enable_report_stats_) {
        uint64_t wait_start = base::CurrentTimeMicroseconds();
        task = task_queue.front().get()->GetFuture().get();
        perf_stats.total_waiting_time_ +=
            (base::CurrentTimeMicroseconds() - wait_start);
      } else {
        task = task_queue.front().get()->GetFuture().get();
      }

      task();
      task_queue.pop_front();
    }
  }

  DidParallelFlushAsRoot(perf_stats);
}

void Element::DidParallelFlushAsRoot(PerfStatistic &stats) {
  if (stats.enable_report_stats_) {
    uint64_t total_processing_end = base::CurrentTimeMicroseconds();
    report::EventTracker::OnEvent(
        [perf_stats = std::move(stats),
         total_processing_end](report::MoveOnlyEvent &event) {
          auto thread_pool_task_count = perf_stats.total_task_count_ -
                                        perf_stats.engine_thread_task_count_;
          event.SetName("lynxsdk_threaded_element_flush_statistic");
          event.SetProps("total_task_count", perf_stats.total_task_count_);
          event.SetProps("thread_pool_task_count", thread_pool_task_count);
          event.SetProps("mode", kFiberParallelPrepareMode);
          event.SetProps("tasm_thread_processing_duration",
                         static_cast<int>(total_processing_end -
                                          perf_stats.total_processing_start_));
          event.SetProps("tasm_thread_waiting_duration",
                         static_cast<int>(perf_stats.total_waiting_time_));
        });
  }
}

void Element::PostResolveTaskToThreadPool(bool is_engine_thread,
                                          ParallelReduceTaskQueue &task_queue) {
  UpdateResolveStatus(AsyncResolveStatus::kPreparing);
  PrepareSelfForThreadedElementResolution();

  std::promise<ParallelFlushReturn> promise;
  std::future<ParallelFlushReturn> future = promise.get_future();

  auto task_info_ptr = fml::MakeRefCounted<base::OnceTask<ParallelFlushReturn>>(
      [target = this, promise = std::move(promise)]() mutable {
        TRACE_EVENT(
            LYNX_TRACE_CATEGORY,
            FIBER_ELEMENT_PREPARE_FOR_CRATE_OR_UPDATE_ASYNC,
            [target](lynx::perfetto::EventContext ctx) {
              if (target->element_manager()) {
                ctx.event()->add_debug_annotations(
                    INSTANCE_ID,
                    std::to_string(target->element_manager()->GetInstanceId()));
              }
            });

        target->UpdateResolveStatus(AsyncResolveStatus::kResolving);
        target->MarkParallelFlushFlag(kFlagGreedyParallel);
        promise.set_value(target->PrepareForCreateOrUpdate());
      },
      std::move(future));

  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [task_info_ptr]() { task_info_ptr->Run(); },
      base::ConcurrentTaskType::HIGH_PRIORITY);
  task_queue.emplace_back(std::move(task_info_ptr));
}

void Element::ParallelFlushRecursively() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PARALLEL_FLUSH_RECURSIVELY);
  if (!flush_required_) {
    return;
  }

  if (ShouldResolveStyle()) {
    PostResolveTaskToThreadPool(true, element_manager()->ParallelTasks());
  }

  for (const auto &child : scoped_children_) {
    child->ParallelFlushRecursively();
  }
}

void Element::PrepareChildren() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PREPARE_CHILDREN,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  for (auto iter = scoped_children_.begin(); iter != scoped_children_.end();
       ++iter) {
    auto *element_child = iter->get();

    if (NeedPropagateInheritedDirtyFlag(false)) {
      // mark propagateInherited when necessary
      element_child->MarkDirtyLite(kDirtyPropagateInherited);
    }

    if ((element_child->dirty() & ~kDirtyTreeMask) != 0) {
      element_child->PrepareForCreateOrUpdate();
    }

    if (element_child->IsLayoutOnly() && !element_child->is_raw_text()) {
      element_child->PrepareChildren();
    }
  }
}

void Element::PrepareChildForInsertion(Element *child) {
  if (child->dirty() & Element::kDirtyCreated) {
    // make sure the child has been created,before insert op
    if (NeedPropagateInheritedDirtyFlag(false)) {
      child->MarkDirtyLite(Element::kDirtyPropagateInherited);
    }
    child->PrepareForCreateOrUpdate();
  }
  if (child->IsLayoutOnly() && !child->is_raw_text()) {
    for (const auto &grand : child->children()) {
      child->PrepareChildForInsertion(grand.get());
    }
  }
}

void Element::PrepareAndGenerateChildrenActions() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              FIBER_ELEMENT_PREPARE_AND_GENERATE_CHILDREN_ACTIONS,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  // When need propagate inherited styles or tree structure is updated, prepare
  // children
  if (dirty_ & kDirtyTree || children_propagate_inherited_styles_flag_) {
    PrepareChildren();
  }
  // process insert or remove related actions
  if (dirty_ & kDirtyTree) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_CHILDREN_ACTION,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    if (!has_to_store_insert_remove_actions_) {
      for (const auto &child : scoped_children_) {
        auto *element_child = child.get();
        if (!element_child->render_parent()) {
          // if no pending tree actions, we just do insertion here
          if (!element_child->is_fixed() || IsFixedNewOrUnifiedEnabled()) {
            this->HandleInsertChildAction(element_child, -1, nullptr);
          } else {
            if (IsFiberArch()) {
              InsertFixedElement(element_child, nullptr);
            } else {
              element_child->set_need_handle_fixed(true);
            }
          }
        }
      }
    }
    for (size_t action_index = 0; action_index < action_param_list_.size();
         ++action_index) {
      auto &param = action_param_list_[action_index];
      switch (param.type_) {
        case Action::kMoveAct: {
          auto *child = param.child_.get();
          if (child->parent() == nullptr || !child->IsAttached()) {
            // The destination was discarded; only detach the old mount.
            RemoveMoveSource(param);
            break;
          }
          if (!UpdateMoveActionReference(param, action_index + 1)) break;
          // Initial/empty parents may have mounted this child implicitly.
          if (child->render_parent() == this) {
            HandleRemoveChildAction(child);
          } else {
            RemoveMoveSource(param);
          }
          HandleInsertChildAction(child, param.index_, param.ref_node_);
        } break;

        case Action::kMoveOutAct: {
          auto *child = param.child_.get();
          // A later move may have returned the child to this physical source.
          if (child->render_parent() != child->parent() ||
              !child->IsAttached()) {
            RemoveMoveSource(param);
          }
        } break;

        case Action::kInsertChildAct: {
          if (!UpdateMoveActionReference(param, action_index + 1)) break;
          auto *param_child = param.child_.get();
          auto *param_ref = param.ref_node_;
          PrepareChildForInsertion(param_child);
          if (!param.is_fixed_ || IsFixedNewOrUnifiedEnabled()) {
            HandleInsertChildAction(param_child, static_cast<int>(param.index_),
                                    param_ref);
          } else {
            if (IsFiberArch()) {
              InsertFixedElement(param_child, param_ref);
            } else {
              param_child->set_need_handle_fixed(true);
            }
          }
        } break;

        case Action::kRemoveChildAct: {
          auto *param_child = param.child_.get();
          if (!param.is_fixed_ || IsFixedNewOrUnifiedEnabled()) {
            HandleRemoveChildAction(param_child);
          } else {
            RemoveFixedElement(param_child);
          }
        } break;

        case Action::kRemoveIntergenerationAct: {
          auto *param_child = param.child_.get();
          if (param_child->parent() == this) {
            break;
          }
          if (param.is_fixed_ && !IsFixedNewOrUnifiedEnabled()) {
            RemoveFixedElement(param_child);
          } else if (param_child->ZIndex() != 0 || param.is_fixed_) {
            if (param.is_fixed_) {
              // new fixed, remove fixed node and its layout node from its
              // parent.
              param_child->HandleRemoveSelf(this, param_child->render_parent());
            } else {
              // node with z-index only needs remove its element container.
              element_container()->RemoveElementContainerAccordingToElement(
                  param_child, false);
            }
          }
        } break;

        default:
          break;
      }
    }
    dirty_ &= ~kDirtyTreeMask;
    RequestLayout();

    // if has any child, mark the flag true, otherwise set it false
    has_to_store_insert_remove_actions_ = (scoped_children_.size() > 0);
  }

  action_param_list_.clear_and_shrink();

  if (dirty_ & kDirtyReAttachContainer) {
    if (is_fixed_ && !IsFixedNewOrUnifiedEnabled()) {
      InsertFixedElement(this, nullptr);
    } else if (ZIndex() != 0 || is_fixed_) {
      // new fixed.
      if (is_fixed_) {
        // When new fixed is enabled, layout node should be re-inserted to its
        // render_parent, with an full insertion call.
        if (parent_) {
          parent_->HandleInsertChildAction(this, 0, next_render_sibling_);
        }
      } else {
        // z-index only has to insert its element container again.
        HandleContainerInsertion(render_parent_, this, next_render_sibling_);
      }
    }
    dirty_ &= ~kDirtyReAttachContainer;
  }
}

void Element::DetachPendingMoveChildren() {
  // Moved children have already left scoped_children_. Detach them while this
  // source is still alive; its destruction must not leave dangling render
  // links.
  for (const auto &param : action_param_list_) {
    if ((param.type_ == Action::kMoveAct ||
         param.type_ == Action::kMoveOutAct) &&
        param.child_->parent() != this &&
        param.child_->render_parent() == this) {
      HandleRemoveChildAction(param.child_.get());
    }
  }
}

void Element::RemoveMoveSource(const ActionParam &param) {
  auto *source =
      element_manager()->node_manager()->Get(param.source_parent_id_);
  // A destroyed source already detached its pending move children. A stale
  // MoveOut must also leave a child alone after another action has remounted
  // it.
  if (source && param.child_->render_parent() == source) {
    source->HandleRemoveChildAction(param.child_.get());
  }
}

// Prepare the current Insert/Move for this parent without mounting the child.
// param is the current action; its ref is the sibling to insert before.
// next_action_index starts the remaining actions after the current one.
// Return true to execute the action, even if its ref did not need to change.
// Return false to skip a mount superseded by later logical tree operations.
bool Element::UpdateMoveActionReference(ActionParam &param,
                                        size_t next_action_index) {
  // Keep ordinary Insert behavior for batches without indexed moves.
  if (!(dirty_ & kDirtyMove)) return true;

  // A later Move can give the child another logical parent; Remove sets it to
  // null. This old mount is no longer needed. Skip only this Insert/Move, not
  // any queued removal or source cleanup, and leave the action queue intact.
  if (param.child_->parent() != this) return false;

  // A null ref means append. If the child is also last in the final logical
  // order, that instruction is already correct and needs no sibling search.
  if (!param.ref_node_ && param.child_.get() == last_child()) return true;

  // Check whether a candidate sibling still has a mount waiting in this batch.
  const auto mounts_later = [&](Element *child) {
    // Earlier actions have already updated the rendered tree. Inspect only the
    // actions after the current one, through the end of the queue.
    return std::any_of(
        action_param_list_.begin() + next_action_index,
        action_param_list_.end(), [child](const ActionParam &pending) {
          // Only actions operating on this candidate can make it mount later.
          // Insert qualifies directly. Move qualifies only while attached:
          // a detached Move cleans its old source instead of mounting it.
          return pending.child_.get() == child &&
                 (pending.type_ == Action::kInsertChildAct ||
                  (pending.type_ == Action::kMoveAct && child->IsAttached()));
        });
  };

  // Start at the child's next sibling in the final logical order, then search
  // to the right for a sibling that can anchor this mount now.
  for (size_t index = IndexOf(param.child_.get()) + 1;
       index < scoped_children_.size(); ++index) {
    // This is a logical successor, but its physical mount may still be pending.
    auto *ref = scoped_children_[index].get();

    // Skip siblings not mounted under this parent, or whose later Insert/Move
    // can change their position. Neither is a stable insertion anchor yet.
    if (ref->render_parent() != this || mounts_later(ref)) continue;

    // The first usable successor matches the saved ref: keep it unchanged.
    if (param.ref_node_ == ref) return true;

    // Repair only the current action so it inserts before this successor.
    // Do not rewrite the refs of actions that have not been consumed yet.
    param.ref_node_ = ref;
    return true;
  }

  // No usable successor is mounted yet. Append the child for now; subsequent
  // Insert/Move actions will place the remaining siblings in their final order.
  param.ref_node_ = nullptr;
  return true;
}

void Element::HandleInsertChildAction(Element *child, int to_index,
                                      Element *ref_node) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_INSERT_CHILD_ACTION,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });

  auto *parent = this;
  auto *element_ref_node = ref_node;
  child->element_container()->UpdateGlobalInsertionOrder();

  if (child->render_parent() != nullptr) {
    // A moved child may still be attached to its old render parent when the
    // new parent's insert action flushes before the old parent's queued
    // remove action. Detach it first so render sibling links stay local to
    // one parent.
    child->render_parent()->HandleRemoveChildAction(child);
  }

  if (!IsFixedNewOrUnifiedEnabled()) {
    while (element_ref_node != nullptr &&
           (element_ref_node->is_fixed() || element_ref_node->fixed_changed() ||
            element_ref_node->render_parent() == nullptr)) {
      // Two cases:
      // 1. `ref_node` is a fixed node, find its `next_sibling`.
      // 2. `ref_node` changed from fixed to non-fixed; since
      // `ref_node->HandleSelfFixedChange` was not executed, also find its
      // `next_sibling`.
      element_ref_node = element_ref_node->next_sibling();
    }
  }

  StoreLayoutNode(child, element_ref_node);

  if (child->is_wrapper()) {
    // try to mark for wrapper element related.
    FindEnclosingNoneWrapper(parent, child);
  }

  if (UNLIKELY(parent->is_wrapper() || (parent->wrapper_element_count() > 0) ||
               child->is_wrapper())) {
    TreeResolver::AttachChildToTargetParentForWrapper(parent, child,
                                                      element_ref_node);
  } else {
    InsertLayoutNode(child, element_ref_node);
  }

  HandleContainerInsertion(parent, child, element_ref_node);
}

void Element::HandleRemoveChildAction(Element *child) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_REMOVE_CHILD_ACTION,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  child->ResetGlobalInsertionOrder();
  auto *parent = this;

  if (child->render_parent() != this) {
    LOGE("FiberElement remove wrong child node !");
    parent->LogNodeInfo();
    child->LogNodeInfo();
    return;
  }

  int layout_in_element_platform_index = -1;
  if (EnableLayoutInElementMode() && customized_layout_node_ &&
      child->HasLayoutInElementPlatformNode()) {
    layout_in_element_platform_index =
        GetLayoutInElementPlatformChildIndex(child);
  }

  RestoreLayoutNode(child);
  if (!child->is_wrapper() && !child->attached_to_layout_parent() &&
      !child->IsFixedNewOrUnified()) {
    // parent is detached, child is removed from parent, and then the parent is
    // inserted to view tree,but the action is still stored in its parent

    // 1.if the child is not wrapper and not attached to layout tree, just
    // return
    // 2. if the child is wrapper, remove the wrapper's children recursively in
    // RemoveFromParentForWrapperChild
    // 3. if the parent is wrapper, just handle in
    // RemoveFromParentForWrapperChild
    return;
  }

  if (UNLIKELY(parent->is_wrapper() || parent->wrapper_element_count() > 0) ||
      child->is_wrapper()) {
    if (child->enclosing_none_wrapper()) {
      child->enclosing_none_wrapper()->DecrementWrapperElementCount();
    }
    TreeResolver::RemoveFromParentForWrapperChild(parent, child);
  } else {
    RemoveLayoutNode(child, layout_in_element_platform_index);
  }

  element_container()->RemoveElementContainerAccordingToElement(child, false);
}

void Element::HandleRemoveSelf(Element *removal_point, Element *render_parent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_REMOVE_SELF,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!element_manager()->FixNewFixedRemovalBug()) {
    render_parent->HandleRemoveChildAction(this);
    return;
  }

  if (render_parent == nullptr) {
    removal_point->element_container()
        ->RemoveElementContainerAccordingToElement(this, false);
    LOGE("FiberElement double remove child node!");
    this->LogNodeInfo();
    return;
  }

  render_parent->HandleRemoveChildAction(this);
}

void Element::HandleContainerInsertion(Element *parent, Element *child,
                                       Element *ref_node) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_CONTAINER_INSERTION,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!child->element_container()->parent()) {
    // the child has been inserted to parent in
    // AttachChildToTargetContainerRecursive, just ignore it
    parent->element_container()->InsertElementContainerAccordingToElement(
        child, ref_node);
  }
}

Element *Element::FindEnclosingNoneWrapper(Element *parent, Element *node) {
  while (parent) {
    if (!parent->is_wrapper()) {
      node->set_enclosing_none_wrapper(parent);
      parent->IncrementWrapperElementCount();
      break;
    }
    parent = parent->parent();
  }
  return parent;
}

void Element::AddChildAt(fml::RefPtr<Element> child, int index) {
  // Insertion can start asynchronous style resolution. Publish the CSS scope
  // along with the parent before notifying the subtree.
  child->set_parent(this);
  if (index == -1) {
    scoped_children_.push_back(child);
  } else {
    scoped_children_.insert(scoped_children_.begin() + index, child);
  }
  OnNodeAdded(child.get());
  TreeResolver::NotifyNodeInserted(this, child.get());
}

// If new animator is enabled and this element has been created before, we
// should consume transition styles in advance. Also transition manager needs to
// verify every property to determine whether to intercept this update.
// Therefore, the operations related to Transition in the SetStyle process are
// divided into three steps:
// 1. Check whether to consume all transition styles in advance if needed.
// 2. Skip all transition styles in the later process if they have been consume
// in advance.
// 3. Check every property to determine whether to intercept this update.
void Element::ConsumeStyle(const StyleMap &styles,
                           const StyleMap *inherit_styles) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSUME_STYLE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  bool should_consume_trans_styles_in_advance =
      ShouldConsumeTransitionStylesInAdvance();

  ConsumeStyleInternal(
      styles, inherit_styles,
      [this, should_consume_trans_styles_in_advance](auto id,
                                                     const auto &value) {
        // #2. Skip all transition styles in the later process if they have been
        // consume in advance.
        if (should_consume_trans_styles_in_advance &&
            CSSProperty::IsTransitionProps(id)) {
          return true;
        }
        // #3. Check every property to determine whether to intercept this
        // update.
        if (ShouldUseLegacyTransitionInterception() &&
            css_transition_manager_ &&
            css_transition_manager_->ConsumeCSSProperty(id, value)) {
          return true;
        }

        return false;
      });

  if (element_manager()->EnableAnimationForwardUpdatePreservation() &&
      animation_override_styles_map_.has_value() &&
      !animation_override_styles_map_->empty()) {
    ConsumeStyleInternal(
        *animation_override_styles_map_, nullptr,
        [should_consume_trans_styles_in_advance](auto id, const auto &value) {
          if (should_consume_trans_styles_in_advance &&
              CSSProperty::IsTransitionProps(id)) {
            return true;
          }
          return false;
        });
  }

  DidConsumeStyle();
}

void Element::ConsumeStyleInternal(
    const StyleMap &styles, const StyleMap *inherit_styles,
    std::function<bool(CSSPropertyID, const tasm::CSSValue &)> should_skip) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CONSUME_STYLE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (styles.empty() &&
      (inherit_styles == nullptr || inherit_styles->empty())) {
    return;
  }

  // Handle font-size first. Other css may use this to calc rem or em.
  // Prioritize the new font-size from `styles`. If it's not available,
  // fall back to the value in `parsed_styles_map_`.
  CSSValue font_value;
  const auto new_it = styles.find(CSSPropertyID::kPropertyIDFontSize);
  if (new_it != styles.end()) {
    font_value = new_it->second;
  } else {
    const auto parsed_it =
        parsed_styles_map_.find(CSSPropertyID::kPropertyIDFontSize);
    if (parsed_it != parsed_styles_map_.end()) {
      font_value = parsed_it->second;
    }
  }
  SetFontSize(font_value);

  auto consume_func = [this, should_skip = std::move(should_skip)](
                          const StyleMap &styles, bool process_inherit) {
    for (const auto &style : styles) {
      bool is_inherit_style = false;
      if (!is_raw_text() && IsInheritable(style.first)) {
        is_inherit_style = true;
        auto iter = inherited_styles_->find(style.first);
        if (iter == inherited_styles_->end() || iter->second != style.second) {
          // save the css value to inherited styles map
          inherited_styles_->insert_or_assign(style.first, style.second);
          children_propagate_inherited_styles_flag_ = true;
        }
      }

      if (style.first == CSSPropertyID::kPropertyIDDirection ||
          style.first == CSSPropertyID::kPropertyIDFontSize) {
        // direction has been resolved before
        continue;
      }

      const bool is_platform_inheritable_property =
          process_inherit && is_inherit_style &&
          starlight::ComputedCSSStyle::IsPlatformInheritableProperty(
              style.first);

      if (const auto *parent_computed_css = GetParentComputedCSSStyle();
          is_platform_inheritable_property && parent_computed_css != nullptr) {
        if (parsed_styles_map_.find(style.first) != parsed_styles_map_.end()) {
          // Inline style or matched selectors has same style property
          continue;
        }
        computed_css_style()->InheritValue(style.first, *parent_computed_css);
        continue;
      }

      if (LIKELY(!TryResolveLogicStyleAndSaveDirectionRelatedStyle(
              style.first, style.second))) {
        if (should_skip(style.first, style.second)) {
          continue;
        }

        // Since the previous element styles cannot be accessed in element, we
        // need to record some necessary styles which New Animator transition
        // needs, and it needs to be saved before rtl converted logic.
        RecordElementPreviousStyle(style.first, style.second);
        SetStyleInternal(style.first, style.second);
      }
    }
  };

  if (inherit_styles != nullptr) {
    consume_func(*inherit_styles, true);
  }

  consume_func(styles, false);
}

bool Element::ConsumeAllAttributes() {
  bool need_update = false;
  if (dirty_ & kDirtyAttr) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_ATTR,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    for (const auto &attr : updated_attr_map_) {
      need_update |= SetAttributeInternal(attr.first, attr.second);
    }
    if (reset_attr_vec_.has_value()) {
      for (const auto &attr : *reset_attr_vec_) {
        ResetAttribute(attr);
        need_update = true;
      }
      reset_attr_vec_.reset();
    }
    if (updated_attr_map_.size() > 0) {
      PropsUpdateFinish();
      updated_attr_map_.clear();
    }

    dirty_ &= ~kDirtyAttr;
  }
  return need_update;
}

void Element::PerformElementContainerCreateOrUpdate(bool need_update,
                                                    bool need_reset) {
  if (css_transition_manager_ &&
      !element_manager()->EnableNewStylingPipeline()) {
    css_transition_manager_->UpdateLegacyPlatformTransformContext();
  }
  PushStyleToBundle();

  if (dirty_ & kDirtyCreated) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_CRATE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    // FIXME(linxs): FlushProps can be optimized, for example can we just
    // create viewElement,imageElement,textElement.. directly?
    FlushProps();
    dirty_ &= ~kDirtyCreated;
  } else if (need_update || dirty_ & kDirtyForceUpdate) {
    if (EnableFragmentLayerRender()) {
      // FLR bypasses UpdateLayoutNodeProps() below, so keep a customized
      // layout node synchronized when this update carries a PropBundle.
      if (prop_bundle_ && customized_layout_node_) {
        customized_layout_node_->UpdateLayoutNodeProps(prop_bundle_);
      }
      if (!is_virtual()) {
        // FLR consumes styles from ComputedCSSStyle directly, so a style-only
        // update may not create a PropBundle. Always update the Fragment to
        // re-evaluate whether it needs a platform layer.
        element_container()->UpdatePaintingNode(TendToFlatten(), prop_bundle_);
      }
    } else {
      if (prop_bundle_) {
        UpdateLayoutNodeProps(prop_bundle_);
      }
      if (!is_virtual()) {
        // Platform animation commands can require a native view without
        // producing a PropBundle. Do not gate this call on prop_bundle_, or
        // a layout-only node could miss promotion before commands are applied.
        UpdateFiberElement();
      }
    }

    // TODO(songshourui.null): Later, determine whether to call StyleChanged
    // based on whether ComputedCSSStyle is dirty.
    HandleBeforeFlushActionsTask(
        [this]() { element_container()->StyleChanged(); },
        kFlagGreedyParallel | kFlagLevelOrderParallel);
  }
  dirty_ &= ~kDirtyForceUpdate;

  CommitPlatformAnimationCommands();
  UpdateLayoutNodeByBundle();

  if (need_reset) {
    ResetPropBundle();
  }
}

ParallelFlushReturn Element::CreateParallelTaskHandler() {
  // Remaining Layout Task should be returned to be executed in threaded flush
  // or sync resolving(i.e. PageElement) scenario
  this->ResetParallelFlushFlag();
  this->UpdateResolveStatus(AsyncResolveStatus::kResolved);
  return [this]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY,
                FIBER_ELEMENT_HANDLE_PARALLEL_REDUCE_TASKS);
    if (parallel_reduce_tasks_.has_value()) {
      for (const auto &task : *parallel_reduce_tasks_) {
        task();
      }
      parallel_reduce_tasks_.reset();
    }
    // Executing task in parallel_reduce_tasks_ may produce prop_bundle_,
    // need to consume newly created prop_bundle_
    PerformElementContainerCreateOrUpdate(
        prop_bundle_ != nullptr || computed_css_style()->IsDirty(), true);
    FlushPendingInvokeTasks();

    this->UpdateResolveStatus(AsyncResolveStatus::kUpdated);
    VerifyKeyframePropsChangedHandling();
  };
}

void Element::MarkHasLayoutOnlyPropsIfNecessary(
    const base::String &attribute_key) {
  // Any attribute will cause has_layout_only_props_ = false
  has_layout_only_props_ = false;
}

bool Element::SetAttributeInternal(const base::String &key,
                                   const lepus::Value &value) {
  if (key.IsEqual(kLazyBundleUrl)) {
    if (value.IsString()) {
      set_entry_name(value.String());
    }
    return true;
  }

  WillConsumeAttribute(key, value);

  PreparePropBundleIfNeed();

  MarkHasLayoutOnlyPropsIfNecessary(key);

  prop_bundle_->SetProps(key.c_str(), pub::ValueImplLepus(value));

  if (EnableFragmentLayerRender()) {
    if (auto name = PlatformEventPropNameFromString(key.str());
        name != PlatformEventPropName::kUnknown) {
      if (auto fragment = fragment_impl()) {
        fragment->SetEventProp(name, value);
      }
    }
  }

  // If the current node is a list child node, it is necessary to convert
  // kFullSpan's value to ListComponentInfo::Type and synchronize it to
  // LayoutNode.
  constexpr const static char kFullSpan[] = "full-span";
  if (parent() != nullptr && parent()->is_list()) {
    if (key.IsEquals(kFullSpan)) {
      ListComponentInfo::Type type = ListComponentInfo::Type::DEFAULT;
      if (value.IsBool() && value.Bool()) {
        type = ListComponentInfo::Type::LIST_ROW;
      }
      UpdateLayoutNodeAttribute(starlight::LayoutAttribute::kListCompType,
                                lepus::Value(static_cast<int32_t>(type)));
      // If the key is already equal to ListComponentInfo::Type, just sync it to
      // LayoutNode.
    } else if (key.IsEqual(ListComponentInfo::kListCompType)) {
      UpdateLayoutNodeAttribute(starlight::LayoutAttribute::kListCompType,
                                value);
    }
  }

#if 0  // TODO(linxs): to process it in CLI compile period
    StyleMap attr_styles;
    if (key.IsEquals("scroll-x") && value.String().IsEqual("true")) {
        attr_styles.insert_or_assign(
                                     kPropertyIDLinearOrientation,
                                     CSSValue(starlight::LinearOrientationType::kHorizontal));
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kScroll, lepus::Value(true));
    } else if (key.IsEquals("scroll-y") && value.String().IsEqual("true")) {
        attr_styles.insert_or_assign(
                                     kPropertyIDLinearOrientation,
                                     CSSValue(starlight::LinearOrientationType::kVertical));
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kScroll, lepus::Value(true));
    } else if (key.IsEquals("scroll-x-reverse") &&
               value.String().IsEqual("true")) {
        attr_styles.insert_or_assign(
                                     kPropertyIDLinearOrientation,
                                     CSSValue(starlight::LinearOrientationType::kHorizontalReverse));
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kScroll, lepus::Value(true));
    } else if (key.IsEquals("scroll-y-reverse") &&
               value.String().IsEqual("true")) {
        attr_styles.insert_or_assign(
                                     kPropertyIDLinearOrientation,
                                     CSSValue(starlight::LinearOrientationType::kVerticalReverse));
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kScroll, lepus::Value(true));
    } else if (key.IsEqual("column-count")) {
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kColumnCount, value);
    } else if (key.IsEqual(ListComponentInfo::kListCompType)) {
        element_manager()->UpdateLayoutNodeAttribute(
                                                     layout_node_, starlight::LayoutAttribute::kListCompType, value);
    }
    SetStyle(attr_styles);
#endif
  return true;
}

void Element::SetNativeProps(
    const lepus::Value &native_props,
    std::shared_ptr<PipelineOptions> &pipeline_options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_NATIVE_PROPS,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!native_props.IsTable()) {
    LOGE("SetNativeProps's param must be a Table!");
    return;
  }

  if (native_props.Table()->size() == 0) {
    LOGE("SetNativeProps's param must not be empty!");
    return;
  }

  ForEachLepusValue(
      native_props, [this](const lepus::Value &key, const lepus::Value &value) {
        auto key_str = key.String();
        auto id = CSSProperty::GetPropertyID(key_str);
        if (id != kPropertyEnd) {
          SetStyle(id, value);
          EXEC_EXPR_FOR_INSPECTOR(element_manager()->OnSetNativeProps(
              this, key.ToString(), value, true));
        } else {
          if (IsRadonArch()) {
            SetAttribute(key_str, value, false);
          } else {
            SetAttribute(key_str, value);
          }
          EXEC_EXPR_FOR_INSPECTOR(element_manager()->OnSetNativeProps(
              this, key.ToString(), value, false));
        }
      });
  if (IsAttached()) {
    // TODO(nihao.royal): use `enable_unified_pixel_pipeline` to switch multi
    // behaviours. After `RunPixelPipeline` is unified, we may remove the
    // redundant logic here.
    if (pipeline_options->enable_unified_pixel_pipeline) {
      pipeline_options->resolve_requested = true;
      pipeline_options->target_node = impl_id();
    } else {
      element_manager()->OnPatchFinish(pipeline_options, this);
    }
  } else {
    LOGE("Element::SetNativeProps to an detached element!");
  }
}

void Element::MarkFontSizeInvalidateRecursively() {
  MarkDirty(kDirtyFontSize);
  auto *child = first_render_child_;
  while (child) {
    child->MarkFontSizeInvalidateRecursively();
    child = child->next_render_sibling_;
  }
}

void Element::InvalidateChildrenFontSizeRecursively() {
  auto *child = first_render_child_;
  while (child) {
    child->MarkFontSizeInvalidateRecursively();
    child = child->next_render_sibling_;
  }
}

void Element::FlushProps() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_FLUSH_PROPS,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  PushStyleToBundle();

  if (is_scroll_view() || is_list()) {
    UpdateLayoutNodeAttribute(starlight::LayoutAttribute::kScroll,
                              lepus::Value(true));
  }

  // Update The root if needed
  if (!has_painting_node_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, CATALYZER_NO_PAINTING_NODE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });

    PreparePropBundleIfNeed();

    // check is in inlineContainer before attachLayoutNode
    auto *real_parent = (!is_fixed_ || IsFixedNewOrUnifiedEnabled())
                            ? parent_
                            : element_manager_->root();
    while (real_parent && real_parent->is_wrapper()) {
      real_parent = real_parent->parent();
    }
    if (real_parent) {
      CheckHasInlineContainer(real_parent);
    }
    EnsureSLNode();
    AttachLayoutNode(prop_bundle_);

    // FIXME(linxs): any other case has platform layout nodes??
    is_virtual_ = IsShadowNodeVirtual();
    bool platform_is_flatten = true;
    base::MoveOnlyClosure<bool, bool> func =
        [element = this, has_z_props = has_z_props(),
         is_fixed = is_fixed_](bool judge_by_props) {
          if (judge_by_props) {
            return !(has_z_props || is_fixed);
          } else {
            return element->TendToFlatten();
          }
        };
    if (!is_virtual_) {
      platform_is_flatten = element_container()->CheckFlatten(std::move(func));
    }
    bool is_layout_only = CanBeLayoutOnly() || is_virtual_;
    is_layout_only_ = is_layout_only;
    // native layer don't flatten.
    CreateElementContainer(platform_is_flatten);
    has_painting_node_ = true;
  }
  has_transition_props_changed_ = false;
}

// if child's related css variable is updated, invalidate child's style.
void Element::RecursivelyMarkChildrenCSSVariableDirty(
    const lepus::Value &css_variable_updated) {
  for (const auto &child : scoped_children_) {
    auto *fiber_child = child.get();
    // Queries can populate the cache even when inline variables are disabled.
    fiber_child->MarkCustomPropertiesDirty();
    if (fiber_child->is_raw_text()) {
      continue;
    }
    lepus::Value css_variable_updated_merged = css_variable_updated;
    // first, merge changing_css_variables with element's css_variable,
    // element's css_variable is with high priority.
    fiber_child->data_model()->MergeWithCSSVariables(
        css_variable_updated_merged);
    if (IsRelatedCSSVariableUpdated(fiber_child->data_model(),
                                    css_variable_updated_merged)) {
      fiber_child->MarkStyleDirty(false);
    }
    fiber_child->RecursivelyMarkChildrenCSSVariableDirty(
        css_variable_updated_merged);
  }
}

void Element::RecursivelyMarkCustomPropertiesDirty() {
  for (const auto &child : scoped_children_) {
    if (!child->is_raw_text()) {
      child->MarkCustomPropertiesDirty();
      child->MarkStyleDirty(false);
    }
    child->RecursivelyMarkCustomPropertiesDirty();
  }
}

void Element::MarkDirectChildrenStyleDirtyForInheritedPropertyMutation() {
  for (const auto &child : scoped_children_) {
    if (!child->is_raw_text()) {
      // Let the child continue propagation only if its computed inherited
      // style actually changes during resolution.
      child->MarkStyleDirty(false);
    }
  }
}

void Element::UpdateFixedNodeSet() {
  if (!EnableLayoutInElementMode() || !IsFixedNewOrUnifiedEnabled() ||
      sl_node_ == nullptr) {
    return;
  }
  if (is_fixed_ && !attached_to_layout_parent_ && !is_page()) {
    return;
  }
  element_manager()->UpdateFixedNodeSet(sl_node_.get(), is_fixed_);
}

void Element::UpdateFixedNodeSetRecursively(bool is_insert) {
  if (!EnableLayoutInElementMode() || !IsFixedNewOrUnifiedEnabled()) {
    return;
  }
  if (sl_node_ != nullptr && is_fixed_) {
    element_manager()->UpdateFixedNodeSet(sl_node_.get(), is_insert);
  }
  for (auto &child : scoped_children_) {
    child->UpdateFixedNodeSetRecursively(is_insert);
  }
}

void Element::MarkAsComposeLayout() {
  is_compose_layout_ = true;
  if (sl_node_) {
    sl_node_->SetComposeLayout(true);
  }
}

void Element::EnsureSLNode() {
  if (EnableLayoutInElementMode() && sl_node_ == nullptr) {
    sl_node_ = std::make_unique<SLNode>(
        element_manager()->GetLayoutConfigs(),
        computed_css_style()->GetLayoutComputedStyle());
    if (is_page()) {
      MarkAsLayoutRoot();
    }
    sl_node_->SetComposeLayout(IsComposeLayout());
    OnLayoutObjectCreated();
  }
}

bool Element::HasLayoutInElementPlatformNode() {
  return EnableLayoutInElementMode() && customized_layout_node_;
}

int Element::GetLayoutInElementPlatformChildIndex(Element *child) {
  if (child == nullptr || child->render_parent() == nullptr) {
    return -1;
  }
  int index = 0;
  auto *render_parent = child->render_parent();
  for (auto *current = render_parent->first_render_child(); current != nullptr;
       current = current->next_render_sibling()) {
    if (current == child) {
      return index;
    }
    if (current->HasLayoutInElementPlatformNode()) {
      ++index;
    }
  }
  return -1;
}

void Element::AddScopedVirtualChild(const fml::RefPtr<Element> &child) {
  scoped_virtual_children_->push_back(child);
}

void Element::RemoveScopedVirtualChild(const fml::RefPtr<Element> &child) {
  if (!scoped_virtual_children_.has_value()) {
    return;
  }
  scoped_virtual_children_->erase(
      std::remove(scoped_virtual_children_->begin(),
                  scoped_virtual_children_->end(), child),
      scoped_virtual_children_->end());
}

void Element::SetMeasureFunc(std::unique_ptr<MeasureFunc> measure_func) {
  if (customized_layout_node_ != nullptr) {
    customized_layout_node_->SetMeasureFunc(std::move(measure_func));
  }
}

void Element::MarkAsLayoutRoot() {
  if (EnableLayoutInElementMode()) {
    EnsureSLNode();
    // The default flex direction is column for root.
    sl_node_->GetCSSMutableStyle()->SetFlexDirection(
        starlight::FlexDirectionType::kColumn);
    sl_node_->SetContext(element_manager());
    sl_node_->MarkDirty();
    sl_node_->SetSLRequestLayoutFunc([](void *context) {
      static_cast<ElementManager *>(context)->ScheduleLayout();
    });
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->is_root = true;
}

void Element::MarkLayoutDirty() {
  if (EnableLayoutInElementMode()) {
    MarkLayoutDirtyLite();
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->is_dirty = true;
}

void Element::AttachLayoutNode(const fml::RefPtr<PropBundle> &props) {
  if (EnableLayoutInElementMode()) {
    const bool is_custom = IsShadowNodeCustom();
    if (is_custom) {
      // Custom shadow nodes register their measure function during
      // CreateLayoutNode, so the wrapper must exist before that callback.
      customized_layout_node_ =
          std::make_unique<PlatformLayoutFunctionWrapper>(*this, props);
      element_manager()->layout_context()->CreateLayoutNode(
          id_, tag_.str(), props.get(), allow_layoutnode_inline_);
    } else if (allow_layoutnode_inline_) {
      const int node_type =
          element_manager()->layout_context()->CreateLayoutNode(
              id_, tag_.str(), props.get(), allow_layoutnode_inline_);
      if (node_type & LayoutNodeType::INLINE) {
        customized_layout_node_ =
            std::make_unique<PlatformLayoutFunctionWrapper>(*this, props);
      }
    }
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->shadownode_prop_bundle = props;
  layout_bundle_->allow_inline = allow_layoutnode_inline_;
}

void Element::UpdateLayoutNodeProps(const fml::RefPtr<PropBundle> &props) {
  if (EnableLayoutInElementMode()) {
    if (customized_layout_node_) {
      customized_layout_node_->UpdateLayoutNodeProps(props);
    }
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->update_prop_bundles.emplace_back(props);
}

void Element::UpdateLayoutNodeStyle(CSSPropertyID css_id,
                                    const tasm::CSSValue &value) {
  if (EnableLayoutInElementMode()) {
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->styles.emplace_back(css_id, value);
}

void Element::ResetLayoutNodeStyle(tasm::CSSPropertyID css_id) {
  if (EnableLayoutInElementMode()) {
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->reset_styles.emplace_back(css_id);
}

void Element::UpdateLayoutNodeFontSize(double cur_node_font_size,
                                       double root_node_font_size) {
  if (EnableLayoutInElementMode()) {
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->font_scale = element_manager_->GetLynxEnvConfig().FontScale();
  layout_bundle_->cur_node_font_size = cur_node_font_size;
  layout_bundle_->root_node_font_size = root_node_font_size;
}

void Element::UpdateLayoutNodeAttribute(starlight::LayoutAttribute key,
                                        const lepus::Value &value) {
  if (EnableLayoutInElementMode()) {
    EnsureSLNode();
    bool changed = false;
    if (key == starlight::LayoutAttribute::kScroll) {
      changed = sl_node_->attr_map().setScroll(
          value.IsBool() ? std::optional<bool>(value.Bool()) : std::nullopt);
    } else if (key == starlight::LayoutAttribute::kColumnCount) {
      changed = sl_node_->attr_map().setColumnCount(
          value.IsNumber() ? std::optional<int>(value.Number()) : std::nullopt);
    } else if (key == starlight::LayoutAttribute::kListCompType) {
      changed = sl_node_->attr_map().setListCompType(
          value.IsNumber() ? std::optional<int>(value.Number()) : std::nullopt);
    }

    if (changed) {
      if (is_list()) {
        sl_node_->MarkChildrenDirtyWithoutTriggerLayout();
      }
      sl_node_->MarkDirty();
    }
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->attrs.emplace_back(std::make_pair(key, value));
}

void Element::SetComposeLayoutModifiers(
    std::shared_ptr<const starlight::ComposeLayoutModifiers> modifiers) {
  if (layout_modifiers_ == modifiers) return;
  layout_modifiers_ = std::move(modifiers);
  MarkPropsDirty();
  MarkLayoutDirty();
}

void Element::UpdateLayoutNodeByBundle() {
  if (EnableLayoutInElementMode()) {
    EnsureSLNode();
    // Modifier layout is resolved by Compose measurement, which is only
    // available when layout runs in Element mode.
    sl_node_->SetComposeLayoutModifiers(layout_modifiers_);
    return;
  }

  if (layout_bundle_ == nullptr) {
    return;
  }
  EnqueueLayoutTask([element_manager = element_manager(), id = impl_id(),
                     layout_bundle = std::move(layout_bundle_)]() mutable {
    element_manager->UpdateLayoutNodeByBundle(id, std::move(layout_bundle));
  });
  layout_bundle_ = nullptr;
}

void Element::EnqueueLayoutTask(base::MoveOnlyClosure<void> operation) {
  auto *render_root = GetRenderRootElement();
  if (render_root && render_root->GetSchedulerAdapter() &&
      render_root->GetSchedulerAdapter()->IsBatchResolvingTree()) {
    render_root->GetSchedulerAdapter()
        ->resolve_element_tree_queue()
        .emplace_back(std::move(operation));
    return;
  }
  if (element_manager()->GetParallelWithSyncLayout() &&
      ShouldProcessParallelTasks()) {
    EnqueueReduceTask(std::move(operation));
    return;
  }
  operation();
}

void Element::RequestLayout() {
  if (EnableLayoutInElementMode()) {
    HandleBeforeFlushActionsTask(
        [manager = element_manager(), this]() {
          MarkLayoutDirty();
          manager->SetNeedsLayout();
        },
        kFlagGreedyParallel | kFlagLevelOrderParallel);
    return;
  }

  HandleDelayTask(
      [manager = element_manager()]() { manager->SetNeedsLayout(); });
}

void Element::RequestNextFrame() {
  HandleDelayTask([this]() { element_manager()->RequestNextFrame(this); });
}

void Element::UpdateFiberElement() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_UPDATE_FIBER_ELEMENT,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  if (!is_layout_only_) {
    if (!prop_bundle_) {
      return;
    }
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_UPDATE_PAINTING_NODE,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    element_container()->UpdatePaintingNode(TendToFlatten(), prop_bundle_);
  } else if (!CanBeLayoutOnly()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_TRANSITION_TO_NATIVE_VIEW,
                [this](lynx::perfetto::EventContext ctx) {
                  UpdateTraceDebugInfo(ctx.event());
                });
    // Is layout only and can not be layout only
    TransitionToNativeView();
  }
}

bool Element::IsRelatedCSSVariableUpdated(
    AttributeHolder *holder, const lepus::Value changing_css_variables) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_IS_RELATED_CSS_UPDATED,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });

  bool changed = false;
  ForEachLepusValue(
      changing_css_variables,
      [holder, &changed](const lepus::Value &key, const lepus::Value &value) {
        if (!changed) {
          auto it = holder->css_variable_related().find(key.String());
          if (it != holder->css_variable_related().end() &&
              !it->second.IsEqual(value.String())) {
            changed = true;
          }
        }
      });
  return changed;
}

void Element::UpdateCSSVariable(
    const lepus::Value &css_variable_updated,
    std::shared_ptr<PipelineOptions> &pipeline_option) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_UPDATE_CSS_VARIABLE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  ForEachLepusValue(
      css_variable_updated,
      [self = this](const lepus::Value &key, const lepus::Value &value) {
        self->data_model()->UpdateCSSVariableFromSetProperty(key.String(),
                                                             value.String());
      });
  // merge updated css_variable to merged_,
  // since it may not related with updated variables.
  MarkCustomPropertiesDirty();
  if (IsRelatedCSSVariableUpdated(data_model(), css_variable_updated)) {
    // invalidate self.
    MarkStyleDirty(false);
  }
  RecursivelyMarkChildrenCSSVariableDirty(css_variable_updated);

  // TODO(nihao.royal): use `enable_unified_pixel_pipeline` to switch multi
  // behaviours. After `RunPixelPipeline` is unified, we may remove the
  // redundant logic here.
  if (pipeline_option->enable_unified_pixel_pipeline) {
    pipeline_option->resolve_requested = true;
    pipeline_option->target_node = impl_id();
  } else {
    element_manager()->OnPatchFinish(pipeline_option, this);
  }
}

void Element::UpdateMatchedCSSVariablesForDevTool(CSSVariableMap variables) {
  const bool has_matched_variables = !variables.empty();
  CSSVariableMap changed_variables;
  data_model()->UpdateCSSVariable(std::move(variables), &changed_variables);
  for (const auto &related_variable : data_model()->css_variable_related()) {
    const auto &name = related_variable.first;
    if (changed_variables.find(name) != changed_variables.end()) {
      continue;
    }
    auto current = data_model()->css_variables_map().find(name);
    changed_variables.insert_or_assign(
        name, current == data_model()->css_variables_map().end()
                  ? base::String()
                  : current->second);
  }
  if (changed_variables.empty() && !has_matched_variables) {
    return;
  }

  const auto &invalidated_variables = changed_variables.empty()
                                          ? data_model()->css_variables_map()
                                          : changed_variables;
  auto table = lepus::Dictionary::Create();
  for (const auto &[name, value] : invalidated_variables) {
    table->SetValue(name, value);
  }
  auto css_variable_updated = lepus::Value(std::move(table));

  MarkCustomPropertiesDirty();
  MarkRefreshCSSStyles();
  RecursivelyMarkChildrenCSSVariableDirty(css_variable_updated);
  RecursivelyMarkCustomPropertiesDirty();
}

void Element::SetFontSize(const tasm::CSSValue &value) {
  SetFontSize(value, computed_css_style());
}

void Element::SetFontSize(const tasm::CSSValue &value,
                          starlight::ComputedCSSStyle *target_style) {
  base::flex_optional<float> result;
  const auto current_font_size = target_style->GetFontSize();
  const auto root_font_size = target_style->GetRootFontSize();
  if (!value.IsEmpty()) {
    CheckDynamicUnit(CSSPropertyID::kPropertyIDFontSize, value, false);
    const auto &env_config = element_manager()->GetLynxEnvConfig();
    auto unify_vw_vh_behavior =
        element_manager()->GetDynamicCSSConfigs().unify_vw_vh_behavior_;
    result = starlight::CSSStyleUtils::ResolveFontSize(
        value, env_config, unify_vw_vh_behavior, GetParentFontSize(),
        GetRecordedRootFontSize(), element_manager()->GetCSSParserConfigs());
  } else {
    result = GetParentFontSize();
  }

  if (result.has_value()) {
    target_style->SetResolvedValue(kPropertyIDFontSize,
                                   CSSValue(*result, CSSValuePattern::NUMBER));
  } else {
    target_style->RemoveResolvedValue(kPropertyIDFontSize);
  }

  if (result.has_value() && *result != current_font_size) {
    NotifyUnitValuesUpdatedToAnimation(DynamicCSSStylesManager::kUpdateEm);

    if (is_page()) {
      if (target_style == computed_css_style()) {
        SetFontSizeForAllElement(*result, *result);
      } else {
        target_style->SetFontSize(*result, *result);
      }
      UpdateLayoutNodeFontSize(*result, *result);
    } else {
      if (target_style == computed_css_style()) {
        SetFontSizeForAllElement(*result, root_font_size);
      } else {
        target_style->SetFontSize(*result, root_font_size);
      }
      UpdateLayoutNodeFontSize(*result, root_font_size);
    }

    if (!EnableLayoutInElementMode() || IsShadowNodeCustom()) {
      target_style->SetValue(kPropertyIDFontSize,
                             CSSValue(*result, CSSValuePattern::NUMBER));
    }
    if (is_page() && !is_greedy_parallel_flush()) {
      MarkFontSizeInvalidateRecursively();
    } else {
      MarkDirty(kDirtyFontSize);
    }
  }
}

void Element::ResetFontSize() {
  CheckDynamicUnit(CSSPropertyID::kPropertyIDFontSize, CSSValue(), true);
  auto font_size = element_manager()->GetLynxEnvConfig().PageDefaultFontSize();
  auto root_font_size = is_page() ? font_size : GetCurrentRootFontSize();

  if (font_size != GetFontSize()) {
    SetFontSizeForAllElement(font_size, root_font_size);
    if (!EnableLayoutInElementMode() || IsShadowNodeCustom()) {
      computed_css_style()->SetValue(
          kPropertyIDFontSize, CSSValue(font_size, CSSValuePattern::NUMBER));
    }
    UpdateLayoutNodeFontSize(font_size, root_font_size);
  }
}

void Element::InsertLayoutNode(Element *child, Element *ref) {
  DCHECK(!ref || !ref->is_wrapper());
  if (EnableLayoutInElementMode()) {
    Element *container = FindFirstNonVirtualRenderAncestor();
    bool inserted = false;
    if (container && !child->is_virtual()) {
      container->EnsureSLNode();
      child->EnsureSLNode();
      Element *ref_node =
          ref ? ref->FindFirstNonVirtualRenderSibling() : nullptr;
      if (ref_node) {
        ref_node->EnsureSLNode();
      }
      container->sl_node_->InsertChildBefore(
          child->sl_node_.get(), ref_node ? ref_node->sl_node_.get() : nullptr);
      child->UpdateFixedNodeSetRecursively(true);
      container->MarkLayoutDirtyLite();
      if (container->customized_layout_node_ &&
          child->HasLayoutInElementPlatformNode()) {
        int index = container->GetLayoutInElementPlatformChildIndex(child);
        if (index >= 0) {
          element_manager()->layout_context()->InsertLayoutNode(
              container->impl_id(), child->impl_id(), index);
        }
      }
      inserted = true;
    }
    child->attached_to_layout_parent_ = inserted || child->is_virtual();
    return;
  }

  if (child->attached_to_layout_parent_) {
    LOGE("Element layout node already inserted !");
    this->LogNodeInfo();
    child->LogNodeInfo();
  }
  EnqueueLayoutTask([element_manager = element_manager(), id = id_,
                     child_id = child->impl_id(),
                     ref_id = ref ? ref->impl_id() : -1]() {
    element_manager->InsertLayoutNodeBefore(id, child_id, ref_id);
  });
  child->attached_to_layout_parent_ = true;
}

void Element::RemoveLayoutNode(Element *child,
                               int layout_in_element_platform_index) {
  if (EnableLayoutInElementMode()) {
    if (auto *child_layout_node = child->slnode();
        child_layout_node && child_layout_node->parent()) {
      child->UpdateFixedNodeSetRecursively(false);
      if (customized_layout_node_ && child->HasLayoutInElementPlatformNode()) {
        int index = layout_in_element_platform_index >= 0
                        ? layout_in_element_platform_index
                        : GetLayoutInElementPlatformChildIndex(child);
        element_manager()->layout_context()->RemoveLayoutNode(
            impl_id(), child->impl_id(), index);
      }
      // FIXME: this->sl_node_ is accidentally not the parent of
      // child->sl_node_->parent_. Should try to figure out why it happens.
      if (child_layout_node->parent() != sl_node_.get()) {
        LOGD(
            "Trying to remove a LayoutObject that doesn't belong to the "
            "Element.");
      }
      child->slnode()->parent()->RemoveChild(child->slnode());
      MarkLayoutDirtyLite();
    }
    child->attached_to_layout_parent_ = false;
    return;
  }

  EnqueueLayoutTask([element_manager = element_manager(), id = id_,
                     child_id = child->impl_id()]() {
    element_manager->RemoveLayoutNode(id, child_id);
  });
  child->attached_to_layout_parent_ = false;
}

void Element::StoreLayoutNode(Element *child, Element *ref) {
  child->render_parent_ = this;
  Element *next_layout_sibling = ref;
  Element *previous_layout_sibling =
      next_layout_sibling ? next_layout_sibling->previous_render_sibling_
                          : last_render_child_;
  if (previous_layout_sibling) {
    previous_layout_sibling->next_render_sibling_ = child;
  } else {
    first_render_child_ = child;
  }
  child->previous_render_sibling_ = previous_layout_sibling;

  if (next_layout_sibling) {
    next_layout_sibling->previous_render_sibling_ = child;
  } else {
    last_render_child_ = child;
  }
  child->next_render_sibling_ = next_layout_sibling;
}

void Element::RestoreLayoutNode(Element *node) {
  if (node->previous_render_sibling_) {
    node->previous_render_sibling_->next_render_sibling_ =
        node->next_render_sibling_;
  } else {
    first_render_child_ = node->next_render_sibling_;
  }
  if (node->next_render_sibling_) {
    node->next_render_sibling_->previous_render_sibling_ =
        node->previous_render_sibling_;
  } else {
    last_render_child_ = node->previous_render_sibling_;
  }
  node->render_parent_ = nullptr;
  node->previous_render_sibling_ = nullptr;
  node->next_render_sibling_ = nullptr;
}

void Element::ParseRawInlineStyles(CSSVariableMap *changed_css_vars) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PARSE_RAW_INLINE_STYLES);
  auto &configs = element_manager_->GetCSSParserConfigs();
  const auto &str = full_raw_inline_style_.str();
  current_raw_inline_custom_properties_->clear();
  data_model()->MoveAndClearCSSInlineVariables(changed_css_vars);

  if (current_raw_important_inline_styles_.has_value()) {
    current_raw_important_inline_styles_->clear();
  }

  ParseStyleDeclarationList(
      str.c_str(), static_cast<uint32_t>(str.size()),
      [this, &configs](const char *key_start, uint32_t key_length,
                       const char *value_start, uint32_t value_length,
                       bool important) {
        (void)configs;
        auto id = CSSProperty::GetPropertyID(
            base::static_string::GenericCacheKey(key_start, key_length));
        if (CSSProperty::IsPropertyValid(id)) {
          auto value = lepus::Value(base::String(value_start, value_length));
          auto &target_map = important ? current_raw_important_inline_styles_
                                       : current_raw_inline_styles_;
          target_map->insert_or_assign(id, std::move(value));
        } else if (IsCSSInlineVariablesEnabled() &&
                   CSSProperty::IsCustomProperty(key_start, key_length)) {
          base::String name(key_start, key_length);
          if (important || !data_model()->IsInlineVariableImportant(name)) {
            base::String value(value_start, value_length);
            current_raw_inline_custom_properties_->insert_or_assign(name,
                                                                    value);
            data_model()->UpdateCSSInlineVariables(name, value, important);
          }
        }

        // DevTool needs to get InlineStyle information from DataModel's
        // InlineStyle, so when DevTool is enabled, it needs to set the
        // corresponding InlineStyle for DataModel.
        EXEC_EXPR_FOR_INSPECTOR(if (element_manager()->IsDomTreeEnabled()) {
          if (data_model() == nullptr) {
            return;
          }
          data_model()->SetInlineStyle(
              id, base::String(value_start, value_length), configs);
        });
      });

  data_model()->UpdateInlineStyleChangedVars(changed_css_vars);

  EXEC_EXPR_FOR_INSPECTOR(if (element_manager()->IsDomTreeEnabled()) {
    element_manager()->OnElementNodeSetForInspector(this);
  });
}

void Element::DoFullCSSResolving() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_DO_FULL_STYLE_RESOLVE);

  CSSVariableMap changed_css_vars;
  if (needs_style_sheet_variable_diff_) {
    ResetStyleSheet();
  }
  ResolveStyle(parsed_styles_map_, &changed_css_vars);
  needs_style_sheet_variable_diff_ = false;
  HandlePseudoElement();

  if (!(dirty_ & kDirtyCreated) && !changed_css_vars.empty()) {
    auto table = lepus::Dictionary::Create();

    for (const auto &iter : changed_css_vars) {
      table.get()->SetValue(iter.first, iter.second);
    }
    auto css_var_table = lepus::Value(std::move(table));

    if (IsRelatedCSSVariableUpdated(data_model(), css_var_table)) {
      // invalidate self.
      MarkStyleDirty(false);
    }
    HandleBeforeFlushActionsTask(
        [this, css_var_table_clone = lepus::Value::Clone(css_var_table)]() {
          RecursivelyMarkChildrenCSSVariableDirty(css_var_table_clone);
        },
        kFlagGreedyParallel);
  }
}

const tasm::CSSValue &Element::ResolveCurrentStyleValue(
    const CSSPropertyID &key, const tasm::CSSValue &default_value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_RESOLVE_CURRENT_STYLE);
  auto iter = parsed_styles_map_.find(key);
  if (iter != parsed_styles_map_.end()) {
    return iter->second;
  }

  const auto inherited_property = GetParentInheritedProperty();
  if (inherited_property.inherited_styles_ != nullptr) {
    auto iter = inherited_property.inherited_styles_->find(key);
    if (iter != inherited_property.inherited_styles_->end()) {
      return iter->second;
    }
  }

  return default_value;
}

bool Element::RefreshStyle(StyleMap &parsed_styles,
                           base::Vector<CSSPropertyID> &reset_ids,
                           bool force_use_parsed_styles_map) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_REFRESH_STYLE,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  StyleMap pre_parsed_styles_map;
  if (!parsed_styles_map_.empty()) {
    pre_parsed_styles_map = std::move(parsed_styles_map_);
  }

  MarkCustomPropertiesDirty();
  if (!has_extreme_parsed_styles_) {
    DoFullCSSResolving();
  } else {
    // if extreme_parsed_styles_ has set, we should ignore any class&inline
    // styles
    parsed_styles_map_ = *extreme_parsed_styles_;
    if (only_selector_extreme_parsed_styles_) {
      ProcessFullRawInlineStyle(nullptr);
      StyleMap important_styles;
      MergeInlineStyles(parsed_styles_map_, important_styles);
    }
    // Handle CSS variable
    HandleCSSVariables(parsed_styles_map_);
  }
  if (force_use_parsed_styles_map) {
    // first flush does not need to do diff, just use parsed_styles_map_
    // directly
    return true;
  }

  // diff styles if needed
  bool ret =
      DiffStyleImpl(pre_parsed_styles_map, parsed_styles_map_, parsed_styles);
  // styles left in old_map need to be removed
  pre_parsed_styles_map.for_each(
      [&](const CSSPropertyID &k, const CSSValue &v) {
        // Filter shorthand property that need to be expanded
        if (!CSSProperty::IsShorthandProperty(k)) {
          reset_ids.emplace_back(k);
        }
      });
  return ret;
}

void Element::OnClassChanged(const ClassList &old_classes,
                             const ClassList &new_classes) {
  if (element_manager() && element_manager()->GetEnableStandardCSSSelector()) {
    can_bind_initial_style_scope_ = false;
    if (element_manager()->CSSFragmentParsingOnTASMWorkerMTSRender()) {
      element_manager()->GetTasmWorkerTaskRunner()->PostTask(
          [this, old_classes_ = old_classes, new_classes_ = new_classes]() {
            CheckHasInvalidationForClass(old_classes_, new_classes_);
          });
    } else {
      CheckHasInvalidationForClass(old_classes, new_classes);
    }
  }
}

// For snapshot test
void Element::DumpStyle(StyleMap &computed_styles) {
  if (element_manager()->EnableNewStylingPipeline()) {
    computed_styles = computed_css_style()->GetResolvedValues();
    return;
  }

  StyleMap styles;
  base::InlineVector<CSSPropertyID, 16> reset_style_ids;
  this->RefreshStyle(styles, reset_style_ids);
  computed_styles = parsed_styles_map_;
}

void Element::OnPseudoStatusChanged(PseudoState prev_status,
                                    PseudoState current_status) {
  const auto previous_state = data_model_->GetPseudoState();
  data_model_->raw_set_pseudo_state(current_status);
  if (InvalidatePseudoStatus(prev_status, current_status, previous_state)) {
    auto current_context = element_manager_->element_manager_delegate()
                               ->GetCurrentPipelineContext();
    auto pipeline_options = current_context
                                ? current_context->GetOptions()
                                : std::make_shared<PipelineOptions>();
    element_manager_->RequestResolve(pipeline_options);
  }
}

bool Element::InvalidatePseudoStatus(
    PseudoState prev_status, PseudoState current_status,
    PseudoState previous_state,
    std::unordered_set<RadonNode *> *pending_nodes) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_PSEUDO_CHANGED,
              [this](lynx::perfetto::EventContext ctx) {
                UpdateTraceDebugInfo(ctx.event());
              });
  bool host_invalidated = false;
  if (HasShadowRoot()) {
    const auto changed =
        (prev_status ^ current_status) | (previous_state ^ current_status);
    host_invalidated = InvalidateHostRules(css::RuleSet::HostMutation(changed));
  }
  auto *css_fragment = GetRelatedCSSFragment();
  if (css_fragment && css_fragment->enable_css_selector()) {
    // If disable the invalidation do nothing
    if (!css_fragment->enable_css_invalidation()) {
      return host_invalidated;
    }
    css::InvalidationLists invalidation_lists;
    CSSFragment::CollectPseudoChangedInvalidation(
        css_fragment, invalidation_lists, prev_status, current_status);
    bool inheritance_invalidated = false;
    auto *radon_node = data_model_->radon_node_ptr();
    // Preserve SetPseudoState's Radon transition: platform callbacks may only
    // describe one pseudo bit, while replacing the stored state removes others.
    bool needs_resolve = radon_node && previous_state != current_status &&
                         radon_node->InvalidatePseudoState(
                             previous_state, current_status, pending_nodes);
    for (auto *invalidation_set : invalidation_lists.descendants) {
      if (invalidation_set->InvalidatesSelf()) {
        MarkStyleDirty(false);
        needs_resolve = true;
        if (!inheritance_invalidated && IsCSSInheritanceEnabled()) {
          inheritance_invalidated = true;
          // Self-mark ensures the element re-inherits from ancestors when
          // pseudo-dependent inherited properties (e.g. color) are removed
          // from parsed_styles_map_, avoiding missing inherited values.
          // Cf. self-mark in PrepareForCreateOrUpdate().
          //
          // Note: no eager subtree invalidation here. Children are marked
          // during flush only if an inherited value actually changes (via
          // children_propagate_inherited_styles_flag_ in the legacy pipeline,
          // or HasInheritedPropertyMutation in the new styling pipeline), so
          // pseudo rules that cannot change inherited styles (e.g. opacity
          // only) cost O(1) instead of an O(subtree) traversal.
          MarkDirtyLite(kDirtyPropagateInherited);
        }
      }
      needs_resolve |= InvalidateChildren(invalidation_set, true);
    }
    return InvalidateFollowingSiblings(invalidation_lists.siblings) ||
           needs_resolve || host_invalidated;
  }

  if (!css_fragment || css_fragment->pseudo_map().empty()) {
    // no need do any pseudo changing logic if no any touch pseudo token
    return host_invalidated;
  }

  bool cascade_pseudo_enabled = element_manager_->GetEnableCascadePseudo();
  MarkSelectorStyleDirty(cascade_pseudo_enabled);
  if (IsCSSInheritanceEnabled()) {
    MarkDirtyLite(kDirtyPropagateInherited);
  }

  has_extreme_parsed_styles_ = false;

  if (auto *radon_node = data_model_->radon_node_ptr();
      radon_node && previous_state != current_status) {
    radon_node->InvalidatePseudoState(previous_state, current_status,
                                      pending_nodes);
  }
  return true;
}

bool Element::TryResolveLogicStyleAndSaveDirectionRelatedStyle(
    CSSPropertyID id, const CSSValue &value) {
  if (!IsDirectionChangedEnabled()) {
    return false;
  }
  // special case.
  if (id == kPropertyIDTextAlign) {
    CSSStyleValue style_type =
        ResolveTextAlign(id, value, computed_css_style()->GetDirection());
    SetStyleInternal(style_type.first, style_type.second);
    return true;
  }
  auto res = ConvertRtlCSSPropertyID(id);
  if (res.first) {
    // Consume and record transition style first before RTL mode.
    if (ShouldUseLegacyTransitionInterception() && css_transition_manager_ &&
        css_transition_manager_->ConsumeCSSProperty(id, value)) {
      return true;
    }
    RecordElementPreviousStyle(id, value);
    SetStyleInternal(res.second, value);
    return true;
  }
  return false;
}

// try to Resolve Direction css
void Element::TryDoDirectionRelatedCSSChange(CSSPropertyID id,
                                             const CSSValue &value,
                                             IsLogic is_logic_style) {
  CSSPropertyID trans_id = id;
  auto current_direction = computed_css_style()->GetDirection();
  if ((IsRTL(current_direction) && is_logic_style) ||
      IsLynxRTL(current_direction)) {
    auto direction_mapping = CheckDirectionMapping(id);
    trans_id = direction_mapping.rtl_property_;
  } else if (is_logic_style) {
    // Logical property need to be converted to non-logical property that can be
    // recognized by layout engine,i.e. start->left/right
    auto direction_mapping = CheckDirectionMapping(id);
    trans_id = direction_mapping.ltr_property_;
  }

  SetStyleInternal(trans_id, value);
}

void Element::ResetTextAlign(StyleMap &update_map, bool direction_changed) {
  // If direction has been changed in current render loop, text_align will be
  // reset when handling direction change. Thus when reset text align,
  // set kPropertyIDTextAlign to kStart only when direction is not changed.
  if (!direction_changed) {
    update_map[CSSPropertyID::kPropertyIDTextAlign] =
        CSSValue(starlight::TextAlignType::kStart);
  }
}

void Element::WillResetCSSValue(CSSPropertyID &css_id) {
  if (css_id == CSSPropertyID::kPropertyIDFontSize) {
    ResetFontSize();
  }

  // remove self inherit properties if needed
  if (inherited_styles_.has_value()) {
    auto it = inherited_styles_->find(css_id);
    if (it != inherited_styles_->end()) {
      inherited_styles_->erase(it);
      reset_inherited_ids_->emplace_back(css_id);
      children_propagate_inherited_styles_flag_ = true;
    }
  }
}

void Element::TraversalInsertFixedElementOfTree() {
  // Only legacy fixed elements using Radon diff defer insertion to this pass.
  if (IsFiberArch() || IsFixedNewOrUnifiedEnabled()) {
    return;
  }

  if (!is_page() && need_handle_fixed_) {
    HandleSelfFixedChange();
    need_handle_fixed_ = false;
  }
  for (auto child : scoped_children_) {
    child->TraversalInsertFixedElementOfTree();
  }
}

void Element::HandleSelfFixedChange() {
  // 1. If enableFixedNew is `true`, return directly.
  if (IsFixedNewOrUnifiedEnabled()) {
    return;
  }
  // 2. When Using NoDiff, if the element's fixed status is not changed or the
  // element don't have its render_parnet_, return directly.
  // 3. When Using RadonDiff, if the element is not fixed and its fixed status
  // is not changed, return directly.
  bool early_return_condition = false;
  if (IsFiberArch()) {
    early_return_condition = !fixed_changed_ || !render_parent_;
  } else if (IsRadonArch()) {
    early_return_condition = !is_fixed_ && !fixed_changed_;
  }
  if (early_return_condition) {
    return;
  }

  if (is_fixed_) {
    // non-fixed to fixed
    auto *parent = render_parent_;
    if (!IsFiberArch() && !parent) {
      parent = element_manager()->GetPageElement();
    } else if (parent) {
      parent->HandleRemoveChildAction(this);
    }
    parent->InsertFixedElement(this, next_render_sibling_);
  } else {
    // fixed to non-fixed
    RemoveFixedElement(this);
    auto *parent = this->parent_;
    auto index = parent->IndexOf(this);
    auto *ref_node = parent->GetChildAt(index + 1);
    parent->HandleInsertChildAction(this, -1, ref_node);
  }
}

void Element::InsertFixedElement(Element *child, Element *ref_node) {
  DCHECK(child->is_fixed());
  // FIXME(linxs): insert fixed child, to be refined later, currently always
  // insert to the end
  auto *parent = element_manager_->root();
  parent->HandleInsertChildAction(child, 0, nullptr);
  child->set_fixed_changed(false);
}

void Element::RemoveFixedElement(Element *child) {
  // FIXME(linxs): remove fixed child, to be refined later
  if (child->render_parent() != element_manager_->root()) {
    LOGE("FiberElement::RemoveFixedElement got error for wrong render parent");
    return;
  }

  auto *parent = element_manager_->root();
  parent->HandleRemoveChildAction(child);
  child->set_fixed_changed(false);
}

void Element::CheckDynamicUnit(CSSPropertyID id, const CSSValue &value,
                               bool reset) {
  if (reset && parsed_styles_map_.empty()) {
    // TODO(linxs): try to clear dynamic_style_flags_ here
    dynamic_style_flags_ = 0;
    return;
  }

  dynamic_style_flags_ |= DynamicCSSStylesManager::GetValueFlags(
      id, value,
      element_manager()->GetDynamicCSSConfigs().unify_vw_vh_behavior_,
      element_manager()->FixFilterDynamicUpdateBug());
}

bool Element::CheckHasInvalidationForId(const std::string &old_id,
                                        const std::string &new_id) {
  auto *css_fragment = GetRelatedCSSFragment();
  // resolve styles from css fragment
  if (!css_fragment || !css_fragment->enable_css_invalidation()) {
    return false;
  }
  auto old_size = invalidation_lists_.size();
  CSSFragment::CollectIdChangedInvalidation(css_fragment, invalidation_lists_,
                                            old_id, new_id);
  return invalidation_lists_.size() != old_size;
}

bool Element::CheckHasInvalidationForClass(const ClassList &old_classes,
                                           const ClassList &new_classes) {
  auto *css_fragment = GetRelatedCSSFragment();
  // resolve styles from css fragment
  if (!css_fragment || !css_fragment->enable_css_invalidation()) {
    return false;
  }
  auto old_size = invalidation_lists_.size();
  CSSFragment::CollectClassChangedInvalidation(
      css_fragment, invalidation_lists_, old_classes, new_classes);
  return invalidation_lists_.size() != old_size;
}

bool Element::InvalidateFollowingSiblings(
    const css::InvalidationSetVector &sets) {
  if (sets.empty() || !parent_) return false;
  const auto &siblings = parent_->children();
  auto index = parent_->IndexOf(this);
  if (index < 0) return false;
  const size_t start = static_cast<size_t>(index) + 1;
  bool invalidated = false;
  for (auto *set : sets) {
    for (size_t i = start;
         i < siblings.size() && i - start < set->MaxSiblings(); ++i) {
      auto *sibling = siblings[i].get();
      if (!sibling->is_raw_text() && sibling->data_model() &&
          set->InvalidatesElement(*sibling->data_model())) {
        sibling->MarkStyleDirty();
        invalidated = true;
      }
      if (set->InvalidatesSiblingDescendants()) {
        invalidated |= sibling->InvalidateChildren(set, true);
      }
    }
  }
  return invalidated;
}

void Element::InvalidateFollowingSiblingsIfNeeded() {
  if (invalidation_lists_.siblings.empty()) return;
  // Run from the parent's child loop, before a following sibling can be
  // skipped as clean or scheduled on a parallel styling worker.
  InvalidateFollowingSiblings(invalidation_lists_.siblings);
  invalidation_lists_.siblings.clear_and_shrink();
}

bool Element::InvalidateChildren(css::InvalidationSet *invalidation_set,
                                 bool match_dirty_children) {
  bool invalidated = false;
  if (invalidation_set->WholeSubtreeInvalid() || !invalidation_set->IsEmpty()) {
    VisitStyleInvalidationChildren(
        [invalidation_set, match_dirty_children, &invalidated](Element *child) {
          if (child->is_raw_text() || !child->data_model()) {
            return;
          }
          const bool style_dirty = child->StyleDirty();
          if ((!match_dirty_children && style_dirty) ||
              !invalidation_set->InvalidatesElement(*child->data_model())) {
            return;
          }
          invalidated = true;
          if (!style_dirty) {
            child->MarkStyleDirty(false);
          }
        });
  }
  return invalidated;
}

void Element::VisitStyleInvalidationChildren(
    const base::MoveOnlyClosure<void, Element *> &visitor) {
  if (HasShadowRoot()) {
    return;
  }
  if (GetStyleScopeHost()) {
    // Shadow rules share one scope across component wrappers.
    ForEachStyleScopeDescendant(visitor);
    return;
  }
  for (auto &child : scoped_children_) {
    auto *child_element = child.get();
    if (!child_element->is_component()) {
      visitor(child_element);
      child_element->VisitStyleInvalidationChildren(visitor);
    }
  }
}

void Element::UpdateDynamicElementStyleForNewPipeline(
    uint32_t &style, bool &inner_force_update) {
  constexpr uint32_t kMediaQueryEnvMask =
      DynamicCSSStylesManager::kUpdateViewport |
      DynamicCSSStylesManager::kUpdateScreenMetrics |
      DynamicCSSStylesManager::kUpdateRem | DynamicCSSStylesManager::kUpdateEm |
      DynamicCSSStylesManager::kUpdateColorScheme;
  bool media_query_env_changed = false;
  if ((style & kMediaQueryEnvMask) != 0 || (dirty_ & kDirtyFontSize)) {
    if (is_component() || GetStyleScopeHost()) {
      media_query_env_changed =
          StyleResolver::FragmentsHasMediaQueries(GetRelatedCSSFragment());
      // Shadow elements each check their own sheet during the traversal.
      if (media_query_env_changed && !GetStyleScopeHost()) {
        inner_force_update = true;
      }
    }
    media_query_env_changed |=
        StyleResolver::FragmentsHasMediaQueries(GetHostRuleFragment());
  }

  if ((dynamic_style_flags_ > 0 || inner_force_update ||
       media_query_env_changed) &&
      !is_wrapper()) {
    NotifyUnitValuesUpdatedToAnimation(style);
    const auto &env_config = element_manager()->GetLynxEnvConfig();

    bool font_scale_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateFontScale) &&
        (style & DynamicCSSStylesManager::kUpdateFontScale) &&
        (computed_css_style()->GetMeasureContext().font_scale_ !=
         env_config.FontScale());
    bool viewport_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateViewport) &&
        (style & DynamicCSSStylesManager::kUpdateViewport) &&
        !(env_config.ViewportWidth() ==
              computed_css_style()->GetMeasureContext().viewport_width_ &&
          env_config.ViewportHeight() ==
              computed_css_style()->GetMeasureContext().viewport_height_);
    bool screen_matrix_changed =
        (dynamic_style_flags_ &
         DynamicCSSStylesManager::kUpdateScreenMetrics) &&
        (style & DynamicCSSStylesManager::kUpdateScreenMetrics) &&
        (env_config.ScreenWidth() !=
         computed_css_style()->GetMeasureContext().screen_width_);
    bool rem_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateRem) &&
        (style & DynamicCSSStylesManager::kUpdateRem);
    bool em_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateEm) &&
        ((style & DynamicCSSStylesManager::kUpdateEm) ||
         (dirty_ & kDirtyFontSize));

    if (GetCurrentRootFontSize() != GetRecordedRootFontSize()) {
      computed_css_style()->SetFontSize(GetFontSize(),
                                        GetCurrentRootFontSize());
      UpdateLayoutNodeFontSize(GetFontSize(), GetCurrentRootFontSize());
    }

    if (inner_force_update || font_scale_changed || viewport_changed ||
        screen_matrix_changed || rem_changed || em_changed ||
        media_query_env_changed) {
      UpdateLengthContextValueForAllElement(env_config);

      NewPipelineResolveRequest request;
      request.force_resolve = true;
      request.force_platform_update = inner_force_update;
      request.dynamic_update_flags = style;
      if (dirty_ & kDirtyFontSize) {
        request.dynamic_update_flags |= DynamicCSSStylesManager::kUpdateEm;
      }

      auto outcome = ResolveCSSStylesNewPipelineCore(request);
      if (outcome.need_update) {
        RequestLayout();
        PerformElementContainerCreateOrUpdate(
            true, element_manager_->FixNewAnimatorFlushBug());
      }
      style |= outcome.child_update_flags;
      inner_force_update |= outcome.force_children;
    }
  }

  if (dirty_ & kDirtyFontSize) {
    if (is_page()) {
      style |= DynamicCSSStylesManager::kUpdateRem;
    }
    dirty_ &= ~kDirtyFontSize;
  }
}

void Element::UpdateDynamicChildrenStyleRecursively(uint32_t style,
                                                    bool force_update) {
  auto *child = first_render_child_;
  while (child) {
    child->UpdateDynamicElementStyle(style, force_update);
    child = child->next_render_sibling_;
  }
}

void Element::UpdateDynamicElementStyleRecursively(uint32_t style,
                                                   bool force_update) {
  if (is_raw_text()) {
    return;
  }
  bool inner_force_update = force_update;

  if (element_manager()->EnableNewStylingPipeline() &&
      !element_manager()->EnableSimpleStyle()) {
    UpdateDynamicElementStyleForNewPipeline(style, inner_force_update);
    UpdateDynamicChildrenStyleRecursively(style, inner_force_update);
    return;
  }

  constexpr uint32_t kMediaQueryEnvMask =
      DynamicCSSStylesManager::kUpdateViewport |
      DynamicCSSStylesManager::kUpdateScreenMetrics |
      DynamicCSSStylesManager::kUpdateRem | DynamicCSSStylesManager::kUpdateEm |
      DynamicCSSStylesManager::kUpdateColorScheme;
  if ((style & kMediaQueryEnvMask) != 0 || (dirty_ & kDirtyFontSize)) {
    if ((is_component() || GetStyleScopeHost()) &&
        StyleResolver::FragmentsHasMediaQueries(GetRelatedCSSFragment())) {
      MarkSelectorStyleDirty(!GetStyleScopeHost());
    } else if (StyleResolver::FragmentsHasMediaQueries(GetHostRuleFragment())) {
      MarkStyleDirty();
    }
  }

  if (IsOverlay() && (style & DynamicCSSStylesManager::kUpdateScreenMetrics)) {
    inner_force_update |= true;
    MarkLayoutDirty();
  }

  if ((dynamic_style_flags_ > 0 || inner_force_update) && !is_wrapper()) {
    // Style could never be "all" here.
    NotifyUnitValuesUpdatedToAnimation(style);
    const auto &env_config = element_manager()->GetLynxEnvConfig();
    const auto &css_config = element_manager()->GetDynamicCSSConfigs();

    bool font_scale_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateFontScale) &&
        (style & DynamicCSSStylesManager::kUpdateFontScale) &&
        (computed_css_style()->GetMeasureContext().font_scale_ !=
         env_config.FontScale());
    bool viewport_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateViewport) &&
        (style & DynamicCSSStylesManager::kUpdateViewport) &&
        !(env_config.ViewportWidth() ==
              computed_css_style()->GetMeasureContext().viewport_width_ &&
          env_config.ViewportHeight() ==
              computed_css_style()->GetMeasureContext().viewport_height_);
    bool screen_matrix_changed =
        (dynamic_style_flags_ &
         DynamicCSSStylesManager::kUpdateScreenMetrics) &&
        (style & DynamicCSSStylesManager::kUpdateScreenMetrics) &&
        (env_config.ScreenWidth() !=
         computed_css_style()->GetMeasureContext().screen_width_);
    bool rem_changed =
        (dynamic_style_flags_ & DynamicCSSStylesManager::kUpdateRem) &&
        (style & DynamicCSSStylesManager::kUpdateRem);

    if (GetCurrentRootFontSize() != GetRecordedRootFontSize()) {
      computed_css_style()->SetFontSize(GetFontSize(),
                                        GetCurrentRootFontSize());
      UpdateLayoutNodeFontSize(GetFontSize(), GetCurrentRootFontSize());
    }

    if (inner_force_update || font_scale_changed || viewport_changed ||
        screen_matrix_changed || rem_changed) {
      UpdateLengthContextValueForAllElement(env_config);
      const auto property = GetParentInheritedProperty();

      ConsumeStyleInternal(
          parsed_styles_map_, property.inherited_styles_,
          [this, style, &css_config](auto id, const auto &value) {
            if (CSSProperty::IsTransitionProps(id) ||
                CSSProperty::IsKeyframeProps(id)) {
              return true;
            }

            if (ShouldUseLegacyTransitionInterception() &&
                css_transition_manager_) {
              if (IsFiberArch()) {
                const bool skip_transition =
                    element_manager_ &&
                    !element_manager_
                         ->FixFiberDynamicUpdateTransitionConsumeBug();
                if (skip_transition &&
                    css_transition_manager_->NeedsTransition(id)) {
                  return true;
                }
              } else {
                const bool skip_transition =
                    element_manager_ &&
                    element_manager_->FixDynamicUpdateTransitionConsumeBug();
                if (!skip_transition &&
                    css_transition_manager_->NeedsTransition(id)) {
                  return true;
                }
              }
            }

            auto new_flags = DynamicCSSStylesManager::GetValueFlags(
                id, value, css_config.unify_vw_vh_behavior_,
                element_manager()->FixFilterDynamicUpdateBug());

            if ((new_flags & (style | ((dirty_ & kDirtyFontSize)
                                           ? DynamicCSSStylesManager::kUpdateEm
                                           : 0))) == 0) {
              return true;
            }

            if (IsFiberArch() && ShouldUseLegacyTransitionInterception() &&
                css_transition_manager_ &&
                css_transition_manager_->ConsumeCSSPropertyForActiveTransition(
                    id, value)) {
              return true;
            }

            return false;
          });

      if (element_manager()->EnableAnimationForwardUpdatePreservation() &&
          animation_override_styles_map_.has_value() &&
          !animation_override_styles_map_->empty()) {
        ConsumeStyleInternal(*animation_override_styles_map_, nullptr,
                             [](auto id, const auto &value) {
                               if (CSSProperty::IsTransitionProps(id) ||
                                   CSSProperty::IsKeyframeProps(id)) {
                                 return true;
                               }
                               return false;
                             });
      }

      if (inherited_styles_.has_value() && !inherited_styles_->empty()) {
        inner_force_update |= true;
      }

      PerformElementContainerCreateOrUpdate(
          true, element_manager_->FixNewAnimatorFlushBug());
    }
  }

  if (dirty_ & kDirtyFontSize) {
    if (is_page()) {
      style |= DynamicCSSStylesManager::kUpdateRem;
    }
    dirty_ &= ~kDirtyFontSize;
  }

  UpdateDynamicChildrenStyleRecursively(style, inner_force_update);
}

void Element::UpdateDynamicElementStyle(uint32_t style, bool force_update) {
  UpdateDynamicElementStyleRecursively(style, force_update);
}

void Element::PrepareOrUpdatePseudoElement(PseudoState state,
                                           StyleMap &style_map) {
  if (style_map.empty() &&
      (!pseudo_elements_.has_value() ||
       pseudo_elements_->find(state) == pseudo_elements_->end())) {
    return;
  }

  PseudoElement *pseudo_element = CreatePseudoElementIfNeed(state);
  pseudo_element->UpdateStyleMap(style_map);
}

PseudoElement *Element::CreatePseudoElementIfNeed(PseudoState state) {
  if (pseudo_elements_.has_value()) {
    auto it = pseudo_elements_->find(state);
    if (it != pseudo_elements_->end()) {
      return it->second.get();
    }
  }

  auto new_pseudo_element = std::make_unique<PseudoElement>(state, this);
  auto *result = new_pseudo_element.get();
  (*pseudo_elements_)[state] = std::move(new_pseudo_element);
  return result;
}

void Element::RecursivelyMarkRenderRootElement(Element *render_root) {
  render_root_element_ = render_root;
  for (const auto &child : scoped_children_) {
    if (!child->is_list_item()) {
      child->RecursivelyMarkRenderRootElement(render_root);
    }
  }
}

void Element::UpdateRenderRootElementIfNecessary(Element *child) {
  if (child->render_root_element_ == this->render_root_element_) {
    // 1. Child has same render root as parent, indicating tree mutation inside
    // same render root, no need to propagate change
    return;
  }
  if (child->render_root_element_ == nullptr) {
    // 2. child doesn't hava valid render_root_element, propagate parent's
    // render_root_element to child subtree
    child->RecursivelyMarkRenderRootElement(this->render_root_element_);
    return;
  }
  if (this->render_root_element_ == nullptr) {
    // 3. parent doesn't have valid render_root_element, reset chlld subtree
    // render root
    child->RecursivelyMarkRenderRootElement(nullptr);
    return;
  }
  // 4.child and parent have different valid render_root_elements, throw warning
  LOGW(
      "FiberElement move element to a different render root, inefficient "
      "operation");
  // Update child subtree render root with parent render root
  child->RecursivelyMarkRenderRootElement(this->render_root_element_);
}

void Element::SetFontSizeForAllElement(double cur_node_font_size,
                                       double root_node_font_size) {
  computed_css_style()->SetFontSize(cur_node_font_size, root_node_font_size);

  if (pseudo_elements_.has_value()) {
    for (const auto &[key, pseudo_element] : *pseudo_elements_) {
      pseudo_element->SetFontSize(cur_node_font_size, root_node_font_size);
    }
  }
}

void Element::UpdateLengthContextValueForAllElement(
    const LynxEnvConfig &env_config) {
  computed_css_style()->SetFontScale(env_config.FontScale());
  computed_css_style()->SetViewportWidth(env_config.ViewportWidth());
  computed_css_style()->SetViewportHeight(env_config.ViewportHeight());
  computed_css_style()->SetScreenWidth(env_config.ScreenWidth());
  computed_css_style()->SetLayoutUnit(env_config.PhysicalPixelsPerLayoutUnit(),
                                      env_config.LayoutsUnitPerPx());

  if (pseudo_elements_.has_value()) {
    for (const auto &[key, pseudo_element] : *pseudo_elements_) {
      pseudo_element->ComputedCSSStyle()->SetFontScale(env_config.FontScale());
      pseudo_element->ComputedCSSStyle()->SetViewportWidth(
          env_config.ViewportWidth());
      pseudo_element->ComputedCSSStyle()->SetViewportHeight(
          env_config.ViewportHeight());
      pseudo_element->ComputedCSSStyle()->SetScreenWidth(
          env_config.ScreenWidth());
      pseudo_element->ComputedCSSStyle()->SetLayoutUnit(
          env_config.PhysicalPixelsPerLayoutUnit(),
          env_config.LayoutsUnitPerPx());
    }
  }
}

// TODO: Move this method out of fiber_element when a more general render root
// is introduced.
void Element::AsyncResolveSubtreeProperty() {
  if (element_manager()->GetEnableParallelElement() &&
      ((dirty_ & ~kDirtyTreeMask) != 0) && scheduler_adapter_.get()) {
    element_manager()->GetTasmWorkerTaskRunner()->PostTask([this]() mutable {
      scheduler_adapter_->ResolveSubtreeProperty();

      std::promise<ParallelFlushReturn> promise;
      std::future<ParallelFlushReturn> future = promise.get_future();
      auto task_info_ptr =
          fml::MakeRefCounted<base::OnceTask<ParallelFlushReturn>>(
              [promise = std::move(promise),
               scheduler = scheduler_adapter_.get()]() mutable {
                promise.set_value(
                    scheduler->GenerateReduceTaskForResolveProperty());
              },
              std::move(future));
      element_manager()->ParallelTasks().emplace_back(std::move(task_info_ptr));
    });
  }
}

void Element::CreateListItemScheduler(
    list::BatchRenderStrategy batch_render_strategy,
    bool continuous_resolve_tree) {
  scheduler_adapter_ = std::make_unique<ListItemSchedulerAdapter>(
      this, batch_render_strategy, continuous_resolve_tree);
}

void Element::DispatchAsyncResolveSubtreeProperty() {
  if (element_manager()->GetEnableParallelElement() &&
      ((dirty_ & ~kDirtyTreeMask) != 0) && this->IsAttached()) {
    UpdateResolveStatus(AsyncResolveStatus::kPrepareTriggered);
    element_manager()->GetTasmWorkerTaskRunner()->PostTask([this]() mutable {
      std::deque<Element *> queue;
      auto root = this;
      queue.emplace_back(root);
      while (!queue.empty()) {
        auto current = queue.front();
        if ((current != root && current->IsAsyncFlushRoot()) ||
            current->IsAsyncResolveResolving()) {
          // skip async flush root element
          queue.pop_front();
          continue;
        }
        {
          current->UpdateResolveStatus(AsyncResolveStatus::kPreparing);
          current->ResolveParentComponentElement();
          if (current->parent()) {
            current->parent()->EnsureTagInfo();
          }
          current->PostResolveTaskToThreadPool(
              false, element_manager()->ParallelTasks());
        }
        for (const auto &child : current->children()) {
          queue.emplace_back(child.get());
        }
        queue.pop_front();
      }
    });
  }
}

bool Element::CanBeLayoutOnly() const {
  // Compose placement creates a stacking context and changes child z-order.
  // Keep its native container before layout; materializing it from Alignment
  // is too late for the platform's create/remove-node operation ordering.
  return !(custom_layout_functions_ &&
           custom_layout_functions_->compose_measure) &&
         can_be_layout_only_ && element_manager()->GetEnableLayoutOnly() &&
         has_layout_only_props_ && computed_css_style()->IsOverflowXY();
}

void Element::MarkLayoutDirtyLite() {
  if (!is_virtual_) {
    EnsureSLNode();
    sl_node_->MarkDirtyAndRequestLayout();
  } else {
    // A custom virtual node needs its own layout-before callback even though
    // the request is scheduled through its layout ancestor.
    if (sl_node_ != nullptr && sl_node_->need_custom_layout()) {
      sl_node_->MarkDirty();
    }
    auto *parent = render_parent_;
    while (parent) {
      if (!parent->is_virtual_) {
        parent->MarkLayoutDirtyLite();
        break;
      }
      parent = parent->render_parent_;
    }
  }
}

/**
 * Reference {@link LayoutContext#LayoutRecursively }
 */
void Element::UpdateLayoutInfoRecursively(PipelineOptions *options) {
  if (!is_wrapper()) {
    // Virtual containers are skipped in the layout tree, so their dirty state
    // cannot be used to prune their measured descendants.
    if (!is_virtual() && (sl_node_ == nullptr || !sl_node_->IsDirty())) {
      return;
    }

    if (IfNeedsUpdateLayoutInfo()) {
      UpdateLayoutInfo();
    }

    if (sl_node_ != nullptr) {
      sl_node_->MarkUpdated();
    }
  }

  for (auto &child : scoped_children_) {
    child->UpdateLayoutInfoRecursively(options);
  }

  OnSubtreeLayoutUpdated(options);

  // A dirty child can change the list's content layout, so collect dirty list
  // nodes regardless of whether their own layout info needs to be updated. This
  // is intentionally post-order so nested lists are collected before their
  // parent list.
  if (is_list()) {
    CollectDirtyNodeForList(impl_id(), options);
  }
}

/**
 * Reference {@link LayoutContext#UpdateLayoutInfo }
 */
void Element::UpdateLayoutInfo() {
  const auto &layout_result = sl_node_->GetLayoutResult();
  width_ = layout_result.size_.width_;
  height_ = layout_result.size_.height_;
  top_ = layout_result.offset_.Y();
  left_ = layout_result.offset_.X();
  paddings_[0] = layout_result.padding_[starlight::kLeft];
  paddings_[1] = layout_result.padding_[starlight::kTop];
  paddings_[2] = layout_result.padding_[starlight::kRight];
  paddings_[3] = layout_result.padding_[starlight::kBottom];
  margins_[0] = layout_result.margin_[starlight::kLeft];
  margins_[1] = layout_result.margin_[starlight::kTop];
  margins_[2] = layout_result.margin_[starlight::kRight];
  margins_[3] = layout_result.margin_[starlight::kBottom];
  borders_[0] = layout_result.border_[starlight::kLeft];
  borders_[1] = layout_result.border_[starlight::kTop];
  borders_[2] = layout_result.border_[starlight::kRight];
  borders_[3] = layout_result.border_[starlight::kBottom];
  display_none_ = sl_node_->GetShouldDisplayNone();

  if (IsShadowNodeCustom()) {
    element_manager_->layout_context()->OnLayout(id_, left_, top_, width_,
                                                 height_, paddings_, borders_);
  }
  SendSizeChangeEvent();
  DispatchLayoutAfter();
  if (EnableFragmentLayerRender()) {
    static_cast<Fragment *>(element_container())->UpdateLayout(layout_result);
  }
  // Layout-in-element writes the frame directly instead of UpdateLayout().
  // Synchronize attached list holders before the parent computes positions.
  if (is_list_item() && parent_) {
    parent_->OnListItemLayoutUpdated(this);
  }
  frame_changed_ = true;
}

void Element::SetCustomLayoutFunctions(
    starlight::CustomLayoutFunctions functions) {
  if (!IsComposeLayout()) {
    functions.context = nullptr;
    functions.compose_measure = nullptr;
  }
  if (!functions.measure && !functions.compose_measure && !functions.layout &&
      !functions.can_reuse) {
    custom_layout_functions_.reset();
  } else {
    if (!custom_layout_functions_) {
      custom_layout_functions_ =
          std::make_unique<starlight::CustomLayoutFunctions>();
    }
    *custom_layout_functions_ = functions;
  }
  MarkDirty(kDirtyCustomLayout);
}

bool Element::FlushCustomLayoutFunctions() {
  if (!(dirty_ & kDirtyCustomLayout)) {
    return false;
  }
  dirty_ &= ~kDirtyCustomLayout;
  if (!EnableLayoutInElementMode()) {
    return false;
  }
  EnsureSLNode();
  const auto functions = custom_layout_functions_
                             ? *custom_layout_functions_
                             : starlight::CustomLayoutFunctions{};
  void *context = functions.context ? functions.context : this;
  // Only Compose clears the context when its custom layout is detached.
  if (IsComposeLayout() && !custom_layout_functions_) {
    context = nullptr;
  }
  SetMeasureFunc(context, functions.measure);
  sl_node_->SetSLComposeMeasureFunc(functions.compose_measure);
  if (functions.compose_measure && is_layout_only_) {
    // A hook-only update has no style bundle. Route through UpdateFiberElement
    // so an already mounted layout-only owner materializes before placement.
    PreparePropBundleIfNeed();
  }
  SetAlignmentFunc(context, functions.layout);
  sl_node_->SetCanReuseLayoutWithSameSizeAsGivenConstraintFunc(
      functions.can_reuse);
  return true;
}

void Element::SetMeasureFunc(void *context,
                             starlight::SLMeasureFunc measure_func) {
  sl_node_->SetContext(context);
  sl_node_->SetSLMeasureFunc(std::move(measure_func));
}

void Element::SetAlignmentFunc(void *context,
                               starlight::SLAlignmentFunc alignment_func) {
  sl_node_->SetSLAlignmentFunc(std::move(alignment_func));
}

/**
 * Reference {@link LayoutContext#DispatchLayoutBeforeRecursively }
 */
void Element::DispatchLayoutBeforeRecursively() {
  if (!is_wrapper()) {
    if (sl_node_ != nullptr && sl_node_->IsDirty()) {
      if (sl_node_->need_custom_layout()) {
        DispatchLayoutBefore();
      }
    } else if (!is_virtual()) {
      return;
    }
  }

  for (auto &child : scoped_children_) {
    child->DispatchLayoutBeforeRecursively();
  }
}

void Element::DispatchLayoutBefore() {
  if (customized_layout_node_) {
    customized_layout_node_->OnLayoutBefore();
  }
}

void Element::DispatchLayoutAfter() {
  if (customized_layout_node_) {
    customized_layout_node_->OnLayoutAfter();
  }
}

#if ENABLE_TRACE_PERFETTO
void Element::UpdateTraceDebugInfo(TraceEvent *event) {
  auto *tagInfo = event->add_debug_annotations();
  tagInfo->set_name("tagName");
  tagInfo->set_string_value(tag_.str());

  if (!data_model_) {
    return;
  }

  if (!data_model_->idSelector().empty()) {
    auto *idInfo = event->add_debug_annotations();
    idInfo->set_name("idSelector");
    idInfo->set_string_value(data_model_->idSelector().str());
  }
  if (!data_model_->classes().empty()) {
    std::string class_str = "";
    for (auto &aClass : data_model_->classes()) {
      class_str = class_str + " " + aClass.str();
    }
    if (!class_str.empty()) {
      auto *classInfo = event->add_debug_annotations();
      classInfo->set_name("class");
      classInfo->set_string_value(class_str);
    }
  }
  auto *nodeIndexInfo = event->add_debug_annotations();
  nodeIndexInfo->set_name("nodeIndex");
  nodeIndexInfo->set_uint_value(node_index_);
}
#endif

bool Element::HasAdjacentSiblingRulesForChildren() {
  // When the first level inside a shadow tree changes, it is the shadow
  // sheets (not the host's own rules) that can match its siblings.
  auto *css_fragment =
      HasShadowRoot() ? shadow_root_->Fragment() : GetRelatedCSSFragment();
  return css_fragment && css_fragment->enable_css_selector() &&
         css_fragment->HasAdjacentSiblingRules();
}

void Element::InvalidateChildrenIfNeeded() {
  for (auto *invalidation_set : invalidation_lists_.descendants) {
    InvalidateChildren(invalidation_set);
  }
  invalidation_lists_.descendants.clear_and_shrink();
}

void Element::SetCustomDrawHandler(fml::RefPtr<CustomDrawHandler> handler) {
  custom_draw_handler_ =
      (handler && handler->HasAnyPhase()) ? std::move(handler) : nullptr;
  MarkDirty(kDirtyCustomDraw);
}

bool Element::FlushCustomDrawHandler() {
  if (!(dirty_ & kDirtyCustomDraw)) return false;
  dirty_ &= ~kDirtyCustomDraw;
  if (EnableFragmentLayerRender()) {
    fragment_impl()->SetCustomDrawHandler(custom_draw_handler_);
    // Configuration belongs to this element. Redraw invalidation can traverse
    // shared ancestors, so defer only that operation during parallel resolve.
    HandleBeforeFlushActionsTask(
        [this]() { fragment_impl()->InvalidateForRedraw(); },
        kFlagGreedyParallel | kFlagLevelOrderParallel);
    return true;
  }
  return false;
}

void Element::SetupFragmentBehavior(Fragment *fragment) {
  if (is_list_item()) {
    fragment->SetBehavior(std::make_unique<ListItemFragmentBehavior>(fragment));
    return;
  }

  fragment->SetBehavior(
      std::make_unique<PlatformExtendedFragmentBehavior>(fragment, GetTag()));
}

}  // namespace tasm
}  // namespace lynx

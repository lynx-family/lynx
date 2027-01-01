// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/element.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string_view>
#include <utility>

#include "base/include/auto_reset.h"
#include "base/include/compiler_specific.h"
#include "base/include/no_destructor.h"
#include "base/include/path_utils.h"
#include "base/include/value/array.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_event.h"
#include "core/animation/animation_delegate.h"
#include "core/renderer/css/computed_css_style_css_text_helper.h"
#include "core/renderer/css/css_color.h"
#include "core/renderer/css/css_fragment.h"
#include "core/renderer/css/css_fragment_decorator.h"
#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/layout_property.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/parser/length_handler.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/element_manager_delegate.h"
#include "core/renderer/dom/element_property.h"
#include "core/renderer/dom/fiber/component_element.h"
#include "core/renderer/dom/fiber/fiber_node_info.h"
#include "core/renderer/dom/fiber/list_item_scheduler_adapter.h"
#include "core/renderer/dom/fiber/platform_layout_function_wrapper.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/fiber/pseudo_element.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/layout_bundle.h"
#include "core/renderer/dom/list_component_info.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/renderer/dom/vdom/radon/node_selector.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/page_proxy.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/starlight/style/default_layout_style.h"
#include "core/renderer/starlight/types/layout_result.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/renderer/utils/prop_bundle_style_writer.h"
#include "core/renderer/utils/value_utils.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/js/bindings/java_script_element.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/bindings/style/shared_css_fragment_wrapper.h"
#include "core/services/feature_count/feature_counter.h"
#include "core/services/feature_count/global_feature_counter.h"
#if ENABLE_TESTBENCH_REPLAY
#include "core/services/replay/replay_controller.h"
#endif
#include "core/services/timing_handler/timing_constants_deprecated.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "gfx/geometry/matrix44.h"

namespace lynx {
namespace tasm {

const uint32_t Element::kDirtyCreated = 0x01 << 0;
const uint32_t Element::kDirtyTree = 0x01 << 1;
const uint32_t Element::kDirtyTreeMask = kDirtyTree | kDirtyMove;
const uint32_t Element::kDirtyStyle = 0x01 << 2;
const uint32_t Element::kDirtyAttr = 0x01 << 3;
const uint32_t Element::kDirtyForceUpdate = 0x01 << 4;
const uint32_t Element::kDirtyEvent = 0x01 << 5;
const uint32_t Element::kDirtyReAttachContainer = 0x01 << 6;
const uint32_t Element::kDirtyPropagateInherited = 0x01 << 7;
const uint32_t Element::kDirtyDataset = 0x01 << 8;
const uint32_t Element::kDirtyGesture = 0x01 << 9;
const uint32_t Element::kDirtyFontSize = 0x01 << 11;
const uint32_t Element::kDirtyRefreshCSSVariables = 0x01 << 12;
const uint32_t Element::kDirtyStyleObjects = 0x01 << 13;

namespace {

constexpr std::array<starlight::Direction,
                     starlight::Direction::kDirectionCount>
    kDefaultDirectionValueOrder =
        std::array<starlight::Direction, starlight::Direction::kDirectionCount>{
            starlight::Direction::kLeft, starlight::Direction::kTop,
            starlight::Direction::kRight, starlight::Direction::kBottom};
starlight::DirectionValue<float> ConvertToDirectionValue(
    const std::array<float, starlight::Direction::kDirectionCount>& values) {
  std::array<float, starlight::Direction::kDirectionCount> result_values = {
      0.0f, 0.0f, 0.0f, 0.0f};

  for (size_t i = 0; i < starlight::Direction::kDirectionCount; ++i) {
    result_values[kDefaultDirectionValueOrder[i]] = values[i];
  }

  return starlight::DirectionValue<float>(result_values);
}

bool IsOverlayTag(const base::String& tag) {
  return tag.IsEquals("overlay") || tag.IsEquals("x-overlay-ng");
}

#if ENABLE_TESTBENCH_REPLAY
bool IsLazyBundleSuccessEventForReplay(const lepus::Value& info) {
  BASE_STATIC_STRING_DECL(kType, "type");
  BASE_STATIC_STRING_DECL(kDetail, "detail");
  BASE_STATIC_STRING_DECL(kData, "data");
  BASE_STATIC_STRING_DECL(kUrl, "url");
  BASE_STATIC_STRING_DECL(kSync, "sync");
  BASE_STATIC_STRING_DECL(kErrorMsg, "error_msg");
  BASE_STATIC_STRING_DECL(kMode, "mode");

  if (!info.IsObject() || !info.GetProperty(kType).IsString() ||
      info.GetProperty(kType).StdString() != "success") {
    return false;
  }

  const auto& detail = info.GetProperty(kDetail);
  if (!detail.IsObject()) {
    return false;
  }
  const auto& data = detail.GetProperty(kData);
  return data.IsObject() && data.GetProperty(kUrl).IsString() &&
         data.GetProperty(kSync).IsBool() &&
         data.GetProperty(kErrorMsg).IsString() &&
         data.GetProperty(kMode).IsString();
}
#endif  // ENABLE_TESTBENCH_REPLAY
}  // namespace

#define FOREACH_EXTENDED_LAYOUT_ONLY_PROPERTY(V) \
  V(Direction, true)                             \
  V(TextAlign, true)

InspectorAttribute::InspectorAttribute()
    : style_root_(nullptr), doc_(nullptr), style_value_(nullptr) {}

InspectorAttribute::~InspectorAttribute() {
  if (doc_) {
    doc_->set_parent(nullptr);
  }
  if (style_value_) {
    style_value_->set_parent(nullptr);
  }
}

Element::Element(const base::String& tag, ElementManager* manager,
                 uint32_t node_index)
    : tag_(tag),
      is_overlay_(IsOverlayTag(tag)),
      id_(manager ? manager->GenerateElementID() : -1),
      node_index_(node_index),
      element_manager_(manager) {
  if (manager == nullptr) {
    return;
  }
  target_type_ = EventTarget::EventTargetType::kElement;
  arch_type_ = manager->GetEnableFiberArch() ? FiberArch : RadonArch;
  enable_new_animator_ = IsFiberArch()
                             ? manager->GetEnableNewAnimatorForFiber()
                             : manager->GetEnableNewAnimatorForRadon();
  manager->node_manager()->Record(id_, this);

  catalyzer_ = manager->catalyzer();
  config_flatten_ = manager->GetPageFlatten();

  const auto& env_config = manager->GetLynxEnvConfig();

  platform_css_style_ = std::make_unique<starlight::ComputedCSSStyle>(
      *manager->platform_computed_css());
  platform_css_style_->SetEnableZIndex(manager->GetEnableZIndex());
  platform_css_style_->SetScreenWidth(env_config.ScreenWidth());
  platform_css_style_->SetViewportHeight(env_config.ViewportHeight());
  platform_css_style_->SetViewportWidth(env_config.ViewportWidth());
  platform_css_style_->SetCssAlignLegacyWithW3c(
      manager->GetLayoutConfigs().css_align_with_legacy_w3c_);
  platform_css_style_->SetFontScaleOnlyEffectiveOnSp(
      env_config.FontScaleSpOnly());
  platform_css_style_->SetFontSize(env_config.DefaultFontSize(),
                                   env_config.DefaultFontSize());
  platform_css_style_->SetLayoutUnit(env_config.PhysicalPixelsPerLayoutUnit(),
                                     env_config.LayoutsUnitPerPx());
  if (IsRadonArch()) {
    enable_extended_layout_only_opt_ =
        manager->GetEnableExtendedLayoutOnlyOpt();
    enable_component_layout_only_ = manager->GetEnableComponentLayoutOnly();
  }

  record_parent_font_size_ = manager->GetLynxEnvConfig().PageDefaultFontSize();

  if (EnableFragmentLayerRender()) {
    element_container_ = std::make_unique<Fragment>(this);
  } else {
    element_container_ = std::make_unique<ElementContainer>(this);
  }
}

// The copy constructor of the element is now only used for copying fiber
// elements. If you want to use it to copy radon elements, you need to check the
// copy constructor to determine if there are other additional member variables
// that need to be copied.
Element::Element(const Element& element, bool clone_resolved_props)
    : tag_(element.tag_),
      is_overlay_(element.is_overlay_),
      id_(element.id_),
      node_index_(element.node_index_),
      arch_type_(element.arch_type_),
      is_fixed_(element.is_fixed_),
      is_sticky_(element.is_sticky_),
      // Because is_fixed_ is false by default, if is_fixed_ is true, it means
      // that this element has the position:fixed attribute. In this case,
      // fixed_changed_ should be true, so that the final UI hierarchy can be
      // correct.
      fixed_changed_(element.is_fixed_),
      has_event_listener_(element.has_event_listener_),
      has_non_flatten_attrs_(element.has_non_flatten_attrs_),
      is_virtual_(element.is_virtual_),
      subtree_need_update_(element.subtree_need_update_),
      frame_changed_(element.frame_changed_),
      is_layout_only_(element.is_layout_only_),
      is_text_(element.is_text_),
      is_inline_element_(element.is_inline_element_),
      is_list_item_(element.is_list_item_),
      has_placeholder_(element.has_placeholder_),
      trigger_global_event_(element.trigger_global_event_),
      enable_new_animator_(element.enable_new_animator_),
      has_explicit_new_animator_attr_(element.has_explicit_new_animator_attr_),
      has_layout_only_props_(element.has_layout_only_props_),
      can_has_layout_only_children_(element.can_has_layout_only_children_),
      need_process_direction_(element.need_process_direction_),
      simple_style_direction_(element.simple_style_direction_),
      enable_extended_layout_only_opt_(
          element.enable_extended_layout_only_opt_),
      enable_component_layout_only_(element.enable_component_layout_only_),
      width_(element.width_),
      height_(element.height_),
      top_(element.top_),
      left_(element.left_),
      borders_(element.borders_),
      margins_(element.margins_),
      paddings_(element.paddings_),
      sticky_positions_(element.sticky_positions_),
      max_height_(element.max_height_),
      record_parent_font_size_(element.record_parent_font_size_),
      global_bind_target_set_(element.global_bind_target_set_),
      animation_previous_styles_(element.animation_previous_styles_),
      committed_underlying_layout_only_styles_for_new_pipeline_(
          element.committed_underlying_layout_only_styles_for_new_pipeline_),
      invalidation_lists_(element.invalidation_lists_),
      parent_component_unique_id_(element.parent_component_unique_id_),
      dirty_(element.dirty_ | kDirtyCreated | kDirtyCloned),
      css_id_(element.css_id_),
      dynamic_style_flags_(element.dynamic_style_flags_),
      has_extreme_parsed_styles_(element.has_extreme_parsed_styles_),
      only_selector_extreme_parsed_styles_(
          element.only_selector_extreme_parsed_styles_),
      can_be_layout_only_(element.can_be_layout_only_),
      is_template_(element.is_template_),
      template_attributes_(element.template_attributes_),
      flush_required_(element.flush_required_),
      full_raw_inline_style_(element.full_raw_inline_style_),
      current_raw_inline_styles_(element.current_raw_inline_styles_),
      current_raw_inline_custom_properties_(
          element.current_raw_inline_custom_properties_),
      extreme_parsed_styles_(element.extreme_parsed_styles_),
      inherited_styles_(element.inherited_styles_),
      reset_inherited_ids_(element.reset_inherited_ids_),
      custom_properties_(element.custom_properties_),
      updated_attr_map_(element.updated_attr_map_),
      builtin_attr_map_(element.builtin_attr_map_),
      reset_attr_vec_(element.reset_attr_vec_),
      modifier_attribute_names_(element.modifier_attribute_names_),
      layout_modifiers_(element.layout_modifiers_),
      part_id_(element.part_id_),
      is_compose_layout_(element.is_compose_layout_) {
  if (element.custom_layout_functions_ &&
      !element.custom_layout_functions_->context) {
    custom_layout_functions_ =
        std::make_unique<starlight::CustomLayoutFunctions>(
            *element.custom_layout_functions_);
    MarkDirty(kDirtyCustomLayout);
  }
  if (element.base_css_style() != nullptr) {
    base_css_style_ = std::make_unique<starlight::ComputedCSSStyle>(
        *(element.base_css_style()));
  }
  platform_css_style_ = std::make_unique<starlight::ComputedCSSStyle>(
      *(element.computed_css_style()));
  element_entry_name_ = element.element_entry_name_;
  SetAttributeHolder(
      fml::MakeRefCounted<AttributeHolder>(*element.data_model()));
  data_model_->SetCSSVariableBundle(*element.data_model());

  if (clone_resolved_props) {
    parsed_styles_map_ = element.parsed_styles_map_;
    updated_inherited_styles_ = element.updated_inherited_styles_;
    layout_styles_ = element.layout_styles_;
    // clone_resolved_props only carries committed resolved state. The dynamic
    // source object is treated as a mutation carrier and will be rebuilt lazily
    // from parsed_dynamic_styles_map_ when a post-clone incremental update
    // happens.
    parsed_dynamic_styles_map_ = element.parsed_dynamic_styles_map_;

    // FIXME(wujintian): The prop bundle stores the style of incremental
    // updates. If the element flush props has been executed multiple times
    // before cloning the element, then this prop bundle cannot represent all
    // the stock styles since the element was created.
    if (element.pre_prop_bundle_) {
      prop_bundle_ = element.pre_prop_bundle_->ShallowCopy();
    } else if (element.prop_bundle_) {
      prop_bundle_ = element.prop_bundle_->ShallowCopy();
    }
  }

  if (element.GetStyleScopeHost()) {
    // A clone starts detached, outside the source's shadow tree. Do not carry
    // its borrowed invalidation sets or its cached shadow declarations.
    InvalidateStyleSheet(nullptr);
  }

  if (element.config().IsTable() && element.config().GetLength() > 0) {
    config_ = lepus::Value::ShallowCopy(element.config()).Table();
  }
}

void Element::AttachToElementManagerInner(
    ElementManager* manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager,
    bool keep_element_id) {
  element_manager_ = manager;
  arch_type_ = manager->GetEnableFiberArch() ? FiberArch : RadonArch;
  if (style_manager) {
    style_manager->SetEnableCSSLazyImport(
        element_manager_->GetEnableCSSLazyImport());
  }
  config_flatten_ = manager->GetPageFlatten();
  catalyzer_ = manager->catalyzer();

  if (keep_element_id) {
    manager->ReuseElementID(id_);
  } else {
    id_ = manager->GenerateElementID();
  }
  manager->node_manager()->Record(id_, this);

  arch_type_ = manager->GetEnableFiberArch() ? FiberArch : RadonArch;
  if (!has_explicit_new_animator_attr_) {
    enable_new_animator_ = IsFiberArch()
                               ? manager->GetEnableNewAnimatorForFiber()
                               : manager->GetEnableNewAnimatorForRadon();
  }

  if (IsRadonArch()) {
    enable_extended_layout_only_opt_ =
        manager->GetEnableExtendedLayoutOnlyOpt();
    enable_component_layout_only_ = manager->GetEnableComponentLayoutOnly();
  }

  if (EnableFragmentLayerRender()) {
    element_container_ = std::make_unique<Fragment>(this);
  } else {
    element_container_ = std::make_unique<ElementContainer>(this);
  }
}

void Element::PushStyleToBundle() {
  if (EnableFragmentLayerRender() && computed_css_style()) {
    // Custom shadow nodes still flush styles to PropBundle below, clearing
    // the dirty bits. Copy CSS hit-test state to the event bundle first.
    auto* style = computed_css_style();
    if (auto* fragment = fragment_impl()) {
      fragment->CaptureClipPathStyleChange();
      if (style->HasResetProperty(kPropertyIDPointerEvents)) {
        fragment->SetEventProp(PlatformEventPropName::kPointerEvents,
                               lepus::Value());
      } else if (style->HasChangedProperty(kPropertyIDPointerEvents)) {
        fragment->SetEventProp(
            PlatformEventPropName::kPointerEvents,
            lepus::Value(static_cast<int32_t>(style->GetPointerEvents())));
      }
    }
  }
  if (EnableFragmentLayerRender() && !IsShadowNodeCustom()) {
    // TODO(renzhongyue): After EnableFragmentLayerRender(), style changes do
    // not need to be written to the PropBundle. computed_css_style() remains
    // dirty, and the Fragment determines whether to repaint based on whether
    // computed_css_style() is dirty.
    return;
  }

  if (computed_css_style() && computed_css_style()->IsDirty()) {
    PreparePropBundleIfNeed();
    PropBundleStyleWriter::PushStyleToBundle(prop_bundle_.get(),
                                             computed_css_style());
  }
}

std::vector<float> Element::ScrollBy(float width, float height) {
  return catalyzer_->ScrollBy(impl_id(), width, height);
}

// Sets the state of a gesture detector for the Element.
// Parameters:
//   gesture_id: The ID of the gesture to set the state for.
//   state: The state to set for the gesture  (state: 1 - active, 2 - fail, 3 -
//   end)
void Element::SetGestureDetectorState(int32_t gesture_id, int32_t state) {
  catalyzer_->SetGestureDetectorState(impl_id(), gesture_id, state);
}

void Element::ConsumeGesture(int32_t gesture_id, const lepus::Value& params) {
  catalyzer_->ConsumeGesture(impl_id(), gesture_id,
                             pub::ValueImplLepus(params));
}

// Returns the GestureMap associated with the Element, if available.
// If the data model is available, it returns the map of gesture detectors.
// If the data model is not available, it returns an empty GestureMap.
// Returns:
//   Reference to the GestureMap associated with the Element.
const GestureMap& Element::gesture_map() {
  if (data_model()) {
    return data_model()->gesture_detectors();
  }
  return AttributeHolder::DefaultEmptyGestureMap();
}

// Sets a GestureDetector for the Element.
// This prepares the property bundle and sets the GestureDetector.
// Parameters:
//   key: The identifier for the GestureDetector.
//   detector: Pointer to the GestureDetector to set.
void Element::SetGestureDetector(const uint32_t key,
                                 GestureDetectorImpl* detector) {
  // Prepare the property bundle if needed before setting the GestureDetector.
  PreparePropBundleIfNeed();
  prop_bundle_->SetGestureDetector(*detector);
}

std::vector<float> Element::GetRectToLynxView() {
  return catalyzer_->GetRectToLynxView(this);
}

std::vector<float> Element::GetRectToScreen() {
  return catalyzer_->GetRectToScreen(this);
}

void Element::set_will_destroy(bool destroy) {
  will_destroy_ = destroy;
  if (destroy && data_model_ && element_manager_ &&
      element_manager_->FixListCallbackLeakFlag()) {
    data_model_->Destroy();
  }
}

void Element::Invoke(
    const std::string& method, const pub::Value& params,
    const std::function<void(int32_t code, const pub::Value& data)>& callback) {
  return catalyzer_->Invoke(impl_id(), method, params, callback);
}

void Element::AppendPendingInvokeTask(base::closure task) {
  if (!task) {
    return;
  }
  pending_invoke_tasks_.emplace_back(std::move(task));
  MarkDirty(kDirtyInvoke);
}

void Element::EnqueueInvoke(
    const std::string& method, const pub::Value& params,
    const std::function<void(int32_t code, const pub::Value& data)>& callback) {
  return catalyzer_->EnqueueInvoke(impl_id(), method, params, callback);
}

void Element::FlushPendingInvokeTasks() {
  if (!(dirty_ & kDirtyInvoke)) {
    return;
  }
  for (auto& task : pending_invoke_tasks_) {
    task();
  }
  pending_invoke_tasks_.clear();
  dirty_ &= ~kDirtyInvoke;
  element_container_->FlushImmediately();
}

const EventMap& Element::event_map() const {
  if (data_model()) {
    return data_model()->static_events();
  }
  static base::NoDestructor<EventMap> kEmptyEventMap;
  return *kEmptyEventMap;
}

const EventMap& Element::lepus_event_map() {
  if (data_model()) {
    return data_model()->lepus_events();
  }
  static base::NoDestructor<EventMap> kEmptyLepusEventMap;
  return *kEmptyLepusEventMap;
}

const EventMap& Element::global_bind_event_map() {
  if (data_model()) {
    return data_model()->global_bind_events();
  }
  static base::NoDestructor<EventMap> kEmptyGlobalBindEventMap;
  return *kEmptyGlobalBindEventMap.get();
}

void Element::UpdateLayout(float left, float top, float width, float height,
                           const std::array<float, 4>& paddings,
                           const std::array<float, 4>& margins,
                           const std::array<float, 4>& borders,
                           const std::array<float, 4>* sticky_positions,
                           float max_height, bool display_none) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_UPDATE_LAYOUT);
  // TODO: only leaf node need to update border padding
  frame_changed_ = true;
  top_ = top;
  left_ = left;
  width_ = width;
  height_ = height;
  paddings_ = paddings;
  margins_ = margins;
  borders_ = borders;
  display_none_ = display_none;
  UpdateStickyPosition(sticky_positions);
  MarkSubtreeNeedUpdate();
  NotifyElementSizeUpdated();
  SendSizeChangeEvent();
}

void Element::UpdateLayout(float left, float top) {
  top_ = top;
  left_ = left;
}

void Element::UpdateStickyPosition(
    const std::array<float, 4>* sticky_positions) {
  if (sticky_positions != nullptr) {
    for (size_t i = 0; i < sticky_positions->size(); ++i) {
      (*sticky_positions_)[i] = (*sticky_positions)[i];
    }
  } else if (element_manager()->GetEnableNewSticky()) {
    sticky_positions_.reset();
  }
}

bool Element::ConsumeTransitionStylesInAdvance(const StyleMap& styles,
                                               bool force_reset) {
  bool has_transition_prop = false;
  for (unsigned int id =
           static_cast<unsigned int>(CSSPropertyID::kPropertyIDTransition);
       id <= static_cast<unsigned int>(
                 CSSPropertyID::kPropertyIDTransitionTimingFunction);
       ++id) {
    auto style = styles.find(static_cast<CSSPropertyID>(id));
    if (style == styles.end()) {
      continue;
    }
    has_transition_prop = true;
    if (force_reset) {
      ResetTransitionStylesInAdvanceInternal(style->first);
    } else {
      ConsumeTransitionStylesInAdvanceInternal(style->first, style->second);
    }
  }
  SetDataToNativeTransitionAnimator();
  return has_transition_prop;
}

void Element::SetStyleInternal(CSSPropertyID css_id,
                               const tasm::CSSValue& value) {
  const bool was_fixed = is_fixed_;
  TRACE_EVENT(
      LYNX_TRACE_CATEGORY, ELEMENT_SET_STYLE_INTERNAL,
      [css_id](lynx::perfetto::EventContext ctx) {
        auto* css_info = ctx.event()->add_debug_annotations();
        css_info->set_name("PropertyName");
        css_info->set_string_value(CSSProperty::GetPropertyNameCStr(css_id));
      });
  CheckDynamicUnit(css_id, value, false);
  // font-size has be handled, just ignore it.
  if (css_id == kPropertyIDFontSize) {
    return;
  }

  // check layout only related styles
  bool is_layout_only = LayoutProperty::IsLayoutOnly(css_id);

  bool need_layout = is_layout_only || LayoutProperty::IsLayoutWanted(css_id);
  if (need_layout) {
    // Check fixed&sticky before layout only
    CheckFixedSticky(css_id, value);

    UpdateLayoutNodeStyle(css_id, value);

    if (element_manager_->GetEnableDumpElementTree()) {
      (*layout_styles_)[css_id] = value;
    }
  }

  if (is_layout_only) {
    if (EnableLayoutInElementMode() &&
        computed_css_style()->SetValue(css_id, value)) {
      RequestLayout();
    }
    element_container()->InvalidateForRedraw();
    if (css_id == kPropertyIDPosition && was_fixed != is_fixed_) {
      UpdateFixedNodeSet();
    }
    if (!is_applying_animation_style_ && css_keyframe_manager_ != nullptr) {
      css_keyframe_manager_->UpdateUnderlyingValue(css_id, value);
    }
    return;
  }

  if (IsSubtreeProperty(css_id)) {
    element_container()->InvalidateForSubtreeProperty();
  } else {
    element_container()->InvalidateForRedraw();
  }
  // resolve style and push to prop_bundle
  ResolveStyleValue(css_id, value);

  // overflow is special: if overflow is visible can be treated as layout only
  // prop!
  if (css_id == kPropertyIDOverflow || css_id == kPropertyIDOverflowX ||
      css_id == kPropertyIDOverflowY) {
    // take care: overflow:visible is allowed to be layout only
    if (!computed_css_style()->IsOverflowXY()) {
      has_layout_only_props_ = false;
    }
  } else {
    // if the style is not layout only, it shall be resolved to prop_bundle
    // such style is not layout only
    if (!enable_extended_layout_only_opt_ ||
        !IsExtendedLayoutOnlyProps(css_id)) {
      // currently, "text-align,direction" shall not make the layout only
      // optimization invalid!
      has_layout_only_props_ = false;
    }

    // do special check for transition, keyframe, z-index,etc.
    if (!(CheckTransitionProps(css_id) || CheckKeyframeProps(css_id))) {
      // Check flatten-related CSS props eagerly in C++.
      // This is shared by current platform-rendering flatten logic, and is
      // cheaper than deferring the same decision to platform-specific code.
      CheckHasNonFlattenCSSProps(css_id);
    }
  }
  if (css_id == kPropertyIDPosition && was_fixed != is_fixed_) {
    UpdateFixedNodeSet();
  }
  if (!is_applying_animation_style_ && css_keyframe_manager_ != nullptr) {
    css_keyframe_manager_->UpdateUnderlyingValue(css_id, value);
  }
}

bool Element::ResolveStyleValue(CSSPropertyID id, const tasm::CSSValue& value) {
  bool resolve_success = false;
  if (IsInheritable(id)) {
    computed_css_style()->SetResolvedValue(id, value);
  }
  if (computed_css_style()->SetValue(id, value)) {
    // The properties of transition and keyframe no need to be pushed to bundle
    // separately here. Those properties will be pushed to bundle together
    // later.
    CheckTransitionProps(id);
    CheckKeyframeProps(id);
    resolve_success = true;
  }

  if (EnableLayoutInElementMode()) {
    if (LayoutProperty::IsLayoutWanted(id)) {
      MarkLayoutDirtyLite();
    }
  }

  return resolve_success;
}

bool Element::HasUIPrimitive() const {
  return element_container()->HasUIPrimitive();
}

void Element::CheckHasInlineContainer(Element* parent) {
  EnsureLayoutBundle();
  allow_layoutnode_inline_ = parent->IsShadowNodeCustom();
}

bool Element::EnableLayoutInElementMode() const {
  return element_manager() && element_manager()->IsLayoutInElementModeOn();
}

void Element::EnsureLayoutBundle() {
  if (EnableLayoutInElementMode()) {
    return;
  }

  if (layout_bundle_ == nullptr) {
    layout_bundle_ = std::make_unique<LayoutBundle>();
  }
}

void Element::InitLayoutBundle() {
  if (EnableLayoutInElementMode()) {
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->tag = tag_;
  layout_bundle_->is_create_bundle = true;
}

void Element::UpdateTagToLayoutBundle() {
  if (EnableLayoutInElementMode()) {
    return;
  }

  EnsureLayoutBundle();
  layout_bundle_->tag = tag_;
}

bool Element::UsingTextService() const {
  return element_manager() && element_manager()->IsUsingTextService();
}

bool Element::EnableFragmentLayerRender() const {
  return element_manager() && element_manager()->IsFragmentLayerRenderModeOn();
}

void Element::ResetStyleInternal(CSSPropertyID css_id) {
  // Since the previous element styles cannot be accessed in element, we
  // need to record some necessary styles which New Animator transition needs.
  // TODO(wujintian): We only need to record layout-only properties, while other
  // properties can be accessed through ComputedCSSStyle.

  WillResetCSSValue(css_id);

  if (!ResetCSSValue(css_id)) {
    return;
  }

  if (IsSubtreeProperty(css_id)) {
    element_container()->InvalidateForSubtreeProperty();
  } else {
    element_container()->InvalidateForRedraw();
  }
}

bool Element::ResetCSSValue(CSSPropertyID css_id) {
  const bool was_fixed = is_fixed_;
  CheckDynamicUnit(css_id, CSSValue(), true);

  if (css_id == kPropertyIDFontSize) {
    // font-size has been reset to default value in WillResetCSSValue
    return false;
  }

  bool is_layout_only = LayoutProperty::IsLayoutOnly(css_id);
  bool need_layout = is_layout_only || LayoutProperty::IsLayoutWanted(css_id);
  bool processed = false;
  if (need_layout) {
    ResetLayoutNodeStyle(css_id);
    if (element_manager_->GetEnableDumpElementTree()) {
      if (layout_styles_.has_value()) {
        layout_styles_->erase(css_id);
      }
    }
    if (is_layout_only && EnableLayoutInElementMode() &&
        computed_css_style()->ResetValue(css_id)) {
      RequestLayout();
      processed = true;
    }
  }
  if (css_id == kPropertyIDPosition) {
    if (is_fixed_) {
      fixed_changed_ = true;
    }
    is_sticky_ = is_fixed_ = false;
  }
  if (is_layout_only) {
    if (css_id == kPropertyIDPosition && was_fixed != is_fixed_) {
      UpdateFixedNodeSet();
    }
    if (!is_applying_animation_style_ && css_keyframe_manager_ != nullptr) {
      css_keyframe_manager_->UpdateUnderlyingValueFromComputedStyle(
          css_id, *computed_css_style());
    }
    return processed;
  }
  has_layout_only_props_ = false;
  processed = computed_css_style()->ResetValue(css_id);

  // The properties of transition and keyframe no need to be pushed to bundle
  // separately here. Those properties will be pushed to bundle together
  // later.
  CheckTransitionProps(css_id);
  CheckKeyframeProps(css_id);

  if (css_id == kPropertyIDPosition && was_fixed != is_fixed_) {
    UpdateFixedNodeSet();
  }
  if (!is_applying_animation_style_ && css_keyframe_manager_ != nullptr) {
    css_keyframe_manager_->UpdateUnderlyingValueFromComputedStyle(
        css_id, *computed_css_style());
  }
  return processed;
}

// If the new animator is activated and this element has been created before,
// we need to reset the transition styles in advance. Additionally, the
// transition manager should verify each property to decide whether to
// intercept the reset. Therefore, we break down the operations related to the
// transition reset process into three steps:
// 1. We check whether we need to reset transition styles in advance.
// 2. If these styles have been reset beforehand, we can skip the transition
// styles in the later steps.
// 3. We review each property to determine whether the reset should be
// intercepted.
void Element::ResetStyle(const base::Vector<CSSPropertyID>& css_names) {
  if (css_names.empty()) {
    return;
  }

  bool should_consume_trans_styles_in_advance =
      ShouldConsumeTransitionStylesInAdvance();
  // #1. Check whether we need to reset transition styles in advance.
  if (should_consume_trans_styles_in_advance) {
    ResetTransitionStylesInAdvance(css_names);
  }

  for (auto& css_id : css_names) {
    // TODO: zhixuan
    if (css_id == kPropertyIDFontSize) {
      element_manager()->SetNeedsLayout();
      continue;
    } else if (css_id == kPropertyIDPosition) {
      is_fixed_ = false;
      // #2. If these transition styles have been reset beforehand, skip them
      // here.
    } else if (should_consume_trans_styles_in_advance &&
               CSSProperty::IsTransitionProps(css_id)) {
      continue;
    }
    // #3. Review each property to determine whether the reset should be
    // intercepted.
    if (ShouldUseLegacyTransitionInterception() && css_transition_manager_ &&
        css_transition_manager_->ConsumeCSSProperty(css_id, CSSValue())) {
      continue;
    }
    // Since the previous element styles cannot be accessed in element, we
    // need to record some necessary styles which New Animator transition needs,
    // and it needs to be saved before rtl converted logic.
    ResetElementPreviousStyle(css_id);
    if (element_manager() && (LayoutProperty::IsLayoutOnly(css_id) ||
                              LayoutProperty::IsLayoutWanted(css_id))) {
      element_manager()->SetNeedsLayout();
    }
    ResetStyleInternal(DynamicCSSStylesManager::ResolveDirectionAwarePropertyID(
        css_id, computed_css_style()->GetDirection()));
  }
}

bool Element::ResetTransitionStylesInAdvance(
    const base::Vector<CSSPropertyID>& css_names) {
  bool has_transition_prop = false;
  for (auto& css_id : css_names) {
    if (CSSProperty::IsTransitionProps(css_id)) {
      ResetTransitionStylesInAdvanceInternal(css_id);
      has_transition_prop = true;
    }
  }
  SetDataToNativeTransitionAnimator();
  return has_transition_prop;
}

void Element::ResetAttribute(const base::String& key) {
  CheckGlobalBindTarget(key);
  CheckNewAnimatorAttr(key, lepus::Value());
  has_layout_only_props_ = false;

  PreparePropBundleIfNeed();
  prop_bundle_->SetNullProps(key.c_str());

  if (EnableFragmentLayerRender()) {
    if (auto name = PlatformEventPropNameFromString(key.str());
        name != PlatformEventPropName::kUnknown) {
      if (auto fragment = fragment_impl()) {
        if (name == PlatformEventPropName::kMinimumTouchTargetSize ||
            name == PlatformEventPropName::kEventThrough ||
            name == PlatformEventPropName::kConsumeSlideEvent ||
            name == PlatformEventPropName::kIgnoreFocus ||
            name == PlatformEventPropName::kHitSlop ||
            name == PlatformEventPropName::kEventsPassThrough ||
            name == PlatformEventPropName::kEnableTouchPseudoPropagation ||
            name == PlatformEventPropName::kEventThroughActiveRegions) {
          fragment->SetEventProp(name, lepus::Value());
        } else {
          fragment->SetEventProp(name, lepus::Value(0));
        }
      }
    }
  }
}

void Element::WillConsumeAttribute(const base::String& key,
                                   const lepus::Value& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_CONSUME_ATTRIBUTE);

  // Flatten realted.
  // TODO(songshourui.null): Currently, the Flatten information is only consumed
  // by Android native rendering. Theoretically, this logic could be executed
  // only on Android native rendering. However, for the sake of unit testing, we
  // are not optimizing it for now. In the long term, it should be executed as
  // needed.
  CheckFlattenRelatedProp(key, value);

  // Styling related.
  CheckHasPlaceholder(key, value);
  CheckHasTextSelection(key, value);

  // Event related.
  CheckTriggerGlobalEvent(key, value);
  CheckGlobalBindTarget(key, value);

  // Animation related.
  CheckNewAnimatorAttr(key, value);

  // Timing related.
  CheckTimingAttribute(key, value);
}

void Element::MarkStyleDirty(bool recursive) {
  MarkDirty(kDirtyStyle);
  if (recursive) {
    for (const auto& child : scoped_children_) {
      child->MarkStyleDirty(recursive);
    }
  }
}

void Element::MarkSelectorStyleDirty(bool recursive) {
  MarkStyleDirty();
  if (recursive && !HasShadowRoot()) {
    ForEachStyleScopeDescendant(
        [](Element* child) { child->MarkStyleDirty(); });
  }
}

bool Element::InvalidateHostRules(const css::RuleSet::HostMutation& changed) {
  auto* fragment = shadow_root_ ? shadow_root_->Fragment() : nullptr;
  if (!fragment ||
      !(fragment->GetFeatureFlags() & css::RuleSet::kHasHostDependentRules)) {
    return false;
  }
  struct Context {
    const css::RuleSet::HostMutation& changed;
    css::DescendantInvalidationSet targets;
  } ctx{changed, {}};
  fragment->ForEachRuleSet(
      [](css::RuleSet* rules, void* data) {
        auto& ctx = *static_cast<Context*>(data);
        rules->CollectHostInvalidation(ctx.changed, ctx.targets);
      },
      &ctx);

  bool invalidated = ctx.targets.InvalidatesSelf();
  if (invalidated) InvalidateMatchedStyle();
  if (ctx.targets.WholeSubtreeInvalid() || !ctx.targets.IsEmpty()) {
    ForEachStyleScopeDescendant([&](Element* child) {
      if (child->data_model() &&
          ctx.targets.InvalidatesElement(*child->data_model())) {
        child->InvalidateMatchedStyle();
        invalidated = true;
      }
    });
  }
  return invalidated;
}

ClassList Element::ReleaseClasses() {
  const auto& current_classes = classes();
  if (!current_classes.empty()) {
    InvalidateHostRules(css::RuleSet::HostMutation(current_classes));
  }
  return data_model_->ReleaseClasses();
}

// TODO(wujintian) : Perhaps we can provide an rvalue version of the API to
// achieve better performance. However, this would result in the need to
// maintain two versions of the code: one for lvalues and one for rvalues.
void Element::SetClass(const base::String& clazz) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_CLASS);
  data_model_->SetClass(clazz);
  InvalidateHostRules({css::RuleSet::HostMutation::kClass, &clazz});
  MarkSelectorStyleDirty(NeedForceClassChangeTransmit());
}

void Element::SetClasses(ClassList&& classes) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_CLASSES);
  InvalidateHostRules({data_model_->classes(), classes});
  data_model_->SetClasses(std::move(classes));
  MarkSelectorStyleDirty(NeedForceClassChangeTransmit());

  // clear ssr parsed style
  if (has_extreme_parsed_styles_) {
    extreme_parsed_styles_.reset();
    has_extreme_parsed_styles_ = false;
  }
}

void Element::RemoveAllClass() {
  const auto& current_classes = classes();
  if (!current_classes.empty()) {
    InvalidateHostRules(css::RuleSet::HostMutation(current_classes));
  }
  data_model_->RemoveAllClass();
  MarkSelectorStyleDirty(NeedForceClassChangeTransmit());
}

void Element::SetAttribute(const base::String& key, const lepus::Value& value,
                           bool need_update_data_model) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_ATTRIBUTE);
  CheckClassChangeTransmitAttribute(key, value);

  if (!value.IsEmpty()) {
    // ConsumeAllAttributes applies updates before resets. Drop any pending
    // reset for this key so that the latest attribute update wins.
    if (reset_attr_vec_.has_value()) {
      auto& reset_attributes = *reset_attr_vec_;
      reset_attributes.erase(
          std::remove(reset_attributes.begin(), reset_attributes.end(), key),
          reset_attributes.end());
    }
    updated_attr_map_[key] = value;
    // In the RadonNode-driven Fiber architecture, the attribute
    // used for diffing is already stored in the data_model,
    //  so there is no need to update this attribute in the data_model again.
    if (need_update_data_model) {
      data_model_->SetStaticAttribute(key, value);
    }
  } else {
    reset_attr_vec_->emplace_back(key);
    if (need_update_data_model) {
      data_model_->RemoveAttribute(key);
    }
  }
  MarkDirty(kDirtyAttr);
}

void Element::SetModifierAttribute(const base::String& key,
                                   const lepus::Value& value) {
  SetAttribute(key, value);
  modifier_attribute_names_->insert(key);
}

void Element::RemoveAllModifierAttributes() {
  if (!modifier_attribute_names_.has_value()) {
    return;
  }
  for (const auto& key : *modifier_attribute_names_) {
    SetAttribute(key, lepus::Value());
  }
  modifier_attribute_names_.reset();
}

void Element::SetBuiltinAttribute(ElementBuiltInAttributeEnum key,
                                  const lepus::Value& value) {
  bool key_is_legal = true;
  switch (key) {
    case ElementBuiltInAttributeEnum::NODE_INDEX:
      node_index_ = static_cast<uint32_t>(value.Number());
      break;
    case ElementBuiltInAttributeEnum::CSS_ID:
      css_id_ = static_cast<int32_t>(value.Number());
      break;
    case ElementBuiltInAttributeEnum::DIRTY_ID:
      MarkPartElement(value.String());
      break;
    case ElementBuiltInAttributeEnum::CONFIG:
      if (value.IsTable() || value.IsJSTable()) {
        // Native containers can still contain values owned by the JS runtime.
        config_ = value.ToLepusValue().Table();
      } else {
        DCHECK(false);
      }
      break;
    case ElementBuiltInAttributeEnum::IS_TEMPLATE_PART:
      if (value.Bool()) {
        MarkTemplateElement();
      }
      break;
    default:
      key_is_legal = false;
      break;
  }
  if (key_is_legal) {
    builtin_attr_map_->try_emplace(static_cast<uint32_t>(key), value);
  }
}

void Element::SetIdSelector(const base::String& idSelector) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_ID_SELECTOR);
  const auto& old_id = data_model_->idSelector();
  if (idSelector != old_id) {
    InvalidateHostRules(
        {css::RuleSet::HostMutation::kId, &idSelector, &old_id});
  }
  if (element_manager() && element_manager()->GetEnableStandardCSSSelector()) {
    can_bind_initial_style_scope_ = false;
    if (element_manager()->CSSFragmentParsingOnTASMWorkerMTSRender()) {
      element_manager()->GetTasmWorkerTaskRunner()->PostTask(
          [this, old_id = data_model_->idSelector().str(),
           new_id = idSelector.str()]() {
            CheckHasInvalidationForId(old_id, new_id);
          });
    } else {
      CheckHasInvalidationForId(data_model_->idSelector().str(),
                                idSelector.str());
    }
  }

  updated_attr_map_[BASE_STATIC_STRING(AttributeHolder::kIdSelectorAttrName)]
      .SetString(idSelector);
  data_model_->SetIdSelector(idSelector);
  if (element_manager() && element_manager()->EnableSimpleStyle()) {
    MarkDirty(kDirtyAttr);
  } else {
    MarkDirty(kDirtyStyle | kDirtyAttr);
  }
}

void Element::SetDataSet(const tasm::DataMap& data) {
  PreparePropBundleIfNeed();
  lepus::Value datas_val(lepus::Dictionary::Create());
  for (const auto& pair : data) {
    datas_val.SetProperty(pair.first, pair.second);
  }
  prop_bundle_->SetProps("dataset", pub::ValueImplLepus(datas_val));
}

void Element::AddDataset(const base::String& key, const lepus::Value& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_ADD_DATA_SET);

  data_model_->SetDataSet(key, value);
  MarkDirty(kDirtyDataset);
}

void Element::RemoveDataset(const base::String& key) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_DATA_SET);

  if (data_model_->RemoveDataSet(key)) {
    MarkDirty(kDirtyDataset);
  }
}

void Element::SetDataset(const lepus::Value& data_set) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_DATA_SET);

  data_model_->SetDataSet(data_set);
  MarkDirty(kDirtyDataset);
}

void Element::SetJSEventHandler(const base::String& name,
                                const base::String& type,
                                const base::String& callback) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_JS_EVENT_HANDLER);

  data_model_->SetStaticEvent(type, name, callback);
  OnEventHandlersChanged(name);
  MarkDirty(kDirtyEvent);
}

void Element::SetLepusEventHandler(const base::String& name,
                                   const base::String& type,
                                   const lepus::Value& script,
                                   const lepus::Value& callback) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_LEPUS_EVENT_HANDLER);

  data_model_->SetLepusEvent(type, name, script, callback);
  OnEventHandlersChanged(name);
  MarkDirty(kDirtyEvent);
}

void Element::SetWorkletEventHandler(const base::String& name,
                                     const base::String& type,
                                     const lepus::Value& worklet_info,
                                     runtime::MTSRuntime* ctx) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_WORKLET_EVENT_HANDLER);

  data_model_->SetWorkletEvent(type, name, worklet_info, ctx);
  OnEventHandlersChanged(name);
  MarkDirty(kDirtyEvent);
}

void Element::SetWorkletEventHandler(const base::String& name,
                                     const base::String& type,
                                     const lepus::Value& worklet_info,
                                     const std::string& context_name) {
  auto* context = element_manager_ == nullptr
                      ? nullptr
                      : element_manager_->GetEntryRuntime(context_name);
  SetWorkletEventHandler(name, type, worklet_info, context);
}

event::DispatchEventResult Element::DispatchMessageEvent(
    fml::RefPtr<runtime::MessageEvent> event) {
  auto* delegate = element_manager_ == nullptr
                       ? nullptr
                       : element_manager_->element_manager_delegate();
  if (delegate == nullptr) {
    return {event::EventCancelType::kNotCanceled, false};
  }
  return delegate->DispatchMessageEvent(std::move(event));
}

void Element::RemoveEvent(const base::String& name, const base::String& type) {
  data_model_->RemoveEvent(name, type);
  OnEventHandlersChanged(name);
  MarkDirty(kDirtyEvent);
}

void Element::RemoveAllEvents() {
  data_model_->RemoveAllEvents();
  OnEventHandlersChanged(base::String());
  MarkDirty(kDirtyEvent);
}

void Element::AddConfig(const base::String& key, const lepus::Value& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_ADD_CONFIG);
  if (config_ == nullptr) {
    config_ = lepus::Dictionary::Create();
  } else if (config_->IsConst()) {
    config_ = lepus::Value::ShallowCopy(lepus::Value(config_)).Table();
  }
  config_->SetValue(key, value);
}

void Element::SetConfig(const lepus::Value& config) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_SET_CONFIG);

  // To improve performance, ensure that the isObject check is performed before
  // calling SetConfig, and the check and LOGW in SetConfig are no longer
  // performed.
  if (config.IsTable()) {
    config_ = config.Table();
  } else if (config.IsJSTable()) {
    config_ = config.ToLepusValue().Table();
  } else {
    DCHECK(false);
  }
}

const lepus::Value Element::config() const {
  return lepus::Value(
      config_ ? config_
              : fml::RefPtr<lepus::Dictionary>(lepus::Value::DummyTable()));
}

void Element::SetKeyframesByNames(const lepus::Value& names,
                                  const CSSKeyframesTokenMap& keyframes,
                                  bool force_flush) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_SET_KEYFRAMES_BY_NAMES);
  auto lepus_keyframes = ResolveCSSKeyframesByNames(
      names, keyframes, computed_css_style()->GetMeasureContext(),
      element_manager()->GetCSSParserConfigs(), force_flush);
  if (!lepus_keyframes.IsTable() || lepus_keyframes.Table()->size() == 0) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_PUSH_KEYFRAMES_TO_BUNDLE);
  auto bundle = element_manager()->GetPropBundleCreator()->CreatePropBundle();
  bundle->SetProps("keyframes", pub::ValueImplLepus(lepus_keyframes));

  element_container()->SetKeyframes(std::move(bundle));
}

lepus::Value Element::ResolveCSSKeyframesByNames(
    const lepus::Value& names, const tasm::CSSKeyframesTokenMap& frames,
    const tasm::CssMeasureContext& context,
    const tasm::CSSParserConfigs& configs, bool force_flush) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_RESOLVE_KEYFRAMES_BY_NAMES);
  DCHECK(names.IsString() || names.IsArray());
  auto dict = lepus::Dictionary::Create();
  ForEachLepusValue(
      names, [&dict, &context, &configs, &frames, this, &force_flush](
                 const lepus::Value& key, const lepus::Value& val) {
        if (val.IsString()) {
          auto val_str = val.String();
          auto keyframes_token_iter = frames.find(val_str);
          if (keyframes_token_iter != frames.end() &&
              keyframes_token_iter->second) {
            auto unique_id = "__lynx_unique_" + std::to_string(GetCSSID()) +
                             "_" + val_str.str();
            if (!element_manager()->CheckResolvedKeyframes(unique_id) ||
                force_flush) {
              dict->SetValue(
                  val_str,
                  starlight::CSSStyleUtils::ResolveCSSKeyframesToken(
                      keyframes_token_iter->second.get(), context, configs));
              element_manager()->SetResolvedKeyframes(unique_id);
            }
          }
        }
      });
  return lepus::Value(std::move(dict));
}

void Element::SetFontFaces(const CSSFontFaceRuleMap& fontFaces) {
  element_manager_->SetFontFaces(fontFaces);
}

void Element::SetProp(const char* key, const lepus::Value& value) {
  PreparePropBundleIfNeed();
  prop_bundle_->SetProps(key, pub::ValueImplLepus(value));
}

// TODO: just so easy?
void Element::SetEventHandler(const base::String& name, EventHandler* handler) {
  PreparePropBundleIfNeed();
  has_layout_only_props_ = false;
  if (handler->name().IsEquals("attach") ||
      handler->name().IsEquals("detach")) {
    has_event_listener_ = true;
  }
  if (EnableFragmentLayerRender()) {
    if (auto fragment = fragment_impl();
        fragment && !handler->IsGlobalBindEvent()) {
      auto event_name = PlatformEventNameFromString(name.str());
      if (event_name != PlatformEventName::kUnknown) {
        fragment->AddEventName(event_name);
      }
      if (event_name == PlatformEventName::kPositionChange) {
        // The native observer owns this event; keep platform observers unbound.
        return;
      }
    }
  }
  prop_bundle_->SetEventHandler(handler->ToPubLepusValue());
}

void Element::ResetEventHandlers() {
  if (prop_bundle_ != nullptr) {
    prop_bundle_->ResetEventHandler();
  }
  if (EnableFragmentLayerRender()) {
    if (auto* fragment = fragment_impl()) {
      fragment->ClearEventNames();
    }
  }
  has_event_listener_ = false;
}

void Element::ResetGestureDetectors() {
  if (prop_bundle_ != nullptr) {
    prop_bundle_->ResetGestureDetector();
  }
}

ElementContainer* Element::element_container_impl() {
  return static_cast<ElementContainer*>(element_container());
}
Fragment* Element::fragment_impl() {
  return static_cast<Fragment*>(element_container());
}

void Element::CreateElementContainer(bool platform_is_flatten) {
  element_container()->CreatePaintingNode(platform_is_flatten, prop_bundle_);

  element_manager_->IncreaseElementCount();
  if (IsLayoutOnly()) {
    element_manager_->IncreaseLayoutOnlyElementCount();
  }
}

void Element::UpdateElement() {
  if (!IsLayoutOnly()) {
    element_container()->UpdatePaintingNode(TendToFlatten(), prop_bundle_);
  } else if (!CanBeLayoutOnly()) {
    // Is layout only and can not be layout only
    TransitionToNativeView();
  }
  element_container()->StyleChanged();
}

void Element::OnNodeReady() {
  if (element_container() == nullptr) {
    return;
  }
  element_container()->OnNodeReady();
}

void Element::onNodeReload() {
  if (element_container() == nullptr) {
    return;
  }
  element_container()->OnNodeReload();
}

void Element::Animate(const lepus::Value& args,
                      std::shared_ptr<PipelineOptions>& pipeline_option) {
  // animate's args: operation, js_name, keyframes, animation_data.
  if (!args.IsArrayOrJSArray()) {
    LOGE("Element::Animate's para must be array");
    return;
  }
  if (args.GetLength() < 2) {
    LOGE("Element::Animate's para size must >= 2");
    return;
  }
  const auto& op =
      static_cast<runtime::js::JavaScriptElement::AnimationOperation>(
          args.GetProperty(0).Int32());
  StyleMap styles;
  auto& parser_configs = element_manager()->GetCSSParserConfigs();
  const bool track_imperative_animations =
      ShouldTrackImperativeAnimationsForNewPipeline();
  const bool had_pending_keyframe_effect_rebuild =
      needs_keyframe_effect_rebuild_;
  switch (op) {
    case runtime::js::JavaScriptElement::AnimationOperation::START: {
      if (args.GetLength() != 4) {
        LOGE("When start Element::Animate, the para size must be 4");
        return;
      }
      lepus::Value lepus_name;
      base::String animate_name;
      base::String js_name = args.GetProperty(1).String();
      const auto& table = args.GetProperty(3).Table();
      if (!track_imperative_animations &&
          !will_removed_keyframe_name_.empty()) {
        if (enable_new_animator()) {
          if (keyframes_map_.has_value()) {
            keyframes_map_->erase(will_removed_keyframe_name_);
          }
        } else {
          auto remove_name = lepus::Value(will_removed_keyframe_name_);
          auto bundle =
              element_manager()->GetPropBundleCreator()->CreatePropBundle();
          bundle->SetProps("removeKeyframe", pub::ValueImplLepus(remove_name));
          element_container()->SetKeyframes(std::move(bundle));
        }
        will_removed_keyframe_name_ = base::String();
      }
      BASE_STATIC_STRING_DECL(kName, "name");
      auto iter = table->find(kName);
      bool owns_generated_keyframe = iter == table->end();
      if (iter == table->end()) {
        // If the user has not set animation_name, the system-generated
        // autoincrement key animation_name is used, and it is logged and
        // removed when overridden.
        animate_name = js_name;
        if (!track_imperative_animations) {
          will_removed_keyframe_name_ = animate_name;
        }
      } else {
        // If the user has set animation_name, it is used.
        animate_name = iter->second.String();
      }

      starlight::CSSStyleUtils::UpdateCSSKeyframes(
          *keyframes_map_, animate_name, args.GetProperty(2), parser_configs);
      lepus_name = lepus::Value(animate_name);
      if (!enable_new_animator()) {
        // the unique_id may be the same but the keyframes content is different
        // when Animate trigger each time.
        SetKeyframesByNames(lepus_name, *keyframes_map_, true);
      }
      UnitHandler::Process(kPropertyIDAnimationName, lepus_name, styles,
                           parser_configs);
      for (auto& [key, value] : *table) {
        const auto& id = CSSProperty::GetTimingOptionsPropertyID(key);
        if (id == kPropertyEnd) {
          continue;
        }
        if (id == kPropertyIDAnimationIterationCount && value.IsNumber()) {
          if (isinf(value.Number()) == 1) {
            BASE_STATIC_STRING_DECL(kInf, "infinite");
            value = lepus::Value(kInf);
          } else {
            value = lepus::Value(std::to_string(value.Number()));
          }
        }
        UnitHandler::Process(id, value, styles, parser_configs);
      }
      RecordImperativeAnimationStart(ImperativeAnimationSource::kAnimate,
                                     js_name, animate_name,
                                     owns_generated_keyframe, styles);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::PAUSE: {
      BASE_STATIC_STRING_DECL(kPaused, "paused");
      UnitHandler::Process(kPropertyIDAnimationPlayState, lepus::Value(kPaused),
                           styles, parser_configs);
      UpdateImperativeAnimationPlayState(ImperativeAnimationSource::kAnimate,
                                         args.GetProperty(1).String(), styles,
                                         true);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::PLAY: {
      BASE_STATIC_STRING_DECL(kRunning, "running");
      UnitHandler::Process(kPropertyIDAnimationPlayState,
                           lepus::Value(kRunning), styles, parser_configs);
      UpdateImperativeAnimationPlayState(ImperativeAnimationSource::kAnimate,
                                         args.GetProperty(1).String(), styles,
                                         false);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::CANCEL: {
      CancelImperativeAnimation(ImperativeAnimationSource::kAnimate,
                                args.GetProperty(1).String());
      BASE_STATIC_STRING_DECL(kRunning, "running");
      UnitHandler::Process(kPropertyIDAnimationPlayState,
                           lepus::Value(kRunning), styles, parser_configs);
      base::InlineVector<CSSPropertyID, 8> reset_names{
          kPropertyIDAnimationDuration,       kPropertyIDAnimationDelay,
          kPropertyIDAnimationIterationCount, kPropertyIDAnimationFillMode,
          kPropertyIDAnimationTimingFunction, kPropertyIDAnimationDirection,
          kPropertyIDAnimationName,           kPropertyIDAnimationPlayState,
      };
      DCHECK(reset_names.is_static_buffer());
      ResetStyle(reset_names);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::FINISH: {
      FinishImperativeAnimation(ImperativeAnimationSource::kAnimate,
                                args.GetProperty(1).String());
      break;
    }
    default:
      break;
  }
  ConsumeStyle(styles);
  needs_keyframe_effect_rebuild_ =
      had_pending_keyframe_effect_rebuild ||
      op == runtime::js::JavaScriptElement::AnimationOperation::START;
  element_manager_->OnFinishUpdateProps(this, pipeline_option);
}

void Element::AnimateV2(const lepus::Value& args,
                        std::shared_ptr<PipelineOptions>& pipeline_option,
                        bool allow_uikit) {
  // AnimateV2 only work on NewAnimator.
  if (!enable_new_animator()) {
    return;
  }
  // animate's args: operation, js_name, keyframes, animation_data.
  if (!args.IsArrayOrJSArray()) {
    LOGE("Element::Animate's para must be array");
    return;
  }
  if (args.GetLength() < 2) {
    LOGE("Element::Animate's para size must >= 2");
    return;
  }
  const auto& op =
      static_cast<runtime::js::JavaScriptElement::AnimationOperation>(
          args.GetProperty(0).Int32());
  const auto js_name = args.GetProperty(1).String();
  auto control_name = js_name;
  bool controls_uikit = false;
  if (allow_uikit &&
      op != runtime::js::JavaScriptElement::AnimationOperation::START &&
      (!imperative_animation_metadata_ ||
       !imperative_animation_metadata_->ResolveAnimateV2Handle(
           control_name, controls_uikit))) {
    // Finish drops the handle metadata but may leave a forwards fill.
    if (op != runtime::js::JavaScriptElement::AnimationOperation::CANCEL ||
        !imperative_animation_state_.HasAnimateV2Handle(js_name)) {
      return;
    }
  }
  StyleMap styles;
  auto& parser_configs = element_manager()->GetCSSParserConfigs();
  const bool track_imperative_animations =
      ShouldTrackImperativeAnimationsForNewPipeline();
  const bool had_pending_keyframe_effect_rebuild =
      needs_keyframe_effect_rebuild_;
  auto remove_animation = [this](const base::String& name) {
    auto& animations = computed_css_style()->animation_data();
    auto it =
        std::find_if(animations.begin(), animations.end(),
                     [&name](const auto& data) { return data.name == name; });
    if (it != animations.end()) {
      animations.erase(it);
    }
    has_keyframe_props_changed_ = true;
  };
  switch (op) {
    case runtime::js::JavaScriptElement::AnimationOperation::START: {
      if (args.GetLength() != 4 || !args.GetProperty(3).IsTable()) {
        LOGE("When start Element::Animate, the para size must be 4");
        return;
      }
      lepus::Value lepus_name;
      base::String animate_name;
      const auto& table = args.GetProperty(3).Table();
      BASE_STATIC_STRING_DECL(kName, "name");
      auto iter = table->find(kName);
      bool owns_generated_keyframe = iter == table->end();
      if (iter == table->end()) {
        // If the user has not set animation_name, the system-generated
        // autoincrement key animation_name is used, and it is logged and
        // removed when overridden.
        animate_name = js_name;
      } else {
        // If the user has set animation_name, it is used.
        if (!iter->second.IsString()) {
          return;
        }
        animate_name = iter->second.String();
      }

      BASE_STATIC_STRING_DECL(kUIKitOption, "-x-ios-uikit");
      const auto flag = allow_uikit ? table->find(kUIKitOption) : table->end();
      const bool use_uikit =
          flag != table->end() && flag->second.IsBool() && flag->second.Bool();
      BASE_STATIC_STRING_DECL(kBeginFromCurrentState,
                              "-x-ios-begin-from-current-state");
      const auto begin =
          use_uikit ? table->find(kBeginFromCurrentState) : table->end();
      const bool begin_from_current_state = begin != table->end() &&
                                            begin->second.IsBool() &&
                                            begin->second.Bool();
      starlight::CSSStyleUtils::UpdateCSSKeyframes(
          *keyframes_map_, animate_name, args.GetProperty(2), parser_configs);
      lepus_name = lepus::Value(animate_name);
      UnitHandler::Process(kPropertyIDAnimationName, lepus_name, styles,
                           parser_configs);
      for (const auto& [key, input] : *table) {
        const auto& id = CSSProperty::GetTimingOptionsPropertyID(key);
        if (id == kPropertyEnd) {
          continue;
        }
        auto value = input;
        if (id == kPropertyIDAnimationIterationCount && value.IsNumber()) {
          if (isinf(value.Number()) == 1) {
            BASE_STATIC_STRING_DECL(kInf, "infinite");
            value = lepus::Value(kInf);
          } else {
            value = lepus::Value(std::to_string(value.Number()));
          }
        }
        UnitHandler::Process(id, value, styles, parser_configs);
      }
      // A fresh start must not inherit omitted timing options or a pause.
      if (use_uikit ||
          (allow_uikit && ImperativeAnimationUsesUIKit(animate_name))) {
        remove_animation(animate_name);
        if (css_keyframe_manager_) {
          css_keyframe_manager_->RestartUIKitAnimation(animate_name);
        }
      }
      RecordImperativeAnimationStart(
          ImperativeAnimationSource::kAnimateV2, js_name, animate_name,
          owns_generated_keyframe, styles, use_uikit, begin_from_current_state);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::PAUSE: {
      if (args.GetLength() != 2) {
        LOGE("Element::Animate Pause, unexpected param size.");
        return;
      }
      BASE_STATIC_STRING_DECL(kPaused, "paused");
      UnitHandler::Process(kPropertyIDAnimationPlayState, lepus::Value(kPaused),
                           styles, parser_configs);
      UnitHandler::Process(kPropertyIDAnimationName, lepus::Value(control_name),
                           styles, parser_configs);
      UpdateImperativeAnimationPlayState(ImperativeAnimationSource::kAnimateV2,
                                         js_name, styles, true);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::PLAY: {
      if (args.GetLength() != 2) {
        LOGE("Element::Animate Play, unexpected param size.");
        return;
      }
      BASE_STATIC_STRING_DECL(kRunning, "running");
      UnitHandler::Process(kPropertyIDAnimationPlayState,
                           lepus::Value(kRunning), styles, parser_configs);
      UnitHandler::Process(kPropertyIDAnimationName, lepus::Value(control_name),
                           styles, parser_configs);
      UpdateImperativeAnimationPlayState(ImperativeAnimationSource::kAnimateV2,
                                         js_name, styles, false);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::CANCEL: {
      CancelImperativeAnimation(ImperativeAnimationSource::kAnimateV2, js_name);
      if (controls_uikit) {
        remove_animation(control_name);
        break;
      }
      BASE_STATIC_STRING_DECL(kRunning, "running");
      UnitHandler::Process(kPropertyIDAnimationPlayState,
                           lepus::Value(kRunning), styles, parser_configs);
      base::InlineVector<CSSPropertyID, 8> reset_names{
          kPropertyIDAnimationDuration,       kPropertyIDAnimationDelay,
          kPropertyIDAnimationIterationCount, kPropertyIDAnimationFillMode,
          kPropertyIDAnimationTimingFunction, kPropertyIDAnimationDirection,
          kPropertyIDAnimationName,           kPropertyIDAnimationPlayState,
      };
      DCHECK(reset_names.is_static_buffer());
      ResetStyle(reset_names);
      break;
    }
    case runtime::js::JavaScriptElement::AnimationOperation::FINISH: {
      FinishImperativeAnimation(ImperativeAnimationSource::kAnimateV2, js_name);
      break;
    }
    default:
      break;
  }
  if (!styles.empty() &&
      (!track_imperative_animations ||
       styles.find(kPropertyIDAnimationName) != styles.end())) {
    computed_css_style()->AppendAnimatedAnimationValue(styles);
    has_keyframe_props_changed_ = true;
  }
  needs_keyframe_effect_rebuild_ =
      had_pending_keyframe_effect_rebuild ||
      op == runtime::js::JavaScriptElement::AnimationOperation::START;
  element_manager_->OnFinishUpdateProps(this, pipeline_option);
}

void Element::PreparePropBundleIfNeed() {
  if (!prop_bundle_) {
    bool use_map_buffer = element_manager_->GetEnableUseMapBuffer();
    prop_bundle_ = element_manager()->GetPropBundleCreator()->CreatePropBundle(
        use_map_buffer, EnableFragmentLayerRender());
  }
}

fml::RefPtr<PropBundle> Element::GetPropBundleForRecording() {
  auto bundle = element_manager()->GetPropBundleCreator()->CreatePropBundle(
      element_manager_->GetEnableUseMapBuffer(), EnableFragmentLayerRender());
  PushCurrentPropsToBundleForRecording(bundle.get());
  return bundle;
}

void Element::PushCurrentPropsToBundleForRecording(PropBundle* bundle) {
  if (bundle == nullptr) {
    return;
  }

  if (data_model_) {
    for (const auto& [key, value] : data_model_->attributes()) {
      bundle->SetProps(key.c_str(), pub::ValueImplLepus(value));
    }
    for (const auto& [key, value] : updated_attr_map_) {
      bundle->SetProps(key.c_str(), pub::ValueImplLepus(value));
    }

    const auto& dataset = data_model_->dataset();
    if (!dataset.empty()) {
      lepus::Value dataset_val(lepus::Dictionary::Create());
      for (const auto& [key, value] : dataset) {
        dataset_val.SetProperty(key, value);
      }
      bundle->SetProps("dataset", pub::ValueImplLepus(dataset_val));
    }

    auto push_events = [bundle](const EventMap& events) {
      for (const auto& event : events) {
        if (event.second) {
          bundle->SetEventHandler(event.second->ToPubLepusValue());
        }
      }
    };
    push_events(data_model_->static_events());
    push_events(data_model_->lepus_events());
    push_events(data_model_->global_bind_events());

    for (const auto& gesture : data_model_->gesture_detectors()) {
      if (gesture.second) {
        bundle->SetGestureDetector(*gesture.second);
      }
    }
  }

  if (pseudo_elements_.has_value()) {
    for (const auto& pseudo_element : *pseudo_elements_) {
      pseudo_element.second->PushCurrentPropertiesToBundle(bundle);
    }
  }

  if (EnableFragmentLayerRender() && !IsShadowNodeCustom()) {
    return;
  }

  auto* style = computed_css_style();
  if (style == nullptr) {
    return;
  }
  for (const auto& style_prop : style->GetResolvedValues()) {
    const auto id = style_prop.first;
    if (CSSProperty::IsTransitionProps(id) ||
        CSSProperty::IsKeyframeProps(id) || LayoutProperty::IsLayoutOnly(id) ||
        !starlight::ComputedCSSStyle::IsPlatformProperty(id)) {
      continue;
    }
    PropBundleStyleWriter::PushStyleToBundle(bundle, id, style);
  }
}

void Element::ResetPropBundle() {
  if (prop_bundle_) {
    // TODO(songshourui.null): Consider removing dependency on pre_prop_bundle_
    // in unit tests, so that the ENABLE_UNITTESTS macro can be removed.
#if ENABLE_UNITTESTS
    // Stores the previous PropBundle for unit test verification after a reset.
    pre_prop_bundle_ = prop_bundle_;
#endif

    prop_bundle_ = nullptr;
  }
}

void Element::PushToBundle(CSSPropertyID id) {
  PreparePropBundleIfNeed();
  PropBundleStyleWriter::PushStyleToBundle(prop_bundle_.get(), id,
                                           computed_css_style());
}

void Element::ResolveStyle(StyleMap& new_styles,
                           CSSVariableMap* changed_css_vars) {
  style_resolver_.ResolveStyle(new_styles, GetRelatedCSSFragment(),
                               changed_css_vars);
}

void Element::HandlePseudoElement() {
  style_resolver_.HandlePseudoElement(GetRelatedCSSFragment());
}

void Element::HandleCSSVariables(StyleMap& styles) {
  style_resolver_.HandleCSSVariables(styles);
}

bool Element::DisableFlattenWithOpacity() {
  return computed_css_style()->HasOpacity() &&
         (EnableFragmentLayerRender() || (!is_text() && !is_image()));
}

starlight::ComputedCSSStyle* Element::GetParentComputedCSSStyle() {
  auto temp = parent();
  while (temp != nullptr && temp->is_wrapper()) {
    temp = temp->parent();
  }

  if (temp == nullptr) {
    return nullptr;
  }

  return temp->computed_css_style();
}

starlight::ComputedCSSStyle* Element::GetParentBaseComputedCSSStyle() {
  auto temp = parent();
  while (temp != nullptr && temp->is_wrapper()) {
    temp = temp->parent();
  }

  if (temp == nullptr) {
    return nullptr;
  }

  return temp->base_css_style();
}

bool Element::ShouldAvoidFlattenForView() {
  return is_view() && element_manager()->GetDefaultOverflowVisible() &&
         computed_css_style()->IsOverflowHidden() &&
         computed_css_style()->HasBorderRadius();
}

bool Element::TendToFlatten() {
  if constexpr (GetOSType() == OSType::kIOS) {
    // On iOS, the current CUI platform-rendering flatten path does not
    // preserve clip/overflow scope the same way as Android's platform
    // renderer. To avoid clipping previously replayed
    // border/image/text contents, only allow flatten when overflow stays
    // visible here. Other non-flatten CSS props, including transform,
    // are filtered earlier by CheckHasNonFlattenCSSProps.
    //
    // TODO(songshourui.null): Revisit this once iOS supports both CUI
    // platform rendering and self rendering with separate clip semantics.
    // Nodes with non-visible overflow may become flattenable again once
    // clip is scoped to rendering content instead of the host view
    // subtree.
    if (!computed_css_style()->IsOverflowXY()) {
      return false;
    }
  } else if constexpr (GetOSType() == OSType::kHarmony) {
    // Preserve the native ancestor that clips independently composited
    // children in fragment-layer rendering.
    if (EnableFragmentLayerRender() && !computed_css_style()->IsOverflowXY()) {
      return false;
    }
  }

  return config_flatten_ &&
         (!has_event_listener_ || EnableFragmentLayerRender()) &&
         !has_non_flatten_attrs_ && !DisableFlattenWithOpacity() &&
         !(has_z_props() && !is_image() && !is_text()) && !is_inline_element_ &&
         // Keep the native view while a routed effect can still use it.
         !HasRoutedTransition() && !HasRoutedKeyframe() &&
         !ShouldAvoidFlattenForView() &&
         // Note: sticky item should not be flatten on Android platform.
         (!element_manager_->GetEnableNewSticky() || !is_sticky_);
}

double Element::GetFontSize() { return computed_css_style()->GetFontSize(); }

const Element::InheritedProperty Element::GetInheritedProperty() {
  return {
      children_propagate_inherited_styles_flag_, inherited_styles_.get(),
      reset_inherited_ids_.get(),
      custom_properties_.Get() ? &custom_properties_.Get()->Value() : nullptr};
}

bool Element::CollectCustomProperties(AttributeHolder* holder) {
  if (custom_properties_.Get() != nullptr) {
    return true;
  }

  if (!holder) {
    return false;
  }

  Element* real_parent = parent();
  if (real_parent) {
    if (!real_parent->CollectCustomProperties(real_parent->data_model())) {
      return false;
    }
    // Share parent's map (Copy-On-Write).
    custom_properties_ = real_parent->custom_properties_;
  }

  const auto& variables = holder->css_variables_map();
  const auto& inline_variables = holder->GetCSSInlineVariables();

  // If we don't have any new variables, we can just share the parent's map.
  if (variables.empty() && inline_variables.empty()) {
    if (custom_properties_.Get() == nullptr) {
      custom_properties_.Init();
    }
    return true;
  }

  // Access() will copy the map if it's shared (refcount > 1).
  if (custom_properties_.Get() == nullptr) {
    custom_properties_.Init();
  }
  auto* map = &custom_properties_.Access()->Value();

  // TODO(renzhongyue): Variables declared in CSS must use the normal
  // custom-property declaration syntax, not {{}}.
  for (const auto& [name, value] : variables) {
    CSSStringParser parser{value.c_str(), static_cast<uint32_t>(value.length()),
                           element_manager()->GetCSSParserConfigs()};
    map->insert_or_assign(name, parser.ParseVariable());
  }

  for (const auto& [name, value] : inline_variables) {
    CSSStringParser parser{value.c_str(), static_cast<uint32_t>(value.length()),
                           element_manager()->GetCSSParserConfigs()};
    map->insert_or_assign(name, parser.ParseVariable());
  }

  CSSValue::SubstituteAll(*map);
  return true;
}

double Element::GetParentFontSize() {
  if (IsCSSInheritanceEnabled() && !is_greedy_parallel_flush() &&
      parent() != nullptr) {
    record_parent_font_size_ = parent()->GetFontSize();
  }
  return record_parent_font_size_;
}

double Element::GetRecordedRootFontSize() {
  return computed_css_style()->GetRootFontSize();
}

double Element::GetCurrentRootFontSize() {
  return element_manager()->root()->GetFontSize();
}

// TODO(songshourui.null): This function is called during Element creation, and
// ResolveStyleValue marks computed_css_style() as dirty, causing font-size to
// be written to the bundle by default. To optimize, consider maintaining the
// default font scale and font size at both the platform and C++ layers. This
// would avoid the performance cost of passing the default font size. A similar
// optimization could be applied to other default style values.
void Element::SetComputedFontSize(double font_size, double root_font_size) {
  if (font_size != GetFontSize()) {
    NotifyUnitValuesUpdatedToAnimation(DynamicCSSStylesManager::kUpdateEm);
  }

  if (root_font_size != GetRecordedRootFontSize()) {
    NotifyUnitValuesUpdatedToAnimation(DynamicCSSStylesManager::kUpdateRem);
  }

  computed_css_style()->SetFontSize(font_size, root_font_size);
  UpdateLayoutNodeFontSize(font_size, root_font_size);
  ResolveStyleValue(kPropertyIDFontSize,
                    CSSValue(font_size, CSSValuePattern::NUMBER));
}

bool Element::CheckNonFlattenKey(const base::String& key,
                                 bool enable_auto_non_flatten) {
  static constexpr std::array<const char*, 4> kNonFlattenKeys = {
      "name",
      // Native interaction semantics are implemented by each platform's real
      // view hierarchy. Keep the element non-flatten so Android, iOS, and
      // Harmony can preserve their native hit-test and event-consumption rules.
      "native-interaction-enabled",
      // TODO(hexionghui): remove this latter.
      "user-interaction-enabled",
      "overlap",
  };
  // Android-only attributes whose capability relies on a real platform View.
  // Keep this list behind enableAutoNonFlatten while the behavior rolls out.
  static constexpr std::array<const char*, 11> kAutoNonFlattenKeys = {
      "text-selection",          "custom-context-menu",
      "custom-text-selection",   "selection-background-color",
      "selection-handle-color",  "selection-handle-size",
      "hardware-layer",          "shared-element",
      "pan-intercept-direction", "pan-intercept-scope",
      "lynx-test-tag",
  };
  // Intentionally NOT added here:
  // - "android-consume-hover-event": only takes effect when accessibility is
  //   enabled, and in accessibility helper mode the node is already forced
  //   non-flatten globally, so adding it here would be redundant.
  // - "blur-sampling" / "android-enable-auto-blur": both only take effect when
  //   `filter: blur(...)` is set, and `filter` already makes the node
  //   non-flatten via CheckHasNonFlattenCSSProps, so they add nothing.
  const auto matches = [&key](const char* candidate) {
    return key.IsEqual(candidate);
  };
  return std::any_of(kNonFlattenKeys.begin(), kNonFlattenKeys.end(), matches) ||
         (enable_auto_non_flatten &&
          std::any_of(kAutoNonFlattenKeys.begin(), kAutoNonFlattenKeys.end(),
                      matches));
}

bool Element::CheckNonFlattenKeyAndValue(const base::String& key,
                                         const lepus::Value& value) {
  // TODO(hexionghui): Remove the legacy exposure attributes.
  constexpr const static char* kExposureScene = "exposure-scene";
  constexpr const static char* kExposureId = "exposure-id";
  return (key.IsEqual(kExposureScene) || key.IsEqual(kExposureId)) &&
         !value.IsEmpty();
}

bool Element::CheckClipRadius(const base::String& key,
                              const lepus::Value& value) {
  // TODO(renzhongyue): Remove this legacy attribute.
  constexpr const static char* kClipRadius = "clip-radius";
  if (key.IsEqual(kClipRadius)) {
    if (tasm::LynxEnv::GetInstance().GetBoolEnv(
            tasm::LynxEnv::Key::CLIP_RADIUS_FLATTEN, false)) {
      return true;
    }

    if ((value.IsString() && value.StdString() == kTrue) ||
        (value.IsBool() && value.Bool())) {
      return true;
    }

    return false;
  }

  return false;
}

void Element::CheckFlattenRelatedProp(const base::String& key,
                                      const lepus::Value& value) {
  constexpr const static char* kFlatten = "flatten";

  if (key.IsEqual(kFlatten)) {
    if ((value.IsString() && value.String().IsEqual(kFalse)) ||
        (value.IsBool() && !value.Bool())) {
      config_flatten_ = false;
    } else {
      config_flatten_ = true;
    }
    return;
  }

  // If already have non flatten attributes or `config_flatten_ == false`, there
  // is no need to proceed with subsequent checks.
  if (has_non_flatten_attrs_ || !config_flatten_) return;

  if (CheckNonFlattenKey(key, element_manager()->GetEnableAutoNonFlatten()) ||
      (!EnableFragmentLayerRender() &&
       CheckNonFlattenKeyAndValue(key, value)) ||
      CheckClipRadius(key, value)) {
    has_non_flatten_attrs_ = true;
  }
}

void Element::CheckHasPlaceholder(const base::String& key,
                                  const lepus::Value& value) {
  constexpr const static char* kPlaceholder = "placeholder";
  if (key.IsEqual(kPlaceholder) && value.IsString()) {
    has_placeholder_ = !value.StdString().empty();
  }
}

void Element::CheckHasTextSelection(const base::String& key,
                                    const lepus::Value& value) {
  static constexpr char kTextSelection[] = "text-selection";
  if (key.IsEqual(kTextSelection) && value.IsBool()) {
    has_text_selection_ = value.Bool();
  }
}

void Element::CheckTriggerGlobalEvent(const lynx::base::String& key,
                                      const lynx::lepus::Value& value) {
  constexpr char kTriggerGlobalEventAttribute[] = "trigger-global-event";
  if (key.str() == kTriggerGlobalEventAttribute && value.IsBool()) {
    trigger_global_event_ = value.Bool();
  }
}

void Element::CheckClassChangeTransmitAttribute(const base::String& key,
                                                const lepus::Value& value) {
  if (key.IsEquals(kTransmitClassDirty)) {
    enable_class_change_transmit_ = value.IsBool() && value.Bool();
  }
}

void Element::CheckNewAnimatorAttr(const base::String& key,
                                   const lepus::Value& value) {
#if OS_HARMONY
  // No need to switch back to platform animation on HarmonyOS
  return;
#endif

  if (key.IsEquals("enable-new-animator")) {
    if (EnableFragmentLayerRender()) {
      // Fragment layer nodes cannot use the legacy platform animation backend.
      enable_new_animator_ = true;
      return;
    }

    if (IsFiberArch()) {
      // For FiberArch.
      if (value.IsBool()) {
        enable_new_animator_ = value.Bool();
        has_explicit_new_animator_attr_ = true;
      } else if (value.IsString()) {
        const std::string& val_str = value.StdString();
        if (val_str == "false") {
          enable_new_animator_ = false;
          has_explicit_new_animator_attr_ = true;
        } else if (val_str == "true") {
          enable_new_animator_ = true;
          has_explicit_new_animator_attr_ = true;
        }
      } else if (value.IsNil()) {
        has_explicit_new_animator_attr_ = false;
        enable_new_animator_ = element_manager_->GetEnableNewAnimatorForFiber();
      }
      if (!use_cpp_animation_builder() && HasRoutedTransition()) {
        // Release the view before the legacy animator applies its first value.
        css_transition_manager_->CancelPlatformTransition(kPropertyIDOpacity);
        css_transition_manager_->CancelPlatformTransition(kPropertyIDTransform);
        CommitPlatformAnimationCommands();
      }
    } else {
      // For RadonArch.
      if (value.IsBool()) {
        enable_new_animator_ = value.Bool();
      } else if (value.IsString()) {
        if (value.StdString() == "false") {
          enable_new_animator_ = false;
        } else if (value.StdString() == "true") {
          enable_new_animator_ = true;
        } else if (value.StdString() == "iOS") {
          enable_new_animator_ = true;
#if !OS_IOS
          enable_new_animator_ = false;
#endif
        } else {
          enable_new_animator_ =
              element_manager_->GetEnableNewAnimatorForRadon();
        }
      } else {
        enable_new_animator_ = element_manager_->GetEnableNewAnimatorForRadon();
      }
    }
  }
}

void Element::CheckTimingAttribute(const lynx::base::String& key,
                                   const lynx::lepus::Value& value) {
  if (!key.IsEqual(timing::kTimingFlag)) {
    return;
  }
  if (!value.IsString()) {
    return;
  }
  if (value.String().empty()) {
    return;
  }

  element_manager()->AppendTimingFlag(value.String());
}

void Element::CheckGlobalBindTarget(const lynx::base::String& key,
                                    const lynx::lepus::Value& value) {
  // check global-target id attribute in order to global-bind event
  constexpr char kGlobalTarget[] = "global-target";
  if (!key.IsEqual(kGlobalTarget)) {
    return;
  }
  if (!value.IsString()) {
    return;
  }

  // clear target_set_ if set global-target attribute, no matter value is empty
  // or not
  auto value_str = value.StringView();
  global_bind_target_set_.reset();
  if (value_str.empty()) {
    return;
  }
  constexpr const static char kDelimiter = ',';
  std::vector<std::string> id_targets;
  // multiple id split by comma delimiter
  base::SplitString(base::TrimString(value_str), kDelimiter, id_targets);
  for (auto& s : id_targets) {
    global_bind_target_set_->insert(base::TrimString(s));
  }
}

bool Element::CheckTransitionProps(CSSPropertyID id) {
  if (CSSProperty::IsTransitionProps(id)) {
    has_transition_props_changed_ = true;
    has_non_flatten_attrs_ = true;
    return true;
  }
  return false;
}

bool Element::CheckKeyframeProps(CSSPropertyID id) {
  // Legacy styling only revisits keyframe routing on a property change.
  if (id == kPropertyIDOffsetPath && css_keyframe_manager_ &&
      supports_platform_animation_routing() &&
      !element_manager_->EnableNewStylingPipeline()) {
    has_keyframe_props_changed_ = true;
  }
  if (CSSProperty::IsKeyframeProps(id)) {
    if (id != kPropertyIDAnimationPlayState) {
      needs_keyframe_effect_rebuild_ = true;
    }
    has_keyframe_props_changed_ = true;
    has_non_flatten_attrs_ = true;
    return true;
  }
  return false;
}

void Element::CheckHasNonFlattenCSSProps(CSSPropertyID id) {
  if (has_non_flatten_attrs_) {
    // never change has_non_flatten_attrs_ to false again
    return;
  }
  const bool has_auto_non_flatten_css_prop =
      element_manager()->GetEnableAutoNonFlatten() &&
      (id == CSSPropertyID::kPropertyIDOffsetDistance ||
       id == CSSPropertyID::kPropertyIDOffsetPath ||
       id == CSSPropertyID::kPropertyIDOffsetRotate ||
       id == CSSPropertyID::kPropertyIDPerspective);
  if (id == CSSPropertyID::kPropertyIDFilter || id == kPropertyIDVisibility ||
      id == kPropertyIDClipPath ||
      (id == CSSPropertyID::kPropertyIDBoxShadow &&
       !EnableFragmentLayerRender()) ||
      id == CSSPropertyID::kPropertyIDTransform ||
      id == CSSPropertyID::kPropertyIDTransformOrigin ||
      id == CSSPropertyID::kPropertyIDMaskImage ||
      has_auto_non_flatten_css_prop ||
      (id >= CSSPropertyID::kPropertyIDOutline &&
       id <= CSSPropertyID::kPropertyIDOutlineWidth) ||
      (id >= CSSPropertyID::kPropertyIDLayoutAnimationCreateDuration &&
       id <= CSSPropertyID::kPropertyIDLayoutAnimationUpdateDelay)) {
    has_non_flatten_attrs_ = true;
  }
  // Intentionally NOT handled here: enter/exit/pause/resume-transition-name.
  // These hero-transition properties are deprecated, so we do not force their
  // nodes to be non-flatten.
}

void Element::CheckFixedSticky(CSSPropertyID id, const tasm::CSSValue& value) {
  if (id == kPropertyIDPosition) {
    // Check fixed&sticky before layout only
    bool is_fixed_before = is_fixed_;
    auto type = value.GetEnum<starlight::PositionType>();
    is_fixed_ = type == starlight::PositionType::kFixed;
    is_sticky_ = type == starlight::PositionType::kSticky;
    fixed_changed_ |= (is_fixed_before != is_fixed_);
    bool is_new_fixed = IsNewFixed();
    // Legacy sticky only handled direct scroll-view children, which are native
    // views. New sticky can target any descendant, so sticky nodes must stay
    // non-layout-only to keep their subtree positioned by platform.
    bool is_new_sticky = is_sticky_ && element_manager_->GetEnableNewSticky();
    if (is_new_fixed || is_new_sticky) {
      // Fixed or sticky nodes should not be layout-only. We need them to locate
      // the entire subtree.
      has_layout_only_props_ = false;
    }
  }
}

bool Element::IsStackingContextNode() {
  if (EnableFragmentLayerRender()) {
    const auto& clip_path = computed_css_style()->GetClipPath();
    if (element_manager()->root() == this || clip_path) {
      return true;
    }
  }
  if (!GetEnableZIndex()) return false;
  return element_manager()->root() == this || has_z_props() || is_fixed_ ||
         computed_css_style()->HasTransform() ||
         computed_css_style()->HasOpacity();
}

bool Element::IsCSSInheritanceEnabled() const {
  return element_manager_ && element_manager_->GetCSSInheritance();
}

bool Element::IsCSSInlineVariablesEnabled() const {
  return element_manager_ &&
         element_manager_->GetDynamicCSSConfigs().enable_css_inline_variables_;
}

PaintingContext* Element::painting_context() {
  return catalyzer_->painting_context();
}

void Element::RequireFlush() {
  if (flush_required_) {
    return;
  }
  MarkRequireFlush();
  if (parent_ && !parent_->flush_required_) {
    parent_->RequireFlush();
  }
}

PropertiesResolvingStatus Element::GenerateRootPropertyStatus() const {
  PropertiesResolvingStatus status;
  const auto& env_config = element_manager_->GetLynxEnvConfig();
  status.page_status_.root_font_size_ = env_config.PageDefaultFontSize();
  status.computed_font_size_ = env_config.PageDefaultFontSize();
  status.page_status_.font_scale_ = env_config.FontScale();
  status.page_status_.screen_width_ = env_config.ScreenWidth();
  status.page_status_.viewport_width_ = env_config.ViewportWidth();
  status.page_status_.viewport_height_ = env_config.ViewportHeight();
  return status;
}

void Element::MarkSubtreeNeedUpdate() {
  if (!subtree_need_update_) {
    subtree_need_update_ = true;
    if (parent_) {
      parent_->MarkSubtreeNeedUpdate();
    }
  }
}

void Element::SendSizeChangeEvent() {
  if (!IsAttached() || will_destroy() || !HasEventListener("sizechange")) {
    return;
  }
  const float pixels_per_unit =
      element_manager()->GetLynxEnvConfig().PhysicalPixelsPerLayoutUnit();
  const std::array<float, 2> size{width_ * pixels_per_unit,
                                  height_ * pixels_per_unit};
  if (size == last_size_change_) {
    return;
  }
  last_size_change_ = size;
  auto detail = lepus::Dictionary::Create();
  BASE_STATIC_STRING_DECL(kWidth, "width");
  BASE_STATIC_STRING_DECL(kHeight, "height");
  detail->SetValue(kWidth, size[0]);
  detail->SetValue(kHeight, size[1]);
  element_manager()->SendNativeCustomEvent(
      "sizechange", impl_id(), lepus::Value(std::move(detail)), "detail");
}

void Element::NotifyElementSizeUpdated() {
  if (css_keyframe_manager_) {
    css_keyframe_manager_->NotifyElementSizeUpdated();
  }
  if (css_transition_manager_) {
    css_transition_manager_->NotifyElementSizeUpdated();
  }
  if (is_list_item() && parent_) {
    parent_->OnListItemLayoutUpdated(this);
  }
}

std::pair<CSSValuePattern, CSSValuePattern>
Element::ConvertDynamicStyleFlagToCSSValuePattern(uint32_t style) {
  switch (style) {
    case DynamicCSSStylesManager::kUpdateEm:
      return std::make_pair(CSSValuePattern::EM, CSSValuePattern::EMPTY);
    case DynamicCSSStylesManager::kUpdateRem:
      return std::make_pair(CSSValuePattern::REM, CSSValuePattern::EMPTY);
    case DynamicCSSStylesManager::kUpdateScreenMetrics:
      return std::make_pair(CSSValuePattern::RPX, CSSValuePattern::EMPTY);
    case DynamicCSSStylesManager::kUpdateViewport:
      return std::make_pair(CSSValuePattern::VW, CSSValuePattern::VH);
    case DynamicCSSStylesManager::kUpdateFontScale:
      return std::make_pair(CSSValuePattern::EM, CSSValuePattern::REM);
    default:
      return std::make_pair(CSSValuePattern::EMPTY, CSSValuePattern::EMPTY);
  }
}

void Element::NotifyUnitValuesUpdatedToAnimation(uint32_t style) {
  auto pattern_pair = ConvertDynamicStyleFlagToCSSValuePattern(style);
  if (pattern_pair.first != CSSValuePattern::EMPTY) {
    if (css_keyframe_manager_) {
      css_keyframe_manager_->NotifyUnitValuesUpdatedToAnimation(
          pattern_pair.first);
      if (pattern_pair.second != CSSValuePattern::EMPTY) {
        css_keyframe_manager_->NotifyUnitValuesUpdatedToAnimation(
            pattern_pair.second);
      }
    }
    if (css_transition_manager_) {
      css_transition_manager_->NotifyUnitValuesUpdatedToAnimation(
          pattern_pair.first);
      if (pattern_pair.second != CSSValuePattern::EMPTY) {
        css_transition_manager_->NotifyUnitValuesUpdatedToAnimation(
            pattern_pair.second);
      }
    }
  }
}

void Element::SetPlaceHolderStylesInternal(
    const PseudoPlaceHolderStyles& styles) {
  fml::RefPtr<lepus::Dictionary> dict = lepus::Dictionary::Create();
  if (styles.color_) {
    const auto& value = styles.color_->GetValue();
    if (value.IsNumber()) {
      dict->SetValue(BASE_STATIC_STRING(kPropertyNameColor), value);
    }
  }

  if (styles.font_size_) {
    const auto result = starlight::CSSStyleUtils::ResolveFontSize(
        *styles.font_size_, element_manager()->GetLynxEnvConfig(),
        element_manager()->GetLynxEnvConfig().ViewportWidth(),
        element_manager()->GetLynxEnvConfig().ViewportHeight(), GetFontSize(),
        GetRecordedRootFontSize(), element_manager()->GetCSSParserConfigs());
    if (result.has_value()) {
      dict->SetValue(BASE_STATIC_STRING(kPropertyNameFontSize), *result);
    }
  }
  if (styles.font_weight_) {
    const auto& value = styles.font_weight_->GetValue();
    if (value.IsNumber()) {
      dict->SetValue(BASE_STATIC_STRING(kPropertyNameFontWeight), value);
    }
  }
  if (styles.font_family_) {
    const auto& value = styles.font_family_->GetValue();
    if (value.IsString()) {
      dict->SetValue(BASE_STATIC_STRING(kPropertyNameFontFamily), value);
    }
  }
  SetProp("placeholder-style", lepus::Value(std::move(dict)));
}

bool Element::GetEnableZIndex() { return element_manager_->GetEnableZIndex(); }

bool Element::supports_platform_animation_routing() const {
  return IsFiberArch() && !has_explicit_new_animator_attr_ &&
         element_manager_ != nullptr &&
         element_manager_->SupportsPlatformAnimationRouting();
}

bool Element::use_cpp_animation_builder() const {
  return enable_new_animator_ || supports_platform_animation_routing();
}

namespace {

bool HasKeyframeName(std::string_view name) {
  constexpr std::string_view kNone = "none";
  return !name.empty() && (name.size() != kNone.size() ||
                           !std::equal(name.begin(), name.end(), kNone.begin(),
                                       [](char input, char lower) {
                                         return input == lower ||
                                                input == lower - 'a' + 'A';
                                       }));
}

bool HasKeyframeNames(const CSSValue* value) {
  if (!value) {
    return false;
  }
  if (value->IsVariable() || value->NeedsVariableResolution()) {
    return true;
  }
  if (!value->IsArray()) {
    return value->IsString() && HasKeyframeName(value->AsStdString());
  }
  const auto names = value->GetArray();
  for (size_t i = 0; i < names->size(); ++i) {
    const auto& name = names->get(i);
    if (name.IsString() && HasKeyframeName(name.StringView())) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool Element::CanRouteLegacyTransition(CSSPropertyID id) {
  if (!supports_platform_animation_routing() || !HasPaintingNode() ||
      IsNewlyCreated()) {
    return false;
  }
  // Legacy styling consumes transition targets before updating keyframes.
  if (HasKeyframeNames(FindLegacyElementStyle(kPropertyIDAnimationName))) {
    return false;
  }
  const auto* animations = computed_css_style()->animation_data_or_null();
  if (animations) {
    for (const auto& animation : *animations) {
      if (HasKeyframeName(animation.name.string_view())) {
        return false;
      }
    }
  }
  if (HasLegacyKeyframeEffect(id) ||
      (css_keyframe_manager_ &&
       css_keyframe_manager_->PlatformKeyframeCanAffectProperty(id))) {
    return false;
  }
  if (id != kPropertyIDTransform) {
    return true;
  }
  if (const auto* path = FindLegacyElementStyle(kPropertyIDOffsetPath);
      path && !path->IsEmpty() &&
      (!path->IsArray() || path->GetArray()->size() != 0)) {
    return false;
  }
  auto* context = painting_context();
  if (context && context->GetPlatformAnimationCapabilities().backend ==
                     gfx::AnimationBackendType::kAndroid) {
    return !computed_css_style()->HasOffsetPath();
  }
  return !FindLegacyElementStyle(kPropertyIDPerspective) &&
         !FindLegacyElementStyle(kPropertyIDTransformOrigin) &&
         !animation::CSSTransitionManager::HasPlatformTransformContext(
             *computed_css_style(), this);
}

bool Element::HasRoutedTransition(CSSPropertyID id) const {
  return css_transition_manager_ &&
         css_transition_manager_->HasRoutedTransition(id);
}

bool Element::HasRoutedKeyframe() const {
  return css_keyframe_manager_ &&
         (css_keyframe_manager_->PlatformKeyframeCanAffectProperty(
              kPropertyIDOpacity) ||
          css_keyframe_manager_->PlatformKeyframeCanAffectProperty(
              kPropertyIDTransform));
}

bool Element::HasLegacyKeyframeEffect(CSSPropertyID id) const {
  return (animation_override_styles_map_.has_value() &&
          animation_override_styles_map_->contains(id)) ||
         (css_keyframe_manager_ &&
          css_keyframe_manager_->CoreKeyframeInEffect(id));
}

void Element::UpdateLegacyPlatformTransitionKeyframeOverrides(
    const StyleMap& styles) {
  if (css_transition_manager_) {
    css_transition_manager_->UpdatePlatformTransitionKeyframeOverrides(styles);
  }
}

void Element::SetDataToNativeKeyframeAnimator(bool from_resume) {
  if (element_manager_->IsPause()) {
    element_manager_->AddPausedAnimationElement(this);
    return;
  }
  // keyframe animation
  if (!has_keyframe_props_changed_ && !from_resume) {
    return;
  }

  if (!css_keyframe_manager_) {
    css_keyframe_manager_ =
        std::make_unique<animation::CSSKeyframeManager>(this);
  }
  css_keyframe_manager_->SetAnimationDataAndPlay(
      computed_css_style()->animation_data());
}

void Element::SetDataToNativeTransitionAnimator() {
  // transition animation
  if (!has_transition_props_changed_) {
    return;
  }

  if (!css_transition_manager_) {
    css_transition_manager_ =
        std::make_unique<animation::CSSTransitionManager>(this);
  }
  css_transition_manager_->setTransitionData(
      computed_css_style()->transition_data());
  has_transition_props_changed_ = false;
}

void Element::ClearTransitionPreviousEndValue(
    const base::String& transition_name) {
  auto css_id = CSSProperty::GetPropertyID(transition_name);
  if (css_transition_manager_) {
    css_transition_manager_->ClearPreviousEndValue(css_id);
  }
}

bool Element::TickAllAnimation(fml::TimePoint& frame_time,
                               std::shared_ptr<PipelineOptions>& options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_TICK_ALL_ANIMATION);

  if (element_manager_->EnableNewStylingPipeline() &&
      use_cpp_animation_builder()) {
    RequireFlush();
    SetAnimationSampleTimeForNewPipeline(frame_time);
    MarkStyleDirty();
    options->resolve_requested = true;
    options->target_node = this->impl_id();
    return true;
  }
  if (element_manager_->EnableNewStylingPipeline() &&
      !use_cpp_animation_builder()) {
    return false;
  }

  if (css_transition_manager_ != nullptr) {
    css_transition_manager_->TickAllAnimation(frame_time);
  }
  if (css_keyframe_manager_ != nullptr) {
    css_keyframe_manager_->TickAllAnimation(frame_time);
  }
  auto [need_layout, has_pending_bundle] = FlushAnimatedStyle();
  bool need_mark_props_dirty = need_layout || (dirty_ & kDirtyForceUpdate);
  if (element_manager_->FixNewAnimatorFlushBug()) {
    // FIXME(linxs): remove this settings in next version
    need_mark_props_dirty |= has_pending_bundle;
  }
  if (need_mark_props_dirty) {
    if (tasm::LynxEnv::GetInstance().EnableNewAnimatorOnPatchFinishOpt()) {
      MarkPropsDirty();
    } else {
      element_manager_->OnFinishUpdateProps(this, options);
    }
  }
  return need_layout || HasPendingPlatformAnimationCommands();
}

void Element::SetAnimationSampleTimeForNewPipeline(
    const fml::TimePoint& sample_time) {
  animation_sample_time_for_new_pipeline_ = sample_time;
}

base::flex_optional<fml::TimePoint>
Element::TakeAnimationSampleTimeForNewPipeline() {
  auto sample_time = std::move(animation_sample_time_for_new_pipeline_);
  animation_sample_time_for_new_pipeline_ = std::nullopt;
  return sample_time;
}

gfx::PlatformAnimationCommand& Element::AppendPlatformAnimationCommand() {
  if (!platform_animation_commands_) {
    platform_animation_commands_ =
        fml::MakeRefCounted<gfx::PlatformAnimationCommandBatch>();
  }
  auto& command = platform_animation_commands_->emplace_back();
  // A multi-element tick flushes from the root, even for command-only updates.
  MarkPropsDirty();
  return command;
}

void Element::CommitPlatformAnimationCommands() {
  if (!HasPendingPlatformAnimationCommands()) {
    return;
  }
  // Submit after node updates and layout-only promotion. Moving the batch
  // keeps later commands separate from this commit and PropBundle resets.
  HandleDelayTask(
      [this, commands = std::move(platform_animation_commands_)]() mutable {
        painting_context()->ApplyPlatformAnimationCommands(impl_id(),
                                                           std::move(commands));
      });
}

bool Element::PrepareForPlatformAnimation() {
  if (IsShadowNodeVirtual()) {
    return false;
  }
  // Core does not sample platform effects through FlushAnimatedStyle(), so
  // promote layout-only nodes before committing their animation commands.
  MarkCanBeLayoutOnly(false);
  // A command-only handoff needs a node update to deliver the new flatten
  // decision before playback starts.
  const auto& config = element_manager_->GetConfig();
  if (config && config->IsAutoNonFlattenPlatformSupported() &&
      HasPaintingNode() && !IsLayoutOnly() && TendToFlatten()) {
    PreparePropBundleIfNeed();
  }
  return true;
}

void Element::DispatchAnimationEventsForNewPipeline(
    const animation::AnimationEventRecordsForNewPipeline& event_records) {
  for (const auto& event_record : event_records) {
    auto animation = event_record.animation;
    if (animation == nullptr) {
      continue;
    }
    if (event_record.send_cancel_event) {
      animation->SendCancelEvent(event_record.cancel_elapsed_time);
    }
    if (event_record.send_start_event) {
      animation->SendStartEvent(event_record.event_timing.start_elapsed_time);
    }
    if (event_record.iteration_events_due > 0) {
      animation->SendIterationEvent(
          event_record.event_timing.iteration_elapsed_time);
    }
    if (event_record.send_end_event) {
      animation->SendEndEvent(event_record.event_timing.end_elapsed_time);
    }
  }
}

void Element::UpdateFinalStyleMap(const StyleMap& styles) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_UPDATE_FINAL_STYLE_MAP);
  if (!styles.empty()) {
    final_animator_map_->merge(styles);
  }
}

void Element::RestoreAnimatedStyle(CSSPropertyID id) {
  const auto* value = FindElementStyle(id);
  auto& style = (*final_animator_map_)[id];
  if (value) {
    style = *value;
  } else {
    style = {};
  }
}

std::tuple<bool, bool> Element::FlushAnimatedStyle() {
  if (!final_animator_map_.has_value() || final_animator_map_->empty()) {
    return {false, false};
  }
  const bool legacy_transition =
      css_transition_manager_ && !element_manager_->EnableNewStylingPipeline();
  if (legacy_transition) {
    css_transition_manager_->ApplyPendingPlatformFallbackStyles(
        *final_animator_map_, true);
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_FLUSH_ANIMATED_STYLE);
  bool has_layout_style = false;
  for (const auto& style : *final_animator_map_) {
    if (NeedFullFlushPath(style.first, style.second)) {
      has_layout_style = true;
      break;
    }
  }

  // When prop_bundle_ == nullptr && computed_css_style()->IsClean() and
  // has_pending_bundle is true, a fast path is needed to dispatch a bundle to
  // the painting node.
  bool need_dispatch =
      prop_bundle_ == nullptr && computed_css_style()->IsClean();
  bool has_pending_bundle = false;
  bool should_do_full_flush =
      has_layout_style || !has_painting_node_ || EnableFragmentLayerRender();

  for (const auto& style : *final_animator_map_) {
    // Record previous before rtl-converter for transition.
    if (style.second != CSSValue()) {
      RecordElementPreviousStyle(style.first, style.second);
    } else {
      ResetElementPreviousStyle(style.first);
    }

    if (should_do_full_flush) {
      FlushAnimatedStyleInternal(style.first, style.second);
    } else {
      // If it's a render property, push it to the temporary bundle.
      has_pending_bundle |= WriteRenderStyleToBundle(style.first, style.second);
    }
  }
  if (legacy_transition &&
      final_animator_map_->contains(kPropertyIDTransformOrigin)) {
    css_transition_manager_->UpdateLegacyPlatformTransformContext();
  }
  if (has_pending_bundle && need_dispatch) {
    // if prop_bundle_ not null, it means the element is dirty,no need to
    // dispatch it here
    auto bundle = element_manager()->GetPropBundleCreator()->CreatePropBundle();
    PropBundleStyleWriter::PushStyleToBundle(bundle.get(),
                                             computed_css_style());
    DispatchBundleToPaintingNode(bundle);
    has_pending_bundle = false;
  }
  final_animator_map_.reset();
  return {should_do_full_flush, has_pending_bundle};
}

// Currently, this function is only called by the list for animation logic, and
// it only handles opacity animations. If other animation types are added in the
// future, or if it might affect the layout, be aware that changes need to be
// coordinated with the current animation logic of the list.
void Element::FlushAnimatedStyle(tasm::CSSPropertyID id, tasm::CSSValue value) {
  auto style = std::make_pair(id, std::move(value));

  if (computed_css_style()->IsClean() && prop_bundle_ == nullptr &&
      WriteRenderStyleToBundle(id, style.second)) {
    auto bundle = element_manager()->GetPropBundleCreator()->CreatePropBundle();
    PropBundleStyleWriter::PushStyleToBundle(bundle.get(),
                                             computed_css_style());
    DispatchBundleToPaintingNode(bundle);
  }
}

bool Element::WriteRenderStyleToBundle(tasm::CSSPropertyID id,
                                       const tasm::CSSValue& value) {
  switch (id) {
    case kPropertyIDTransform:
    case kPropertyIDColor:
    case kPropertyIDBackgroundColor:
    case kPropertyIDBorderLeftColor:
    case kPropertyIDBorderRightColor:
    case kPropertyIDBorderTopColor:
    case kPropertyIDBorderBottomColor:
    case kPropertyIDOpacity:
    case kPropertyIDOffsetDistance:
    case kPropertyIDTransformOrigin:
    case kPropertyIDVisibility:
      return computed_css_style()->SetValue(id, value);
    default:
      LOGE("[animation] unsupported animation value type for css:" << id);
      return false;
  }
}

void Element::DispatchBundleToPaintingNode(fml::RefPtr<PropBundle> bundle) {
  HandleDelayTask([this, impl_id = impl_id(), tend_to_flatten = TendToFlatten(),
                   bundle = bundle]() {
    element_container()->UpdatePaintingNode(tend_to_flatten, bundle);
    element_container()->OnNodeReady();
  });
}

bool Element::ShouldConsumeTransitionStylesInAdvance() {
  return (ShouldUseLegacyTransitionInterception() && HasPaintingNode());
}

bool Element::ShouldUseLegacyTransitionInterception() const {
  return use_cpp_animation_builder() && element_manager_ != nullptr &&
         !element_manager_->EnableNewStylingPipeline();
}

// Since the previous element styles cannot be accessed in element, we
// need to record some necessary styles which New Animator transition needs.
// TODO(wujintian): We only need to record layout-only properties, while other
// properties can be accessed through ComputedCSSStyle.
void Element::RecordElementPreviousStyle(CSSPropertyID css_id,
                                         const tasm::CSSValue& value) {
  if (!ShouldUseLegacyTransitionInterception()) {
    return;
  }
  if (animation::IsAnimatableProperty(css_id)) {
    animation_previous_styles_[css_id] = value;
  }
}

void Element::ResetElementPreviousStyle(CSSPropertyID css_id) {
  if (!ShouldUseLegacyTransitionInterception()) {
    return;
  }
  if (animation::IsAnimatableProperty(css_id)) {
    animation_previous_styles_.erase(css_id);
  }
}

const CSSValue* Element::FindElementPreviousStyle(CSSPropertyID id) const {
  if (!ShouldUseLegacyTransitionInterception()) {
    return nullptr;
  }
  const auto iter = animation_previous_styles_.find(id);
  return iter == animation_previous_styles_.end() ? nullptr : &iter->second;
}

CSSKeyframesToken* Element::GetSimpleStyleKeyframesToken(
    const base::String& animation_name) {
  const auto& keyframes = element_manager()->GetSimpleStyleKeyframes();
  if (!keyframes) {
    return nullptr;
  }

  if (auto it = keyframes->find(animation_name); it != keyframes->end()) {
    return it->second.get();
  }
  return nullptr;
}

Element* Element::GetAnimationNameScopeHost() {
  return shadow_root_ && shadow_root_->animation_name_from_host_rule()
             ? this
             : GetStyleScopeHost();
}

void Element::SetAnimationNameFromHostRule(bool from_host) {
  if (shadow_root_->animation_name_from_host_rule() == from_host) return;
  shadow_root_->set_animation_name_from_host_rule(from_host);
  InvalidateReferencedKeyframes(GetAnimationNameScopeHost(), nullptr);
}

CSSKeyframesToken* Element::GetCSSKeyframesToken(
    const base::String& animation_name) {
  if (ShouldTrackImperativeAnimationsForNewPipeline() &&
      keyframes_map_.has_value() &&
      imperative_animation_state_.HasAnimationName(animation_name)) {
    if (auto it = keyframes_map_->find(animation_name);
        it != keyframes_map_->end()) {
      return it->second.get();
    }
  }

  // @keyframes names are tree-scoped references. Only fall back outwards
  // when the declaration's tree has no definition (CSS Shadow §4.2).
  Element* outermost = this;
  for (auto* scope = GetAnimationNameScopeHost(); scope;
       scope = scope->GetStyleScopeHost()) {
    if (auto* token = scope->ShadowStyleScope()->Fragment()->GetKeyframesRule(
            animation_name)) {
      return token;
    }
    outermost = scope;
  }
  if (element_manager_ && element_manager_->EnableSimpleStyle()) {
    return GetSimpleStyleKeyframesToken(animation_name);
  }
  auto* document_sheet = outermost->GetRelatedCSSFragment();
  return document_sheet ? document_sheet->GetKeyframesRule(animation_name)
                        : nullptr;
}

void Element::ResolveAndFlushKeyframes() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_RESOLVE_AND_FLUSH_KEYFRAMES);

  auto animation_data = computed_css_style()->animation_data();
  auto animation_names = lepus::CArray::Create();
  for (auto data : animation_data) {
    if (data.name.empty()) {
      continue;
    }
    animation_names->emplace_back(data.name);
  }

  if (animation_names->size() == 0) {
    return;
  }

  if (GetAnimationNameScopeHost()) {
    CSSKeyframesTokenMap resolved;
    for (const auto& data : animation_data) {
      if (auto* token = GetCSSKeyframesToken(data.name)) {
        resolved.emplace(data.name, fml::Ref(token));
      }
    }
    SetKeyframesByNames(lepus::Value(animation_names), resolved, true);
    return;
  }
  CSSFragment* css_fragment = GetRelatedCSSFragment();
  if (css_fragment) {
    struct Ctx {
      Element* self;
      const fml::RefPtr<lepus::CArray>* animation_names;
    };
    Ctx ctx{this, &animation_names};
    css_fragment->ForEachKeyframesMap(
        [](const CSSKeyframesTokenMap& keyframes_map, void* cb_data) {
          auto* c = static_cast<Ctx*>(cb_data);
          if (!keyframes_map.empty()) {
            c->self->SetKeyframesByNames(lepus::Value(*c->animation_names),
                                         keyframes_map, false);
          }
        },
        &ctx);
  } else if (element_manager_ && element_manager_->GetSimpleStyleKeyframes()) {
    SetKeyframesByNames(lepus::Value(animation_names),
                        *(element_manager_->GetSimpleStyleKeyframes().get()),
                        false);
  }
}

void Element::EnsureTagInfo() {
  if (layout_node_type_ == kLayoutNodeTypeNotInit) {
    int32_t node_info = EnableLayoutInElementMode() ? GetBuiltInNodeInfo() : 0;
    if (node_info == 0) {
      node_info = element_manager()->GetNodeInfoByTag(tag_);
    }
    layout_node_type_ = (node_info & 0xFFFF);
    create_node_async_ = ((node_info & 0x10000) > 0);
    need_process_direction_ = ((node_info & 0x20000) > 0);
  }
}

void Element::UpdateNodeInfo(int32_t node_info) {
  // Only refresh cached node info before the painting node is created. Initial
  // node info is resolved lazily by EnsureTagInfo().
  if (layout_node_type_ == kLayoutNodeTypeNotInit || has_painting_node_) {
    return;
  }
  layout_node_type_ = (node_info & 0xFFFF);
  create_node_async_ = ((node_info & 0x10000) > 0);
  need_process_direction_ = ((node_info & 0x20000) > 0);
}

void Element::TransitionToNativeView() {
  // If already layout only or is virtual, do not need create ui for this
  // element.
  if (!IsLayoutOnly() || is_virtual()) {
    return;
  }
  HandleDelayTask(
      [prop_bundle =
           prop_bundle_
               ? prop_bundle_
               : element_manager_->GetPropBundleCreator()->CreatePropBundle(),
       element_container = element_container()]() {
        element_container->TransitionToNativeView(std::move(prop_bundle));
      });
}

bool Element::IsExtendedLayoutOnlyProps(CSSPropertyID css_id) {
  static const base::NoDestructor<std::array<bool, kPropertyEnd>>
      kWantedProperty([]() {
        std::array<bool, kPropertyEnd> property_array;
        std::fill(property_array.begin(), property_array.end(), false);
#define DECLARE_EXTENDED_PROPERTY(name, type) \
  property_array[kPropertyID##name] = type;
        FOREACH_EXTENDED_LAYOUT_ONLY_PROPERTY(DECLARE_EXTENDED_PROPERTY)
#undef DECLARE_WANTED_PROPERTY
        return property_array;
      }());

  return (*kWantedProperty)[css_id];
}

bool Element::IsNewFixed() const {
  return is_fixed_ && element_manager()->GetEnableFixedNew();
}

bool Element::GetEnableFixedNew() const {
  return element_manager()->GetEnableFixedNew();
}

bool Element::IsFixedUnified() const {
  return is_fixed_ && element_manager()->GetEnableUnifyFixedBehavior();
}

bool Element::IsFixedUnifiedEnabled() const {
  return element_manager()->GetEnableUnifyFixedBehavior();
}

bool Element::IsFixedNewOrUnifiedEnabled() const {
  return element_manager()->GetEnableFixedNew() ||
         element_manager()->GetEnableUnifyFixedBehavior();
}

bool Element::IsFixedNewOrUnified() const {
  return IsNewFixed() || IsFixedUnified();
}

bool Element::IsFixedUnifiedOnly() const {
  return IsFixedUnified() && !IsNewFixed();
}

bool Element::IsEventPathCatch(event::EventTarget* target,
                               event::Event* event) {
  if (IsDetached()) {
    LOGE("FiberElement::IsEventPathCatch error: the target is detached.");
    return true;
  }

  // Legacy mouse boundary events only include the target in their path.
  if (event && event->event_type() == event::Event::EventType::kMouseEvent &&
      !event->bubbles()) {
    return target != this;
  }

  if (event &&
      (event->from_frontend() ||
       event->event_type() == event::Event::EventType::kPointerEvent) &&
      target != this) {
    auto root_component =
        static_cast<Element*>(target)->GetParentComponentElement();
    if (this == root_component && !event->composed()) {
      return true;
    }
  }

  // Compatible with the previous logic that position:fixed will modify
  // the structure of the element tree.
  if (IsRadonArch() && is_fixed()) {
    auto root = element_manager()->root();
    if (this != root) {
      LOGI("Element::IsEventPathCatch fixed target.")
      event->event_path().push_back(this->GetWeakTarget());
      event->event_path().push_back(root->GetWeakTarget());
      return true;
    }
  }
  return false;
}

bool Element::IsEventPathSkip(event::EventTarget* target, event::Event* event) {
  if (event &&
      (event->from_frontend() ||
       event->event_type() == event::Event::EventType::kPointerEvent) &&
      target != this) {
    auto root_component =
        static_cast<Element*>(target)->GetParentComponentElement();
    if (GetParentComponentElement() != root_component && !event->composed()) {
      return true;
    }
  }
  return false;
}

// TODO(hexionghui): move this to EventDispatcher
void Element::HandleGlobalEvent(fml::RefPtr<event::Event> event) {
  // handle the trigger-global-event attribute
  const auto& path = event->event_path();
  auto delegate = element_manager_->element_manager_delegate();
  const bool native_custom_target_only =
      event->event_type() == event::Event::EventType::kCustomEvent &&
      !event->from_frontend() && !event->bubbles();
  event->set_event_phase(event::Event::PhaseType::kGlobal);
  for (const auto& item : path) {
    auto current_target = static_cast<Element*>(item.get());
    if (!current_target) {
      LOGE(
          "Element::HandleGlobalEvent trigger global error: the current_target "
          "is null.");
      continue;
    }
    if (native_custom_target_only && current_target != this) {
      continue;
    }
    if (current_target->EnableTriggerGlobalEvent()) {
      event->set_current_target(current_target->GetWeakTarget());
      event->HandleEventBaseDetail();
      auto args = lepus::CArray::Create();
      args->emplace_back(event->type());
      args->emplace_back(lepus_value::ShallowCopy(event->detail()));
      auto js_event = fml::MakeRefCounted<runtime::MessageEvent>(
          runtime::kMessageEventTypeSendGlobalEvent,
          runtime::ContextProxy::Type::kCoreContext,
          runtime::ContextProxy::Type::kJSContext,
          std::make_unique<pub::ValueImplLepus>(lepus::Value(std::move(args))));
      delegate->DispatchMessageEvent(std::move(js_event));

      auto* native_context_proxy =
          delegate->GetContextProxy(runtime::ContextProxy::Type::kNative);
      if (native_context_proxy != nullptr &&
          native_context_proxy->HasEventListener(event->type())) {
        auto native_context_args = lepus::CArray::Create();
        native_context_args->emplace_back(event->type());
        auto native_context_params = lepus::CArray::Create();
        native_context_params->emplace_back(
            lepus_value::ShallowCopy(event->detail()));
        native_context_args->emplace_back(std::move(native_context_params));
        auto native_context_event = fml::MakeRefCounted<runtime::MessageEvent>(
            event->type(), runtime::ContextProxy::Type::kNative,
            runtime::ContextProxy::Type::kCoreContext,
            std::make_unique<pub::ValueImplLepus>(
                lepus::Value(std::move(native_context_args))));
        native_context_proxy->DispatchEvent(std::move(native_context_event));
      }
#if ENABLE_TESTBENCH_REPLAY
      const char* replay_event_type = nullptr;
      switch (event->event_type()) {
        case event::Event::EventType::kTouchEvent:
          replay_event_type = "GlobalTouchEvent";
          break;
        case event::Event::EventType::kMouseEvent:
        case event::Event::EventType::kKeyboardEvent:
        case event::Event::EventType::kWheelEvent:
        case event::Event::EventType::kBubbleEvent:
          replay_event_type = "GlobalBubbleEvent";
          break;
        case event::Event::EventType::kCustomEvent:
          if (!event->from_frontend() &&
              !IsLazyBundleSuccessEventForReplay(event->detail())) {
            replay_event_type = "GlobalCustomEvent";
          }
          break;
        default:
          break;
      }
      if (replay_event_type != nullptr) {
        replay::ReplayController::SendFileByAgent(
            replay_event_type,
            replay::ReplayController::ConvertEventInfo(event->detail()));
      }
#endif
    }
  }

  // handle the global-bind event
  auto node_manager = element_manager_->node_manager();
  if (node_manager == nullptr) {
    LOGE("Element::HandleGlobalEvent error: the node_manager is null.");
    return;
  }
  const auto& global_bind_ids =
      element_manager_->GetGlobalBindElementIds(event->type());
  if (global_bind_ids.size() > 0) {
    for (const auto& id : global_bind_ids) {
      auto current_target = node_manager->Get(id);
      if (!current_target) {
        LOGE(
            "Element::HandleGlobalEvent global bind error: the current_target "
            "is null.");
        continue;
      }
      if (current_target->IsDetached()) {
        continue;
      }
      event->set_current_target(current_target->GetWeakTarget());
      const auto& global_bind_target_set = current_target->GlobalBindTarget();
      // If set is empty, means the target is all other elements.
      if (!global_bind_target_set.has_value() ||
          global_bind_target_set->empty()) {
        current_target->DispatchEvent(event);
      } else {
        // event can bubble
        if (event->bubbles()) {
          for (const auto& item : path) {
            Element* bubble_target = static_cast<Element*>(item.get());
            if (!bubble_target) {
              LOGE(
                  "Element::HandleGlobalEvent global bind error: the "
                  "bubble_target is null.");
              continue;
            }
            if (bubble_target->data_model() == nullptr ||
                bubble_target->data_model()->idSelector().empty()) {
              continue;
            }
            auto id_selector = static_cast<Element*>(item.get())
                                   ->data_model()
                                   ->idSelector()
                                   .str();
            if (global_bind_target_set->contains(id_selector)) {
              event->set_target(bubble_target->GetWeakTarget());
              current_target->DispatchEvent(event);
            }
          }
          // reset target for event
          event->set_target(GetWeakTarget());
        }
        // event can't bubble
        else {
          if (data_model() && !data_model()->idSelector().empty()) {
            auto id_selector = data_model()->idSelector().str();
            if (global_bind_target_set->contains(id_selector)) {
              current_target->DispatchEvent(event);
            }
          }
        }
      }
    }
  }
}

lepus::Value Element::GetEventTargetInfo(bool is_core_event) {
  auto dict = lepus::Dictionary::Create();
  if (data_model_ != nullptr) {
    BASE_STATIC_STRING_DECL(kId, "id");
    BASE_STATIC_STRING_DECL(kDataset, "dataset");
    BASE_STATIC_STRING_DECL(kUid, "uid");
    BASE_STATIC_STRING_DECL(kNodeIndex, "nodeIndex");

    dict.get()->SetValue(kId, data_model_->idSelector());
    auto dataset = lepus::Dictionary::Create();
    for (const auto& [key, value] : data_model_->dataset()) {
      dataset.get()->SetValue(key, value);
    }
    dict.get()->SetValue(kDataset, std::move(dataset));
    dict.get()->SetValue(kUid, id_);
    if (element_manager_ &&
        element_manager_->GetEnableEventTargetInfoNodeIndex()) {
      dict.get()->SetValue(kNodeIndex, node_index_);
    }
  }

  // element ref needed in fiber element worklet
  if (is_core_event) {
    BASE_STATIC_STRING_DECL(kElementRefptr, "elementRefptr");
    dict.get()->SetValue(kElementRefptr, fml::RefPtr<tasm::Element>(this));
  }

  return lepus::Value(std::move(dict));
}

lepus::Value Element::GetEventControlInfo(bool is_core_event) {
  auto array = lepus::CArray::Create();
  if (is_core_event) {
    array->emplace_back(ParentComponentIdString());
    array->emplace_back(ParentComponentEntryName());
    array->emplace_back(impl_id());
  } else {
    if (InComponent()) {
      array->emplace_back(false);
      array->emplace_back(ParentComponentIdString());
    } else {
      array->emplace_back(true);
      array->emplace_back("");
    }
  }
  return lepus::Value(std::move(array));
}

bool Element::GetEnableMultiTouchParamsCompatible() {
  return element_manager_->GetEnableMultiTouchParamsCompatible();
}

event::TouchEventState* Element::GetTouchEventState() {
  return ShouldDestroy() ? element_manager_->GetTouchEventState() : nullptr;
}

float Element::GetLayoutsUnitPerPx() {
  return element_manager_->GetLynxEnvConfig().LayoutsUnitPerPx();
}

lepus::Value Element::ResolveTouchTargetPath(int32_t leaf_sign) {
  auto* leaf = element_manager()->node_manager()->Get(leaf_sign);
  base::InlineVector<int32_t, 4> ancestors;
  // Paint parents can differ after fixed/z-index promotion. Preserve the
  // UI-selected leaf and restore its complete logical Element ancestry.
  for (auto* node = leaf; node; node = node->parent()) {
    ancestors.emplace_back(node->impl_id());
  }
  auto targets = lepus::CArray::Create();
  for (auto node = ancestors.rbegin(); node != ancestors.rend(); ++node) {
    targets->emplace_back(*node);
  }
  return lepus::Value(std::move(targets));
}

lepus::Value Element::InvokeMethod(const base::String& method,
                                   const lepus::Value& params,
                                   std::string* error) {
  BASE_STATIC_STRING_DECL(kInputRequestToken, "requestToken");
  const auto request = params.ToLepusValue(true);
  if (method == "getGeometry") {
    return QueryGeometry(request);
  }
  if (method == "textEditCommand") {
    // Capture the edit payload, including its command ID and pixel values.
    // Run it after native input creation and previously queued focus ops.
    AppendPendingInvokeTask([this, request] {
      EnqueueInvoke("textEditCommand", pub::ValueImplLepus(request),
                    [](int32_t, const pub::Value&) {});
    });
    return lepus::Value(true);
  }
  if (method == "getInputAncestors") {
    auto ancestors = lepus::CArray::Create();
    for (auto* node : FiberNodeInfo::PathToRoot(this)) {
      ancestors->emplace_back(node->impl_id());
    }
    return lepus::Value(std::move(ancestors));
  }
  if (method == "requestInputFocus" || method == "clearInputFocus") {
    const bool focused = method == "requestInputFocus";
    const auto token = request.GetProperty(kInputRequestToken);
    if (!token.IsString() || token.String().empty()) {
      *error = "Input focus requires a nonempty requestToken";
      return {};
    }
    if (!element_manager_->root()) {
      *error = "Input focus requires a Page";
      return {};
    }
    element_manager_->painting_context()->RequestInputFocus(impl_id(), focused,
                                                            token.StdString());
    return lepus::Value(true);
  }
  *error = "Unsupported element method: " + method.str();
  return {};
}

void Element::SetCustomLayerTransform(const gfx::Matrix44& transform) {
  if (!custom_layer_transform_) {
    custom_layer_transform_ = std::make_unique<gfx::Matrix44>(transform);
  } else {
    *custom_layer_transform_ = transform;
  }
  custom_layer_transform_updated_ = true;
}

void Element::EndCustomLayerTransformUpdate() {
  // A callback that omits its transform restores the CSS/default matrix.
  if (!custom_layer_transform_updated_) {
    custom_layer_transform_.reset();
  }
}

void Element::UpdateScrollOffset(float x, float y) {
  scroll_offset_x_ = x;
  scroll_offset_y_ = y;
}

void Element::UpdateStickyTranslation(float x, float y) {
  sticky_translation_x_ = x;
  sticky_translation_y_ = y;
}

void Element::UpdatePlatformRootOffset(float x, float y) {
  *platform_root_offset_ = {x, y};
}

starlight::LayoutResultForRendering Element::layout_result() {
  auto layout_result = starlight::LayoutResultForRendering();
  layout_result.size_ = FloatSize(width(), height());
  layout_result.offset_ = starlight::FloatPoint(left(), top());
  layout_result.padding_ = ConvertToDirectionValue(paddings_);
  layout_result.margin_ = ConvertToDirectionValue(margins_);
  layout_result.border_ = ConvertToDirectionValue(borders_);
  return layout_result;
}

void Element::UpdateGlobalInsertionOrder() {
  global_insertion_order_ = element_manager()->GenerateGlobalInsertionOrder();
}

Element* Element::root_virtual_parent() {
  Element* root_virtual = virtual_parent_;
  while (root_virtual && root_virtual->virtual_parent() != nullptr) {
    root_virtual = root_virtual->virtual_parent();
  }
  return root_virtual;
}

Element* Element::FindFirstNonVirtualRenderAncestor() {
  auto* current = this;
  while (current && current->is_virtual()) {
    current = current->render_parent();
  }
  return current;
}

Element* Element::FindFirstNonVirtualRenderSibling() {
  auto* current = this;
  while (current && current->is_virtual()) {
    current = current->next_render_sibling();
  }
  return current;
}

Element* Element::FindFirstNonWrapperRenderAncestor() {
  auto* current = this;
  while (current && current->is_wrapper()) {
    auto* parent = current->render_parent();
    if (!parent) {
      break;
    }
    current = parent;
  }
  return current;
}

Element* Element::FindFirstNonWrapperChildOrSibling() {
  auto* current = this;
  while (current) {
    if (!current->is_wrapper()) {
      return current;
    }

    auto* first_child = current->first_render_child();
    if (first_child) {
      if (!first_child->is_wrapper()) {
        return first_child;
      }
      auto* candidate = first_child->FindFirstNonWrapperChildOrSibling();
      if (candidate && !candidate->is_wrapper()) {
        return candidate;
      }
    }

    current = current->next_render_sibling();
  }
  return current;
}

// TODO: Place logic in Element for now. If other module need to apply
// same logic, move it to css_property
Element::DirectionMapping Element::CheckDirectionMapping(CSSPropertyID css_id) {
  static const base::NoDestructor<
      std::array<Element::DirectionMapping, kPropertyEnd>>
      kDirectionMappingProperty([]() {
        std::array<Element::DirectionMapping, kPropertyEnd>
            property_mapping_array;
        std::fill(property_mapping_array.begin(), property_mapping_array.end(),
                  Element::DirectionMapping());
#define DECLARE_DIRECTION_MAPPING(name, is_logic, ltr_value, rtl_value) \
  property_mapping_array[kPropertyID##name] =                           \
      Element::DirectionMapping(is_logic, ltr_value, rtl_value);
        FOREACH_DIRECTION_MAPPING_PROPERTY(DECLARE_DIRECTION_MAPPING)
#undef DECLARE_DIRECTION_MAPPING
        return property_mapping_array;
      }());

  return (*kDirectionMappingProperty)[css_id];
}

Element* Element::Sibling(int offset) const {
  if (!parent_) return nullptr;
  auto index = parent_->IndexOf(this);
  // We know the index can't be -1
  return parent_->GetChildAt(index + offset);
}

bool Element::InComponent() const {
  auto* p = GetParentComponentElement();
  if (p) {
    return !(p->is_page());
  }
  return false;
}

/**
 * A key function to get parent component's element
 */
Element* Element::GetParentComponentElement() const {
  if (IsDetached()) {
    // if the Element is not attached, it is meaningless to return parent
    // component, and more important, the parent component may be destroyed!
    return nullptr;
  }
  ResolveParentComponentElement();
  return parent_component_element_;
}

std::string Element::ParentComponentIdString() const {
  auto* p = GetParentComponentElement();
  if (p) {
    return static_cast<ComponentElement*>(p)->component_id().str();
  }
  return "";
}

const std::string& Element::ParentComponentEntryName() const {
  auto* p = GetParentComponentElement();
  if (p) {
    return static_cast<ComponentElement*>(p)->GetEntryName();
  }
  static const std::string kDefaultEntryName(DEFAULT_ENTRY_NAME);
  return kDefaultEntryName;
}

/**
 * A function to resolve parent component element CSSFragment
 */
void Element::ResolveParentComponentElement() const {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_RESOLVE_PARENT_COMPONENT);
  // parent_component_unique_id_ less than page element element id is invalid.
  if (!parent_component_element_ &&
      parent_component_unique_id_ >= kInitialImplId) {
    if (element_manager()->GetPageElement() != nullptr &&
        parent_component_unique_id_ ==
            element_manager()->GetPageElement()->impl_id()) {
      // fast path: if parent_component_unique_id is page element's id, set
      // parent_component_element to page_element
      parent_component_element_ = element_manager()->GetPageElement();
    } else {
      ResolveParentComponentElementImpl();
    }
  }
}

void Element::ResolveParentComponentElementImpl() const {
  if (this->parent() == nullptr) {
    return;
  }

  Element* anchor = this->parent();
  while (anchor != nullptr) {
    if (anchor->parent_component_unique_id_ == parent_component_unique_id_ &&
        anchor->parent_component_element_ != nullptr) {
      // anchor element has identical parent_component_element with current
      // element, reuse anchor element's parent component element
      parent_component_element_ = anchor->parent_component_element_;
      return;
    }

    if (anchor->impl_id() == parent_component_unique_id_) {
      // anchor element is current element's parent component element
      parent_component_element_ = anchor;
      return;
    }

    anchor = anchor->parent();
  }
}

bool Element::IsInheritable(CSSPropertyID id) const {
  if (!IsCSSInheritanceEnabled()) {
    return false;
  }

  if (!element_manager_->GetDynamicCSSConfigs().custom_inherit_list_.empty()) {
    return element_manager_->GetDynamicCSSConfigs().custom_inherit_list_.count(
        id);
  }

  return DynamicCSSStylesManager::GetInheritableProps().count(id);
}

bool Element::IsDirectionChangedEnabled() const {
  // FIXME(linxs): we just use enable_css_inheritance_ to indicate is enable
  // direction temporarily
  // DirectionChange is enabled by default in RadonArch mode.
  // TODO(kechenglong): Avoid using IsRadonArch() & IsFiberArch() in Dom layer.
  return IsRadonArch() || element_manager_->GetCSSInheritance();
}

std::pair<bool, CSSPropertyID> Element::ConvertRtlCSSPropertyID(
    CSSPropertyID id) {
  auto direction_mapping = CheckDirectionMapping(id);
  bool is_logic_property = direction_mapping.is_logic_;

  // default ltr_property/rtl_property for CSSProperty is kPropertyStart.
  bool is_direction_aware_property =
      direction_mapping.ltr_property_ != kPropertyStart ||
      direction_mapping.rtl_property_ != kPropertyStart;
  if (is_direction_aware_property) {
    // When in LynxRTL mode or RTL mode with current property is a logic
    // property, use RTL CSSPropertyID, other wise use LTR CSSPropertyID
    auto current_direction = computed_css_style()->GetDirection();
    bool use_rtl_value = (IsRTL(current_direction) && is_logic_property) ||
                         IsLynxRTL(current_direction);
    return std::make_pair(true, use_rtl_value
                                    ? direction_mapping.rtl_property_
                                    : direction_mapping.ltr_property_);
  }
  return std::make_pair(false, id);
}

int32_t Element::IndexOf(const Element* child) const {
  for (auto it = scoped_children_.begin(); it != scoped_children_.end(); ++it) {
    if (it->get() == child) {
      return static_cast<int>(std::distance(scoped_children_.begin(), it));
    }
  }
  return -1;
}

Element* Element::GetChildAt(size_t index) {
  if (index >= scoped_children_.size()) {
    return nullptr;
  }
  return scoped_children_[index].get();
}

size_t Element::GetChildCount() { return scoped_children_.size(); }

ElementChildrenArray Element::GetChildren() {
  ElementChildrenArray ret;
  ret.reserve(scoped_children_.size());
  for (const auto& child : scoped_children_) {
    ret.push_back(child.get());
  }
  return ret;
}

Element* Element::first_child() const {
  return scoped_children_.empty() ? nullptr : scoped_children_.front().get();
}

Element* Element::last_child() const {
  return scoped_children_.empty() ? nullptr : scoped_children_.back().get();
}

void Element::LogNodeInfo() {
  LOGE("FiberElement node ,this:"
       << this << ", tag:" << tag_.str() << ",id:" << id_
       << (!data_model_->idSelector().empty() ? data_model_->idSelector().str()
                                              : "")
       << ", first class:"
       << (data_model_->classes().size() > 0 ? data_model_->classes()[0].str()
                                             : ""));
}

bool Element::NeedPropagateInheritedDirtyFlag(bool force_propagate) {
  // When level order traversing is enabled, mark kDirtyPropagateInherited is
  // performed before FlushActions.
  return children_propagate_inherited_styles_flag_ &&
         (force_propagate ||
          (!element_manager()->GetEnableParallelElement() ||
           !element_manager()->EnableLevelOrderTraversing()));
}

bool Element::CheckHasIdMapInCSSFragment() {
  auto* css_fragment = GetRelatedCSSFragment();
  // resolve styles from css fragment
  if (css_fragment && css_fragment->HasIdSelector()) {
    return true;
  }
  return false;
}

void Element::HandleBeforeFlushActionsTask(
    base::MoveOnlyClosure<void> operation,
    int32_t predicate_parallel_flush_flag) {
  if ((this->parallel_flush_ & predicate_parallel_flush_flag) > 0) {
    parallel_before_flush_action_tasks_->emplace_back(std::move(operation));
  } else {
    operation();
  }
}

void Element::VerifyKeyframePropsChangedHandling() {
  if (has_keyframe_props_changed_) {
    // Throw exception on purpose in debug mode or UT to indicate that
    // keyframe_props is not handled properly in this flow
    DCHECK(!has_keyframe_props_changed_);
    has_keyframe_props_changed_ = false;
    needs_keyframe_effect_rebuild_ = false;
  }
}

bool Element::IfNeedsUpdateLayoutInfo() {
  if (sl_node_ == nullptr) {
    return false;
  }
  return sl_node_->GetHasNewLayout();
}

void Element::ResetStyleSheet() { style_sheet_ = nullptr; }

void Element::VisitStyleScopeDescendants(StyleScopeVisitor visit,
                                         const void* context) {
  const auto descend = [&](const auto& child) {
    visit(child.get(), context);
    if (!child->HasShadowRoot()) {
      child->VisitStyleScopeDescendants(visit, context);
    }
  };
  for (const auto& child : scoped_children_) descend(child);
  if (scoped_virtual_children_) {
    for (const auto& child : *scoped_virtual_children_) descend(child);
  }
}

void Element::ChangeStyleScopeForSubtree(Element* parent, Element* host) {
  if (can_bind_initial_style_scope_ && !scheduler_adapter_ &&
      resolve_status_ == AsyncResolveStatus::kCreated && IsNewlyCreated() &&
      !HasShadowRoot() && scoped_children_.empty() &&
      (!scoped_virtual_children_ || scoped_virtual_children_->empty()) &&
      !style_sheet_ && !has_extreme_parsed_styles_ &&
      parsed_styles_map_.empty() && !custom_properties_.Get() &&
      data_model()->css_variables_map().empty() && !css_keyframe_manager_) {
    parent_ = parent;
    style_scope_host_ = host;
    MarkStyleDirty(false);
    return;
  }
  if (element_manager_ &&
      element_manager_->CSSFragmentParsingOnTASMWorkerMTSRender()) {
    element_manager_->GetTasmWorkerTaskRunner()->WaitForCompletion();
  }
  parent_ = parent;
  SetStyleScopeHost(host);
  if (!HasShadowRoot()) {
    ForEachStyleScopeDescendant(
        [host](Element* element) { element->SetStyleScopeHost(host); });
  }
}

void Element::SetStyleScopeHost(Element* host) {
  style_scope_host_ = host;
  // All currently referenced keyframes may have a different definition.
  InvalidateStyleSheet(nullptr);
  if (HasShadowRoot()) InvalidateShadowDescendantKeyframes(host, nullptr);
}

void Element::InvalidateMatchedStyle() {
  ClearExtremeParsedStyles();
  // Preserve the old legacy declarations until resolve can report removals to
  // inheriting descendants, including descendants inside another shadow tree.
  if (element_manager_ && !element_manager_->EnableNewStylingPipeline()) {
    needs_style_sheet_variable_diff_ =
        !data_model()->css_variables_map().empty();
  } else {
    data_model()->set_css_variables_map(CSSVariableMap{});
  }
  MarkCustomPropertiesDirty();
  MarkStyleDirty(false);
}

void Element::InvalidateStyleSheet(
    const base::LinearFlatSet<base::String>* changed_keyframes) {
  // Inspector-only nodes have no style data to invalidate.
  if (!data_model()) return;
  invalidation_lists_.descendants.clear_and_shrink();
  ResetStyleSheet();
  InvalidateMatchedStyle();
  InvalidateReferencedKeyframes(GetStyleScopeHost(), changed_keyframes);
}

void Element::InvalidateShadowDescendantKeyframes(
    Element* changed_scope,
    const base::LinearFlatSet<base::String>* changed_names) {
  ForEachStyleScopeDescendant([&](Element* child) {
    if (child->InvalidateReferencedKeyframes(changed_scope, changed_names)) {
      child->MarkStyleDirty();
    }
    if (child->HasShadowRoot()) {
      child->InvalidateShadowDescendantKeyframes(changed_scope, changed_names);
    }
  });
}

bool Element::InvalidateReferencedKeyframes(
    Element* changed_scope,
    const base::LinearFlatSet<base::String>* changed_keyframes) {
  // C++ consumes keyframes before routing playback to a backend. Keep
  // stylesheet invalidation on this builder path as backends evolve;
  // legacy platform animators resolve and cache keyframes independently.
  if ((changed_keyframes && changed_keyframes->empty()) ||
      !css_keyframe_manager_ || !use_cpp_animation_builder()) {
    return false;
  }
  bool invalidated = false;
  for (const auto& data : computed_css_style()->animation_data()) {
    if (changed_keyframes && !changed_keyframes->count(data.name)) continue;
    // A nearer definition hides edits farther out; unrelated shadow trees
    // cannot be reached at all. Never disturb an imperative animation.
    if (keyframes_map_ && keyframes_map_->count(data.name)) continue;
    auto* scope = GetAnimationNameScopeHost();
    while (
        scope && scope != changed_scope &&
        !scope->ShadowStyleScope()->Fragment()->GetKeyframesRule(data.name)) {
      scope = scope->GetStyleScopeHost();
    }
    if (scope == changed_scope) {
      has_keyframe_props_changed_ = true;
      css_keyframe_manager_->InvalidateKeyframes(data.name);
      invalidated = true;
    }
  }
  return invalidated;
}

void Element::ResetSheetRecursively(
    const std::shared_ptr<CSSStyleSheetManager>& manager) {
  if (is_page() || is_component() || css_id_ != kInvalidCssId) {
    set_style_sheet_manager(manager);
  }

  // reset style sheet.
  ResetStyleSheet();
  for (const auto& child : children()) {
    child->ResetSheetRecursively(manager);
  }
}

const base::String& Element::GetRawInlineStyles() {
  return full_raw_inline_style_;
}

void Element::SetRawInlineStyles(base::String value) {
  full_raw_inline_style_ = std::move(value);
  MarkDirty(kDirtyStyle);
}

void Element::SetDefaultOverflow(bool visible) {
  computed_css_style()->SetOverflowDefaultVisible(visible);
}

void Element::DestroyPlatformNode() {
  imperative_animation_metadata_.reset();
  ClearImperativeAnimationState();
  if (element_container() && has_painting_node_) {
    element_container()->Destroy();
  }
  has_painting_node_ = false;
  MarkPlatformNodeDestroyed();
}

void Element::MarkPlatformNodeDestroyed() {
  for (size_t i = 0; i < GetChildCount(); ++i) {
    auto* child = GetChildAt(i);
    // Element may be referenced by JS engine. Just clear the parent-child
    // relationship.
    if (child->parent_ == this) {
      child->set_parent(nullptr);
    }
    if (child->render_parent_ == this) {
      child->render_parent_ = nullptr;
    }
  }
  if (scoped_virtual_children_.has_value()) {
    for (size_t i = 0; i < scoped_virtual_children_->size(); ++i) {
      auto* virtual_child = (*scoped_virtual_children_)[i].get();
      if (virtual_child->parent_ == this) {
        virtual_child->set_parent(nullptr);
      }
    }
  }
  // clear element's children only in radon or radon compatible mode.
  scoped_children_.clear();
  scoped_virtual_children_.reset();
  logical_children_.clear();
}

void Element::ConvertToInlineElement() {
  MarkAsInline();
  for (auto& child : scoped_children_) {
    child->ConvertToInlineElement();
  }
}

void Element::SetStyle(CSSPropertyID id, const lepus::Value& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_SET_STYLE);

  // When the `SetStyle` API is called, the `SetRawInlineStyles` API might
  // already have been invoked. In this case, it is necessary to call
  // `ProcessFullRawInlineStyle` first to ensure that `full_raw_inline_style_`
  // is set into `current_raw_inline_styles_`. Otherwise, `SetRawInlineStyles`
  // might override the `SetStyle` call, leading to unexpected behavior.
  ProcessFullRawInlineStyle(nullptr);

  if (!value.IsEmpty()) {
    current_raw_inline_styles_->insert_or_assign(id, value);
  } else if (current_raw_inline_styles_.has_value()) {
    current_raw_inline_styles_->erase(id);
  }

  MarkDirty(kDirtyStyle);

  if (has_extreme_parsed_styles_ && !only_selector_extreme_parsed_styles_) {
    has_extreme_parsed_styles_ = false;
    extreme_parsed_styles_.reset();
  }

  // Only exec the following expr when ENABLE_INSPECTOR, such that devtool can
  // get element's inline style.
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_manager_ && element_manager_->IsDomTreeEnabled()) {
      if (value.IsEmpty()) {
        data_model()->ResetInlineStyle(id);
      } else {
        data_model()->SetInlineStyle(id, value,
                                     element_manager_->GetCSSParserConfigs());
      }
    }
  });
}

void Element::RemoveAllInlineStyles() {
  // Only exec the following expr when ENABLE_INSPECTOR, such that devtool can
  // get element's inline style.
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_manager_ && element_manager_->IsDomTreeEnabled() &&
        current_raw_inline_styles_.has_value()) {
      for (const auto& pair : *current_raw_inline_styles_) {
        const static base::String kNull;
        data_model()->SetInlineStyle(pair.first, kNull,
                                     element_manager_->GetCSSParserConfigs());
      }
    }
  });

  full_raw_inline_style_ = base::String();
  current_raw_inline_styles_.reset();
  current_raw_inline_custom_properties_.reset();

  MarkDirty(kDirtyStyle);
}

void Element::RemoveAllImportantInlineStyles() {
  EXEC_EXPR_FOR_INSPECTOR({
    if (element_manager_ && element_manager_->IsDomTreeEnabled() &&
        current_raw_important_inline_styles_.has_value()) {
      for (const auto& pair : *current_raw_important_inline_styles_) {
        const static base::String kNull;
        data_model()->SetInlineStyle(pair.first, kNull,
                                     element_manager_->GetCSSParserConfigs());
      }
    }
  });

  current_raw_important_inline_styles_.reset();
  MarkDirty(kDirtyStyle);
}

void Element::CacheStyleFromAttributes(CSSPropertyID id, CSSValue&& value) {
  CacheCommittedStyleFromAttributes(id, value);
  styles_from_attributes_->insert_or_assign(id, std::move(value));
}

void Element::CacheStyleFromAttributes(CSSPropertyID id,
                                       const lepus::Value& value) {
  CacheCommittedStyleFromAttributes(id, value);
  UnitHandler::Process(id, value, *styles_from_attributes_,
                       element_manager()->GetCSSParserConfigs());
}

void Element::DidConsumeStyle() {
  if (!styles_from_attributes_.has_value()) {
    return;
  }
  if (styles_from_attributes_->empty()) {
    return;
  }

  ConsumeStyleInternal(*styles_from_attributes_, nullptr,
                       [](auto id, const auto& value) {
                         // Do not skip any style here.
                         return false;
                       });
  styles_from_attributes_.reset();
}

void Element::SetParsedStyles(const ParsedStyles& parsed_styles,
                              const lepus::Value& config) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_SET_PARSED_STYLES);

  constexpr const static char kOnlySelector[] = "selectorParsedStyles";
  const auto& only_selector_prop =
      config.GetProperty(BASE_STATIC_STRING(kOnlySelector));
  if (only_selector_prop.IsBool()) {
    only_selector_extreme_parsed_styles_ = only_selector_prop.Bool();
  }

  // Template-provided declarations belong to the containing tree.
  if (HasShadowRoot()) SetAnimationNameFromHostRule(false);
  has_extreme_parsed_styles_ = true;
  *extreme_parsed_styles_ = parsed_styles.first;
  data_model()->set_css_variables_map(parsed_styles.second);
  MarkDirty(kDirtyStyle);
}

void Element::SetParsedStyles(StyleMap&& parsed_styles,
                              CSSVariableMap&& css_var) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_SET_PARSED_STYLES);
  // Template-provided declarations belong to the containing tree.
  if (HasShadowRoot()) SetAnimationNameFromHostRule(false);
  has_extreme_parsed_styles_ = true;
  only_selector_extreme_parsed_styles_ = false;
  *extreme_parsed_styles_ = std::move(parsed_styles);
  data_model()->set_css_variables_map(std::move(css_var));
  MarkDirty(kDirtyStyle);
}

void Element::SetGestureDetector(const uint32_t gesture_id,
                                 GestureDetectorImpl gesture_detector) {
  data_model_->SetGestureDetector(gesture_id, gesture_detector);
  MarkDirty(kDirtyGesture);
}

void Element::RemoveGestureDetector(const uint32_t gesture_id) {
  data_model_->RemoveGestureDetector(gesture_id);
  MarkDirty(kDirtyGesture);
}

lepus::Value Element::GetComputedStyleByKey(const base::String& key) {
  if (CSSProperty::IsCustomProperty(key.c_str(),
                                    static_cast<uint32_t>(key.length()))) {
    // Read inherited, substituted values from the active styling pipeline.
    const CustomPropertiesMap* custom_properties = nullptr;
    if (element_manager()->EnableNewStylingPipeline()) {
      custom_properties = computed_css_style()->GetCustomProperties();
    } else if (CollectCustomProperties(data_model())) {
      custom_properties = &custom_properties_.Get()->Value();
    }
    if (custom_properties != nullptr) {
      auto it = custom_properties->find(key);
      if (it != custom_properties->end()) {
        return lepus::Value(it->second.AsString());
      }
    }
    return lepus::Value("");
  }

  auto property_id = CSSProperty::GetPropertyID(key);
  if (property_id == tasm::CSSPropertyID::kPropertyEnd) {
    return lepus::Value("");
  }

  return lepus::Value(
      ComputedCSSStyleCssTextHelper().GetComputedStyleByPropertyID(
          property_id, computed_css_style(), layout_result()));
}

bool Element::NeedFullFlushPath(CSSPropertyID id, const CSSValue& value) {
  return value.IsEmpty() || LayoutProperty::IsLayoutOnly(id) ||
         LayoutProperty::IsLayoutWanted(id) ||
         starlight::CSSStyleUtils::IsLayoutRelatedTransform(id, value) ||
         id == kPropertyIDColor || id == kPropertyIDFilter ||
         id == kPropertyIDBoxShadow || id == kPropertyIDBackgroundPosition;
}

void Element::OnPatchFinish(std::shared_ptr<PipelineOptions>& option) {
  element_manager_->OnPatchFinish(option, this);
}

void Element::FlushAnimatedStyleInternal(tasm::CSSPropertyID id,
                                         const tasm::CSSValue& value) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_FLUSH_ANIMATED_STYLE);
  base::AutoReset<bool> animation_style_scope(&is_applying_animation_style_,
                                              true);
  auto trans_id = ConvertRtlCSSPropertyID(id).second;
  if (value != CSSValue()) {
    SetStyleInternal(trans_id, value);
  } else {
    ResetStyleInternal(trans_id);
  }
}

std::optional<CSSValue> Element::GetElementStyle(tasm::CSSPropertyID css_id) {
  if (const auto* value = FindElementStyle(css_id)) {
    return *value;
  }
  return {};
}

const CSSValue* Element::FindElementStyle(CSSPropertyID id) const {
  if (element_manager_ && element_manager_->EnableNewStylingPipeline()) {
    const auto& resolved_values = computed_css_style()->GetResolvedValues();
    const auto iter = resolved_values.find(id);
    return iter == resolved_values.end() ? nullptr : &iter->second;
  }
  return FindLegacyElementStyle(id);
}

const CSSValue* Element::FindLegacyElementStyle(CSSPropertyID id) const {
  auto iter = parsed_styles_map_.find(id);
  if (iter != parsed_styles_map_.end()) {
    return &iter->second;
  }
  if (updated_inherited_styles_.has_value()) {
    const auto inherited = updated_inherited_styles_->find(id);
    if (inherited != updated_inherited_styles_->end()) {
      return &inherited->second;
    }
  }
  return nullptr;
}

const AttrMap& Element::GetAttributesForWorklet() {
  if (data_model() == nullptr) {
    static base::NoDestructor<AttrMap> kEmptyMap =
        base::NoDestructor<AttrMap>{};
    return *kEmptyMap;
  }
  return data_model()->attributes();
}

void Element::SetCSSID(int32_t id) {
  if (css_id_ != id) {
    ResetStyleSheet();
    css_id_ = id;
  }
}

}  // namespace tasm
}  // namespace lynx

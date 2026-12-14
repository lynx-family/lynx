// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fiber/element_simple_style.h"

#include <algorithm>
#include <utility>

#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/simple_styling/simple_style_resolver.h"
#include "core/renderer/trace/renderer_trace_event_def.h"

namespace lynx::tasm {

ElementSimpleStyle &Element::EnsureSimpleStyle() {
  if (!simple_style_) {
    simple_style_ = std::make_unique<ElementSimpleStyle>(*this);
  }
  return *simple_style_;
}

void ElementSimpleStyle::CloneCommittedTo(Element &target,
                                          bool clone_resolved_props) const {
  // An unresolved clone inherits dirty bits but not the authored objects.
  // It still needs an empty sink to consume those bits in its first flush.
  const bool pending = target.dirty_ & (Element::kDirtyStyleObjects |
                                        Element::kDirtyDynamicStyleObjects);
  if (!pending && !simple_style_direction_ &&
      !(clone_resolved_props && parsed_dynamic_styles_map_)) {
    return;
  }
  auto &copy = target.EnsureSimpleStyle();
  copy.simple_style_direction_ = simple_style_direction_;
  if (clone_resolved_props) {
    copy.parsed_dynamic_styles_map_ = parsed_dynamic_styles_map_;
  }
}

void ElementSimpleStyle::MarkSimpleStyleDirty(uint32_t dirty_bits) {
  if (!element_.element_manager_ ||
      !element_.element_manager_->EnableSimpleStyleNoPatchOptimization()) {
    dirty_bits |= Element::kDirtyForceUpdate;
  }
  element_.MarkDirty(dirty_bits);
}

void ElementSimpleStyle::SetStyleObjects(
    std::unique_ptr<style::StyleObject *, style::StyleObjectArrayDeleter>
        style_objects) {
  last_style_objects_ = std::move(style_objects_);

  style_objects_ = std::move(style_objects);

  MarkSimpleStyleDirty(Element::kDirtyStyleObjects);
}

void ElementSimpleStyle::ReplaceDynamicSimpleStyles(
    style::DynamicStyleObjectRef new_style_object) {
  const bool has_committed_dynamic = parsed_dynamic_styles_map_.has_value() &&
                                     !parsed_dynamic_styles_map_->empty();
  // Pure no-op: no incoming source, no current source, and no committed
  // dynamic state to clear.
  if (!new_style_object && !dynamic_simple_object_ && !has_committed_dynamic) {
    return;
  }

  dynamic_simple_object_ = std::move(new_style_object);
  MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
}

void ElementSimpleStyle::AddDynamicSimpleStyles(tasm::StyleMap &&new_styles) {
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
    MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
    return;
  }

  dynamic_simple_object_->MergeStyleMap(std::move(new_styles));
  MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
}

void ElementSimpleStyle::RemoveDynamicSimpleStyleKV(tasm::CSSPropertyID id) {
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
  MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
}

void ElementSimpleStyle::AddDynamicSimpleStyleKV(tasm::CSSPropertyID id,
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
    MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
    return;
  }

  dynamic_simple_object_->UpdateStyleMap(id, std::move(value));
  MarkSimpleStyleDirty(Element::kDirtyDynamicStyleObjects);
}

void ElementSimpleStyle::RecordSimpleStyleDirection(const CSSValue &value) {
  if (value.IsEmpty()) return;
  if (simple_style_direction_ || (element_.dirty_ & Element::kDirtyCreated)) {
    simple_style_direction_ = value.GetEnum<starlight::DirectionType>();
  } else {
    LOGE("SimpleStyle direction must be declared at creation.");
  }
}

void ElementSimpleStyle::CommitSimpleStyleDirection() {
  const auto old_direction = element_.computed_css_style()->GetDirection();
  const auto new_direction = *simple_style_direction_;
  if (old_direction == new_direction) return;

  CSSIDBitset old_positions;
  CSSIDBitset new_positions;
  const auto resolve = [](const Element::DirectionMapping &mapping,
                          starlight::DirectionType direction) {
    const bool rtl =
        IsLynxRTL(direction) || (mapping.is_logic_ && IsRTL(direction));
    return rtl ? mapping.rtl_property_ : mapping.ltr_property_;
  };
  element_.SetStyleInternal(kPropertyIDDirection, CSSValue(new_direction));

  const auto apply = [&](const StyleMap &styles) {
    for (const auto &[id, value] : styles) {
      // Static values are applied first, so empty dynamic overrides already
      // fall back to their static values.
      if (value.IsEmpty()) continue;
      const auto mapping = element_.CheckDirectionMapping(id);
      if (mapping.ltr_property_ == kPropertyStart &&
          mapping.rtl_property_ == kPropertyStart) {
        continue;
      }
      const auto old_id = resolve(mapping, old_direction);
      const auto new_id = resolve(mapping, new_direction);
      if (old_id != new_id) old_positions.Set(old_id);
      new_positions.Set(new_id);
      element_.SetStyleInternal(new_id, value);
    }
  };
  if (element_.element_manager_->EnablePropertyBasedSimpleStyle()) {
    apply(element_.parsed_styles_map_);
    if (parsed_dynamic_styles_map_) apply(*parsed_dynamic_styles_map_);
  } else {
    // The resolver has already decoded these objects.
    for (auto **it = style_objects_.get(); it && *it; ++it) {
      apply((*it)->Properties());
    }
  }
  for (auto id : old_positions) {
    if (!new_positions.Has(id)) element_.ResetStyleInternal(id);
  }
  element_.MarkDirty(Element::kDirtyForceUpdate);
}

void ElementSimpleStyle::ApplySimpleStyleWithoutTail(
    const tasm::CSSPropertyID id, const tasm::CSSValue &value) {
  EXEC_EXPR_FOR_INSPECTOR(if (element_.element_manager_ &&
                              element_.element_manager_->IsDomTreeEnabled()) {
    if (value.IsEmpty()) {
      element_.data_model()->ResetInlineStyle(id);
    } else {
      element_.data_model()->SetInlineStyle(id, value);
    }
  });
  if (id == kPropertyIDDirection) {
    RecordSimpleStyleDirection(value);
    return;
  }
  const auto resolved_id = simple_style_direction_
                               ? element_.ConvertRtlCSSPropertyID(id).second
                               : id;

  if (value.IsEmpty()) {
    if (id == kPropertyIDFontSize) {
      const auto previous_font_size = element_.GetFontSize();
      element_.ResetFontSize();
      if (base::FloatsNotEqual(previous_font_size, element_.GetFontSize())) {
        element_.MarkDirty(Element::kDirtyForceUpdate);
      }
    }
    element_.ResetStyleInternal(resolved_id);
    return;
  }

  if (id == kPropertyIDFontSize) {
    const auto previous_font_size = element_.GetFontSize();
    element_.SetFontSize(value);
    if (base::FloatsNotEqual(previous_font_size, element_.GetFontSize())) {
      element_.MarkDirty(Element::kDirtyForceUpdate);
    }
    element_.dirty_ &= ~Element::kDirtyFontSize;
  } else {
    element_.SetStyleInternal(resolved_id, value);
  }
}

void ElementSimpleStyle::ApplySimpleStylesWithoutTail(
    const tasm::StyleMap &style_map) {
  std::for_each(style_map.begin(), style_map.end(),
                [this](const auto &pair) -> void {
                  ApplySimpleStyleWithoutTail(pair.first, pair.second);
                });
}

void ElementSimpleStyle::ApplyDynamicSimpleStylesWithoutTail() {
  if (!parsed_dynamic_styles_map_) return;
  style::SimpleStyleResolver::ApplyDynamicValues(
      *parsed_dynamic_styles_map_, element_.parsed_styles_map_,
      [this](CSSPropertyID id, const CSSValue &value) {
        ApplySimpleStyleWithoutTail(id, value);
      });
}

void ElementSimpleStyle::FinalizeSimpleStyleUpdate() {
  if (simple_style_direction_ &&
      !(element_.dirty_ &
        (Element::kDirtyStyleObjects | Element::kDirtyDynamicStyleObjects))) {
    CommitSimpleStyleDirection();
  }
  if (element_.has_keyframe_props_changed_) {
    element_.HandleDelayTask(
        [element = &element_]() { element->HandleKeyframePropsChange(); });
    if (!element_.use_cpp_animation_builder()) {
      element_.PushToBundle(kPropertyIDAnimation);
    }
  }

  if (element_.has_transition_props_changed_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_TRANSITION_PROPS,
                [this](lynx::perfetto::EventContext ctx) {
                  element_.UpdateTraceDebugInfo(ctx.event());
                });
    if (!element_.use_cpp_animation_builder()) {
      element_.PushToBundle(kPropertyIDTransition);
    } else {
      element_.SetDataToNativeTransitionAnimator();
    }
    element_.has_transition_props_changed_ = false;
  }
  EXEC_EXPR_FOR_INSPECTOR(
      element_.element_manager()->OnElementNodeSetForInspector(&element_););
  if (!element_.element_manager_->EnableSimpleStyleNoPatchOptimization() ||
      element_.prop_bundle_ || element_.layout_bundle_ ||
      element_.computed_css_style()->IsDirty()) {
    element_.MarkDirty(Element::kDirtyForceUpdate);
  }
}

void ElementSimpleStyle::UpdateSimpleStyles(tasm::StyleMap &&style_map) {
  element_.parsed_styles_map_ = std::move(style_map);
  ApplySimpleStylesWithoutTail(element_.parsed_styles_map_);
  FinalizeSimpleStyleUpdate();
}

void ElementSimpleStyle::UpdateStaticAndDynamicSimpleStyles(
    tasm::StyleMap &&style_map, tasm::StyleMap &&dynamic_style_map) {
  element_.parsed_styles_map_ = std::move(style_map);
  if (dynamic_style_map.empty()) {
    parsed_dynamic_styles_map_.reset();
  } else {
    *parsed_dynamic_styles_map_ = std::move(dynamic_style_map);
  }

  ApplySimpleStylesWithoutTail(element_.parsed_styles_map_);
  ApplyDynamicSimpleStylesWithoutTail();
  FinalizeSimpleStyleUpdate();
}

void ElementSimpleStyle::UpdateDynamicSimpleStyles(tasm::StyleMap &&style_map) {
  if (style_map.empty()) {
    parsed_dynamic_styles_map_.reset();
  } else {
    *parsed_dynamic_styles_map_ = std::move(style_map);
  }

  ApplyDynamicSimpleStylesWithoutTail();
  FinalizeSimpleStyleUpdate();
}

void ElementSimpleStyle::UpdateSimpleStyles(const tasm::StyleMap &style_map) {
  ApplySimpleStylesWithoutTail(style_map);
  FinalizeSimpleStyleUpdate();
}

void ElementSimpleStyle::ResetSimpleStyle(const tasm::CSSPropertyID id,
                                          const tasm::CSSValue &value) {
  ApplySimpleStyleWithoutTail(id, value);
}

void ElementSimpleStyle::ResetSimpleStyle(const tasm::CSSPropertyID id) {
  ApplySimpleStyleWithoutTail(id, CSSValue());
}

void ElementSimpleStyle::Resolve() {
  const bool static_dirty =
      (element_.dirty_ & Element::kDirtyStyleObjects) != 0;
  const bool dynamic_dirty =
      (element_.dirty_ & Element::kDirtyDynamicStyleObjects) != 0;
  if (!static_dirty && !dynamic_dirty) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_HANDLE_STYLE_OBJECTS);
  if (element_.element_manager_->EnablePropertyBasedSimpleStyle()) {
    style::SimpleStyleResolver::ResolveProperties(
        {element_.parsed_styles_map_, style_objects_.get(), static_dirty},
        {parsed_dynamic_styles_map_.get(), dynamic_simple_object_.get(),
         dynamic_dirty},
        *this);
  } else if (static_dirty) {
    DCHECK(!dynamic_dirty)
        << "dynamic simple style requires property-based simple style";
    style::SimpleStyleResolver::ResolveObjects(last_style_objects_.get(),
                                               style_objects_.get(), *this);
  }
  if (simple_style_direction_) CommitSimpleStyleDirection();
  element_.dirty_ &=
      ~(Element::kDirtyStyleObjects | Element::kDirtyDynamicStyleObjects);
}

}  // namespace lynx::tasm

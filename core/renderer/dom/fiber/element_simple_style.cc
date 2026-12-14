// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <memory>
#include <utility>

#include "base/include/float_comparison.h"
#include "base/include/log/logging.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/style_resolver.h"
#include "core/renderer/trace/renderer_trace_event_def.h"

namespace lynx::tasm {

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

}  // namespace lynx::tasm

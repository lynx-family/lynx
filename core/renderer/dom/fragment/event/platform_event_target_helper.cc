// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stack>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/float_comparison.h"
#include "base/include/string/string_number_convert.h"
#include "base/include/value/array.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "gfx/public/display_list_reader.h"

namespace lynx {
namespace tasm {

struct PlatformEventPropNameHash {
  size_t operator()(PlatformEventPropName name) const {
    return static_cast<size_t>(name);
  }
};

using EventPropValueSetter = void (*)(PlatformEventTarget*,
                                      const lepus::Value&);

void CopyPoint(float res[2], const float point[2]) {
  std::memmove(res, point, sizeof(float) * 2);
}

void CopyRect(float res[4], const float rect[4]) {
  std::memmove(res, rect, sizeof(float) * 4);
}

void MapPointWithTransform(float point[2],
                           const fml::RefPtr<PlatformEventTarget>& target) {
  if (target != nullptr && target->Transform() != nullptr) {
    target->Transform()->mapPoint(point, point);
  }
}

bool MapPointWithInverseTransform(
    float point[2], const fml::RefPtr<PlatformEventTarget>& target) {
  if (target == nullptr || target->Transform() == nullptr) {
    return true;
  }
  gfx::Matrix44 inverse;
  if (!target->Transform()->invert(&inverse)) {
    return false;
  }
  inverse.mapPoint(point, point);
  return true;
}

void SetUserInteractionEnabled(PlatformEventTarget* target,
                               const lepus::Value& value) {
  target->SetUserInteractionEnabled(EventPropValueToStatus(value) !=
                                    LynxEventPropStatus::kDisable);
}

void SetExposureScreenMarginLeft(PlatformEventTarget* target,
                                 const lepus::Value& value) {
  target->SetExposureScreenMarginLeft(EventPropValueToFloat(value));
}

void SetExposureScreenMarginRight(PlatformEventTarget* target,
                                  const lepus::Value& value) {
  target->SetExposureScreenMarginRight(EventPropValueToFloat(value));
}

void SetExposureScreenMarginTop(PlatformEventTarget* target,
                                const lepus::Value& value) {
  target->SetExposureScreenMarginTop(EventPropValueToFloat(value));
}

void SetExposureScreenMarginBottom(PlatformEventTarget* target,
                                   const lepus::Value& value) {
  target->SetExposureScreenMarginBottom(EventPropValueToFloat(value));
}

void SetExposureUIMarginLeft(PlatformEventTarget* target,
                             const lepus::Value& value) {
  target->SetExposureUIMarginLeft(EventPropValueToFloat(value));
}

void SetExposureUIMarginRight(PlatformEventTarget* target,
                              const lepus::Value& value) {
  target->SetExposureUIMarginRight(EventPropValueToFloat(value));
}

void SetExposureUIMarginTop(PlatformEventTarget* target,
                            const lepus::Value& value) {
  target->SetExposureUIMarginTop(EventPropValueToFloat(value));
}

void SetExposureUIMarginBottom(PlatformEventTarget* target,
                               const lepus::Value& value) {
  target->SetExposureUIMarginBottom(EventPropValueToFloat(value));
}

void SetExposureArea(PlatformEventTarget* target, const lepus::Value& value) {
  target->SetExposureArea(EventPropValueToFloat(value));
}

void SetEnableExposureUIClip(PlatformEventTarget* target,
                             const lepus::Value& value) {
  target->SetEnableExposureUIClip(base::IsZero(EventPropValueToFloat(value))
                                      ? LynxEventPropStatus::kDisable
                                      : LynxEventPropStatus::kEnable);
}

LynxEventPropStatus EventPropValueToStatus(const lepus::Value& value) {
  if (value.IsNil() || value.IsUndefined()) {
    return LynxEventPropStatus::kUndefined;
  }
  if (value.IsString()) {
    const auto& string_value = value.StdString();
    if (string_value == "true") {
      return LynxEventPropStatus::kEnable;
    }
    if (string_value == "false") {
      return LynxEventPropStatus::kDisable;
    }
  }
  return base::IsZero(EventPropValueToFloat(value))
             ? LynxEventPropStatus::kDisable
             : LynxEventPropStatus::kEnable;
}

void SetEventThrough(PlatformEventTarget* target, const lepus::Value& value) {
  target->SetEventThrough(EventPropValueToStatus(value));
}

void SetIgnoreFocus(PlatformEventTarget* target, const lepus::Value& value) {
  target->SetIgnoreFocus(EventPropValueToStatus(value));
}

void SetTouchPseudoPropagation(PlatformEventTarget* target,
                               const lepus::Value& value) {
  // Keep parity with platform targets: absent and non-boolean values use the
  // default propagation behavior.
  target->SetTouchPseudoPropagation(!value.IsBool() || value.Bool());
}

bool ParseEventRegionSizeValue(
    const lepus::Value& value,
    PlatformEventTarget::EventRegionSizeValue* result) {
  if (result == nullptr || !value.IsString()) {
    return false;
  }

  const auto string_value = value.StdString();
  using Type = PlatformEventTarget::EventRegionSizeValue::Type;
  Type type = Type::kPlatformUnit;
  size_t suffix_length = 0;
  if (string_value.size() > 3 &&
      string_value.compare(string_value.size() - 3, 3, "rpx") == 0) {
    type = Type::kRpx;
    suffix_length = 3;
  } else if (string_value.size() > 3 &&
             string_value.compare(string_value.size() - 3, 3, "ppx") == 0) {
    type = Type::kPhysicalPx;
    suffix_length = 3;
  } else if (!string_value.empty() && string_value.back() == '%') {
    type = Type::kPercentage;
    suffix_length = 1;
  } else if (string_value.size() >= 2 &&
             string_value.compare(string_value.size() - 2, 2, "px") == 0) {
    type = Type::kCssPx;
    suffix_length = 2;
  }

  const auto number_string =
      string_value.substr(0, string_value.size() - suffix_length);
  float number = 0.f;
  if (!base::StringToFloat(number_string, number, true) ||
      !std::isfinite(number)) {
    return false;
  }

  result->type = type;
  result->value = type == Type::kPercentage ? number / 100.f : number;
  return true;
}

void MergeHitSlopEventProp(PlatformEventBundle* bundle,
                           const PlatformEventBundle* previous) {
  if (bundle == nullptr || previous == nullptr) {
    return;
  }
  const auto current_it =
      bundle->EventProps().find(PlatformEventPropName::kHitSlop);
  if (current_it == bundle->EventProps().end()) {
    return;
  }
  const auto previous_it =
      previous->EventProps().find(PlatformEventPropName::kHitSlop);
  if (previous_it == previous->EventProps().end()) {
    return;
  }
  const auto& value = current_it->second;
  if (value.IsNil() || value.IsUndefined()) {
    return;
  }
  PlatformEventTarget::EventRegionSizeValue parsed;
  if (!value.IsObject()) {
    if (!ParseEventRegionSizeValue(value, &parsed)) {
      bundle->SetEventProp(PlatformEventPropName::kHitSlop,
                           previous_it->second);
    }
    return;
  }

  const auto& previous_value = previous_it->second;
  auto merged = lepus::Dictionary::Create();
  for (const auto* name : {"left", "top", "right", "bottom"}) {
    const base::String key(name);
    const auto old_side = previous_value.IsObject()
                              ? previous_value.GetProperty(key)
                              : previous_value;
    if (ParseEventRegionSizeValue(old_side, &parsed)) {
      merged->SetValue(key, old_side);
    }
    const auto new_side = value.GetProperty(key);
    if (ParseEventRegionSizeValue(new_side, &parsed)) {
      merged->SetValue(key, new_side);
    }
  }
  bundle->SetEventProp(PlatformEventPropName::kHitSlop, lepus::Value(merged));
}

void SetHitSlop(PlatformEventTarget* target, const lepus::Value& value) {
  if (value.IsNil() || value.IsUndefined()) {
    target->ResetHitSlop();
    return;
  }
  auto hit_slop = target->HitSlop();
  bool has_valid_value = false;
  if (value.IsObject()) {
    const char* names[] = {"left", "top", "right", "bottom"};
    for (size_t i = 0; i < hit_slop.size(); ++i) {
      has_valid_value |= ParseEventRegionSizeValue(
          value.GetProperty(base::String(names[i])), &hit_slop[i]);
    }
  } else {
    PlatformEventTarget::EventRegionSizeValue uniform;
    if (ParseEventRegionSizeValue(value, &uniform)) {
      hit_slop.fill(uniform);
      has_valid_value = true;
    }
  }
  if (has_valid_value) {
    target->SetHitSlop(std::move(hit_slop));
  }
}

void ParseEventRegions(const lepus::Value& value,
                       std::vector<PlatformEventTarget::EventRegion>* regions) {
  if (regions == nullptr || !value.IsArray()) {
    return;
  }

  auto array = value.Array();
  if (!array) {
    return;
  }
  for (size_t i = 0; i < array->size(); ++i) {
    const auto& region_value = array->get(i);
    if (!region_value.IsArray()) {
      continue;
    }
    auto region_array = region_value.Array();
    if (!region_array || region_array->size() != 4) {
      continue;
    }
    PlatformEventTarget::EventRegion region;
    bool valid_region = true;
    for (size_t j = 0; j < region.size(); ++j) {
      if (!ParseEventRegionSizeValue(region_array->get(j), &region[j])) {
        valid_region = false;
        break;
      }
    }
    if (valid_region) {
      regions->push_back(region);
    }
  }
}

void SetEventThroughActiveRegions(PlatformEventTarget* target,
                                  const lepus::Value& value) {
  std::vector<PlatformEventTarget::EventRegion> regions;
  ParseEventRegions(value, &regions);
  target->SetEventThroughActiveRegions(std::move(regions));
}

void SetBlockNativeEvent(PlatformEventTarget* target,
                         const lepus::Value& value) {
  target->SetBlockNativeEvent(!base::IsZero(EventPropValueToFloat(value)));
}

void SetBlockNativeEventAreas(PlatformEventTarget* target,
                              const lepus::Value& value) {
  std::vector<PlatformEventTarget::EventRegion> regions;
  ParseEventRegions(value, &regions);
  target->SetBlockNativeEventAreas(std::move(regions));
}

void SetEnableSimultaneousTouch(PlatformEventTarget* target,
                                const lepus::Value& value) {
  target->SetEnableSimultaneousTouch(
      !base::IsZero(EventPropValueToFloat(value)));
}

void SetPointerEvents(PlatformEventTarget* target, const lepus::Value& value) {
  auto pointer_events = LynxPointerEventsValue::kUnset;
  if (value.IsNumber()) {
    const int int_value = static_cast<int>(value.Number());
    if (int_value >= static_cast<int>(LynxPointerEventsValue::kAuto) &&
        int_value < static_cast<int>(LynxPointerEventsValue::kUnset)) {
      pointer_events = static_cast<LynxPointerEventsValue>(int_value);
    }
  }
  target->SetPointerEvents(pointer_events);
}

void SetConsumeSlideEvent(PlatformEventTarget* target,
                          const lepus::Value& value) {
  std::vector<std::array<float, 2>> angles;
  if (value.IsArrayOrJSArray()) {
    for (int i = 0; i < value.GetLength(); ++i) {
      const auto& range = value.GetProperty(static_cast<uint32_t>(i));
      if (!range.IsArrayOrJSArray() || range.GetLength() != 2) {
        continue;
      }
      const auto& begin = range.GetProperty(0);
      const auto& end = range.GetProperty(1);
      if (begin.IsNumber() && end.IsNumber() && std::isfinite(begin.Number()) &&
          std::isfinite(end.Number())) {
        const float begin_angle = static_cast<float>(begin.Number());
        const float end_angle = static_cast<float>(end.Number());
        if (std::isfinite(begin_angle) && std::isfinite(end_angle) &&
            begin_angle <= end_angle) {
          angles.push_back({begin_angle, end_angle});
        }
      }
    }
  }
  target->SetConsumeSlideEventAngles(std::move(angles));
}

void SetEventsPassThrough(PlatformEventTarget* target,
                          const lepus::Value& value) {
  target->SetEventsPassThrough(EventPropValueToStatus(value));
}

void SetIDSelector(PlatformEventTarget* target, const lepus::Value& value) {
  if (value.IsString()) {
    target->SetIDSelector(value.StdString());
  }
}

void SetExposureId(PlatformEventTarget* target, const lepus::Value& value) {
  bool has_valid_value = false;
  std::string exposure_id_value;
  if (value.IsString()) {
    exposure_id_value = value.StdString();
    has_valid_value = true;
  } else if (value.IsNumber()) {
    exposure_id_value = std::to_string(value.Number());
    has_valid_value = true;
  }
  if (has_valid_value) {
    target->SetExposureId(exposure_id_value);
  }
}

void SetExposureScene(PlatformEventTarget* target, const lepus::Value& value) {
  if (value.IsString()) {
    target->SetExposureScene(value.StdString());
  }
}

void SetDataset(PlatformEventTarget* target, const lepus::Value& value) {
  target->SetDataset(value);
}

void SetMinimumTouchTargetSize(PlatformEventTarget* target,
                               const lepus::Value& value) {
  const double size_px = value.IsNumber() ? value.Number() : -1.;
  target->SetMinimumTouchTargetSize(
      size_px >= 0. && size_px <= std::numeric_limits<float>::max()
          ? static_cast<float>(size_px)
          : -1.f);
}

void SetShareTouchTarget(PlatformEventTarget* target,
                         const lepus::Value& value) {
  target->SetShareTouchTarget(value.IsBool() && value.Bool());
}

const std::unordered_map<PlatformEventPropName, EventPropValueSetter,
                         PlatformEventPropNameHash>&
GetEventPropSetterMap() {
  static const std::unordered_map<PlatformEventPropName, EventPropValueSetter,
                                  PlatformEventPropNameHash>
      map = {
          {PlatformEventPropName::kUserInteractionEnabled,
           &SetUserInteractionEnabled},
          {PlatformEventPropName::kExposureScreenMarginLeft,
           &SetExposureScreenMarginLeft},
          {PlatformEventPropName::kExposureScreenMarginRight,
           &SetExposureScreenMarginRight},
          {PlatformEventPropName::kExposureScreenMarginTop,
           &SetExposureScreenMarginTop},
          {PlatformEventPropName::kExposureScreenMarginBottom,
           &SetExposureScreenMarginBottom},
          {PlatformEventPropName::kExposureUIMarginLeft,
           &SetExposureUIMarginLeft},
          {PlatformEventPropName::kExposureUIMarginRight,
           &SetExposureUIMarginRight},
          {PlatformEventPropName::kExposureUIMarginTop,
           &SetExposureUIMarginTop},
          {PlatformEventPropName::kExposureUIMarginBottom,
           &SetExposureUIMarginBottom},
          {PlatformEventPropName::kExposureArea, &SetExposureArea},
          {PlatformEventPropName::kEnableExposureUIClip,
           &SetEnableExposureUIClip},
          {PlatformEventPropName::kIDSelector, &SetIDSelector},
          {PlatformEventPropName::kExposureId, &SetExposureId},
          {PlatformEventPropName::kExposureScene, &SetExposureScene},
          {PlatformEventPropName::kDataset, &SetDataset},
          {PlatformEventPropName::kEventThrough, &SetEventThrough},
          {PlatformEventPropName::kEventThroughActiveRegions,
           &SetEventThroughActiveRegions},
          {PlatformEventPropName::kEventsPassThrough, &SetEventsPassThrough},
          {PlatformEventPropName::kIgnoreFocus, &SetIgnoreFocus},
          {PlatformEventPropName::kHitSlop, &SetHitSlop},
          {PlatformEventPropName::kEnableTouchPseudoPropagation,
           &SetTouchPseudoPropagation},
          {PlatformEventPropName::kBlockNativeEvent, &SetBlockNativeEvent},
          {PlatformEventPropName::kBlockNativeEventAreas,
           &SetBlockNativeEventAreas},
          {PlatformEventPropName::kEnableSimultaneousTouch,
           &SetEnableSimultaneousTouch},
          {PlatformEventPropName::kPointerEvents, &SetPointerEvents},
          {PlatformEventPropName::kConsumeSlideEvent, &SetConsumeSlideEvent},
          {PlatformEventPropName::kMinimumTouchTargetSize,
           &SetMinimumTouchTargetSize},
          {PlatformEventPropName::kShareTouchTarget, &SetShareTouchTarget},
      };
  return map;
}

void PlatformEventTargetHelper::ApplyEventBundle(
    const fml::RefPtr<PlatformEventTarget>& target,
    const PlatformEventBundle* bundle) {
  if (target == nullptr || bundle == nullptr) {
    return;
  }

  target->SetEventSet(bundle->EventNames());

  const auto& setter_map = GetEventPropSetterMap();
  for (const auto& it : bundle->EventProps()) {
    const auto prop_name = it.first;
    const auto& value = it.second;
    if (prop_name == PlatformEventPropName::kUnknown) {
      continue;
    }
    auto setter_it = setter_map.find(prop_name);
    if (setter_it != setter_map.end()) {
      setter_it->second(target.get(), value);
    }
  }

  bool has_custom_event = false;
  for (const auto& name : bundle->EventNames()) {
    if (name == PlatformEventName::kUIAppear ||
        name == PlatformEventName::kUIDisappear) {
      has_custom_event = true;
      break;
    }
  }
  bool has_global_event = !target->ExposureId().empty();
  UpdateExposureTargetRegistration(target, has_custom_event, has_global_event);
}

void PlatformEventTargetHelper::UpdateExposureTargetRegistration(
    const fml::RefPtr<PlatformEventTarget>& target, bool has_custom_event,
    bool has_global_event) {
  if (platform_ref_ == nullptr || target == nullptr) {
    return;
  }
  if (!has_custom_event && !has_global_event) {
    return;
  }

  BASE_STATIC_STRING_DECL(kUniqueId, "unique-id");
  BASE_STATIC_STRING_DECL(kIsCustomEvent, "is-custom-event");
  BASE_STATIC_STRING_DECL(kIsGlobalEvent, "is-global-event");
  BASE_STATIC_STRING_DECL(kInterceptGlobalEvent, "intercept-global-event");

  const auto unique_id = std::to_string(target->Sign()) + "_" +
                         target->ExposureId() + "_" + target->ExposureScene();
  auto option = lepus::Dictionary::Create();
  option->SetValue(kUniqueId, unique_id);
  option->SetValue(kIsCustomEvent, has_custom_event);
  option->SetValue(kIsGlobalEvent, has_global_event);
  option->SetValue(kInterceptGlobalEvent, false);

  platform_ref_->AddPlatformEventTargetToExposure(target, lepus::Value(option));
}

fml::RefPtr<PlatformEventTarget>
PlatformEventTargetHelper::GetRootEventTarget() {
  return GetEventRootTree(kRootId);
}

fml::RefPtr<PlatformEventTarget> PlatformEventTargetHelper::GetEventTarget(
    int32_t id) {
  if (auto it = event_targets_.find(id); it != event_targets_.end()) {
    return it->second;
  }
  return nullptr;
}

void PlatformEventTargetHelper::RefreshScrollOffsets() {
  RefreshScrollOffsets(GetRootEventTarget());
}

void PlatformEventTargetHelper::RefreshScrollOffsets(
    const fml::RefPtr<PlatformEventTarget>& root) {
  RefreshScrollOffsetsRecursively(root);
}

void PlatformEventTargetHelper::ClearEventTargets() {
  event_targets_.clear();
  event_target_trees_.clear();
  scroll_container_cache_.clear();
}

void PlatformEventTargetHelper::InvalidateScrollContainerCache(int32_t sign) {
  scroll_container_cache_.erase(sign);
}

void PlatformEventTargetHelper::RemoveEventTargetsInEventRoot(int32_t root_id) {
  std::vector<int32_t> removed_signs;
  for (const auto& it : event_targets_) {
    const auto& target = it.second;
    if (target != nullptr && target->RootId() == root_id) {
      removed_signs.push_back(it.first);
    }
  }
  for (auto sign : removed_signs) {
    event_targets_.erase(sign);
  }
}

bool PlatformEventTargetHelper::IsActiveEventRoot(int32_t root_id) const {
  return active_event_root_ids_.count(root_id) > 0;
}

void PlatformEventTargetHelper::AddActiveEventRoot(int32_t root_id) {
  if (root_id == kRootId) {
    return;
  }
  active_event_root_ids_.insert(root_id);
}

fml::RefPtr<PlatformEventTarget>
PlatformEventTargetHelper::RemoveActiveEventRoot(int32_t root_id) {
  if (root_id == kRootId) {
    return nullptr;
  }
  active_event_root_ids_.erase(root_id);
  event_root_geometry_.erase(root_id);
  auto tree = GetEventRootTree(root_id);
  RemoveEventTargetsInEventRoot(root_id);
  event_target_trees_.erase(root_id);
  return tree;
}

void PlatformEventTargetHelper::ClearActiveEventRoots() {
  for (const auto root_id : active_event_root_ids_) {
    RemoveEventTargetsInEventRoot(root_id);
    event_target_trees_.erase(root_id);
  }
  active_event_root_ids_.clear();
  event_root_geometry_.clear();
}

bool PlatformEventTargetHelper::SetEventRootOffsetToPageRoot(int32_t root_id,
                                                             float offset_x,
                                                             float offset_y) {
  if (root_id == kRootId) {
    return false;
  }
  auto& offset = event_root_geometry_[root_id].offset_to_page_root;
  const std::array<float, 2> value{offset_x, offset_y};
  if (offset == value) {
    return false;
  }
  offset = value;
  return true;
}

bool PlatformEventTargetHelper::SetEventRootSize(int32_t root_id, float width,
                                                 float height) {
  if (root_id == kRootId) {
    return false;
  }
  auto& size = event_root_geometry_[root_id].size;
  const std::array<float, 2> value{width, height};
  if (size == value) {
    return false;
  }
  size = value;
  if (auto root = GetEventRootTree(root_id)) {
    root->SetRootSize(width, height);
  }
  return true;
}

fml::RefPtr<PlatformEventTarget> PlatformEventTargetHelper::GetEventRootTree(
    int32_t root_id) const {
  auto tree_it = event_target_trees_.find(root_id);
  return tree_it == event_target_trees_.end() ? nullptr : tree_it->second;
}

void PlatformEventTargetHelper::SetEventRootTree(
    int32_t root_id, const fml::RefPtr<PlatformEventTarget>& root) {
  if (auto it = event_root_geometry_.find(root_id);
      root && it != event_root_geometry_.end() && it->second.size) {
    const auto& size = *it->second.size;
    root->SetRootSize(size[0], size[1]);
  }
  event_target_trees_.insert_or_assign(root_id, root);
}

void PlatformEventTargetHelper::RefreshScrollOffsetsRecursively(
    const fml::RefPtr<PlatformEventTarget>& target) {
  if (target == nullptr) {
    return;
  }
  target->RefreshScrollOffset();
  for (const auto& child : target->ChildrenTargets()) {
    RefreshScrollOffsetsRecursively(child);
  }
}

bool PlatformEventTargetHelper::IsScrollContainer(PlatformRendererType type,
                                                  int32_t sign) {
  switch (type) {
    case PlatformRendererType::kScroll:
    case PlatformRendererType::kList:
      return true;
    case PlatformRendererType::kExtended: {
      if (auto it = scroll_container_cache_.find(sign);
          it != scroll_container_cache_.end()) {
        return it->second;
      }
      const bool is_scroll_container =
          platform_ref_ != nullptr &&
          platform_ref_->IsPlatformRendererScrollable(sign);
      scroll_container_cache_.emplace(sign, is_scroll_container);
      return is_scroll_container;
    }
    default:
      return false;
  }
}

fml::RefPtr<PlatformEventTarget>
PlatformEventTargetHelper::ReconstructEventTargetTreeRecursively(
    fml::RefPtr<PlatformRendererImpl> page_renderer) {
  if (page_renderer == nullptr) {
    return nullptr;
  }
  auto root_id = page_renderer->GetId();
  RemoveEventTargetsInEventRoot(root_id);
  event_target_trees_.erase(root_id);
  auto root = ReconstructEventTargetTreeRecursively(page_renderer, root_id);
  if (root != nullptr) {
    SetEventRootTree(root_id, root);
  }
  return root;
}

fml::RefPtr<PlatformEventTarget>
PlatformEventTargetHelper::ReconstructEventTargetTreeRecursively(
    fml::RefPtr<PlatformRendererImpl> page_renderer, int32_t tree_root_id) {
  if (page_renderer == nullptr) {
    return nullptr;
  }

  auto children_renderer = page_renderer->Children();
  size_t child_renderer_idx = 0, child_renderer_size = children_renderer.size();
  const auto& display_list = page_renderer->GetDisplayList();
  DisplayListReader reader(display_list);

  if (!reader.HasNext()) {
    return nullptr;
  }

  // the top of the stack is always the parent event target.
  std::stack<fml::RefPtr<PlatformEventTarget>> target_stack;
  fml::RefPtr<PlatformEventTarget> root_event_target = nullptr;
  while (reader.HasNext()) {
    const auto& item = reader.Next();
    switch (item.type) {
      // crate the event target.
      case DisplayListOpType::kBegin: {
        const auto& begin = item.payload.begin;
        const int sign = begin.id;
        const auto type = static_cast<PlatformRendererType>(begin.type);
        const auto event_target = fml::MakeRefCounted<PlatformEventTarget>(
            this, tree_root_id, sign, begin.x, begin.y, begin.w, begin.h);
        event_target->SetRendererHostSign(page_renderer->GetId());
        if (sign == page_renderer->GetId()) {
          event_target->SetPlatformRenderer(page_renderer->WeakFromThis());
          event_target->SetHidden(display_list.RootHidden());
          event_target->SetTransferRoot(event_target->IsRoot() &&
                                        page_renderer->IsTransfer());
        }
        event_target->SetPlatformRendererType(type);
        event_target->SetScrollContainer(IsScrollContainer(type, sign));
        event_target->SetOverflow(begin.overflow_x != 0, begin.overflow_y != 0);
        event_target->SetLayoutOnly(begin.is_layout_only != 0);
        ApplyEventBundle(event_target,
                         platform_ref_->GetPlatformEventBundle(sign));
        event_targets_.insert_or_assign(sign, event_target);
        if (type == PlatformRendererType::kText &&
            platform_ref_->GetTextEventTargetRanges(sign) != nullptr) {
          AppendInlineTextEventTargets(event_target);
        }
        if (root_event_target == nullptr) {
          root_event_target = event_target;
          if (const auto* transform = page_renderer->GetTransform();
              transform != nullptr) {
            root_event_target->SetTransform(transform->data.transform);
          }
        }
        target_stack.push(event_target);
        break;
      }
      // create the sub event target tree.
      case DisplayListOpType::kDrawView: {
        // Removed renderers can leave DrawView entries until the next repaint.
        // Consume a surviving child only at its own display-list entry.
        if (child_renderer_idx < child_renderer_size &&
            children_renderer[child_renderer_idx]->GetId() ==
                item.payload.draw_view.view_id) {
          auto child_renderer = fml::static_ref_ptr_cast<PlatformRendererImpl>(
              children_renderer[child_renderer_idx++]);
          if (child_renderer->IsOverlay() || child_renderer->IsTransfer()) {
            break;
          }
          auto child_target = ReconstructEventTargetTreeRecursively(
              child_renderer, tree_root_id);
          if (target_stack.empty() || child_target == nullptr) {
            break;
          }
          auto parent_target = target_stack.top();
          parent_target->AddChildTarget(child_target);
        }
        break;
      }
      // connect the child event target to the parent event target.
      case DisplayListOpType::kEnd: {
        auto child_target = target_stack.top();
        target_stack.pop();
        if (!target_stack.empty()) {
          auto parent_target = target_stack.top();
          parent_target->AddChildTarget(child_target);
        }
        break;
      }
      default:
        break;
    }
  }

  return root_event_target;
}

bool PlatformEventTargetHelper::TargetIsParentOfAnotherTarget(
    const fml::RefPtr<PlatformEventTarget>& target,
    const fml::RefPtr<PlatformEventTarget>& another) {
  if (!target || !another || target == another) {
    return false;
  }

  auto current = another;
  while (current != nullptr && current->ParentTarget() != nullptr) {
    if (target == current->ParentTarget()) {
      return true;
    }
    current = current->ParentTarget();
  }
  return false;
}

void PlatformEventTargetHelper::AppendInlineTextEventTargets(
    const fml::RefPtr<PlatformEventTarget>& text_target) {
  const auto regions =
      platform_ref_->GetTextEventTargetRegions(text_target->Sign());
  // Textra emits nested ranges from inner to outer. Build them in reverse so
  // reverse-order sibling hit testing still prioritizes the innermost target.
  for (auto region_it = regions.rbegin(); region_it != regions.rend();
       ++region_it) {
    const auto& region = *region_it;
    if (region.sign == text_target->Sign() || region.width <= 0.f ||
        region.height <= 0.f) {
      continue;
    }

    bool handled = false;
    for (auto handled_it = regions.rbegin(); handled_it != region_it;
         ++handled_it) {
      if (handled_it->sign == region.sign && handled_it->width > 0.f &&
          handled_it->height > 0.f) {
        handled = true;
        break;
      }
    }
    if (handled) {
      continue;
    }

    float left = region.left;
    float top = region.top;
    float right = region.left + region.width;
    float bottom = region.top + region.height;
    for (const auto& candidate : regions) {
      if (candidate.sign != region.sign || candidate.width <= 0.f ||
          candidate.height <= 0.f) {
        continue;
      }
      left = std::min(left, candidate.left);
      top = std::min(top, candidate.top);
      right = std::max(right, candidate.left + candidate.width);
      bottom = std::max(bottom, candidate.top + candidate.height);
    }

    auto target = fml::MakeRefCounted<PlatformEventTarget>(
        this, text_target->RootId(), region.sign, left, top, right - left,
        bottom - top);
    for (const auto& candidate : regions) {
      if (candidate.sign != region.sign || candidate.width <= 0.f ||
          candidate.height <= 0.f) {
        continue;
      }
      target->AddHitTestRegion(PlatformEventTarget::HitTestRegion{
          candidate.left - left, candidate.top - top,
          candidate.left + candidate.width - left,
          candidate.top + candidate.height - top});
    }
    target->SetRendererHostSign(text_target->RendererHostSign());
    target->SetPlatformRendererType(PlatformRendererType::kText);
    ApplyEventBundle(target,
                     platform_ref_->GetPlatformEventBundle(region.sign));
    event_targets_.insert_or_assign(region.sign, std::as_const(target));
    text_target->AddChildTarget(std::move(target));
  }
}

fml::RefPtr<PlatformEventTarget> PlatformEventTargetHelper::GetTreeRoot(
    const fml::RefPtr<PlatformEventTarget>& target) {
  if (target == nullptr) {
    return nullptr;
  }
  const auto root_id = target->RootId();
  return GetEventRootTree(root_id);
}

bool PlatformEventTargetHelper::ConvertPointFromAncestorToDescendant(
    float res[2], const fml::RefPtr<PlatformEventTarget>& ancestor,
    const fml::RefPtr<PlatformEventTarget>& descendant, float point[2]) {
  if (!descendant || !ancestor || descendant == ancestor) {
    CopyPoint(res, point);
    return true;
  }

  base::InlineVector<fml::RefPtr<PlatformEventTarget>, 3> target_chain;
  fml::RefPtr<PlatformEventTarget> current_target = descendant;
  fml::RefPtr<PlatformEventTarget> current_ancestor = ancestor;
  while (current_target != nullptr && current_target != current_ancestor) {
    target_chain.push_back(current_target);
    current_target = current_target->ParentTarget();
  }

  CopyPoint(res, point);
  int size = static_cast<int>(target_chain.size());
  for (int i = size - 1; i >= 0; --i) {
    current_target = target_chain[i];
    res[0] += current_ancestor->ScrollOffsetX();
    res[1] += current_ancestor->ScrollOffsetY();
    res[0] -= current_target->Left();
    res[1] -= current_target->Top();
    res[0] += current_target->OffsetXForCalcPosition();
    res[1] += current_target->OffsetYForCalcPosition();
    if (!MapPointWithInverseTransform(res, current_target)) {
      return false;
    }
    current_ancestor = current_target;
  }
  return true;
}

void PlatformEventTargetHelper::ConvertPointFromDescendantToAncestor(
    float res[2], const fml::RefPtr<PlatformEventTarget>& descendant,
    const fml::RefPtr<PlatformEventTarget>& ancestor, float point[2]) {
  if (!descendant || !ancestor || descendant == ancestor) {
    CopyPoint(res, point);
    return;
  }

  CopyPoint(res, point);
  MapPointWithTransform(res, descendant);

  auto current_descendant = descendant;
  while (current_descendant != nullptr && current_descendant->ParentTarget() &&
         current_descendant != ancestor) {
    res[0] += current_descendant->Left();
    res[1] += current_descendant->Top();
    res[0] -= current_descendant->OffsetXForCalcPosition();
    res[1] -= current_descendant->OffsetYForCalcPosition();
    current_descendant = current_descendant->ParentTarget();
    res[0] -= current_descendant->ScrollOffsetX();
    res[1] -= current_descendant->ScrollOffsetY();
    MapPointWithTransform(res, current_descendant);
  }
}

void PlatformEventTargetHelper::ConvertPointFromTargetToAnotherTarget(
    float res[2], const fml::RefPtr<PlatformEventTarget>& target,
    const fml::RefPtr<PlatformEventTarget>& another, float point[2]) {
  CopyPoint(res, point);
  if (!target || !another || target == another) {
    return;
  }

  if (TargetIsParentOfAnotherTarget(target, another)) {
    ConvertPointFromAncestorToDescendant(res, target, another, point);
  } else if (TargetIsParentOfAnotherTarget(another, target)) {
    ConvertPointFromDescendantToAncestor(res, target, another, point);
  } else {
    fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
    if (!root) {
      return;
    }
    float root_point[2] = {point[0], point[1]};
    ConvertPointFromDescendantToAncestor(root_point, target, root, point);
    ConvertPointFromAncestorToDescendant(res, root, another, root_point);
  }
}

void PlatformEventTargetHelper::ConvertPointFromTargetToRootTarget(
    float res[2], const fml::RefPtr<PlatformEventTarget>& target,
    float point[2]) {
  fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
  if (!root || !target || target == root) {
    CopyPoint(res, point);
    return;
  }
  ConvertPointFromDescendantToAncestor(res, target, root, point);
}

bool PlatformEventTargetHelper::GetTreeRootOffsetToPageRootTarget(
    const fml::RefPtr<PlatformEventTarget>& target, float offset[2]) {
  offset[0] = 0.f;
  offset[1] = 0.f;
  auto root = GetTreeRoot(target);
  if (!root || !target) {
    return false;
  }
  if (root->RootId() == kRootId || root->IsTransferRoot()) {
    return true;
  }
  if (auto it = event_root_geometry_.find(root->RootId());
      it != event_root_geometry_.end() && it->second.offset_to_page_root) {
    const auto& value = *it->second.offset_to_page_root;
    offset[0] = value[0];
    offset[1] = value[1];
    return true;
  }
  offset[0] = root->Left() - root->OffsetXForCalcPosition();
  offset[1] = root->Top() - root->OffsetYForCalcPosition();
  return true;
}

void PlatformEventTargetHelper::ConvertPointFromTargetToPageRootTarget(
    float res[2], const fml::RefPtr<PlatformEventTarget>& target,
    float point[2]) {
  ConvertPointFromTargetToRootTarget(res, target, point);
  float offset[2] = {0.f, 0.f};
  if (GetTreeRootOffsetToPageRootTarget(target, offset)) {
    OffsetPoint(res, offset);
  }
}

void PlatformEventTargetHelper::ConvertPointFromTargetToScreen(
    float res[2], const fml::RefPtr<PlatformEventTarget>& target,
    float point[2]) {
  fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
  if (!root || !target) {
    CopyPoint(res, point);
    return;
  }
  ConvertPointFromTargetToPageRootTarget(res, target, point);

  float origin[2] = {0, 0};
  GetRootViewLocationOnScreen(origin, root->RootId());
  OffsetPoint(res, origin);
}

void PlatformEventTargetHelper::ConvertRectFromAncestorToDescendant(
    float res[4], const fml::RefPtr<PlatformEventTarget>& ancestor,
    const fml::RefPtr<PlatformEventTarget>& descendant, float rect[4]) {
  if (!descendant || !ancestor || descendant == ancestor) {
    CopyRect(res, rect);
    return;
  }

  // rect: [left, top, right, bottom]
  float point_left_top[2] = {rect[0], rect[1]};
  float converted_point_left_top[2] = {rect[0], rect[1]};
  float point_right_top[2] = {rect[2], rect[1]};
  float converted_point_right_top[2] = {rect[2], rect[1]};
  float point_left_bottom[2] = {rect[0], rect[3]};
  float converted_point_left_bottom[2] = {rect[0], rect[3]};
  float point_right_bottom[2] = {rect[2], rect[3]};
  float converted_point_right_bottom[2] = {rect[2], rect[3]};
  ConvertPointFromAncestorToDescendant(converted_point_left_top, ancestor,
                                       descendant, point_left_top);
  ConvertPointFromAncestorToDescendant(converted_point_right_top, ancestor,
                                       descendant, point_right_top);
  ConvertPointFromAncestorToDescendant(converted_point_left_bottom, ancestor,
                                       descendant, point_left_bottom);
  ConvertPointFromAncestorToDescendant(converted_point_right_bottom, ancestor,
                                       descendant, point_right_bottom);

  res[0] = fmin(
      fmin(converted_point_left_top[0], converted_point_right_top[0]),
      fmin(converted_point_left_bottom[0], converted_point_right_bottom[0]));
  res[1] = fmin(
      fmin(converted_point_left_top[1], converted_point_right_top[1]),
      fmin(converted_point_left_bottom[1], converted_point_right_bottom[1]));
  res[2] = fmax(
      fmax(converted_point_left_top[0], converted_point_right_top[0]),
      fmax(converted_point_left_bottom[0], converted_point_right_bottom[0]));
  res[3] = fmax(
      fmax(converted_point_left_top[1], converted_point_right_top[1]),
      fmax(converted_point_left_bottom[1], converted_point_right_bottom[1]));
}

void PlatformEventTargetHelper::ConvertRectFromDescendantToAncestor(
    float res[4], const fml::RefPtr<PlatformEventTarget>& descendant,
    const fml::RefPtr<PlatformEventTarget>& ancestor, float rect[4]) {
  if (!descendant || !ancestor || descendant == ancestor) {
    CopyRect(res, rect);
    return;
  }

  // rect: [left, top, right, bottom]
  float point_left_top[2] = {rect[0], rect[1]};
  float converted_point_left_top[2] = {rect[0], rect[1]};
  float point_right_top[2] = {rect[2], rect[1]};
  float converted_point_right_top[2] = {rect[2], rect[1]};
  float point_left_bottom[2] = {rect[0], rect[3]};
  float converted_point_left_bottom[2] = {rect[0], rect[3]};
  float point_right_bottom[2] = {rect[2], rect[3]};
  float converted_point_right_bottom[2] = {rect[2], rect[3]};
  ConvertPointFromDescendantToAncestor(converted_point_left_top, descendant,
                                       ancestor, point_left_top);
  ConvertPointFromDescendantToAncestor(converted_point_right_top, descendant,
                                       ancestor, point_right_top);
  ConvertPointFromDescendantToAncestor(converted_point_left_bottom, descendant,
                                       ancestor, point_left_bottom);
  ConvertPointFromDescendantToAncestor(converted_point_right_bottom, descendant,
                                       ancestor, point_right_bottom);

  res[0] = fmin(
      fmin(converted_point_left_top[0], converted_point_right_top[0]),
      fmin(converted_point_left_bottom[0], converted_point_right_bottom[0]));
  res[1] = fmin(
      fmin(converted_point_left_top[1], converted_point_right_top[1]),
      fmin(converted_point_left_bottom[1], converted_point_right_bottom[1]));
  res[2] = fmax(
      fmax(converted_point_left_top[0], converted_point_right_top[0]),
      fmax(converted_point_left_bottom[0], converted_point_right_bottom[0]));
  res[3] = fmax(
      fmax(converted_point_left_top[1], converted_point_right_top[1]),
      fmax(converted_point_left_bottom[1], converted_point_right_bottom[1]));
}

void PlatformEventTargetHelper::ConvertRectFromTargetToAnotherTarget(
    float res[4], const fml::RefPtr<PlatformEventTarget>& target,
    const fml::RefPtr<PlatformEventTarget>& another, float rect[4]) {
  CopyRect(res, rect);
  if (!target || !another || target == another) {
    return;
  }

  if (TargetIsParentOfAnotherTarget(target, another)) {
    ConvertRectFromAncestorToDescendant(res, target, another, rect);
  } else if (TargetIsParentOfAnotherTarget(another, target)) {
    ConvertRectFromDescendantToAncestor(res, target, another, rect);
  } else {
    fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
    if (!root) {
      return;
    }
    float root_rect[4] = {rect[0], rect[1], rect[2], rect[3]};
    ConvertRectFromDescendantToAncestor(root_rect, target, root, rect);
    ConvertRectFromAncestorToDescendant(res, root, another, root_rect);
  }
}

void PlatformEventTargetHelper::ConvertRectFromTargetToRootTarget(
    float res[4], const fml::RefPtr<PlatformEventTarget>& target,
    float rect[4]) {
  fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
  if (!root) {
    CopyRect(res, rect);
    return;
  }
  ConvertRectFromDescendantToAncestor(res, target, root, rect);
}

bool PlatformEventTargetHelper::ConvertRectFromTargetToPageRootTarget(
    float res[4], const fml::RefPtr<PlatformEventTarget>& target,
    float rect[4]) {
  ConvertRectFromTargetToRootTarget(res, target, rect);
  float offset[2] = {0.f, 0.f};
  if (!GetTreeRootOffsetToPageRootTarget(target, offset)) {
    return false;
  }
  OffsetRect(res, offset);
  return true;
}

void PlatformEventTargetHelper::ConvertRectFromTargetToScreen(
    float res[4], const fml::RefPtr<PlatformEventTarget>& target,
    float rect[4]) {
  fml::RefPtr<PlatformEventTarget> root = GetTreeRoot(target);
  if (!root) {
    CopyRect(res, rect);
    return;
  }
  ConvertRectFromTargetToPageRootTarget(res, target, rect);

  float origin[2] = {0, 0};
  GetRootViewLocationOnScreen(origin, root->RootId());
  OffsetRect(res, origin);
}

bool PlatformEventTargetHelper::CheckViewportIntersectWithRatio(
    float rect[4], float another[4], float ratio) {
  float left = fmax(rect[0], another[0]);
  float right = fmin(rect[2], another[2]);
  float top = fmax(rect[1], another[1]);
  float bottom = fmin(rect[3], another[3]);
  if (!base::FloatsLarger(right - left, 0) ||
      !base::FloatsLarger(bottom - top, 0)) {
    return false;
  }
  float intersect_ratio = ((right - left) * (bottom - top)) /
                          ((rect[2] - rect[0]) * (rect[3] - rect[1]));
  return !base::IsZero(intersect_ratio) &&
         base::FloatsLargerOrEqual(intersect_ratio, ratio);
}

void PlatformEventTargetHelper::OffsetPoint(float point[2],
                                            const float offset[2]) {
  point[0] += offset[0];
  point[1] += offset[1];
}

void PlatformEventTargetHelper::OffsetRect(float rect[4],
                                           const float offset[2]) {
  rect[0] += offset[0];
  rect[1] += offset[1];
  rect[2] += offset[0];
  rect[3] += offset[1];
}

void PlatformEventTargetHelper::GetScreenSize(float size[2]) {
  platform_ref_->GetScreenSize(size);
}

bool PlatformEventTargetHelper::GetRootViewLocationOnScreen(float location[2],
                                                            int32_t root_id) {
  if (root_id != kRootId) {
    auto root = GetEventRootTree(root_id);
    if (root && root->IsTransferRoot()) {
      return platform_ref_->GetRootLocation(root_id, CoordinateSpace::kScreen,
                                            location);
    }
  }
  platform_ref_->GetRootViewLocationOnScreen(location);
  return true;
}

const float* PlatformEventTargetHelper::GetCachedRootOrigin(
    int32_t root_id, CoordinateSpace space, const float page_origin[2],
    RootOrigins& origins) const {
  if (root_id == kRootId) {
    return page_origin;
  }
  auto [entry, inserted] = origins.try_emplace(root_id);
  if (inserted) {
    auto root = GetEventRootTree(root_id);
    if (root && root->IsTransferRoot()) {
      std::array<float, 2> origin{};
      if (platform_ref_->GetRootLocation(root_id, space, origin.data())) {
        entry->second = origin;
      }
    } else if (root) {
      entry->second = std::array<float, 2>{page_origin[0], page_origin[1]};
    }
  }
  return entry->second ? entry->second->data() : nullptr;
}

void PlatformEventTargetHelper::GetPlatformRendererScrollOffset(
    int32_t sign, float offset[2]) {
  platform_ref_->GetPlatformRendererScrollOffset(sign, offset);
}

void PlatformEventTargetHelper::InvokeMethod(
    int32_t id, const std::string& method, const lepus::Value& params,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (method == "boundingClientRect") {
    if (auto it = event_targets_.find(id); it != event_targets_.end()) {
      auto event_target = it->second;
      float result[4] = {0, 0, event_target->Width(), event_target->Height()};
      ConvertRectFromTargetToPageRootTarget(result, event_target, result);

      BASE_STATIC_STRING_DECL(kId, "id");
      BASE_STATIC_STRING_DECL(kDataset, "dataset");
      BASE_STATIC_STRING_DECL(kLeft, "left");
      BASE_STATIC_STRING_DECL(kTop, "top");
      BASE_STATIC_STRING_DECL(kRight, "right");
      BASE_STATIC_STRING_DECL(kBottom, "bottom");
      BASE_STATIC_STRING_DECL(kWidth, "width");
      BASE_STATIC_STRING_DECL(kHeight, "height");

      auto ret = lepus::Dictionary::Create();
      ret->SetValue(kId, event_target->IDSelector());
      auto dataset = event_target->Dataset();
      ret->SetValue(kDataset, dataset.IsEmpty()
                                  ? lepus::Value(lepus::Dictionary::Create())
                                  : dataset);
      // Geometry is in layout units; boundingClientRect returns CSS px.
      ret->SetValue(kLeft, result[0] / layouts_unit_per_px_);
      ret->SetValue(kTop, result[1] / layouts_unit_per_px_);
      ret->SetValue(kRight, result[2] / layouts_unit_per_px_);
      ret->SetValue(kBottom, result[3] / layouts_unit_per_px_);
      ret->SetValue(kWidth, (result[2] - result[0]) / layouts_unit_per_px_);
      ret->SetValue(kHeight, (result[3] - result[1]) / layouts_unit_per_px_);
      callback(LynxGetUIResult::SUCCESS, lepus::Value(ret));
    } else {
      callback(LynxGetUIResult::NODE_NOT_FOUND,
               lepus::Value("node not found: " + std::to_string(id)));
    }
    return;
  }

  callback(LynxGetUIResult::UNKNOWN,
           lepus::Value("method not supported: " + method));
}

}  // namespace tasm
}  // namespace lynx

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_event_handler.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/include/float_comparison.h"
#include "base/include/string/string_number_convert.h"
#include "base/include/string/string_utils.h"
#include "core/event/touch_event.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"
#include "core/renderer/dom/fragment/event/platform_input_event.h"
#include "core/renderer/dom/fragment/event/platform_pointer_event.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx {
namespace tasm {

PlatformEventHandler::PlatformEventTargetDetail::PlatformEventTargetDetail(
    int32_t target_sign, float down_point[2])
    : target_sign_(target_sign), pre_point_{down_point[0], down_point[1]} {}

void PlatformEventHandler::PlatformEventTargetDetail::GetPrePoint(
    float pre_point[2]) const {
  memcpy(pre_point, pre_point_, sizeof(float) * 2);
}

bool PlatformEventHandler::PlatformEventTargetDetail::UpdatePoint(
    const float point[2]) {
  stationary_ = base::FloatsEqual(point[0], pre_point_[0]) &&
                base::FloatsEqual(point[1], pre_point_[1]);
  if (!stationary_) {
    memcpy(pre_point_, point, sizeof(pre_point_));
  }
  return !stationary_;
}

bool PlatformEventHandler::OnInputEvent(int int_event_data[],
                                        float float_event_data[],
                                        int64_t time_stamp) {
  // int_event_data: [event_type, action_type, event_source, pointer_count, ...]
  int event_type = int_event_data[0];
  switch (event_type) {
    // pointer event
    case PlatformInputEvent::kPointerEvent: {
      starts_pointer_sequence_ = false;
      pointer_hit_targets_.clear();
      // float_event_data: [pointer_id, pointer_x, pointer_y, ...]
      auto pointer_event =
          PlatformPointerEvent(int_event_data, float_event_data, time_stamp);
      switch (pointer_event.ActionType()) {
        case 0: {
          HandlePointerDown(pointer_event);
          break;
        }
        case 2: {
          HandlePointerMove(pointer_event);
          break;
        }
        case 1: {
          HandlePointerUp(pointer_event);
          break;
        }
        case 3: {
          HandlePointerCancel(pointer_event);
          break;
        }
      }
      break;
    }
    // TODO(hexionghui): support keyboard event
    case PlatformInputEvent::kKeyboardEvent: {
      break;
    }
    default:
      break;
  }
  if (EventThrough()) {
    LOGI("PlatformEventHandler::OnInputEvent EventThrough")
    return false;
  }

  // TODO(hexionghui): forward event to gesture.

  return true;
}

uint32_t PlatformEventHandler::HitTestAndCacheEventBehavior(
    float root_point[2], const PlatformEventThroughConfig& config) {
  if (!target_pointer_map_.empty()) {
    return EventBehavior();
  }
  auto hit_target = FindTarget(root_point[0], root_point[1]);
  event_behavior_ =
      ResolveEventBehavior(GetTargetTree(), hit_target, root_point, config);
  has_pending_behavior_ = true;
  return EventBehavior();
}

uint32_t PlatformEventHandler::ResolveEventBehavior(
    const fml::RefPtr<PlatformEventTarget>& target_tree,
    const fml::RefPtr<PlatformEventTarget>& hit_target, float root_point[2],
    const PlatformEventThroughConfig& config) {
  consume_slide_event_angles_.clear();
  if (target_tree && target_tree->IsTransferRoot() &&
      !target_tree->IsVisible()) {
    return kEventBehaviorEventThrough;
  }
  if (!target_tree || !hit_target ||
      hit_target->RootId() != target_tree->Sign()) {
    return kEventBehaviorNone;
  }

  auto* helper = platform_ref_->GetEventTargetHelper();
  float target_point[2] = {root_point[0], root_point[1]};
  helper->ConvertPointFromAncestorToDescendant(target_point, target_tree,
                                               hit_target, root_point);
  uint32_t behavior = hit_target->IgnoreFocus() ? kEventBehaviorIgnoreFocus
                                                : kEventBehaviorNone;
  if (hit_target->EventThrough(target_point, config)) {
    behavior |= kEventBehaviorEventThrough;
  }

  auto current = hit_target;
  while (current && current->RootId() == target_tree->Sign()) {
    if (current->BlockNativeEvent(target_point)) {
      behavior |= kEventBehaviorBlockNativeEvent;
    }
    if (current->EnableSimultaneousTouch()) {
      behavior |= kEventBehaviorEnableSimultaneousTouch;
    }
    for (const auto& range : current->ConsumeSlideEventAngles()) {
      consume_slide_event_angles_.push_back(range[0]);
      consume_slide_event_angles_.push_back(range[1]);
    }
    auto parent = current->ParentTarget();
    if (current->IsRoot() || !parent || parent == current ||
        parent->RootId() != target_tree->Sign()) {
      break;
    }
    // Region coordinates are local to each ancestor, before its own transform.
    helper->ConvertPointFromAncestorToDescendant(target_point, target_tree,
                                                 parent, root_point);
    current = std::move(parent);
  }
  if (!consume_slide_event_angles_.empty()) {
    behavior |= kEventBehaviorHasConsumeSlideEvent;
  }
  return behavior;
}

bool PlatformEventHandler::CanDispatchRecognizedGesture() {
  if (GetOSType() == OSType::kIOS) {
    // UIKit already applied its movement policy before recognizing the gesture.
    return CanRespondTap(GetEventTarget(first_target_sign_));
  }
  return CanRespondFocus();
}

void PlatformEventHandler::OnTap(bool allow_tap) {
  float root_point[2] = {first_pointer_down_point_[0],
                         first_pointer_down_point_[1]};
  if (allow_tap && CanDispatchRecognizedGesture()) {
    DispatchSingleTouchEvent(EVENT_TAP, root_point);
  }
  auto click_target = click_target_chain_.empty()
                          ? nullptr
                          : GetEventTarget(click_target_chain_.front());
  if (!first_pointer_outside_ && CanRespondTap(click_target)) {
    DispatchSingleTouchEvent(EVENT_CLICK, root_point);
  }
}

void PlatformEventHandler::OnLongPress() {
  if (!CanDispatchRecognizedGesture()) {
    return;
  }

  float root_point[2] = {first_pointer_down_point_[0],
                         first_pointer_down_point_[1]};
  DispatchSingleTouchEvent(EVENT_LONG_PRESS, root_point);
}

std::array<float, 2> PlatformEventHandler::GetClientOrigin() const {
  const auto space = config_.raw_input_enabled ? CoordinateSpace::kScreen
                                               : CoordinateSpace::kWindow;
  return platform_ref_->GetEventTargetHelper()
      ->GetRootOrigin(target_tree_sign_, space)
      .value_or(std::array<float, 2>{});
}

void PlatformEventHandler::DispatchSingleTouchEvent(const std::string& name,
                                                    float root_point[2]) {
  auto first_target = GetEventTarget(first_target_sign_);
  auto target_tree = GetTargetTree();
  if (!first_target || !target_tree) {
    return;
  }
  float target_point[2] = {root_point[0], root_point[1]};
  GetTargetPoint(first_target, target_point, root_point);
  float page_point[2] = {root_point[0], root_point[1]};
  platform_ref_->GetEventTargetHelper()->ConvertPointFromTargetToPageRootTarget(
      page_point, target_tree, page_point);
  const auto client_origin = GetClientOrigin();
  auto touch = fml::MakeRefCounted<event::TouchEvent>(
      name, target_point[0], target_point[1], page_point[0], page_point[1],
      root_point[0] + client_origin[0], root_point[1] + client_origin[1]);
  if (!config_.raw_input_enabled) {
    touch->set_pointer_id(gesture_pointer_id_);
  }
  if (name == EVENT_TOUCH_END) {
    platform_ref_->DispatchPositionChangeEvents();
  }
  SendTouchEvent(first_target->Sign(), std::move(touch));
}

const std::shared_ptr<event::TouchEventState>&
PlatformEventHandler::GetEventRootState() {
  if (target_tree_sign_ != kRootId && !event_root_state_) {
    event_root_state_ = std::make_shared<event::TouchEventState>();
  }
  return event_root_state_;
}

void PlatformEventHandler::SendTouchEvent(
    int32_t recipient, fml::RefPtr<event::TouchEvent> event) {
  event->SetEventRootState(GetEventRootState());
  platform_ref_->GetEventEmitter()->SendEvent(recipient, std::move(event));
}

lepus::Value PlatformEventHandler::CreatePointerHitPaths() const {
  BASE_STATIC_STRING_DECL(kInputPointerId, "pointerId");
  BASE_STATIC_STRING_DECL(kInputTargets, "targets");
  auto paths = lepus::CArray::Create();
  for (const auto& [pointer_identifier, target_identifiers] :
       pointer_hit_targets_) {
    // Shared siblings remain separate paths for the same pointer. The Engine
    // restores each selected leaf's complete Element ancestry before delivery.
    for (int32_t target_identifier : target_identifiers) {
      auto path_targets = lepus::CArray::Create();
      path_targets->emplace_back(target_identifier);
      auto path = lepus::Dictionary::Create();
      path->SetValue(kInputPointerId, pointer_identifier);
      path->SetValue(kInputTargets, std::move(path_targets));
      paths->emplace_back(std::move(path));
    }
  }
  return lepus::Value(std::move(paths));
}

void PlatformEventHandler::DispatchPointerEvent(
    const std::string& name, const PlatformPointerEvent& source_event) {
  if (!config_.raw_input_enabled && !config_.multi_touch_enabled) {
    auto primary = target_pointer_map_.find(active_first_pointer_id_);
    if (primary == target_pointer_map_.end() ||
        (name == EVENT_TOUCH_MOVE && primary->second.IsStationary())) {
      return;
    }
    float point[2];
    const auto& ids = source_event.PointerID();
    auto it = std::find(ids.begin(), ids.end(), active_first_pointer_id_);
    if (it != ids.end()) {
      const auto index = it - ids.begin();
      point[0] = source_event.PointerX()[index];
      point[1] = source_event.PointerY()[index];
    } else if (name == EVENT_TOUCH_CANCEL) {
      primary->second.GetPrePoint(point);
    } else {
      return;
    }
    DispatchSingleTouchEvent(name, point);
    return;
  }
  auto target_pointer_map = lepus::Value(lepus::Dictionary::Create());
  const auto page_origin =
      AddTargetPointerMap(target_pointer_map, source_event);
  auto raw_event = config_.raw_input_enabled
                       ? CreateRawTouchEvent(name, target_pointer_map,
                                             source_event, page_origin)
                       : nullptr;
  if (name == EVENT_TOUCH_END) {
    platform_ref_->DispatchPositionChangeEvents();
  }
  if (raw_event) {
    SendTouchEvent(kRootId, std::move(raw_event));
  } else if (name == EVENT_TOUCH_END) {
    platform_ref_->SendTouchEventBatch(name, std::move(target_pointer_map),
                                       GetEventRootState(),
                                       source_event.PointerID());
  } else if (!target_pointer_map.Table()->empty() ||
             name == EVENT_TOUCH_CANCEL) {
    platform_ref_->SendTouchEventBatch(name, std::move(target_pointer_map),
                                       GetEventRootState());
  }
}

fml::RefPtr<event::TouchEvent> PlatformEventHandler::CreateRawTouchEvent(
    const std::string& event_name, const lepus::Value& target_touches,
    const PlatformPointerEvent& source_event,
    const std::array<float, 2>& page_origin) {
  BASE_STATIC_STRING_DECL(kInputEventRoot, "eventRoot");
  BASE_STATIC_STRING_DECL(kInputStartsSequence, "startsSequence");
  BASE_STATIC_STRING_DECL(kInputPaths, "paths");
  BASE_STATIC_STRING_DECL(kInputCoordinateScale, "coordinateScale");
  BASE_STATIC_STRING_DECL(kInputScreenOriginXPx, "screenOriginXPx");
  BASE_STATIC_STRING_DECL(kInputScreenOriginYPx, "screenOriginYPx");
  BASE_STATIC_STRING_DECL(kInputRawInput, "rawInput");
  auto touch_event = fml::MakeRefCounted<event::TouchEvent>(
      event_name, target_touches, source_event.TimeStamp());
  auto* event_target_helper = platform_ref_->GetEventTargetHelper();
  const float physical_pixels_per_layout_unit =
      event_target_helper->GetPhysicalPixelsPerLayoutUnit();

  auto raw_input_metadata = lepus::Value(lepus::Dictionary::Create());
  raw_input_metadata.SetProperty(kInputEventRoot,
                                 lepus::Value(target_tree_sign_));
  raw_input_metadata.SetProperty(kInputStartsSequence,
                                 lepus::Value(starts_pointer_sequence_));
  raw_input_metadata.SetProperty(kInputPaths, CreatePointerHitPaths());
  raw_input_metadata.SetProperty(
      kInputCoordinateScale,
      lepus::Value(physical_pixels_per_layout_unit *
                   event_target_helper->GetLayoutsUnitPerPx()));
  raw_input_metadata.SetProperty(
      kInputScreenOriginXPx,
      lepus::Value(page_origin[0] * physical_pixels_per_layout_unit));
  raw_input_metadata.SetProperty(
      kInputScreenOriginYPx,
      lepus::Value(page_origin[1] * physical_pixels_per_layout_unit));
  touch_event->detail().SetProperty(kInputRawInput,
                                    std::move(raw_input_metadata));
  return touch_event;
}

bool PlatformEventHandler::EventThrough() {
  return EventBehavior() & kEventBehaviorEventThrough;
}

void PlatformEventHandler::Config::SetTapSlop(const std::string& tap_slop,
                                              float layouts_unit_per_px) {
  float value = 0.f;
  float logical_tap_slop = 50.f;
  if (base::EndsWith(tap_slop, "px") &&
      base::StringToFloat(tap_slop.substr(0, tap_slop.length() - 2), value,
                          true) &&
      value >= 0.f) {
    logical_tap_slop = value;
  }
  // Pointer coordinates use layout units; tapSlop accepts logical px only.
  this->tap_slop = logical_tap_slop * layouts_unit_per_px;
}

void PlatformEventHandler::InitPointerEnv(PlatformPointerEvent& event) {
  // Pointer identifiers can be reused while another pointer remains active.
  int num = event.PointerCount();
  starts_pointer_sequence_ = target_pointer_map_.empty() && num > 0;
  if (starts_pointer_sequence_) {
    // A split Android DOWN contains just one contact, whose ID can be nonzero.
    // Batched platforms assign IDs starting with zero to simultaneous contacts.
    const auto& ids = event.PointerID();
    active_first_pointer_id_ =
        num == 1 ? ids[0] : *std::min_element(ids.begin(), ids.end());
  }
  for (int i = 0; i < num; ++i) {
    int pointer_id = event.PointerID()[i];
    float pointer_x = event.PointerX()[i];
    float pointer_y = event.PointerY()[i];
    PlatformEventTarget::HitTestTargets hit_targets;
    auto hit_target =
        FindTarget(pointer_x, pointer_y,
                   config_.raw_input_enabled ? &hit_targets : nullptr);
    if (!hit_targets.empty()) {
      pointer_hit_targets_.emplace_back(pointer_id, std::move(hit_targets));
    }
    LOGI("PlatformEventHandler::InitPointerEnv pointer id:" +
         std::to_string(pointer_id) + " x:" + std::to_string(pointer_x) +
         " y:" + std::to_string(pointer_y) + " target:" +
         (hit_target ? std::to_string(hit_target->Sign()) : "null"))
    float down_point[2] = {pointer_x, pointer_y};
    if (starts_pointer_sequence_ && pointer_id == active_first_pointer_id_) {
      // Resolve once for the sequence, before touchstart or :active can rebuild
      // the target tree. Additional pointers must not change native
      // arbitration.
      if (!has_pending_behavior_) {
        event_behavior_ =
            ResolveEventBehavior(GetTargetTree(), hit_target, down_point,
                                 platform_ref_->GetEventThroughConfig());
      }
      has_pending_behavior_ = false;
      first_target_sign_ = hit_target ? hit_target->Sign() : -1;
      gesture_pointer_id_ = pointer_id;
      first_renderer_host_sign_ =
          hit_target ? hit_target->RendererHostSign() : -1;
      memcpy(first_pointer_down_point_, down_point, sizeof(float) * 2);
    }
    target_pointer_map_.insert_or_assign(
        pointer_id, PlatformEventTargetDetail(
                        hit_target ? hit_target->Sign() : -1, down_point));
  }
}

void PlatformEventHandler::ResetPointerEnv(PlatformPointerEvent& event) {
  for (int pointer_id : event.PointerID()) {
    target_pointer_map_.erase(pointer_id);
    if (pointer_id == active_first_pointer_id_) {
      active_first_pointer_id_ = -1;
    }
  }
  if (active_first_pointer_id_ == -1) {
    DeactivatePseudoStatus();
  }
}

void PlatformEventHandler::OnPointerDown() {
  if (!starts_pointer_sequence_) {
    return;
  }
  first_pointer_moved_ = false;
  first_pointer_outside_ = false;
  click_target_chain_.clear();
  scroll_offset_for_tap_.clear();
  bool activate = config_.has_pointer_pseudo;
  std::vector<event::PseudoStatusChange> changes;
  auto target = GetEventTarget(first_target_sign_);
  while (target) {
    const auto sign = target->Sign();
    const auto& events = target->EventSet();
    if (!click_target_chain_.empty() ||
        std::find(events.begin(), events.end(), PlatformEventName::kClick) !=
            events.end()) {
      click_target_chain_.push_back(sign);
    }
    if (target->IsScrollContainer()) {
      scroll_offset_for_tap_[sign] = {target->ScrollOffsetX(),
                                      target->ScrollOffsetY()};
    }
    if (activate) {
      active_target_chain_.push_back(sign);
      changes.push_back(
          {sign, 0, static_cast<uint32_t>(LynxPseudoStatus::kActive)});
      activate = target->TouchPseudoPropagation();
    }
    target = target->ParentTarget();
  }
  platform_ref_->UpdatePseudoStatuses(std::move(changes));
}

bool PlatformEventHandler::HasScrollContainerScrolledForTap() {
  for (const auto& [sign, previous_offset] : scroll_offset_for_tap_) {
    const auto target = GetEventTarget(sign);
    if (base::FloatsNotEqual(target ? target->ScrollOffsetX() : 0.f,
                             previous_offset[0]) ||
        base::FloatsNotEqual(target ? target->ScrollOffsetY() : 0.f,
                             previous_offset[1])) {
      return true;
    }
  }
  return false;
}

bool PlatformEventHandler::OnPointerMove(PlatformPointerEvent& event) {
  bool has_pointer_moved = false;
  bool deactivate = false;
  for (int index = 0; index < event.PointerCount(); ++index) {
    const int pointer_id = event.PointerID()[index];
    auto target = target_pointer_map_.find(pointer_id);
    const float point[] = {event.PointerX()[index], event.PointerY()[index]};
    if (target == target_pointer_map_.end() ||
        !target->second.UpdatePoint(point)) {
      continue;
    }
    has_pointer_moved = true;
    if (pointer_id != active_first_pointer_id_ || first_pointer_moved_) {
      continue;
    }
    const float dx = point[0] - first_pointer_down_point_[0];
    const float dy = point[1] - first_pointer_down_point_[1];
    if (GetOSType() == OSType::kAndroid) {
      first_pointer_moved_ =
          std::abs(dx) > config_.tap_slop || std::abs(dy) > config_.tap_slop;
    } else {
      first_pointer_moved_ = base::FloatsLarger(
          dx * dx + dy * dy, config_.tap_slop * config_.tap_slop);
    }
    if (!first_pointer_outside_ && !click_target_chain_.empty()) {
      first_pointer_outside_ =
          IsPointerMoveOutside(FindTarget(point[0], point[1]));
    }
    deactivate = !active_target_chain_.empty() && !CanRespondFocus();
  }
  if (deactivate) {
    DeactivatePseudoStatus();
  }
  return has_pointer_moved;
}

void PlatformEventHandler::CancelPointerSequence() {
  target_pointer_map_.clear();
  active_first_pointer_id_ = -1;
  first_target_sign_ = -1;
  first_renderer_host_sign_ = -1;
  has_pending_behavior_ = false;
  starts_pointer_sequence_ = false;
  click_target_chain_.clear();
  scroll_offset_for_tap_.clear();
  DeactivatePseudoStatus();
}

void PlatformEventHandler::HandlePointerDown(PlatformPointerEvent& event) {
  InitPointerEnv(event);
  if (EventThrough()) {
    ResetPointerEnv(event);
    return;
  }
  DispatchPointerEvent(EVENT_TOUCH_START, event);
  OnPointerDown();
}

void PlatformEventHandler::HandlePointerMove(PlatformPointerEvent& event) {
  if (!OnPointerMove(event)) {
    return;
  }
  DispatchPointerEvent(EVENT_TOUCH_MOVE, event);
}

void PlatformEventHandler::HandlePointerUp(PlatformPointerEvent& event) {
  DispatchPointerEvent(EVENT_TOUCH_END, event);
  ResetPointerEnv(event);
}

void PlatformEventHandler::HandlePointerCancel(PlatformPointerEvent& event) {
  DispatchPointerEvent(EVENT_TOUCH_CANCEL, event);
  CancelPointerSequence();
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::GetTargetTree() const {
  return platform_ref_->GetEventTargetHelper()->GetEventRootTree(
      target_tree_sign_);
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::GetEventTarget(
    int32_t sign) const {
  auto* root =
      platform_ref_->GetEventTargetHelper()->FindEventRoot(target_tree_sign_);
  return root && root->tree ? root->GetTarget(sign) : nullptr;
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::FindTarget(
    float pointer_x, float pointer_y,
    PlatformEventTarget::HitTestTargets* hit_targets) {
  auto target_tree = GetTargetTree();
  if (!target_tree) {
    return nullptr;
  }
  float point[] = {pointer_x, pointer_y};
  const auto mode = config_.raw_input_enabled
                        ? PlatformEventTarget::HitTestMode::kRegisteredTargets
                        : PlatformEventTarget::HitTestMode::kDefault;
  return target_tree->HitTest(point, mode, hit_targets);
}

bool PlatformEventHandler::CanRespondFocus() {
  return !first_pointer_moved_ &&
         CanRespondTap(GetEventTarget(first_target_sign_));
}

bool PlatformEventHandler::CanRespondTap(
    fml::RefPtr<PlatformEventTarget> target) {
  return target && !HasScrollContainerScrolledForTap();
}

void PlatformEventHandler::DeactivatePseudoStatus() {
  if (active_target_chain_.empty()) {
    return;
  }
  std::vector<event::PseudoStatusChange> changes;
  changes.reserve(active_target_chain_.size());
  for (auto sign : active_target_chain_) {
    auto target = platform_ref_->GetEventTargetHelper()->GetEventTarget(sign);
    if (!target || target->RootId() == target_tree_sign_) {
      changes.push_back(
          {sign, static_cast<uint32_t>(LynxPseudoStatus::kActive), 0});
    }
  }
  active_target_chain_.clear();
  platform_ref_->UpdatePseudoStatuses(std::move(changes));
}

bool PlatformEventHandler::IsPointerMoveOutside(
    fml::RefPtr<PlatformEventTarget> target) {
  for (auto sign : click_target_chain_) {
    if (!target || target->Sign() != sign) {
      return true;
    }
    target = target->ParentTarget();
  }
  return false;
}

void PlatformEventHandler::GetTargetPoint(
    fml::RefPtr<PlatformEventTarget> target, float target_point[2],
    float page_point[2]) {
  auto root_target = GetTargetTree();
  if (!root_target) {
    return;
  }
  platform_ref_->GetEventTargetHelper()->ConvertPointFromAncestorToDescendant(
      target_point, root_target, target, page_point);
}

std::array<float, 2> PlatformEventHandler::AddTargetPointerMap(
    lepus::Value& target_pointer_map, const PlatformPointerEvent& event) {
  auto target_tree = GetTargetTree();
  if (!target_tree) {
    return {};
  }
  auto dict = target_pointer_map.Table();
  if (!config_.raw_input_enabled && event.ActionType() == 3) {
    for (const auto& entry : target_pointer_map_) {
      const auto sign = entry.second.TargetSign();
      if (GetEventTarget(sign)) {
        dict->SetValue(std::to_string(sign), lepus::CArray::Create());
      }
    }
    return {};
  }
  auto* helper = platform_ref_->GetEventTargetHelper();
  const auto page_offset =
      helper->GetEventRootOffsetToPageRoot(target_tree_sign_);
  const auto client_origin = GetClientOrigin();
  int num = event.PointerCount();
  for (int i = 0; i < num; ++i) {
    int pointer_id = event.PointerID()[i];
    if (auto pointer_target = target_pointer_map_.find(pointer_id);
        pointer_target != target_pointer_map_.end()) {
      if (!config_.raw_input_enabled && event.ActionType() == 2 &&
          pointer_target->second.IsStationary()) {
        continue;
      }
      // Raw samples belong to the Page's capture, even when a selected carrier
      // was rebuilt or this pointer hit no registered target. Compose retains
      // the logical paths; only ordinary events need the original leaf here.
      auto target = config_.raw_input_enabled
                        ? target_tree
                        : GetEventTarget(pointer_target->second.TargetSign());
      if (!target) {
        continue;
      }

      std::string target_sign = std::to_string(target->Sign());
      float root_point[2] = {event.PointerX()[i], event.PointerY()[i]};
      float target_point[2] = {root_point[0], root_point[1]};
      GetTargetPoint(target, target_point, root_point);
      auto pointer = lepus::CArray::Create();
      pointer->emplace_back(pointer_id);
      pointer->emplace_back(root_point[0] + client_origin[0]);
      pointer->emplace_back(root_point[1] + client_origin[1]);
      pointer->emplace_back(root_point[0] + page_offset[0]);
      pointer->emplace_back(root_point[1] + page_offset[1]);
      pointer->emplace_back(target_point[0]);
      pointer->emplace_back(target_point[1]);

      if (auto it = dict->find(target_sign); it != dict->end()) {
        it->second.Array()->emplace_back(std::move(pointer));
      } else {
        auto array = lepus::CArray::Create();
        array->emplace_back(std::move(pointer));
        dict->SetValue(target_sign, std::move(array));
      }
    }
  }
  return {client_origin[0] - page_offset[0], client_origin[1] - page_offset[1]};
}

}  // namespace tasm
}  // namespace lynx

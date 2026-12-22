// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_event_handler.h"

#include <algorithm>
#include <cmath>
#include <limits>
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
    : target_sign_(target_sign) {
  memcpy(down_point_, down_point, sizeof(float) * 2);
}

void PlatformEventHandler::PlatformEventTargetDetail::GetDownPoint(
    float down_point[2]) {
  memcpy(down_point, down_point_, sizeof(float) * 2);
}

void PlatformEventHandler::PlatformEventTargetDetail::GetPrePoint(
    float pre_point[2]) {
  memcpy(pre_point, pre_point_, sizeof(float) * 2);
}

void PlatformEventHandler::PlatformEventTargetDetail::GetLastPoint(
    float point[2]) const {
  const float* last_point = pre_point_[0] == std::numeric_limits<float>::max()
                                ? down_point_
                                : pre_point_;
  memcpy(point, last_point, sizeof(float) * 2);
}

void PlatformEventHandler::PlatformEventTargetDetail::SetPrePoint(
    float pre_point[2]) {
  memcpy(pre_point_, pre_point, sizeof(float) * 2);
}

bool PlatformEventHandler::OnInputEvent(
    fml::RefPtr<PlatformEventTarget> target_tree, int int_event_data[],
    float float_event_data[], int64_t time_stamp) {
  target_tree_sign_ = target_tree ? target_tree->Sign() : -1;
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
    fml::RefPtr<PlatformEventTarget> target_tree, float root_point[2],
    const PlatformEventThroughConfig& config) {
  const auto hit_test_mode =
      raw_input_enabled_ ? PlatformEventTarget::HitTestMode::kRegisteredTargets
                         : PlatformEventTarget::HitTestMode::kDefault;
  auto hit_target =
      target_tree ? target_tree->HitTest(root_point, hit_test_mode) : nullptr;
  event_behavior_ =
      ResolveEventBehavior(target_tree, hit_target, root_point, config);
  pending_event_behavior_root_sign_ = target_tree ? target_tree->Sign() : -1;
  return EventBehavior();
}

uint32_t PlatformEventHandler::ResolveEventBehavior(
    const fml::RefPtr<PlatformEventTarget>& target_tree,
    const fml::RefPtr<PlatformEventTarget>& hit_target, float root_point[2],
    const PlatformEventThroughConfig& config) {
  consume_slide_event_angles_.clear();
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
    DispatchGestureEvent(EVENT_TAP, root_point);
  }
  auto click_target = click_target_chain_.empty()
                          ? nullptr
                          : GetEventTarget(click_target_chain_.front());
  if (!first_pointer_outside_ && CanRespondTap(click_target)) {
    DispatchGestureEvent(EVENT_CLICK, root_point);
  }
}

void PlatformEventHandler::OnLongPress() {
  if (!CanDispatchRecognizedGesture()) {
    return;
  }

  float root_point[2] = {first_pointer_down_point_[0],
                         first_pointer_down_point_[1]};
  DispatchGestureEvent(EVENT_LONG_PRESS, root_point);
}

void PlatformEventHandler::DispatchGestureEvent(const std::string& name,
                                                float root_point[2]) {
  auto first_target = GetEventTarget(first_target_sign_);
  auto target_tree = GetTargetTree();
  if (!first_target || !target_tree) {
    LOGE(
        "PlatformEventHandler::DispatchGestureEvent target is missing for "
        "event: " +
        name);
    return;
  }
  float target_point[2] = {root_point[0], root_point[1]};
  GetTargetPoint(first_target, target_point, root_point);
  float page_point[2] = {root_point[0], root_point[1]};
  platform_ref_->GetEventTargetHelper()->ConvertPointFromTargetToPageRootTarget(
      page_point, target_tree, page_point);
  float client_point[2] = {root_point[0], root_point[1]};
  platform_ref_->GetEventTargetHelper()->ConvertPointFromTargetToScreen(
      client_point, target_tree, client_point);
  auto gesture_event = fml::MakeRefCounted<event::TouchEvent>(
      name, target_point[0], target_point[1], page_point[0], page_point[1],
      client_point[0], client_point[1]);
  auto* emitter = platform_ref_->GetEventEmitter();
  if (raw_input_enabled_) {
    emitter->SendEvent(first_target->Sign(), std::move(gesture_event));
  } else {
    emitter->SendGestureEvent(first_target, std::move(gesture_event));
  }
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
  const bool raw_input = raw_input_enabled_;
  const bool enable_multi_touch = enable_multi_touch_;
  const int32_t recipient = raw_input ? kRootId : first_target_sign_;
  if (!raw_input && !enable_multi_touch && !GetEventTarget(recipient)) {
    return;
  }
  auto target_pointer_map = lepus::Value(lepus::Dictionary::Create());
  AddTargetPointerMap(target_pointer_map, source_event);
  auto raw_event =
      raw_input ? CreateRawTouchEvent(name, target_pointer_map, source_event)
                : nullptr;
  if (name == EVENT_TOUCH_END) {
    platform_ref_->DispatchPositionChangeEvents();
  }
  auto* emitter = platform_ref_->GetEventEmitter();
  if (raw_input) {
    emitter->SendEvent(recipient, std::move(raw_event));
  } else {
    emitter->SendTouchEvent(recipient, name, std::move(target_pointer_map),
                            enable_multi_touch);
  }
}

fml::RefPtr<event::TouchEvent> PlatformEventHandler::CreateRawTouchEvent(
    const std::string& event_name, const lepus::Value& target_touches,
    const PlatformPointerEvent& source_event) {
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
  float screen_origin[2] = {0.f, 0.f};
  event_target_helper->GetRootViewLocationOnScreen(screen_origin);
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
      lepus::Value(screen_origin[0] * physical_pixels_per_layout_unit));
  raw_input_metadata.SetProperty(
      kInputScreenOriginYPx,
      lepus::Value(screen_origin[1] * physical_pixels_per_layout_unit));
  touch_event->detail().SetProperty(kInputRawInput,
                                    std::move(raw_input_metadata));
  return touch_event;
}

bool PlatformEventHandler::EventThrough() {
  return EventBehavior() & kEventBehaviorEventThrough;
}

void PlatformEventHandler::SetTapSlop(const std::string& tap_slop) {
  float value = 0.f;
  float logical_tap_slop = 50.f;
  if (base::EndsWith(tap_slop, "px") &&
      base::StringToFloat(tap_slop.substr(0, tap_slop.length() - 2), value,
                          true) &&
      value >= 0.f) {
    logical_tap_slop = value;
  }
  // Pointer coordinates use layout units; tapSlop accepts logical px only.
  tap_slop_ = logical_tap_slop *
              platform_ref_->GetEventTargetHelper()->GetLayoutsUnitPerPx();
}

void PlatformEventHandler::SetHasPointerPseudo(bool has_pointer_pseudo) {
  has_pointer_pseudo_ = has_pointer_pseudo_ || has_pointer_pseudo;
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
    auto hit_target = FindTarget(pointer_x, pointer_y,
                                 raw_input_enabled_ ? &hit_targets : nullptr);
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
      if (pending_event_behavior_root_sign_ != target_tree_sign_) {
        event_behavior_ =
            ResolveEventBehavior(GetTargetTree(), hit_target, down_point,
                                 platform_ref_->GetEventThroughConfig());
      }
      pending_event_behavior_root_sign_ = -1;
      first_target_sign_ = hit_target ? hit_target->Sign() : -1;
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
  if (event.ActionType() == 3) {
    // CANCEL terminates the whole sequence, including packets without points.
    ClearActivePointers();
    has_pointer_moved_ = false;
    return;
  }
  int num = event.PointerCount();
  for (int i = 0; i < num; ++i) {
    int pointer_id = event.PointerID()[i];
    target_pointer_map_.erase(pointer_id);
    if (pointer_id == active_first_pointer_id_) {
      active_first_pointer_id_ = -1;
    }
  }
  has_pointer_moved_ = false;
}

void PlatformEventHandler::InitClickEnv() {
  click_target_chain_.clear();
  auto target = GetEventTarget(first_target_sign_);
  while (target && target->ParentTarget() != target) {
    click_target_chain_.push_back(target->Sign());
    target = target->ParentTarget();
  }

  while (!click_target_chain_.empty()) {
    auto last_target = GetEventTarget(click_target_chain_.front());
    if (!last_target) {
      click_target_chain_.pop_front();
      continue;
    }
    // Start the chain at the first node with a click listener.
    if (last_target->HasBuiltinEvent(PlatformEventName::kClick)) {
      break;
    }
    click_target_chain_.pop_front();
  }

  for (auto sign : click_target_chain_) {
    auto click_target = GetEventTarget(sign);
    if (!click_target) {
      continue;
    }
    click_target->OnResponseChain();
  }
}

void PlatformEventHandler::ResetClickEnv() {
  for (auto sign : click_target_chain_) {
    auto click_target = GetEventTarget(sign);
    if (!click_target) {
      continue;
    }
    click_target->OffResponseChain();
  }
}

void PlatformEventHandler::RecordScrollOffsetsForTap() {
  scroll_offset_for_tap_.clear();
  auto* target_helper = platform_ref_ != nullptr
                            ? platform_ref_->GetEventTargetHelper()
                            : nullptr;
  if (target_helper == nullptr) {
    return;
  }

  auto target = GetEventTarget(first_target_sign_);
  while (target && target->ParentTarget() != target) {
    if (target->RendererHostSign() == target->Sign() &&
        target->IsScrollContainer()) {
      float offset[2] = {0.f, 0.f};
      target_helper->GetPlatformRendererScrollOffset(target->Sign(), offset);
      scroll_offset_for_tap_.insert_or_assign(
          target->Sign(), std::array<float, 2>{offset[0], offset[1]});
    }
    target = target->ParentTarget();
  }
}

bool PlatformEventHandler::HasScrollContainerScrolledForTap() {
  auto* target_helper = platform_ref_ != nullptr
                            ? platform_ref_->GetEventTargetHelper()
                            : nullptr;
  if (target_helper == nullptr) {
    return false;
  }

  for (const auto& it : scroll_offset_for_tap_) {
    float offset[2] = {0.f, 0.f};
    target_helper->GetPlatformRendererScrollOffset(it.first, offset);
    if (base::FloatsNotEqual(offset[0], it.second[0]) ||
        base::FloatsNotEqual(offset[1], it.second[1])) {
      return true;
    }
  }
  return false;
}

void PlatformEventHandler::OnPointerDown() {
  if (starts_pointer_sequence_) {
    event_target_chain_.clear();
    first_pointer_moved_ = false;
    first_pointer_outside_ = false;
    InitClickEnv();
    RecordScrollOffsetsForTap();
    ActivePseudoStatus();
  }
}

void PlatformEventHandler::OnPointerMove(PlatformPointerEvent& event) {
  int num = event.PointerCount();
  bool first_pointer_changed = false;
  float pre_page_point[2] = {0.f};
  for (int i = 0; i < num; ++i) {
    int pointer_id = event.PointerID()[i];
    float page_point[2] = {event.PointerX()[i], event.PointerY()[i]};
    if (auto target = target_pointer_map_.find(pointer_id);
        target != target_pointer_map_.end()) {
      target->second.GetPrePoint(pre_page_point);
      // check for pointer movement.
      if (base::FloatsNotEqual(page_point[0], pre_page_point[0]) ||
          base::FloatsNotEqual(page_point[1], pre_page_point[1])) {
        has_pointer_moved_ = true;
        target->second.SetPrePoint(page_point);
        if (pointer_id == active_first_pointer_id_ && !first_pointer_moved_) {
          first_pointer_changed = true;
          float down_page_point[2] = {0.f};
          target->second.GetDownPoint(down_page_point);
          const float dx = page_point[0] - down_page_point[0];
          const float dy = page_point[1] - down_page_point[1];
          if (GetOSType() == OSType::kAndroid) {
            first_pointer_moved_ =
                std::abs(dx) > tap_slop_ || std::abs(dy) > tap_slop_;
          } else {
            first_pointer_moved_ =
                base::FloatsLarger(dx * dx + dy * dy, tap_slop_ * tap_slop_);
          }
        }
      }
    }
  }

  if (first_pointer_changed) {
    if (auto first_pointer_target =
            target_pointer_map_.find(active_first_pointer_id_);
        first_pointer_target != target_pointer_map_.end()) {
      first_pointer_target->second.GetPrePoint(pre_page_point);
      // check whether it exceeds the bounds of the node registered by the click
      // event.
      if (!click_target_chain_.empty()) {
        auto target = FindTarget(pre_page_point[0], pre_page_point[1]);
        first_pointer_outside_ =
            first_pointer_outside_ || IsPointerMoveOutside(target);
      }
      // check if the movement threshold is exceeded or there is node scrolling.
      if (first_pointer_moved_ ||
          !CanRespondTap(GetEventTarget(first_target_sign_))) {
        DeactivatePseudoStatus(LynxPseudoStatus::kActive);
      }
    }
  }
}

void PlatformEventHandler::OnPointerUp(PlatformPointerEvent& event) {
  int num = event.PointerCount();
  for (int i = 0; i < num; ++i) {
    if (event.PointerID()[i] == active_first_pointer_id_) {
      ResetClickEnv();
      DeactivatePseudoStatus(LynxPseudoStatus::kAll);
      break;
    }
  }
}

void PlatformEventHandler::OnPointerCancel(PlatformPointerEvent& event) {
  ResetClickEnv();
  scroll_offset_for_tap_.clear();
  DeactivatePseudoStatus(LynxPseudoStatus::kAll);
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
  OnPointerMove(event);
  if (!has_pointer_moved_) {
    return;
  }
  DispatchPointerEvent(EVENT_TOUCH_MOVE, event);
}

void PlatformEventHandler::HandlePointerUp(PlatformPointerEvent& event) {
  DispatchPointerEvent(EVENT_TOUCH_END, event);
  OnPointerUp(event);
  ResetPointerEnv(event);
}

void PlatformEventHandler::HandlePointerCancel(PlatformPointerEvent& event) {
  DispatchPointerEvent(EVENT_TOUCH_CANCEL, event);
  OnPointerCancel(event);
  ResetPointerEnv(event);
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::GetTargetTree() const {
  return platform_ref_->GetEventTargetHelper()->GetEventRootTree(
      target_tree_sign_);
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::GetEventTarget(
    int32_t sign) const {
  auto target = platform_ref_->GetEventTargetHelper()->GetEventTarget(sign);
  // A tracked node may have been removed or moved to another event root.
  return target && target->RootId() == target_tree_sign_ && GetTargetTree()
             ? target
             : nullptr;
}

fml::RefPtr<PlatformEventTarget> PlatformEventHandler::FindTarget(
    float pointer_x, float pointer_y,
    PlatformEventTarget::HitTestTargets* hit_targets) {
  auto target_tree = GetTargetTree();
  if (!target_tree) {
    return nullptr;
  }
  float point[] = {pointer_x, pointer_y};
  return target_tree->HitTest(
      point,
      raw_input_enabled_ ? PlatformEventTarget::HitTestMode::kRegisteredTargets
                         : PlatformEventTarget::HitTestMode::kDefault,
      hit_targets);
}

bool PlatformEventHandler::CanRespondFocus() {
  return !first_pointer_moved_ &&
         CanRespondTap(GetEventTarget(first_target_sign_));
}

bool PlatformEventHandler::CanRespondTap(
    fml::RefPtr<PlatformEventTarget> target) {
  if (!target) {
    return false;
  }
  if (HasScrollContainerScrolledForTap()) {
    return false;
  }
  return true;
}

void PlatformEventHandler::ActivePseudoStatus() {
  std::vector<event::PseudoStatusChange> changes;
  auto current = GetEventTarget(first_target_sign_);
  while (current && current->ParentTarget() != current) {
    event_target_chain_.push_back(current->Sign());
    if (!current->TouchPseudoPropagation()) {
      break;
    }
    current = current->ParentTarget();
  }

  // updating pseudo status can synchronously rebuild the event target tree, so
  // capture the response chain before applying any updates.
  for (auto sign : event_target_chain_) {
    auto status_it = pseudo_statuses_.find(sign);
    const auto pre_status = status_it == pseudo_statuses_.end()
                                ? LynxPseudoStatus::kNone
                                : status_it->second;
    const auto current_status = static_cast<LynxPseudoStatus>(
        static_cast<int>(pre_status) |
        static_cast<int>(LynxPseudoStatus::kActive));
    pseudo_statuses_.insert_or_assign(sign, current_status);

    auto target = GetEventTarget(sign);
    if (!target) {
      continue;
    }
    if (has_pointer_pseudo_ && pre_status != current_status) {
      // update :active for target.
      changes.push_back({sign, static_cast<uint32_t>(pre_status),
                         static_cast<uint32_t>(current_status)});
    }
  }
  platform_ref_->UpdatePseudoStatuses(std::move(changes));
}

void PlatformEventHandler::DeactivatePseudoStatus(LynxPseudoStatus status) {
  std::vector<event::PseudoStatusChange> changes;
  const int int_status = static_cast<int>(status);
  for (auto sign : event_target_chain_) {
    auto status_it = pseudo_statuses_.find(sign);
    if (status_it == pseudo_statuses_.end()) {
      continue;
    }
    const auto pre_status = status_it->second;
    const auto current_status = static_cast<LynxPseudoStatus>(
        static_cast<int>(pre_status) & ~int_status);

    auto target = GetEventTarget(sign);
    if (target && has_pointer_pseudo_ && pre_status != current_status) {
      // update :active for target.
      changes.push_back({sign, static_cast<uint32_t>(pre_status),
                         static_cast<uint32_t>(current_status)});
    }
    if (current_status == LynxPseudoStatus::kNone) {
      pseudo_statuses_.erase(status_it);
    } else {
      status_it->second = current_status;
    }
  }
  event_target_chain_.clear();
  platform_ref_->UpdatePseudoStatuses(std::move(changes));
}

bool PlatformEventHandler::IsPointerMoveOutside(
    fml::RefPtr<PlatformEventTarget> target) {
  if (!target) {
    return true;
  }

  std::vector<int32_t> target_chain;
  while (target && target->ParentTarget() != target) {
    target_chain.push_back(target->Sign());
    target = target->ParentTarget();
  }

  // if the length of the new event response chain is less than
  // click_target_chain_ or if there are different nodes, it is determined that
  // the element is removed from the range.
  if (target_chain.size() < click_target_chain_.size()) {
    return true;
  }
  int num = static_cast<int>(click_target_chain_.size());
  for (int i = 0; i < num; ++i) {
    if (click_target_chain_[i] != target_chain[i]) {
      return true;
    }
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

void PlatformEventHandler::AddTargetPointerMap(
    lepus::Value& target_pointer_map, const PlatformPointerEvent& event) {
  auto target_tree = GetTargetTree();
  if (!target_tree) {
    return;
  }
  auto dict = target_pointer_map.Table();
  auto add_pointer = [&](int pointer_id,
                         const PlatformEventTargetDetail& pointer_target,
                         float root_point[2]) {
    if (!raw_input_enabled_ && !enable_multi_touch_ &&
        pointer_id != active_first_pointer_id_) {
      return;
    }
    // Raw samples belong to the Page's capture, even when a selected carrier
    // was rebuilt or this pointer hit no registered target. Compose retains
    // the logical paths; only ordinary events need the original leaf here.
    auto target = raw_input_enabled_
                      ? target_tree
                      : GetEventTarget(pointer_target.TargetSign());
    if (!target) {
      return;
    }

    float target_point[2] = {root_point[0], root_point[1]};
    GetTargetPoint(target, target_point, root_point);
    float page_point[2] = {root_point[0], root_point[1]};
    auto* helper = platform_ref_->GetEventTargetHelper();
    helper->ConvertPointFromTargetToPageRootTarget(page_point, target_tree,
                                                   page_point);
    float client_point[2] = {root_point[0], root_point[1]};
    helper->ConvertPointFromTargetToScreen(client_point, target_tree,
                                           client_point);

    auto pointer = lepus::CArray::Create();
    pointer->emplace_back(pointer_id);
    pointer->emplace_back(client_point[0]);
    pointer->emplace_back(client_point[1]);
    pointer->emplace_back(page_point[0]);
    pointer->emplace_back(page_point[1]);
    pointer->emplace_back(target_point[0]);
    pointer->emplace_back(target_point[1]);

    std::string target_sign = std::to_string(target->Sign());
    if (auto it = dict->find(target_sign); it != dict->end()) {
      it->second.Array()->emplace_back(std::move(pointer));
    } else {
      auto array = lepus::CArray::Create();
      array->emplace_back(std::move(pointer));
      dict->SetValue(target_sign, std::move(array));
    }
  };

  const auto& pointer_ids = event.PointerID();
  for (int i = 0; i < event.PointerCount(); ++i) {
    const int pointer_id = pointer_ids[i];
    if (auto pointer_target = target_pointer_map_.find(pointer_id);
        pointer_target != target_pointer_map_.end()) {
      float root_point[2] = {event.PointerX()[i], event.PointerY()[i]};
      add_pointer(pointer_id, pointer_target->second, root_point);
    }
  }

  if (!raw_input_enabled_ && event.ActionType() == 3) {
    // CANCEL ends every active contact, even if the platform omits its sample.
    for (const auto& [pointer_id, pointer_target] : target_pointer_map_) {
      if (std::find(pointer_ids.begin(), pointer_ids.end(), pointer_id) ==
          pointer_ids.end()) {
        float root_point[2];
        pointer_target.GetLastPoint(root_point);
        add_pointer(pointer_id, pointer_target, root_point);
      }
    }
  }
}

}  // namespace tasm
}  // namespace lynx

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

#include "base/include/fml/time/time_delta.h"
#include "base/trace/native/trace_event.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/event/custom_event.h"
#include "core/event/event.h"
#include "core/renderer/dom/fragment/event/platform_event_target_exposure.h"
#include "core/renderer/dom/fragment/event/platform_position_change_observer.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/ui_wrapper/common/native_prop_bundle.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/renderer/utils/diff_algorithm.h"
#include "core/renderer/utils/value_utils.h"
#include "core/shell/lynx_engine.h"
#include "core/shell/lynx_shell.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "gfx/public/display_list.h"

namespace lynx::tasm {
namespace {

int32_t ToInt(float value) { return static_cast<int32_t>(value); }

constexpr int64_t kEventTargetTreeUpdateIntervalMs = 50;
constexpr int32_t kUnknownEventTargetRootId = -1;

}  // namespace

NativePaintingCtxPlatformRef::NativePaintingCtxPlatformRef(
    std::unique_ptr<PlatformRendererFactory> view_factory)
    : view_factory_(std::move(view_factory)),
      event_target_task_runner_(base::UIThread::GetRunner()),
      position_change_observer_(this, event_target_task_runner_) {
  // TODO(hexionghui): The task runner should be obtained from the shell.
  event_target_exposure_ = std::make_shared<PlatformEventTargetExposure>(
      this, event_target_task_runner_);
}

void NativePaintingCtxPlatformRef::CreatePlatformRenderer(
    int id, PlatformRendererType type, const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  renderers_.insert_or_assign(
      id, view_factory_->CreateRenderer(id, type, init_data, init_config));
}

void NativePaintingCtxPlatformRef::CreatePlatformExtendedRenderer(
    int id, const base::String &tag_name,
    const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  renderers_.insert_or_assign(id, view_factory_->CreateExtendedRenderer(
                                      id, tag_name, init_data, init_config));
}

void NativePaintingCtxPlatformRef::UpdateDisplayList(
    int id, DisplayList &&display_list) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  auto it = renderers_.find(id);
  if (it == renderers_.end()) {
    return;
  }

  MarkEventTargetTreeDirty(id);
  const auto &layer = it->second;
  // Rebuild the sublayers according to the new SubLayers in the display list
  // with MyersDiff. And generate actual addChild and removeChild actions for
  // PlatformRenderer here.
  if (display_list.GetContentItemsSize() > 0) {
    // When it has no content op, it's a shortcut just update subtree properties
    // without a entire draw pass.
    RebuildSubLayers(layer, display_list.SubLayers());
  }

  layer->UpdateDisplayList(std::move(display_list));
  RequestPositionChangeCheck();
}

void NativePaintingCtxPlatformRef::UpdateDisplayLists(
    DisplayListUpdateBatch &&batch) {
  for (auto &update : batch) {
    UpdateDisplayList(update.id, std::move(update.display_list));
  }
}

void NativePaintingCtxPlatformRef::UpdateLayoutMetrics(
    int id, float left, float top, float width, float height,
    const float *paddings, const float *margins, const float *borders) {
  auto it = renderers_.find(id);
  if (it == renderers_.end() || it->second == nullptr) {
    return;
  }

  MarkEventTargetTreeDirty(id);
  auto renderer = fml::static_ref_ptr_cast<PlatformRendererImpl>(it->second);
  renderer->UpdateLayoutMetrics(left, top, width, height, paddings, margins,
                                borders);
}

void NativePaintingCtxPlatformRef::RemovePaintingNode(int parent, int child,
                                                      int index, bool is_move) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  MarkEventTargetTreeDirty(parent);
  if (auto it_child = renderers_.find(child); it_child != renderers_.end()) {
    it_child->second->RemoveFromParent();
  }
}

void NativePaintingCtxPlatformRef::DestroyPaintingNode(int parent, int child,
                                                       int index) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  if (child == input_focused_editor_sign_) {
    ++input_focus_request_id_;
    input_focused_editor_sign_ = 0;
    InvokePlatformViewUIMethod(child, "blur", lepus::Value(),
                               [](int32_t, const pub::Value &) {});
  }
  MarkEventTargetTreeDirty(parent);
  if (event_target_helper_->IsActiveEventRoot(child)) {
    if (IsRawInputEnabled() && event_handler_->EventRootSign() == child) {
      event_handler_->ClearActivePointers();
    }
    event_target_exposure_->RemoveExposureTargetsInEventRoot(child);
    event_target_helper_->RemoveActiveEventRoot(child);
    ClearEventTargetRootDirty(child);
  }
  if (auto it_child = renderers_.find(child); it_child != renderers_.end()) {
    it_child->second->RemoveFromParent();
    renderers_.erase(child);
  }
  event_target_helper_->InvalidateScrollContainerCache(child);
  platform_event_bundles_.erase(child);
  text_event_target_ranges_.erase(child);
}

void NativePaintingCtxPlatformRef::RebuildSubLayers(
    const fml::RefPtr<PlatformRenderer> &renderer,
    const base::InlineVector<int, 16> &new_children) {
  const auto &existing_children = renderer->Children();

  if (existing_children.empty()) {
    // If there are no existing children, simply add all new sublayers.
    for (int child_id : new_children) {
      auto child_it = renderers_.find(child_id);
      if (child_it != renderers_.end()) {
        renderer->AddChild(child_it->second);
      }
    }
    return;
  }

  // Use MyersDiff to compare existing children with new display_list
  // SubLayers Custom comparator: compare existing child's ID with new child
  // ID
  auto id_compare = [](const fml::RefPtr<PlatformRenderer> &existing_child,
                       int new_child_id) {
    return existing_child->GetId() == new_child_id;
  };

  // Perform diff
  auto diff_result = myers_diff::MyersDiffWithoutUpdate(
      existing_children.begin(), existing_children.end(), new_children.begin(),
      new_children.end(), id_compare);

  if (diff_result.removals_.empty() && diff_result.insertions_.empty()) {
    return;
  }
  renderer->OnRebuildSubRenderers();

  // Apply removals: process in reverse order to avoid index shifting
  std::sort(diff_result.removals_.begin(), diff_result.removals_.end(),
            std::greater<>());
  for (int idx : diff_result.removals_) {
    if (idx >= 0 && static_cast<size_t>(idx) < existing_children.size()) {
      existing_children[idx]->RemoveFromParent();
    }
  }

  // Apply insertions
  for (int insert_pos : diff_result.insertions_) {
    if (insert_pos < 0 ||
        static_cast<size_t>(insert_pos) >= new_children.size()) {
      continue;
    }
    int child_id = new_children[insert_pos];
    auto child_it = renderers_.find(child_id);
    if (child_it != renderers_.end()) {
      renderer->AddChild(child_it->second, insert_pos);
    }
  }
}

void NativePaintingCtxPlatformRef::SetLynxEngineActorForPlatformContextRef(
    std::shared_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor) {
  engine_actor_ = engine_actor;
  // Display-list geometry and native pointer events share layout coordinates:
  // Android uses physical pixels; iOS/Harmony use points/vp. Convert CSS px by
  // multiplying by LayoutsUnitPerPx, and ppx by dividing by
  // PhysicalPixelsPerLayoutUnit. Neither ratio alone is a cross-platform DPR.
  float layouts_unit_per_px = 1.0f;
  float physical_pixels_per_layout_unit = 1.0f;
  if (engine_actor_ != nullptr) {
    const auto &element_manager =
        engine_actor_->Impl()->GetTasm()->page_proxy()->element_manager();
    if (element_manager != nullptr) {
      const auto &config = element_manager->GetLynxEnvConfig();
      layouts_unit_per_px = config.LayoutsUnitPerPx();
      physical_pixels_per_layout_unit =
          static_cast<float>(config.PhysicalPixelsPerLayoutUnit());
    }
  }
  event_target_helper_->SetLayoutsUnitPerPx(layouts_unit_per_px);
  event_target_helper_->SetPhysicalPixelsPerLayoutUnit(
      physical_pixels_per_layout_unit);
}

void NativePaintingCtxPlatformRef::SetTapSlop(const std::string &tap_slop) {
  event_handler_->SetTapSlop(tap_slop);
}

void NativePaintingCtxPlatformRef::SetRawInputEnabled(bool enabled) {
  event_handler_->SetRawInputEnabled(enabled);
}

void NativePaintingCtxPlatformRef::SetEventScreenWidth(float screen_width) {
  event_target_helper_->SetScreenWidthForRpx(screen_width);
}

void NativePaintingCtxPlatformRef::SetPositionEventConfig(
    int observer_frame_rate) {
  if (observer_frame_rate > 0) {
    // Same cap as the platform observers: no faster than 60 checks a second.
    event_target_exposure_->SetIntervalMs(
        std::max(16, 1000 / observer_frame_rate));
  }
}

void NativePaintingCtxPlatformRef::UpdateEventInfo(bool has_touch_pseudo) {
  event_handler_->SetHasPointerPseudo(has_touch_pseudo);
}

bool NativePaintingCtxPlatformRef::DispatchPlatformInputEvent(
    int int_event_data[], float float_event_data[],
    int32_t event_target_root_id, int64_t time_stamp) {
  auto event_target_tree = EnsureEventTargetTree(event_target_root_id);
  if (event_target_tree == nullptr) {
    return false;
  }
  return event_handler_->OnInputEvent(event_target_tree, int_event_data,
                                      float_event_data, time_stamp);
}

void NativePaintingCtxPlatformRef::NotifyInputRootStateChanged(int32_t root_id,
                                                               bool attached,
                                                               bool focused) {
  BASE_STATIC_STRING_DECL(kInputPageSign, "pageSign");
  BASE_STATIC_STRING_DECL(kInputEventRoot, "eventRoot");
  BASE_STATIC_STRING_DECL(kInputFocused, "focused");
  BASE_STATIC_STRING_DECL(kInputAttached, "attached");
  if (destroyed_.load(std::memory_order_acquire) || !IsRawInputEnabled()) {
    return;
  }
  if ((!attached || !focused) && root_id == input_focused_event_root_) {
    ++input_focus_request_id_;
    const int32_t editor = input_focused_editor_sign_;
    input_focused_editor_sign_ = 0;
    input_focused_event_root_ = 0;
    if (editor) {
      InvokePlatformViewUIMethod(editor, "blur", lepus::Value(),
                                 [](int32_t, const pub::Value &) {});
    }
  }
  auto detail = lepus::Value(lepus::Dictionary::Create());
  detail.SetProperty(kInputPageSign, lepus::Value(kRootId));
  detail.SetProperty(kInputEventRoot, lepus::Value(root_id));
  if (attached) {
    detail.SetProperty(kInputFocused, lepus::Value(focused));
    // Only the main root can restore the Page's attachment state.
    if (root_id == kRootId) {
      detail.SetProperty(kInputAttached, lepus::Value(true));
    }
  }
  GetEventEmitter()->SendEvent(kRootId,
                               fml::MakeRefCounted<event::CustomEvent>(
                                   attached ? "rootfocuschanged" : "rootdetach",
                                   std::move(detail), "detail"));
}

void NativePaintingCtxPlatformRef::RequestInputFocus(
    int32_t anchor_sign, bool focused, const std::string &request_token) {
  if (destroyed_.load(std::memory_order_acquire) || !IsRawInputEnabled()) {
    return;
  }
  const auto request_id = ++input_focus_request_id_;
  const int32_t previous_root = input_focused_event_root_;
  const int32_t previous_editor = input_focused_editor_sign_;
  int32_t event_root = previous_root;
  int32_t editor_sign = 0;
  if (focused) {
    event_root = 0;
    if (EnsureEventTargetTreeForTarget(anchor_sign, false)) {
      if (auto target = event_target_helper_->GetEventTarget(anchor_sign)) {
        event_root = target->RootId();
      }
    }
    if (auto it = renderers_.find(anchor_sign); it != renderers_.end()) {
      const auto tag = it->second->GetExtendedRendererTagName();
      if (tag.IsEquals("input") || tag.IsEquals("textarea") ||
          tag.IsEquals("x-input") || tag.IsEquals("x-textarea") ||
          tag.IsEquals("x-input-ng") || tag.IsEquals("x-textarea-ng")) {
        editor_sign = anchor_sign;
      }
    }
  }
  auto complete = [weak = weak_from_this(), request_id, request_token,
                   event_root, focused, previous_root,
                   previous_editor](bool success, bool switched_root = false) {
    BASE_STATIC_STRING_DECL(kInputPageSign, "pageSign");
    BASE_STATIC_STRING_DECL(kInputRequestToken, "requestToken");
    BASE_STATIC_STRING_DECL(kInputSuccess, "success");
    BASE_STATIC_STRING_DECL(kInputFocused, "focused");
    BASE_STATIC_STRING_DECL(kInputEventRoot, "eventRoot");
    BASE_STATIC_STRING_DECL(kInputCancelled, "cancelled");
    auto self = weak.lock();
    if (!self || self->destroyed_.load(std::memory_order_acquire)) {
      return;
    }
    if (self->input_focus_request_id_ == request_id) {
      if (success) {
        if (!focused) {
          self->input_focused_editor_sign_ = 0;
          self->input_focused_event_root_ = 0;
        }
      } else {
        self->input_focused_editor_sign_ = previous_editor;
        self->input_focused_event_root_ = previous_root;
        if (switched_root) {
          // Track the old root before restoring it so the temporary host's
          // blur does not cancel the rollback.
          const bool restored_root =
              (previous_root == kRootId ||
               self->event_target_helper_->IsActiveEventRoot(previous_root)) &&
              self->RequestRootFocus(previous_root, true);
          if (self->input_focus_request_id_ == request_id) {
            if (!restored_root) {
              self->input_focused_event_root_ = 0;
              self->input_focused_editor_sign_ = 0;
              self->RequestRootFocus(event_root, false);
            } else if (previous_editor) {
              self->InvokePlatformViewUIMethod(
                  previous_editor, "focus", lepus::Value(),
                  [weak, request_id, previous_root](int32_t code,
                                                    const pub::Value &) {
                    if (auto self = weak.lock();
                        self && self->input_focus_request_id_ == request_id &&
                        code != LynxGetUIResult::SUCCESS) {
                      self->input_focused_editor_sign_ = 0;
                      if (!self->RequestRootFocus(previous_root, true) &&
                          self->input_focus_request_id_ == request_id) {
                        self->input_focused_event_root_ = 0;
                      }
                    }
                  });
            }
          }
        }
      }
    }
    const bool cancelled = self->input_focus_request_id_ != request_id;
    auto packet = lepus::Value(lepus::Dictionary::Create());
    packet.SetProperty(kInputPageSign, lepus::Value(kRootId));
    packet.SetProperty(kInputRequestToken, lepus::Value(request_token));
    packet.SetProperty(kInputSuccess, lepus::Value(success && !cancelled));
    packet.SetProperty(kInputFocused, lepus::Value(focused));
    packet.SetProperty(kInputEventRoot,
                       lepus::Value(cancelled ? 0 : event_root));
    packet.SetProperty(kInputCancelled, lepus::Value(cancelled));
    self->GetEventEmitter()->SendEvent(
        kRootId, fml::MakeRefCounted<event::CustomEvent>(
                     "focusresult", std::move(packet), "detail"));
  };
  if (!event_root) {
    complete(false);
    return;
  }
  if (focused) {
    // A native editor remains inside its Compose event root while becoming
    // the platform focus target. Root blur during this transfer is not Page
    // blur.
    input_focused_event_root_ = event_root;
    input_focused_editor_sign_ = editor_sign;
  }
  if (editor_sign) {
    const bool switched_root = previous_root != event_root;
    if (switched_root && (!RequestRootFocus(event_root, true) ||
                          input_focus_request_id_ != request_id)) {
      complete(false);
      return;
    }
    InvokePlatformViewUIMethod(editor_sign, "focus", lepus::Value(),
                               [complete = std::move(complete), switched_root](
                                   int32_t code, const pub::Value &) {
                                 complete(code == LynxGetUIResult::SUCCESS,
                                          switched_root);
                               });
  } else if (previous_editor) {
    // Retain hardware focus on the host, rather than restoring an EditText
    // descendant when the editor is cleared or a non-editor target is focused.
    const bool root_focused = RequestRootFocus(event_root, true);
    if (focused && !root_focused) {
      complete(false);
      return;
    }
    InvokePlatformViewUIMethod(
        previous_editor, "blur", lepus::Value(),
        [complete = std::move(complete)](int32_t code, const pub::Value &) {
          complete(code == LynxGetUIResult::SUCCESS);
        });
  } else {
    complete(RequestRootFocus(event_root, focused));
  }
}

void NativePaintingCtxPlatformRef::DispatchPlatformLongPress() {
  event_handler_->OnLongPress();
}

void NativePaintingCtxPlatformRef::DispatchPlatformTap() {
  DispatchPlatformTap(true);
}

void NativePaintingCtxPlatformRef::DispatchPlatformTap(bool allow_tap) {
  event_handler_->OnTap(allow_tap);
}

uint32_t NativePaintingCtxPlatformRef::HitTestAndCachePlatformEventBehavior(
    int32_t event_target_root_id, float point_x, float point_y) {
  auto event_target_tree = EnsureEventTargetTree(event_target_root_id);
  float root_point[2] = {point_x, point_y};
  return event_handler_->HitTestAndCacheEventBehavior(
      event_target_tree, root_point, event_through_config_);
}

std::array<int32_t, 2>
NativePaintingCtxPlatformRef::GetPlatformEventTargetInfo() const {
  return {event_handler_->FirstTargetSign(),
          event_handler_->FirstRendererHostSign()};
}

bool NativePaintingCtxPlatformRef::CanRespondPlatformFocus() {
  return event_handler_->CanRespondFocus();
}

void NativePaintingCtxPlatformRef::SendEvent(int32_t target_id,
                                             fml::RefPtr<event::Event> event) {
  if (engine_actor_ == nullptr) {
    return;
  }
  engine_actor_->Act([target_id, event = std::move(event)](auto &engine) {
    engine->SendEvent(target_id, event);
  });
}

void NativePaintingCtxPlatformRef::SendGlobalEvent(const std::string &name,
                                                   const lepus::Value &params) {
  if (engine_actor_ == nullptr || destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  engine_actor_->Act(
      [name, params](auto &engine) { engine->SendGlobalEvent(name, params); });
}

void NativePaintingCtxPlatformRef::UpdatePseudoStatuses(
    std::vector<event::PseudoStatusChange> changes) {
  if (engine_actor_ == nullptr || changes.empty()) {
    return;
  }
  engine_actor_->Act([changes = std::move(changes)](auto &engine) {
    engine->OnPseudoStatusesChanged(changes);
  });
}

PlatformEventEmitter *NativePaintingCtxPlatformRef::GetEventEmitter() {
  return event_emitter_.get();
}

PlatformEventTargetHelper *
NativePaintingCtxPlatformRef::GetEventTargetHelper() {
  return event_target_helper_.get();
}

std::vector<float> NativePaintingCtxPlatformRef::GetRectToLynxView(int32_t id) {
  if (destroyed_.load(std::memory_order_acquire) ||
      !EnsureEventTargetTreeForTarget(id)) {
    return {};
  }
  auto target = event_target_helper_->GetEventTarget(id);
  if (target == nullptr) {
    return {};
  }

  float rect[4] = {0.f, 0.f, target->Width(), target->Height()};
  event_target_helper_->ConvertRectFromTargetToPageRootTarget(rect, target,
                                                              rect);
  return {rect[0], rect[1], rect[2] - rect[0], rect[3] - rect[1]};
}

void NativePaintingCtxPlatformRef::UpdatePlatformEventBundle(
    int32_t id, PlatformEventBundle bundle) {
  MergeHitSlopEventProp(&bundle, GetPlatformEventBundle(id));
  const auto &names = bundle.EventNames();
  position_change_observer_.UpdateTarget(
      id, std::find(names.begin(), names.end(),
                    PlatformEventName::kPositionChange) != names.end());
  if (bundle.Empty()) {
    platform_event_bundles_.erase(id);
  } else {
    platform_event_bundles_.insert_or_assign(id, std::move(bundle));
  }
  MarkEventTargetTreeDirty(id);
}

const PlatformEventBundle *NativePaintingCtxPlatformRef::GetPlatformEventBundle(
    int32_t id) const {
  auto it = platform_event_bundles_.find(id);
  if (it == platform_event_bundles_.end()) {
    return nullptr;
  }
  return &it->second;
}

void NativePaintingCtxPlatformRef::SetEventThroughConfig(
    bool enable_event_through, bool enable_event_through_inherit_from_page) {
  event_through_config_.enable_event_through = enable_event_through;
  event_through_config_.enable_event_through_inherit_from_page =
      enable_event_through_inherit_from_page;
}

void NativePaintingCtxPlatformRef::UpdateTextEventTargetRanges(
    int32_t id, std::vector<PlatformTextEventTargetRange> ranges) {
  if (ranges.empty()) {
    if (text_event_target_ranges_.erase(id) == 0) {
      return;
    }
  } else {
    text_event_target_ranges_.insert_or_assign(id, std::move(ranges));
  }
  MarkEventTargetTreeDirty(id);
}

int32_t NativePaintingCtxPlatformRef::GetEventTargetRootIdForRenderer(
    int32_t renderer_id) {
  if (renderer_id == kRootId ||
      event_target_helper_->IsActiveEventRoot(renderer_id)) {
    return renderer_id;
  }
  auto target = event_target_helper_->GetEventTarget(renderer_id);
  if (target != nullptr) {
    return target->RootId();
  }
  return kUnknownEventTargetRootId;
}

bool NativePaintingCtxPlatformRef::IsEventTargetRootDirty(
    int32_t root_id) const {
  return dirty_event_root_ids_.count(root_id) > 0;
}

void NativePaintingCtxPlatformRef::MarkEventTargetTreeDirty(
    int32_t renderer_id) {
  const int32_t root_id = GetEventTargetRootIdForRenderer(renderer_id);
  if (root_id != kUnknownEventTargetRootId) {
    MarkEventTargetRootDirty(root_id);
    return;
  }

  MarkEventTargetRootDirty(kRootId);
  for (const auto active_root_id :
       event_target_helper_->GetActiveEventRootIds()) {
    MarkEventTargetRootDirty(active_root_id);
  }
}

void NativePaintingCtxPlatformRef::MarkEventTargetRootDirty(int32_t root_id) {
  if (root_id != kRootId && !event_target_helper_->IsActiveEventRoot(root_id)) {
    root_id = kRootId;
  }
  dirty_event_root_ids_.insert(root_id);
}

void NativePaintingCtxPlatformRef::ClearEventTargetRootDirty(int32_t root_id) {
  dirty_event_root_ids_.erase(root_id);
}

void NativePaintingCtxPlatformRef::ScheduleEnsureEventTargetTree(
    int32_t root_id) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }
  if (scheduled_event_target_tree_update_.exchange(true)) {
    return;
  }

  auto weak_this = weak_from_this();
  if (weak_this.expired() || !event_target_task_runner_) {
    scheduled_event_target_tree_update_.store(false);
    EnsureEventTargetTree(root_id);
    return;
  }

  event_target_task_runner_->PostDelayedTask(
      [weak_this, root_id]() {
        auto self = weak_this.lock();
        if (!self || self->destroyed_.load(std::memory_order_acquire)) {
          return;
        }
        self->scheduled_event_target_tree_update_.store(false);
        self->EnsureEventTargetTree(root_id);
      },
      fml::TimeDelta::FromMilliseconds(kEventTargetTreeUpdateIntervalMs));
}

fml::RefPtr<PlatformEventTarget>
NativePaintingCtxPlatformRef::EnsureEventTargetTree(
    int32_t root_id, bool refresh_scroll_offsets) {
  if (root_id != kRootId && !event_target_helper_->IsActiveEventRoot(root_id)) {
    return nullptr;
  }

  auto page_renderer = renderers_.find(kRootId);
  if (page_renderer == renderers_.end() || page_renderer->second == nullptr) {
    return nullptr;
  }

  auto requested_tree = event_target_helper_->GetEventRootTree(root_id);
  if (requested_tree == nullptr || IsEventTargetRootDirty(root_id)) {
    return ReconstructEventTargetTreeForRoot(root_id);
  }
  if (refresh_scroll_offsets) {
    event_target_helper_->RefreshScrollOffsets(requested_tree);
  }
  return requested_tree;
}

fml::RefPtr<PlatformEventTarget>
NativePaintingCtxPlatformRef::ReconstructEventTargetTreeRecursively() {
  return EnsureEventTargetTree(kRootId);
}

fml::RefPtr<PlatformEventTarget>
NativePaintingCtxPlatformRef::ReconstructEventTargetTreeForRoot(
    int32_t root_id) {
  auto renderer_it = renderers_.find(root_id);
  if (renderer_it == renderers_.end() || renderer_it->second == nullptr) {
    ClearEventTargetRootDirty(root_id);
    return nullptr;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              NATIVE_PAINTING_CONTEXT_RECONSTRUCT_EVENT_TARGET_TREE);
  event_target_exposure_->ClearExposureTargetsInEventRoot(root_id);
  auto tree = event_target_helper_->ReconstructEventTargetTreeRecursively(
      fml::static_ref_ptr_cast<PlatformRendererImpl>(renderer_it->second));
  ClearEventTargetRootDirty(root_id);
  event_target_helper_->RefreshScrollOffsets(tree);
  event_target_exposure_->InvalidateWindowRect();
  event_target_exposure_->DidRebuildExposureTargetMap();
  return tree;
}

bool NativePaintingCtxPlatformRef::EnsureEventTargetTreeForTarget(
    int32_t target_id, bool refresh_scroll_offsets) {
  if (EnsureEventTargetTree(kRootId, refresh_scroll_offsets) == nullptr) {
    return false;
  }
  auto target = event_target_helper_->GetEventTarget(target_id);
  if (target != nullptr) {
    const auto root_id = target->RootId();
    if (root_id != kRootId) {
      EnsureEventTargetTree(root_id, refresh_scroll_offsets);
    }
    target = event_target_helper_->GetEventTarget(target_id);
    if (target != nullptr &&
        event_target_helper_->GetEventRootTree(target->RootId()) != nullptr) {
      return true;
    }
  }
  for (auto root_id : event_target_helper_->GetActiveEventRootIds()) {
    EnsureEventTargetTree(root_id, refresh_scroll_offsets);
    if (event_target_helper_->GetEventTarget(target_id) != nullptr) {
      return true;
    }
  }
  return event_target_helper_->GetEventTarget(target_id) != nullptr;
}

std::vector<float>
NativePaintingCtxPlatformRef::GetTransformValueForEventTarget(
    int32_t sign, const std::vector<float> &offsets) {
  // Each inset group is ordered left, top, right, bottom.
  constexpr size_t kPadding = 0;
  constexpr size_t kBorder = 4;
  constexpr size_t kMargin = 8;
  constexpr size_t kLayout = 12;
  if (offsets.size() != 16 || destroyed_.load(std::memory_order_acquire) ||
      !EnsureEventTargetTreeForTarget(sign)) {
    return {};
  }
  auto target = event_target_helper_->GetEventTarget(sign);
  auto root = event_target_helper_->GetEventRootTree(target->RootId());
  if (root == nullptr) {
    return {};
  }

  const std::array<float, 4> border = {offsets[kLayout], offsets[kLayout + 1],
                                       target->Width() - offsets[kLayout + 2],
                                       target->Height() - offsets[kLayout + 3]};
  const std::array<float, 4> padding = {
      border[0] + offsets[kBorder], border[1] + offsets[kBorder + 1],
      border[2] - offsets[kBorder + 2], border[3] - offsets[kBorder + 3]};
  const std::array<std::array<float, 4>, 4> boxes = {{
      {padding[0] + offsets[kPadding], padding[1] + offsets[kPadding + 1],
       padding[2] - offsets[kPadding + 2], padding[3] - offsets[kPadding + 3]},
      padding,
      border,
      {border[0] - offsets[kMargin], border[1] - offsets[kMargin + 1],
       border[2] + offsets[kMargin + 2], border[3] + offsets[kMargin + 3]},
  }};
  std::vector<float> result(32);
  for (size_t i = 0; i < boxes.size(); ++i) {
    const auto &box = boxes[i];
    float *quad = result.data() + i * 8;
    // Preserve the transformed corners instead of their axis-aligned bounds.
    quad[0] = box[0];
    quad[1] = box[1];
    quad[2] = box[2];
    quad[3] = box[1];
    quad[4] = box[2];
    quad[5] = box[3];
    quad[6] = box[0];
    quad[7] = box[3];
  }

  // Use the helper's screen-coordinate semantics, reading the page root's
  // platform position once for all corners.
  float origin[2] = {0.f, 0.f};
  event_target_helper_->GetRootViewLocationOnScreen(origin);
  for (size_t i = 0; i < result.size(); i += 2) {
    float *point = result.data() + i;
    event_target_helper_->ConvertPointFromTargetToPageRootTarget(point, target,
                                                                 point);
    event_target_helper_->OffsetPoint(point, origin);
  }
  return result;
}

std::vector<int32_t>
NativePaintingCtxPlatformRef::CollectMeaningfulPaintingAreaRecords() {
  if (EnsureEventTargetTree(kRootId) == nullptr) {
    return {};
  }
  std::vector<int32_t> active_root_ids;
  for (const auto root_id : event_target_helper_->GetActiveEventRootIds()) {
    active_root_ids.push_back(root_id);
  }
  for (const auto root_id : active_root_ids) {
    EnsureEventTargetTree(root_id);
  }
  for (const auto &it : event_target_helper_->GetEventRootTrees()) {
    event_target_helper_->RefreshScrollOffsets(it.second);
  }

  std::vector<int32_t> flattened;
  const auto &event_targets = event_target_helper_->GetEventTargets();
  flattened.reserve(event_targets.size() * 6);
  for (const auto &it : event_targets) {
    const auto &target = it.second;
    if (target == nullptr) {
      continue;
    }

    auto type = target->GetPlatformRendererType();
    if (type == PlatformRendererType::kUnknown) {
      auto renderer_it = renderers_.find(target->Sign());
      if (renderer_it != renderers_.end() && renderer_it->second != nullptr) {
        auto renderer =
            fml::static_ref_ptr_cast<PlatformRendererImpl>(renderer_it->second);
        type = renderer->GetPlatformRendererType();
      }
    }
    if (type == PlatformRendererType::kUnknown) {
      continue;
    }

    float rect[4] = {0.f, 0.f, target->Width(), target->Height()};
    if (event_target_helper_->GetEventRootTree(target->RootId()) == nullptr) {
      continue;
    }
    event_target_helper_->ConvertRectFromTargetToPageRootTarget(rect, target,
                                                                rect);
    int32_t x = ToInt(rect[0]);
    int32_t y = ToInt(rect[1]);
    int32_t width = ToInt(rect[2] - rect[0]);
    int32_t height = ToInt(rect[3] - rect[1]);
    if (width <= 0 || height <= 0) {
      continue;
    }

    flattened.push_back(target->Sign());
    flattened.push_back(static_cast<int32_t>(type));
    flattened.push_back(x);
    flattened.push_back(y);
    flattened.push_back(width);
    flattened.push_back(height);
  }
  return flattened;
}

void NativePaintingCtxPlatformRef::AddPlatformEventTargetToExposure(
    const fml::RefPtr<PlatformEventTarget> &target,
    const lepus::Value &detail) {
  if (target == nullptr) {
    return;
  }
  event_target_exposure_->AddExposureTarget(target, detail);
}

void NativePaintingCtxPlatformRef::RemovePlatformEventTargetFromExposure(
    const fml::RefPtr<PlatformEventTarget> &target,
    const lepus::Value &detail) {
  if (target == nullptr) {
    return;
  }
  event_target_exposure_->RemoveExposureTarget(target, detail);
}

void NativePaintingCtxPlatformRef::SetPlatformEventRootActive(int32_t root_id,
                                                              bool active) {
  if (root_id == kRootId) {
    return;
  }
  if (active) {
    event_target_helper_->AddActiveEventRoot(root_id);
    MarkEventTargetRootDirty(root_id);
    EnsureEventTargetTree(root_id);
    RequestPositionChangeCheck();
    return;
  }

  NotifyInputRootStateChanged(root_id, false, false);
  event_target_exposure_->RemoveExposureTargetsInEventRoot(root_id);
  if (IsRawInputEnabled() && event_handler_->EventRootSign() == root_id) {
    event_handler_->ClearActivePointers();
  }
  event_target_helper_->RemoveActiveEventRoot(root_id);
  ClearEventTargetRootDirty(root_id);
  PublishPlatformEventRootOffset(root_id, std::nullopt);
}

void NativePaintingCtxPlatformRef::SetPlatformEventRootOffset(int32_t root_id,
                                                              float offset_x,
                                                              float offset_y) {
  if (root_id == kRootId) {
    return;
  }
  if (!event_target_helper_->SetEventRootOffsetToPageRoot(root_id, offset_x,
                                                          offset_y)) {
    return;
  }
  RequestPositionChangeCheck();
  PublishPlatformEventRootOffset(root_id,
                                 std::array<float, 2>{offset_x, offset_y});
}

void NativePaintingCtxPlatformRef::PublishPlatformEventRootOffset(
    int32_t root_id, std::optional<std::array<float, 2>> offset) {
  if (!engine_actor_) {
    return;
  }
  // Reuse the native root origin, but publish it on Engine before notifying
  // Compose. Element geometry queries must not read the UI event-target tree.
  engine_actor_->Act([root_id, offset](auto &engine) {
    const auto &manager = engine->GetTasm()->page_proxy()->element_manager();
    auto *root = manager->node_manager()->Get(root_id);
    if (!root || !root->IsOverlay()) {
      return;
    }
    if (offset) {
      root->UpdatePlatformRootOffset((*offset)[0], (*offset)[1]);
    } else {
      root->ClearPlatformRootOffset();
    }
    if (root->IsComposeLayout()) {
      // cspell:ignore rootgeometrychange
      engine->SendEvent(root_id,
                        fml::MakeRefCounted<event::CustomEvent>(
                            "rootgeometrychange", lepus::Value(), "detail"));
    }
  });
}

void NativePaintingCtxPlatformRef::StopExposure(const lepus::Value &options) {
  event_target_exposure_->StopExposureCheck(options);
}

void NativePaintingCtxPlatformRef::ResumeExposure() {
  event_target_exposure_->StartExposureCheck();
}

void NativePaintingCtxPlatformRef::RequestPositionChangeCheck() {
  position_change_observer_.RequestCheck();
}

void NativePaintingCtxPlatformRef::DispatchPositionChangeEvents() {
  position_change_observer_.DispatchPositionChange();
}

int NativePaintingCtxPlatformRef::GetExposureIntervalMs() const {
  return event_target_exposure_->IntervalMs();
}

void NativePaintingCtxPlatformRef::UpdateAttributes(
    int id, const fml::RefPtr<PropBundle> &attributes) {
  auto it = renderers_.find(id);
  if (it == renderers_.end()) {
    return;
  }
  it->second->UpdateAttributes(attributes);
}

void NativePaintingCtxPlatformRef::UpdateNodeReadyPatching(
    std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
    bool should_cache_external_memory_candidates) {
  (void)remove_ids;
  (void)should_cache_external_memory_candidates;
  if (ready_ids.empty()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              UI_OPERATION_QUEUE_UPDATE_NODE_READY_PATCHING);
  std::vector<int32_t> platform_ready_ids;
  platform_ready_ids.reserve(ready_ids.size());
  for (const auto id : ready_ids) {
    if (renderers_.find(id) != renderers_.end()) {
      platform_ready_ids.emplace_back(id);
    }
  }
  if (!platform_ready_ids.empty()) {
    NotifyNodeReady(platform_ready_ids);
  }
}

void NativePaintingCtxPlatformRef::InvokeUIMethod(
    int32_t id, const std::string &method, const lepus::Value &params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value &> callback) {
  // Invoke ui method on the event target.
  if (method == "boundingClientRect") {
    base::MoveOnlyClosure<void, int32_t, const lepus::Value &> cb =
        [engine_actor = engine_actor_, callback = std::move(callback)](
            int32_t code, const lepus::Value &data) mutable {
          if (engine_actor == nullptr) {
            return;
          }
          lepus::Value data_copy = data;
          engine_actor->Act(
              [callback = std::move(callback), code,
               data = std::move(data_copy)](auto &engine) mutable {
                callback(code, PubLepusValue(data));
              });
        };
    if (!EnsureEventTargetTreeForTarget(id)) {
      cb(LynxGetUIResult::UNKNOWN,
         lepus::Value("failed to ensure event target tree"));
      return;
    }
    event_target_helper_->InvokeMethod(id, method, params, std::move(cb));
  }
  // Invoke ui method on the platform renderer.
  else {
    base::MoveOnlyClosure<void, int32_t, const pub::Value &> cb =
        [engine_actor = engine_actor_, callback = std::move(callback)](
            int32_t code, const pub::Value &data) mutable {
          if (engine_actor == nullptr) {
            return;
          }
          lepus::Value data_copy =
              pub::ValueUtils::ConvertValueToLepusValue(data);
          engine_actor->Act(
              [callback = std::move(callback), code,
               data = std::move(data_copy)](auto &engine) mutable {
                callback(code, PubLepusValue(data));
              });
        };
    if (TryInvokePlatformRendererUIMethod(id, method, params, cb)) {
      return;
    }
    InvokePlatformViewUIMethod(id, method, params, std::move(cb));
  }
}

bool NativePaintingCtxPlatformRef::TryInvokePlatformRendererUIMethod(
    int32_t id, const std::string &method, const lepus::Value &params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value &> &callback) {
  auto it = renderers_.find(id);
  if (it == renderers_.end() || !it->second) {
    return false;
  }
  return it->second->InvokeUIMethod(method, params, callback);
}

void NativePaintingCtxPlatformRef::InvokePlatformViewUIMethod(
    int32_t id, const std::string &method, const lepus::Value &params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value &> callback) {
  if (callback) {
    callback(LynxGetUIResult::UNKNOWN,
             PubLepusValue(lepus::Value("method not supported: " + method)));
  }
}

void NativePaintingCtxPlatformRef::ScheduleDestroyImage(int32_t image_key) {
  if (destroyed_.load(std::memory_order_acquire)) {
    return;
  }

  auto weak_this = weak_from_this();
  if (weak_this.expired() || !event_target_task_runner_) {
    return;
  }

  fml::TaskRunner::RunNowOrPostTask(
      event_target_task_runner_, [weak_this, image_key]() {
        auto self = weak_this.lock();
        if (!self || self->destroyed_.load(std::memory_order_acquire)) {
          return;
        }
        self->DestroyImageOnPlatformThread(image_key);
      });
}

void NativePaintingCtxPlatformRef::Destroy() {
  if (destroyed_.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  renderers_.clear();
  platform_event_bundles_.clear();
  input_focused_event_root_ = 0;
  input_focused_editor_sign_ = 0;
  ++input_focus_request_id_;
  text_event_target_ranges_.clear();
  scheduled_event_target_tree_update_.store(false);
  dirty_event_root_ids_.clear();
  event_target_helper_->ClearActiveEventRoots();
  event_target_helper_->ClearEventTargets();
  if (event_target_exposure_) {
    event_target_exposure_->ClearExposureTargetMap();
  }
  position_change_observer_.Clear();
  engine_actor_.reset();
}

}  // namespace lynx::tasm

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_event_emitter.h"

#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/table.h"
#include "core/event/custom_event.h"
#include "core/event/event.h"
#include "core/event/touch_event.h"
#include "core/renderer/dom/fragment/event/platform_event_target.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

namespace lynx {
namespace tasm {

void PlatformEventEmitter::SendEvent(int32_t target_id,
                                     fml::RefPtr<event::Event> event) {
  platform_ref_->SendEvent(target_id, std::move(event));
}

bool PlatformEventEmitter::DispatchLynxEvent(
    const fml::RefPtr<PlatformEventTarget>& target, const std::string& name,
    PlatformLynxEvent::Type type, const lepus::Value& data) {
  return platform_ref_->DispatchLynxEvent({type, *target, name, data});
}

void PlatformEventEmitter::SendTouchEvent(int32_t target_id,
                                          const std::string& name,
                                          lepus::Value target_touches,
                                          bool enable_multi_touch) {
  auto touches = target_touches.Table();
  if (!enable_multi_touch) {
    if (touches->size() == 0) {
      return;
    }
    // The handler only includes the active primary pointer in this mode.
    const auto& point = touches->begin()->second.Array()->get(0);
    auto target =
        platform_ref_->GetEventTargetHelper()->GetEventTarget(target_id);
    if (target && DispatchLynxEvent(target, name,
                                    PlatformLynxEvent::Type::kTouch, point)) {
      return;
    }
    auto coordinates = point.Array();
    SendEvent(
        target_id,
        fml::MakeRefCounted<event::TouchEvent>(
            name, coordinates->get(5).Number(), coordinates->get(6).Number(),
            coordinates->get(3).Number(), coordinates->get(4).Number(),
            coordinates->get(1).Number(), coordinates->get(2).Number()));
    return;
  }

  auto* helper = platform_ref_->GetEventTargetHelper();
  std::vector<base::String> skipped_targets;
  for (const auto& [key, points] : *touches) {
    const int32_t sign = std::stoi(key.str());
    auto target = helper->GetEventTarget(sign);
    if (!target ||
        DispatchLynxEvent(target, name, PlatformLynxEvent::Type::kMultiTouch,
                          points)) {
      skipped_targets.push_back(key);
    }
  }
  for (const auto& key : skipped_targets) {
    touches->Erase(key);
  }
  // A consumed CANCEL still ends the engine's active touch sequence.
  if (touches->size() != 0 || name == EVENT_TOUCH_CANCEL) {
    platform_ref_->SendTouchEventBatch(name, std::move(target_touches));
  }
}

void PlatformEventEmitter::SendGestureEvent(
    const fml::RefPtr<PlatformEventTarget>& target,
    fml::RefPtr<event::TouchEvent> event) {
  auto point = lepus::CArray::Create();
  point->emplace_back(event->identifier());
  point->emplace_back(event->client_x());
  point->emplace_back(event->client_y());
  point->emplace_back(event->page_x());
  point->emplace_back(event->page_y());
  point->emplace_back(event->x());
  point->emplace_back(event->y());
  if (DispatchLynxEvent(target, event->type(), PlatformLynxEvent::Type::kTouch,
                        lepus::Value(std::move(point)))) {
    return;
  }
  SendEvent(target->Sign(), std::move(event));
}

void PlatformEventEmitter::SendCustomEvent(
    const fml::RefPtr<PlatformEventTarget>& target, const std::string& name,
    const lepus::Value& params) {
  if (DispatchLynxEvent(target, name, PlatformLynxEvent::Type::kCustom,
                        params)) {
    return;
  }
  SendEvent(target->Sign(),
            fml::MakeRefCounted<event::CustomEvent>(name, params, "detail"));
}

}  // namespace tasm
}  // namespace lynx

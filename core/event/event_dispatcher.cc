/*
 * Copyright (C) 1999 Lars Knoll (knoll@kde.org)
 *           (C) 1999 Antti Koivisto (koivisto@kde.org)
 *           (C) 2001 Dirk Mueller (mueller@kde.org)
 * Copyright (C) 2004, 2005, 2006, 2007, 2008, 2009, 2010, 2011 Apple Inc. All
 * rights reserved.
 * Copyright (C) 2008 Nokia Corporation and/or its subsidiary(-ies)
 * Copyright (C) 2009 Torch Mobile Inc. All rights reserved.
 * (http://www.torchmobile.com/)
 * Copyright (C) 2011 Google Inc. All rights reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public License
 * along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 */

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/event/event_dispatcher.h"

#include <utility>

#include "base/include/fml/memory/weak_ptr.h"
#include "base/trace/native/trace_event.h"
#include "core/event/event.h"
#include "core/event/event_target.h"
#include "core/event/touch_event.h"
#include "core/renderer/trace/renderer_trace_event_def.h"

namespace lynx {
namespace event {
namespace {

bool ShouldDispatchFrontendCustomEventBubbleCompatible(
    const fml::RefPtr<Event>& event) {
  return event && event->enable_frontend_custom_event_bubble_compatible() &&
         event->from_frontend() &&
         event->event_type() == Event::EventType::kCustomEvent &&
         !event->bubbles();
}

bool HasBubbleEventListener(EventTarget& target, Event& event) {
  auto* listeners = target.GetEventListenerMap()->Find(event.type());
  if (listeners == nullptr) {
    return false;
  }
  for (const auto& listener : *listeners) {
    if (!listener || listener->removed()) {
      continue;
    }
    const auto& options = listener->GetOptions();
    if (!options.IsCapture() && !options.IsGlobal()) {
      return true;
    }
  }
  return false;
}

}  // namespace

DispatchEventResult EventDispatcher::DispatchEvent(EventTarget& target,
                                                   fml::RefPtr<Event> event) {
  EventDispatcher dispatcher(target, event);
  return event->DispatchEvent(dispatcher);
}

struct EventDispatcher::TouchBatch {
  size_t remaining;
  lepus::Value detail;

  void Prepare(Event& event) {
    if (!detail.IsTable()) {
      event.PrepareForDispatch();
      if (!remaining) {
        return;
      }
      detail = std::move(event.detail());
    }
    event.detail() =
        remaining ? lepus::Value::Clone(detail) : std::move(detail);
  }
};

void EventDispatcher::DispatchTouchEventBatch(
    const std::string& name, const lepus::Value& params, int64_t timestamp,
    const std::function<EventTarget*(int)>& get_target,
    const std::function<TouchEventState*()>& get_page_state,
    const std::shared_ptr<TouchEventState>& root_state,
    const base::Vector<int>& ended_ids) {
  auto get_state = [&]() {
    return root_state ? root_state.get() : get_page_state();
  };
  fml::RefPtr<lepus::CArray> touches_before_end;
  if (name == EVENT_TOUCH_END && !ended_ids.empty()) {
    if (auto* state = get_state()) {
      touches_before_end = state->EndTouches(ended_ids);
    }
  }
  TouchBatch batch{params.Table()->size(), {}};
  for (const auto& entry : *params.Table()) {
    --batch.remaining;
    auto* target = get_target(std::stoi(entry.first.str()));
    if (!target) {
      LOGE("DispatchTouchEventBatch error: the target is null.");
      continue;
    }
    auto event = fml::MakeRefCounted<TouchEvent>(name, params, timestamp);
    event->SetEventRootState(root_state);
    event->touches_before_end_ = touches_before_end;
    EventDispatcher dispatcher(*target, event);
    dispatcher.touch_batch_ = &batch;
    event->DispatchEvent(dispatcher);
  }
  if (name == EVENT_TOUCH_CANCEL) {
    // Every target must clone its cancel parameters before contacts are
    // cleared. Reacquire page state because a listener may have destroyed the
    // page.
    if (auto* state = get_state()) {
      state->current_touches = lepus::Value(lepus::CArray::Create());
    }
  }
}

EventDispatcher::EventDispatcher(EventTarget& target, fml::RefPtr<Event> event)
    : target_(target.GetWeakTarget()), event_(std::move(event)) {
  event_->InitEventPath(*target_);
}

DispatchEventResult EventDispatcher::Dispatch() {
  if (!target_) {
    LOGE("EventDispatcher::Dispatch error: the target is null.")
    return {EventCancelType::kCanceledBeforeDispatch, false};
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, EVENT_DISPATCHER_DISPATCH,
              [this, target = target_](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("name", event_->type());
                ctx.event()->add_debug_annotations("target",
                                                   target->GetUniqueID());
              });
  LOGI("EventDispatcher::Dispatch name: " << event_->type() << " target: "
                                          << target_->GetUniqueID())
  event_->set_target(target_->GetWeakTarget());
  // Handle conflicts and parameters after initializing the target.
  if (event_->HandleEventConflictAndParam()) {
    return {EventCancelType::kCanceledByEventHandler, false};
  }
  if (touch_batch_) {
    touch_batch_->Prepare(*event_);
  } else {
    event_->PrepareForDispatch();
  }
  if (!touch_batch_ && event_->event_type() == Event::EventType::kTouchEvent &&
      event_->type() == EVENT_TOUCH_CANCEL) {
    // Standalone events have no remaining target that needs these contacts.
    if (auto* state = static_cast<TouchEvent&>(*event_).GetTouchEventState()) {
      state->current_touches = lepus::Value(lepus::CArray::Create());
    }
  }
  bool consumed = false;
  const auto& path = event_->event_path();

  // trigger global event, eg: trigger-global-event attribute or global-bind
  // event
  target_->HandleGlobalEvent(event_);

  // capture, eg: capture-bindtap
  if (event_->capture()) {
    for (auto item = path.rbegin(); item != path.rend(); ++item) {
      fml::WeakPtr<EventTarget> target = *item;
      if (!target) {
        LOGE(
            "EventDispatcher::Dispatch capture error: the target of event path "
            "is null.")
        continue;
      }
      if (event_->target() == target) {
        // target is handled by target phase.
        continue;
      }
      event_->set_event_phase(Event::PhaseType::kCapturingPhase);
      event_->set_current_target(*item);
      auto result = (*item)->DispatchEvent(event_);
      consumed |= result.consumed;
      if (result.IsCanceled()) {
        return result;
      }
    }
  }

  // at target
  bool should_dispatch_frontend_custom_event_bubble_compatible =
      ShouldDispatchFrontendCustomEventBubbleCompatible(event_) &&
      !HasBubbleEventListener(*target_, *event_);
  {
    event_->set_event_phase(Event::PhaseType::kAtTarget);
    event_->set_current_target(target_->GetWeakTarget());
    auto result = target_->DispatchEvent(event_);
    consumed |= result.consumed;
    if (result.IsCanceled()) {
      return result;
    }
  }

  if (should_dispatch_frontend_custom_event_bubble_compatible) {
    for (auto& item : path) {
      if (!item) {
        LOGE(
            "EventDispatcher::Dispatch frontend custom event bubble compat "
            "error: the target of event path is null.")
        continue;
      }
      if (event_->target() == item) {
        continue;
      }
      event_->set_event_phase(Event::PhaseType::kBubblingPhase);
      event_->set_current_target(item);
      auto result = item->DispatchEvent(event_);
      consumed |= result.consumed;
      if (result.IsCanceled()) {
        return result;
      }
      if (result.consumed) {
        break;
      }
    }
  }

  // bubble, eg: bindtap
  if (event_->bubbles()) {
    for (auto& item : path) {
      if (!item) {
        LOGE(
            "EventDispatcher::Dispatch bubble error: the target of event path "
            "is null.")
        continue;
      }
      if (event_->target() == item) {
        // target is handled by target phase.
        continue;
      }
      event_->set_event_phase(Event::PhaseType::kBubblingPhase);
      event_->set_current_target(item);
      auto result = item->DispatchEvent(event_);
      consumed |= result.consumed;
      if (result.IsCanceled()) {
        return result;
      }
    }
  }

  return {EventCancelType::kNotCanceled, consumed};
}

}  // namespace event
}  // namespace lynx

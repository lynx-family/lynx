/*
 * Copyright (C) 1999 Lars Knoll (knoll@kde.org)
 *           (C) 1999 Antti Koivisto (koivisto@kde.org)
 *           (C) 2001 Dirk Mueller (mueller@kde.org)
 * Copyright (C) 2004, 2005, 2006, 2007, 2008, 2009, 2010 Apple Inc. All rights
 * reserved.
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

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/vector.h"
#include "core/event/event_dispatch_result.h"

#ifndef CORE_EVENT_EVENT_DISPATCHER_H_
#define CORE_EVENT_EVENT_DISPATCHER_H_

namespace lynx {
namespace lepus {
class Value;
}
namespace event {

class Event;
class EventTarget;
struct TouchEventState;

class EventDispatcher {
 public:
  static DispatchEventResult DispatchEvent(EventTarget&, fml::RefPtr<Event>);
  static void DispatchTouchEventBatch(
      const std::string& name, const lepus::Value& params, int64_t timestamp,
      const std::function<EventTarget*(int)>& get_target,
      const std::function<TouchEventState*()>& get_page_state,
      const std::shared_ptr<TouchEventState>& root_state = nullptr,
      const base::Vector<int>& ended_ids = {});

  DispatchEventResult Dispatch();
  EventTarget& GetTarget() const { return *target_; }
  fml::RefPtr<Event> GetEvent() const { return event_; }

 private:
  EventDispatcher(EventTarget&, fml::RefPtr<Event>);

  fml::WeakPtr<EventTarget> target_;
  fml::RefPtr<Event> event_;
  struct TouchBatch;
  TouchBatch* touch_batch_{nullptr};
};

}  // namespace event
}  // namespace lynx

#endif  // CORE_EVENT_EVENT_DISPATCHER_H_

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_EMITTER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_EMITTER_H_

#include <string>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/value/base_value.h"

namespace lynx {

namespace event {
class Event;
class TouchEvent;
}  // namespace event

namespace tasm {

class NativePaintingCtxPlatformRef;
class PlatformEventTarget;

struct PlatformLynxEvent {
  enum class Type : int32_t { kTouch, kMultiTouch, kCustom };

  Type type;
  PlatformEventTarget& target;
  const std::string& name;
  // A touch point is [id, clientX, clientY, pageX, pageY, x, y].
  // Multi-touch data groups these points for one target.
  const lepus::Value& data;
};

class PlatformEventEmitter {
 public:
  explicit PlatformEventEmitter(NativePaintingCtxPlatformRef* platform_ref)
      : platform_ref_(platform_ref) {}

  void SendEvent(int32_t target_id, fml::RefPtr<event::Event> event);
  void SendTouchEvent(int32_t target_id, const std::string& name,
                      lepus::Value target_touches, bool enable_multi_touch);
  void SendGestureEvent(const fml::RefPtr<PlatformEventTarget>& target,
                        fml::RefPtr<event::TouchEvent> event);
  void SendCustomEvent(const fml::RefPtr<PlatformEventTarget>& target,
                       const std::string& name, const lepus::Value& params);

 private:
  bool DispatchLynxEvent(const fml::RefPtr<PlatformEventTarget>& target,
                         const std::string& name, PlatformLynxEvent::Type type,
                         const lepus::Value& data);
  // owned by NativePaintingCtxPlatformRef
  NativePaintingCtxPlatformRef* platform_ref_{nullptr};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_EMITTER_H_

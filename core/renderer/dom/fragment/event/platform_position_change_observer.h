// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_POSITION_CHANGE_OBSERVER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_POSITION_CHANGE_OBSERVER_H_

#include <array>
#include <cstdint>
#include <optional>

#include "base/include/vector.h"
#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"

namespace lynx::tasm {

class NativePaintingCtxPlatformRef;
class ObserverSampleContext;

// Sends positionchange geometry in physical pixels when the window rect
// changes. Layout and list scroll updates request a coalesced check; while
// targets exist, the root view window location is sampled at the exposure
// interval to catch host movement.
class PlatformPositionChangeObserver {
 public:
  explicit PlatformPositionChangeObserver(
      NativePaintingCtxPlatformRef* platform_ref)
      : platform_ref_(platform_ref) {}

  bool UpdateTarget(int32_t sign, bool listens);
  void Clear();
  bool HasTargets() const { return !targets_.empty(); }
  bool RootViewMoved(ObserverSampleContext& context);
  void OnHostDetached() { window_origin_lost_ = HasTargets(); }
  // Sends pending changes now, e.g. before a tap that may read the positions.
  void DispatchPositionChange(ObserverSampleContext& context);

 private:
  NativePaintingCtxPlatformRef* platform_ref_{nullptr};
  // Listener sign -> last physical-pixel window rect, absent until first
  // sample.
  base::OrderedFlatMap<int32_t, std::optional<std::array<float, 4>>> targets_;
  PlatformEventTargetHelper::RootOrigins window_origins_;
  // Set while the window location is unavailable, e.g. the host is detached.
  bool window_origin_lost_{false};
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_POSITION_CHANGE_OBSERVER_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/recorded_layer_bridge.h"

#include <mutex>
#include <utility>

struct LynxClayRecordedLayerBridge {
  std::mutex mutex;
  LynxClayRecordedLayer pending{};
};

namespace {

LynxClayRecordedLayerBridge* Create() {
  return new LynxClayRecordedLayerBridge;
}

LynxClayRecordedLayer Take(LynxClayRecordedLayerBridge* bridge) {
  std::lock_guard<std::mutex> lock(bridge->mutex);
  return std::exchange(bridge->pending, {});
}

bool Publish(LynxClayRecordedLayerBridge* bridge,
             LynxClayRecordedLayer snapshot) {
  LynxClayRecordedLayer previous;
  {
    std::lock_guard<std::mutex> lock(bridge->mutex);
    previous = std::exchange(bridge->pending, snapshot);
  }
  const bool needs_frame = previous.payload == nullptr;
  // The producer's release callback runs outside the bridge lock.
  if (previous.payload) {
    previous.release(previous.payload);
  }
  return needs_frame;
}

void Destroy(LynxClayRecordedLayerBridge* bridge) {
  auto pending = bridge->pending;
  delete bridge;
  if (pending.payload) {
    pending.release(pending.payload);
  }
}

constexpr LynxClayRecordedLayerBridgeApi kBridgeApi = {&Create, &Destroy,
                                                       &Publish, &Take};

}  // namespace

// Retain the entry point in SDK builds before a renderer consumes it.
#if !defined(_WIN32)
__attribute__((used, visibility("default")))
#endif
const LynxClayRecordedLayerBridgeApi*
LynxClayGetRecordedLayerBridgeApi(uint32_t version) {
  return version == LYNX_CLAY_RECORDED_LAYER_BRIDGE_VERSION ? &kBridgeApi
                                                            : nullptr;
}

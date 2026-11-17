// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_RECORDED_LAYER_BRIDGE_H_
#define LYNX_CLAY_RECORDED_LAYER_BRIDGE_H_

#include <stdbool.h>
#include <stdint.h>

#include "base/include/base_defines.h"

typedef struct LynxClayRecordedLayerBridge LynxClayRecordedLayerBridge;

// A complete page layer snapshot. The producer allocates the payload and
// supplies its release function, which may be called by either thread.
typedef struct LynxClayRecordedLayer {
  void* payload;
  void (*release)(void* payload);
} LynxClayRecordedLayer;

enum { LYNX_CLAY_RECORDED_LAYER_BRIDGE_VERSION = 1 };

typedef struct LynxClayRecordedLayerBridgeApi {
  // Use a separate bridge for each page binding.
  LynxClayRecordedLayerBridge* (*create)(void);
  // Destroy after the producer and consumer have detached.
  void (*destroy)(LynxClayRecordedLayerBridge* bridge);
  // Transfers ownership of a nonempty snapshot with a release callback.
  // Returns true if a frame needs to be requested. A newer snapshot replaces
  // any pending snapshot. Publishing and taking may run on different threads.
  bool (*publish)(LynxClayRecordedLayerBridge* bridge,
                  LynxClayRecordedLayer snapshot);
  // Transfers ownership of the pending snapshot to the UI thread. An empty
  // result means no snapshot was pending.
  LynxClayRecordedLayer (*take)(LynxClayRecordedLayerBridge* bridge);
} LynxClayRecordedLayerBridgeApi;

// Returns a process-lifetime table for the requested ABI, or null.
BASE_EXTERN_C const LynxClayRecordedLayerBridgeApi*
LynxClayGetRecordedLayerBridgeApi(uint32_t version);

#endif  // LYNX_CLAY_RECORDED_LAYER_BRIDGE_H_

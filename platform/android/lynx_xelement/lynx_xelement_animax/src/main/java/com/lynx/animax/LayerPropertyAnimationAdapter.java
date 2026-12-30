// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax;

import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.tasm.behavior.LynxUIMethodConstants;

/** Compatibility adapter for SDK versions without layer property animation. */
final class LayerPropertyAnimationAdapter {
  private LayerPropertyAnimationAdapter() {}

  static void setVideoLayerPlayback(
      AnimaXPlayer player, String assetId, boolean playing, Callback callback) {
    if (callback != null) {
      callback.invoke(LynxUIMethodConstants.METHOD_NOT_FOUND,
          "Independent video playback is unavailable in this AnimaX SDK.");
    }
  }

  static void animate(AnimaXPlayer player, ReadableMap params, Callback callback) {
    reportUnavailable(callback);
  }

  static void cancel(AnimaXPlayer player, Callback callback) {
    reportUnavailable(callback);
  }

  private static void reportUnavailable(Callback callback) {
    if (callback != null) {
      callback.invoke(LynxUIMethodConstants.METHOD_NOT_FOUND,
          "Layer property animation is unavailable in this AnimaX SDK.");
    }
  }
}

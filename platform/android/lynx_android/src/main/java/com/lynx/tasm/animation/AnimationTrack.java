// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.animation;

import android.animation.TimeInterpolator;
import androidx.annotation.RestrictTo;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.event.LynxCustomEvent;
import java.util.HashMap;
import java.util.Map;

/** @hide */
@RestrictTo(RestrictTo.Scope.LIBRARY)
public final class AnimationTrack {
  // EncodeAnimationTrack packs offset, outgoing timing and either
  // alpha or translateX/Y, rotateZ, scaleX/Y. Sample into reusable storage.
  private final float[] frames;
  private final int stride;
  private final TimeInterpolator[] curves;
  public final float[] value;

  public static AnimationTrack create(float[] frames, boolean transform) {
    try {
      return new AnimationTrack(frames, transform);
    } catch (IllegalArgumentException invalidPath) {
      // PathInterpolator can reject a curve after platform rounding.
      return null;
    }
  }

  private AnimationTrack(float[] frames, boolean transform) {
    this.frames = frames;
    value = new float[transform ? 5 : 1];
    stride = 5 + value.length;
    curves = new TimeInterpolator[frames.length / stride - 1];
    for (int i = 0; i < curves.length; ++i) {
      int p = i * stride + 1;
      curves[i] =
          InterpolatorFactory.forTrack(frames[p], frames[p + 1], frames[p + 2], frames[p + 3]);
    }
  }

  public void retargetFrom(float[] current) {
    System.arraycopy(current, 0, frames, 5, value.length);
  }

  public float[] startValue() {
    return java.util.Arrays.copyOfRange(frames, 5, stride);
  }

  public float[] sample(float fraction) {
    int p = 0;
    while (p + 2 * stride < frames.length && frames[p + stride] <= fraction) {
      p += stride;
    }
    float span = frames[p + stride] - frames[p];
    float t = span > 0 ? curves[p / stride].getInterpolation((fraction - frames[p]) / span) : 1f;
    for (int j = 0; j < value.length; ++j) {
      float from = frames[p + 5 + j];
      value[j] = from + (frames[p + stride + 5 + j] - from) * t;
    }
    if (value.length == 1) {
      value[0] = Math.max(0f, Math.min(1f, value[0]));
    }
    return value;
  }

  public static void sendEvent(
      LynxUI<?> ui, String event, String name, boolean transition, double elapsed) {
    if (ui.getEvents() == null || !ui.getEvents().containsKey(event)) {
      return;
    }
    Map<String, Object> params = new HashMap<>();
    params.put("new_animator", true);
    params.put("animation_type", transition ? "transition-animation" : "keyframe-animation");
    params.put("animation_name", name);
    params.put("elapsedTime", elapsed / 1000.0);
    ui.getLynxContext().getEventEmitter().sendCustomEvent(
        new LynxCustomEvent(ui.getSign(), event, params));
  }
}
/** @endhide */ // cspell:ignore endhide

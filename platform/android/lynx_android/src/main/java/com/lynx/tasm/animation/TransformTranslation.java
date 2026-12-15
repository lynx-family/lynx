// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.animation;

import android.animation.TypeEvaluator;
import android.view.View;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.utils.TransformProps;
import com.lynx.tasm.behavior.ui.utils.TransformRaw;
import java.util.List;

/** @cond */
/** Keeps the local translation until the scale for the same frame is known. */
public final class TransformTranslation implements TypeEvaluator<TransformTranslation> {
  public float x;
  public float y;
  private float mScaleX;
  private float mScaleY;
  private float mLocalX;
  private float mLocalY;
  private boolean mScaleFirst;

  public TransformTranslation() {}

  TransformTranslation(float tx, float ty, float sx, float sy, boolean scaleFirst) {
    mScaleFirst = scaleFirst;
    mScaleX = sx;
    mScaleY = sy;
    mLocalX = tx;
    mLocalY = ty;
    x = scaleFirst ? tx * sx : tx;
    y = scaleFirst ? ty * sy : ty;
  }

  public static TransformTranslation fromProps(
      LynxUI ui, List<TransformRaw> transforms, TransformProps props) {
    boolean scaleFirst = ui.getBackgroundManager().isTransformOrderEnabled()
        && TransformProps.isScaleThenTranslate(transforms);
    return new TransformTranslation(props.getTranslationX(), props.getTranslationY(),
        props.getScaleX(), props.getScaleY(), scaleFirst);
  }

  public static TransformTranslation fromView(View view, boolean scaleFirst) {
    float sx = view.getScaleX();
    float sy = view.getScaleY();
    float tx = view.getTranslationX();
    float ty = view.getTranslationY();
    if (scaleFirst && sx != 0 && sy != 0) {
      return new TransformTranslation(tx / sx, ty / sy, sx, sy, true);
    }
    return new TransformTranslation(tx, ty, sx, sy, false);
  }

  @Override
  public TransformTranslation evaluate(
      float fraction, TransformTranslation from, TransformTranslation to) {
    if (from.mScaleFirst && to.mScaleFirst) {
      x = lerp(from.mScaleX, to.mScaleX, fraction) * lerp(from.mLocalX, to.mLocalX, fraction);
      y = lerp(from.mScaleY, to.mScaleY, fraction) * lerp(from.mLocalY, to.mLocalY, fraction);
    } else {
      // At a list mismatch, interpolate the composed translations.
      x = lerp(from.x, to.x, fraction);
      y = lerp(from.y, to.y, fraction);
    }
    return this;
  }

  private static float lerp(float from, float to, float fraction) {
    return from + fraction * (to - from);
  }
}
// cspell:ignore endcond
/** @endcond */

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.animation;

import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_CUBIC_BEZIER;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_EASE_IN;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_EASE_IN_OUT;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_EASE_OUT;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_LINEAR;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_SQUARE_BEZIER;
import static com.lynx.tasm.animation.AnimationConstant.INTERCEPTOR_STEPS;

import android.util.SparseArray;
import android.view.animation.AccelerateDecelerateInterpolator;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.BaseInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.Interpolator;
import android.view.animation.LinearInterpolator;
import androidx.annotation.RestrictTo;
import androidx.core.view.animation.PathInterpolatorCompat;
import com.lynx.tasm.base.LLog;

public class InterpolatorFactory {
  private static final String TAG = "InterpolatorFactory";
  private static final SparseArray<BaseInterpolator> INTERPOLATOR =
      new SparseArray<BaseInterpolator>() {
        {
          put(INTERCEPTOR_LINEAR, new LinearInterpolator());
          put(INTERCEPTOR_EASE_IN, new AccelerateInterpolator());
          put(INTERCEPTOR_EASE_OUT, new DecelerateInterpolator());
          put(INTERCEPTOR_EASE_IN_OUT, new AccelerateDecelerateInterpolator());
        }
      };

  /** @hide */
  @RestrictTo(RestrictTo.Scope.LIBRARY) public static final int VALUE_OFFSET = 6;

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static Interpolator forTrack(float[] frames, int p) {
    int type = (int) frames[p];
    if (type == INTERCEPTOR_CUBIC_BEZIER) {
      AnimationInfo info = new AnimationInfo();
      info.setTimingFunction(type, frames[p + 1], frames[p + 2], frames[p + 3], frames[p + 4], 0);
      return getInterpolator(info);
    }
    if (type == INTERCEPTOR_STEPS) {
      // Core orders jump-both before jump-none and samples the right limit at the end.
      int pos = (int) frames[p + 1];
      int jump = pos == 3 ? LynxAnimationStepsJumpBoth
          : pos == 4      ? LynxAnimationStepsJumpNone
                          : pos;
      StepsInterpolation steps = new StepsInterpolation((int) frames[p + 2], jump);
      return input -> input >= 1f ? 1f : steps.getInterpolation(input);
    }
    return INTERPOLATOR.get(INTERCEPTOR_LINEAR);
  }
  /** @endhide */ // cspell:ignore endhide

  public static Interpolator getInterpolator(AnimationInfo ai) {
    int timingType = ai.getTimingType();
    switch (timingType) {
      case INTERCEPTOR_LINEAR:
      case INTERCEPTOR_EASE_IN:
      case INTERCEPTOR_EASE_OUT:
      case INTERCEPTOR_EASE_IN_OUT:
        return INTERPOLATOR.get(timingType);
      case INTERCEPTOR_SQUARE_BEZIER:
        if (!isValidBezierControlX(ai.getX1())) {
          LLog.w(
              TAG, "Invalid square-bezier control point x=" + ai.getX1() + ", fallback to linear.");
          return INTERPOLATOR.get(INTERCEPTOR_LINEAR);
        }
        return PathInterpolatorCompat.create(ai.getX1(), ai.getY1());
      case INTERCEPTOR_CUBIC_BEZIER:
        if (!isValidBezierControlX(ai.getX1()) || !isValidBezierControlX(ai.getX2())) {
          LLog.w(TAG,
              "Invalid cubic-bezier control points x1=" + ai.getX1() + ", x2=" + ai.getX2()
                  + ", fallback to linear.");
          return INTERPOLATOR.get(INTERCEPTOR_LINEAR);
        }
        return PathInterpolatorCompat.create(ai.getX1(), ai.getY1(), ai.getX2(), ai.getY2());
      case INTERCEPTOR_STEPS:
        return new StepsInterpolation(ai.getCount(), ai.getStepsType());
      default:
        LLog.DTHROW(
            new RuntimeException("layout animation don't support interpolator:" + timingType));
        return INTERPOLATOR.get(INTERCEPTOR_LINEAR);
    }
  }

  private static final int LynxAnimationStepsJumpStart = 1;
  private static final int LynxAnimationStepsJumpEnd = 2;
  private static final int LynxAnimationStepsJumpNone = 3;
  private static final int LynxAnimationStepsJumpBoth = 4;
  private static class StepsInterpolation implements Interpolator {
    private int mCount;
    private int mJump;

    StepsInterpolation(int count, int jump) {
      mCount = count;
      mJump = jump;
    }

    @Override
    public float getInterpolation(float input) {
      int state;
      switch (mJump) {
        case LynxAnimationStepsJumpStart:
          state = (int) (input * mCount) + 1;
          if (state > mCount)
            state = mCount;
          return ((float) state) / mCount;
        case LynxAnimationStepsJumpEnd:
          state = (int) (input * mCount);
          if (state == mCount)
            state -= 1;
          return ((float) state) / mCount;
        case LynxAnimationStepsJumpBoth:
          state = (int) (input * mCount) + 1;
          if (state > mCount)
            state = mCount;
          return ((float) state) / (mCount + 1);
        case LynxAnimationStepsJumpNone:
          state = (int) (input * mCount);
          if (state == mCount)
            state -= 1;
          return ((float) state) / (mCount - 1);
        default:
          return 0;
      }
    }
  }

  private static boolean isValidBezierControlX(float value) {
    return !Float.isNaN(value) && !Float.isInfinite(value) && value >= 0.0f && value <= 1.0f;
  }
}

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.utils;

import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Z;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_3d;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_Y;

import android.animation.TypeEvaluator;
import android.graphics.Matrix;
import java.util.List;

/** @cond */
/** Ordered operands for keyframes, with a reusable affine result for the current sample. */
public final class Transform2D {
  private static class Op {
    int type;
    float x, y;
  }
  private Op[] mOps;
  float tx, ty, rotation, scaleX, scaleY, skewX;
  private Transform2D() {}

  public static Transform2D read(List<TransformRaw> raw, int width, int height) {
    Transform2D frame = new Transform2D();
    frame.mOps = new Op[raw == null ? 0 : raw.size()];
    for (int i = 0; i < frame.mOps.length; ++i) {
      TransformRaw value = raw.get(i);
      int type = value.getTransformType();
      Op op = frame.mOps[i] = new Op();
      switch (type) {
        case TRANSFORM_TRANSLATE:
        case TRANSFORM_TRANSLATE_3d:
        case TRANSFORM_TRANSLATE_X:
        case TRANSFORM_TRANSLATE_Y:
          if (type == TRANSFORM_TRANSLATE_3d && !value.getPlatformLengthP2().isZero())
            return null;
          op.type = TRANSFORM_TRANSLATE;
          if (type != TRANSFORM_TRANSLATE_Y)
            op.x = TransformProps.resolveLength(value, 0, width);
          if (type != TRANSFORM_TRANSLATE_X)
            op.y =
                TransformProps.resolveLength(value, type == TRANSFORM_TRANSLATE_Y ? 0 : 1, height);
          break;
        case TRANSFORM_SCALE:
        case TRANSFORM_SCALE_X:
        case TRANSFORM_SCALE_Y:
          op.type = TRANSFORM_SCALE;
          op.x = type == TRANSFORM_SCALE_Y ? 1 : value.getP0();
          op.y = type == TRANSFORM_SCALE_X ? 1
              : type == TRANSFORM_SCALE_Y  ? value.getP0()
                                           : value.getP1();
          break;
        case TRANSFORM_ROTATE:
        case TRANSFORM_ROTATE_Z:
          op.type = TRANSFORM_ROTATE;
          op.x = value.getP0();
          break;
        default:
          return null;
      }
    }
    return frame;
  }

  // Reuse Android's matrix operations and scratch space for the entire animation.
  public static final class Evaluator implements TypeEvaluator<Transform2D> {
    private final Matrix mMatrix = new Matrix();
    private final float[] mValues = new float[9];
    private final Transform2D mResult = new Transform2D();
    private Transform2D mFrom, mTo, mLeft, mRight;
    private int mPrefix;

    private static float mix(float x, float y, float p) {
      return x + (y - x) * p;
    }

    private void compose(Op[] from, Op[] to, int start, int end, float progress) {
      mMatrix.reset();
      for (int i = start; i < end; i++) {
        Op left = i < from.length ? from[i] : null;
        Op right = i < to.length ? to[i] : null;
        int type = left == null ? right.type : left.type;
        float neutral = type == TRANSFORM_SCALE ? 1 : 0;
        float x = mix(left == null ? neutral : left.x, right == null ? neutral : right.x, progress);
        float y = mix(left == null ? neutral : left.y, right == null ? neutral : right.y, progress);
        if (type == TRANSFORM_TRANSLATE)
          mMatrix.preTranslate(x, y);
        else if (type == TRANSFORM_SCALE)
          mMatrix.preScale(x, y);
        else
          mMatrix.preRotate(x);
      }
    }

    // View applies rotation and scale outside the local Canvas shear.
    private Transform2D decompose(Transform2D out) {
      mMatrix.getValues(mValues);
      double a = mValues[0], c = mValues[1], b = mValues[3], d = mValues[4];
      double det = a * d - b * c;
      double sx = Math.hypot(a, b) * (det < 0 && a < d ? -1 : 1);
      out.tx = mValues[2];
      out.ty = mValues[5];
      out.scaleX = (float) sx;
      out.scaleY = (float) (sx == 0 ? Math.hypot(c, d) : det / sx);
      out.rotation = (float) Math.toDegrees(sx == 0 ? Math.atan2(-c, d)
              : sx < 0                              ? Math.atan2(-b, -a)
                                                    : Math.atan2(b, a));
      out.skewX = sx == 0 ? 0 : (float) ((a * c + b * d) / (sx * sx));
      if (Math.abs(out.skewX) < 1e-6)
        out.skewX = 0;
      return out;
    }

    private Transform2D suffix(Transform2D frame) {
      if (frame.mOps == null)
        return frame; // Interrupted transition.
      compose(frame.mOps, frame.mOps, mPrefix, frame.mOps.length, 0);
      return decompose(new Transform2D());
    }

    @Override
    public Transform2D evaluate(float p, Transform2D from, Transform2D to) {
      Op[] left = from.mOps, right = to.mOps;
      if (from != mFrom || to != mTo) {
        mFrom = from;
        mTo = to;
        mPrefix = 0;
        int common = left == null ? 0 : Math.min(left.length, right.length);
        while (mPrefix < common && left[mPrefix].type == right[mPrefix].type) ++mPrefix;
        if (left != null && mPrefix == common) {
          mPrefix = Math.max(left.length, right.length);
          mLeft = mRight = null;
        } else {
          mLeft = suffix(from);
          mRight = suffix(to);
        }
      }
      compose(left, right, 0, mPrefix, p);
      if (mLeft != null) {
        if (mLeft.scaleX == 0 || mLeft.scaleY == 0 || mRight.scaleX == 0 || mRight.scaleY == 0) {
          Transform2D endpoint = p < .5f ? from : to;
          if (endpoint.mOps == null)
            return endpoint;
          compose(endpoint.mOps, endpoint.mOps, 0, endpoint.mOps.length, 0);
          return decompose(mResult);
        }
        mMatrix.preTranslate(mix(mLeft.tx, mRight.tx, p), mix(mLeft.ty, mRight.ty, p));
        mMatrix.preRotate(
            mLeft.rotation + (float) Math.IEEEremainder(mRight.rotation - mLeft.rotation, 360) * p);
        mMatrix.preSkew(mix(mLeft.skewX * mLeft.scaleX / mLeft.scaleY,
                            mRight.skewX * mRight.scaleX / mRight.scaleY, p),
            0);
        mMatrix.preScale(mix(mLeft.scaleX, mRight.scaleX, p), mix(mLeft.scaleY, mRight.scaleY, p));
      }
      return decompose(mResult);
    }
  }
}
// cspell:ignore endcond
/** @endcond */

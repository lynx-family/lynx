// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.utils;

import static com.lynx.tasm.animation.InterpolatorFactory.VALUE_OFFSET;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_MATRIX;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_MATRIX_3d;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Z;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SKEW;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SKEW_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SKEW_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_3d;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_Z;

import android.graphics.Matrix;
import android.renderscript.Matrix4f;
import androidx.annotation.RestrictTo;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.utils.FloatUtils;
import com.lynx.tasm.utils.MatrixMathUtils;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public class TransformProps {
  //  Dynamic transformStr;
  private float mTransformOriginX;
  private float mTransformOriginY;
  private LinkedHashMap<String, Float> mTransformPropsMap = new LinkedHashMap<>();

  public TransformProps() {
    reset();
  }

  private void setMatrixDecompositionContext(
      MatrixMathUtils.MatrixDecompositionContext matrixContext) {
    setTranslationX(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getTranslationX()));
    setTranslationY(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getTranslationY()));
    setTranslationZ(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getTranslationZ()));
    setRotation(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getRotation()));
    setRotationX(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getRotationX()));
    setRotationY(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getRotationY()));
    setScaleX(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getScaleX()));
    setScaleY(FloatUtils.sanitizeFloatPropertyValue((float) matrixContext.getScaleY()));
  }

  public void reset() {
    mTransformPropsMap.clear();
  }

  public float getTranslationX() {
    Float value = mTransformPropsMap.get(PropsConstants.TRANSLATE_X);
    return value != null ? value : 0;
  }

  public void setTranslationX(float translationX) {
    mTransformPropsMap.put(PropsConstants.TRANSLATE_X, translationX);
  }

  public float getTranslationY() {
    Float value = mTransformPropsMap.get(PropsConstants.TRANSLATE_Y);
    return value != null ? value : 0;
  }

  public void setTranslationY(float translationY) {
    mTransformPropsMap.put(PropsConstants.TRANSLATE_Y, translationY);
  }

  public void setTranslationZ(float translationZ) {
    mTransformPropsMap.put(PropsConstants.TRANSLATE_Z, translationZ);
  }

  public float getTranslationZ() {
    Float value = mTransformPropsMap.get(PropsConstants.TRANSLATE_Z);
    return value != null ? value : 0;
  }

  public float getRotation() {
    Float value = mTransformPropsMap.get(PropsConstants.ROTATE);
    return value != null ? value : 0;
  }

  public void setRotation(float rotation) {
    mTransformPropsMap.put(PropsConstants.ROTATE, rotation);
  }

  public float getRotationX() {
    Float value = mTransformPropsMap.get(PropsConstants.ROTATE_X);
    return value != null ? value : 0;
  }

  public void setRotationX(float rotationX) {
    mTransformPropsMap.put(PropsConstants.ROTATE_X, rotationX);
  }

  public float getRotationY() {
    Float value = mTransformPropsMap.get(PropsConstants.ROTATE_Y);
    return value != null ? value : 0;
  }

  public void setRotationY(float rotationY) {
    mTransformPropsMap.put(PropsConstants.ROTATE_Y, rotationY);
  }

  public float getScaleX() {
    Float value = mTransformPropsMap.get(PropsConstants.SCALE_X);
    return value != null ? value : 1;
  }

  public void setScaleX(float scaleX) {
    mTransformPropsMap.put(PropsConstants.SCALE_X, scaleX);
  }

  public float getScaleY() {
    Float value = mTransformPropsMap.get(PropsConstants.SCALE_Y);
    return value != null ? value : 1;
  }

  public void setScaleY(float scaleY) {
    mTransformPropsMap.put(PropsConstants.SCALE_Y, scaleY);
  }

  public float getSkewX() {
    Float value = mTransformPropsMap.get(PropsConstants.SKEW_X);
    return value != null ? value : 0;
  }

  public void setSkewX(float radians) {
    mTransformPropsMap.put(PropsConstants.SKEW_X, (float) Math.tan(radians));
  }

  public float getSkewY() {
    Float value = mTransformPropsMap.get(PropsConstants.SKEW_Y);
    return value != null ? value : 0;
  }

  public void setSkewY(float radians) {
    mTransformPropsMap.put(PropsConstants.SKEW_Y, (float) Math.tan(radians));
  }

  // TODO: This function is only used in flattenUI. FlattenUI's transform must be empty, these codes
  // can be deleted.
  public Matrix getTransformMatrix(float px, float py, Matrix mMatrix) {
    Matrix transformMatrix = mMatrix;
    for (Map.Entry<String, Float> entry : mTransformPropsMap.entrySet()) {
      String name = entry.getKey();
      float value = entry.getValue();

      switch (name) {
        case PropsConstants.TRANSLATE_X:
          transformMatrix.preTranslate(value, 0);
          break;
        case PropsConstants.TRANSLATE_Y:
          transformMatrix.preTranslate(0, value);
          break;
        case PropsConstants.SCALE_X:
          transformMatrix.preScale(value, 1, px, py);
          break;
        case PropsConstants.SCALE_Y:
          transformMatrix.preScale(1, value, px, py);
          break;
        case PropsConstants.ROTATE:
          transformMatrix.preRotate(value, px, py);
          break;
        default:
          break;
      }
    }

    return transformMatrix;
  }

  public float getTransformOriginX() {
    return mTransformOriginX;
  }

  public void setTransformOriginX(float transformOriginX) {
    this.mTransformOriginX = transformOriginX;
  }

  public float getTransformOriginY() {
    return mTransformOriginY;
  }

  public void setTransformOriginY(float transformOriginY) {
    this.mTransformOriginY = transformOriginY;
  }
  float GetRawLengthValue(TransformRaw transform, int index, float parentSize) {
    float result = 0;
    if (index == 0) {
      result = transform.getPlatformLengthP0().getValue(parentSize);
      if (transform.isP0Percent()) {
        result = Math.round(result);
      }
    } else if (index == 1) {
      result = transform.getPlatformLengthP1().getValue(parentSize);
      if (transform.isP1Percent()) {
        result = Math.round(result);
      }
    } else if (index == 2) {
      result = transform.getPlatformLengthP2().getValue(parentSize);
      if (transform.isP2Percent()) {
        result = Math.round(result);
      }
    }
    return result;
  }

  // View components in the same order as the routed keyframe lists.
  static final int TX = 0, TY = 1, RX = 2, RY = 3, RZ = 4, SX = 5, SY = 6, PERCENT_X = 7,
                   PERCENT_Y = 8, TZ = 9;

  private static boolean canRotateAfterScale(int axis, float sx, float sy) {
    return axis == RZ ? sx == sy : sx == 1 && sy == 1;
  }

  /** @hide */
  @RestrictTo(RestrictTo.Scope.LIBRARY) public static final int TRANSFORM_SIZE = TZ + 1;

  // Read one property frame at a time. The caller reuses the output buffer.
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static int readAnimationFrame(float[] raw, int pos, float[] out) {
    if (raw.length - pos <= VALUE_OFFSET) {
      throw new IllegalArgumentException("Incomplete animation frame");
    }
    int start = pos + VALUE_OFFSET + 1;
    if (out.length == 1) {
      out[0] = raw[start - 1];
      return start;
    }
    int length = (int) raw[start - 1];
    if (length < 0 || length > raw.length - start) {
      throw new IllegalArgumentException("Invalid transform length");
    }
    java.util.Arrays.fill(out, 0);
    readTransform(raw, start, start + length, out);
    return start + length;
  }

  private static boolean isMatrix(int type) {
    return type == TRANSFORM_MATRIX || type == TRANSFORM_MATRIX_3d;
  }

  private static int rotationAxis(int type) {
    return type == TRANSFORM_ROTATE_X ? RX : type == TRANSFORM_ROTATE_Y ? RY : RZ;
  }

  private static void readTransform(float[] raw, int start, int end, float[] out) {
    // Core only routes standalone matrices and operations representable by View tracks.
    // Keep explicit angles and percentages intact until the View is updated.
    if (start < end && isMatrix((int) raw[start])) {
      if (end - start != 17) {
        throw new IllegalArgumentException("Invalid matrix record");
      }
      Matrix4f matrix = new Matrix4f();
      System.arraycopy(raw, start + 1, matrix.getArray(), 0, 16);
      TransformProps props = new TransformProps();
      matrix4fToTransformProps(matrix, props);
      out[TX] = props.getTranslationX();
      out[TY] = props.getTranslationY();
      out[TZ] = props.getTranslationZ();
      out[RX] = props.getRotationX();
      out[RY] = props.getRotationY();
      out[RZ] = props.getRotation();
      out[SX] = props.getScaleX();
      out[SY] = props.getScaleY();
      return;
    }
    if ((end - start) % 7 != 0) {
      throw new IllegalArgumentException("Invalid transform record");
    }
    out[SX] = out[SY] = 1f;
    for (int i = start; i < end; i += 7) {
      int type = (int) raw[i];
      if (type == TRANSFORM_TRANSLATE) {
        int x = raw[i + 2] == StyleConstants.PLATFORM_LENGTH_UNIT_PERCENT ? PERCENT_X : TX;
        int y = raw[i + 4] == StyleConstants.PLATFORM_LENGTH_UNIT_PERCENT ? PERCENT_Y : TY;
        out[x] += out[SX] * raw[i + 1];
        out[y] += out[SY] * raw[i + 3];
        out[TZ] += raw[i + 5];
      } else if (type == TRANSFORM_SCALE) {
        out[SX] *= raw[i + 1];
        out[SY] *= raw[i + 3];
      } else if (type == TRANSFORM_ROTATE_X || type == TRANSFORM_ROTATE_Y
          || type == TRANSFORM_ROTATE_Z) {
        out[rotationAxis(type)] += raw[i + 1];
      } else {
        throw new IllegalArgumentException("Unsupported transform record");
      }
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static float[] animationSnapshot(float[] records, float[] value, int width, int height) {
    // Retain typed angles and relative lengths when the target can express
    // the displayed components. A retarget can leave other axes in flight.
    if (records.length > 0 && !isMatrix((int) records[0])) {
      float[] result = records.clone();
      int translations = 0;
      boolean scaled = false;
      int rotations = 0;
      for (int i = 0; i < result.length; i += 7) {
        int type = (int) result[i];
        if (type == TRANSFORM_TRANSLATE && !scaled && rotations == 0) {
          boolean more = i + 7 < result.length && result[i + 7] == TRANSFORM_TRANSLATE;
          for (int axis = 0; axis < 2; ++axis) {
            float px = value[TX + axis], pct = value[PERCENT_X + axis];
            int p = i + 1 + 2 * axis;
            boolean single = translations == 0 && !more;
            boolean relative = translations == 1 || (single && px == 0 && pct != 0);
            if (single && !relative) {
              px += pct * (axis == 0 ? width : height);
            }
            result[p] = relative ? pct : translations == 0 ? px : 0;
            result[p + 1] = relative ? StyleConstants.PLATFORM_LENGTH_UNIT_PERCENT
                                     : StyleConstants.PLATFORM_LENGTH_UNIT_NUMBER;
          }
          result[i + 5] = translations++ == 0 ? value[TZ] : 0;
        } else if (type == TRANSFORM_SCALE) {
          result[i + 1] = scaled ? 1 : value[SX];
          result[i + 3] = scaled ? 1 : value[SY];
          scaled = true;
        } else if (type != TRANSFORM_TRANSLATE) {
          int axis = rotationAxis(type);
          // A retarget can leave a different scale in flight. Preserve full
          // turns only when the sampled scale still commutes with the rotation.
          if (scaled && !canRotateAfterScale(axis, value[SX], value[SY])) {
            return matrixSnapshot(value, width, height);
          }
          int bit = 1 << axis;
          result[i + 1] = (rotations & bit) == 0 ? value[axis] : 0;
          rotations |= bit;
        } else {
          return matrixSnapshot(value, width, height);
        }
      }
      if ((translations != 0
              || (value[TX] == 0 && value[TY] == 0 && value[TZ] == 0 && value[PERCENT_X] == 0
                  && value[PERCENT_Y] == 0))
          && (scaled || (value[SX] == 1 && value[SY] == 1))
          && ((rotations & (1 << RX)) != 0 || value[RX] == 0)
          && ((rotations & (1 << RY)) != 0 || value[RY] == 0)
          && ((rotations & (1 << RZ)) != 0 || value[RZ] == 0)) {
        return result;
      }
    }
    return matrixSnapshot(value, width, height);
  }

  private static float[] matrixSnapshot(float[] value, int width, int height) {
    TransformProps props = new TransformProps();
    props.setTranslationX(value[TX] + value[PERCENT_X] * width);
    props.setTranslationY(value[TY] + value[PERCENT_Y] * height);
    props.setTranslationZ(value[TZ]);
    props.setRotationX(value[RX]);
    props.setRotationY(value[RY]);
    props.setRotation(value[RZ]);
    props.setScaleX(value[SX]);
    props.setScaleY(value[SY]);
    Matrix4f matrix = props.transformPropsToMatrix4f();
    // MatrixMathUtils flips all three scales for a reflection.
    if (value[SX] < 0 && value[SY] < 0) {
      matrix.scale(1, 1, -1);
    }
    // An axis omitted by the new target can still be in flight. Keep XYZ
    // angles after the matrix so Core can recover full turns during handoff.
    float[] result = new float[20];
    result[0] = TRANSFORM_MATRIX_3d;
    System.arraycopy(matrix.getArray(), 0, result, 1, 16);
    System.arraycopy(value, RX, result, 17, 3);
    return result;
  }
  /** @endhide */

  public static TransformProps processTransform(List<TransformRaw> transforms, float rootFontSize,
      float curFontSize, int rootWidth, int rootHeight, int width, int height) {
    TransformProps transformProps = new TransformProps();
    if (transforms == null || transforms.isEmpty()) {
      return transformProps;
    }
    for (TransformRaw transform : transforms) {
      switch (transform.getTransformType()) {
        case TRANSFORM_TRANSLATE:
        case TRANSFORM_TRANSLATE_3d:
          transformProps.setTranslationX(
              transformProps.GetRawLengthValue(transform, 0, (float) width));
          transformProps.setTranslationY(
              transformProps.GetRawLengthValue(transform, 1, (float) height));
          transformProps.setTranslationZ(transformProps.GetRawLengthValue(transform, 2, 0));
          break;
        case TRANSFORM_TRANSLATE_X:
          transformProps.setTranslationX(
              transformProps.GetRawLengthValue(transform, 0, (float) width));
          break;
        case TRANSFORM_TRANSLATE_Y:
          transformProps.setTranslationY(
              transformProps.GetRawLengthValue(transform, 0, (float) height));
          break;
        case TRANSFORM_TRANSLATE_Z:
          transformProps.setTranslationZ(transformProps.GetRawLengthValue(transform, 0, 0));
          break;
        case TRANSFORM_ROTATE:
        case TRANSFORM_ROTATE_Z:
          transformProps.setRotation(transform.getP0());
          break;
        case TRANSFORM_ROTATE_X:
          transformProps.setRotationX(transform.getP0());
          break;
        case TRANSFORM_ROTATE_Y:
          transformProps.setRotationY(transform.getP0());
          break;
        case TRANSFORM_SCALE:
          transformProps.setScaleX(transform.getP0());
          transformProps.setScaleY(transform.getP1());
          break;
        case TRANSFORM_SCALE_X:
          transformProps.setScaleX(transform.getP0());
          break;
        case TRANSFORM_SCALE_Y:
          transformProps.setScaleY(transform.getP0());
          break;
        case TRANSFORM_SKEW:
          transformProps.setSkewX((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          transformProps.setSkewY((float) MatrixMathUtils.degreesToRadians(transform.getP1()));
          break;
        case TRANSFORM_SKEW_X:
          transformProps.setSkewX((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          break;
        case TRANSFORM_SKEW_Y:
          transformProps.setSkewY((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          break;
        case TRANSFORM_MATRIX:
        case TRANSFORM_MATRIX_3d:
          Matrix4f transformMatrix3D = new Matrix4f(transform.getTransformRawData());
          MatrixMathUtils.MatrixDecompositionContext matrixDecompositionContext =
              new MatrixMathUtils.MatrixDecompositionContext();
          matrixDecompositionContext.reset();
          MatrixMathUtils.decomposeMatrix(
              TransformProps.convertFloatsToDoubles(transformMatrix3D.getArray()),
              matrixDecompositionContext);
          transformProps.setMatrixDecompositionContext(matrixDecompositionContext);
          break;
        default:
          LLog.DTHROW();
          return null;
      }
    }
    return transformProps;
  }

  public static TransformProps processTransformInOrder(List<TransformRaw> transforms,
      float rootFontSize, float curFontSize, int rootWidth, int rootHeight, int width, int height) {
    TransformProps transformProps = new TransformProps();
    if (transforms == null || transforms.isEmpty()) {
      return transformProps;
    }
    Matrix4f transformMatrix3D = new Matrix4f();
    for (TransformRaw transform : transforms) {
      switch (transform.getTransformType()) {
        case TRANSFORM_TRANSLATE:
        case TRANSFORM_TRANSLATE_3d: {
          float transX = transformProps.GetRawLengthValue(transform, 0, (float) width);
          float transY = transformProps.GetRawLengthValue(transform, 1, (float) height);
          float transZ = transformProps.GetRawLengthValue(transform, 2, 0);
          transformMatrix3D.translate(transX, transY, transZ);
          break;
        }
        case TRANSFORM_TRANSLATE_X: {
          float transX = transformProps.GetRawLengthValue(transform, 0, (float) width);
          transformMatrix3D.translate(transX, 0, 0);
          break;
        }
        case TRANSFORM_TRANSLATE_Y: {
          float transY = transformProps.GetRawLengthValue(transform, 0, (float) height);
          transformMatrix3D.translate(0, transY, 0);
          break;
        }
        case TRANSFORM_TRANSLATE_Z: {
          float transZ = transformProps.GetRawLengthValue(transform, 0, 0);
          transformMatrix3D.translate(0, 0, transZ);
          break;
        }
        case TRANSFORM_ROTATE:
        case TRANSFORM_ROTATE_Z: {
          transformMatrix3D.rotate(transform.getP0(), 0, 0, 1);
          break;
        }
        case TRANSFORM_ROTATE_X: {
          transformMatrix3D.rotate(transform.getP0(), 1, 0, 0);
          break;
        }
        case TRANSFORM_ROTATE_Y: {
          transformMatrix3D.rotate(transform.getP0(), 0, 1, 0);
          break;
        }
        case TRANSFORM_SCALE: {
          transformMatrix3D.scale(transform.getP0(), transform.getP1(), 1);
          break;
        }
        case TRANSFORM_SCALE_X: {
          transformMatrix3D.scale(transform.getP0(), 1, 1);
          break;
        }
        case TRANSFORM_SCALE_Y: {
          transformMatrix3D.scale(1, transform.getP0(), 1);
          break;
        }
        // TODO(renzhongyue): Support animation for skew.
        case TRANSFORM_SKEW: {
          transformProps.setSkewX((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          transformProps.setSkewY((float) MatrixMathUtils.degreesToRadians(transform.getP1()));
          break;
        }
        case TRANSFORM_SKEW_X: {
          transformProps.setSkewX((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          break;
        }
        case TRANSFORM_SKEW_Y: {
          transformProps.setSkewY((float) MatrixMathUtils.degreesToRadians(transform.getP0()));
          break;
        }
        case TRANSFORM_MATRIX:
        case TRANSFORM_MATRIX_3d: {
          transformMatrix3D.multiply(new Matrix4f(transform.getTransformRawData()));
          break;
        }
        default:
          LLog.DTHROW();
          return null;
      }
    }
    MatrixMathUtils.MatrixDecompositionContext matrixDecompositionContext =
        new MatrixMathUtils.MatrixDecompositionContext();
    matrixDecompositionContext.reset();
    MatrixMathUtils.decomposeMatrix(
        TransformProps.convertFloatsToDoubles(transformMatrix3D.getArray()),
        matrixDecompositionContext);
    transformProps.setMatrixDecompositionContext(matrixDecompositionContext);
    return transformProps;
  }

  public float toFinalValue(TransformRaw tr, float anchor) {
    if (tr.isP0Percent()) {
      return tr.getP0() * anchor;
    } else {
      return tr.getP0();
    }
  }

  public static TransformProps processTransformOrigin(
      TransformOrigin transformOrigin, float width, float height) {
    TransformProps transformOriginProps = new TransformProps();

    transformOriginProps.setTransformOriginX(width * 0.5f);
    transformOriginProps.setTransformOriginY(height * 0.5f);
    if (transformOrigin == null || transformOrigin == TransformOrigin.TRANSFORM_ORIGIN_DEFAULT) {
      return transformOriginProps;
    }

    if (transformOrigin.isP0Valid()) {
      float originTempX = transformOrigin.getP0();
      if (transformOrigin.isP0Percent()) {
        originTempX = width * originTempX;
      }
      transformOriginProps.setTransformOriginX(originTempX);
    }
    if (transformOrigin.isP1Valid()) {
      float originTempY = transformOrigin.getP1();
      if (transformOrigin.isP1Percent()) {
        originTempY = height * originTempY;
      }
      transformOriginProps.setTransformOriginY(originTempY);
    }
    return transformOriginProps;
  }

  public static double[] convertFloatsToDoubles(float[] input) {
    if (input == null) {
      return null;
    }
    double[] output = new double[input.length];
    for (int i = 0; i < input.length; i++) {
      output[i] = input[i];
    }
    return output;
  }

  /**
   * @brief Convert the TransformProps instance to a Matrix4f matrix.
   * @return The transformed Matrix4f matrix.
   */
  public Matrix4f transformPropsToMatrix4f() {
    Matrix4f matrix = new Matrix4f();

    // Apply translation transform
    matrix.translate(getTranslationX(), getTranslationY(), getTranslationZ());

    // Apply rotation transform
    matrix.rotate(getRotationX(), 1, 0, 0);
    matrix.rotate(getRotationY(), 0, 1, 0);
    matrix.rotate(getRotation(), 0, 0, 1);

    // Apply scale transform
    matrix.scale(getScaleX(), getScaleY(), 1);

    // Apply skew transform
    float skewX = getSkewX();
    float skewY = getSkewY();

    // Construct the X-axis skew matrix.
    Matrix4f skewXMatrix = new Matrix4f();
    skewXMatrix.set(0, 1, skewX);

    // Construct the Y-axis skew matrix.
    Matrix4f skewYMatrix = new Matrix4f();
    skewYMatrix.set(1, 0, skewY);

    // X-axis tilt is applied first, followed by Y-axis tilt.
    matrix.multiply(skewXMatrix);
    matrix.multiply(skewYMatrix);

    return matrix;
  }

  public static void matrix4fToTransformProps(
      Matrix4f transformMatrix3D, TransformProps transformProps) {
    MatrixMathUtils.MatrixDecompositionContext matrixDecompositionContext =
        new MatrixMathUtils.MatrixDecompositionContext();
    matrixDecompositionContext.reset();
    MatrixMathUtils.decomposeMatrix(
        TransformProps.convertFloatsToDoubles(transformMatrix3D.getArray()),
        matrixDecompositionContext);
    transformProps.setMatrixDecompositionContext(matrixDecompositionContext);
  }
}

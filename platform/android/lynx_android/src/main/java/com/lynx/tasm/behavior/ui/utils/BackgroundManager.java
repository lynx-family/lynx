// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.utils;

import android.graphics.PointF;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.LayerDrawable;
import android.os.Build;
import android.renderscript.Matrix4f;
import android.view.View;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import androidx.core.view.ViewCompat;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.ui.LynxUI;
import java.lang.ref.WeakReference;
import java.util.List;

/** Class that manages the background for views and borders. */
public class BackgroundManager extends LynxBackground {
  private WeakReference<LynxUI> mUI;
  private TransformProps mTransformProps;
  @Nullable private float[] mRoutedTransform;
  private PointF mPostTranslate = null;
  private PointF mMotionPathPostTranslate = null;
  private float mTranslateZ;
  private boolean mEnableTransformOrder = true;

  public BackgroundManager(LynxUI ui, LynxContext lynxContext) {
    super(lynxContext);
    mUI = new WeakReference<>(ui);
  }

  @Override
  protected BackgroundDrawable createLayerDrawable() {
    LynxUI ui = mUI.get();
    if (ui == null) {
      return null;
    }
    BackgroundDrawable backgroundLayerDrawable = super.createLayerDrawable();
    if (ui.getView() != null) {
      Drawable viewBackgroundDrawable = ui.getView().getBackground();
      ViewHelper.setBackground(ui.getView(),
          null); // required so that drawable callback is cleared before we add the
      // drawable back as a part of LayerDrawable
      if (viewBackgroundDrawable == null) {
        ViewHelper.setBackground(ui.getView(), backgroundLayerDrawable);
      } else {
        LayerDrawable layerDrawable =
            new LayerDrawable(new Drawable[] {backgroundLayerDrawable, viewBackgroundDrawable});
        ViewHelper.setBackground(ui.getView(), layerDrawable);
      }
    }
    return backgroundLayerDrawable;
  }

  public static float convertAngle(String angle) {
    if (angle.endsWith("deg")) {
      return Float.valueOf(angle.substring(0, angle.length() - 3));
    } else if (angle.endsWith("rad")) {
      return Float.valueOf(angle.substring(0, angle.length() - 3)) * 180 / (float) Math.PI;
    } else if (angle.endsWith("turn")) {
      return Float.valueOf(angle.substring(0, angle.length() - 4)) * 360;
    }
    return 0;
  }

  private static void resetViewTransform(View view) {
    view.setTranslationX(0);
    view.setTranslationY(0);
    applyRotationAndScale(view, 0, 0, 0, 1, 1);
  }

  private void resetTransform() {
    LynxUI ui = mUI.get();
    if (ui == null || ui.getView() == null) {
      return;
    }
    resetViewTransform(ui.getView());
    mTransformProps = null;
    updateViewTranslation();
  }

  public void setPostTranslate(PointF translate) {
    mPostTranslate = translate;
    updateViewTranslation();
  }

  public void setMotionPathPostTranslate(PointF translate) {
    mMotionPathPostTranslate = translate;
    updateViewTranslation();
  }

  public void setTransformOrigin(TransformOrigin transformOrigin) {
    setTransformOrigin(transformOrigin, false);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setTransformOrigin(TransformOrigin transformOrigin, boolean viewOnly) {
    LynxUI ui = mUI.get();
    if (ui == null || ui.getView() == null) {
      return;
    }
    if (transformOrigin == null) {
      return;
    }
    TransformProps transformOriginProps = TransformProps.processTransformOrigin(
        transformOrigin, ui.getLatestWidth(), ui.getLatestHeight());
    ui.getView().setPivotX(transformOriginProps.getTransformOriginX());
    ui.getView().setPivotY(transformOriginProps.getTransformOriginY());
    if (!viewOnly) {
      ui.getView().invalidate();
    }
  }

  public void appendTransform(@Nullable List<TransformRaw> styleProperty) {
    LynxUI ui = mUI.get();
    if (ui == null) {
      return;
    }
    if (styleProperty == null) {
      return;
    }
    TransformProps appendedTransform = TransformProps.processTransform(styleProperty,
        mContext.getUIBody().getFontSize(), mFontSize, mContext.getUIBody().getLatestWidth(),
        mContext.getUIBody().getLatestHeight(), ui.getLatestWidth(), ui.getLatestHeight());
    Matrix4f composedTransformMatrix = mTransformProps.transformPropsToMatrix4f();
    composedTransformMatrix.multiply(appendedTransform.transformPropsToMatrix4f());
    TransformProps.matrix4fToTransformProps(composedTransformMatrix, mTransformProps);
    updateViewTranslation();
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
      ui.getView().setOutlineProvider(null); // disable shadow
      ViewCompat.setTranslationZ(ui.getView(), mTransformProps.getTranslationZ());
    } else {
      // prior to API 21, use zIndex instead
      // TODO(linxiaosong): fix the translateZ
      // mTranslateZ = mMatrixDecompositionContext.getTranslationZ();
      // ui.setZIndex(Math.round(mTranslateZ));
    }
    ui.getView().setRotation(mTransformProps.getRotation());
    ui.getView().setRotationX(mTransformProps.getRotationX());
    ui.getView().setRotationY(mTransformProps.getRotationY());
    ui.getView().setScaleX(mTransformProps.getScaleX());
    ui.getView().setScaleY(mTransformProps.getScaleY());
    ui.setSkewX(mTransformProps.getSkewX());
    ui.setSkewY(mTransformProps.getSkewY());
    ui.getView().invalidate();
  }

  private static void applyRotationAndScale(
      View view, float rotation, float rotationX, float rotationY, float scaleX, float scaleY) {
    view.setRotation(rotation);
    view.setRotationX(rotationX);
    view.setRotationY(rotationY);
    view.setScaleX(scaleX);
    view.setScaleY(scaleY);
  }

  /** @hide */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setRoutedTransform(@Nullable View target, @Nullable float[] value) {
    LynxUI ui = mUI.get();
    if (value != null && (ui == null || ui.getView() != target)) {
      return;
    }
    boolean first = mRoutedTransform == null;
    mRoutedTransform = value;
    if (value == null) {
      if (target == null || (ui != null && ui.getView() != target)) {
        return;
      }
      // resetTransform only restores XY. A routed matrix can also set Z.
      ViewCompat.setTranslationZ(target, 0);
      if (ui == null || ui.getView() == null) {
        resetViewTransform(target);
      } else {
        setTransform(ui.getTransformRaws());
      }
      return;
    }
    if (first) {
      ui.setSkewX(0);
      ui.setSkewY(0);
    }
    updateViewTranslation();
    ViewCompat.setTranslationZ(target, value[TransformProps.TZ]);
    applyRotationAndScale(target, value[TransformProps.RZ], value[TransformProps.RX],
        value[TransformProps.RY], value[TransformProps.SX], value[TransformProps.SY]);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void updateRoutedTranslation() {
    if (mRoutedTransform != null
        && (mRoutedTransform[TransformProps.PERCENT_X] != 0
            || mRoutedTransform[TransformProps.PERCENT_Y] != 0)) {
      updateViewTranslation();
    }
  }
  /** @endhide */

  public void setTransform(@Nullable List<TransformRaw> styleProperty) {
    setTransform(styleProperty, false);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setTransform(@Nullable List<TransformRaw> styleProperty, boolean viewOnly) {
    if (mRoutedTransform != null) {
      return;
    }
    LynxUI ui = mUI.get();
    if (ui == null) {
      return;
    }
    // Reset transform firstly
    resetTransform();
    if (styleProperty == null) {
      return;
    }

    if (mEnableTransformOrder) {
      mTransformProps = TransformProps.processTransformInOrder(styleProperty,
          mContext.getUIBody().getFontSize(), mFontSize, mContext.getUIBody().getLatestWidth(),
          mContext.getUIBody().getLatestHeight(), ui.getLatestWidth(), ui.getLatestHeight());
    } else {
      mTransformProps = TransformProps.processTransform(styleProperty,
          mContext.getUIBody().getFontSize(), mFontSize, mContext.getUIBody().getLatestWidth(),
          mContext.getUIBody().getLatestHeight(), ui.getLatestWidth(), ui.getLatestHeight());
    }

    updateViewTranslation();

    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
      ui.getView().setOutlineProvider(null); // disable shadow
      ViewCompat.setTranslationZ(ui.getView(), mTransformProps.getTranslationZ());
    } else {
      // prior to API 21, use zIndex instead
      // TODO(linxiaosong): fix the translateZ
      // mTranslateZ = mMatrixDecompositionContext.getTranslationZ();
      // ui.setZIndex(Math.round(mTranslateZ));
    }
    applyRotationAndScale(ui.getView(), mTransformProps.getRotation(),
        mTransformProps.getRotationX(), mTransformProps.getRotationY(), mTransformProps.getScaleX(),
        mTransformProps.getScaleY());
    ui.setSkewX(mTransformProps.getSkewX());
    ui.setSkewY(mTransformProps.getSkewY());
    // A matrix can resolve to canvas skew even for a transform-only batch.
    if (!viewOnly || ui.getSkewX() != 0 || ui.getSkewY() != 0) {
      ui.getView().invalidate();
    }
  }

  private void updateViewTranslation() {
    LynxUI ui = mUI.get();
    if (ui == null) {
      return;
    }
    float x = 0, y = 0;
    if (mPostTranslate != null) {
      x += mPostTranslate.x;
      y += mPostTranslate.y;
    }
    if (mMotionPathPostTranslate != null) {
      x += mMotionPathPostTranslate.x;
      y += mMotionPathPostTranslate.y;
    }
    if (mRoutedTransform != null) {
      x += mRoutedTransform[TransformProps.TX]
          + mRoutedTransform[TransformProps.PERCENT_X] * ui.getLatestWidth();
      y += mRoutedTransform[TransformProps.TY]
          + mRoutedTransform[TransformProps.PERCENT_Y] * ui.getLatestHeight();
    } else if (mTransformProps != null) {
      x += mTransformProps.getTranslationX();
      y += mTransformProps.getTranslationY();
    }
    if (ui.getView() != null) {
      ui.getView().setTranslationX(x);
      ui.getView().setTranslationY(y);
    }
  }

  public float getTranslateZ() {
    return mTranslateZ;
  }

  public TransformProps getTransformProps() {
    return mTransformProps;
  }

  public void setTransformOrder(boolean transformOrder) {
    mEnableTransformOrder = transformOrder;
  }
}

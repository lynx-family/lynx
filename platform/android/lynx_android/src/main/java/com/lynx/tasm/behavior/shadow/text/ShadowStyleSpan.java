/**
 * Copyright (c) 2015-present, Facebook, Inc.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.lynx.tasm.behavior.shadow.text;

import android.graphics.Paint;
import android.os.Build;
import android.text.TextPaint;
import android.text.style.CharacterStyle;
import com.lynx.tasm.behavior.ui.ShadowData;

public class ShadowStyleSpan extends CharacterStyle {
  private final ShadowData mTextShadow;
  private final boolean mFillOnly;

  public ShadowStyleSpan(ShadowData textShadow) {
    this(textShadow, false);
  }

  ShadowStyleSpan(ShadowData textShadow, boolean fillOnly) {
    mTextShadow = textShadow;
    mFillOnly = fillOnly;
  }

  @Override
  public void updateDrawState(TextPaint textPaint) {
    if (mFillOnly && textPaint.getStyle() == Paint.Style.STROKE) {
      textPaint.clearShadowLayer();
      return;
    }
    float blurRadius = mTextShadow.blurRadius;

    // make sure blurRadius in range (0, 25]
    // solve this https://t.wtturl.cn/NxU4vLm/
    blurRadius = Math.max(0.01f, blurRadius);
    if (Build.VERSION.SDK_INT <= Build.VERSION_CODES.M) {
      blurRadius = Math.min(blurRadius, 25.f);
    }

    textPaint.setShadowLayer(
        blurRadius, mTextShadow.offsetX, mTextShadow.offsetY, mTextShadow.color);
  }
}

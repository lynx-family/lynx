// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.shadow.text;

import android.graphics.Color;
import android.text.TextPaint;
import android.text.style.MetricAffectingSpan;
import androidx.annotation.NonNull;

public class ForegroundColorSpan extends MetricAffectingSpan {
  final private int mColor;
  private int mStrokeColor;
  private float mStrokeWidth;
  private boolean mDrawStroke = false;
  private boolean mInheritColor;
  private boolean mInheritStroke;

  public ForegroundColorSpan(int color) {
    mColor = color;
  }

  // An inline run may override just the fill or just the stroke.
  ForegroundColorSpan(TextAttributes attributes, boolean hasStroke) {
    this(attributes.mFontColor == null ? Color.BLACK : attributes.mFontColor);
    mInheritColor = attributes.mFontColor == null;
    mInheritStroke = !hasStroke;
    if (attributes.mTextStrokeWidth > 0) {
      mStrokeColor = attributes.mTextStrokeColor;
      mStrokeWidth = attributes.mTextStrokeWidth;
    }
  }

  @Override
  public boolean equals(Object o) {
    if (o instanceof ForegroundColorSpan) {
      ForegroundColorSpan span = (ForegroundColorSpan) o;
      return mColor == span.mColor && mInheritColor == span.mInheritColor
          && mInheritStroke == span.mInheritStroke && mStrokeColor == span.mStrokeColor
          && Float.compare(mStrokeWidth, span.mStrokeWidth) == 0;
    }
    return false;
  }

  public int getForegroundColor() {
    return mColor;
  }

  public void setStrokeColor(int color) {
    mStrokeColor = color;
  }

  public void setStrokeWidth(float width) {
    mStrokeWidth = width;
  }

  public void setDrawStroke(boolean enable) {
    mDrawStroke = enable;
  }

  @Override
  public int hashCode() {
    return 31 + getForegroundColor();
  }

  @Override
  public void updateMeasureState(@NonNull TextPaint textPaint) {}

  @Override
  public void updateDrawState(TextPaint tp) {
    if (mDrawStroke ? mInheritStroke : mInheritColor) {
      return;
    }
    TextHelper.updateTextPaintColor(tp, mDrawStroke, mColor, mStrokeColor, mStrokeWidth);
  }
}

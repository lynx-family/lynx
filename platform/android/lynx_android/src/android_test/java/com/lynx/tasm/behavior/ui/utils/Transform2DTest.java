// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.utils;

import static com.lynx.tasm.behavior.StyleConstants.PLATFORM_LENGTH_UNIT_PERCENT;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE_X;
import static org.junit.Assert.assertEquals;

import java.util.Arrays;
import org.junit.Test;

public class Transform2DTest {
  private static Transform2D frame(TransformRaw... ops) {
    return Transform2D.read(Arrays.asList(ops), 100, 100);
  }

  private static TransformRaw translate(float fraction) {
    PlatformLength length = new PlatformLength(fraction, PLATFORM_LENGTH_UNIT_PERCENT);
    return TransformRaw.createTransformRaw(
        TRANSFORM_TRANSLATE_X, length, PLATFORM_LENGTH_UNIT_PERCENT, null, 0, null, 0);
  }

  @Test
  public void preservesOrderAcrossIntervals() {
    TransformRaw start = TransformRaw.createTransformRaw(TRANSFORM_ROTATE, 0, 0, 0, 0, 0, 0);
    TransformRaw end = TransformRaw.createTransformRaw(TRANSFORM_ROTATE, 90, 0, 0, 0, 0, 0);
    TransformRaw x = translate(1);
    Transform2D.Evaluator evaluator = new Transform2D.Evaluator();
    Transform2D result = evaluator.evaluate(.5f, frame(start, x), frame(end, x));
    assertEquals(70.71, result.tx, .01);
    assertEquals(70.71, result.ty, .01);
    assertEquals(100, evaluator.evaluate(.5f, frame(x, start), frame(x, end)).tx, .01);

    TransformRaw a = TransformRaw.createTransformRaw(TRANSFORM_SCALE, 2, 0, 2, 0, 0, 0);
    TransformRaw b = TransformRaw.createTransformRaw(TRANSFORM_SCALE, 4, 0, 4, 0, 0, 0);
    Transform2D from = frame(a, translate(.5f));
    assertEquals(112.5, evaluator.evaluate(.5f, from, frame(b, translate(.25f))).tx, .01);
    assertEquals(62.5, evaluator.evaluate(.5f, from, frame(translate(.25f), b)).tx, .01);
  }
}

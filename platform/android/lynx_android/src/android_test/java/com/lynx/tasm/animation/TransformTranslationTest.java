// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.animation;

import static org.junit.Assert.assertEquals;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class TransformTranslationTest {
  @Test
  public void composeAfterInterpolationOnlyForMatchingScaleFirstLists() {
    TransformTranslation evaluator = new TransformTranslation();
    TransformTranslation from = new TransformTranslation(50, 10, 2, 1, true);
    TransformTranslation to = new TransformTranslation(25, 30, 4, 1, true);
    assertEquals(112.5f, evaluator.evaluate(0.5f, from, to).x, 0.001f);
    assertEquals(20.f, evaluator.y, 0.001f);
    to = new TransformTranslation(25, 30, 4, 1, false);
    assertEquals(62.5f, evaluator.evaluate(0.5f, from, to).x, 0.001f);
    from = new TransformTranslation(50, 10, 2, 1, false);
    assertEquals(37.5f, evaluator.evaluate(0.5f, from, to).x, 0.001f);
  }
}

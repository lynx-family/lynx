// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior;

import static org.junit.Assert.assertEquals;

import android.app.Application;
import android.content.Context;
import android.graphics.Rect;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.utils.LynxConstants;
import com.lynx.testing.base.TestingUtils;
import java.util.ArrayList;
import java.util.List;
import org.junit.Before;
import org.junit.Test;

public class PaintingContextTest {
  private static final String REENTRANT_LAYOUT_UI_TAG = "reentrant-layout-ui";
  private static final int ROOT_SIGN = 1;
  private static final int FIRST_TRIGGER_SIGN = 2;
  private static final int SECOND_TRIGGER_SIGN = 3;
  private static final int TARGET_SIGN = 4;
  private static final int WIDTH = 300;
  private static final int TRIGGER_HEIGHT = 40;
  private static final int STALE_TARGET_HEIGHT = 62;
  private static final int INTERMEDIATE_TARGET_HEIGHT = 900;
  private static final int LATEST_TARGET_HEIGHT = 180;

  /**
   * Stands in for a node whose main-thread layoutchange handler mutates the element tree: the
   * layout pass triggered by the handler is flushed before the outer patching returns.
   */
  private static final class ReentrantLayoutUI extends UIView {
    private Runnable mOnLayoutUpdated;

    ReentrantLayoutUI(LynxContext context) {
      super(context);
    }

    void setOnLayoutUpdated(Runnable onLayoutUpdated) {
      mOnLayoutUpdated = onLayoutUpdated;
    }

    @Override
    public void updateLayout(int left, int top, int width, int height, int paddingLeft,
        int paddingTop, int paddingRight, int paddingBottom, int marginLeft, int marginTop,
        int marginRight, int marginBottom, int borderLeftWidth, int borderTopWidth,
        int borderRightWidth, int borderBottomWidth, Rect bound) {
      super.updateLayout(left, top, width, height, paddingLeft, paddingTop, paddingRight,
          paddingBottom, marginLeft, marginTop, marginRight, marginBottom, borderLeftWidth,
          borderTopWidth, borderRightWidth, borderBottomWidth, bound);
      Runnable onLayoutUpdated = mOnLayoutUpdated;
      mOnLayoutUpdated = null;
      if (onLayoutUpdated != null) {
        onLayoutUpdated.run();
      }
    }
  }

  private static final class ReentrantLayoutUIBehavior extends Behavior {
    ReentrantLayoutUIBehavior() {
      super(REENTRANT_LAYOUT_UI_TAG);
    }

    @Override
    public LynxUI createUI(LynxContext context) {
      return new ReentrantLayoutUI(context);
    }
  }

  private static void updateLayoutPatching(
      PaintingContext paintingContext, int[] signs, int[] tops, int[] heights) {
    int[] ints = new int[signs.length * IntValueIndex.SIZE];
    for (int i = 0; i < signs.length; i++) {
      ints[i * IntValueIndex.SIZE + IntValueIndex.TOP] = tops[i];
      ints[i * IntValueIndex.SIZE + IntValueIndex.WIDTH] = WIDTH;
      ints[i * IntValueIndex.SIZE + IntValueIndex.HEIGHT] = heights[i];
    }
    paintingContext.UpdateLayoutPatching(signs, ints, null, null, new int[signs.length]);
  }

  private static Runnable targetLayoutPatching(
      PaintingContext paintingContext, int top, int height) {
    return new Runnable() {
      @Override
      public void run() {
        updateLayoutPatching(
            paintingContext, new int[] {TARGET_SIGN}, new int[] {top}, new int[] {height});
      }
    };
  }

  @Before
  public void setUp() {
    Context context =
        InstrumentationRegistry.getInstrumentation().getTargetContext().getApplicationContext();
    LynxEnv.inst().init((Application) context, null, null, null, null);
  }

  @Test
  public void testReentrantLayoutPatchingKeepsLatestLayout() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      LynxContext context = TestingUtils.getLynxContext();
      UIBody uiBody = TestingUtils.getUIBody(context);
      List<Behavior> behaviors = new ArrayList<>(new BuiltInBehavior().create());
      behaviors.add(new ReentrantLayoutUIBehavior());
      LynxUIOwner uiOwner =
          new LynxUIOwner(context, new BehaviorRegistry(behaviors), uiBody.getBodyView());
      context.setLynxUIOwner(uiOwner);
      PaintingContext paintingContext =
          new PaintingContext(uiOwner, ThreadStrategyForRendering.ALL_ON_UI.id());

      uiOwner.createViewInternal(ROOT_SIGN, LynxConstants.ROOT_TAG_NAME,
          new StylesDiffMap(new JavaOnlyMap()), null, false, 0, null);
      uiOwner.createViewInternal(FIRST_TRIGGER_SIGN, REENTRANT_LAYOUT_UI_TAG,
          new StylesDiffMap(new JavaOnlyMap()), null, false, 1, null);
      uiOwner.createViewInternal(SECOND_TRIGGER_SIGN, REENTRANT_LAYOUT_UI_TAG,
          new StylesDiffMap(new JavaOnlyMap()), null, false, 2, null);
      uiOwner.createViewInternal(
          TARGET_SIGN, "view", new StylesDiffMap(new JavaOnlyMap()), null, false, 3, null);
      uiOwner.insert(ROOT_SIGN, FIRST_TRIGGER_SIGN, 0);
      uiOwner.insert(ROOT_SIGN, SECOND_TRIGGER_SIGN, 1);
      uiOwner.insert(ROOT_SIGN, TARGET_SIGN, 2);

      int targetTop = TRIGGER_HEIGHT * 2;
      ReentrantLayoutUI firstTrigger = (ReentrantLayoutUI) uiOwner.getNode(FIRST_TRIGGER_SIGN);
      firstTrigger.setOnLayoutUpdated(
          targetLayoutPatching(paintingContext, targetTop, INTERMEDIATE_TARGET_HEIGHT));
      ReentrantLayoutUI secondTrigger = (ReentrantLayoutUI) uiOwner.getNode(SECOND_TRIGGER_SIGN);
      secondTrigger.setOnLayoutUpdated(
          targetLayoutPatching(paintingContext, targetTop, LATEST_TARGET_HEIGHT));

      updateLayoutPatching(paintingContext,
          new int[] {FIRST_TRIGGER_SIGN, SECOND_TRIGGER_SIGN, TARGET_SIGN},
          new int[] {0, TRIGGER_HEIGHT, targetTop},
          new int[] {TRIGGER_HEIGHT, TRIGGER_HEIGHT, STALE_TARGET_HEIGHT});

      assertEquals(LATEST_TARGET_HEIGHT, uiOwner.getNode(TARGET_SIGN).getHeight());
      assertEquals(TRIGGER_HEIGHT, uiOwner.getNode(FIRST_TRIGGER_SIGN).getHeight());
      assertEquals(TRIGGER_HEIGHT, uiOwner.getNode(SECOND_TRIGGER_SIGN).getHeight());

      targetLayoutPatching(paintingContext, targetTop, STALE_TARGET_HEIGHT).run();
      assertEquals(STALE_TARGET_HEIGHT, uiOwner.getNode(TARGET_SIGN).getHeight());

      paintingContext.destroy();
    });
  }
}

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.scroll;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyBoolean;
import static org.mockito.ArgumentMatchers.anyInt;
import static org.mockito.Mockito.doAnswer;
import static org.mockito.Mockito.doCallRealMethod;
import static org.mockito.Mockito.mock;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Rect;
import android.view.View;
import androidx.test.core.app.ApplicationProvider;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.BuildConfig;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.render.IRendererHost;
import com.lynx.tasm.behavior.render.PlatformRendererContext;
import com.lynx.tasm.behavior.render.Renderer;
import com.lynx.tasm.behavior.ui.utils.BackgroundDrawable;
import com.lynx.tasm.behavior.ui.utils.BorderRadius;
import com.lynx.tasm.behavior.ui.utils.PlatformLength;
import com.lynx.testing.base.TestingUtils;
import org.junit.Assume;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class AndroidScrollViewFragmentLayerTest {
  private static final int VIEWPORT_SIZE = 100;
  private static final int BITMAP_WIDTH = 140;
  private static final int BORDER_RADIUS = 40;

  private static class TestAndroidScrollView extends AndroidScrollView {
    TestAndroidScrollView(Context context) {
      super(context, mock(UIScrollView.class));
    }

    void dispatchDrawForTest(Canvas canvas) {
      dispatchDraw(canvas);
    }
  }

  private static class TestRendererHostView extends View implements IRendererHost {
    private Renderer mRenderer;

    TestRendererHostView(Context context) {
      super(context);
    }

    @Override
    public void setRenderer(Renderer renderer) {
      mRenderer = renderer;
    }

    @Override
    public Renderer getRenderer() {
      return mRenderer;
    }

    @Override
    public View getView() {
      return this;
    }

    @Override
    public Renderer createRenderer(PlatformRendererContext platformRendererContext, int sign) {
      return new Renderer(platformRendererContext, sign);
    }
  }

  @Test
  public void webScrollClipsTheViewportWithoutClippingEachChildToItsFrame() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    TestAndroidScrollView port =
        new TestAndroidScrollView(ApplicationProvider.getApplicationContext());
    for (boolean split : new boolean[] {false, true, false}) {
      port.setRendererContentSize(VIEWPORT_SIZE, VIEWPORT_SIZE * 2, split);
      assertFalse(port.getLinearLayout().getClipChildren());
    }
  }

  @Test
  public void layoutIgnoresRendererHostWithoutRenderer() {
    Context context = ApplicationProvider.getApplicationContext();
    TestAndroidScrollView scrollView = new TestAndroidScrollView(context);
    scrollView.setRenderer(mock(Renderer.class));
    scrollView.getLinearLayout().addView(new TestRendererHostView(context));

    scrollView.measure(View.MeasureSpec.makeMeasureSpec(VIEWPORT_SIZE, View.MeasureSpec.EXACTLY),
        View.MeasureSpec.makeMeasureSpec(VIEWPORT_SIZE, View.MeasureSpec.EXACTLY));
    scrollView.layout(0, 0, VIEWPORT_SIZE, VIEWPORT_SIZE);
  }

  @Test
  public void fragmentLayerContentIsClippedToHorizontalScrollViewportAndBorderRadius() {
    Context context = ApplicationProvider.getApplicationContext();
    TestAndroidScrollView scrollView = new TestAndroidScrollView(context);
    scrollView.setOrientation(AndroidScrollView.HORIZONTAL);
    scrollView.measure(View.MeasureSpec.makeMeasureSpec(VIEWPORT_SIZE, View.MeasureSpec.EXACTLY),
        View.MeasureSpec.makeMeasureSpec(VIEWPORT_SIZE, View.MeasureSpec.EXACTLY));
    scrollView.layout(0, 0, VIEWPORT_SIZE, VIEWPORT_SIZE);
    scrollView.getHScrollView().scrollTo(30, 0);

    BackgroundDrawable background = new BackgroundDrawable(TestingUtils.getLynxContext(), 0);
    background.setBounds(0, 0, VIEWPORT_SIZE, VIEWPORT_SIZE);
    for (int corner = 1; corner <= 4; corner++) {
      background.setBorderRadiusCorner(corner, createBorderRadiusCorner(BORDER_RADIUS));
    }
    scrollView.setBackground(background);

    Bitmap bitmap = drawRendererContent(scrollView);
    assertEquals("FLR content inside the rounded viewport should be visible", Color.RED,
        bitmap.getPixel(VIEWPORT_SIZE / 2, VIEWPORT_SIZE / 2));
    assertEquals("FLR content should be clipped at rounded corners", Color.TRANSPARENT,
        bitmap.getPixel(0, 0));
    assertEquals("FLR content should not overflow the horizontal scroll viewport",
        Color.TRANSPARENT, bitmap.getPixel(VIEWPORT_SIZE + 10, VIEWPORT_SIZE / 2));
    bitmap.recycle();
  }

  @Test
  public void rectangularViewportStaysAtThePaddingEdgeDuringVerticalScroll() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    TestAndroidScrollView port =
        new TestAndroidScrollView(ApplicationProvider.getApplicationContext());
    port.setRendererContentSize(VIEWPORT_SIZE, VIEWPORT_SIZE * 2, false);
    port.layout(0, 0, VIEWPORT_SIZE, VIEWPORT_SIZE);
    port.getHScrollView().layout(0, 0, VIEWPORT_SIZE, VIEWPORT_SIZE * 2);
    port.scrollTo(0, 20);
    assertEquals(20, port.getScrollY());
    port.setClipBounds(new Rect(4, 2, 96, 60));

    Bitmap bitmap = drawRendererContent(port);
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(4, 21));
    assertEquals(Color.RED, bitmap.getPixel(4, 22));
    assertEquals(Color.RED, bitmap.getPixel(95, 79));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(96, 79));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(95, 80));
    bitmap.recycle();
  }

  private Bitmap drawRendererContent(TestAndroidScrollView scrollView) {
    Renderer renderer = mock(Renderer.class);
    doCallRealMethod().when(renderer).afterDispatchDraw(any(Canvas.class), anyInt());
    doAnswer(invocation -> {
      Canvas canvas = invocation.getArgument(0);
      canvas.drawColor(Color.RED);
      // Restore the viewport through the real Renderer callback after drawing test content.
      return invocation.callRealMethod();
    })
        .when(renderer)
        .afterDispatchDraw(any(Canvas.class), anyInt(), anyBoolean());
    scrollView.setRenderer(renderer);

    Bitmap bitmap = Bitmap.createBitmap(BITMAP_WIDTH, VIEWPORT_SIZE, Bitmap.Config.ARGB_8888);
    Canvas bitmapCanvas = new Canvas(bitmap);
    int saveCount = bitmapCanvas.getSaveCount();
    scrollView.dispatchDrawForTest(bitmapCanvas);

    assertEquals("The viewport clip should be restored after drawing", saveCount,
        bitmapCanvas.getSaveCount());
    return bitmap;
  }

  private static BorderRadius.Corner createBorderRadiusCorner(float radius) {
    BorderRadius.Corner corner = new BorderRadius.Corner();
    corner.x = new PlatformLength(radius, StyleConstants.PLATFORM_LENGTH_UNIT_NUMBER);
    corner.y = new PlatformLength(radius, StyleConstants.PLATFORM_LENGTH_UNIT_NUMBER);
    return corner;
  }
}

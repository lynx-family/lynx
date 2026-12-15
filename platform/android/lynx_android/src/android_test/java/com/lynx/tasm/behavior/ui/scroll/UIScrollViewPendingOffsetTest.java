// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.scroll;

import static org.junit.Assert.assertEquals;
import static org.mockito.Mockito.clearInvocations;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.verifyNoMoreInteractions;

import android.view.View;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.BuildConfig;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.render.Renderer;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.testing.base.TestingUtils;
import org.junit.Assume;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class UIScrollViewPendingOffsetTest {
  private LynxContext mContext;
  private LynxUIOwner mOwner;

  @Before
  public void setUp() {
    mContext = TestingUtils.getLynxContext();
    mContext.setEventEmitter(mock(EventEmitter.class));
    UIBody body = TestingUtils.getUIBody(mContext);
    mOwner = TestingUtils.getLynxUIOwner(
        mContext, body.getBodyView(), new TestingUtils.BehaviorRegisterCallback() {});
    mContext.setLynxUIOwner(mOwner);
  }

  @Test
  public void customLayoutParentConsumesHorizontalOffsetOnce() {
    UIScrollView scroll = createScroller(false);
    UIView parent = new UIView(mContext) {
      @Override
      public boolean needCustomLayout() {
        return true;
      }
    };
    parent.setSign(2, "view");
    mOwner.setNode(2, parent);
    parent.insertChild(scroll, 0);
    scroll.setScrollLeftInner(55, false, false);
    layoutNative(scroll, false);
    assertEquals(0, scroll.getView().getRealScrollX());
    parent.layoutChildren();
    assertEquals(55, scroll.getView().getRealScrollX());
    scroll.getView().setScrollTo(90, 0, false);
    parent.layoutChildren();
    assertEquals(90, scroll.getView().getRealScrollX());
  }

  @Test
  public void orientationChangePublishesOffsetWithoutAnotherScroll() {
    UIScrollView scroll = createScroller(true);
    layoutNative(scroll, true);
    Renderer renderer = mock(Renderer.class);
    AndroidScrollView view = scroll.getView();
    view.setRenderer(renderer);
    view.setScrollTo(0, 100, false);
    verify(renderer).publishScrollOffset(0, 100);
    clearInvocations(renderer);

    scroll.setScrollOrientation("horizontal");
    verify(renderer).publishScrollOffset(0, 0);
    scroll.setScrollOrientation("horizontal");
    scroll.setScrollOrientation("vertical");
    verify(renderer).publishScrollOffset(0, 100);
    verifyNoMoreInteractions(renderer);
  }

  @Test
  public void verticalOffsetIsConsumedWithoutCallingUILayout() {
    UIScrollView scroll = createScroller(true);
    scroll.setScrollTopInner(55, false, false);
    layoutNative(scroll, true);
    scroll.layoutChildren();
    assertEquals(55, scroll.getView().getRealScrollY());
  }

  @Test
  public void zeroReplacesPendingOffset() {
    UIScrollView scroll = createScroller(false);
    scroll.setScrollLeftInner(55, false, false);
    scroll.setScrollLeftInner(0, false, false);
    layoutNative(scroll, false);
    scroll.getView().setScrollTo(90, 0, false);
    scroll.layoutChildren();
    assertEquals(0, scroll.getView().getRealScrollX());
    scroll.getView().setScrollTo(90, 0, false);
    scroll.layoutChildren();
    assertEquals(90, scroll.getView().getRealScrollX());
  }

  @Test
  public void logicalSizeAloneDoesNotConsumeOffset() {
    UIScrollView scroll = createScroller(false);
    scroll.setScrollLeftInner(55, false, false);
    scroll.getView().setMeasuredSize(600, 200);
    scroll.layoutChildren();
    assertEquals(0, scroll.getView().getRealScrollX());
    layoutNative(scroll, false);
    scroll.layoutChildren();
    assertEquals(55, scroll.getView().getRealScrollX());
  }

  @Test
  public void ordinaryLayoutStillConsumesOffset() {
    UIScrollView scroll = createScroller(false);
    scroll.setScrollLeftInner(55, false, false);
    layoutNative(scroll, false);
    scroll.layout();
    assertEquals(55, scroll.getView().getRealScrollX());
  }

  @Test
  public void projectedContentConsumesOffsetAfterNativeLayout() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    UIScrollView scroll = createScroller(true);
    AndroidScrollView view = scroll.getView();
    view.setRendererContentSize(200, 600, false);
    view.setMeasuredSize(200, 600);
    // The display list knows the range before the native child has a frame.
    scroll.setScrollTopInner(55, false, false);
    int exact = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.EXACTLY);
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    assertEquals(55, view.getRealScrollY());
    view.setScrollTo(0, 90, false);
    view.requestLayout();
    view.layout(0, 0, 200, 200);
    assertEquals(90, view.getRealScrollY());
  }

  @Test
  public void horizontalProjectionConsumesLatestOffsetAfterNativeLayout() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    UIScrollView scroll = createScroller(false);
    AndroidScrollView view = scroll.getView();
    scroll.setScrollLeftInner(15, false, false);
    view.setRendererContentSize(600, 200, false);
    view.setMeasuredSize(600, 200);
    scroll.setScrollLeftInner(55, false, false);
    int exact = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.EXACTLY);
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    assertEquals(55, view.getRealScrollX());
  }

  @Test
  public void projectedVerticalOffsetClampsToNewRangeOnlyOnce() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    UIScrollView scroll = createScroller(true);
    AndroidScrollView view = scroll.getView();
    view.setRendererContentSize(200, 300, false);
    view.setMeasuredSize(200, 300);
    int exact = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.EXACTLY);
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    scroll.setScrollTopInner(700, false, false);
    // A new display list can follow the prop update in the same frame.
    view.setRendererContentSize(200, 600, false);
    view.setMeasuredSize(200, 600);
    scroll.layoutChildren();
    assertEquals(0, view.getRealScrollY());
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    assertEquals(400, view.getRealScrollY());
    view.setScrollTo(0, 50, false);
    scroll.layoutChildren();
    assertEquals(50, view.getRealScrollY());
  }

  @Test
  public void projectedHorizontalOffsetClampsAfterLayout() {
    Assume.assumeTrue(BuildConfig.enable_web_positioning);
    UIScrollView scroll = createScroller(false);
    AndroidScrollView view = scroll.getView();
    view.setRendererContentSize(600, 200, false);
    view.setMeasuredSize(600, 200);
    int exact = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.EXACTLY);
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    scroll.setScrollLeftInner(800, false, false);
    view.measure(exact, exact);
    view.layout(0, 0, 200, 200);
    assertEquals(400, view.getRealScrollX());
  }

  @Test
  public void ordinaryScrollKeepsOffsetPendingUntilItFits() {
    UIScrollView scroll = createScroller(true);
    layoutNative(scroll, true);
    scroll.setScrollTopInner(500, false, false);
    scroll.layoutChildren();
    assertEquals(0, scroll.getView().getRealScrollY());
    scroll.getView().setMeasuredSize(200, 800);
    scroll.getView().getHScrollView().layout(0, 0, 200, 800);
    scroll.getView().getLinearLayout().layout(0, 0, 200, 800);
    scroll.layoutChildren();
    assertEquals(500, scroll.getView().getRealScrollY());
  }

  private UIScrollView createScroller(boolean vertical) {
    UIScrollView scroll = new UIScrollView(mContext);
    scroll.setSign(1, "scroll-view");
    mOwner.setNode(1, scroll);
    scroll.setWidth(200);
    scroll.setHeight(200);
    if (vertical) {
      scroll.setScrollY(true);
    } else {
      scroll.setScrollX(true);
    }
    return scroll;
  }

  private void layoutNative(UIScrollView scroll, boolean vertical) {
    AndroidScrollView view = scroll.getView();
    view.setMeasuredSize(vertical ? 200 : 600, vertical ? 600 : 200);
    view.layout(0, 0, 200, 200);
    view.getHScrollView().layout(0, 0, 200, vertical ? 600 : 200);
    view.getLinearLayout().layout(0, 0, vertical ? 200 : 600, vertical ? 600 : 200);
  }
}

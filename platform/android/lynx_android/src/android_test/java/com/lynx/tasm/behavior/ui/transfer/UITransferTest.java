// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.transfer;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.eq;
import static org.mockito.ArgumentMatchers.same;
import static org.mockito.Mockito.clearInvocations;
import static org.mockito.Mockito.inOrder;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.times;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import android.app.Application;
import android.content.Context;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import androidx.test.annotation.UiThreadTest;
import androidx.test.core.app.ApplicationProvider;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.base.LynxConsumer;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.TouchEventDispatcher;
import com.lynx.tasm.behavior.shadow.MeasureMode;
import com.lynx.tasm.behavior.shadow.ShadowNode;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIExposure;
import com.lynx.tasm.behavior.ui.UIGroup;
import com.lynx.tasm.behavior.ui.view.AndroidView;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.utils.DisplayMetricsHolder;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.mockito.ArgumentCaptor;
import org.mockito.InOrder;

@RunWith(AndroidJUnit4.class)
public class UITransferTest {
  private static final int SIGN = 10;

  @Before
  public void setUp() {
    Application application = ApplicationProvider.getApplicationContext();
    LynxEnv.inst().init(application, null, null, null, null);
  }

  private static class TestLynxContext extends LynxContext {
    private LynxUIOwner mRetainedUIOwner;
    private ShadowNode mShadowNode;
    private UIExposure mExposure;

    TestLynxContext(Context context, DisplayMetrics displayMetrics) {
      super(context, displayMetrics);
    }

    @Override
    public void handleException(Exception exception) {}

    @Override
    public LynxUIOwner getLynxUIOwner() {
      return mRetainedUIOwner;
    }

    @Override
    public UIExposure getExposure() {
      return mExposure;
    }

    @Override
    public void findShadowNodeAndRunTask(int sign, LynxConsumer<ShadowNode> task) {
      if (mShadowNode != null) {
        task.accept(mShadowNode);
      }
    }
  }

  private TestLynxContext createLynxContext(
      LynxView lynxView, EventEmitter eventEmitter, TouchEventDispatcher touchEventDispatcher) {
    Context context = ApplicationProvider.getApplicationContext();
    DisplayMetrics displayMetrics = new DisplayMetrics();
    displayMetrics.setTo(context.getResources().getDisplayMetrics());
    DisplayMetricsHolder.updateOrInitDisplayMetrics(context);
    TestLynxContext lynxContext = new TestLynxContext(context, displayMetrics);
    LynxUIOwner uiOwner = mock(LynxUIOwner.class);
    when(uiOwner.getContext()).thenReturn(lynxContext);
    lynxContext.mRetainedUIOwner = uiOwner;
    lynxContext.setLynxUIOwner(uiOwner);
    lynxContext.setLynxView(lynxView);
    lynxContext.setEventEmitter(eventEmitter);
    lynxContext.setTouchEventDispatcher(touchEventDispatcher);
    return lynxContext;
  }

  private UITransfer createTransferUI(TestLynxContext lynxContext) {
    UITransfer transferUI = new UITransfer(lynxContext);
    transferUI.setSign(SIGN, "transfer-view");
    return transferUI;
  }

  private static class TouchInterceptParent extends FrameLayout {
    final ArrayList<Boolean> requests = new ArrayList<>();

    TouchInterceptParent(Context context) {
      super(context);
    }

    boolean isInterceptDisallowed() {
      return !requests.isEmpty() && requests.get(requests.size() - 1);
    }

    @Override
    public void requestDisallowInterceptTouchEvent(boolean disallowIntercept) {
      requests.add(disallowIntercept);
      super.requestDisallowInterceptTouchEvent(disallowIntercept);
    }
  }

  private UIBody createTouchTestPage(TestLynxContext context) {
    UIBody page = new UIBody(context, new UIBody.UIBodyView(context));
    context.setUIBody(page);
    when(context.getLynxUIOwner().getRootUI()).thenReturn(page);
    return page;
  }

  private boolean dispatchTouch(View target, long downTime, int action, float x, float y) {
    MotionEvent event = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, x, y, 0);
    try {
      return target.dispatchTouchEvent(event);
    } finally {
      event.recycle();
    }
  }

  @Test
  @UiThreadTest
  public void wrapperArbitratesSlideAndBlockNativeEventInItsOwnHost() {
    TestLynxContext context = createLynxContext(
        mock(LynxView.class), mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    UIBody page = createTouchTestPage(context);
    TouchInterceptParent pageParent = new TouchInterceptParent(context);
    pageParent.addView(page.getView());
    UITransfer transferUI = new UITransfer(context) {
      @Override
      public boolean blockNativeEvent(MotionEvent ev) {
        throw new AssertionError("Transfer should read the block-native-event flag directly.");
      }
    };
    transferUI.setSign(SIGN, "transfer-view");
    transferUI.setConsumeSlideEvent(JavaOnlyArray.of(JavaOnlyArray.of(-10, 10)));
    View wrapper = transferUI.getChildViewGroup();
    TouchInterceptParent wrapperParent = new TouchInterceptParent(context);
    wrapperParent.addView(wrapper);
    wrapper.layout(40, 60, 340, 360);

    long downTime = SystemClock.uptimeMillis();
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 10, 10));
    assertTrue(wrapperParent.isInterceptDisallowed());
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_MOVE, 150, 10));
    assertTrue(wrapperParent.isInterceptDisallowed());
    int requestCount = wrapperParent.requests.size();
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_MOVE, 11, 10));
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_CANCEL, 11, 10));
    assertEquals(requestCount, wrapperParent.requests.size());

    for (boolean blockNativeEvent : new boolean[] {false, true}) {
      transferUI.setBlockNativeEvent(blockNativeEvent);
      wrapperParent.requests.clear();
      downTime = SystemClock.uptimeMillis();
      assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 10, 10));
      assertTrue(wrapperParent.isInterceptDisallowed());
      wrapperParent.requests.clear();
      assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_MOVE, 10, 150));
      assertEquals(blockNativeEvent ? Arrays.asList(true, false) : Collections.singletonList(false),
          wrapperParent.requests);
      dispatchTouch(wrapper, downTime, MotionEvent.ACTION_CANCEL, 10, 150);
    }
    assertTrue(pageParent.requests.isEmpty());
  }

  @Test
  @UiThreadTest
  public void wrapperRespectsThroughAndBlocksNativeEventsInItsLocalArea() {
    TestLynxContext context = createLynxContext(
        mock(LynxView.class), mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    createTouchTestPage(context);
    UITransfer transferUI = createTransferUI(context);
    UIView child = new UIView(context);
    child.setSign(SIGN + 1, "view");
    child.setLeft(15);
    child.setTop(10);
    child.setWidth(90);
    child.setHeight(90);
    transferUI.insertChild(child, 0);
    ViewGroup wrapper = transferUI.getChildViewGroup();
    wrapper.addView(child.getView(), new ViewGroup.LayoutParams(90, 90));
    TouchInterceptParent parent = new TouchInterceptParent(context);
    parent.addView(wrapper);
    wrapper.layout(40, 60, 340, 360);

    JavaOnlyArray areas = JavaOnlyArray.of(JavaOnlyArray.of("0px", "0px", "50%", "100%"));
    transferUI.setBlockNativeEventAreas(JavaOnlyArray.of(areas).getDynamic(0));
    long downTime = SystemClock.uptimeMillis();
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 180, 20));
    assertTrue(parent.requests.isEmpty());
    dispatchTouch(wrapper, downTime, MotionEvent.ACTION_CANCEL, 180, 20);
    parent.requests.clear();

    downTime = SystemClock.uptimeMillis();
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 120, 20));
    assertEquals(Collections.singletonList(true), parent.requests);
    dispatchTouch(wrapper, downTime, MotionEvent.ACTION_CANCEL, 120, 20);
    parent.requests.clear();

    transferUI.setBlockNativeEventAreas(null);
    transferUI.setEventThrough(JavaOnlyArray.of(true).getDynamic(0));
    downTime = SystemClock.uptimeMillis();
    assertFalse(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 120, 20));
    assertFalse(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 50, 20));
    assertTrue(parent.requests.isEmpty());

    child.setEventThrough(JavaOnlyArray.of(false).getDynamic(0));
    child.setBlockNativeEventAreas(JavaOnlyArray.of(areas).getDynamic(0));
    assertTrue(dispatchTouch(wrapper, downTime, MotionEvent.ACTION_DOWN, 50, 20));
    assertEquals(Collections.singletonList(true), parent.requests);
    dispatchTouch(wrapper, downTime, MotionEvent.ACTION_CANCEL, 50, 20);
  }

  @Test
  public void transferLifecycleCreatesDeduplicatesAndRemovesWrapper() {
    LynxView lynxView = mock(LynxView.class);
    TestLynxContext context =
        createLynxContext(lynxView, mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    UITransfer transferUI = createTransferUI(context);

    assertTrue(transferUI.isExternalExposureRoot());
    assertFalse(transferUI.canHaveFlattenChild());
    transferUI.setTransferId("first");
    verify(lynxView, never())
        .dispatchTransferCreate(eq("first"), same(transferUI), any(View.class));

    transferUI.onNodeReady();
    transferUI.onNodeReady();
    transferUI.setTransferId("first");
    transferUI.setTransferId("second");

    ArgumentCaptor<View> wrapperCaptor = ArgumentCaptor.forClass(View.class);
    InOrder inOrder = inOrder(lynxView);
    inOrder.verify(lynxView).dispatchTransferCreate(
        eq("first"), same(transferUI), wrapperCaptor.capture());
    View wrapper = wrapperCaptor.getValue();
    inOrder.verify(lynxView).dispatchTransferRemove("first", wrapper);
    inOrder.verify(lynxView).dispatchTransferCreate("second", transferUI, wrapper);

    transferUI.onNodeRemoved();
    transferUI.destroy();
    verify(lynxView, times(1)).dispatchTransferRemove("second", wrapper);
  }

  @Test
  public void hostViewForwardsChildrenToWrapper() {
    TestLynxContext context = createLynxContext(
        mock(LynxView.class), mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    TransferHostView hostView = createTransferUI(context).getView();
    View first = new View(context);
    View second = new View(context);
    ViewGroup.LayoutParams params = new ViewGroup.LayoutParams(10, 20);

    hostView.addView(first, 0, params);
    assertNotNull(first.getParent());
    assertNotSame(hostView, first.getParent());

    hostView.addView(second, 0, params);
    ViewGroup wrapper = (ViewGroup) first.getParent();
    assertSame(second, wrapper.getChildAt(0));
    assertSame(first, wrapper.getChildAt(1));

    hostView.removeViewAt(0);
    assertNull(second.getParent());
    assertNotNull(first.getParent());

    hostView.removeView(first);
    assertNull(first.getParent());

    hostView.addView(first, 0, params);
    hostView.addView(second, 1, params);
    hostView.removeAllViews();
    assertNull(first.getParent());
    assertNull(second.getParent());
  }

  @Test
  public void wrapperMeasureUpdatesShadowNodeConstraints() {
    LynxView lynxView = mock(LynxView.class);
    TestLynxContext context =
        createLynxContext(lynxView, mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    TransferShadowNode shadowNode = mock(TransferShadowNode.class);
    context.mShadowNode = shadowNode;
    UITransfer transferUI = createTransferUI(context);
    transferUI.setTransferId("transfer");
    transferUI.onNodeReady();

    ArgumentCaptor<View> wrapperCaptor = ArgumentCaptor.forClass(View.class);
    verify(lynxView).dispatchTransferCreate(
        eq("transfer"), same(transferUI), wrapperCaptor.capture());
    View wrapper = wrapperCaptor.getValue();
    int widthSpec = View.MeasureSpec.makeMeasureSpec(300, View.MeasureSpec.EXACTLY);
    int heightSpec = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.AT_MOST);
    wrapper.measure(widthSpec, heightSpec);

    verify(shadowNode).updateHostConstraints(300, MeasureMode.EXACTLY, 200, MeasureMode.AT_MOST);
    assertEquals(300, wrapper.getMeasuredWidth());
    assertEquals(0, wrapper.getMeasuredHeight());

    wrapper.requestLayout();
    wrapper.measure(widthSpec, heightSpec);
    verify(shadowNode, times(1))
        .updateHostConstraints(300, MeasureMode.EXACTLY, 200, MeasureMode.AT_MOST);
  }

  @Test
  public void firstUnspecifiedMeasureUpdatesShadowNodeConstraints() {
    LynxView lynxView = mock(LynxView.class);
    TestLynxContext context =
        createLynxContext(lynxView, mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    TransferShadowNode shadowNode = mock(TransferShadowNode.class);
    context.mShadowNode = shadowNode;
    UITransfer transferUI = createTransferUI(context);
    transferUI.setTransferId("transfer");
    transferUI.onNodeReady();

    ArgumentCaptor<View> wrapperCaptor = ArgumentCaptor.forClass(View.class);
    verify(lynxView).dispatchTransferCreate(
        eq("transfer"), same(transferUI), wrapperCaptor.capture());
    wrapperCaptor.getValue().measure(
        View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED),
        View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));

    verify(shadowNode).updateHostConstraints(0, MeasureMode.UNDEFINED, 0, MeasureMode.UNDEFINED);
  }

  @Test
  public void wrapperUsesTransferredChildrenForDrawingOrder() {
    TestLynxContext context = createLynxContext(
        mock(LynxView.class), mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    UITransfer transferUI = createTransferUI(context);
    TransferHostView hostView = transferUI.getView();
    View first = new View(context);
    View second = new View(context);
    ViewGroup.LayoutParams params = new ViewGroup.LayoutParams(10, 10);
    hostView.addView(first, 0, params);
    hostView.addView(second, 1, params);
    ViewGroup wrapper = (ViewGroup) first.getParent();
    UIGroup.setViewZIndex(first, 1);
    UIGroup.setViewZIndex(second, 0);

    transferUI.updateDrawingOrder();

    assertEquals(1, transferUI.getChildDrawingOrder(2, 0));
    assertEquals(0, transferUI.getChildDrawingOrder(2, 1));
    assertSame(transferUI, ((AndroidView) wrapper).getDrawChildHook());
  }

  @Test
  public void wrapperTracksContentHeightWithinTheHostMaximum() {
    LynxView lynxView = mock(LynxView.class);
    TestLynxContext context =
        createLynxContext(lynxView, mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    UITransfer transferUI = createTransferUI(context);
    transferUI.setTransferId("content");
    transferUI.onNodeReady();
    ArgumentCaptor<View> wrapperCaptor = ArgumentCaptor.forClass(View.class);
    verify(lynxView).dispatchTransferCreate(
        eq("content"), same(transferUI), wrapperCaptor.capture());
    View wrapper = wrapperCaptor.getValue();
    UIView child = new UIView(context);
    child.setWidth(120);
    child.setHeight(90);
    child.setTop(10);
    transferUI.insertChild(child, 0);
    int widthSpec = View.MeasureSpec.makeMeasureSpec(300, View.MeasureSpec.EXACTLY);
    int heightSpec = View.MeasureSpec.makeMeasureSpec(200, View.MeasureSpec.AT_MOST);
    wrapper.measure(widthSpec, heightSpec);
    assertEquals(300, wrapper.getMeasuredWidth());
    assertEquals(100, wrapper.getMeasuredHeight());
    wrapper.layout(0, 0, 300, 100);
    assertEquals(10, child.getView().getTop());
    assertEquals(100, child.getView().getBottom());

    child.setHeight(250);
    wrapper.requestLayout();
    wrapper.measure(widthSpec, heightSpec);
    assertEquals(200, wrapper.getMeasuredHeight());
    transferUI.removeChild(child);
    wrapper.requestLayout();
    wrapper.measure(widthSpec, heightSpec);
    assertEquals(0, wrapper.getMeasuredHeight());
  }

  @Test
  public void wrapperObservesExposureOnlyWhileAttached() {
    TestLynxContext context = createLynxContext(
        mock(LynxView.class), mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    context.mExposure = mock(UIExposure.class);
    UITransfer transferUI = createTransferUI(context);
    TransferWrapperView wrapper = new TransferWrapperView(context, transferUI);
    wrapper.onAttachedToWindow();
    verify(context.mExposure).requestCheckUI();
    clearInvocations(context.mExposure);
    wrapper.getViewTreeObserver().dispatchOnGlobalLayout();
    verify(context.mExposure).requestCheckUI();
    wrapper.onDetachedFromWindow();
    clearInvocations(context.mExposure);
    wrapper.getViewTreeObserver().dispatchOnGlobalLayout();
    verify(context.mExposure, never()).requestCheckUI();
    wrapper.onAttachedToWindow();
    verify(context.mExposure).requestCheckUI();
    wrapper.onDetachedFromWindow();
  }

  @Test
  public void onPropsUpdatedDispatchesCurrentDataset() {
    LynxView lynxView = mock(LynxView.class);
    TestLynxContext context =
        createLynxContext(lynxView, mock(EventEmitter.class), mock(TouchEventDispatcher.class));
    UITransfer transferUI = createTransferUI(context);
    transferUI.setTransferId("transfer");
    transferUI.onNodeReady();
    ArgumentCaptor<View> wrapperCaptor = ArgumentCaptor.forClass(View.class);
    verify(lynxView).dispatchTransferCreate(
        eq("transfer"), same(transferUI), wrapperCaptor.capture());
    JavaOnlyMap dataset = new JavaOnlyMap();
    dataset.putString("phase", "update");
    transferUI.setDataset(dataset);
    clearInvocations(lynxView);

    transferUI.onPropsUpdated();

    verify(lynxView).dispatchTransferDatasetUpdate(same(wrapperCaptor.getValue()), same(dataset));
  }
}

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui;

import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Z;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import android.animation.ValueAnimator;
import android.os.IBinder;
import android.view.View;
import androidx.test.annotation.UiThreadTest;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.animation.transition.TransitionAnimationManager.Transition;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.render.Renderer;
import com.lynx.tasm.behavior.ui.utils.TransformProps;
import com.lynx.tasm.behavior.ui.view.AndroidView;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.event.LynxCustomEvent;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.util.Collections;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.mockito.invocation.InvocationOnMock;
import org.mockito.stubbing.Answer;

public class LynxUITest {
  private LynxUI mUi;
  private LynxContext mContext;

  @Before
  public void setUp() throws Exception {
    mContext = TestingUtils.getLynxContext();
    mUi = mock(LynxUI.class);
  }

  @After
  public void tearDown() throws Exception {
    mContext = null;
    mUi = null;
  }

  @Test
  public void testTransformFrameKeepsPercentAndFullTurns() {
    float[] frames = {0, 0, 0, 0, 0, 0, 14, TRANSFORM_TRANSLATE, .5f, 1, 10, 0, 0, 0,
        TRANSFORM_ROTATE_Z, 450, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    float[] sample = new float[TransformProps.TRANSFORM_SIZE];
    int next = TransformProps.readAnimationFrame(frames, 0, sample);
    assertArrayEquals(new float[] {0, 10, 0, 0, 450, 1, 1, .5f, 0, 0}, sample, 0f);
    float[] target = {TRANSFORM_TRANSLATE, 0, 0, 0, 0, 0, 0, TRANSFORM_ROTATE_Z, 0, 0, 0, 0, 0, 0};
    assertArrayEquals(java.util.Arrays.copyOfRange(frames, 7, next),
        TransformProps.animationSnapshot(target, sample, 200, 100), 0f);
    assertEquals(frames.length, TransformProps.readAnimationFrame(frames, next, sample));
    assertArrayEquals(new float[] {0, 0, 0, 0, 0, 1, 1, 0, 0, 0}, sample, 0f);
  }

  @Test
  public void testIsVisible() {
    doCallRealMethod().when(mUi).isVisible();
    View view = mock(View.class);
    // mView is null
    assertFalse(mUi.isVisible());
    mUi.mView = view;
    when(view.getVisibility())
        .thenReturn(View.INVISIBLE)
        .thenReturn(View.GONE)
        .thenReturn(View.VISIBLE);
    assertFalse(mUi.isVisible());
    assertFalse(mUi.isVisible());
    when(view.getAlpha()).thenReturn(0f).thenReturn(1f);
    assertFalse(mUi.isVisible());
    when(view.isAttachedToWindow()).thenReturn(false).thenReturn(true);
    assertFalse(mUi.isVisible());
    assertTrue(mUi.isVisible());
    // check getWindowToken
    when(view.isAttachedToWindow()).thenAnswer(new Answer<Boolean>() {
      @Override
      public Boolean answer(InvocationOnMock invocation) throws Throwable {
        return view.getWindowToken() != null;
      }
    });
    assertFalse(mUi.isVisible());
    when(view.getWindowToken()).thenReturn(mock(IBinder.class));
    assertTrue(mUi.isVisible());
  }

  @Test
  public void testRoutedNegativeDelay() {
    EventEmitter events = mock(EventEmitter.class);
    LynxContext context = spy(mContext);
    doReturn(events).when(context).getEventEmitter();
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(context);
      ui.setEvents(Collections.singletonMap("transitioncancel", null));
      Transition fade = ui.prepareTransitionManager().transition(ui, false);
      assertTrue(fade.start(1, 1, opacity(0, 1), 1000, -250, result -> true));
      assertEquals(.25f, ui.getView().getAlpha(), .001f);
      animator(fade).setCurrentPlayTime(500);
      assertTrue(fade.start(1, 2, opacity(1, 0), 1000, -500, result -> true));
      assertEquals(.25f, ui.getView().getAlpha(), .001f);
      animator(fade).setCurrentPlayTime(750);
      ui.getTransitionAnimator().stopTransition(
          1, 2, false, true, false, (alpha, time, started) -> {
            assertEquals(.5f, alpha[0], .001f);
            assertEquals(250, time);
            assertTrue(started);
          });
      assertEquals(ui.getAlpha(), ui.getView().getAlpha(), .001f);
      verify(events).sendCustomEvent(argThat((LynxCustomEvent event)
                                                 -> "transitioncancel".equals(event.getName())
              && "opacity".equals(event.eventParams().get("animation_name"))
              && Double.valueOf(.5).equals(event.eventParams().get("elapsedTime"))));
    });
  }

  @Test
  public void testRoutedTransitionRestartsAfterViewReplacement() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition fade = ui.prepareTransitionManager().transition(ui, false);
      AtomicReference<Integer> result = new AtomicReference<>();
      assertTrue(fade.start(1, 1, opacity(0, 1), 1000, 0, r -> result.compareAndSet(null, r)));
      ui.mView = new AndroidView(mContext);
      animator(fade).setCurrentPlayTime(500);
      assertEquals(Integer.valueOf(Transition.DISCARDED), result.get());
      assertEquals(1f, ui.getView().getAlpha(), 0f);
      Transition next = ui.getTransitionAnimator().transition(ui, false);
      assertNotSame(fade, next);
      assertTrue(next.start(2, 1, opacity(0, 1), 1000, 0, r -> true));
      ui.getTransitionAnimator().onDestroy();
    });
  }

  @Test
  public void testRoutedOpacityDuringDelayAndReuse() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition fade = ui.prepareTransitionManager().transition(ui, false);
      AtomicReference<Integer> result = new AtomicReference<>();
      assertTrue(fade.start(1, 1, opacity(.2f, 1), 1000, 500, r -> result.compareAndSet(null, r)));
      ui.setAlpha(.8f);
      assertEquals(.2f, ui.getView().getAlpha(), .001f);
      ui.setSign(42, "view");
      assertEquals(Integer.valueOf(Transition.DISCARDED), result.get());
      assertEquals(.8f, ui.getView().getAlpha(), .001f);
    });
  }

  private static float[] opacity(float from, float to) {
    return new float[] {0, 0, 0, 0, 0, 0, from, 1, 0, 0, 0, 0, 0, to};
  }

  @Test
  public void testRoutedScaledRotationKeepsTurnsOnRetarget() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] track = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 14, TRANSFORM_SCALE, 2, 0, 2, 0, 0, 0,
          TRANSFORM_ROTATE_Z, 720, 0, 0, 0, 0, 0};
      assertTrue(move.start(1, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(750);
      assertEquals(540f, ui.getView().getRotation(), .001f);
      track[22] = -720; // Reverse the target while the first transition is running.
      assertTrue(move.start(2, 1, track, 1000, 0, result -> true));
      AtomicReference<float[]> start = new AtomicReference<>();
      ui.getTransitionAnimator().stopTransition(
          2, 1, false, true, false, (sample, time, started) -> start.set(sample));
      float[] expected = {
          TRANSFORM_SCALE, 1.75f, 0, 1.75f, 0, 0, 0, TRANSFORM_ROTATE_Z, 540, 0, 0, 0, 0, 0};
      assertArrayEquals(expected, start.get(), .001f);
      ui.getTransitionAnimator().stopTransition(2, 1, false, false, false, null);
    });
  }

  private static ValueAnimator animator(Transition transition) {
    try {
      Field field = Transition.class.getDeclaredField("animator");
      field.setAccessible(true);
      return (ValueAnimator) field.get(transition);
    } catch (ReflectiveOperationException e) {
      throw new AssertionError(e);
    }
  }

  private LynxUI createSpyLynxUI() {
    LynxUI realUI = new LynxUI(mContext) {};
    LynxUI ui = spy(realUI);
    ViewInfo info = mock(ViewInfo.class);
    ui.mViewInfo = info;

    View mockView = mock(View.class);
    ui.mView = mockView;
    return ui;
  }

  @Test
  public void testProcessViewInfo() {
    LynxUI ui = createSpyLynxUI();

    when(ui.getSkewX()).thenReturn(1.0f);
    when(ui.getSkewY()).thenReturn(2.0f);
    when(ui.getWidth()).thenReturn(3);
    when(ui.getHeight()).thenReturn(4);

    ui.processViewInfo();

    verify(ui, times(1)).beforeProcessViewInfo(ui.mViewInfo);
    verify(ui, times(1)).beforeDispatchProcessViewInfo(ui.mViewInfo);
    verify(ui, times(1)).dispatchProcessViewInfo();
    verify(ui, times(1)).afterDispatchProcessViewInfo(ui.mViewInfo);
    verify(ui, times(1)).afterProcessViewInfo(ui.mViewInfo);

    verify(ui.mViewInfo, times(1)).setSkewX(1.0f);
    verify(ui.mViewInfo, times(1)).setSkewY(2.0f);
    verify(ui.mViewInfo, times(1)).setClipPath(null);
    verify(ui.mViewInfo, times(1)).setWidth(3);
    verify(ui.mViewInfo, times(1)).setHeight(4);
  }

  @Test
  public void testDispatchProcessViewInfo() {
    LynxUI parentUI = createSpyLynxUI();

    when(parentUI.getSkewX()).thenReturn(1.0f);
    when(parentUI.getSkewY()).thenReturn(2.0f);
    when(parentUI.getWidth()).thenReturn(3);
    when(parentUI.getHeight()).thenReturn(4);

    LynxUI childUI0 = createSpyLynxUI();
    LynxUI childUI1 = createSpyLynxUI();
    LynxUI childUI2 = createSpyLynxUI();

    parentUI.mChildren.add(childUI0);
    parentUI.mChildren.add(childUI1);
    parentUI.mChildren.add(childUI2);
    parentUI.mDrawHead = childUI0;
    childUI0.mNextDrawUI = childUI1;
    childUI1.mNextDrawUI = childUI2;

    parentUI.dispatchProcessViewInfo();

    verify(parentUI, times(1)).processChildViewInfo(childUI0);
    verify(parentUI, times(1))
        .beforeProcessChildViewInfo(parentUI.mViewInfo, childUI0.getView(), 0);
    verify(parentUI, times(1)).afterProcessChildViewInfo(parentUI.mViewInfo, childUI0.getView(), 0);

    verify(parentUI, times(1)).processChildViewInfo(childUI1);
    verify(parentUI, times(1))
        .beforeProcessChildViewInfo(parentUI.mViewInfo, childUI1.getView(), 0);
    verify(parentUI, times(1)).afterProcessChildViewInfo(parentUI.mViewInfo, childUI1.getView(), 0);

    verify(parentUI, times(1)).processChildViewInfo(childUI2);
    verify(parentUI, times(1))
        .beforeProcessChildViewInfo(parentUI.mViewInfo, childUI2.getView(), 0);
    verify(parentUI, times(1)).afterProcessChildViewInfo(parentUI.mViewInfo, childUI2.getView(), 0);
  }

  @Test
  public void testGetOrCreateView() {
    UIView ui = new UIView(mContext);
    assertNotNull(ui.getView());

    mContext.markFallbackProcess(true);
    mContext.setUIBodyView(new UIBody.UIBodyView(mContext));
    View view = new AndroidView(mContext);
    mContext.getUIBodyView().registerViewAccordingToNodeIndex(1, view);
    UIView fallbackUI = new UIView(mContext, new UIParams(1, 1, false, "", null, null, null));
    assertEquals(fallbackUI.getView(), view);
  }

  private UIView propertyView() {
    mContext = spy(mContext);
    when(mContext.canSkipViewInvalidate()).thenReturn(true);
    mContext.setUIBody(TestingUtils.getUIBody(mContext));
    UIView ui = new UIView(mContext) {};
    ui.mView = mock(AndroidView.class);
    when(ui.mView.isHardwareAccelerated()).thenReturn(true);
    return ui;
  }

  private JavaOnlyMap transformProps(int type) {
    JavaOnlyMap props = new JavaOnlyMap();
    props.putArray(PropsConstants.TRANSFORM,
        JavaOnlyArray.of(JavaOnlyArray.of(type, 12.0, 0, 0.0, 0, 0.0, 0)));
    return props;
  }

  @Test
  @UiThreadTest
  public void viewPropertiesSkipOnlyTheBatchRedraw() {
    UIView ui = propertyView();
    JavaOnlyMap props = transformProps(StyleConstants.TRANSFORM_TRANSLATE_X);
    props.putArray(PropsConstants.TRANSFORM_ORIGIN, JavaOnlyArray.of(8.0, 0, 9.0, 0));
    props.putDouble(PropsConstants.OPACITY, 0.5);
    ui.updateProperties(new StylesDiffMap(props));
    ui.onNodeReady();
    verify(ui.mView).setAlpha(0.5f);
    verify(ui.mView).setPivotX(8f);
    verify(ui.mView).setTranslationX(12f);
    verify(ui.mView, never()).invalidate();

    ui.getBackgroundManager().setTransform(ui.getTransformRaws());
    verify(ui.mView).invalidate();
    clearInvocations(ui.mView);
    props.putString(PropsConstants.TEST_TAG, "mixed");
    ui.updateProperties(new StylesDiffMap(props));
    verify(ui.mView).invalidate();
  }

  @Test
  @UiThreadTest
  public void opacityDoesNotReplacePendingTransformDecision() {
    UIView ui = propertyView();
    JavaOnlyMap transform = transformProps(TRANSFORM_ROTATE_Z);
    JavaOnlyMap opacity = new JavaOnlyMap();
    opacity.putDouble(PropsConstants.OPACITY, 0.5);
    ui.updateProperties(new StylesDiffMap(transform));
    ui.updateProperties(new StylesDiffMap(opacity));
    ui.onNodeReady();
    verify(ui.mView, never()).invalidate();

    ui.setTransform(transform.getArray(PropsConstants.TRANSFORM));
    ui.updateProperties(new StylesDiffMap(opacity));
    ui.onNodeReady();
    verify(ui.mView).invalidate();
  }

  @Test
  @UiThreadTest
  public void redrawsCanvasWhenSkewIsAppliedOrRemoved() {
    UIView ui = propertyView();
    for (int type : new int[] {StyleConstants.TRANSFORM_SKEW_X, TRANSFORM_ROTATE_Z}) {
      clearInvocations(ui.mView);
      ui.updateProperties(new StylesDiffMap(transformProps(type)));
      ui.onNodeReady();
      verify(ui.mView, atLeastOnce()).invalidate();
    }
    assertEquals(0f, ui.getSkewX(), 0f);
  }

  @Test
  @UiThreadTest
  public void opacityRespectsRenderingModeAndSwitch() {
    UIView ui = propertyView();
    JavaOnlyMap map = new JavaOnlyMap();
    map.putDouble(PropsConstants.OPACITY, 0.5);
    StylesDiffMap opacity = new StylesDiffMap(map);
    ui.updateProperties(opacity);
    verify(ui.mView, never()).invalidate();
    when(ui.mView.getLayerType()).thenReturn(View.LAYER_TYPE_SOFTWARE);
    ui.updateProperties(opacity);
    when(ui.mView.getLayerType()).thenReturn(View.LAYER_TYPE_NONE);
    when(ui.mView.getRenderer()).thenReturn(mock(Renderer.class));
    ui.updateProperties(opacity);
    when(ui.mView.getRenderer()).thenReturn(null);
    when(mContext.canSkipViewInvalidate()).thenReturn(false);
    ui.updateProperties(opacity);
    verify(ui.mView, times(3)).invalidate();
  }
}

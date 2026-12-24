// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui;

import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_MATRIX;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_MATRIX_3d;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_X;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Y;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_ROTATE_Z;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_SCALE;
import static com.lynx.tasm.behavior.StyleConstants.TRANSFORM_TRANSLATE;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import android.animation.ValueAnimator;
import android.os.IBinder;
import android.view.View;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.animation.AnimationConstant;
import com.lynx.tasm.animation.keyframe.KeyframeManager;
import com.lynx.tasm.animation.transition.TransitionAnimationManager;
import com.lynx.tasm.animation.transition.TransitionAnimationManager.Transition;
import com.lynx.tasm.behavior.LynxContext;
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
  public void testRoutedOpacityRetargetAndHold() {
    EventEmitter events = mock(EventEmitter.class);
    LynxContext context = spy(mContext);
    doReturn(events).when(context).getEventEmitter();
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(context);
      ui.setEvents(Collections.singletonMap("transitioncancel", null));
      Transition transition = ui.prepareTransitionManager().transition(ui, false);
      assertTrue(transition.start(1, 1, opacity(0, 1), 1000, 100, result -> true));
      ui.setLayoutAnimationCreateDuration(100);
      ui.setAlpha(1f);
      ui.setWidth(100);
      ui.getLayoutAnimator().applyLayoutUpdate(
          ui, 0, 0, 120, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, new android.graphics.Rect());
      assertEquals(0f, ui.getView().getAlpha(), 0f);
      animator(transition).setCurrentPlayTime(350);
      ui.setAlpha(0.8f);
      assertTrue(transition.start(1, 2, opacity(1, 0.8f), 1000, 0, result -> true));
      verify(events).sendCustomEvent(
          argThat(event -> Double.valueOf(0.25).equals(event.eventParams().get("elapsedTime"))));
      transition.stop(1, 1, true, false, false, null);
      transition.stop(
          1, 2, false, false, false, (alpha, time, started) -> assertEquals(0.25f, alpha[0], 0f));
      ui.setAlpha(0.5f);
      assertEquals(0.25f, ui.getView().getAlpha(), 0f);
      transition.stop(1, 2, false, false, false, null);
      assertEquals(0.5f, ui.getView().getAlpha(), 0f);
    });
  }

  @Test
  public void testRoutedOpacityTimelineHandoff() {
    EventEmitter events = mock(EventEmitter.class);
    LynxContext context = spy(mContext);
    doReturn(events).when(context).getEventEmitter();
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(context);
      ui.setEvents(Collections.singletonMap("transitioncancel", null));
      Transition transition = ui.prepareTransitionManager().transition(ui, false);
      for (long sample : new long[] {699, 700, 850}) {
        assertTrue(transition.start(sample, 1, opacity(0, 1), 300, 700, result -> true));
        animator(transition).setCurrentPlayTime(sample);
        assertEquals(sample == 850 ? 0.5f : 0f, ui.getView().getAlpha(), 0.001f);
        transition.stop(sample, 1, false, true, false, (alpha, time, started) -> {
          assertEquals(sample, time);
          assertEquals(sample >= 700, started);
        });
        assertFalse(ui.hasRoutedOpacity());
      }
      verify(events, never()).sendCustomEvent(any(LynxCustomEvent.class));
      transition.stop(850, 1, true, false, false, null);
      transition.stop(850, 1, true, false, false, null);
      verify(events).sendCustomEvent(any(LynxCustomEvent.class));
    });
  }

  @Test
  public void testRoutedNegativeDelay() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = spy(new UIView(mContext));
      Transition fade = ui.prepareTransitionManager().transition(ui, false);
      assertTrue(fade.start(1, 1, opacity(0, 1), 1000, -250, result -> true));
      assertEquals(.25f, ui.getView().getAlpha(), .001f);
      verify(ui).sendRoutedEvent("transitionstart", "opacity", true, 250);
      animator(fade).setCurrentPlayTime(500);
      assertTrue(fade.start(1, 2, opacity(1, 0), 1000, -500, result -> true));
      verify(ui).sendRoutedEvent("transitioncancel", "opacity", true, 500);
      assertEquals(.25f, ui.getView().getAlpha(), .001f);
      animator(fade).setCurrentPlayTime(750);
      fade.stop(1, 2, false, true, false, (alpha, time, started) -> {
        assertEquals(.5f, alpha[0], .001f);
        assertEquals(250, time);
        assertTrue(started);
      });
      assertTrue(fade.start(2, 1, opacity(0, 1), 1000, -1200, result -> true));
      verify(ui).sendRoutedEvent("transitionstart", "opacity", true, 1000);
      verify(ui).sendRoutedEvent("transitionend", "opacity", true, 1000);
      assertFalse(ui.hasRoutedOpacity());
    });
  }

  @Test
  public void testRoutedOpacityBoundsAndCleanup() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      for (int i = 0; i < 2; i++) {
        Transition transition = ui.prepareTransitionManager().transition(ui, false);
        float expected = i;
        float y = i == 0 ? -1f : 2f;
        assertTrue(transition.start(i + 1, 1,
            new float[] {0, AnimationConstant.INTERCEPTOR_CUBIC_BEZIER, .33f, y, .67f, y, 0, 1, 0,
                0, 0, 0, 0, 1},
            1000, 0, result -> true));
        animator(transition).setCurrentPlayTime(500);
        assertEquals(expected, ui.getView().getAlpha(), 0f);
        transition.stop(i + 1, 1, false, false, false,
            (alpha, time, started) -> assertEquals(expected, alpha[0], 0f));
        ui.onListCellPrepareForReuse("next", null);
        assertFalse(ui.getTransitionAnimator().hasRoutedTransitions());
        assertFalse(transition.start(10, 1, opacity(0, 1), 1000, 0, result -> true));
      }
    });
  }

  @Test
  public void testRoutedOpacityReleasesPlaybackOnce() {
    AtomicReference<Integer> completed = new AtomicReference<>();
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      mUi = new UIView(mContext);
      Transition transition = mUi.prepareTransitionManager().transition(mUi, false);
      TransitionAnimationManager.Completion complete = result -> {
        assertNull(completed.getAndSet(result));
        return true;
      };
      assertTrue(transition.start(1, 1, opacity(0, 1), 1000, 0, complete));
      animator(transition).end();
      assertEquals(Transition.FINISHED, completed.getAndSet(null).intValue());
      assertTrue(transition.start(2, 1, opacity(1, 0), 1000, 10000, complete));
      assertTrue(mUi.prepareKeyframeManager().applyKeyframe(
          3, 1, "move", null, transform(), 1000, 0, 1, 0, 0, true, 500, (event, active) -> false));
      assertEquals(40f, mUi.getView().getTranslationX(), 0f);
    });
    View oldView = mUi.getView();
    mUi.detachWithViewInfo(null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      assertFalse(mUi.hasRoutedOpacity());
      assertEquals(Transition.DISCARDED, completed.get().intValue());
      assertEquals(0f, oldView.getTranslationX(), 0f);
    });
  }

  @Test
  public void testRoutedTimelineHoldCancelsOnce() {
    EventEmitter events = mock(EventEmitter.class);
    LynxContext context = spy(mContext);
    doReturn(events).when(context).getEventEmitter();
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(context);
      ui.setEvents(Collections.singletonMap("transitioncancel", null));
      Transition transition = ui.prepareTransitionManager().transition(ui, true);
      assertTrue(transition.start(1, 1, transform(), 1000, 0, result -> true));
      transition.stop(1, 1, false, true, true, (values, time, started) -> {});
      verify(events, never()).sendCustomEvent(any(LynxCustomEvent.class));
      transition.stop(1, 1, true, false, false, null);
      transition.stop(1, 1, true, false, false, null);
      verify(events).sendCustomEvent(any(LynxCustomEvent.class));
    });
  }

  private static float[] opacity(float from, float to) {
    return new float[] {0, 0, 0, 0, 0, 0, from, 1, 0, 0, 0, 0, 0, to};
  }

  private static float[] transform() {
    return transform(TRANSFORM_ROTATE_Z, 0, 0);
  }

  private static float[] transform(int axis, float x, float y) {
    // none -> translate(80px, 20px) translate(x%, y%) rotate(90deg) scale(2, 3)
    return new float[] {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 28, TRANSFORM_TRANSLATE, 80, 0, 20,
        0, 0, 0, TRANSFORM_TRANSLATE, x, 1, y, 1, 0, 0, axis, 90, 0, 0, 0, 0, 0, TRANSFORM_SCALE, 2,
        0, 3, 0, 0, 0};
  }

  @Test
  public void testRoutedDelayedTransformSegment() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      ui.updateLayoutSize(200, 80);
      KeyframeManager manager = ui.prepareKeyframeManager();
      // Hold until 50%, then apply steps(4, end) to the remaining interval.
      float[] track = {0, 0, 0, 0, 0, 0, 0, .5f, AnimationConstant.INTERCEPTOR_STEPS, 2, 4, 0, 0, 0,
          1, 0, 0, 0, 0, 0, 14, TRANSFORM_TRANSLATE, .5f, 1, 0, 0, 0, 0, TRANSFORM_ROTATE_Z, 360, 0,
          0, 0, 0, 0};
      assertTrue(manager.applyKeyframe(
          1, 1, "steps", null, track, 1000, 0, 1, 0, 1, true, 820, (event, active) -> true));
      assertEquals(50f, ui.getView().getTranslationX(), .001f);
      assertEquals(180f, ui.getView().getRotation(), .001f);
      manager.stopKeyframe(1, 1, false);
    });
  }

  @Test
  public void testRoutedRotationWithConstantTranslation() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      KeyframeManager manager = ui.prepareKeyframeManager();
      float[] track = {0, 0, 0, 0, 0, 0, 7, TRANSFORM_TRANSLATE, 0, 0, 25, 0, 0, 0, 1, 0, 0, 0, 0,
          0, 21, TRANSFORM_TRANSLATE, 0, 0, 25, 0, 0, 0, TRANSFORM_ROTATE_Z, 450, 0, 0, 0, 0, 0,
          TRANSFORM_SCALE, 2, 0, 3, 0, 0, 0};
      assertTrue(manager.applyKeyframe(
          1, 1, "ordered", null, track, 1000, 0, 1, 0, 1, true, 500, (event, active) -> true));
      assertEquals(225f, ui.getView().getRotation(), .001f);
      assertEquals(25f, ui.getView().getTranslationY(), .001f);
      assertEquals(1.5f, ui.getView().getScaleX(), .001f);
      assertEquals(2f, ui.getView().getScaleY(), .001f);
      manager.stopKeyframe(1, 1, false);
      float[] fixed = {0, 0, 0, 0, 0, 0, 7, TRANSFORM_SCALE, 2, 0, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 7,
          TRANSFORM_SCALE, 2, 0, 3, 0, 0, 0};
      assertTrue(manager.applyKeyframe(
          2, 1, "fixed", null, fixed, 1000, 0, 1, 0, 1, true, 500, (event, active) -> true));
      assertEquals(3f, ui.getView().getScaleY(), 0f);
      manager.stopKeyframe(2, 1, false);
      assertEquals(1f, ui.getView().getScaleY(), 0f);
    });
  }

  @Test
  public void testRoutedTransformChangesComponents() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] track = {0, 0, 0, 0, 0, 0, 7, TRANSFORM_TRANSLATE, 80, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0,
          0, 7, TRANSFORM_ROTATE_Z, 90, 0, 0, 0, 0, 0};
      assertTrue(move.start(1, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      assertTrue(move.start(2, 1, transform(TRANSFORM_ROTATE_X, 0, 0), 1000, 0, result -> true));
      assertEquals(40f, ui.getView().getTranslationX(), 0f);
      assertEquals(45f, ui.getView().getRotation(), 0f);
      move.stop(2, 1, false, true, false, (sample, time, started) -> {
        assertEquals(TRANSFORM_MATRIX_3d, (int) sample[0]);
        assertEquals(Math.sin(Math.PI / 4), sample[2], .0001);
        assertEquals(40f, sample[13], 0f);
        assertEquals(45f, sample[19], 0f);
      });
      move.stop(2, 1, false, false, false, null);
    });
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
      move.stop(2, 1, false, true, false, (sample, time, started) -> start.set(sample));
      float[] expected = {
          TRANSFORM_SCALE, 1.75f, 0, 1.75f, 0, 0, 0, TRANSFORM_ROTATE_Z, 540, 0, 0, 0, 0, 0};
      assertArrayEquals(expected, start.get(), .001f);
      move.stop(2, 1, false, false, false, null);
    });
  }

  @Test
  public void testRoutedMultiAxisRotationHandoff() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] track = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 21, TRANSFORM_ROTATE_X, 360, 0, 0, 0,
          0, 0, TRANSFORM_ROTATE_X, 180, 0, 0, 0, 0, 0, TRANSFORM_ROTATE_Y, -900, 0, 0, 0, 0, 0};
      assertTrue(move.start(1, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      AtomicReference<float[]> sample = new AtomicReference<>();
      move.stop(1, 1, false, false, false, (value, time, started) -> sample.set(value));
      float[] expected = {TRANSFORM_ROTATE_X, 270, 0, 0, 0, 0, 0, TRANSFORM_ROTATE_X, 0, 0, 0, 0, 0,
          0, TRANSFORM_ROTATE_Y, -450, 0, 0, 0, 0, 0};
      assertArrayEquals(expected, sample.get(), .001f);
      move.stop(1, 1, false, false, false, null);
    });
  }

  @Test
  public void testRoutedMatrix3dSnapshot() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] track = {0, 0, 0, 0, 0, 0, 17, TRANSFORM_MATRIX, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
          0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 17, TRANSFORM_MATRIX_3d, 3, 0, 0, 0, 0, 0, 2, 0, 0, -1, 0,
          0, 20, -10, 40, 1};
      assertTrue(move.start(1, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      assertEquals(2f, ui.getView().getScaleX(), 0f);
      assertEquals(10f, ui.getView().getTranslationX(), 0f);
      assertEquals(45f, ui.getView().getRotationX(), 0f);
      assertEquals(20f, ui.getView().getTranslationZ(), 0f);
      move.stop(1, 1, false, false, false, (sample, time, started) -> {
        assertEquals(TRANSFORM_MATRIX_3d, (int) sample[0]);
        assertEquals(1.5 * Math.cos(Math.PI / 4), sample[6], 0.0001);
        assertEquals(1.5 * Math.sin(Math.PI / 4), sample[7], 0.0001);
        assertEquals(-5f, sample[14], 0f);
        assertEquals(20f, sample[15], 0f);
      });
      move.stop(1, 1, false, false, false, null);
      View target = ui.getView();
      assertEquals(0f, target.getTranslationZ(), 0f);
      assertTrue(move.start(2, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      ui.mView = null;
      move.stop(2, 1, false, false, false, null);
      assertEquals(0f, target.getTranslationZ(), 0f);
    });
  }

  @Test
  public void testRoutedPercentRetargetAndResize() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      ui.updateLayoutSize(200, 80);
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] track = transform(TRANSFORM_ROTATE_Z, .5f, -.25f);
      assertTrue(move.start(1, 1, track, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      assertEquals(90f, ui.getView().getTranslationX(), 0f);
      assertEquals(0f, ui.getView().getTranslationY(), 0f);
      assertTrue(move.start(2, 1, transform(), 1000, 100, result -> true));
      ui.updateLayoutSize(400, 160);
      ui.onAnimationNodeReady();
      assertEquals(140f, ui.getView().getTranslationX(), 0f);
      assertEquals(-10f, ui.getView().getTranslationY(), 0f);
      move.stop(2, 1, false, true, false, (start, time, started) -> {
        assertEquals(40f, start[1], 0f);
        assertEquals(.25f, start[8], 0f);
        assertEquals(1f, start[9], 0f);
      });
    });
  }

  @Test
  public void testRoutedSteps() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      Transition fade = ui.prepareTransitionManager().transition(ui, false);
      float[] alpha = opacity(0, 1);
      alpha[1] = AnimationConstant.INTERCEPTOR_STEPS;
      alpha[2] = 1; // jump-start
      alpha[3] = 4;
      assertTrue(fade.start(1, 1, alpha, 1000, 100, result -> true));
      assertEquals(0f, ui.getView().getAlpha(), 0f);
      animator(fade).setCurrentPlayTime(100);
      assertEquals(.25f, ui.getView().getAlpha(), 0f);
      fade.stop(1, 1, false, false, false, null);

      KeyframeManager manager = ui.prepareKeyframeManager();
      float[] halfway = {.75f, .5f, .6f, 2f / 3};
      for (int i = 0; i < halfway.length; i++) {
        float[] move = transform();
        move[1] = AnimationConstant.INTERCEPTOR_STEPS;
        move[2] = i + 1;
        move[3] = 4;
        assertTrue(manager.applyKeyframe(2, 2 * i + 1, "move", null, move, 1000, 0, 1, 0, 1, true,
            500, (event, active) -> true));
        assertEquals(80 * halfway[i], ui.getView().getTranslationX(), .001f);
        assertEquals(90 * halfway[i], ui.getView().getRotation(), .001f);
        assertEquals(1 + 2 * halfway[i], ui.getView().getScaleY(), .001f);
        assertTrue(manager.applyKeyframe(2, 2 * i + 2, "move", null, null, 1000, 0, 1, 0, 1, true,
            1000, (event, active) -> true));
        assertEquals(80f, ui.getView().getTranslationX(), 0f);
      }
      manager.stopKeyframe(2, 8, false);
    });
  }

  @Test
  public void testRoutedRotationAxisFollowsVisibleEffect() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      View view = ui.getView();
      Transition move = ui.prepareTransitionManager().transition(ui, true);
      float[] x = transform(TRANSFORM_ROTATE_X, 0, 0);
      assertTrue(move.start(1, 1, x, 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      assertEquals(45f, view.getRotationX(), 0f);
      KeyframeManager manager = ui.prepareKeyframeManager();
      float[] y = transform(TRANSFORM_ROTATE_Y, 0, 0);
      assertTrue(manager.applyKeyframe(
          2, 1, "turn", null, y, 1000, 0, 1, 0, 1, true, 250, (event, active) -> true));
      assertEquals(0f, view.getRotationX(), 0f);
      assertEquals(22.5f, view.getRotationY(), 0f);
      assertEquals(20f, view.getTranslationX(), 0f);
      assertEquals(1.25f, view.getScaleX(), 0f);
      manager.stopKeyframe(2, 1, false);
      assertEquals(0f, view.getRotationY(), 0f);
      assertEquals(45f, view.getRotationX(), 0f);
      move.stop(1, 1, false, false, false, null);
      assertEquals(0f, view.getRotationX(), 0f);
    });
  }

  @Test
  public void testRoutedTransformAndOpacityAreIndependent() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      TransitionAnimationManager manager = ui.prepareTransitionManager();
      Transition move = manager.transition(ui, true);
      Transition fade = manager.transition(ui, false);
      assertTrue(move.start(1, 1, transform(), 1000, 0, result -> true));
      assertTrue(fade.start(2, 1, opacity(0, 1), 1000, 0, result -> true));
      animator(move).setCurrentPlayTime(500);
      animator(fade).setCurrentPlayTime(250);
      View view = ui.getView();
      assertEquals(40f, view.getTranslationX(), 0f);
      assertEquals(45f, view.getRotation(), 0f);
      assertEquals(1.5f, view.getScaleX(), 0f);
      manager.stopTransition(1, 1, false, true, true, (start, time, started) -> {
        assertEquals(0, start.length);
        assertEquals(500, time);
        assertTrue(started);
      });
      assertEquals(40f, view.getTranslationX(), 0f);
      manager.stopTransition(1, 1, false, false, false, null);
      assertEquals(0f, view.getTranslationX(), 0f);
      assertEquals(0.25f, view.getAlpha(), 0f);
      assertTrue(move.start(3, 1, transform(), 1000, 0, result -> true));
      animator(move).end();
      move.stop(3, 1, false, false, false, (end, time, started) -> {
        assertEquals(28, end.length);
        assertEquals(80f, end[1], 0f);
      });
      manager.disposeRoutedTransitions();
    });
  }

  @Test
  public void testRoutedKeyframeReverseAndSeek() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      KeyframeManager manager = ui.prepareKeyframeManager();
      float[] alpha = {0, 0, 0, 0, 0, 0, .2f, .5f, AnimationConstant.INTERCEPTOR_CUBIC_BEZIER, .42f,
          0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 1};
      KeyframeManager.Playback playback = (event, active) -> true;
      // Reverse the timeline before applying the second interval's ease-in.
      assertTrue(
          manager.applyKeyframe(1, 1, "fade", alpha, null, 1000, -250, 2, 1, 1, true, 0, playback));
      assertEquals(.315f, ui.getView().getAlpha(), .004f);
      assertTrue(manager.applyKeyframe(
          1, 2, "fade", null, null, 1000, -250, 2, 1, 1, true, 500, playback));
      assertEquals(.1f, ui.getView().getAlpha(), .001f);
      manager.stopKeyframe(1, 2, false);
      assertEquals(1f, ui.getView().getAlpha(), 0f);
    });
  }

  @Test
  public void testRoutedKeyframeReuseOrderAndRelease() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      UIView ui = new UIView(mContext);
      KeyframeManager manager = ui.prepareKeyframeManager();
      int[] releases = {0};
      KeyframeManager.Playback playback = (event, active) -> {
        if (event == KeyframeManager.Playback.RELEASE) {
          releases[0]++;
        }
        return false;
      };
      float[] alpha = {0, 0, 0, 0, 0, 0, 0, .5f, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0};
      assertTrue(manager.applyKeyframe(
          3, 1, "both", alpha, transform(), 1000, 100, 2, 2, 3, true, 350, playback));
      View view = ui.getView();
      assertEquals(.5f, view.getAlpha(), 0f);
      assertEquals(20f, view.getTranslationX(), 0f);
      ui.onListCellPrepareForReuse("same", null);
      assertFalse(ui.hasRoutedOpacity());
      assertEquals(1, releases[0]);
      manager = ui.prepareKeyframeManager();
      assertTrue(manager.applyKeyframe(
          3, 2, "both", null, null, 1000, 100, 2, 2, 3, true, 1350, playback));
      assertEquals(60f, view.getTranslationX(), 0f);
      assertTrue(manager.applyKeyframe(
          4, 1, "top", opacity(0, 1), null, 1000, 0, 1, 0, 1, true, 1000, playback));
      manager.stopKeyframe(3, 1, true);
      assertEquals(1f, view.getAlpha(), 0f);
      manager.stopKeyframe(4, 1, false);
      assertEquals(.5f, view.getAlpha(), 0f);
      manager.stopKeyframe(3, 2, true);
      assertEquals(3, releases[0]);
      assertTrue(manager.applyKeyframe(
          5, 1, "expired", opacity(0, 1), null, 1000, 0, 1, 0, 0, false, 1100, playback));
      assertFalse(ui.hasAnimationRunning());
      manager.stopKeyframe(5, 1, false);
      assertEquals(1f, view.getAlpha(), 0f);
      assertEquals(0f, view.getTranslationX(), 0f);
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
}

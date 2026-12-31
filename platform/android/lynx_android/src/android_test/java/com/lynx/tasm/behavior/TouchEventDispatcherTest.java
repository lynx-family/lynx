// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.times;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.verifyNoInteractions;

import android.graphics.Matrix;
import android.graphics.PointF;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.DynamicFromArray;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.tasm.EventEmitter.LynxEventReporter;
import com.lynx.tasm.LynxEventEmitter;
import com.lynx.tasm.LynxTemplateRender;
import com.lynx.tasm.behavior.event.EventTarget;
import com.lynx.tasm.behavior.event.EventTargetBase;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.view.AndroidView;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.event.LynxEventDetail;
import com.lynx.tasm.event.LynxTouchEvent;
import com.lynx.tasm.gesture.arena.GestureArenaManager;
import com.lynx.tasm.gesture.detector.GestureDetector;
import com.lynx.tasm.gesture.handler.GestureConstants;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.FutureTask;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.mockito.ArgumentCaptor;

public class TouchEventDispatcherTest {
  private LynxContext mContext;
  private LynxUIOwner mOwner;
  private TouchEventDispatcher mDispatcher;
  private UIBody mRootUI;

  public static class MockEventTarget implements EventTarget {
    public int mSign;
    public Map<String, EventsListener> mEvents;

    MockEventTarget(int sign) {
      mSign = sign;
    }

    @Override
    public int getSign() {
      return mSign;
    }

    @Override
    public int getPseudoStatus() {
      return 0;
    }

    @Override
    public int getGestureArenaMemberId() {
      return 0;
    }

    @Override
    public EventTarget parent() {
      return null;
    }

    @Override
    public EventTarget hitTest(float x, float y) {
      return null;
    }

    @Override
    public EventTarget hitTest(float x, float y, boolean ignoreUserInteraction) {
      return null;
    }

    @Override
    public boolean containsPoint(float x, float y) {
      return true;
    }
    @Override
    public boolean containsPoint(float x, float y, boolean ignoreUserInteraction) {
      return true;
    }

    @Override
    public Map<String, EventsListener> getEvents() {
      return mEvents;
    }

    @Override
    public Map<Integer, GestureDetector> getGestureDetectorMap() {
      return null;
    }

    @Override
    public Matrix getTransformMatrix() {
      return null;
    }

    @Override
    public boolean isUserInteractionEnabled() {
      return true;
    }

    @Override
    public boolean ignoreFocus() {
      return false;
    }

    @Override
    public boolean isFocusable() {
      return false;
    }

    @Override
    public boolean isScrollable() {
      return false;
    }

    @Override
    public boolean isClickable() {
      return true;
    }

    @Override
    public boolean isLongClickable() {
      return true;
    }

    @Override
    public boolean enableTouchPseudoPropagation() {
      return true;
    }

    @Override
    public void onPseudoStatusChanged(int preStatus, int currentStatus) {}

    @Override
    public void onFocusChanged(boolean hasFocus, boolean isFocusTransition) {}

    @Override
    public void onResponseChain() {}

    @Override
    public void offResponseChain() {}

    @Override
    public boolean isOnResponseChain() {
      return true;
    }

    @Override
    public boolean consumeSlideEvent(float angle) {
      return false;
    }

    @Override
    public boolean hasConsumeSlideEventAngles() {
      return false;
    }

    @Override
    public boolean blockNativeEvent(MotionEvent ev) {
      return false;
    }

    @Override
    public boolean dispatchEvent(LynxEventDetail event) {
      return false;
    }

    @Override
    public boolean dispatchTouch(MotionEvent ev) {
      return true;
    }

    @Override
    public boolean eventThrough(float x, float y) {
      return false;
    }

    @Override
    public PointerEventsValue pointerEvents() {
      return PointerEventsValue.Auto;
    }

    @Override
    public PanInterceptDirection panInterceptDirection() {
      return PanInterceptDirection.None;
    }

    @Override
    public PanInterceptScope panInterceptScope() {
      return PanInterceptScope.None;
    }

    @Override
    public void setPanInterceptSelf(boolean panInterceptSelf) {}

    @Override
    public void setPanInterceptAncestors(boolean panInterceptAncestors) {}

    @Override
    public void setPanInterceptDescendants(boolean panInterceptDescendants) {}

    @Override
    public EventTargetBase parentResponder() {
      return null;
    }

    @Override
    public ReadableMap getDataset() {
      return null;
    }

    @Override
    public EventTarget getParentLynxPageUI() {
      return null;
    }

    @Override
    public void setParentLynxPageUI(EventTarget parentLynxPageUI) {}

    @Override
    public HashMap<String, EventTarget> getChildrenLynxPageUI() {
      return null;
    }

    @Override
    public void setChildrenLynxPageUI(HashMap<String, EventTarget> childrenLynxPageUI) {}

    @Override
    public EventTarget getRootLynxPageUI() {
      return null;
    }

    @Override
    public void setEventID(long eventID) {}

    @Override
    public void startEventCapture(long eventID) {}

    @Override
    public void onEventCapture(boolean isCapture, long eventID) {}

    @Override
    public void startEventBubble(long eventID) {}

    @Override
    public void onEventBubble(boolean isCapture, long eventID) {}

    @Override
    public void startEventFire(boolean isStop, long eventID) {}

    @Override
    public void onEventFire(boolean isStop, long eventID) {}
  }

  @Test
  public void testShouldCollectCurrentTargetPoint() {
    MockEventTarget target = new MockEventTarget(1);
    MockEventTarget ancestor = new MockEventTarget(2);

    assertFalse(TouchEventDispatcher.shouldCollectCurrentTargetPoint(target, "tap"));
    assertFalse(TouchEventDispatcher.shouldCollectCurrentTargetPoint(ancestor, "tap"));

    target.mEvents = new HashMap<>();
    target.mEvents.put("tap", new EventsListener("tap", "bindEvent", "onTap", null, null));
    assertTrue(TouchEventDispatcher.shouldCollectCurrentTargetPoint(target, "tap"));
    target.mEvents.put(
        "tap", new EventsListener("tap", "global-bindEvent", "onGlobalTap", null, null));
    assertFalse(TouchEventDispatcher.shouldCollectCurrentTargetPoint(target, "tap"));
    target.mEvents.put(
        "tap", new EventsListener("tap", null, null, "global-bindEvent", "onGlobalTap"));
    assertFalse(TouchEventDispatcher.shouldCollectCurrentTargetPoint(target, "tap"));
    target.mEvents.put(
        "tap", new EventsListener("tap", "global-bindEvent", "onGlobalTap", "bindEvent", "onTap"));
    assertTrue(TouchEventDispatcher.shouldCollectCurrentTargetPoint(target, "tap"));

    ancestor.mEvents = new HashMap<>();
    ancestor.mEvents.put("tap", new EventsListener("tap", "bindEvent", "onTap", null, null));
    assertTrue(TouchEventDispatcher.shouldCollectCurrentTargetPoint(ancestor, "tap"));
    assertFalse(TouchEventDispatcher.shouldCollectCurrentTargetPoint(ancestor, "click"));
  }

  private static class MockGestureArenaManager extends GestureArenaManager {
    private boolean mHasActivePlatformGesture;

    void setHasActivePlatformGesture(boolean hasActive) {
      mHasActivePlatformGesture = hasActive;
    }

    @Override
    public boolean hasActivePlatformGesture() {
      return mHasActivePlatformGesture;
    }
  }

  @Before
  public void setUp() throws Exception {
    try {
      mContext = TestingUtils.getLynxContext();
      UIBody.UIBodyView view = new UIBody.UIBodyView(mContext);
      LynxTemplateRender renderer = mock(LynxTemplateRender.class);
      mContext.setEventEmitter(new LynxEventEmitter(renderer.getEngineProxy()));
      mOwner = new LynxUIOwner(mContext, null, view);
      mRootUI = new UIBody(mContext, new UIBody.UIBodyView(mContext));
      mDispatcher = new TouchEventDispatcher(mOwner);
    } catch (Throwable e) {
      e.printStackTrace();
    }
  }

  @After
  public void tearDown() throws Exception {
    try {
      mContext = null;
      mOwner = null;
      mDispatcher = null;
    } catch (Throwable e) {
      e.printStackTrace();
    }
  }

  @Test
  public void testOnActionMove() {
    try {
      LinkedList<EventTarget> pre = new LinkedList<>();
      for (int i = 0; i < 10; ++i) {
        pre.add(new MockEventTarget(i));
      }

      Field field = mDispatcher.getClass().getDeclaredField("mActiveUIList");
      field.setAccessible(true);
      field.set(mDispatcher, pre);

      MockEventTarget newTarget = new MockEventTarget(11);

      MotionEvent ev = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_MOVE, 100, 100, 0);
      mDispatcher.onActionMove(ev, newTarget);

      assertEquals(0, ((LinkedList) field.get(mDispatcher)).size(), 0);
    } catch (Throwable e) {
      e.printStackTrace();
      assertEquals(1, 0, 0);
    }
  }

  @Test
  public void testTouchEndKeepsOriginalTargetAfterMovingAcrossSibling() throws Exception {
    assertTouchSequence(MotionEvent.ACTION_UP, "touchend", 20, LynxTouchEvent.kPseudoStateNone);
  }

  @Test
  public void testTouchCancelClearsSequenceWithoutTap() throws Exception {
    // Keep the movement within tap slop so an erroneous tap on cancel would be emitted.
    assertTouchSequence(
        MotionEvent.ACTION_CANCEL, "touchcancel", 200, LynxTouchEvent.kPseudoStateActive);
  }

  @Test
  public void testLongPressIsBlockedByTargetGestureButNotSiblingGesture() throws Exception {
    FutureTask<Void> task = new FutureTask<>(() -> {
      UIBody root = mOwner.getRootUI();
      UIView target = addTouchTarget(root, 11, 20);
      UIView sibling = addTouchTarget(root, 12, 140);
      long downTime = SystemClock.uptimeMillis();
      for (UIView gestureTarget : new UIView[] {target, sibling}) {
        MotionEvent down =
            MotionEvent.obtain(downTime, downTime, MotionEvent.ACTION_DOWN, 35, 45, 0);
        try {
          mDispatcher.onTouchEvent(down, null);
          assertEquals(LynxTouchEvent.kPseudoStateActive, target.getPseudoStatus());
          mDispatcher.onGestureRecognized(gestureTarget);
          LynxEventReporter reporter = mock(LynxEventReporter.class);
          mContext.getEventEmitter().registerEventReporter(reporter);
          mDispatcher.fireLongpress(down);
          if (gestureTarget == target) {
            verifyNoInteractions(reporter);
          } else {
            ArgumentCaptor<LynxTouchEvent> captured = ArgumentCaptor.forClass(LynxTouchEvent.class);
            verify(reporter).onLynxEvent(captured.capture());
            assertTouchEvent(captured.getValue(), "longpress", target, 35, 45, 15, 15);
          }
          sendMotionEvent(downTime, 10, MotionEvent.ACTION_CANCEL, 35, 45);
        } finally {
          down.recycle();
        }
        downTime += 20;
      }
    }, null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(task);
    task.get();
  }

  @Test
  public void testPanInterceptUsesFirstPointerId() throws Exception {
    FutureTask<Void> task = new FutureTask<>(() -> {
      UIView target = addTouchTarget(mOwner.getRootUI(), 11, 20);
      target.setPanInterceptDirection(EventTarget.PanInterceptDirection.Horizontal.ordinal());
      target.setPanInterceptScope(EventTarget.PanInterceptScope.Descendants.ordinal());
      MotionEvent.PointerProperties pointer = new MotionEvent.PointerProperties();
      pointer.toolType = MotionEvent.TOOL_TYPE_FINGER;
      MotionEvent.PointerCoords coords = new MotionEvent.PointerCoords();
      coords.y = 45;
      coords.pressure = 1;
      MotionEvent.PointerProperties[] pointers = {pointer};
      MotionEvent.PointerCoords[] coordinates = {coords};

      for (int id : new int[] {0, 6}) {
        pointer.id = id;
        long downTime = SystemClock.uptimeMillis();
        long eventTime = downTime;
        for (int action :
            new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP}) {
          coords.x = action == MotionEvent.ACTION_DOWN ? 35 : 95;
          MotionEvent event = MotionEvent.obtain(downTime, eventTime, action, 1, pointers,
              coordinates, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
          try {
            mDispatcher.onTouchEvent(event, null);
            if (action == MotionEvent.ACTION_MOVE) {
              assertTrue("Horizontal pan should be intercepted for pointer " + id,
                  target.getView().onInterceptTouchEvent(event));
            }
          } finally {
            event.recycle();
          }
          eventTime += 10;
        }
      }
    }, null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(task);
    task.get();
  }

  @Test
  public void testFirstPointerMoveUsesCurrentIndex() throws Exception {
    FutureTask<Void> task = new FutureTask<>(() -> {
      UIView target = addTouchTarget(mOwner.getRootUI(), 11, 20);
      target.setPanInterceptDirection(EventTarget.PanInterceptDirection.Horizontal.ordinal());
      target.setPanInterceptScope(EventTarget.PanInterceptScope.Descendants.ordinal());
      mDispatcher.setTapSlop(20);

      for (boolean multiTouch : new boolean[] {false, true}) {
        mDispatcher.setEnableMultiTouch(multiTouch);
        long downTime = SystemClock.uptimeMillis();
        sendMotionEvent(
            obtainPointerEvent(downTime, 0, MotionEvent.ACTION_DOWN, new int[] {6}, 35));
        sendMotionEvent(obtainPointerEvent(downTime, 10,
            MotionEvent.ACTION_POINTER_DOWN | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT),
            new int[] {6, 2}, 35, 35));
        assertEquals(LynxTouchEvent.kPseudoStateActive, target.getPseudoStatus());

        LynxEventEmitter emitter = mock(LynxEventEmitter.class);
        mContext.setEventEmitter(emitter);
        MotionEvent move =
            obtainPointerEvent(downTime, 20, MotionEvent.ACTION_MOVE, new int[] {2, 6}, 35, 95);
        try {
          mDispatcher.onTouchEvent(move, null);
          assertTrue("Pan interception with multi-touch " + multiTouch,
              target.getView().onInterceptTouchEvent(move));
          assertEquals(LynxTouchEvent.kPseudoStateNone, target.getPseudoStatus());
          if (!multiTouch) {
            ArgumentCaptor<LynxTouchEvent> captured = ArgumentCaptor.forClass(LynxTouchEvent.class);
            verify(emitter).sendTouchEvent(captured.capture());
            assertTouchEvent(captured.getValue(), "touchmove", target, 95, 45, 75, 15);
          }
        } finally {
          move.recycle();
        }
        sendMotionEvent(
            obtainPointerEvent(downTime, 30, MotionEvent.ACTION_CANCEL, new int[] {2, 6}, 35, 95));
      }
    }, null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(task);
    task.get();
  }

  @Test
  public void testReusedFirstPointerIdDoesNotInterceptPan() throws Exception {
    FutureTask<Void> task = new FutureTask<>(() -> {
      UIView target = addTouchTarget(mOwner.getRootUI(), 11, 20);
      target.setPanInterceptDirection(EventTarget.PanInterceptDirection.Horizontal.ordinal());
      target.setPanInterceptScope(EventTarget.PanInterceptScope.Descendants.ordinal());
      int secondPointerDown =
          MotionEvent.ACTION_POINTER_DOWN | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
      // An unshifted ACTION_POINTER_UP lifts the pointer at index 0.
      int firstIndexUp = MotionEvent.ACTION_POINTER_UP;

      for (boolean multiTouch : new boolean[] {false, true}) {
        mDispatcher.setEnableMultiTouch(multiTouch);
        long downTime = SystemClock.uptimeMillis();
        sendMotionEvent(
            obtainPointerEvent(downTime, 0, MotionEvent.ACTION_DOWN, new int[] {6}, 35));
        sendMotionEvent(
            obtainPointerEvent(downTime, 10, secondPointerDown, new int[] {6, 7}, 35, 55));
        sendMotionEvent(obtainPointerEvent(downTime, 20, firstIndexUp, new int[] {6, 7}, 35, 55));
        if (multiTouch) {
          assertEquals(LynxTouchEvent.kPseudoStateNone, target.getPseudoStatus());
        }
        // The remaining pointer can move to the original first pointer's down point.
        sendMotionEvent(
            obtainPointerEvent(downTime, 30, MotionEvent.ACTION_MOVE, new int[] {7}, 35));
        assertTrue(mDispatcher.isTouchMoving());
        sendMotionEvent(
            obtainPointerEvent(downTime, 40, secondPointerDown, new int[] {7, 6}, 35, 35));
        sendMotionEvent(obtainPointerEvent(downTime, 50, firstIndexUp, new int[] {7, 6}, 35, 35));

        LynxEventEmitter emitter = mock(LynxEventEmitter.class);
        mContext.setEventEmitter(emitter);
        MotionEvent move =
            obtainPointerEvent(downTime, 60, MotionEvent.ACTION_MOVE, new int[] {6}, 95);
        try {
          mDispatcher.onTouchEvent(move, null);
          assertFalse("Pan interception with multi-touch " + multiTouch,
              target.getView().onInterceptTouchEvent(move));
          ArgumentCaptor<LynxTouchEvent> captured = ArgumentCaptor.forClass(LynxTouchEvent.class);
          if (multiTouch) {
            verify(emitter).sendMultiTouchEvent(captured.capture());
          } else {
            verify(emitter).sendTouchEvent(captured.capture());
          }
          assertEquals("touchmove", captured.getValue().getName());
        } finally {
          move.recycle();
        }
        sendMotionEvent(
            obtainPointerEvent(downTime, 70, MotionEvent.ACTION_CANCEL, new int[] {6}, 95));
      }
    }, null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(task);
    task.get();
  }

  private void assertTouchSequence(int terminalAction, String terminalEventName, int tapSlop,
      int movedPseudoState) throws Exception {
    FutureTask<Void> task = new FutureTask<>(() -> {
      LynxEventReporter reporter = mock(LynxEventReporter.class);
      mContext.getEventEmitter().registerEventReporter(reporter);
      UIBody root = mOwner.getRootUI();
      UIView first = addTouchTarget(root, 11, 20);
      UIView second = addTouchTarget(root, 12, 140);
      mDispatcher.setTapSlop(tapSlop);

      long downTime = SystemClock.uptimeMillis();
      sendMotionEvent(downTime, 0, MotionEvent.ACTION_DOWN, 35, 45);
      assertEquals(LynxTouchEvent.kPseudoStateActive, first.getPseudoStatus());
      sendMotionEvent(downTime, 10, MotionEvent.ACTION_MOVE, 155, 52);
      assertEquals(movedPseudoState, first.getPseudoStatus());
      sendMotionEvent(downTime, 20, terminalAction, 161, 55);
      assertEquals(LynxTouchEvent.kPseudoStateNone, first.getPseudoStatus());

      // A move after termination must not dispatch against the old hit target.
      sendMotionEvent(downTime, 30, MotionEvent.ACTION_MOVE, 165, 55);
      long nextDownTime = downTime + 40;
      sendMotionEvent(nextDownTime, 0, MotionEvent.ACTION_DOWN, 150, 45);
      sendMotionEvent(nextDownTime, 10, MotionEvent.ACTION_CANCEL, 150, 45);

      ArgumentCaptor<LynxTouchEvent> captured = ArgumentCaptor.forClass(LynxTouchEvent.class);
      verify(reporter, times(5)).onLynxEvent(captured.capture());
      List<LynxTouchEvent> events = captured.getAllValues();
      assertTouchEvent(events.get(0), "touchstart", first, 35, 45, 15, 15);
      assertTouchEvent(events.get(1), "touchmove", first, 155, 52, 135, 22);
      assertTouchEvent(events.get(2), terminalEventName, first, 161, 55, 141, 25);
      assertTouchEvent(events.get(3), "touchstart", second, 150, 45, 10, 15);
      assertTouchEvent(events.get(4), "touchcancel", second, 150, 45, 10, 15);
    }, null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(task);
    task.get();
  }

  private UIView addTouchTarget(UIBody root, int sign, int left) {
    UIView target = new UIView(mContext);
    target.setSign(sign, "view");
    target.setLeft(left);
    target.setTop(30);
    target.setWidth(100);
    target.setHeight(100);
    root.insertChild(target, root.getChildCount());
    root.insertView(target);
    target.getView().layout(left, 30, left + 100, 130);
    return target;
  }

  private void sendMotionEvent(long downTime, long delay, int action, float x, float y) {
    sendMotionEvent(MotionEvent.obtain(downTime, downTime + delay, action, x, y, 0));
  }

  private void sendMotionEvent(MotionEvent event) {
    try {
      mDispatcher.onTouchEvent(event, null);
    } finally {
      event.recycle();
    }
  }

  private static MotionEvent obtainPointerEvent(
      long downTime, long delay, int action, int[] pointerIds, float... xs) {
    MotionEvent.PointerProperties[] pointers = new MotionEvent.PointerProperties[pointerIds.length];
    MotionEvent.PointerCoords[] coordinates = new MotionEvent.PointerCoords[pointerIds.length];
    for (int i = 0; i < pointerIds.length; i++) {
      pointers[i] = new MotionEvent.PointerProperties();
      pointers[i].id = pointerIds[i];
      pointers[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
      coordinates[i] = new MotionEvent.PointerCoords();
      coordinates[i].x = xs[i];
      coordinates[i].y = 45;
      coordinates[i].pressure = 1;
    }
    return MotionEvent.obtain(downTime, downTime + delay, action, pointerIds.length, pointers,
        coordinates, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
  }

  private static void assertTouchEvent(LynxTouchEvent event, String name, UIView target,
      float pageX, float pageY, float targetX, float targetY) {
    assertEquals(name, event.getName());
    assertEquals(target.getSign(), event.getTag());
    assertSame(target, event.getTarget());
    assertEquals(new LynxTouchEvent.Point(pageX, pageY), event.getPagePoint());
    assertEquals(new LynxTouchEvent.Point(targetX, targetY), event.getViewPoint());
  }

  @Test
  public void testConsumeSlideEvent() {
    try {
      MotionEvent ev = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_DOWN, 100, 100, 0);

      LynxBaseUI rootUI = mOwner.getRootUI();
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();

      final boolean[] mCalled = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowIntercept) {
          mCalled[0] = true;
          super.requestDisallowInterceptTouchEvent(disallowIntercept);
        }
      };
      parentView.addView(rootView);

      Field field =
          rootUI.getClass().getSuperclass().getSuperclass().getSuperclass().getDeclaredField(
              "mConsumeSlideEventAngles");
      field.setAccessible(true);
      ArrayList<ArrayList<Float>> angles = new ArrayList<>();
      ArrayList<Float> array = new ArrayList<>();
      array.add(-180.0f);
      array.add(180.0f);
      angles.add(array);
      field.set(rootUI, angles);

      field = mDispatcher.getClass().getDeclaredField("mActiveUI");
      field.setAccessible(true);
      field.set(mDispatcher, rootUI);

      assertFalse(mCalled[0]);
      assertFalse(mDispatcher.consumeSlideEvent(ev));
      assertTrue(mCalled[0]);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testConsumeSlideEvent1() {
    try {
      MotionEvent ev = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_DOWN, 100, 100, 0);

      UIBody.UIBodyView view = mOwner.getRootUI().getView();

      final boolean[] mCalled = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowIntercept) {
          mCalled[0] = true;
          super.requestDisallowInterceptTouchEvent(disallowIntercept);
        }
      };
      parentView.addView(view);

      assertFalse(mCalled[0]);
      assertFalse(mDispatcher.consumeSlideEvent(ev));
      assertFalse(mCalled[0]);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testPlatformGestureBeginDoesNotProtectNativeParent() {
    try {
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();
      final boolean[] disallowIntercept = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowInterceptValue) {
          disallowIntercept[0] = disallowInterceptValue;
          super.requestDisallowInterceptTouchEvent(disallowInterceptValue);
        }
      };
      parentView.addView(rootView);

      mDispatcher.setEnablePlatformGesture(true);
      assertFalse(disallowIntercept[0]);
      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_BEGIN);
      assertFalse(disallowIntercept[0]);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testPlatformGestureActiveProtectsNativeParent() {
    try {
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();
      final boolean[] disallowIntercept = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowInterceptValue) {
          disallowIntercept[0] = disallowInterceptValue;
          super.requestDisallowInterceptTouchEvent(disallowInterceptValue);
        }
      };
      parentView.addView(rootView);

      mDispatcher.setEnablePlatformGesture(true);
      assertFalse(disallowIntercept[0]);
      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_ACTIVE);
      assertTrue(disallowIntercept[0]);

      mDispatcher.resetPlatformGestureProtection();
      assertFalse(disallowIntercept[0]);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testPlatformGestureFailReleasesNativeParentWhenArenaHasNoActiveGesture() {
    try {
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();
      final boolean[] disallowIntercept = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowInterceptValue) {
          disallowIntercept[0] = disallowInterceptValue;
          super.requestDisallowInterceptTouchEvent(disallowInterceptValue);
        }
      };
      parentView.addView(rootView);

      MockGestureArenaManager manager = new MockGestureArenaManager();
      manager.setHasActivePlatformGesture(false);
      mDispatcher.setGestureArenaManager(manager);
      mDispatcher.setEnablePlatformGesture(true);

      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_ACTIVE);
      assertTrue(disallowIntercept[0]);

      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_CANCELLED);
      assertFalse(disallowIntercept[0]);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testPlatformGestureFailDoesNotReleaseNativeParentWhenArenaStillActive() {
    try {
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();
      final boolean[] disallowIntercept = {false};
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowInterceptValue) {
          disallowIntercept[0] = disallowInterceptValue;
          super.requestDisallowInterceptTouchEvent(disallowInterceptValue);
        }
      };
      parentView.addView(rootView);

      MockGestureArenaManager manager = new MockGestureArenaManager();
      manager.setHasActivePlatformGesture(true);
      mDispatcher.setGestureArenaManager(manager);
      mDispatcher.setEnablePlatformGesture(true);

      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_ACTIVE);
      assertTrue(disallowIntercept[0]);

      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_FAIL);
      assertTrue(disallowIntercept[0]);
      MotionEvent ev = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_MOVE, 100, 100, 0);
      assertTrue(mDispatcher.onInterceptTouchEvent(ev));
      ev.recycle();
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testPlatformGestureReleaseDoesNotClearConsumeSlideEventProtection() {
    try {
      LynxBaseUI rootUI = mOwner.getRootUI();
      UIBody.UIBodyView rootView = mOwner.getRootUI().getView();
      ArrayList<Boolean> disallowInterceptRequests = new ArrayList<>();
      AndroidView parentView = new AndroidView(mContext) {
        @Override
        public void requestDisallowInterceptTouchEvent(boolean disallowInterceptValue) {
          disallowInterceptRequests.add(disallowInterceptValue);
          super.requestDisallowInterceptTouchEvent(disallowInterceptValue);
        }
      };
      parentView.addView(rootView);

      Field field =
          rootUI.getClass().getSuperclass().getSuperclass().getSuperclass().getDeclaredField(
              "mConsumeSlideEventAngles");
      field.setAccessible(true);
      ArrayList<ArrayList<Float>> angles = new ArrayList<>();
      ArrayList<Float> array = new ArrayList<>();
      array.add(-180.0f);
      array.add(180.0f);
      angles.add(array);
      field.set(rootUI, angles);

      field = mDispatcher.getClass().getDeclaredField("mActiveUI");
      field.setAccessible(true);
      field.set(mDispatcher, rootUI);

      field = mDispatcher.getClass().getDeclaredField("mDownPoint");
      field.setAccessible(true);
      field.set(mDispatcher, new PointF(100, 100));

      MotionEvent down = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_DOWN, 100, 100, 0);
      MotionEvent move = MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(),
          MotionEvent.ACTION_MOVE, 200, 100, 0);
      assertFalse(mDispatcher.consumeSlideEvent(down));
      assertTrue(mDispatcher.consumeSlideEvent(move));
      assertTrue(disallowInterceptRequests.get(disallowInterceptRequests.size() - 1));

      MockGestureArenaManager manager = new MockGestureArenaManager();
      manager.setHasActivePlatformGesture(false);
      mDispatcher.setGestureArenaManager(manager);
      mDispatcher.setEnablePlatformGesture(true);
      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_ACTIVE);
      int requestCountBeforeRelease = disallowInterceptRequests.size();

      mDispatcher.onPlatformGestureStatusChanged(GestureConstants.LYNX_STATE_CANCELLED);
      assertEquals(requestCountBeforeRelease, disallowInterceptRequests.size());
      assertTrue(disallowInterceptRequests.get(disallowInterceptRequests.size() - 1));
      down.recycle();
      move.recycle();
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testEventThrough() {
    UIView parentUI = new UIView(mContext);
    mRootUI.insertChild(parentUI, 0);
    UIView childUI = new UIView(mContext);
    parentUI.insertChild(childUI, 0);
    assertFalse(childUI.eventThrough(0, 0));
    JavaOnlyArray array = new JavaOnlyArray();
    array.pushBoolean(true);
    DynamicFromArray param = new DynamicFromArray(array, 0);
    parentUI.setEventThrough(param);
    assertTrue(childUI.eventThrough(0, 0));
  }

  @Test
  public void testEventThroughActiveRegions() {
    float density = mContext.getResources().getDisplayMetrics().density;
    mRootUI.getView().setLeft(0);
    mRootUI.getView().setRight(300);
    mRootUI.getView().setTop(0);
    mRootUI.getView().setBottom(300);
    mRootUI.setWidth(300);
    mRootUI.setHeight(300);
    UIView parentUI = new UIView(mContext);
    parentUI.getView().setLeft(0);
    parentUI.getView().setRight(300);
    parentUI.getView().setTop(0);
    parentUI.getView().setBottom(300);
    parentUI.setWidth(300);
    parentUI.setHeight(300);
    mRootUI.insertChild(parentUI, 0);
    UIView childUI = new UIView(mContext);
    childUI.getView().setLeft(0);
    childUI.getView().setRight(300);
    childUI.getView().setTop(0);
    childUI.getView().setBottom(300);
    childUI.setWidth(300);
    childUI.setHeight(300);
    parentUI.insertChild(childUI, 0);

    assertFalse(childUI.eventThrough(0, 0));
    JavaOnlyArray region = new JavaOnlyArray();
    region.pushString("0px");
    region.pushString("0px");
    region.pushString("300px");
    region.pushString("150px");
    JavaOnlyArray regions = new JavaOnlyArray();
    regions.pushArray(region);
    JavaOnlyArray value = new JavaOnlyArray();
    value.pushArray(regions);
    DynamicFromArray regionsValue = new DynamicFromArray(value, 0);
    childUI.setEventThroughActiveRegions(regionsValue);
    assertFalse(childUI.eventThrough(150 * density, 50 * density));
    assertTrue(childUI.eventThrough(150 * density, 200 * density));

    JavaOnlyArray array = new JavaOnlyArray();
    array.pushBoolean(true);
    DynamicFromArray param = new DynamicFromArray(array, 0);
    parentUI.setEventThrough(param);
    assertTrue(childUI.eventThrough(150 * density, 50 * density));
    assertFalse(childUI.eventThrough(150 * density, 200 * density));

    JavaOnlyArray region1 = new JavaOnlyArray();
    region1.pushString("0px");
    region1.pushString("150px");
    region1.pushString("300px");
    region1.pushString("150px");
    JavaOnlyArray regions1 = new JavaOnlyArray();
    regions1.pushArray(region1);
    JavaOnlyArray value1 = new JavaOnlyArray();
    value1.pushArray(regions1);
    DynamicFromArray regionsValue1 = new DynamicFromArray(value1, 0);
    parentUI.setEventThroughActiveRegions(regionsValue1);
    assertFalse(childUI.eventThrough(150 * density, 50 * density));
    assertFalse(childUI.eventThrough(150 * density, 200 * density));
  }

  @Test
  public void testIgnoreFocus() {
    UIView parentUI = new UIView(mContext);
    mRootUI.insertChild(parentUI, 0);
    UIView childUI = new UIView(mContext);
    parentUI.insertChild(childUI, 0);
    assertFalse(childUI.ignoreFocus());
    JavaOnlyArray array = new JavaOnlyArray();
    array.pushBoolean(true);
    DynamicFromArray param = new DynamicFromArray(array, 0);
    parentUI.setIgnoreFocus(param);
    assertTrue(childUI.ignoreFocus());
  }

  @Test
  public void testPointerEvents() {
    UIView parentUI = new UIView(mContext);
    mRootUI.insertChild(parentUI, 0);
    UIView childUI = new UIView(mContext);
    parentUI.insertChild(childUI, 0);
    assertFalse(childUI.ignoreFocus());
    JavaOnlyArray array = new JavaOnlyArray();
    array.pushBoolean(true);
    DynamicFromArray param = new DynamicFromArray(array, 0);
    parentUI.setIgnoreFocus(param);
    assertTrue(childUI.ignoreFocus());
  }
}

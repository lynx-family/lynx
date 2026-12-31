// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior;

import static com.lynx.tasm.event.LynxTouchEvent.EVENT_CLICK;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_LONG_PRESS;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_TAP;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_TOUCH_CANCEL;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_TOUCH_END;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_TOUCH_MOVE;
import static com.lynx.tasm.event.LynxTouchEvent.EVENT_TOUCH_START;

import android.content.Context;
import android.graphics.PointF;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewParent;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.devtoolwrapper.CDPResultCallback;
import com.lynx.devtoolwrapper.LogBoxLogLevel;
import com.lynx.devtoolwrapper.LynxBaseInspectorController;
import com.lynx.devtoolwrapper.LynxBaseInspectorOwner;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.ReadableArray;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.behavior.event.EventTarget;
import com.lynx.tasm.behavior.event.EventTargetBase;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIGroup;
import com.lynx.tasm.behavior.ui.UIShadowProxy;
import com.lynx.tasm.behavior.ui.utils.LynxUIHelper;
import com.lynx.tasm.behavior.ui.utils.ViewHelper;
import com.lynx.tasm.event.LynxEventDetail;
import com.lynx.tasm.event.LynxEventDetail.EVENT_TYPE;
import com.lynx.tasm.event.LynxTouchEvent;
import com.lynx.tasm.event.LynxTouchEvent.Point;
import com.lynx.tasm.gesture.arena.GestureArenaManager;
import com.lynx.tasm.gesture.handler.GestureConstants;
import com.lynx.tasm.recording.LynxFrameRecorder;
import com.lynx.tasm.utils.PixelUtils;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedList;
import java.util.List;
import java.util.Map.Entry;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONException;
import org.json.JSONObject;

public class TouchEventDispatcher {
  private static final int INVALID_POINTER_ID = -1;

  private static class EventTargetDetail {
    private final EventTarget mActiveUI;
    private final PointF mDownPoint;
    private PointF mPrePoint;

    public EventTargetDetail(EventTarget activeUI, float x, float y) {
      mActiveUI = activeUI;
      mDownPoint = new PointF(x, y);
      mPrePoint = new PointF(x, y);
    }

    public EventTarget getUI() {
      return mActiveUI;
    }

    public PointF getDownPoint() {
      return mDownPoint;
    }

    public PointF getPrePoint() {
      return mPrePoint;
    }

    public void setPrePoint(PointF prePoint) {
      mPrePoint = prePoint;
    }
  }

  private static class PayloadPointSet {
    private final Point mPagePoint;
    private final Point mClientPoint;

    PayloadPointSet(Point pagePoint, Point clientPoint) {
      mPagePoint = pagePoint;
      mClientPoint = clientPoint;
    }

    Point getPagePoint() {
      return mPagePoint;
    }

    Point getClientPoint() {
      return mClientPoint;
    }
  }

  private LynxUIOwner mUIOwner;
  private GestureRecognizer mDetector;
  private EventTarget mActiveUI;
  private EventTarget mFirstPanInterceptTargetWithoutDirection;
  private EventTarget mFirstPanInterceptTarget;
  // pointId -> Target, a pointId corresponds to a finger.
  private HashMap<Integer, EventTargetDetail> mActiveUIMap;
  private HashMap<Integer, EventTargetBase> mActiveTargetMap;
  private LinkedList<EventTarget> mActiveUIList;
  private EventTarget mFocusedUI;
  private LinkedList<EventTarget> mActiveClickList;
  // Manages the gesture arenas for handling touch events
  private GestureArenaManager mGestureArenaManager;

  private EventTarget.EnableStatus mConsumeSlideEvent = EventTarget.EnableStatus.Undefined;
  private boolean mCanConsumeSlideEvent = false;
  private float[] mPlatformConsumeSlideEventAngles;
  private PointF mDownPoint;
  private float mTapSlop;
  public static final String mTapSlopDefault = "50px";
  public static final float mTapSlopFloatDefault = 50;
  // Internal marker consumed by LynxEventEmitter before the event reaches JS.
  private static final long CURRENT_LYNX_PAGE_ONLY_EVENT_ID = Long.MIN_VALUE;

  private boolean mTouchMoved;
  private boolean mTouchMoving;
  private float mMoveSlop;
  private boolean mShouldCheckMove;
  private boolean mGestureRecognized;
  private boolean mTouchOutSide;
  private PointF mPrePoint;
  private final HashSet<Integer> mGestureRecognizedUISet;
  private final HashSet<Integer> mPropsChangedUISet;
  private boolean mHasTouchPseudo;
  private boolean mEnablePlatformGesture;
  private boolean mHasMultiTouch;
  private boolean mEnableMultiTouch;
  private long mTimestamp = 0;

  private Point mTargetPoint;
  @Nullable private View mTouchEventSource;
  // record first index of multi touch event
  private LynxTouchEvent mFirstLynxTouchEvent;
  private EventTarget mPreTarget;
  private String mPreTargetInlineCSSText;
  private Point mFirstFingerDownPoint;
  private int mFirstPointerId = INVALID_POINTER_ID;
  private UIGroup mActiveEventRootUI;
  private boolean mDispatchInCurrentLynxPageOnly;
  private boolean mIsPlatformGestureActive = false;
  private boolean mDispatchingGestureArena = false;
  private boolean mPendingPlatformGestureStatusCheck = false;
  private boolean mPanGestureRecognized = false;
  private boolean mBlockNativeEvent = false;

  private static final String TAG = "LynxTouchEventDispatcher";

  public TouchEventDispatcher(@NonNull LynxUIOwner owner) {
    mUIOwner = owner;
    Listener mListener = new Listener();
    mDetector = new GestureRecognizer(
        mUIOwner.getContext(), mListener, new Handler(Looper.getMainLooper()));
    mActiveUIList = new LinkedList<>();
    mActiveClickList = new LinkedList<>();
    mDownPoint = new PointF(Float.MIN_VALUE, Float.MIN_VALUE);
    mFirstFingerDownPoint = new LynxTouchEvent.Point();
    // In template_binary_reader.cc, if template's page config doesn't contain tapSlop, let
    // tapSlop's the default value be 50px. Otherwise, tapSlop's value is set by the FE developer.
    // Normally, TouchEventDispatcher's setTapSlop function will be called, and mTapSlop will be
    // PixelUtils.dipToPx(tapSlop's value), which is greater than 0 . However, when LynxOverlayView
    // creates TouchEventDispatcher, the TouchEventDispatcher's setTapSlop function is not called.
    // Thus, mTapSlop in LynxOverlayView's TouchEventDispatcher will be 0, which means that the tap
    // gesture is recognize only if there is no ACTION_MOVE between the ACTION_DOWN and ACTION_UP.
    // But on some android phones, there will be ACTION_MOVE between ACTION_DWON and ACTION_UP even
    // if there is no movement between the finger down and up. Which leads to the bug that on these
    // phones, the tap event cannot be triggered in the overlay. To solve this bug, let mTapSlop's
    // default value be PixelUtils.dipToPx(50). And another fix will be provided. With the future
    // fix, when LynxOverlayView creates TouchEventDispatcher, the TouchEventDispatcher's setTapSlop
    // and other set-methods will be called. And E2E test case will be added in future.
    // TODO(songshourui.null): Add E2E test case.
    mTapSlop = PixelUtils.dipToPx(mTapSlopFloatDefault);
    mMoveSlop = 0;
    mShouldCheckMove = true;
    mGestureRecognizedUISet = new HashSet<>();
    mPropsChangedUISet = new HashSet<>();
    mHasTouchPseudo = false;
    mHasMultiTouch = false;
    mEnableMultiTouch = false;
    mActiveUIMap = new HashMap<>();
    mActiveTargetMap = new HashMap<>();
    mGestureArenaManager = owner.getGestureArenaManager();
  }

  private int getInstanceId() {
    LynxContext context = mUIOwner != null ? mUIOwner.getContext() : null;
    return context != null ? context.getInstanceId() : LynxContext.INSTANCE_ID_DEFAULT;
  }

  private void recordTouchFrame(String eventName, MotionEvent ev) {
    int instanceId = getInstanceId();
    if (!LynxFrameRecorder.inst().isRecordingEnabled(instanceId)) {
      return;
    }
    int eventType;
    if (EVENT_TOUCH_START.equals(eventName)) {
      eventType = LynxFrameRecorder.EVENT_LYNX_TOUCH_START;
    } else if (EVENT_TOUCH_MOVE.equals(eventName)) {
      eventType = LynxFrameRecorder.EVENT_LYNX_TOUCH_MOVE;
    } else if (EVENT_TOUCH_END.equals(eventName)) {
      eventType = LynxFrameRecorder.EVENT_LYNX_TOUCH_END;
    } else if (EVENT_TOUCH_CANCEL.equals(eventName)) {
      eventType = LynxFrameRecorder.EVENT_LYNX_TOUCH_CANCEL;
    } else {
      return;
    }

    List<LynxFrameRecorder.TouchPointPayload> points = new ArrayList<>(ev.getPointerCount());
    for (int i = 0; i < ev.getPointerCount(); i++) {
      EventTargetDetail detail = mActiveUIMap.get(ev.getPointerId(i));
      EventTarget target = detail != null ? detail.getUI() : mActiveUI;
      Integer targetId = target != null ? target.getSign() : null;
      points.add(new LynxFrameRecorder.TouchPointPayload(
          ev.getX(i), ev.getY(i), ev.getPointerId(i), targetId));
    }
    LynxFrameRecorder.inst().recordTouch(instanceId, eventType, points, ev.getEventTime());
  }

  /**
   * Support Context replacement
   * @param context
   */
  public void attachContext(Context context) {
    if (mDetector != null) {
      mDetector.updateTouchSlop(context);
    }
  }

  /**
   * Sets the view that should be treated as the source view of touch events.
   *
   * <p>After this is set, events received by {@link TouchEventDispatcher#onTouchEvent} are treated
   * as if they were triggered from {@code view}. This is primarily used by special containers such
   * as transfer views so payload coordinates like page/client points can be derived from the actual
   * event source view.
   */
  public void setTouchEventSource(@Nullable View view) {
    mTouchEventSource = view;
  }

  // TODO(hexionghui): Delete this, use the same method with paramenter instead.
  public void onGestureRecognized() {
    mGestureRecognized = true;
    if (!mActiveUIList.isEmpty()) {
      // if gesture is recognized, tap will not be triggered, so remove the active state of all
      // active UI.
      deactivatePseudoState(LynxTouchEvent.kPseudoStateActive);
    }
  }

  public void setGestureArenaManager(GestureArenaManager manager) {
    mGestureArenaManager = manager;
  }

  public void onGestureRecognized(LynxBaseUI ui) {
    if (mGestureRecognizedUISet != null) {
      mGestureRecognizedUISet.add(ui.getSign());
    }
  }

  public void onGestureRecognized(int sign) {
    if (mGestureRecognizedUISet != null) {
      mGestureRecognizedUISet.add(sign);
    }
  }

  public void onPropsChanged(LynxBaseUI ui) {
    if (mPropsChangedUISet != null) {
      mPropsChangedUISet.add(ui.getSign());
    }
  }

  public boolean isTouchMoving() {
    return mTouchMoving;
  }

  public void setHasTouchPseudo(boolean value) {
    // Keep the engine callback enabled once a touch pseudo selector is found.
    mHasTouchPseudo = mHasTouchPseudo || value;
  }

  public void setEnablePlatformGesture(boolean value) {
    mEnablePlatformGesture = value;
  }

  public void setEnableMultiTouch(boolean value) {
    mEnableMultiTouch = value;
  }

  private boolean requestNativeDisallowIntercept(boolean flag) {
    View source = mTouchEventSource;
    if (source == null && mUIOwner.getRootUI() != null) {
      source = mUIOwner.getRootUI().getView();
    }
    ViewParent parent = source != null ? source.getParent() : null;
    if (parent == null) {
      LLog.e(TAG, "requestNativeDisallowIntercept failed, touch event source has no parent.");
      return false;
    }
    parent.requestDisallowInterceptTouchEvent(flag);
    return flag;
  }

  void resetPlatformGestureProtection() {
    if (mIsPlatformGestureActive && mConsumeSlideEvent != EventTarget.EnableStatus.Enable) {
      requestNativeDisallowIntercept(false);
    }
    mIsPlatformGestureActive = false;
    mPendingPlatformGestureStatusCheck = false;
  }

  private void checkPlatformGestureProtectionAfterStatusChange() {
    // Terminal status from one handler does not mean the whole arena is inactive.
    if (mDispatchingGestureArena) {
      mPendingPlatformGestureStatusCheck = true;
      return;
    }
    updatePlatformGestureProtectionFromArena();
  }

  private void updatePlatformGestureProtectionFromArena() {
    if (mGestureArenaManager != null && mGestureArenaManager.hasActivePlatformGesture()) {
      mIsPlatformGestureActive = true;
      return;
    }
    resetPlatformGestureProtection();
  }

  private boolean isPlatformGestureTerminalStatus(int status) {
    return status == GestureConstants.LYNX_STATE_FAIL
        || status == GestureConstants.LYNX_STATE_CANCELLED
        || status == GestureConstants.LYNX_STATE_END
        || status == GestureConstants.LYNX_STATE_UNDETERMINED;
  }

  public boolean consumeSlideEvent(MotionEvent ev) {
    if (mUIOwner.getContext().getEnableRawInput()) {
      // Own the sequence from DOWN so native child views never receive it.
      requestNativeDisallowIntercept(true);
      return true;
    }
    boolean isFragmentLayerRenderOn = mUIOwner.getContext().isFragmentLayerRenderOn();
    switch (ev.getAction()) {
      case MotionEvent.ACTION_DOWN: {
        // When the finger is pressed, set mConsumeSlideEvent to Undefined.
        mConsumeSlideEvent = EventTarget.EnableStatus.Undefined;
        mCanConsumeSlideEvent = false;
        if (isFragmentLayerRenderOn) {
          mCanConsumeSlideEvent = mPlatformConsumeSlideEventAngles != null
              && mPlatformConsumeSlideEventAngles.length >= 2;
        } else if (mActiveUI != null) {
          EventTarget target = mActiveUI;
          while (target != null && target.parent() != target) {
            // Only when there is a node on the responder chain that has consume-slide-event set,
            // can the detection logic of consumeSlideEvent continue to be executed.
            if (target.hasConsumeSlideEventAngles()) {
              mCanConsumeSlideEvent = true;
            }
            // External touch sources keep slide handling within their active event root.
            if (mTouchEventSource != null && target == mActiveEventRootUI) {
              break;
            }
            target = target.parent();
          }
        }

        if (mCanConsumeSlideEvent) {
          // When executing consumeSlideEvent, if MotionEvent.ACTION_DOWN is encountered,
          // immediately execute requestNativeDisallowIntercept(true) and return false. According to
          // the previous logic, if break is encountered at this point, the function will return
          // false and also call requestNativeDisallowIntercept(false). This may cause the ancestors
          // of LynxView to immediately consume the event, resulting in a bad case for
          // consume-slide-event.
          requestNativeDisallowIntercept(mCanConsumeSlideEvent);
        }
        return false;
      }
      case MotionEvent.ACTION_MOVE: {
        if (!mCanConsumeSlideEvent) {
          return false;
        }

        // Calculate the distance and angle of finger movement. To avoid the dead zone in angle
        // calculation during the initial stage of finger movement, when distanceX and distanceY are
        // small, return true first to make LynxView consume the event. When the finger moves beyond
        // a certain threshold, calculate the angle to determine whether to consume the slide event.
        float distanceX = ev.getX() - mDownPoint.x;
        float distanceY = ev.getY() - mDownPoint.y;
        float threshold = 10;
        if (Math.abs(distanceX) <= PixelUtils.dipToPx(threshold)
            && Math.abs(distanceY) <= PixelUtils.dipToPx(threshold)) {
          requestNativeDisallowIntercept(true);
          return false;
        }
        // If mConsumeSlideEvent != Undefined, then judge whether mConsumeSlideEvent == Enable. If
        // it is Enable, return true to consume subsequent events. Otherwise, return false to not
        // consume subsequent events.
        if (mConsumeSlideEvent != EventTarget.EnableStatus.Undefined) {
          break;
        }
        // When the finger moves, set the default value of mConsumeSlideEvent to Disable, then
        // calculate the sliding angle. If it needs to consume the angle, set mConsumeSlideEvent to
        // Enable. Otherwise, let mConsumeSlideEvent remain Disable.
        mConsumeSlideEvent = EventTarget.EnableStatus.Disable;

        // Use atan2(y, x) * 180 / PI to calculate the angle.
        float semicircleAngle = 180;
        double angle = Math.atan2(distanceY, distanceX) * semicircleAngle / Math.PI;
        if (isFragmentLayerRenderOn) {
          for (int i = 0; i + 1 < mPlatformConsumeSlideEventAngles.length; i += 2) {
            if (angle >= mPlatformConsumeSlideEventAngles[i]
                && angle <= mPlatformConsumeSlideEventAngles[i + 1]) {
              mConsumeSlideEvent = EventTarget.EnableStatus.Enable;
              break;
            }
          }
        } else {
          EventTarget target = mActiveUI;
          while (target != null && target.parent() != target) {
            if (target.consumeSlideEvent((float) angle)) {
              mConsumeSlideEvent = EventTarget.EnableStatus.Enable;
              break;
            }
            if (mTouchEventSource != null && target == mActiveEventRootUI) {
              break;
            }
            target = target.parent();
          }
        }
        break;
      }
      default:
        break;
    }
    boolean res = (mConsumeSlideEvent == EventTarget.EnableStatus.Enable);
    return requestNativeDisallowIntercept(res);
  }

  public boolean blockNativeEvent(MotionEvent ev) {
    if (mUIOwner.getContext().isFragmentLayerRenderOn()) {
      return mBlockNativeEvent;
    }
    if (mActiveUI == null) {
      return false;
    }
    EventTarget target = mActiveUI;
    while (target != null && target.parent() != target) {
      if (blockNativeEventAtTarget(target, ev)) {
        return true;
      }
      target = target.parent();
    }
    return false;
  }

  private boolean blockNativeEventAtTarget(EventTarget target, MotionEvent ev) {
    if (mTouchEventSource != null && target instanceof LynxBaseUI) {
      LynxBaseUI ui = (LynxBaseUI) target;
      if (ui.shouldCheckBlockNativeEventAreas()) {
        if (ui == mActiveEventRootUI) {
          return ui.isInBlockNativeEventArea(
              ev.getX(), ev.getY(), mTouchEventSource.getWidth(), mTouchEventSource.getHeight());
        }
        Point point = convertToViewPointFromTouchEventSource(ui, new Point(ev.getX(), ev.getY()));
        return point != null
            && ui.isInBlockNativeEventArea(
                point.getX(), point.getY(), ui.getWidth(), ui.getHeight());
      }
      return ui.isBlockNativeEventEnabled();
    }
    return target.blockNativeEvent(ev);
  }

  public boolean eventThrough() {
    if (mActiveUI == null) {
      return false;
    }
    return mActiveUI.eventThrough(mFirstFingerDownPoint.getX(), mFirstFingerDownPoint.getY());
  }

  public void setTapSlop(float tapSlop) {
    mTapSlop = tapSlop;
  }

  private int checkCanRespondTapOrClick(EventTarget ui, HashSet set) {
    if (ui == null) {
      return 0;
    }
    if (set == null || set.isEmpty()) {
      return -1;
    }
    int res = -1;
    EventTarget parent = ui;
    while (parent != null && parent.parent() != parent) {
      if (set.contains(parent.getSign())) {
        res = parent.getSign();
        break;
      }
      parent = parent.parent();
    }
    return res;
  }

  // Specify whether the tap/click event can be triggered when the ui slides.
  // At this time, the ui slide is triggered by a gesture.
  private int canRespondTapOrClick(EventTarget ui) {
    return checkCanRespondTapOrClick(ui, mGestureRecognizedUISet);
  }

  // Specify whether the tap/click event can be triggered when the ui slides.
  // At this time, the ui slide is triggered by the front-end modifying the
  // animation or layout attributes.
  private int canRespondTapOrClickWhenUISlideWithProps(EventTarget ui) {
    return checkCanRespondTapOrClick(ui, mPropsChangedUISet);
  }

  private void initTouchEnv(MotionEvent ev) {
    mTouchMoved = false;
    mTouchMoving = false;
    mShouldCheckMove = true;
    mFirstPointerId = ev.getPointerId(0);
    mDownPoint = new PointF(ev.getX(), ev.getY());
    mGestureRecognized = false;
    mPrePoint = new PointF(ev.getX(), ev.getY());
    mGestureRecognizedUISet.clear();
    mPropsChangedUISet.clear();
    mHasMultiTouch = false;
    mActiveUIMap.clear();
    mActiveTargetMap.clear();
  }

  private void initClickEnv() {
    mActiveClickList.clear();
    if (mActiveUI == null) {
      return;
    }
    EventTarget tempUi = mActiveUI;
    while (tempUi != null) {
      mActiveClickList.push(tempUi);
      tempUi = tempUi.parent();
    }
    while (!mActiveClickList.isEmpty()
        && (mActiveClickList.getLast().getEvents() == null
            || !mActiveClickList.getLast().getEvents().containsKey(EVENT_CLICK))) {
      mActiveClickList.removeLast();
    }
    for (EventTarget target : mActiveClickList) {
      target.onResponseChain();
    }
    if (mActiveClickList.isEmpty()) {
      mTouchOutSide = true;
    } else {
      mTouchOutSide = false;
    }
  }

  private void initPanInterceptEnv() {
    mPanGestureRecognized = false;
    if (mFirstPanInterceptTarget != null) {
      mFirstPanInterceptTarget.setPanInterceptSelf(false);
      mFirstPanInterceptTarget.setPanInterceptAncestors(false);
      mFirstPanInterceptTarget.setPanInterceptDescendants(false);
    }
    mFirstPanInterceptTarget = null;

    mFirstPanInterceptTargetWithoutDirection = null;
    if (mActiveUI != null) {
      EventTarget target = mActiveUI;
      while (target != null && target.parent() != target) {
        if (target.panInterceptDirection() != EventTarget.PanInterceptDirection.None) {
          mFirstPanInterceptTargetWithoutDirection = target;
          break;
        }
        target = target.parent();
      }
      if (mFirstPanInterceptTargetWithoutDirection != null) {
        mFirstPanInterceptTargetWithoutDirection.setPanInterceptAncestors(true);
      }
    }
  }

  private boolean onTouchMove(MotionEvent ev, int index) {
    boolean res = false;
    boolean firstTouchMoved = false;
    int pointerId = ev.getPointerId(index);
    EventTargetDetail detail = mActiveUIMap.get(pointerId);
    if (detail != null) {
      boolean isFirstPointer = pointerId == mFirstPointerId;
      PointF prePoint = detail.getPrePoint();
      PointF downPoint = detail.getDownPoint();
      // Single-touch mode uses the sequence's first down point even after that finger lifts.
      if (!mEnableMultiTouch) {
        downPoint = mDownPoint;
      }
      // TODO(hexionghui): Align with the tapslop logic on the iOS side: xDiff^2 + yDiff^2 >
      // tapslop^2
      if (prePoint.x != ev.getX(index) || prePoint.y != ev.getY(index)) {
        if (Math.abs(downPoint.x - ev.getX(index)) > mTapSlop
            || Math.abs(downPoint.y - ev.getY(index)) > mTapSlop) {
          mTouchMoved = true;
          firstTouchMoved = isFirstPointer;
        }
        if (isFirstPointer) {
          float absDeltaX = Math.abs(downPoint.x - ev.getX(index));
          float absDeltaY = Math.abs(downPoint.y - ev.getY(index));
          if (!mPanGestureRecognized && (absDeltaX > 10 || absDeltaY > 10)) {
            mPanGestureRecognized = true;
            EventTarget.PanInterceptDirection direction = EventTarget.PanInterceptDirection.None;
            if (absDeltaX > absDeltaY) {
              direction = EventTarget.PanInterceptDirection.Horizontal;
            } else {
              direction = EventTarget.PanInterceptDirection.Vertical;
            }
            startInterceptPanGestures(direction);
          }
        }
        prePoint.x = ev.getX(index);
        prePoint.y = ev.getY(index);
        mPrePoint = prePoint;
        res = true;
      }

      detail.setPrePoint(prePoint);
    }

    if (res) {
      // For better performance, the following code is executed only when the touch position
      // changes. Because the response chain does not change when the touch position does not
      // change, thus, there is no need to exec the following code.
      EventTarget target = findUI(ev, index, getActiveEventRootUI());
      mTouchOutSide = mGestureRecognized
          || (!mActiveClickList.isEmpty() && canRespondTapOrClick(mActiveClickList.getLast()) != -1)
          || mTouchOutSide || eventOutSideActiveList(ev, target);
      // Only when the first finger is moved, :active will be disabled.
      if (!mActiveUIList.isEmpty() && (!mEnableMultiTouch && mTouchMoved)
          || (mEnableMultiTouch && firstTouchMoved) || canRespondTapOrClick(mActiveUI) != -1
          || canRespondTapOrClickWhenUISlideWithProps(mActiveUI) != -1) {
        // If touchMoved, tap will not be triggered, so remove the active state of all active UI.
        deactivatePseudoState(LynxTouchEvent.kPseudoStateActive);
      }
    }

    return res;
  }

  public void fireClick(MotionEvent e) {
    // For the click event, it only support single finger.
    if (mActiveClickList.isEmpty() || mActiveClickList.getLast() == null) {
      return;
    }
    int slideTargetSign = canRespondTapOrClick(mActiveClickList.getLast());
    int propsTargetSign = canRespondTapOrClickWhenUISlideWithProps(mActiveClickList.getLast());
    if ((!mEnableMultiTouch || !mHasMultiTouch) && !mTouchOutSide && !mGestureRecognized
        && !mActiveClickList.isEmpty() && mActiveClickList.getLast() != null
        && slideTargetSign == -1 && propsTargetSign == -1) {
      dispatchEvent(mActiveClickList.getLast(), EVENT_CLICK, e);

      if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
        UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
            String.valueOf(System.identityHashCode(mActiveUI)));
        if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
            && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
          PointF originalLocation = moveEventToChildLynxPage(e);
          try {
            childLynxPageUI.getLynxContext().getTouchEventDispatcher().fireClick(e);
          } finally {
            restoreEventLocation(e, originalLocation);
          }
        }
      }
    }
  }

  public void fireTap(MotionEvent e) {
    // For the tap event, it only support single finger.
    int slideTargetSign = canRespondTapOrClick(mActiveUI);
    int propsTargetSign = canRespondTapOrClickWhenUISlideWithProps(mActiveUI);
    if ((!mEnableMultiTouch || !mHasMultiTouch) && !mGestureRecognized && !mTouchMoved
        && slideTargetSign == -1 && propsTargetSign == -1) {
      if (LynxEnv.inst().isHighlightTouchEnabled()) {
        showMessageOnConsole(
            TAG + ": fire tap for target " + mActiveUI.getSign(), LogBoxLogLevel.Info.ordinal());
      }
      dispatchEvent(mActiveUI, EVENT_TAP, e);

      if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
        UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
            String.valueOf(System.identityHashCode(mActiveUI)));
        if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
            && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
          PointF originalLocation = moveEventToChildLynxPage(e);
          try {
            childLynxPageUI.getLynxContext().getTouchEventDispatcher().fireTap(e);
          } finally {
            restoreEventLocation(e, originalLocation);
          }
        }
      }
    } else {
      if (LynxEnv.inst().isHighlightTouchEnabled()) {
        showMessageOnConsole(TAG + ": tap failed due to [gesture] " + mGestureRecognized
                + ", [move] " + mTouchMoved + ", [slide] " + slideTargetSign + ", [props] "
                + propsTargetSign,
            LogBoxLogLevel.Warn.ordinal());
      }
      LLog.i(TAG,
          "tap failed:" + mGestureRecognized + " " + mTouchMoved + " " + slideTargetSign + " "
              + propsTargetSign);
    }
  }

  public void fireLongpress(MotionEvent e) {
    IPaintingContext paintingContext = getPlatformEventPaintingContext();
    if (paintingContext != null) {
      paintingContext.dispatchPlatformLongPress();
      return;
    }

    int slideTargetSign = canRespondTapOrClick(mActiveUI);
    int propsTargetSign = canRespondTapOrClickWhenUISlideWithProps(mActiveUI);
    if ((!mEnableMultiTouch || !mHasMultiTouch) && mActiveUI != null && slideTargetSign == -1
        && propsTargetSign == -1) {
      dispatchEvent(mActiveUI, EVENT_LONG_PRESS, e);

      if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
        UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
            String.valueOf(System.identityHashCode(mActiveUI)));
        if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
            && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
          PointF originalLocation = moveEventToChildLynxPage(e);
          try {
            childLynxPageUI.getLynxContext().getTouchEventDispatcher().fireLongpress(e);
          } finally {
            restoreEventLocation(e, originalLocation);
          }
        }
      }
    }
  }

  private void resetEnv() {
    for (EventTarget target : mActiveClickList) {
      target.offResponseChain();
    }
    mActiveUIList.clear();
    mActiveClickList.clear();
    mGestureRecognizedUISet.clear();
    mPropsChangedUISet.clear();
    mTouchMoved = false;
    mTouchMoving = false;
    mShouldCheckMove = true;
    mFirstPointerId = INVALID_POINTER_ID;
    mHasMultiTouch = false;
    mActiveUIMap.clear();
    mActiveTargetMap.clear();
    mActiveEventRootUI = null;
    mDispatchInCurrentLynxPageOnly = false;
    mPreTarget = mActiveUI;
  }

  private void resetEnvForTouchSequence() {
    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        childLynxPageUI.getLynxContext().getTouchEventDispatcher().resetEnvForTouchSequence();
      }
    }
    resetEnv();
  }

  public void destroy() {
    mActiveUI = null;
  }

  private PointF moveEventToChildLynxPage(MotionEvent ev) {
    PointF originalLocation = new PointF(ev.getX(), ev.getY());
    // setLocation offsets the whole MotionEvent relative to pointer index 0.
    Point childLocation =
        convertToViewPoint(mActiveUI, new Point(originalLocation.x, originalLocation.y));
    ev.setLocation(childLocation.getX(), childLocation.getY());
    return originalLocation;
  }

  private void restoreEventLocation(MotionEvent ev, PointF originalLocation) {
    ev.setLocation(originalLocation.x, originalLocation.y);
  }

  // When ActionDown, generate event target response chain. And traversed the event target response
  // chain to make the target's touch state pseudo-class take effect.
  private void onActionDown(MotionEvent ev) {
    if (eventEmitter() == null) {
      return;
    }
    EventTarget target = mActiveUI;
    while (target != null) {
      mActiveUIList.push(target);
      if (!target.enableTouchPseudoPropagation()) {
        break;
      }
      target = target.parent();
    }
    int[] changes = mHasTouchPseudo ? new int[mActiveUIList.size() * 3] : null;
    int offset = 0;
    for (EventTarget ui : mActiveUIList) {
      if (mHasTouchPseudo) {
        changes[offset++] = ui.getSign();
        changes[offset++] = LynxTouchEvent.kPseudoStateNone;
        changes[offset++] = LynxTouchEvent.kPseudoStateActive;
      }
      ui.onPseudoStatusChanged(LynxTouchEvent.kPseudoStateNone, LynxTouchEvent.kPseudoStateActive);
    }
    dispatchPseudoStatusesChanged(changes, offset);
  }

  // When ActionMove, the touched event target may change. Disable the touch pseudo class for
  // targets not on the response chain.
  void onActionMove(MotionEvent ev, EventTarget target) {
    if (mUIOwner == null || mUIOwner.getRootUI() == null || mActiveUIList.isEmpty()
        || eventEmitter() == null) {
      return;
    }
    EventTarget newUI = target;
    LinkedList<EventTarget> list = new LinkedList<>();
    while (newUI != null) {
      list.push(newUI);
      if (!newUI.enableTouchPseudoPropagation()) {
        break;
      }
      newUI = newUI.parent();
    }

    int index = -1;
    for (int i = 0; i < mActiveUIList.size() && i < list.size(); ++i) {
      EventTarget preTarget = mActiveUIList.get(i);
      EventTarget nowTarget = list.get(i);
      if (preTarget.getSign() != nowTarget.getSign()) {
        break;
      }
      index = i;
    }

    int[] changes = mHasTouchPseudo ? new int[(mActiveUIList.size() - index - 1) * 3] : null;
    int offset = 0;
    for (int i = mActiveUIList.size() - 1; i >= index + 1; --i) {
      EventTarget ui = mActiveUIList.get(i);
      if (mHasTouchPseudo) {
        changes[offset++] = ui.getSign();
        changes[offset++] = LynxTouchEvent.kPseudoStateActive;
        changes[offset++] = LynxTouchEvent.kPseudoStateNone;
      }
      ui.onPseudoStatusChanged(LynxTouchEvent.kPseudoStateActive, LynxTouchEvent.kPseudoStateNone);
      mActiveUIList.remove(i);
    }
    dispatchPseudoStatusesChanged(changes, offset);
  }

  // When ActionUp, the touched event target may change. Disable the touch pseudo class for all
  // targets.
  private void onActionUpOrCancel(MotionEvent ev) {
    deactivatePseudoState(LynxTouchEvent.kPseudoStateAll);
  }

  private void deactivatePseudoState(int state) {
    if (eventEmitter() == null) {
      return;
    }
    int[] changes = null;
    int offset = 0;
    for (EventTarget ui : mActiveUIList) {
      int preStatus = ui.getPseudoStatus();
      int currentStatus = preStatus & ~state;
      if (mHasTouchPseudo && preStatus != currentStatus) {
        if (changes == null) {
          changes = new int[mActiveUIList.size() * 3];
        }
        changes[offset++] = ui.getSign();
        changes[offset++] = preStatus;
        changes[offset++] = currentStatus;
      }
      ui.onPseudoStatusChanged(preStatus, currentStatus);
    }
    dispatchPseudoStatusesChanged(changes, offset);
  }

  private void dispatchPseudoStatusesChanged(int[] changes, int length) {
    if (length == 0) {
      return;
    }
    eventEmitter().onPseudoStatusesChanged(
        length == changes.length ? changes : Arrays.copyOf(changes, length));
  }

  // dispatch event for touch* .
  // TODO(hexionghui): Merge two dispatchEvent interfaces into one.
  private void dispatchEvent(String eventName, MotionEvent ev, JavaOnlyMap map) {
    recordTouchFrame(eventName, ev);
    mFirstLynxTouchEvent = initialFirstLynxTouchEvent(mActiveUI, eventName, ev);
    mFirstLynxTouchEvent.setMotionEvent(ev);
    LynxTouchEvent event = new LynxTouchEvent(eventName, map);
    event.setMotionEvent(ev);
    event.setActiveTargetMap(mActiveTargetMap);
    event.setTarget(mActiveUI);
    event.setTimestamp(mTimestamp);
    markDispatchInCurrentLynxPageOnly(event);
    if (mGestureArenaManager != null) {
      mGestureArenaManager.dispatchBubbleTouchEvent(eventName, mFirstLynxTouchEvent);
    }
    eventEmitter().sendMultiTouchEvent(event);
  }

  // dispatch event for tap, click, longpress.
  private void dispatchEvent(EventTarget target, String eventName, MotionEvent ev) {
    dispatchEvent(target, eventName, ev, 0);
  }

  private void dispatchEvent(
      EventTarget target, String eventName, MotionEvent ev, int pointerIndex) {
    recordTouchFrame(eventName, ev);
    Point touchEventPoint = new Point(ev.getX(pointerIndex), ev.getY(pointerIndex));
    mTargetPoint = convertToViewPoint(mActiveUI, touchEventPoint);
    LynxTouchEvent.Point pagePoint = touchEventPoint;
    PointF point = LynxUIHelper.convertPointFromUIToScreen(
        mUIOwner.getRootUI(), new PointF(pagePoint.getX(), pagePoint.getY()));
    LynxTouchEvent.Point clientPoint = new Point(point.x, point.y);
    if (mTouchEventSource != null) {
      PayloadPointSet sourcePoints = resolvePayloadPointsFromTouchEventSource(pagePoint);
      if (sourcePoints != null) {
        pagePoint = sourcePoints.getPagePoint();
        clientPoint = sourcePoints.getClientPoint();
      }
    }
    mFirstLynxTouchEvent =
        new LynxTouchEvent(target.getSign(), eventName, clientPoint, pagePoint, mTargetPoint);
    if (mUIOwner.getContext().getEnableCurrentTargetTouchPosition()) {
      mFirstLynxTouchEvent.setCurrentTargetPointMap(
          buildCurrentTargetPointMap(target, touchEventPoint, eventName));
    }
    mFirstLynxTouchEvent.setMotionEvent(ev);
    mFirstLynxTouchEvent.setTarget(mActiveUI);
    mFirstLynxTouchEvent.setTimestamp(mTimestamp);
    markDispatchInCurrentLynxPageOnly(mFirstLynxTouchEvent);

    if (EVENT_TOUCH_START.equals(eventName)) {
      inspectHitTarget();
      if (LynxEnv.inst().isHighlightTouchEnabled()) {
        showMessageOnConsole(TAG + ": hit the target with sign = " + target.getSign(),
            LogBoxLogLevel.Info.ordinal());
      }
    }

    if (eventEmitter() == null) {
      LLog.i(TAG, "dispatchEvent failed since eventEmitter() null");
      return;
    }

    // dispatch bubble touch event to gesture arena
    if (mGestureArenaManager != null) {
      mGestureArenaManager.dispatchBubbleTouchEvent(eventName, mFirstLynxTouchEvent);
    }
    eventEmitter().sendTouchEvent(mFirstLynxTouchEvent);
  }

  /**
   * Used to output logs to the console of DevTool. This function is effective only when DevTool is
   * connected.
   * @param msg Information related to event processing.
   * @param level The log level.
   */
  // TODO(hexionghui): Postpone string concatenation and encapsulate the method in LynxDevtool.
  private void showMessageOnConsole(String msg, int level) {
    if (mUIOwner.getRootUI() == null || mUIOwner.getRootUI().getBodyView() == null) {
      return;
    }
    LynxBaseInspectorController inspectorController =
        ((LynxView) mUIOwner.getRootUI().getBodyView()).getBaseInspectorController();
    if (inspectorController == null) {
      return;
    }
    inspectorController.showMessageOnConsole(msg, level);
  }

  /**
   * Used to highlight the nodes that are actually touched. This function takes effect only when
   * LynxDevtool and HighlightTouch are turned on.
   */
  private void inspectHitTarget() {
    if (!LynxEnv.inst().isHighlightTouchEnabled() || mActiveUI == null
        || mUIOwner.getRootUI() == null || mUIOwner.getRootUI().getBodyView() == null) {
      return;
    }
    LynxBaseInspectorOwner inspectorOwner =
        ((LynxView) mUIOwner.getRootUI().getBodyView()).getBaseInspectorOwner();
    if (inspectorOwner == null) {
      return;
    }
    try {
      JSONObject json = new JSONObject();
      json.put("id", 1);
      json.put("method", "DOM.setAttributesAsText");
      if (mPreTarget != null && mPreTargetInlineCSSText != null) {
        JSONObject params = new JSONObject();
        params.put("nodeId", mPreTarget.getSign());
        params.put("text", String.format("style=\"%s\"", mPreTargetInlineCSSText));
        params.put("name", "style");
        json.put("params", params);
        inspectorOwner.invokeCDPFromSDK(json.toString(), new CDPResultCallback() {
          @Override
          public void onResult(String result) {
            LLog.i(TAG, "DOM.setAttributesAsText:" + result);
          }
        });
      }

      json.put("method", "CSS.getInlineStylesForNode");
      JSONObject params = new JSONObject();
      params.put("nodeId", mActiveUI.getSign());
      json.put("params", params);
      inspectorOwner.invokeCDPFromSDK(json.toString(), new CDPResultCallback() {
        @Override
        public void onResult(String result) {
          try {
            setAttributeByInvokeCDP(json, params, inspectorOwner, result);
          } catch (JSONException e) {
            LLog.e(TAG, "setAttributeByInvokeCDP error:" + e.toString());
          }
        }
      });

    } catch (Exception e) {
      LLog.e(TAG, "inspectHitTarget json generate error");
    }
  }

  private void setAttributeByInvokeCDP(JSONObject json, JSONObject params,
      LynxBaseInspectorOwner inspectorOwner, String inlineStyle) throws JSONException {
    String regex = "\"cssText\"\\s*:\\s*\"([^\"]*)\"";
    Pattern pattern = Pattern.compile(regex);
    Matcher matcher = pattern.matcher(inlineStyle);
    if (matcher.find()) {
      mPreTargetInlineCSSText = matcher.group(1);
    }

    String cssText = (mPreTargetInlineCSSText != null ? mPreTargetInlineCSSText : "")
        + "background-color:#9CC4E6;border-width:2px;border-color:red;";
    json.put("method", "DOM.setAttributesAsText");
    params.put("text", String.format("style=\"%s\"", cssText));
    params.put("name", "style");
    json.put("params", params);
    inspectorOwner.invokeCDPFromSDK(json.toString(), new CDPResultCallback() {
      @Override
      public void onResult(String result) {
        LLog.i(TAG, "DOM.setAttributesAsText:" + result);
      }
    });
  }

  private boolean shouldTriggerMove(MotionEvent ev, int pointerIndex) {
    if (mShouldCheckMove) {
      float distanceX = ev.getX(pointerIndex) - mDownPoint.x;
      float distanceY = ev.getY(pointerIndex) - mDownPoint.y;
      if (Math.abs(distanceX) > mMoveSlop || Math.abs(distanceY) > mMoveSlop) {
        mShouldCheckMove = false;
        return true;
      }
      return false;
    }
    return true;
  }

  public boolean handleFirstTouchDown(MotionEvent ev, UIGroup rootUi) {
    mFirstFingerDownPoint.setX(0);
    mFirstFingerDownPoint.setY(0);
    mActiveUI = findUI(ev, 0, rootUi);
    LynxTouchEvent.Point pagePoint = new Point(ev.getX(), ev.getY());
    mFirstFingerDownPoint = pagePoint;
    if (mActiveUI instanceof LynxBaseUI) {
      mFirstFingerDownPoint = convertToViewPoint(mActiveUI, pagePoint);
    }
    if (mActiveUI != null
        && mActiveUI.eventThrough(mFirstFingerDownPoint.getX(), mFirstFingerDownPoint.getY())) {
      return false;
    }
    initTouchEnv(ev);
    initClickEnv();
    initPanInterceptEnv();
    mActiveUIMap.put(ev.getPointerId(0), new EventTargetDetail(mActiveUI, ev.getX(0), ev.getY(0)));
    mActiveTargetMap.put(mActiveUI.getSign(), mActiveUI);

    // set the active ui to gesture arena
    if (mGestureArenaManager != null) {
      mGestureArenaManager.setActiveUIToArenaAtDownEvent(mActiveUI);
    }
    updateLongPressTimeout();

    if (mEnableMultiTouch) {
      JavaOnlyMap map = new JavaOnlyMap();
      addMap(map, ev, 0);
      dispatchEvent(EVENT_TOUCH_START, ev, map);
    } else {
      dispatchEvent(mActiveUI, EVENT_TOUCH_START, ev);
    }

    // TODO(hexionghui): For the :active logic, it should only support single finger. But on the
    // Android side, touching two fingers at the same time will trigger onTouchEvent twice,
    // causing the :active on the Android side to also take effect when two fingers touch it at
    // the same time.
    onActionDown(ev);

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleFirstTouchDown(
              ev, childLynxPageUI);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
    return true;
  }

  public void handleOtherTouchDown(MotionEvent ev, UIGroup rootUi) {
    mHasMultiTouch = true;
    // mActiveUIMap should always be updated rather than controlled by mEnableMultiTouch to
    // prevent NPE errors in onTouchMove.
    int index = ev.getActionIndex();
    EventTarget active_target = findUI(ev, index, rootUi);
    mActiveUIMap.put(ev.getPointerId(index),
        new EventTargetDetail(active_target, ev.getX(index), ev.getY(index)));
    mActiveTargetMap.put(active_target.getSign(), active_target);
    if (mEnableMultiTouch) {
      JavaOnlyMap map = new JavaOnlyMap();
      addMap(map, ev, index);
      dispatchEvent(EVENT_TOUCH_START, ev, map);
    }

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleOtherTouchDown(
              ev, childLynxPageUI);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void handleTouchMove(MotionEvent ev) {
    // Fall back to index 0 to keep dispatching moves after the first finger lifts.
    int pointerIndex = Math.max(ev.findPointerIndex(mFirstPointerId), 0);
    if (shouldTriggerMove(ev, pointerIndex)) {
      mTouchMoving = true;
      if (mEnableMultiTouch) {
        JavaOnlyMap map = new JavaOnlyMap();
        for (int index = 0; index < ev.getPointerCount(); ++index) {
          if (onTouchMove(ev, index)) {
            addMap(map, ev, index);
          }
        }
        dispatchEvent(EVENT_TOUCH_MOVE, ev, map);
      } else if (onTouchMove(ev, pointerIndex)) {
        dispatchEvent(mActiveUI, EVENT_TOUCH_MOVE, ev, pointerIndex);
      }
    }

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleTouchMove(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void handleOtherTouchUp(MotionEvent ev) {
    int index = ev.getActionIndex();
    int pointerId = ev.getPointerId(index);
    boolean firstPointerUp = pointerId == mFirstPointerId;
    if (firstPointerUp) {
      mFirstPointerId = INVALID_POINTER_ID;
      // The remaining pointers can move without waiting on the first pointer.
      mShouldCheckMove = false;
    }
    if (mEnableMultiTouch) {
      if (firstPointerUp) {
        onActionUpOrCancel(ev);
      }
      JavaOnlyMap map = new JavaOnlyMap();
      addMap(map, ev, index);
      dispatchEvent(EVENT_TOUCH_END, ev, map);
    }
    mActiveUIMap.remove(pointerId);

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleOtherTouchUp(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void handleFirstTouchUp(MotionEvent ev) {
    if (mActiveUI != null && !mActiveUI.ignoreFocus() && !mGestureRecognized
        && canRespondTapOrClick(mActiveUI) == -1
        && canRespondTapOrClickWhenUISlideWithProps(mActiveUI) == -1) {
      EventTarget prevActiveUI = mFocusedUI;
      mFocusedUI = mActiveUI;
      if (mActiveUI != prevActiveUI) {
        if (mActiveUI != null && mActiveUI.isFocusable()) {
          mActiveUI.onFocusChanged(true, prevActiveUI != null && prevActiveUI.isFocusable());
        }
        if (prevActiveUI != null && prevActiveUI.isFocusable()) {
          prevActiveUI.onFocusChanged(false, mActiveUI != null && mActiveUI.isFocusable());
        }
      }
    }

    if (mEnableMultiTouch) {
      JavaOnlyMap map = new JavaOnlyMap();
      addMap(map, ev, 0);
      dispatchEvent(EVENT_TOUCH_END, ev, map);
    } else {
      dispatchEvent(mActiveUI, EVENT_TOUCH_END, ev);
    }
    // TODO(hexionghui): Fix the problem: In single-finger mode, only when the last finger
    // is lifted, :active will be disabled.
    onActionUpOrCancel(ev);

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleFirstTouchUp(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void handleTouchCancel(MotionEvent ev) {
    if (mEnableMultiTouch) {
      JavaOnlyMap map = new JavaOnlyMap();
      for (EventTargetDetail detail : mActiveUIMap.values()) {
        addMap(map, ev, 0);
      }
      dispatchEvent(EVENT_TOUCH_CANCEL, ev, map);
    } else {
      dispatchEvent(mActiveUI, EVENT_TOUCH_CANCEL, ev);
    }

    onActionUpOrCancel(ev);

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().handleTouchCancel(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void dispatchActiveUITouch(MotionEvent ev) {
    if (mActiveUI != null) {
      mActiveUI.dispatchTouch(ev);
    }

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext().getTouchEventDispatcher().dispatchActiveUITouch(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  private void dispatchTouchEventToGestureArena(MotionEvent ev) {
    if (mGestureArenaManager != null) {
      mDispatchingGestureArena = true;
      try {
        mGestureArenaManager.dispatchTouchEventToArena(ev, mFirstLynxTouchEvent);
      } finally {
        mDispatchingGestureArena = false;
        if (mPendingPlatformGestureStatusCheck) {
          // Gesture handlers may report terminal status while the arena is still dispatching this
          // event. Defer the release check until dispatch finishes so simultaneous active handlers
          // can keep native parent interception disabled.
          mPendingPlatformGestureStatusCheck = false;
          updatePlatformGestureProtectionFromArena();
        }
      }
    }

    if (mActiveUI != null && mActiveUI.getChildrenLynxPageUI() != null) {
      UIBody childLynxPageUI = (UIBody) mActiveUI.getChildrenLynxPageUI().get(
          String.valueOf(System.identityHashCode(mActiveUI)));
      if (childLynxPageUI != null && childLynxPageUI.getLynxContext() != null
          && childLynxPageUI.getLynxContext().getTouchEventDispatcher() != null) {
        PointF originalLocation = moveEventToChildLynxPage(ev);
        try {
          childLynxPageUI.getLynxContext()
              .getTouchEventDispatcher()
              .dispatchTouchEventToGestureArena(ev);
        } finally {
          restoreEventLocation(ev, originalLocation);
        }
      }
    }
  }

  public void onPlatformGestureStatusChanged(int status) {
    if (!mEnablePlatformGesture) {
      resetPlatformGestureProtection();
      return;
    }
    if (status == GestureConstants.LYNX_STATE_ACTIVE) {
      mIsPlatformGestureActive = true;
      requestNativeDisallowIntercept(true);
    } else if (isPlatformGestureTerminalStatus(status)) {
      checkPlatformGestureProtectionAfterStatusChange();
    }
  }

  public boolean onInterceptTouchEvent(MotionEvent ev) {
    if (mEnablePlatformGesture) {
      return mIsPlatformGestureActive;
    }
    return false;
  }

  private IPaintingContext getPlatformEventPaintingContext() {
    if (mUIOwner == null) {
      return null;
    }
    LynxContext context = mUIOwner.getContext();
    if (context == null || !context.isFragmentLayerRenderOn()) {
      return null;
    }
    return mUIOwner.getPaintingContext();
  }

  private int getPlatformEventRootSign(UIGroup rootUi) {
    if (rootUi != null) {
      return rootUi.getSign();
    }
    return mUIOwner != null ? mUIOwner.getRootSign() : -1;
  }

  private void updateLongPressTimeout() {
    int longPressDuration = ViewConfiguration.getLongPressTimeout();
    if (mUIOwner.getContext().getLongPressDuration() >= 0) {
      longPressDuration = mUIOwner.getContext().getLongPressDuration();
    }
    mDetector.setLongPressTimeout(longPressDuration);
  }

  private boolean handlePlatformMotionEvent(
      MotionEvent ev, UIGroup rootUi, IPaintingContext paintingContext) {
    int rootSign = getPlatformEventRootSign(rootUi);
    boolean consumed = paintingContext.dispatchPlatformMotionEvent(ev, rootSign);
    int action = ev.getActionMasked();
    if (action == MotionEvent.ACTION_DOWN) {
      mBlockNativeEvent = consumed
          && (paintingContext.getPlatformEventBehavior()
                 & IPaintingContext.EVENT_BEHAVIOR_BLOCK_NATIVE_EVENT)
              != 0;
    }
    if (mUIOwner.getContext().getEnableRawInput()) {
      requestNativeDisallowIntercept(true);
      return true;
    }
    if (action == MotionEvent.ACTION_UP && consumed) {
      paintingContext.dispatchPlatformFocus();
    }
    if (action == MotionEvent.ACTION_DOWN) {
      mPlatformConsumeSlideEventAngles = consumed
              && (paintingContext.getPlatformEventBehavior()
                     & IPaintingContext.EVENT_BEHAVIOR_HAS_CONSUME_SLIDE_EVENT)
                  != 0
          ? paintingContext.getPlatformConsumeSlideEventAngles()
          : null;
      mDownPoint = new PointF(ev.getX(), ev.getY());
      // Keep the native hit target for the whole touch sequence, including additional pointers.
      mActiveUI =
          consumed ? mUIOwner.findLynxUIBySign(paintingContext.getPlatformTouchTargetSign()) : null;
      if (consumed) {
        updateLongPressTimeout();
      }
    } else if (action == MotionEvent.ACTION_UP && consumed) {
      paintingContext.dispatchPlatformTap();
    }
    if (!consumed) {
      return false;
    }

    if (mActiveUI != null) {
      mActiveUI.dispatchTouch(ev);
    }

    mDetector.onTouchEvent(ev);
    return true;
  }

  public boolean onTouchEvent(MotionEvent ev, UIGroup rootUi) {
    IPaintingContext paintingContext = getPlatformEventPaintingContext();
    if (paintingContext != null) {
      return handlePlatformMotionEvent(ev, rootUi, paintingContext);
    }

    mTimestamp = System.currentTimeMillis();
    int action = ev.getActionMasked();
    boolean shouldResetEnv = false;
    if (action == MotionEvent.ACTION_DOWN) {
      mActiveEventRootUI = resolveEventRootUI(rootUi);
      mDispatchInCurrentLynxPageOnly = shouldDispatchInCurrentLynxPageOnly(rootUi);
      mIsPlatformGestureActive = false;
      if (!handleFirstTouchDown(ev, mActiveEventRootUI)) {
        mActiveEventRootUI = null;
        mDispatchInCurrentLynxPageOnly = false;
        LLog.i(TAG, "hit event through");
        return false;
      }
    } else if (action == MotionEvent.ACTION_POINTER_DOWN) {
      handleOtherTouchDown(ev, getActiveEventRootUI());
    } else {
      if (mActiveUI != null && !mActiveUIMap.isEmpty()) {
        if (mActiveUI.eventThrough(mFirstFingerDownPoint.getX(), mFirstFingerDownPoint.getY())) {
          LLog.i(TAG, "hit event through");
          if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            resetPlatformGestureProtection();
          }
          return false;
        }
        switch (action) {
          case MotionEvent.ACTION_MOVE:
            handleTouchMove(ev);
            break;
          case MotionEvent.ACTION_POINTER_UP:
            handleOtherTouchUp(ev);
            break;
          case MotionEvent.ACTION_UP:
            handleFirstTouchUp(ev);
            fireClick(ev);
            // TODO(hexionghui): The tap event should be triggered by the first finger being lifted,
            // not the last finger being lifted.
            fireTap(ev);
            shouldResetEnv = true;
            break;
          case MotionEvent.ACTION_CANCEL:
            handleTouchCancel(ev);
            shouldResetEnv = true;
            break;
          default:
            break;
        }
      }
    }

    if (mActiveUI != null
        && mActiveUI.eventThrough(mFirstFingerDownPoint.getX(), mFirstFingerDownPoint.getY())) {
      LLog.i(TAG, "hit event through");
      if (shouldResetEnv) {
        resetEnvForTouchSequence();
      }
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        resetPlatformGestureProtection();
      }
      return false;
    }

    dispatchActiveUITouch(ev);
    mDetector.onTouchEvent(ev);

    // dispatch touch event to gesture arena
    dispatchTouchEventToGestureArena(ev);

    if (shouldResetEnv) {
      resetEnvForTouchSequence();
    }

    if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
      resetPlatformGestureProtection();
    }
    return true;
  }

  private void addMap(JavaOnlyMap map, MotionEvent ev, int index) {
    EventTargetDetail detail = mActiveUIMap.get(ev.getPointerId(index));
    if (detail == null) {
      return;
    }

    EventTarget activeUI = detail.getUI();
    String sign = String.valueOf(activeUI.getSign());
    ReadableArray events = map.getArray(sign);
    JavaOnlyArray event = new JavaOnlyArray();

    LynxTouchEvent.Point pagePoint = new Point(ev.getX(index), ev.getY(index));
    LynxTouchEvent.Point targetPoint = pagePoint;
    if (activeUI instanceof LynxBaseUI) {
      targetPoint = convertToViewPoint(activeUI, pagePoint);
    }
    PointF point = LynxUIHelper.convertPointFromUIToScreen(
        mUIOwner.getRootUI(), new PointF(pagePoint.getX(), pagePoint.getY()));
    LynxTouchEvent.Point clientPoint = new Point(point.x, point.y);
    if (mTouchEventSource != null) {
      PayloadPointSet sourcePoints = resolvePayloadPointsFromTouchEventSource(pagePoint);
      if (sourcePoints != null) {
        pagePoint = sourcePoints.getPagePoint();
        clientPoint = sourcePoints.getClientPoint();
      }
    }

    event.add(ev.getPointerId(index));
    event.add(clientPoint.getX());
    event.add(clientPoint.getY());
    event.add(pagePoint.getX());
    event.add(pagePoint.getY());
    event.add(targetPoint.getX());
    event.add(targetPoint.getY());
    if (events != null) {
      events.asArrayList().add(event);
    } else {
      JavaOnlyArray newEvents = new JavaOnlyArray();
      newEvents.add(event);
      map.putArray(sign, newEvents);
    }
  }

  public void setFocusedUI(LynxBaseUI focusedUI) {
    mFocusedUI = focusedUI;
  }

  private LynxTouchEvent.Point convertToViewPoint(
      EventTarget activeUI, LynxTouchEvent.Point pagePoint) {
    if (activeUI instanceof LynxBaseUI) {
      LynxBaseUI ui = (LynxBaseUI) activeUI;
      if (mTouchEventSource != null) {
        LynxTouchEvent.Point pointFromTouchEventSource =
            convertToViewPointFromTouchEventSource(ui, pagePoint);
        if (pointFromTouchEventSource != null) {
          return pointFromTouchEventSource;
        }
      }
      if (mUIOwner.getContext().getEnableTransformedTouchPosition()) {
        PointF viewPos = LynxUIHelper.convertPointFromUIToAnotherUI(
            mUIOwner.getRootUI(), ui, new PointF(pagePoint.getX(), pagePoint.getY()));
        return new Point(viewPos.x, viewPos.y);
      }
      RectF viewRect = LynxUIHelper.convertRectFromUIToRootUI(
          ui, new RectF(0, 0, ui.getWidth(), ui.getHeight()));
      LynxTouchEvent.Point viewPoint =
          new Point(pagePoint.getX() - viewRect.left, pagePoint.getY() - viewRect.top);
      return viewPoint;
    }
    return pagePoint;
  }

  private HashMap<Integer, LynxTouchEvent.Point> buildCurrentTargetPointMap(
      EventTarget target, LynxTouchEvent.Point pagePoint, String eventName) {
    HashMap<Integer, LynxTouchEvent.Point> pointMap = new HashMap<>();
    EventTarget current = target;
    while (current != null) {
      if (current instanceof LynxBaseUI && shouldCollectCurrentTargetPoint(current, eventName)) {
        LynxBaseUI coordinateTarget = (LynxBaseUI) current;
        if (coordinateTarget instanceof UIShadowProxy) {
          coordinateTarget = ((UIShadowProxy) coordinateTarget).getChild();
        }
        pointMap.put(current.getSign(), convertToViewPoint(coordinateTarget, pagePoint));
      }
      EventTarget parent = current.parent();
      if (parent == current) {
        break;
      }
      current = parent;
    }
    return pointMap;
  }

  static boolean shouldCollectCurrentTargetPoint(EventTarget current, String eventName) {
    return LynxUIOwner.hasResponseChainEvent(current.getEvents(), eventName);
  }

  @Nullable
  private LynxTouchEvent.Point convertToViewPointFromTouchEventSource(
      LynxBaseUI ui, LynxTouchEvent.Point pointInTouchEventSource) {
    if (!ui.isFlatten() && ui instanceof LynxUI && ((LynxUI) ui).getView() != null) {
      PointF pointInTargetView =
          ViewHelper.convertPointFromViewToAnother(mTouchEventSource, ((LynxUI) ui).getView(),
              new PointF(pointInTouchEventSource.getX(), pointInTouchEventSource.getY()));
      return new Point(pointInTargetView.x, pointInTargetView.y);
    }
    if (ui.isFlatten() && ui.getDrawParent() instanceof LynxUI
        && ((LynxUI) ui.getDrawParent()).getView() != null) {
      View drawParentView = ((LynxUI) ui.getDrawParent()).getView();
      PointF pointInDrawParent =
          ViewHelper.convertPointFromViewToAnother(mTouchEventSource, drawParentView,
              new PointF(pointInTouchEventSource.getX(), pointInTouchEventSource.getY()));
      return new Point(pointInDrawParent.x + drawParentView.getScrollX() - ui.getOriginLeft(),
          pointInDrawParent.y + drawParentView.getScrollY() - ui.getOriginTop());
    }
    return null;
  }

  private LynxTouchEvent initialFirstLynxTouchEvent(
      EventTarget activeUI, String type, MotionEvent ev) {
    LynxTouchEvent.Point touchEventPoint = new LynxTouchEvent.Point(ev.getX(), ev.getY());
    LynxTouchEvent.Point pagePoint = touchEventPoint;
    PointF point = LynxUIHelper.convertPointFromUIToScreen(
        mUIOwner.getRootUI(), new PointF(pagePoint.getX(), pagePoint.getY()));
    LynxTouchEvent.Point clientPoint = new Point(point.x, point.y);
    if (mTouchEventSource != null) {
      PayloadPointSet sourcePoints = resolvePayloadPointsFromTouchEventSource(pagePoint);
      if (sourcePoints != null) {
        pagePoint = sourcePoints.getPagePoint();
        clientPoint = sourcePoints.getClientPoint();
      }
    }
    LynxTouchEvent event =
        new LynxTouchEvent(activeUI.getSign(), type, clientPoint, pagePoint, mTargetPoint);
    if (mUIOwner.getContext().getEnableCurrentTargetTouchPosition()) {
      event.setCurrentTargetPointMap(buildCurrentTargetPointMap(activeUI, touchEventPoint, type));
    }
    return event;
  }

  @Nullable
  private PayloadPointSet resolvePayloadPointsFromTouchEventSource(
      LynxTouchEvent.Point localPoint) {
    if (mTouchEventSource == null || mUIOwner == null || mUIOwner.getRootUI() == null
        || mUIOwner.getRootUI().getView() == null) {
      return null;
    }
    View rootView = mUIOwner.getRootUI().getView();
    PointF screenPoint = LynxUIHelper.convertPointInViewToScreen(
        mTouchEventSource, new PointF(localPoint.getX(), localPoint.getY()));
    PointF rootOriginOnScreen =
        LynxUIHelper.convertPointInViewToScreen(rootView, new PointF(0.0f, 0.0f));
    PointF clientOriginOnScreen =
        LynxUIHelper.convertPointInViewToScreen(rootView.getRootView(), new PointF(0.0f, 0.0f));
    return new PayloadPointSet(
        new Point(screenPoint.x - rootOriginOnScreen.x, screenPoint.y - rootOriginOnScreen.y),
        new Point(screenPoint.x - clientOriginOnScreen.x, screenPoint.y - clientOriginOnScreen.y));
  }

  private EventEmitter eventEmitter() {
    return mUIOwner.getContext().getEventEmitter();
  }

  private UIGroup resolveEventRootUI(UIGroup rootUi) {
    return rootUi != null ? rootUi : mUIOwner.getRootUI();
  }

  private UIGroup getActiveEventRootUI() {
    return mActiveEventRootUI != null ? mActiveEventRootUI : mUIOwner.getRootUI();
  }

  private boolean shouldDispatchInCurrentLynxPageOnly(UIGroup rootUi) {
    return rootUi != null && rootUi != mUIOwner.getRootUI();
  }

  private void markDispatchInCurrentLynxPageOnly(LynxTouchEvent event) {
    if (mDispatchInCurrentLynxPageOnly) {
      event.setEventID(CURRENT_LYNX_PAGE_ONLY_EVENT_ID);
    }
  }

  private EventTarget findUI(MotionEvent ev, int pointerIndex, UIGroup rootUi) {
    if (rootUi == null) {
      rootUi = mUIOwner.getRootUI();
    }
    return rootUi.hitTest(ev.getX(pointerIndex), ev.getY(pointerIndex));
  }

  private boolean eventOutSideActiveList(MotionEvent ev, EventTarget target) {
    if (mUIOwner == null || mUIOwner.getRootUI() == null) {
      return true;
    }
    EventTarget newUI = target;
    LinkedList<EventTarget> list = new LinkedList<>();
    while (newUI != null) {
      list.push(newUI);
      newUI = newUI.parent();
    }
    if (list.size() < mActiveClickList.size()) {
      return true;
    }
    for (int i = 0; i < mActiveClickList.size(); ++i) {
      EventTarget ui = mActiveClickList.get(i);
      if (ui == null || ui != list.get(i)) {
        return true;
      }
    }
    return false;
  }

  private class Listener extends GestureRecognizer.SimpleOnGestureListener {
    @Override
    public void onLongPress(MotionEvent e) {
      fireLongpress(e);
      super.onLongPress(e);
    }
  }

  public void reset() {
    mBlockNativeEvent = false;
    mPlatformConsumeSlideEventAngles = null;
    mCanConsumeSlideEvent = false;
    mConsumeSlideEvent = EventTarget.EnableStatus.Undefined;
    mActiveUI = null;
    mFirstPointerId = INVALID_POINTER_ID;
    mFocusedUI = null;
    mActiveClickList.clear();
  }

  public void startInterceptPanGestures(EventTarget.PanInterceptDirection direction) {
    if (mFirstPanInterceptTargetWithoutDirection != null) {
      mFirstPanInterceptTargetWithoutDirection.setPanInterceptAncestors(false);
    }
    mFirstPanInterceptTarget = getFirstPanInterceptDirectionTarget(direction);
    EventTarget.PanInterceptScope scope = getPanInterceptScope(mFirstPanInterceptTarget);
    if (mFirstPanInterceptTarget != null && scope != EventTarget.PanInterceptScope.None) {
      switch (scope) {
        case Self:
          mFirstPanInterceptTarget.setPanInterceptSelf(true);
          break;
        case Ancestors:
          mFirstPanInterceptTarget.setPanInterceptAncestors(true);
          break;
        case Descendants:
          mFirstPanInterceptTarget.setPanInterceptDescendants(true);
          break;
        case SelfAndAncestors:
          mFirstPanInterceptTarget.setPanInterceptSelf(true);
          mFirstPanInterceptTarget.setPanInterceptAncestors(true);
          break;
        case SelfAndDescendants:
          mFirstPanInterceptTarget.setPanInterceptSelf(true);
          mFirstPanInterceptTarget.setPanInterceptDescendants(true);
          break;
        case All:
          mFirstPanInterceptTarget.setPanInterceptSelf(true);
          mFirstPanInterceptTarget.setPanInterceptAncestors(true);
          mFirstPanInterceptTarget.setPanInterceptDescendants(true);
          break;
        default:
          break;
      }
    }
  }

  public EventTarget getFirstPanInterceptDirectionTarget(
      EventTarget.PanInterceptDirection direction) {
    if (direction == EventTarget.PanInterceptDirection.None) {
      return null;
    }
    EventTarget target = mActiveUI;
    while (target != null && target.parent() != target) {
      if (target.panInterceptDirection() == direction) {
        return target;
      }
      target = target.parent();
    }
    return null;
  }

  public EventTarget.PanInterceptScope getPanInterceptScope(EventTarget target) {
    if (target == null) {
      return EventTarget.PanInterceptScope.None;
    }
    return target.panInterceptScope();
  }
}

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import android.graphics.PointF;
import android.util.SparseArray;
import android.view.MotionEvent;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.tasm.behavior.BehaviorRegistry;
import com.lynx.tasm.behavior.IPaintingContext;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.ui.MeaningfulPaintingArea;
import com.lynx.tasm.behavior.ui.UIBody;
import java.util.ArrayList;
import java.util.List;

/**
 * Wrap the native object only to manage the lifetime on Java side.
 * All operations are implemented on the native object and called directly
 * by the pipeline.
 */
public class NativePaintingContext implements IPaintingContext {
  private static final int PLATFORM_EVENT_TARGET_INFO_SIZE = 2;
  private static final int PLATFORM_EVENT_TARGET_SIGN_INDEX = 0;
  private static final int PLATFORM_EVENT_RENDERER_HOST_SIGN_INDEX = 1;

  private static final class PlatformEventState {
    int behavior;
    int singleTouchId = -1;
    boolean active;
    @Nullable int[] targetInfo;
    @Nullable float[] angles;
  }

  private long mNativePtr = 0;
  private final SparseArray<PlatformEventState> mEventStates = new SparseArray<>();

  @NonNull private final PlatformRendererContext mPlatformRendererContext;
  private boolean mDestroyed = false;
  private long mTextra = 0;
  private LynxContext mContext;

  public NativePaintingContext(
      UIBody.UIBodyView rootView, LynxContext context, BehaviorRegistry behaviorRegistry) {
    mPlatformRendererContext = new PlatformRendererContext(rootView, context, behaviorRegistry);
    mContext = context;
    if (context.isTextServiceModeOn() && context.getTextService() != null) {
      mTextra = context.getTextService().createTextLayoutAPI(context);
    }
    mNativePtr = nativeCreatePaintingContext(this, mPlatformRendererContext.getNativePtr(),
        mPlatformRendererContext.getTextLayout(), mTextra);
  }

  @Override
  public void destroy() {
    if (mDestroyed) {
      return;
    }
    mDestroyed = true;
    mEventStates.clear();

    if (mNativePtr != 0) {
      nativeDestroy(mNativePtr);
      mNativePtr = 0;
    }
    mPlatformRendererContext.destroy();
    // TextLayoutTextra owns mTextra and releases it on native teardown.
    mTextra = 0;
    mContext = null;
  }

  @Override
  public long getNativePaintingContextPtr() {
    return mNativePtr;
  }

  @Override
  public PointF convertPointInViewToScreen(int sign, PointF point) {
    return mPlatformRendererContext.convertPointInViewToScreen(sign, point);
  }

  public int getTargetWidth(int sign) {
    return mPlatformRendererContext.getTargetWidth(sign);
  }

  public int getTargetHeight(int sign) {
    return mPlatformRendererContext.getTargetHeight(sign);
  }

  public void attachUIBodyView(UIBody.UIBodyView view) {
    mPlatformRendererContext.setRootView(view);
  }

  @Override
  public void setLynxEngineActorForPlatformContextRef(long ptr) {
    if (mNativePtr == 0 || mDestroyed) {
      return;
    }
    nativeSetLynxEngineActorForPlatformContextRef(mNativePtr, ptr);
  }

  private int getPageRootSign() {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    return owner != null ? owner.getRootSign() : -1;
  }

  private PlatformEventState getOrCreateEventState(int rootSign) {
    PlatformEventState state = mEventStates.get(rootSign);
    if (state == null) {
      state = new PlatformEventState();
      mEventStates.put(rootSign, state);
    }
    return state;
  }

  @Override
  public boolean dispatchPlatformMotionEvent(MotionEvent ev, int rootSign) {
    if (mNativePtr == 0 || mDestroyed) {
      return false;
    }

    int actionMasked = ev.getActionMasked();
    PlatformEventState state = actionMasked == MotionEvent.ACTION_DOWN
        ? getOrCreateEventState(rootSign)
        : mEventStates.get(rootSign);
    if (state == null) {
      return false;
    }
    if (actionMasked == MotionEvent.ACTION_DOWN) {
      state.singleTouchId =
          mContext.getEnableRawInput() || mContext.getEnableMultiTouch() ? -1 : ev.getPointerId(0);
    }
    int actionType = getPlatformActionType(actionMasked);
    boolean singleTouch = state.singleTouchId >= 0;
    boolean dispatchActionPointerOnly = actionType != actionMasked;
    if (singleTouch && dispatchActionPointerOnly) {
      return state.active;
    }
    int pointerCount = singleTouch || dispatchActionPointerOnly ? 1 : ev.getPointerCount();
    // iEventData: [event_type, action_type, event_source, pointer_count, root_sign, ...]
    int[] iEventData = {0, actionType, ev.getSource(), pointerCount, rootSign};
    // fEventData: [pointer_id, pointer_x, pointer_y, ...]
    float[] fEventData = new float[pointerCount * 3];
    for (int i = 0; i < pointerCount; i++) {
      int pointerIndex = dispatchActionPointerOnly ? ev.getActionIndex() : i;
      int base = i * 3;
      fEventData[base] = singleTouch ? state.singleTouchId : ev.getPointerId(pointerIndex);
      fEventData[base + 1] = ev.getX(pointerIndex);
      fEventData[base + 2] = ev.getY(pointerIndex);
    }
    int eventBehavior =
        nativeDispatchPlatformInputEvent(mNativePtr, iEventData, fEventData, ev.getEventTime());
    boolean consumed = (eventBehavior & EVENT_BEHAVIOR_EVENT_THROUGH) == 0;
    if (actionMasked == MotionEvent.ACTION_DOWN) {
      state.behavior = eventBehavior;
      state.active = consumed;
      state.targetInfo = consumed ? nativeGetPlatformEventTargetInfo(mNativePtr, rootSign) : null;
      state.angles = consumed && (eventBehavior & EVENT_BEHAVIOR_HAS_CONSUME_SLIDE_EVENT) != 0
          ? nativeGetPlatformConsumeSlideEventAngles(mNativePtr, rootSign)
          : null;
    } else if (actionMasked == MotionEvent.ACTION_UP || actionMasked == MotionEvent.ACTION_CANCEL) {
      state.active = false;
      if (actionMasked == MotionEvent.ACTION_CANCEL) {
        state.targetInfo = null;
        state.angles = null;
      }
    }
    return consumed;
  }

  @Override
  public int getPlatformEventBehavior() {
    return getPlatformEventBehavior(getPageRootSign());
  }

  @Override
  public int getPlatformEventBehavior(int rootSign) {
    PlatformEventState state = mEventStates.get(rootSign);
    return state != null ? state.behavior : EVENT_BEHAVIOR_NONE;
  }

  @Override
  public float[] getPlatformConsumeSlideEventAngles() {
    return getPlatformConsumeSlideEventAngles(getPageRootSign());
  }

  @Override
  public float[] getPlatformConsumeSlideEventAngles(int rootSign) {
    PlatformEventState state = mEventStates.get(rootSign);
    return state != null ? state.angles : null;
  }

  @Override
  public int hitTestAndCachePlatformEventBehavior(int rootSign, float pointX, float pointY) {
    if (mNativePtr == 0 || mDestroyed) {
      return EVENT_BEHAVIOR_NONE;
    }
    PlatformEventState state = getOrCreateEventState(rootSign);
    if (!state.active) {
      state.targetInfo = null;
      state.angles = null;
    }
    state.behavior =
        nativeHitTestAndCachePlatformEventBehavior(mNativePtr, rootSign, pointX, pointY);
    return state.behavior;
  }

  @Override
  public int getPlatformTouchTargetSign() {
    return getPlatformTouchTargetSign(getPageRootSign());
  }

  @Override
  public int getPlatformTouchTargetSign(int rootSign) {
    PlatformEventState state = mEventStates.get(rootSign);
    return state != null && state.targetInfo != null
            && state.targetInfo.length >= PLATFORM_EVENT_TARGET_INFO_SIZE
        ? state.targetInfo[PLATFORM_EVENT_TARGET_SIGN_INDEX]
        : -1;
  }

  @Override
  public void dispatchPlatformLongPress() {
    dispatchPlatformLongPress(getPageRootSign());
  }

  @Override
  public void dispatchPlatformLongPress(int rootSign) {
    if (mNativePtr != 0 && !mDestroyed) {
      nativeDispatchPlatformLongPress(mNativePtr, rootSign);
    }
  }

  @Override
  public void dispatchPlatformTap() {
    dispatchPlatformTap(getPageRootSign());
  }

  @Override
  public void dispatchPlatformTap(int rootSign) {
    if (mNativePtr != 0 && !mDestroyed) {
      nativeDispatchPlatformTap(mNativePtr, rootSign);
    }
  }

  @Override
  public void dispatchPlatformFocus() {
    dispatchPlatformFocus(getPageRootSign());
  }

  @Override
  public void dispatchPlatformFocus(int rootSign) {
    PlatformEventState state = mEventStates.get(rootSign);
    if (mNativePtr == 0 || mDestroyed || state == null || state.targetInfo == null
        || state.targetInfo.length < PLATFORM_EVENT_TARGET_INFO_SIZE
        || (state.behavior & EVENT_BEHAVIOR_IGNORE_FOCUS) != 0
        || !nativeCanRespondPlatformFocus(mNativePtr, rootSign)) {
      return;
    }
    mPlatformRendererContext.updatePlatformFocus(state.targetInfo[PLATFORM_EVENT_TARGET_SIGN_INDEX],
        state.targetInfo[PLATFORM_EVENT_RENDERER_HOST_SIGN_INDEX]);
  }

  private static int getPlatformActionType(int actionMasked) {
    if (actionMasked == MotionEvent.ACTION_POINTER_DOWN) {
      return MotionEvent.ACTION_DOWN;
    }
    if (actionMasked == MotionEvent.ACTION_POINTER_UP) {
      return MotionEvent.ACTION_UP;
    }
    return actionMasked;
  }

  public void setPlatformEventRootActive(int rootSign, boolean active) {
    if (!active) {
      mEventStates.remove(rootSign);
    }
    if (mNativePtr == 0 || mDestroyed) {
      return;
    }
    nativeSetPlatformEventRootActive(mNativePtr, rootSign, active);
  }

  public void setPlatformEventRootOffset(int rootSign, float offsetX, float offsetY) {
    if (mNativePtr == 0 || mDestroyed) {
      return;
    }
    nativeSetPlatformEventRootOffset(mNativePtr, rootSign, offsetX, offsetY);
  }

  @Override
  public void setPlatformEventRootSize(int rootSign, float width, float height) {
    if (mNativePtr == 0 || mDestroyed) {
      return;
    }
    nativeSetPlatformEventRootSize(mNativePtr, rootSign, width, height);
  }

  public List<MeaningfulPaintingArea> getMeaningfulPaintingAreas() {
    if (mDestroyed || mNativePtr == 0) {
      return new ArrayList<>();
    }

    return MeaningfulPaintingAreaHelper.buildMeaningfulPaintingAreas(
        nativeGetMeaningfulPaintingAreaRecords(mNativePtr), mPlatformRendererContext, mContext);
  }

  private native long nativeCreatePaintingContext(
      NativePaintingContext jThis, long platformRendererContextPtr, Object textLayout, long textra);

  native void nativeSetLynxEngineActorForPlatformContextRef(long nativePtr, long ptr);

  native int nativeDispatchPlatformInputEvent(
      long nativePtr, int[] iEventData, float[] fEventData, long eventTime);

  native void nativeDispatchPlatformLongPress(long nativePtr, int rootSign);

  native void nativeDispatchPlatformTap(long nativePtr, int rootSign);

  native int[] nativeGetPlatformEventTargetInfo(long nativePtr, int rootSign);

  native float[] nativeGetPlatformConsumeSlideEventAngles(long nativePtr, int rootSign);

  native int nativeHitTestAndCachePlatformEventBehavior(
      long nativePtr, int rootSign, float pointX, float pointY);

  native boolean nativeCanRespondPlatformFocus(long nativePtr, int rootSign);

  native void nativeSetPlatformEventRootActive(long nativePtr, int rootSign, boolean active);

  native void nativeSetPlatformEventRootOffset(
      long nativePtr, int rootSign, float offsetX, float offsetY);

  native void nativeSetPlatformEventRootSize(
      long nativePtr, int rootSign, float width, float height);

  native void nativeDestroy(long nativePtr);

  native int[] nativeGetMeaningfulPaintingAreaRecords(long nativePtr);
}

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.transfer;

import android.content.Context;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.ViewParent;
import android.view.ViewTreeObserver;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.base.trace.TransferTrace;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.TouchEventDispatcher;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.UIExposure;
import com.lynx.tasm.behavior.ui.view.AndroidView;

final class TransferWrapperView extends AndroidView {
  private final UITransfer mTransferView;
  private final ViewTreeObserver.OnGlobalLayoutListener mGlobalLayoutListener;
  private final ViewTreeObserver.OnScrollChangedListener mScrollChangedListener;
  private final ViewTreeObserver.OnDrawListener mDrawListener;
  private ViewTreeObserver mExposureObserver;
  private boolean mConsumeSlideEvent;

  TransferWrapperView(Context context, UITransfer transferView) {
    super(context);
    mTransferView = transferView;
    mGlobalLayoutListener = this::requestExposureCheck;
    mScrollChangedListener = this::requestExposureCheck;
    mDrawListener = this::requestExposureCheck;
  }

  @Override
  protected void onAttachedToWindow() {
    super.onAttachedToWindow();
    LynxContext context = mTransferView.getLynxContext();
    if (context.isFragmentLayerRenderOn()) {
      int rootSign = mTransferView.getSign();
      context.setPlatformEventRootSize(rootSign, getWidth(), getHeight());
      context.setPlatformEventRootActive(rootSign, true);
      notifyInputFocusChanged(hasWindowFocus() && isFocused());
    } else {
      registerExposureObservers();
      requestExposureCheck();
    }
  }

  @Override
  protected void onFocusChanged(boolean gainFocus, int direction, Rect previouslyFocusedRect) {
    super.onFocusChanged(gainFocus, direction, previouslyFocusedRect);
    notifyInputFocusChanged(gainFocus && hasWindowFocus());
  }

  @Override
  public void onWindowFocusChanged(boolean hasWindowFocus) {
    super.onWindowFocusChanged(hasWindowFocus);
    notifyInputFocusChanged(hasWindowFocus && isFocused());
  }

  private void notifyInputFocusChanged(boolean focused) {
    LynxContext context = mTransferView.getLynxContext();
    if (context.isFragmentLayerRenderOn() && isAttachedToWindow()) {
      context.notifyInputRootStateChanged(mTransferView.getSign(), true, focused);
    }
  }

  @Override
  protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) {
    super.onSizeChanged(width, height, oldWidth, oldHeight);
    LynxContext context = mTransferView.getLynxContext();
    if (context.isFragmentLayerRenderOn() && getWindowToken() != null) {
      context.setPlatformEventRootSize(mTransferView.getSign(), width, height);
    }
  }

  @Override
  protected void onDetachedFromWindow() {
    unregisterExposureObservers();
    LynxContext context = mTransferView.getLynxContext();
    boolean isFragmentLayerRenderOn = context.isFragmentLayerRenderOn();
    if (isFragmentLayerRenderOn) {
      mTransferView.getTouchEventDispatcher().reset();
      context.setPlatformEventRootActive(mTransferView.getSign(), false);
    }
    super.onDetachedFromWindow();
    if (!isFragmentLayerRenderOn) {
      requestExposureCheck();
    }
  }

  private void registerExposureObservers() {
    ViewTreeObserver observer = getViewTreeObserver();
    if (!observer.isAlive() || observer == mExposureObserver) {
      return;
    }
    unregisterExposureObservers();
    mExposureObserver = observer;
    observer.addOnGlobalLayoutListener(mGlobalLayoutListener);
    observer.addOnScrollChangedListener(mScrollChangedListener);
    observer.addOnDrawListener(mDrawListener);
  }

  private void unregisterExposureObservers() {
    if (mExposureObserver == null) {
      return;
    }
    if (mExposureObserver.isAlive()) {
      mExposureObserver.removeOnGlobalLayoutListener(mGlobalLayoutListener);
      mExposureObserver.removeOnScrollChangedListener(mScrollChangedListener);
      mExposureObserver.removeOnDrawListener(mDrawListener);
    }
    mExposureObserver = null;
  }

  private void requestExposureCheck() {
    UIExposure exposure = mTransferView.getLynxContext().getExposure();
    if (exposure != null) {
      exposure.requestCheckUI();
    }
  }

  @Override
  public boolean dispatchTouchEvent(MotionEvent ev) {
    if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
      mConsumeSlideEvent = false;
    }
    TouchEventDispatcher eventDispatcher = mTransferView.getTouchEventDispatcher();
    if (!eventDispatcher.onTouchEvent(ev, mTransferView)) {
      return false;
    }
    if (!mConsumeSlideEvent) {
      mConsumeSlideEvent = eventDispatcher.consumeSlideEvent(ev);
    }
    ViewParent parent = getParent();
    if (parent != null && eventDispatcher.blockNativeEvent(ev)) {
      parent.requestDisallowInterceptTouchEvent(true);
    }
    if (!mConsumeSlideEvent) {
      super.dispatchTouchEvent(ev);
    }
    return true;
  }

  @Override
  protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    mTransferView.updateHostConstraints(widthMeasureSpec, heightMeasureSpec);
    TransferTrace.begin(TraceEventDef.TRANSFER_RESOLVE_SIZE,
        mTransferView.getLynxContext().getInstanceId(), null, mTransferView.getSign());
    // The owning-tree placeholder is zero-sized; this external container measures its content.
    mTransferView.measureChildren();
    int contentWidth = 0;
    int contentHeight = 0;
    for (LynxBaseUI child : mTransferView.getChildren()) {
      contentWidth =
          Math.max(contentWidth, child.getLeft() + child.getWidth() + child.getMarginRight());
      contentHeight =
          Math.max(contentHeight, child.getTop() + child.getHeight() + child.getMarginBottom());
    }
    setMeasuredDimension(
        resolveSize(contentWidth, widthMeasureSpec), resolveSize(contentHeight, heightMeasureSpec));
    TransferTrace.end(TraceEventDef.TRANSFER_RESOLVE_SIZE);
  }

  @Override
  protected void onLayout(boolean changed, int l, int t, int r, int b) {
    TransferTrace.begin(TraceEventDef.TRANSFER_LAYOUT,
        mTransferView.getLynxContext().getInstanceId(), null, mTransferView.getSign());
    super.onLayout(changed, l, t, r, b);
    mTransferView.layoutChildren();
    TransferTrace.end(TraceEventDef.TRANSFER_LAYOUT);
  }
}

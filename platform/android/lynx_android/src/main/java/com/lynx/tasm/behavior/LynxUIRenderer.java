// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior;

import static android.view.View.MeasureSpec;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.PointF;
import android.graphics.Rect;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.View;
import android.view.ViewParent;
import android.view.WindowManager;
import androidx.annotation.ColorInt;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.config.LynxLiteConfigs;
import com.lynx.devtoolwrapper.DevToolOverlayDelegate;
import com.lynx.devtoolwrapper.ScreenshotBitmapHandler;
import com.lynx.devtoolwrapper.ScreenshotMode;
import com.lynx.tasm.LynxBooleanOption;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxGroup;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.NativeFacade;
import com.lynx.tasm.PageConfig;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.LynxPageLoadListener;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.event.EventTarget;
import com.lynx.tasm.behavior.render.NativePaintingContext;
import com.lynx.tasm.behavior.shadow.LayoutTick;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.MeaningfulPaintingArea;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIBody.UIBodyView;
import com.lynx.tasm.behavior.ui.UIGroup;
import com.lynx.tasm.performance.longtasktiming.LynxLongTaskMonitor;
import com.lynx.tasm.utils.UIThreadUtils;
import com.lynx.tasm.utils.UnitUtils;
import java.lang.ref.WeakReference;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

enum BoxModelOffset {
  PAD_LEFT,
  PAD_TOP,
  PAD_RIGHT,
  PAD_BOTTOM,
  BORDER_LEFT,
  BORDER_TOP,
  BORDER_RIGHT,
  BORDER_BOTTOM,
  MARGIN_LEFT,
  MARGIN_TOP,
  MARGIN_RIGHT,
  MARGIN_BOTTOM,
  LAYOUT_LEFT,
  LAYOUT_TOP,
  LAYOUT_RIGHT,
  LAYOUT_BOTTOM
}

public class LynxUIRenderer implements ILynxUIRenderer {
  protected static final String TAG = "LynxUIRenderer";
  private WeakReference<LynxContext> mLynxContext;
  private LynxUIOwner mLynxUIOwner;
  private TouchEventDispatcher mEventDispatcher;

  private ShadowNodeOwner mShadowNodeOwner;
  private IPaintingContext mPaintingContext;
  private long mNativeUIDelegatePtr = 0;
  private String mScreenshotMode = ScreenshotMode.SCREEN_SHOT_MODE_FULL_SCREEN;
  private LynxBooleanOption mLongTaskMonitorEnabled;

  // static synchronization object to ensure thread-safe operations of screenshot
  private static final Object mSyncObject = new Object();
  private static HandlerThread mPixelCopyHandlerThread = null;
  private boolean mIsUpdatedConfig;
  private String mTapSlop = TouchEventDispatcher.mTapSlopDefault;
  private boolean mEnableMultiTouch;
  private boolean mEnableNewGesture;
  private boolean mEnableUnifiedGestureHandler = true;
  private boolean mEnablePlatformGesture;
  private boolean mHasInited;

  public static synchronized void startPixelCopyHandlerThreadIfNecessary() {
    if (mPixelCopyHandlerThread == null) {
      mPixelCopyHandlerThread = new HandlerThread("PixelCopier");
      mPixelCopyHandlerThread.start();
    }
  }

  @Override
  public void onInitBodyView(UIBodyView bodyView, Context context, LynxGroup group) {}

  @Override
  public void onInitLynxTemplateRender(LynxContext lynxContext, BehaviorRegistry behaviorRegistry,
      @Nullable UIBodyView body, LynxBooleanOption longTaskMonitorEnabled) {
    // Prepare owner to manage ui and shadow node
    if (!mHasInited) {
      mLynxUIOwner = new LynxUIOwner(lynxContext, behaviorRegistry, body);
    } else {
      mLynxUIOwner.attachLynxContext(lynxContext);
      mLynxUIOwner.attachUIBodyView(body);
    }
    if (body == null) {
      // TODO(huangweiwu): Centralize the config within LynxContext
      mLynxUIOwner.setContextFree(true);
    }
    lynxContext.setLynxUIOwner(mLynxUIOwner);
    lynxContext.setUIBody(mLynxUIOwner.getRootUI());
    lynxContext.setUIBodyView(body);
    mLynxContext = new WeakReference<>(lynxContext);
    mLongTaskMonitorEnabled = longTaskMonitorEnabled;
    mHasInited = true;
  }

  @Override
  public void attachBodyView(UIBodyView bodyView, LynxContext lynxContext, Context context) {
    if (lynxContext != null) {
      mLynxContext = new WeakReference<>(lynxContext);
      lynxContext.setLynxUIOwner(mLynxUIOwner);
      lynxContext.setUIBody(mLynxUIOwner.getRootUI());
      lynxContext.setBaseContext(context);
      lynxContext.setUIBodyView(bodyView);
      if (mEventDispatcher != null) {
        mEventDispatcher.attachContext(context);
        lynxContext.setTouchEventDispatcher(mEventDispatcher);
      }
    }
    if (mLynxUIOwner != null) {
      mLynxUIOwner.attachLynxContext(lynxContext);
      mLynxUIOwner.attachUIBodyView(bodyView);
    }
  }

  @Override
  public void attachNativeFacade(NativeFacade nativeFacade) {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.attachNativeFacade(nativeFacade);
    }
  }

  @Override
  public void setLynxEngineForPlatformContextRef(long ptr) {
    if (mPaintingContext != null) {
      mPaintingContext.setLynxEngineActorForPlatformContextRef(ptr);
    }
  }

  @Override
  public void onCreateTemplateRenderer(LynxContext context, LynxPageLoadListener pageLoadListener,
      ThreadStrategyForRendering threadStrategy, BehaviorRegistry behaviorRegistry,
      LayoutTick layoutTick) {
    if (mLynxUIOwner == null) {
      return;
    }
    if (mPaintingContext == null) {
      mPaintingContext = context.isFragmentLayerRenderOn()
          ? new NativePaintingContext(
              mLynxUIOwner.getRootUI().getBodyView(), context, behaviorRegistry)
          : new PaintingContext(mLynxUIOwner, threadStrategy.id());
    }
    mLynxUIOwner.setPaintingContext(mPaintingContext);
    if (mShadowNodeOwner == null) {
      mShadowNodeOwner = new ShadowNodeOwner(context, behaviorRegistry, layoutTick);
    }
    context.setShadowNodeOwner(mShadowNodeOwner);
  }

  @Override
  public long getUIDelegatePtr() {
    if (mNativeUIDelegatePtr == 0) {
      long paintingContextPtr =
          (mPaintingContext != null) ? mPaintingContext.getNativePaintingContextPtr() : 0;
      long layoutContextPtr =
          (mShadowNodeOwner != null) ? mShadowNodeOwner.getNativeLayoutContextPtr() : 0;
      if ((paintingContextPtr != 0) && (layoutContextPtr != 0)) {
        mNativeUIDelegatePtr = nativeCreateUIDelegate(paintingContextPtr, layoutContextPtr);
      }
    }
    return mNativeUIDelegatePtr;
  }

  @Override
  public DisplayMetrics getScreenMetrics() {
    if (mShadowNodeOwner != null) {
      return mShadowNodeOwner.getScreenMetrics();
    }
    return null;
  }

  @Override
  public void onReloadAndInitUIThreadPart() {
    UIThreadUtils.assertOnUiThread();
    if (mLynxUIOwner != null) {
      mLynxUIOwner.reset();
    }
  }

  @Override
  public void onReloadAndInitAnyThreadPart() {
    // destroy event dispatcher
    if (mEventDispatcher != null) {
      mEventDispatcher.destroy();
    }
  }

  @Override
  public void onPageConfigDecoded(PageConfig config) {
    mIsUpdatedConfig = true;
    if (!TouchEventDispatcher.mTapSlopDefault.equals(config.getTapSlop())) {
      mTapSlop = config.getTapSlop();
    } else {
      LynxContext lynxContext = (mLynxContext != null) ? mLynxContext.get() : null;
      if (lynxContext != null) {
        mTapSlop = lynxContext.getTapSlop();
      }
    }
    mEnableMultiTouch = config.getEnableMultiTouch();
    mEnablePlatformGesture = config.isEnablePlatformGesture();
    mEnableNewGesture = config.isEnableNewGesture();
    mEnableUnifiedGestureHandler = config.isEnableUnifiedGestureHandler();
    LynxContext lynxContext = (mLynxContext != null) ? mLynxContext.get() : null;
    String gestureHandler = "arena_disabled";
    if (mEnableNewGesture && LynxLiteConfigs.enableNewGesture()) {
      mLynxUIOwner.initGestureArenaManager(lynxContext, mEnableUnifiedGestureHandler);
      gestureHandler = mLynxUIOwner.getGestureArenaManager().isUsingUnifiedGestureHandler()
          ? "unified"
          : "legacy";
    }
    int instanceId =
        lynxContext != null ? lynxContext.getInstanceId() : LynxContext.INSTANCE_ID_DEFAULT;
    LLog.i(TAG, "gestureHandler=" + gestureHandler + " instanceId=" + instanceId);
    if ((mLynxUIOwner != null) && (mLynxUIOwner.getRootUI() != null)) {
      mLynxUIOwner.getRootUI().onPageConfigDecoded(config);
    }
    if (config.getSyncXElementRegistry() && mLynxUIOwner != null) {
      mLynxUIOwner.setEnableSyncXElementRegistry();
    }
  }

  @Override
  public void onEnterForeground() {}

  @Override
  public void onEnterBackground() {}

  @Override
  public void onDestroyTemplateRenderer() {
    if (mShadowNodeOwner != null) {
      mShadowNodeOwner.destroy();
      mShadowNodeOwner = null;
    }
    if (mPaintingContext != null) {
      mPaintingContext.destroy();
      mPaintingContext = null;
    }
    if (mLynxUIOwner != null) {
      mLynxUIOwner.setPaintingContext(null);
    }
    if (mNativeUIDelegatePtr != 0) {
      nativeDestroyUIDelegate(mNativeUIDelegatePtr);
      mNativeUIDelegatePtr = 0;
    }
  }

  @Override
  public void onDestroy() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.destroy();
    }
    if (mEventDispatcher != null) {
      mEventDispatcher.destroy();
    }
  }

  @Override
  public LynxUIOwner lynxUIOwner() {
    return mLynxUIOwner;
  }

  public UIGroup<UIBody.UIBodyView> getLynxRootUI() {
    return (mLynxUIOwner != null) ? mLynxUIOwner.getRootUI() : null;
  }

  @Override
  public void pauseRootLayoutAnimation() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.pauseRootLayoutAnimation();
    }
  }

  @Override
  public void resumeRootLayoutAnimation() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.resumeRootLayoutAnimation();
    }
  }

  @Override
  public void onAttach() {
    if (mLynxUIOwner == null) {
      return;
    }
    UIBody body = mLynxUIOwner.getRootUI();
    if (body != null) {
      body.onAttach();
    }
  }

  @Override
  public void onDetach() {
    if (mLynxUIOwner == null) {
      return;
    }
    UIBody body = mLynxUIOwner.getRootUI();
    if (body != null) {
      body.onDetach();
    }
  }

  @Override
  public void onEnterForegroundInternal() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.onEnterForeground();
    }
  }

  @Override
  public void onEnterBackgroundInternal() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.onEnterBackground();
    }
  }

  @Override
  public void setContextFree(boolean isContextFree) {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.setContextFree(isContextFree);
    }
  }

  @Override
  public void setFirstLayout() {
    if (mLynxUIOwner != null) {
      mLynxUIOwner.setFirstLayout();
    }
  }

  @Override
  public LynxBaseUI findLynxUIByName(@NonNull String name) {
    return (mLynxUIOwner != null) ? mLynxUIOwner.findLynxUIByName(name) : null;
  }

  @Override
  public LynxBaseUI findLynxUIByIdSelector(@NonNull String id) {
    return (mLynxUIOwner != null) ? mLynxUIOwner.findLynxUIByIdSelector(id) : null;
  }

  @Override
  public LynxBaseUI findLynxUIByIndex(@NonNull int index) {
    return (mLynxUIOwner != null) ? mLynxUIOwner.findLynxUIByIndex(index) : null;
  }

  @Override
  public boolean onTouchEvent(MotionEvent ev, UIGroup rootUi) {
    EnsureEventDispatcher();
    return (mEventDispatcher != null) && mEventDispatcher.onTouchEvent(ev, rootUi);
  }

  @Override
  public boolean onInterceptTouchEvent(MotionEvent ev) {
    EnsureEventDispatcher();
    return (mEventDispatcher != null) && mEventDispatcher.onInterceptTouchEvent(ev);
  }

  /**
   * @brief init TouchEventDispatcher when it's null.
   * @detail create TouchEventDispatcher instance and init some config. Call when it is uncertain
   * whether the TouchEventDispatcher has been created.
   */
  public void EnsureEventDispatcher() {
    if (mLynxUIOwner != null && mEventDispatcher == null) {
      mEventDispatcher = new TouchEventDispatcher(mLynxUIOwner);
      mEventDispatcher.setHasTouchPseudo(mLynxUIOwner.getHasTouchPseudo());
      LynxContext lynxContext = mLynxUIOwner.getContext();
      if (lynxContext != null) {
        lynxContext.setTouchEventDispatcher(mEventDispatcher);
      }
      if (mIsUpdatedConfig) {
        mIsUpdatedConfig = false;
        updateEventDispatcherConfig();
      }
    }
  }

  private void updateEventDispatcherConfig() {
    if (mLynxUIOwner.getContext() != null) {
      LynxContext lynxContext = mLynxUIOwner.getContext();
      // c++ layer will send tapSlop = "50px" by default,
      // and TouchEventDispatcher has default tapSlop = PixelUtils.dipToPx(50);
      // which results the same float when calls toPxWithDisplayMetrics("50px")
      // therefore add default value comparison to avoid redundant toPxWithDisplayMetrics call
      String tapSlop = mTapSlop;
      if (tapSlop != null && !tapSlop.equals(mEventDispatcher.mTapSlopDefault)) {
        mEventDispatcher.setTapSlop(UnitUtils.toPxWithDisplayMetrics(
            tapSlop, 0, 0, 0, 0, 0, 0, lynxContext.getScreenMetrics()));
      }

      // Enable support multi-finger events.
      mEventDispatcher.setEnableMultiTouch(mEnableMultiTouch);
      // Enable platform gesture
      mEventDispatcher.setEnablePlatformGesture(mEnablePlatformGesture);

      // init if Enable new gesture in page config
      if (mEnableNewGesture && LynxLiteConfigs.enableNewGesture()) {
        mEventDispatcher.setGestureArenaManager(mLynxUIOwner.getGestureArenaManager());
      }
    }
  }

  @Override
  public boolean consumeSlideEvent(MotionEvent ev) {
    return (mEventDispatcher != null) ? mEventDispatcher.consumeSlideEvent(ev) : false;
  }

  @Override
  public boolean blockNativeEvent(MotionEvent ev) {
    return (mEventDispatcher != null) ? mEventDispatcher.blockNativeEvent(ev) : false;
  }

  @Override
  public ThreadStrategyForRendering getSupportedThreadStrategy(
      ThreadStrategyForRendering threadStrategy) {
    return threadStrategy;
  }

  @Override
  public void performInnerMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    LynxContext lynxContext = (mLynxContext != null) ? mLynxContext.get() : null;
    UIBodyView bodyView = (lynxContext != null) ? lynxContext.getUIBodyView() : null;
    if ((mLynxUIOwner == null) || (bodyView == null)) {
      LLog.e(TAG,
          "performInnerMeasure failed, mLynxUIOwner:" + mLynxUIOwner + ", bodyView:" + bodyView);
      return;
    }
    boolean isFragmentLayerRender =
        lynxContext != null && lynxContext.isFragmentLayerRenderOn() && bodyView != null;
    if (!isFragmentLayerRender) {
      // No platform ui is needed
      mLynxUIOwner.performMeasure();
    }
    int width = 0;
    int height = 0;
    int widthMode = MeasureSpec.getMode(widthMeasureSpec);
    Rect rootFrame = bodyView.getRenderer() != null ? bodyView.getRenderer().getLynxFrame() : null;
    if (widthMode == MeasureSpec.AT_MOST || widthMode == MeasureSpec.UNSPECIFIED) {
      width = isFragmentLayerRender ? (rootFrame != null ? rootFrame.width() : 0)
                                    : mLynxUIOwner.getRootWidth();
    } else {
      width = MeasureSpec.getSize(widthMeasureSpec);
    }
    int heightMode = MeasureSpec.getMode(heightMeasureSpec);
    if (heightMode == MeasureSpec.AT_MOST || heightMode == MeasureSpec.UNSPECIFIED) {
      height = isFragmentLayerRender ? (rootFrame != null ? rootFrame.height() : 0)
                                     : mLynxUIOwner.getRootHeight();
    } else {
      height = MeasureSpec.getSize(heightMeasureSpec);
    }
    bodyView.innerSetMeasuredDimension(width, height);
  }

  @Override
  public void onLayout(boolean changed, int left, int top, int right, int bottom) {
    if (mLynxUIOwner == null) {
      LLog.e(TAG, "onLayout failed, mLynxUIOwner is null");
      return;
    }
    LynxContext lynxContext = (mLynxContext != null) ? mLynxContext.get() : null;
    boolean isFragmentLayerRender = lynxContext != null && lynxContext.isFragmentLayerRenderOn()
        && lynxContext.getUIBodyView() != null;
    if (isFragmentLayerRender) {
      // No need to perform layout for UIOwner under fragment layer render.
      return;
    }

    if (lynxContext != null) {
      String eventName = "LynxTemplateRender.Layout";
      boolean needLongTaskMonitor = LynxLongTaskMonitor.willProcessTask(
          eventName, lynxContext.getInstanceId(), mLongTaskMonitorEnabled);

      mLynxUIOwner.performLayout();

      if (needLongTaskMonitor) {
        LynxLongTaskMonitor.didProcessTask();
      }
    } else {
      mLynxUIOwner.performLayout();
    }
  }

  @Override
  public boolean useInvokeUIMethod() {
    return false;
  }

  @Override
  public boolean isAccessibilityDisabled() {
    return false;
  }

  @Override
  public boolean enableTimingCollector() {
    return true;
  }

  @Override
  public boolean shouldInvokeNativeViewMethod() {
    return false;
  }

  public List<MeaningfulPaintingArea> getMeaningfulPaintingAreas() {
    if (!(mPaintingContext instanceof NativePaintingContext)) {
      return ILynxUIRenderer.super.getMeaningfulPaintingAreas();
    }
    return ((NativePaintingContext) mPaintingContext).getMeaningfulPaintingAreas();
  }

  @Override
  public boolean disableBindDrawChildHook() {
    return false;
  }

  @Override
  public boolean needHandleDispatchKeyEvent() {
    return false;
  }

  @Override
  public boolean dispatchKeyEvent(KeyEvent event) {
    return false;
  }

  @Override
  public void scrollIntoViewFromUI(int nodeId) {
    if (mLynxUIOwner == null || mLynxUIOwner.getRootSign() == -1) {
      return;
    }
    LynxBaseUI ui = mLynxUIOwner.getNode(nodeId);
    if (ui != null) {
      ui.scrollIntoView(false, "center", "center", null);
    }
  }

  @Override
  public String getActualScreenshotMode() {
    return mScreenshotMode;
  }

  @Override
  public void takeScreenshot(ScreenshotBitmapHandler handler, String screenShotMode) {
    mScreenshotMode = screenShotMode;
    Bitmap bitmap;
    if (mScreenshotMode != null
        && mScreenshotMode.equals(ScreenshotMode.SCREEN_SHOT_MODE_LYNX_VIEW)) {
      bitmap = getBitmapOfView();
    } else {
      bitmap = getBitmapOfScreen();
    }
    handler.sendBitmap(bitmap);
  }

  private @ColorInt int getParentBackgroundColor(View targetView) {
    if (targetView != null) {
      try {
        ViewParent view;
        ViewParent parentView = targetView.getParent();
        Drawable draw;
        while (parentView instanceof View) {
          view = parentView;
          parentView = view.getParent();
          draw = ((View) view).getBackground();
          if (draw instanceof ColorDrawable) {
            int color = ((ColorDrawable) draw).getColor();
            if (color != Color.TRANSPARENT) {
              return color;
            }
          }
        }
      } catch (Throwable e) {
        e.printStackTrace();
      }
    }
    return Color.WHITE;
  }

  // draw view to given bitmap of the given canvas
  // whether to use pixel copy or view.draw depends on android version and pixelCopy switch, default
  // use view.draw
  @Override
  public void drawViewToBitmap(View view, Bitmap bitmap, Canvas canvas) {
    // "path" records which way the view was drawn: pixel_copy, view_draw_pixel_copy_off,
    // view_draw_pre_o, view_draw_no_view_root or invisible.
    Map<String, String> args =
        traceArgs("view_w_px", view.getWidth(), "view_h_px", view.getHeight());
    traceBegin(TraceEventDef.LYNX_UI_RENDERER_DRAW_VIEW_TO_BITMAP, null);
    try {
      drawViewToBitmapTraced(view, bitmap, canvas, args);
    } finally {
      traceEnd(TraceEventDef.LYNX_UI_RENDERER_DRAW_VIEW_TO_BITMAP, args);
    }
  }

  private void drawViewToBitmapTraced(
      View view, Bitmap bitmap, Canvas canvas, @Nullable Map<String, String> args) {
    try {
      // pixel copy for e2e and some special circumstances, switch off by default
      // Above Android 8.0, use PixelCopy
      if (LynxEnv.inst().isPixelCopyEnabled() && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
        View rootView = view.getRootView();
        Object viewRoot = rootView.getParent();
        if (viewRoot == null) {
          putTraceArg(args, "path", "view_draw_no_view_root");
          view.draw(canvas);
          return;
        }

        int[] location = new int[2];
        int[] rootLocation = new int[2];
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
          view.getLocationInSurface(location);
          rootView.getLocationInSurface(rootLocation);
        } else {
          view.getLocationInWindow(location);
          rootView.getLocationInWindow(rootLocation);
        }

        Class<?> clazz = Class.forName("android.view.ViewRootImpl");
        Field field = clazz.getDeclaredField("mSurface");
        field.setAccessible(true);
        Surface surface = (Surface) field.get(viewRoot);

        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
          // getLocationInSurface() is unavailable before Android Q. PixelCopy still expects
          // surface coordinates, so account for the window's surface insets explicitly.
          Rect surfaceInsets = getSurfaceInsets(clazz, viewRoot);
          if (surfaceInsets != null) {
            location[0] += surfaceInsets.left;
            location[1] += surfaceInsets.top;
            rootLocation[0] += surfaceInsets.left;
            rootLocation[1] += surfaceInsets.top;
          }
        }

        // When LynxView size is unrestricted and the parent supports scrolling,
        // scrolling can move it outside its window. Clamp the request to the root view's
        // content bounds in the same surface coordinate space. A PopupWindow surface can be
        // wider than the physical screen because of shadow insets, so screen bounds are not a
        // valid substitute here.
        Rect srcRect = calculatePixelCopyRect(location, view.getWidth(), view.getHeight(),
            rootLocation, rootView.getWidth(), rootView.getHeight());

        int copyWidth = Math.max(0, srcRect.width());
        int copyHeight = Math.max(0, srcRect.height());
        putTraceArg(args, "path", "pixel_copy");
        if (copyWidth <= 0 || copyHeight <= 0) {
          // Fully invisible: clear and return
          putTraceArg(args, "path", "invisible");
          canvas.drawColor(Color.TRANSPARENT);
          return;
        }

        // PixelCopy destination must match srcRect size: use a temporary bitmap
        Bitmap copyBitmap = Bitmap.createBitmap(copyWidth, copyHeight, Bitmap.Config.ARGB_8888);

        LynxUIRenderer.startPixelCopyHandlerThreadIfNecessary();
        // Written by the PixelCopier thread before notify(); read after wait() under the lock.
        final int[] copyResult = {Integer.MIN_VALUE};
        traceBegin(TraceEventDef.LYNX_UI_RENDERER_PIXEL_COPY_WAIT, null);
        try {
          synchronized (mSyncObject) {
            PixelCopy.request(
                surface, srcRect, copyBitmap, new PixelCopy.OnPixelCopyFinishedListener() {
                  @Override
                  public void onPixelCopyFinished(int result) {
                    synchronized (mSyncObject) {
                      copyResult[0] = result;
                      mSyncObject.notify();
                    }
                  }
                }, new Handler(mPixelCopyHandlerThread.getLooper()));
            try {
              // causes the current thread to wait up to 10 seconds until the PixelCopy operation
              // is completed and the thread is notified.
              mSyncObject.wait(10000);
            } catch (InterruptedException e) {
              LLog.e("DevTool Screenshot", e.toString());
            }
          }
        } finally {
          // "none": wait() returned before the callback ran (timeout or interrupt).
          traceEnd(TraceEventDef.LYNX_UI_RENDERER_PIXEL_COPY_WAIT,
              traceArgs("src_w_px", copyWidth, "src_h_px", copyHeight, "result",
                  copyResult[0] == Integer.MIN_VALUE ? "none" : String.valueOf(copyResult[0])));
        }
        // Draw visible region onto the large bitmap at the correct offset; leave other areas blank
        int drawX = srcRect.left - location[0];
        int drawY = srcRect.top - location[1];
        canvas.drawBitmap(copyBitmap, drawX, drawY, null);
        copyBitmap.recycle();
      } else {
        putTraceArg(args, "path",
            Build.VERSION.SDK_INT < Build.VERSION_CODES.O ? "view_draw_pre_o"
                                                          : "view_draw_pixel_copy_off");
        view.draw(canvas);
      }
    } catch (Throwable e) {
      putTraceArg(args, "error", e.getClass().getSimpleName());
      e.printStackTrace();
    }
  }

  // Screenshot trace helpers. Args are built only while tracing is enabled; null means no args,
  // because TraceEvent does not accept a null map.
  private static final String TRACE_CATEGORY = "lynx";

  @Nullable
  private static Map<String, String> traceArgs(Object... keyValues) {
    if (!TraceEvent.enableTrace()) {
      return null;
    }
    Map<String, String> args = new HashMap<>();
    for (int i = 0; i + 1 < keyValues.length; i += 2) {
      args.put(String.valueOf(keyValues[i]), String.valueOf(keyValues[i + 1]));
    }
    return args;
  }

  private static void putTraceArg(@Nullable Map<String, String> args, String key, Object value) {
    if (args != null) {
      args.put(key, String.valueOf(value));
    }
  }

  private static void traceBegin(String name, @Nullable Map<String, String> args) {
    if (args == null) {
      TraceEvent.beginSection(name);
    } else {
      TraceEvent.beginSection(name, args);
    }
  }

  private static void traceEnd(String name, @Nullable Map<String, String> args) {
    if (args == null) {
      TraceEvent.endSection(name);
    } else {
      TraceEvent.endSection(TRACE_CATEGORY, name, args);
    }
  }

  static Rect calculatePixelCopyRect(
      int[] location, int width, int height, int[] rootLocation, int rootWidth, int rootHeight) {
    Rect srcRect = new Rect(location[0], location[1], location[0] + width, location[1] + height);
    Rect rootRect = new Rect(rootLocation[0], rootLocation[1], rootLocation[0] + rootWidth,
        rootLocation[1] + rootHeight);
    if (!srcRect.intersect(rootRect)) {
      srcRect.setEmpty();
    }
    return srcRect;
  }

  private static Rect getSurfaceInsets(Class<?> viewRootClass, Object viewRoot) {
    try {
      Field windowAttributesField = viewRootClass.getDeclaredField("mWindowAttributes");
      windowAttributesField.setAccessible(true);
      Object windowAttributes = windowAttributesField.get(viewRoot);
      Field surfaceInsetsField = windowAttributes.getClass().getDeclaredField("surfaceInsets");
      surfaceInsetsField.setAccessible(true);
      return (Rect) surfaceInsetsField.get(windowAttributes);
    } catch (Throwable ignored) {
      return null;
    }
  }

  private Bitmap createScreenBitmap(View view) {
    if (view == null || view.getContext() == null) {
      return null;
    }
    WindowManager wm = (WindowManager) view.getContext().getSystemService(Context.WINDOW_SERVICE);
    if (wm == null) {
      return null;
    }
    Display display = wm.getDefaultDisplay();
    DisplayMetrics dm = new DisplayMetrics();
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
      display.getRealMetrics(dm);
    } else {
      display.getMetrics(dm);
    }
    int screenWidth = dm.widthPixels;
    int screenHeight = dm.heightPixels;
    Bitmap screenBitmap = Bitmap.createBitmap(screenWidth, screenHeight, Bitmap.Config.ARGB_8888);
    return screenBitmap;
  }

  private void drawOverlayViewToScreenCanvas(
      Canvas screenCanvas, ArrayList<View> overlayDecoderView) {
    if (screenCanvas == null || overlayDecoderView == null) {
      return;
    }
    for (int i = 0, size = overlayDecoderView.size(); i < size; i++) {
      View overlayView = overlayDecoderView.get(i);
      Bitmap overlayBitmap = Bitmap.createBitmap(
          overlayView.getWidth(), overlayView.getHeight(), Bitmap.Config.ARGB_8888);
      final Canvas overlayCanvas = new Canvas(overlayBitmap);
      drawViewToBitmap(overlayView, overlayBitmap, overlayCanvas);
      int[] loc = new int[2];
      overlayView.getLocationOnScreen(loc);
      Rect overlayRect = new Rect(
          loc[0], loc[1], loc[0] + overlayView.getWidth(), loc[1] + overlayView.getHeight());
      screenCanvas.drawBitmap(overlayBitmap, null, overlayRect, null);
      overlayBitmap.recycle();
    }
  }

  // get bitmap of full screen when take screenshot
  private Bitmap getBitmapOfScreen() {
    View view = mLynxContext.get().getLynxView();
    if (view == null || view.getWidth() <= 0 || view.getHeight() <= 0) {
      return null;
    }

    // ScreenBitmap: createBitmap use ScreenWidth ScreenHeight
    // lynxDecoderView : lynxView's DecoderView
    // overlayDecoderView: array store all overlay's DecoderView
    Bitmap screenBitmap = createScreenBitmap(view);
    if (screenBitmap == null) {
      LLog.i(TAG, "getBitmapOfScreen: get null from createScreenBitmap");
      return null;
    }
    View lynxDecoderView = view.getRootView();
    if (lynxDecoderView == null) {
      LLog.e(TAG, "getBitmapOfScreen: lynxDecoderView is null");
      return null;
    }
    final Canvas screenCanvas = new Canvas(screenBitmap);
    screenCanvas.drawColor(getParentBackgroundColor(lynxDecoderView));
    // get overlay view
    ArrayList<Dialog> array = DevToolOverlayDelegate.getInstance().getGlobalOverlayView();
    ArrayList<View> overlayDecoderView = new ArrayList<View>();
    if (array != null) {
      for (int i = array.size() - 1; i >= 0; i--) {
        overlayDecoderView.add(array.get(i).getWindow().getDecorView());
      }
    }
    Bitmap lynxBitmap = Bitmap.createBitmap(
        lynxDecoderView.getWidth(), lynxDecoderView.getHeight(), Bitmap.Config.ARGB_8888);
    final Canvas lynxCanvas = new Canvas(lynxBitmap);

    drawViewToBitmap(lynxDecoderView, lynxBitmap, lynxCanvas);

    // draw lynxDecoderView and overlayDecoderView to ScreenBitmap and return Bitmap
    int[] lynx_loc = new int[2];
    lynxDecoderView.getLocationOnScreen(lynx_loc);
    Rect lynx_rect = new Rect(lynx_loc[0], lynx_loc[1], lynx_loc[0] + lynxDecoderView.getWidth(),
        lynx_loc[1] + lynxDecoderView.getHeight());
    screenCanvas.drawBitmap(lynxBitmap, null, lynx_rect, null);
    lynxBitmap.recycle();
    drawOverlayViewToScreenCanvas(screenCanvas, overlayDecoderView);
    return screenBitmap;
  }

  @Override
  public Bitmap getBitmapOfView() {
    View view = mLynxContext.get().getLynxView();
    if (view == null || view.getWidth() <= 0 || view.getHeight() <= 0) {
      return null;
    }
    Bitmap bitmap = Bitmap.createBitmap(view.getWidth(), view.getHeight(), Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(bitmap);
    // Draw bg color
    canvas.drawColor(getParentBackgroundColor(view));
    // Draw content
    drawViewToBitmap(view, bitmap, canvas);
    return bitmap;
  }

  /*
   *convert point from screen to given view
   */
  public float[] convertPointFromScreenToGivenUI(float x, float y, @NonNull LynxBaseUI ui) {
    float[] point = {x, y};
    float[] base_point = new float[2];

    base_point = ui.getLocationOnScreen(base_point);

    point[0] -= base_point[0];
    point[1] -= base_point[1];

    return point;
  }

  /*
   *find the minimum ui node which the point falls in
   *
   *Parameter:
   * x,y is coordinate to the screen of the point
   * uiSign is the id of the starting search node, lynxView or overlay view
   * thus,before calling view's hitTest function, We need to first convert the coordinates relative
   *to the screen into coordinates relative to the view
   *
   * Return Value:
   * the id of the found node , return 0 if not found
   */
  public int findNodeIdForLocationFromUI(float x, float y, int uiSign, String mode) {
    if (mLynxUIOwner != null) {
      LynxBaseUI ui;
      if (uiSign == 0) {
        ui = mLynxUIOwner.getRootUI();
      } else {
        // this result is LynxOverlayViewProxyNG
        ui = mLynxUIOwner.getNode(uiSign);
        // the LynxUI we need is LynxOverlayViewNG
        if (ui != null) {
          ui = ((LynxUI) ui).getTransitionUI();
        }
      }
      if (ui != null) {
        float[] point = {x, y};
        if (mode != null && mode.equals(ScreenshotMode.SCREEN_SHOT_MODE_FULL_SCREEN)) {
          point = convertPointFromScreenToGivenUI(x, y, ui);
        }
        EventTarget target = ui.hitTest(point[0], point[1], true);
        if (target != null) {
          return target.getSign();
        }
      }
    }
    return 0;
  }

  @Override
  public int getNodeForLocation(float x, float y, String mode) {
    int node_id = 0;
    if (mode == null) {
      return node_id;
    }
    if (mode.equals(ScreenshotMode.SCREEN_SHOT_MODE_FULL_SCREEN)) {
      ArrayList<Integer> overlays = DevToolOverlayDelegate.getInstance().getAllVisibleOverlaySign();
      if (overlays != null) {
        for (int i = 0, size = overlays.size(); i < size; i++) {
          node_id = findNodeIdForLocationFromUI(x, y, overlays.get(i), mode);
          // overlay node's size is window size and it has one and only
          // one child if id == overlays[i], it means point is not in child so
          // not in overlay Under this circumstances,we need reset id to 0
          if (node_id != 0 && node_id != overlays.get(i)) {
            return node_id;
          } else {
            node_id = 0;
          }
        }
      }
      node_id = node_id != 0 ? node_id : findNodeIdForLocationFromUI(x, y, 0, mode);
    } else { // lynxview
      node_id = findNodeIdForLocationFromUI(x, y, 0, mode);
    }
    return node_id;
  }

  @Override
  public float[] getTransformValue(int sign, float[] padBorderMarginLayout) {
    float[] res = new float[32];

    if (mPaintingContext == null) {
      LLog.e(TAG, "getTransformValue failed since mPaintingContext is null.");
      return res;
    }

    int width = mPaintingContext.getTargetWidth(sign);
    int height = mPaintingContext.getTargetHeight(sign);

    for (int i = 0; i < 4; i++) {
      float left = 0;
      float top = 0;
      float right = 0;
      float bottom = 0;

      if (i == 0) {
        left = padBorderMarginLayout[BoxModelOffset.PAD_LEFT.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.BORDER_LEFT.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_LEFT.ordinal()];
        right = width - padBorderMarginLayout[BoxModelOffset.PAD_RIGHT.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.BORDER_RIGHT.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_RIGHT.ordinal()];
        top = padBorderMarginLayout[BoxModelOffset.PAD_TOP.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.BORDER_TOP.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_TOP.ordinal()];
        bottom = height - padBorderMarginLayout[BoxModelOffset.PAD_BOTTOM.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.BORDER_BOTTOM.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_BOTTOM.ordinal()];
      } else if (i == 1) {
        left = padBorderMarginLayout[BoxModelOffset.BORDER_LEFT.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_LEFT.ordinal()];
        right = width - padBorderMarginLayout[BoxModelOffset.BORDER_RIGHT.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_RIGHT.ordinal()];
        top = padBorderMarginLayout[BoxModelOffset.BORDER_TOP.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_TOP.ordinal()];
        bottom = height - padBorderMarginLayout[BoxModelOffset.BORDER_BOTTOM.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_BOTTOM.ordinal()];
      } else if (i == 2) {
        left = padBorderMarginLayout[BoxModelOffset.LAYOUT_LEFT.ordinal()];
        right = width - padBorderMarginLayout[BoxModelOffset.LAYOUT_RIGHT.ordinal()];
        top = padBorderMarginLayout[BoxModelOffset.LAYOUT_TOP.ordinal()];
        bottom = height - padBorderMarginLayout[BoxModelOffset.LAYOUT_BOTTOM.ordinal()];
      } else {
        left = -padBorderMarginLayout[BoxModelOffset.MARGIN_LEFT.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_LEFT.ordinal()];
        right = width + padBorderMarginLayout[BoxModelOffset.MARGIN_RIGHT.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_RIGHT.ordinal()];
        top = -padBorderMarginLayout[BoxModelOffset.MARGIN_TOP.ordinal()]
            + padBorderMarginLayout[BoxModelOffset.LAYOUT_TOP.ordinal()];
        bottom = height + padBorderMarginLayout[BoxModelOffset.MARGIN_BOTTOM.ordinal()]
            - padBorderMarginLayout[BoxModelOffset.LAYOUT_BOTTOM.ordinal()];
      }

      PointF targetLeftTop =
          mPaintingContext.convertPointInViewToScreen(sign, new PointF(left, top));
      PointF targetRightTop =
          mPaintingContext.convertPointInViewToScreen(sign, new PointF(right, top));
      PointF targetLeftBottom =
          mPaintingContext.convertPointInViewToScreen(sign, new PointF(left, bottom));
      PointF targetRightBottom =
          mPaintingContext.convertPointInViewToScreen(sign, new PointF(right, bottom));

      /**
       * The arr returns the x and y coordinates of four points, a total of 8 numbers,
       * which are stored in the res array in the order of top-left, top-right, bottom-right,
       * bottom-left.
       */
      res[i * 8] = targetLeftTop.x;
      res[i * 8 + 1] = targetLeftTop.y;
      res[i * 8 + 2] = targetRightTop.x;
      res[i * 8 + 3] = targetRightTop.y;
      res[i * 8 + 4] = targetRightBottom.x;
      res[i * 8 + 5] = targetRightBottom.y;
      res[i * 8 + 6] = targetLeftBottom.x;
      res[i * 8 + 7] = targetLeftBottom.y;
    }
    return res;
  }

  private static native long nativeCreateUIDelegate(long paintingContextPtr, long layoutContextPtr);

  private static native void nativeDestroyUIDelegate(long uiDelegatePtr);
}

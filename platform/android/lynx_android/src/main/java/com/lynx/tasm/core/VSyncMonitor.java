// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.core;

import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Choreographer;
import android.view.Display;
import android.view.WindowManager;
import androidx.annotation.RequiresApi;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.utils.CallStackUtil;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.ref.WeakReference;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

public class VSyncMonitor {
  public final static long DEFAULT_FRAME_TIME_NS = 1000000000 / 60;
  private static volatile WeakReference<WindowManager> mWindowManager;

  private static volatile DisplayManager mDisplayManager;
  private static Choreographer sUIThreadChoreographer = null;

  private static volatile boolean mUseDisplayManager = false;
  private static volatile long mFrameRefreshTimeNS = DEFAULT_FRAME_TIME_NS;

  // Registration is confined to the refresh executor. Removal callbacks can invalidate the display.
  private static DisplayManager mRegisteredDisplayManager;
  private static DisplayManager.DisplayListener mDisplayListener = null;
  private static volatile Display mPrimaryDisplay;

  private static final Executor sRefreshExecutor = Executors.newSingleThreadExecutor(runnable -> {
    Thread thread = new Thread(runnable, "lynx-refresh-rate");
    thread.setDaemon(false);
    thread.setPriority(Thread.NORM_PRIORITY);
    return thread;
  });
  private static final RefreshRateCache sRefreshRateCache =
      new RefreshRateCache(DEFAULT_FRAME_TIME_NS, sRefreshExecutor, new RefreshRateCache.Reader() {
        @Override
        float getRefreshRate() {
          return queryRefreshRate();
        }
      });

  @RequiresApi(api = Build.VERSION_CODES.JELLY_BEAN_MR1)
  static class DisplayListener implements DisplayManager.DisplayListener {
    @Override
    public void onDisplayAdded(int displayId) {
      invalidateDisplay(displayId);
    }

    @Override
    public void onDisplayRemoved(int displayId) {
      invalidateDisplay(displayId);
    }

    private void invalidateDisplay(int displayId) {
      if (displayId == Display.DEFAULT_DISPLAY && shouldRefreshAsync()) {
        mPrimaryDisplay = null;
        sRefreshRateCache.invalidate();
      }
    }

    @Override
    public void onDisplayChanged(int displayId) {
      if (displayId == Display.DEFAULT_DISPLAY && mDisplayManager != null) {
        if (shouldRefreshAsync()) {
          sRefreshRateCache.invalidate();
        } else {
          updateRefreshRateSynchronously();
        }
      }
    }
  }

  private static boolean shouldRefreshAsync() {
    return RefreshRateCache.shouldRefreshAsync(Build.VERSION.SDK_INT);
  }

  private static void updateRefreshRateSynchronously() {
    try {
      Display primaryDisplay = mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY);
      if (primaryDisplay != null) {
        long frameIntervalNS = RefreshRateCache.frameIntervalNS(primaryDisplay.getRefreshRate());
        if (frameIntervalNS > 0) {
          mFrameRefreshTimeNS = frameIntervalNS;
        }
      }
    } catch (RuntimeException e) {
      LLog.e("VSyncMonitor",
          "refresh rate query failed: " + CallStackUtil.getStackTraceStringTrimmed(e));
    }
  }

  private static float queryRefreshRate() {
    try {
      DisplayManager displayManager = mDisplayManager;
      if (!mUseDisplayManager || displayManager == null || !shouldRefreshAsync()
          || Build.VERSION.SDK_INT < Build.VERSION_CODES.JELLY_BEAN_MR1) {
        return 0;
      }
      if (mRegisteredDisplayManager != displayManager) {
        if (mRegisteredDisplayManager != null) {
          mRegisteredDisplayManager.unregisterDisplayListener(mDisplayListener);
        }
        if (mDisplayListener == null) {
          mDisplayListener = new DisplayListener();
        }
        displayManager.registerDisplayListener(
            mDisplayListener, new Handler(Looper.getMainLooper()));
        mRegisteredDisplayManager = displayManager;
        mPrimaryDisplay = null;
      }
      Display primaryDisplay = mPrimaryDisplay;
      if (primaryDisplay == null) {
        primaryDisplay = displayManager.getDisplay(Display.DEFAULT_DISPLAY);
        mPrimaryDisplay = primaryDisplay;
      }
      return primaryDisplay != null ? primaryDisplay.getRefreshRate() : 0;
    } catch (RuntimeException e) {
      mPrimaryDisplay = null;
      LLog.e("VSyncMonitor",
          "refresh rate query failed: " + CallStackUtil.getStackTraceStringTrimmed(e));
      return 0;
    }
  }

  public static void setCurrentWindowManager(WindowManager vm) {
    mWindowManager = new WeakReference<>(vm);
    mUseDisplayManager = false;
  }

  @RequiresApi(api = Build.VERSION_CODES.JELLY_BEAN_MR1)
  public static void setCurrentDisplayManager(DisplayManager dm) {
    if (dm != null) {
      mDisplayManager = dm;
      if (shouldRefreshAsync()) {
        mUseDisplayManager = true;
        sRefreshRateCache.invalidate();
        // Register and obtain the initial period asynchronously without requesting an extra frame.
        sRefreshRateCache.getFrameIntervalNS();
      } else {
        // Preserve synchronous period updates on systems that dispatch display events outside
        // mLock.
        updateRefreshRateSynchronously();
        if (mDisplayListener == null) {
          mDisplayListener = new DisplayListener();
        }
        dm.registerDisplayListener(mDisplayListener, new Handler(Looper.getMainLooper()));
        mUseDisplayManager = true;
      }
    }
  }

  public static void initUIThreadChoreographer() {
    if (sUIThreadChoreographer != null) {
      return;
    }

    UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
      @Override
      public void run() {
        try {
          sUIThreadChoreographer = Choreographer.getInstance();
        } catch (RuntimeException e) {
          LLog.e("VSyncMonitor",
              "initUIThreadChoreographer failed: " + CallStackUtil.getStackTraceStringTrimmed(e));
        }
      }
    });
  }

  @CalledByNative
  public static void request(final long nativePtr) {
    Choreographer.getInstance().postFrameCallback(new Choreographer.FrameCallback() {
      @Override
      public void doFrame(long frameTimeNanos) {
        VSyncMonitor.doFrame(nativePtr, frameTimeNanos);
      }
    });
  }

  @CalledByNative
  public static void requestOnUIThread(final long nativePtr) {
    if (sUIThreadChoreographer == null) {
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          initUIThreadChoreographer();
          requestOnUIThread(nativePtr);
        }
      });
    } else {
      sUIThreadChoreographer.postFrameCallback(new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long frameTimeNanos) {
          VSyncMonitor.doFrame(nativePtr, frameTimeNanos);
        }
      });
    }
  }

  private static long getRefreshRate() {
    if (mUseDisplayManager) {
      return shouldRefreshAsync() ? sRefreshRateCache.getFrameIntervalNS() : mFrameRefreshTimeNS;
    }
    long frameRefreshTimeNS = DEFAULT_FRAME_TIME_NS;
    try {
      WeakReference<WindowManager> windowManager = mWindowManager;
      WindowManager wm = windowManager != null ? windowManager.get() : null;
      if (wm != null) {
        frameRefreshTimeNS = (long) (1000000000.0 / wm.getDefaultDisplay().getRefreshRate());
      }
    } catch (RuntimeException e) {
      // DisplayManagerGlobal wraps failures of the synchronous IPC in RuntimeException.
      LLog.e("VSyncMonitor", "getRefreshRate failed: " + e.getMessage());
    }
    return frameRefreshTimeNS;
  }

  private static void doFrame(long nativePtr, long frameTimeNanos) {
    nativeOnVSync(nativePtr, frameTimeNanos, frameTimeNanos + getRefreshRate());
  }

  private static native void nativeOnVSync(
      long nativePtr, long frameStartTimeNS, long frameEndTimeNS);
}

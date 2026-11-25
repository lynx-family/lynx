// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtool.helper;

import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Base64;
import android.view.View;
import com.lynx.devtool.DevToolPlatformAndroidDelegate;
import com.lynx.tasm.base.LLog;
import java.io.ByteArrayOutputStream;
import java.lang.ref.WeakReference;
import java.nio.IntBuffer;
import java.util.Arrays;

/** State lives on the main thread; only pixel comparison and encoding run on the worker. */
final class ScreencastSession {
  private static final Handler MAIN = new Handler(Looper.getMainLooper());
  private static final int OPTIMIZED_INTERVAL_MS = 125;
  private static final int LEGACY_INTERVAL_MS = 1000;
  private final boolean mOptimized;
  private final int mIntervalMs;
  interface Host {
    View getView();
    long getRevision();
    void sendFrame(String data, float width, float height, double timestamp, int[] frame);
  }
  private Host mHost;
  private WeakReference<View> mLastHostView = new WeakReference<>(null);
  private long mLastHostRevision = -1;
  private WeakReference<View> mView;
  private final WeakReference<DevToolPlatformAndroidDelegate> mDelegate;
  private final String mMode;
  private final int mMaxWidth;
  private final int mMaxHeight;
  private final int mQuality;
  private final boolean mJpegDelta;
  private final ScreencastAck mAck = new ScreencastAck();
  private final ByteArrayOutputStream mEncoded = new ByteArrayOutputStream(64 * 1024);
  private final Runnable mTick = this::tick;
  private boolean mStopped;
  private boolean mPaused;
  private boolean mBusy;
  private int mGeneration;
  private long mLastCapture;
  private Bitmap mBitmap;
  private int[] mPrevious;
  private int[] mCurrent;
  private int mReferenceWidth;
  private int mReferenceHeight;
  // The device size travels with every frame, so a resize must resend even identical pixels.
  private float mReferenceDeviceWidth;
  private float mReferenceDeviceHeight;
  private float mPendingDeviceWidth;
  private float mPendingDeviceHeight;

  ScreencastSession(View view, DevToolPlatformAndroidDelegate delegate, String mode, int maxWidth,
      int maxHeight, int quality, boolean optimized, boolean jpegDelta) {
    mView = new WeakReference<>(view);
    mDelegate = new WeakReference<>(delegate);
    mMode = mode;
    mOptimized = optimized;
    mIntervalMs = optimized ? OPTIMIZED_INTERVAL_MS : LEGACY_INTERVAL_MS;
    // Bound allocations even when the client omits limits or sends unreasonable dimensions.
    mMaxWidth = optimized ? (maxWidth > 0 ? Math.min(maxWidth, 1920) : 720) : maxWidth;
    mMaxHeight = optimized ? (maxHeight > 0 ? Math.min(maxHeight, 1920) : 1280) : maxHeight;
    mQuality = Math.max(0, Math.min(quality, 100));
    mJpegDelta = optimized && jpegDelta;
    MAIN.post(mTick);
  }

  ScreencastSession(Host host, int maxWidth, int maxHeight, int quality) {
    this(null, null, "fullscreen", maxWidth, maxHeight, quality, true, false);
    mHost = host;
  }

  void attach(View view) {
    runOnMain(() -> {
      if (mStopped || mView.get() == view) {
        return;
      }
      mView = new WeakReference<>(view);
      // Discard a capture from the previous view but honor any frame already awaiting an ACK.
      mGeneration++;
      if (!mBusy) {
        schedule();
      }
    });
  }

  private void schedule() {
    MAIN.removeCallbacks(mTick);
    if (!mStopped && !mPaused) {
      MAIN.postDelayed(
          mTick, Math.max(1, mIntervalMs - (SystemClock.uptimeMillis() - mLastCapture)));
    }
  }

  private void tick() {
    if (mStopped || mPaused || mBusy) {
      return;
    }
    if (mOptimized && mAck.expire(SystemClock.uptimeMillis())) {
      mPrevious = null;
    }
    if (mAck.isPending()) {
      if (mOptimized) {
        MAIN.postDelayed(mTick, mIntervalMs);
      }
      return;
    }
    View view = mHost != null ? mHost.getView() : mView.get();
    if (mHost != null) {
      if (view == null) {
        mLastCapture = SystemClock.uptimeMillis();
        schedule();
        return;
      }
      if (mLastHostView.get() != view || mLastHostRevision != mHost.getRevision()) {
        mPrevious = null;
        mLastHostView = new WeakReference<>(view);
        mLastHostRevision = mHost.getRevision();
      }
    }
    if (mHost == null && mDelegate.get() == null) {
      stop();
      return;
    }
    if (view == null) {
      // A later attach restarts capture.
      return;
    }
    mBusy = true;
    mLastCapture = SystemClock.uptimeMillis();
    int generation = mGeneration;
    float density = view.getResources().getDisplayMetrics().density;
    Bitmap reusable = mBitmap;
    mBitmap = null;
    ScreencastSnapshot.capture(view, mMode, mMaxWidth, mMaxHeight, reusable, mHost != null,
        (bitmap, sourceWidth, sourceHeight) -> {
          if (bitmap == null || mStopped || mPaused || generation != mGeneration) {
            finishDiscarded(bitmap);
            return;
          }
          float deviceWidth = sourceWidth / density;
          float deviceHeight = sourceHeight / density;
          boolean full = mAck.needsFullFrame() || mReferenceWidth != bitmap.getWidth()
              || mReferenceHeight != bitmap.getHeight() || mReferenceDeviceWidth != deviceWidth
              || mReferenceDeviceHeight != deviceHeight;
          int baseId = mAck.reference();
          double timestamp = System.currentTimeMillis() / 1000.0;
          ScreenCapturer.getInstance().submit(
              () -> encode(bitmap, deviceWidth, deviceHeight, timestamp, full, baseId, generation));
        });
  }

  private void encode(Bitmap bitmap, float deviceWidth, float deviceHeight, double timestamp,
      boolean full, int baseId, int generation) {
    String data = null;
    ScreencastDiff.Region region = null;
    boolean delta = false;
    try {
      int width = bitmap.getWidth();
      int height = bitmap.getHeight();
      if (mCurrent == null || mCurrent.length != width * height) {
        mCurrent = new int[width * height];
      }
      // Snapshots are software ARGB_8888. Compare stored pixels without color conversion.
      int stride = bitmap.getRowBytes() / Integer.BYTES;
      if (stride == width) {
        bitmap.copyPixelsToBuffer(IntBuffer.wrap(mCurrent));
      } else {
        int[] padded = new int[stride * height];
        bitmap.copyPixelsToBuffer(IntBuffer.wrap(padded));
        for (int y = 0; y < height; y++) {
          System.arraycopy(padded, y * stride, mCurrent, y * width, width);
        }
      }
      if (mJpegDelta && !full) {
        region = ScreencastDiff.compare(mPrevious, mCurrent, width, height);
      } else if (full || !Arrays.equals(mPrevious, mCurrent)) {
        region = new ScreencastDiff.Region(0, 0, width, height);
      }
      if (region != null) {
        delta = mJpegDelta && !full && region.isSmall(width, height);
        if (!delta) {
          region = new ScreencastDiff.Region(0, 0, width, height);
        }
        Bitmap image = delta
            ? Bitmap.createBitmap(bitmap, region.x, region.y, region.width, region.height)
            : bitmap;
        try {
          mEncoded.reset();
          if (!image.compress(Bitmap.CompressFormat.JPEG, mQuality, mEncoded)) {
            throw new IllegalStateException("JPEG encoding failed");
          }
        } finally {
          if (image != bitmap) {
            image.recycle();
          }
        }
        data = Base64.encodeToString(mEncoded.toByteArray(), Base64.NO_WRAP);
      }
    } catch (RuntimeException error) {
      LLog.w("Screencast", "Cannot encode snapshot: " + error);
    }
    final String frameData = data;
    final ScreencastDiff.Region frameRegion = region;
    final boolean isDelta = delta;
    MAIN.post(() -> {
      if (mStopped || mPaused || generation != mGeneration) {
        finishDiscarded(bitmap);
        return;
      }
      mBusy = false;
      mBitmap = bitmap;
      if (frameData != null) {
        DevToolPlatformAndroidDelegate delegate = mDelegate.get();
        if (delegate == null && mHost == null) {
          stop();
          return;
        }
        int id = mAck.send(SystemClock.uptimeMillis(), isDelta);
        mPendingDeviceWidth = deviceWidth;
        mPendingDeviceHeight = deviceHeight;
        if (!mOptimized) {
          sendLegacyFrame(delegate, frameData, deviceWidth, deviceHeight);
        } else {
          int[] frame = {id, isDelta ? baseId : 0, bitmap.getWidth(), bitmap.getHeight(),
              frameRegion.x, frameRegion.y, frameRegion.width, frameRegion.height};
          if (mHost != null) {
            mHost.sendFrame(frameData, deviceWidth, deviceHeight, timestamp, frame);
          } else {
            delegate.sendOptimizedScreenCast(
                frameData, deviceWidth, deviceHeight, timestamp, frame);
          }
        }
      }
      schedule();
    });
  }

  void acknowledge(int id, boolean applied) {
    MAIN.post(() -> {
      if (mStopped || mPaused) {
        return;
      }
      boolean released = mOptimized ? mAck.acknowledge(id, applied) : mAck.acknowledgeLegacy();
      if (!released) {
        return;
      }
      if (!mOptimized || applied) {
        int[] reusable = mPrevious;
        mPrevious = mCurrent;
        mCurrent = reusable;
        mReferenceWidth = mBitmap.getWidth();
        mReferenceHeight = mBitmap.getHeight();
        mReferenceDeviceWidth = mPendingDeviceWidth;
        mReferenceDeviceHeight = mPendingDeviceHeight;
      } else {
        mPrevious = null;
      }
      schedule();
    });
  }

  void setPaused(boolean paused) {
    runOnMain(() -> {
      if (mStopped || mPaused == paused) {
        return;
      }
      mPaused = paused;
      mGeneration++;
      mAck.reset();
      // The worker may still be reading the reference. Defer its release until completion.
      MAIN.removeCallbacks(mTick);
      if (!mBusy) {
        mPrevious = null;
        schedule();
      }
    });
  }

  void stop() {
    runOnMain(() -> {
      mStopped = true;
      mGeneration++;
      MAIN.removeCallbacks(mTick);
      mAck.reset();
      if (!mBusy) {
        release();
      }
    });
  }

  private void finishDiscarded(Bitmap bitmap) {
    if (bitmap != null) {
      bitmap.recycle();
    }
    mBusy = false;
    mPrevious = null;
    if (mStopped) {
      release();
    } else {
      schedule();
    }
  }

  private void release() {
    if (mBitmap != null) {
      mBitmap.recycle();
      mBitmap = null;
    }
    mPrevious = null;
    mCurrent = null;
    mView.clear();
    mDelegate.clear();
    mHost = null;
    mLastHostView.clear();
  }

  private static void sendLegacyFrame(
      DevToolPlatformAndroidDelegate delegate, String data, float deviceWidth, float deviceHeight) {
    ScreenCapturer.ScreenMetadata metadata = new ScreenCapturer.ScreenMetadata();
    metadata.mDeviceWidth = deviceWidth;
    metadata.mDeviceHeight = deviceHeight;
    metadata.mPageScaleFactor = 1;
    delegate.sendScreenCast(data, metadata, metadata.mPageScaleFactor, 0);
  }

  private static void runOnMain(Runnable runnable) {
    if (Looper.myLooper() == Looper.getMainLooper()) {
      runnable.run();
    } else {
      MAIN.post(runnable);
    }
  }
}

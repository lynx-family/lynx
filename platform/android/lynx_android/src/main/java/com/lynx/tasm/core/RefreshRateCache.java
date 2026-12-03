// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.core;

import java.util.concurrent.Executor;
import java.util.concurrent.atomic.AtomicBoolean;

/** Keeps display queries outside frame callbacks and limits refresh work to one pending task. */
final class RefreshRateCache {
  abstract static class Reader {
    abstract float getRefreshRate();
  }

  abstract static class Clock {
    abstract long nanoTime();
  }

  static final long RETRY_DELAY_NS = 250000000L;
  private static final int DISPLAY_MANAGER_MIN_SDK = 17;
  private static final int DISPLAY_DISPATCH_OUTSIDE_LOCK_SDK = 34;

  static boolean shouldRefreshAsync(int sdkVersion) {
    // Android 14 moved display listener dispatch outside the process-wide display lock.
    return sdkVersion >= DISPLAY_MANAGER_MIN_SDK && sdkVersion < DISPLAY_DISPATCH_OUTSIDE_LOCK_SDK;
  }

  static long frameIntervalNS(float refreshRate) {
    double frameIntervalNS = 1000000000.0 / refreshRate;
    if (refreshRate > 0 && !Float.isInfinite(refreshRate) && frameIntervalNS >= 1
        && frameIntervalNS < Long.MAX_VALUE) {
      return (long) frameIntervalNS;
    }
    return 0;
  }

  private final Executor mExecutor;
  private final Reader mReader;
  private final Clock mClock;
  private final AtomicBoolean mDirty = new AtomicBoolean(true);
  private final AtomicBoolean mRefreshPending = new AtomicBoolean(false);
  private final Runnable mRefreshTask = this::refresh;
  private volatile long mFrameIntervalNS;
  private volatile long mRetryAfterNS;

  RefreshRateCache(long initialFrameIntervalNS, Executor executor, Reader reader) {
    this(initialFrameIntervalNS, executor, reader, new Clock() {
      @Override
      long nanoTime() {
        return System.nanoTime();
      }
    });
  }

  RefreshRateCache(long initialFrameIntervalNS, Executor executor, Reader reader, Clock clock) {
    mFrameIntervalNS = initialFrameIntervalNS;
    mExecutor = executor;
    mReader = reader;
    mClock = clock;
  }

  void invalidate() {
    mDirty.set(true);
  }

  long getFrameIntervalNS() {
    if (mDirty.get() && mRefreshPending.compareAndSet(false, true)) {
      long retryAfterNS = mRetryAfterNS;
      if (!mDirty.get() || (retryAfterNS != 0 && mClock.nanoTime() - retryAfterNS < 0)) {
        mRefreshPending.set(false);
      } else {
        try {
          mExecutor.execute(mRefreshTask);
        } catch (RuntimeException e) {
          retryLater();
          mRefreshPending.set(false);
        }
      }
    }
    return mFrameIntervalNS;
  }

  private void refresh() {
    // Include changes while queued; changes during the query stay dirty until the next frame.
    mDirty.set(false);
    try {
      long frameIntervalNS = frameIntervalNS(mReader.getRefreshRate());
      if (frameIntervalNS > 0) {
        mFrameIntervalNS = frameIntervalNS;
        mRetryAfterNS = 0;
      } else {
        retryLater();
      }
    } catch (RuntimeException e) {
      retryLater();
    } finally {
      mRefreshPending.set(false);
    }
  }

  private void retryLater() {
    mRetryAfterNS = mClock.nanoTime() + RETRY_DELAY_NS;
    mDirty.set(true);
  }
}

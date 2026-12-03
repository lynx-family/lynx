// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.core;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Queue;
import java.util.concurrent.Executor;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.Before;
import org.junit.Test;

public class RefreshRateCacheTest {
  private static final long DEFAULT_INTERVAL_NS = 1000000000L / 60;
  private final ManualExecutor mExecutor = new ManualExecutor();
  private final AtomicReference<Float> mRefreshRate = new AtomicReference<>(120f);
  private final AtomicInteger mReads = new AtomicInteger();
  private long mTimeNS;
  private RefreshRateCache mCache;

  private RefreshRateCache createCache(RefreshRateCache.Reader reader) {
    return new RefreshRateCache(
        DEFAULT_INTERVAL_NS, mExecutor, reader, new RefreshRateCache.Clock() {
          @Override
          long nanoTime() {
            return mTimeNS;
          }
        });
  }

  @Before
  public void setUp() {
    mCache = createCache(new RefreshRateCache.Reader() {
      @Override
      float getRefreshRate() {
        mReads.incrementAndGet();
        return mRefreshRate.get();
      }
    });
  }

  @Test
  public void asyncRefreshCoversDisplayManagerVersionsBeforeAndroid14() {
    for (int sdkVersion : new int[] {17, 23, 29, 30, 31, 32, 33}) {
      assertTrue(RefreshRateCache.shouldRefreshAsync(sdkVersion));
    }
  }

  @Test
  public void unsupportedAndNewerSystemsDoNotUseAsyncRefresh() {
    for (int sdkVersion : new int[] {16, 34, 35, 36}) {
      assertFalse(RefreshRateCache.shouldRefreshAsync(sdkVersion));
    }
  }

  @Test
  public void initialReadReturnsDefaultWithoutQueryingDisplay() {
    assertEquals(DEFAULT_INTERVAL_NS, mCache.getFrameIntervalNS());
    assertEquals(0, mReads.get());
    assertEquals(1, mExecutor.size());
    mExecutor.runNext();
    assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
    assertEquals(1, mReads.get());
    assertEquals(0, mExecutor.size());
  }

  @Test
  public void idleDisplayChangesDoNotScheduleWork() {
    mCache.getFrameIntervalNS();
    mExecutor.runNext();
    for (int i = 0; i < 1000; i++) {
      mCache.invalidate();
    }
    assertEquals(0, mExecutor.size());
    assertEquals(1, mReads.get());
    assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
    assertEquals(1, mExecutor.size());
  }

  @Test
  public void changesWhileQueuedAreReadTogether() {
    mCache.getFrameIntervalNS();
    for (int i = 0; i < 1000; i++) {
      mRefreshRate.set(i % 2 == 0 ? 60f : 90f);
      mCache.invalidate();
      mCache.getFrameIntervalNS();
    }
    assertEquals(1, mExecutor.size());
    mExecutor.runNext();
    assertEquals(1000000000L / 90, mCache.getFrameIntervalNS());
    assertEquals(1, mReads.get());
    assertEquals(0, mExecutor.size());
  }

  @Test
  public void changeDuringQueryIsRefreshedOnTheNextRequest() {
    AtomicReference<RefreshRateCache> cache = new AtomicReference<>();
    mCache = createCache(new RefreshRateCache.Reader() {
      @Override
      float getRefreshRate() {
        if (mReads.getAndIncrement() == 0) {
          cache.get().invalidate();
          return 60f;
        }
        return 120f;
      }
    });
    cache.set(mCache);
    mCache.getFrameIntervalNS();
    mExecutor.runNext();
    assertEquals(0, mExecutor.size());
    assertEquals(DEFAULT_INTERVAL_NS, mCache.getFrameIntervalNS());
    assertEquals(1, mExecutor.size());
    mExecutor.runNext();
    assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
    assertEquals(2, mReads.get());
    assertEquals(0, mExecutor.size());
  }

  @Test
  public void queryFailureRetainsTheLastValueAndRetriesOnlyWhenRequested() {
    mCache = createCache(new RefreshRateCache.Reader() {
      @Override
      float getRefreshRate() {
        if (mReads.getAndIncrement() == 0) {
          throw new IllegalStateException("display temporarily unavailable");
        }
        return 120f;
      }
    });
    mCache.getFrameIntervalNS();
    mExecutor.runNext();
    assertEquals(DEFAULT_INTERVAL_NS, mCache.getFrameIntervalNS());
    assertEquals(0, mExecutor.size());
    mTimeNS = RefreshRateCache.RETRY_DELAY_NS - 1;
    mCache.getFrameIntervalNS();
    assertEquals(0, mExecutor.size());
    mTimeNS++;
    assertEquals(0, mExecutor.size());
    mCache.getFrameIntervalNS();
    assertEquals(1, mExecutor.size());
    mExecutor.runNext();
    assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
    assertEquals(2, mReads.get());
  }

  @Test
  public void invalidRatesCannotReplaceTheLastValidPeriod() {
    mCache.getFrameIntervalNS();
    mExecutor.runNext();
    for (float rate : new float[] {0f, -60f, Float.NaN, Float.POSITIVE_INFINITY,
             Float.NEGATIVE_INFINITY, Float.MIN_VALUE, Float.MAX_VALUE}) {
      mRefreshRate.set(rate);
      mCache.invalidate();
      mCache.getFrameIntervalNS();
      mExecutor.runNext();
      assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
      assertEquals(0, mExecutor.size());
      mTimeNS += RefreshRateCache.RETRY_DELAY_NS;
    }
  }

  @Test
  public void rejectedSubmissionDoesNotLeaveRefreshPermanentlyPending() {
    Executor executor = command -> {
      if (mReads.getAndIncrement() == 0) {
        throw new RejectedExecutionException("worker unavailable");
      }
      mExecutor.execute(command);
    };
    mCache = new RefreshRateCache(DEFAULT_INTERVAL_NS, executor,
        new RefreshRateCache.Reader() {
          @Override
          float getRefreshRate() {
            return 120f;
          }
        },
        new RefreshRateCache.Clock() {
          @Override
          long nanoTime() {
            return mTimeNS;
          }
        });
    assertEquals(DEFAULT_INTERVAL_NS, mCache.getFrameIntervalNS());
    mTimeNS = RefreshRateCache.RETRY_DELAY_NS;
    mCache.getFrameIntervalNS();
    assertEquals(1, mExecutor.size());
    mExecutor.runNext();
    assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
  }

  @Test
  public void concurrentRequestsCannotAccumulateRefreshTasks() throws Exception {
    ExecutorService callers = Executors.newFixedThreadPool(8);
    try {
      List<Future<?>> requests = new ArrayList<>();
      for (int i = 0; i < 1000; i++) {
        requests.add(callers.submit(() -> {
          mCache.invalidate();
          mCache.getFrameIntervalNS();
        }));
      }
      for (Future<?> request : requests) {
        request.get(10, TimeUnit.SECONDS);
      }
      assertEquals(1, mExecutor.size());
      assertEquals(0, mReads.get());
      mExecutor.runNext();
      assertEquals(1000000000L / 120, mCache.getFrameIntervalNS());
      assertEquals(1, mReads.get());
      assertEquals(0, mExecutor.size());
    } finally {
      callers.shutdownNow();
      assertTrue(callers.awaitTermination(10, TimeUnit.SECONDS));
    }
  }

  private static class ManualExecutor implements Executor {
    private final Queue<Runnable> mTasks = new ArrayDeque<>();

    @Override
    public synchronized void execute(Runnable command) {
      mTasks.add(command);
    }

    synchronized int size() {
      return mTasks.size();
    }

    void runNext() {
      Runnable task;
      synchronized (this) {
        task = mTasks.remove();
      }
      task.run();
    }
  }
}

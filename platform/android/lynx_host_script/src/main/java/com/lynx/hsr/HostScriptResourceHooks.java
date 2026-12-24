// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.hsr;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.core.LynxThreadPool;
import com.lynx.tasm.core.resource.LynxHostScriptResourceHooks;
import com.lynx.tasm.utils.UIThreadUtils;
import java.nio.charset.StandardCharsets;

/** Resource fetch decisions provided by the optional Host Script library. */
@Keep
final class HostScriptResourceHooks implements LynxHostScriptResourceHooks.Delegate {
  static final HostScriptResourceHooks INSTANCE = new HostScriptResourceHooks();
  private static final String TAG = "HostScriptResourceHooks";
  private static volatile boolean sAvailable;

  private HostScriptResourceHooks() {}

  @CalledByNative
  private static void setAvailable() {
    sAvailable = true;
  }

  @Override
  public boolean hasHandler(long viewId) {
    return sAvailable && viewId >= 0 && nativeHasHandler(viewId);
  }

  @Override
  public void dispatch(final long viewId, @NonNull final String url,
      @NonNull final String resourceType, boolean reqInCurThread,
      @NonNull final LynxHostScriptResourceHooks.Callback callback) {
    // Only take over loading when an active resource.fetch interceptor exists.
    // For passive trace recording, fire a read-only UI observation and resume
    // immediately on the original thread/executor without waiting for UI.
    if (!nativeHasActiveHandler(viewId)) {
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          safeObserve(viewId, url, resourceType);
        }
      });
      resumeOnExecutor(reqInCurThread, new Runnable() {
        @Override
        public void run() {
          callback.onProceed(url);
        }
      }, callback);
      return;
    }
    // Only a synchronous UI caller can resume the load inline after the decision.
    final boolean loadInline = reqInCurThread && UIThreadUtils.isOnUiThread();
    UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
      @Override
      public void run() {
        final Object decision = safeDispatch(viewId, url, resourceType);
        Runnable resume = new Runnable() {
          @Override
          public void run() {
            if (decision instanceof byte[]) {
              callback.onMock((byte[]) decision);
            } else {
              callback.onProceed(decision instanceof String ? (String) decision : url);
            }
          }
        };
        resumeOnExecutor(loadInline, resume, callback);
      }
    });
  }

  private static void resumeOnExecutor(
      boolean inline, Runnable resume, LynxHostScriptResourceHooks.Callback callback) {
    if (inline) {
      resume.run();
      return;
    }
    try {
      LynxThreadPool.getBriefIOExecutor().execute(resume);
    } catch (Throwable e) {
      callback.onError(e.getMessage());
    }
  }

  // On UI. Falls back to the original request if dispatch fails.
  @Nullable
  private static Object safeDispatch(long viewId, String url, String resourceType) {
    try {
      return nativeDispatch(viewId, url.getBytes(StandardCharsets.UTF_8), resourceType);
    } catch (Throwable e) {
      LLog.e(TAG, "Host Script resource.fetch failed: " + e.getMessage());
      return null;
    }
  }

  // On UI. Best-effort passive trace recording without running handlers.
  private static void safeObserve(long viewId, String url, String resourceType) {
    try {
      nativeObserve(viewId, url.getBytes(StandardCharsets.UTF_8), resourceType);
    } catch (Throwable e) {
      LLog.e(TAG, "Host Script resource.fetch observe failed: " + e.getMessage());
    }
  }

  private static native boolean nativeHasHandler(long viewId);

  private static native boolean nativeHasActiveHandler(long viewId);

  // On UI. Returns a redirect String, mock byte[], or null to continue the original fetch.
  @Nullable
  private static native Object nativeDispatch(long viewId, byte[] url, String resourceType);

  private static native void nativeObserve(long viewId, byte[] url, String resourceType);
}

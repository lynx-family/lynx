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
        if (loadInline) {
          resume.run();
          return;
        }
        try {
          LynxThreadPool.getBriefIOExecutor().execute(resume);
        } catch (Throwable e) {
          callback.onError(e.getMessage());
        }
      }
    });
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

  private static native boolean nativeHasHandler(long viewId);

  // On UI. Returns a redirect String, mock byte[], or null to continue the original fetch.
  @Nullable
  private static native Object nativeDispatch(long viewId, byte[] url, String resourceType);
}

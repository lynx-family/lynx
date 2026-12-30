// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.hsr;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.utils.UIThreadUtils;

/** Runs test scripts in the installed Android Host Script runtime. */
@Keep
public final class LynxHostScript {
  /** Background (BTS), main-thread script (MTS) and UI contexts. */
  public static final int THREAD_BACKGROUND = 0;
  public static final int THREAD_MAIN = 1;
  public static final int THREAD_UI = 2;
  public static final String ERROR_UNSUPPORTED = "UNSUPPORTED";

  public interface LoadCallback {
    /** Runs on the UI thread once synchronous entry execution ends; error is null on success. */
    void onComplete(@Nullable String error);
  }

  @Keep
  public interface EvaluateCallback {
    /**
     * Runs on the UI thread. On success error is null and json is the result as JSON, or null when
     * the result is undefined.
     */
    void onComplete(@Nullable String json, @Nullable String error);
  }

  private LynxHostScript() {}

  public static boolean isAvailable() {
    return LynxHostScriptRuntime.isInstalled();
  }

  /**
   * Replaces the selected context with {@code source}. Other contexts and live Views are kept;
   * the new script registers again to obtain Views. An empty source unloads the context.
   */
  public static void loadScript(
      @NonNull String source, @NonNull String url, int thread, @NonNull LoadCallback callback) {
    checkThread(thread);
    if (!isAvailable()) {
      UIThreadUtils.runOnUiThread(() -> callback.onComplete(ERROR_UNSUPPORTED));
      return;
    }
    nativeLoadScript(source, url, thread, (json, error) -> callback.onComplete(error));
  }

  /**
   * Runs {@code source} synchronously in the selected context, sharing the globals of the loaded
   * script, and reports its completion value. Promise results are rejected.
   */
  public static void evaluate(
      @NonNull String source, @NonNull String url, int thread, @NonNull EvaluateCallback callback) {
    checkThread(thread);
    if (!isAvailable()) {
      UIThreadUtils.runOnUiThread(() -> callback.onComplete(null, ERROR_UNSUPPORTED));
      return;
    }
    nativeEvaluate(source, url, thread, callback);
  }

  private static void checkThread(int thread) {
    if (thread < THREAD_BACKGROUND || thread > THREAD_UI) {
      throw new IllegalArgumentException("Unknown Host Script thread " + thread);
    }
  }

  @CalledByNative
  private static void onComplete(EvaluateCallback callback, String json, String error) {
    UIThreadUtils.runOnUiThread(() -> callback.onComplete(json, error));
  }

  private static native void nativeLoadScript(
      String source, String url, int thread, EvaluateCallback callback);
  private static native void nativeEvaluate(
      String source, String url, int thread, EvaluateCallback callback);
}

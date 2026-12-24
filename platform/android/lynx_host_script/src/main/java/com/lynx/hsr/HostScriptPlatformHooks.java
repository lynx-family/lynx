// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.hsr;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Generic process-level platform extension channel for Host Script Runtime.
 * Allows Android host code to expose queries, commands and events to the
 * Framework Realm without adding new C++ or JNI glue per capability.
 */
@Keep
public final class HostScriptPlatformHooks {
  private static final String TAG = "HostScriptPlatformHooks";
  private static volatile boolean sAvailable;
  private static volatile Delegate sDelegate;

  @Keep
  public interface Callback {
    /** Completes a dispatched platform command at most once. */
    void onComplete(@Nullable String error, @Nullable String resultJson, @Nullable byte[] binary);
  }

  @Keep
  public interface Delegate {
    /**
     * Synchronous query (may be invoked from any Host Script thread).
     * Return a JSON-encoded string, or null when the key is unhandled.
     */
    @Nullable String query(@NonNull String key, @NonNull String paramsJson);

    /**
     * Runs on the Android UI thread. Return true if the op was accepted;
     * when returning true and callback is non-null, invoke callback once.
     */
    boolean dispatch(@NonNull String op, @NonNull String paramsJson, @Nullable byte[] binary,
        @Nullable Callback callback);
  }

  private HostScriptPlatformHooks() {}

  public static void setDelegate(@Nullable Delegate delegate) {
    sDelegate = delegate;
  }

  public static void emitEvent(@NonNull String type, @Nullable String payloadJson) {
    if (!sAvailable || type.isEmpty()) {
      return;
    }
    String payload = payloadJson == null ? "{}" : payloadJson;
    nativeEmitEvent(
        type.getBytes(StandardCharsets.UTF_8), payload.getBytes(StandardCharsets.UTF_8));
  }

  @CalledByNative
  private static void setAvailable() {
    sAvailable = true;
  }

  // Do not put parameter annotations on @CalledByNative methods because
  // jni_generator parses them as Java types.
  @Nullable
  @CalledByNative
  private static byte[] query(byte[] keyBytes, byte[] paramsJsonBytes) {
    Delegate delegate = sDelegate;
    if (delegate == null || keyBytes == null || keyBytes.length == 0) {
      return null;
    }
    try {
      String key = new String(keyBytes, StandardCharsets.UTF_8);
      String paramsJson = paramsJsonBytes == null || paramsJsonBytes.length == 0
          ? "{}"
          : new String(paramsJsonBytes, StandardCharsets.UTF_8);
      String result = delegate.query(key, paramsJson);
      return result == null ? null : result.getBytes(StandardCharsets.UTF_8);
    } catch (Throwable e) {
      LLog.e(TAG, "Host Script platform query failed: " + e.getMessage());
      return null;
    }
  }

  @CalledByNative
  private static boolean dispatch(
      byte[] opBytes, byte[] paramsJsonBytes, byte[] binary, final long callbackId) {
    Delegate delegate = sDelegate;
    if (delegate == null || opBytes == null || opBytes.length == 0) {
      return false;
    }
    final AtomicBoolean completed = new AtomicBoolean(false);
    final Callback callback = callbackId == 0 ? null : new Callback() {
      @Override
      public void onComplete(
          @Nullable String error, @Nullable String resultJson, @Nullable byte[] resultBinary) {
        if (!completed.compareAndSet(false, true) || !sAvailable) {
          return;
        }
        byte[] errorBytes = error == null ? null : error.getBytes(StandardCharsets.UTF_8);
        byte[] resultBytes =
            resultJson == null ? null : resultJson.getBytes(StandardCharsets.UTF_8);
        nativeCompleteCommand(callbackId, errorBytes, resultBytes, resultBinary);
      }
    };
    try {
      String op = new String(opBytes, StandardCharsets.UTF_8);
      String paramsJson = paramsJsonBytes == null || paramsJsonBytes.length == 0
          ? "{}"
          : new String(paramsJsonBytes, StandardCharsets.UTF_8);
      boolean accepted = delegate.dispatch(op, paramsJson, binary, callback);
      if (!accepted) {
        return !completed.compareAndSet(false, true);
      }
      return true;
    } catch (Throwable e) {
      LLog.e(TAG, "Host Script platform dispatch failed: " + e.getMessage());
      if (callback != null && completed.compareAndSet(false, true) && sAvailable) {
        String message = e.getMessage() != null ? e.getMessage() : e.toString();
        nativeCompleteCommand(callbackId, message.getBytes(StandardCharsets.UTF_8), null, null);
        return true;
      }
      return false;
    }
  }

  private static native void nativeCompleteCommand(
      long callbackId, byte[] errorBytes, byte[] resultJsonBytes, byte[] binary);

  private static native void nativeEmitEvent(byte[] typeBytes, byte[] payloadJsonBytes);
}

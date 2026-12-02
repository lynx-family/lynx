// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.core.resource;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;

/** Thin engine-side bridge for the optional Host Script resource fetch hook. */
@RestrictTo(RestrictTo.Scope.LIBRARY)
public final class LynxHostScriptResourceHooks {
  private static volatile Delegate sDelegate;

  private LynxHostScriptResourceHooks() {}

  /** Callback used by a registered delegate to resume or answer a resource fetch. */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public interface Callback {
    void onMock(byte[] data);

    void onProceed(@Nullable String url);

    void onError(@Nullable String message);
  }

  /** Implementation supplied by the optional Host Script library on install. */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public interface Delegate {
    boolean hasHandler(long viewId);

    void dispatch(long viewId, @NonNull String url, @NonNull String resourceType,
        boolean reqInCurThread, @NonNull Callback callback);
  }

  public static void setDelegate(@Nullable Delegate delegate) {
    sDelegate = delegate;
  }

  @Nullable
  public static Delegate getDelegate() {
    return sDelegate;
  }

  /**
   * Takes over a lazy bundle, frame, or external JS request when a Host Script delegate has a
   * handler for its View. Returns false to leave the request to the original path untouched.
   */
  static boolean intercept(final LynxResourceLoader loader, long viewId, final long responseHandler,
      final String url, final int type, boolean reqInCurThread, final boolean isFrame) {
    Delegate delegate = sDelegate;
    String resourceType = type == LynxResourceType.LYNX_RESOURCE_TYPE_EXTERNAL_JS ? "externalJs"
        : type == LynxResourceType.LYNX_RESOURCE_TYPE_JS_LAZY_BUNDLE
        ? (isFrame ? "frame" : "lazyBundle")
        : null;
    if (delegate == null || url == null || resourceType == null || !delegate.hasHandler(viewId)) {
      return false;
    }
    delegate.dispatch(viewId, url, resourceType, reqInCurThread, new Callback() {
      @Override
      public void onMock(byte[] data) {
        loader.deliverMockedResource(responseHandler, url, type, isFrame, data);
      }

      @Override
      public void onProceed(String resolvedUrl) {
        loader.loadResource(
            responseHandler, resolvedUrl != null ? resolvedUrl : url, type, isFrame);
      }

      @Override
      public void onError(String message) {
        // to release native pointer if exception occurs
        LynxResourceLoader.InvokeNativeCallbackWithBytes(
            responseHandler, null, LynxResourceLoader.RESOURCE_LOADER_FAILED, message);
      }
    });
    return true;
  }
}

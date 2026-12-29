// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.core.resource;

import com.lynx.tasm.LynxResourceHandle;
import com.lynx.tasm.LynxSubErrorCode;
import com.lynx.tasm.base.LLog;

/**
 * Provide unified generic resource loading callback.
 */
class GenericResourceCallback extends GuardedResourceCallback {
  private final long mResponseHandler;

  GenericResourceCallback(String url, long responseHandler) {
    super(url);
    this.mResponseHandler = responseHandler;
  }

  public void onResourceLoaded(boolean success, byte[] data, String errorMsg) {
    if (!EnsureInvokedOnce()) {
      LLog.e(LynxResourceLoader.TAG,
          "[ResourceHandle] External bytecode failure_stage=bytes_fetch_callback, failure_reason=duplicate_callback");
      // Ensure responseHandler should be invoked just once.
      return;
    }
    boolean callbackSucceeded = success && data != null && data.length > 0;
    if (!callbackSucceeded) {
      LLog.e(LynxResourceLoader.TAG,
          "[ResourceHandle] External bytecode failure_stage=bytes_fetch_callback, failure_reason="
              + (success ? "empty_resource" : "fetch_failed"));
    }
    int errCode = LynxResourceLoader.RESOURCE_LOADER_SUCCESS;
    if (success) {
      LLog.i(LynxResourceLoader.TAG, "load resource success with url: " + mUrl);
      if (data == null || data.length == 0) {
        errCode = LynxSubErrorCode.E_RESOURCE_EXTERNAL_RESOURCE_REQUEST_FAILED;
        errorMsg = LynxResourceLoader.MSG_NULL_DATA;
      }
      LynxResourceLoader.InvokeNativeCallbackWithBytes(mResponseHandler, data, errCode, errorMsg);
    } else {
      LLog.i(LynxResourceLoader.TAG,
          "load resource failed with url: " + mUrl + " error message: " + errorMsg);
      errCode = LynxSubErrorCode.E_RESOURCE_EXTERNAL_RESOURCE_REQUEST_FAILED;
      LynxResourceLoader.InvokeNativeCallbackWithBytes(
          mResponseHandler, null, errCode, errorMsg + ": " + errorMsg);
    }
  }

  public void onResourceHandleLoaded(
      boolean success, LynxResourceHandle resourceHandle, String errorMsg) {
    if (!EnsureInvokedOnce()) {
      LLog.e(LynxResourceLoader.TAG,
          "[ResourceHandle] External bytecode failure_stage=handle_fetch_callback, failure_reason=duplicate_callback");
      return;
    }
    if (success && resourceHandle != null) {
      LynxResourceLoader.InvokeNativeCallbackWithHandle(
          mResponseHandler, resourceHandle, LynxResourceLoader.RESOURCE_LOADER_SUCCESS, errorMsg);
      return;
    }

    String failureReason = success ? "null_handle" : "fetch_failed";
    LLog.e(LynxResourceLoader.TAG,
        "[ResourceHandle] External bytecode failure_stage=handle_fetch_callback, failure_reason="
            + failureReason);
    LynxResourceLoader.InvokeNativeCallbackWithBytes(mResponseHandler, null,
        LynxSubErrorCode.E_RESOURCE_EXTERNAL_RESOURCE_REQUEST_FAILED, errorMsg);
  }
}

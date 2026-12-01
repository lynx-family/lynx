// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.resourceprovider;

import androidx.annotation.Nullable;
import java.util.Map;

public final class LynxResourceResponse<T> {
  public enum ResponseState { FAILED, SUCCESS }

  private ResponseState state;
  private T data;
  private Throwable error;
  private Map<String, Object> extra;

  private LynxResourceResponse() {}

  /**
   * Attaches additional information about this response, such as how the data was obtained. A
   * fetcher sets it before invoking the callback. Lynx passes it to the requester without reading
   * it; the keys and values are agreed between the fetcher and the requester.
   */
  public void setExtra(@Nullable Map<String, Object> extra) {
    this.extra = extra;
  }

  /**
   * @return the additional information set by the fetcher, or null if it set none.
   */
  @Nullable
  public Map<String, Object> getExtra() {
    return this.extra;
  }

  public ResponseState getState() {
    return this.state;
  }

  public Throwable getError() {
    return this.error;
  }

  public T getData() {
    return this.data;
  }

  public static LynxResourceResponse onFailed(Throwable error) {
    LynxResourceResponse response = new LynxResourceResponse();
    response.state = ResponseState.FAILED;
    response.error = error;
    return response;
  }

  public static <T> LynxResourceResponse<T> onSuccess(T data) {
    LynxResourceResponse<T> response = new LynxResourceResponse<T>();
    response.state = ResponseState.SUCCESS;
    response.data = data;
    return response;
  }
}

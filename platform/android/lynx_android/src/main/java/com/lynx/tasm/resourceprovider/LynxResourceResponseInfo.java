// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.resourceprovider;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/**
 * Describes how a fetcher obtained the data of a completed resource request.
 *
 * A fetcher may attach it to a response before invoking the callback. Callers use it for
 * diagnostics only, so leaving it unset does not change how a response is handled.
 */
public final class LynxResourceResponseInfo {
  /**
   * Where the data of a response came from.
   */
  public enum Source {
    /** The fetcher did not report a source. */
    UNKNOWN,
    /** A memory cache of the current process. */
    MEMORY,
    /** A cache on local disk, including entries the server confirmed as still valid. */
    DISK_CACHE,
    /** A resource package delivered to the device before the request. */
    OFFLINE,
    /** A resource bundled with the application. */
    BUILTIN,
    /** Downloaded over the network for this request. */
    NETWORK,
  }

  @NonNull private final Source mSource;
  private final boolean mRequestReused;

  /**
   * @param source where the data came from. Null is treated as {@link Source#UNKNOWN}.
   * @param requestReused whether the request shared the result of an identical request that was
   *     already in progress.
   */
  public LynxResourceResponseInfo(@Nullable Source source, boolean requestReused) {
    mSource = source != null ? source : Source.UNKNOWN;
    mRequestReused = requestReused;
  }

  @NonNull
  public Source getSource() {
    return mSource;
  }

  public boolean isRequestReused() {
    return mRequestReused;
  }
}

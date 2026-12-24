// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.hsr;

import android.content.Context;
import androidx.annotation.Nullable;
import com.lynx.tasm.LynxHostScriptViewHooks;
import com.lynx.tasm.core.resource.LynxHostScriptResourceHooks;
import com.lynx.tasm.service.ILynxHostScriptTransportService;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.utils.UIThreadUtils;

/** Optional control runtime. Requires a matching Lynx engine with N-API support. */
public final class LynxHostScriptRuntime {
  private static volatile boolean sInstalled;

  private LynxHostScriptRuntime() {}

  public interface TransportDelegate {
    /** Binds the native transport on Android UI, before the provider is committed. */
    void onTransportReady(long transport);
  }

  /** Installs the runtime and makes its transport discoverable to optional services. */
  public static boolean install() {
    return install(null);
  }

  /** Installs on Android UI and lets the host bind its optional transport. */
  public static boolean install(@Nullable TransportDelegate delegate) {
    UIThreadUtils.assertOnUiThread();
    System.loadLibrary("lynx_hsr");
    long transport = nativeInstall(false);
    if (transport == 0) {
      return false;
    }
    if (delegate != null) {
      delegate.onTransportReady(transport);
    }
    if (nativeInstall(true) == 0) {
      return false;
    }
    LynxHostScriptResourceHooks.setDelegate(HostScriptResourceHooks.INSTANCE);
    LynxHostScriptViewHooks.setDelegate(HostScriptViewHooks.INSTANCE);
    LynxServiceCenter.inst().registerService(new ILynxHostScriptTransportService() {
      @Override
      public Class<ILynxHostScriptTransportService> getServiceClass() {
        return ILynxHostScriptTransportService.class;
      }

      @Override
      public void onInitialize(Context context) {}

      @Override
      public long getHostScriptTransport() {
        return transport;
      }
    });
    sInstalled = true;
    return true;
  }

  static boolean isInstalled() {
    return sInstalled;
  }

  private static native long nativeInstall(boolean commit);
}

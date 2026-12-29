// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.fluency;

import static com.lynx.tasm.LynxEnvKey.ENABLE_FLUENCY_TRACE;

import androidx.annotation.RestrictTo;
import androidx.annotation.WorkerThread;
import com.lynx.tasm.LynxEnv;
import java.util.concurrent.atomic.AtomicBoolean;

public class FluencySample {
  private static final AtomicBoolean sCheckUpdate = new AtomicBoolean(true);
  private static boolean sEnable = false;
  private static volatile boolean sForceEnable = false;
  private static volatile boolean sPageSamplingEnabled;

  /**
   * Installs a verified, UTF-8 encoded sampling policy after native SDK initialization. The host
   * owns download, verification, channel isolation and persistence. Invalid or non-increasing
   * versions leave the previous policy intact.
   * @return whether the policy was installed
   */
  @WorkerThread
  public static boolean installPageSamplingConfig(byte[] config) {
    return config != null && LynxEnv.inst().isNativeLibraryLoaded()
        && nativeInstallPageSamplingConfig(config);
  }

  /**
   * Enables page-level overrides for new loads. Disabled by default. This does not change
   * the original settings-based fluency gate when there is no applicable override.
   */
  public static void setPageSamplingEnabled(boolean enabled) {
    sPageSamplingEnabled = enabled;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static PageSampling beginPageSampling(String pageId) {
    if (!sPageSamplingEnabled || pageId == null || pageId.isEmpty()
        || !LynxEnv.inst().isNativeLibraryLoaded()) {
      return null;
    }
    return new PageSampling(pageId);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static final class PageSampling {
    private final String mPageId;
    private boolean mCanSample;
    private boolean mConfigDecoded;
    private boolean mDecided;
    private Decision mDecision;

    private PageSampling(String pageId) {
      mPageId = pageId;
    }

    public synchronized void onPageConfigDecoded(double probability) {
      if (!mConfigDecoded) {
        mCanSample = probability == FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY;
        mConfigDecoded = true;
      }
    }

    synchronized Decision decide() {
      if (!mDecided) {
        mDecided = true;
        if (mCanSample) {
          double[] result = nativeSamplePage(mPageId);
          if (result != null) {
            mDecision = new Decision((long) result[0], result[1], result[2] != 0);
          }
        }
      }
      return mDecision;
    }
  }

  static final class Decision {
    final long configVersion;
    final double sampleRate;
    final boolean collect;

    Decision(long configVersion, double sampleRate, boolean collect) {
      this.configVersion = configVersion;
      this.sampleRate = sampleRate;
      this.collect = collect;
    }
  }

  public static boolean isEnable() {
    if (sForceEnable) {
      return true;
    }

    if (sCheckUpdate.compareAndSet(true, false)) {
      sEnable = LynxEnv.getBooleanFromExternalEnv(ENABLE_FLUENCY_TRACE, false);
    }
    return sEnable;
  }

  static boolean isForceEnabled() {
    return sForceEnable;
  }

  public static void setEnable(boolean enable) {
    sForceEnable = enable;
    nativeSetFluencySample(enable);
  }

  public static void needCheckUpdate() {
    sCheckUpdate.set(true);
    nativeNeedCheckFluencyEnable();
  }

  private static native void nativeSetFluencySample(boolean enable);
  private static native void nativeNeedCheckFluencyEnable();
  private static native boolean nativeInstallPageSamplingConfig(byte[] config);
  private static native double[] nativeSamplePage(String pageId);
}

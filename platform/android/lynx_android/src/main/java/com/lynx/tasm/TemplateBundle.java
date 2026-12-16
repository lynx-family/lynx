// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm;

import android.text.TextUtils;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import com.lynx.devtoolwrapper.LynxDevToolPool;
import com.lynx.jsbridge.LynxBytecodeCallback;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.CalledByNativeUnchecked;
import com.lynx.tasm.base.CleanupReference;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.common.LepusBuffer;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.service.security.ILynxSecurityService;
import com.lynx.tasm.service.security.ILynxSecurityTarget;
import com.lynx.tasm.service.security.SecurityResult;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;

/**
 * @apidoc
 * @brief `TemplateBundle` is the output product of the PreDecode capability
 * provided by the Lynx SDK. Client developers can parse the Lynx App Bundle product
 * in advance to obtain the `TemplateBundle` object and consume the App Bundle product.
 */
public final class TemplateBundle implements ILynxSecurityTarget {
  public static final String TAG = "TemplateBundle";

  private String url;
  private Map<String, Object> extraInfo;
  private String errorMsg = null;
  private int templateSize;
  private boolean initialized = false;

  private PageConfig pageConfig;
  private OnReleaseCallback onReleaseCallback;

  private final CleanupTask mCleanupTask;
  private final CleanupReference mCleanupReference;

  interface OnReleaseCallback {
    void onRelease();
  }

  private static final class CleanupTask implements Runnable {
    private long mNativePtr;
    private LynxDevToolPool mDevToolPool;

    private synchronized long getNativePtr() {
      return mNativePtr;
    }

    private synchronized void setNativePtr(long nativePtr) {
      mNativePtr = nativePtr;
    }

    private synchronized void setDevToolPool(LynxDevToolPool devToolPool) {
      mDevToolPool = devToolPool;
    }

    @Override
    public synchronized void run() {
      try {
        if (mDevToolPool != null) {
          mDevToolPool.destroy();
          mDevToolPool = null;
        }
      } finally {
        if (checkIfEnvPrepared() && mNativePtr != 0) {
          nativeReleaseBundle(mNativePtr);
          mNativePtr = 0;
        }
      }
    }
  }

  public TemplateBundle() {
    pageConfig = new PageConfig(null);
    mCleanupTask = new CleanupTask();
    mCleanupReference = new CleanupReference(this, mCleanupTask, false);
  }

  private synchronized boolean initialize(
      long ptr, int templateSize, String url, String errMsg, ReadableMap pageConfigMap) {
    if (initialized) {
      return false;
    }
    mCleanupTask.setNativePtr(ptr);
    this.templateSize = templateSize;
    this.url = url;
    errorMsg = errMsg;
    pageConfig = new PageConfig(pageConfigMap);
    initialized = true;
    return true;
  }

  @Override
  public boolean equals(Object o) {
    return this == o;
  }

  @Override
  public int hashCode() {
    return System.identityHashCode(this);
  }

  private static SecurityResult verifyTasm(
      ILynxSecurityTarget target, byte[] template, ByteBuffer buffer, String url) {
    ILynxSecurityService securityService =
        LynxServiceCenter.inst().getService(ILynxSecurityService.class);
    if (securityService != null) {
      // Do Security Check;
      return securityService.verifyTASM(
          target, template, buffer, url, ILynxSecurityService.LynxTasmType.TYPE_TEMPLATE);
    }
    return SecurityResult.onSuccess();
  }

  @CalledByNativeUnchecked
  private static void setParseError(Object[] options, byte[] error) {
    options[0] = new String(error, StandardCharsets.UTF_8);
  }

  /**
   * @apidoc
   * @brief Synchronously parses a template from a reusable immutable resource snapshot.
   * @param handle The template source. Loading does not invalidate the handle.
   * @return The parsed bundle, or null when handle is null. Read, verification and decode failures
   *     return an invalid bundle with an error message.
   */
  public static TemplateBundle fromResourceHandle(@Nullable LynxResourceHandle handle) {
    return fromResourceHandle(handle, null);
  }

  /**
   * @apidoc
   * @brief Synchronously parses a resource snapshot with the supplied bundle options.
   * @param handle The reusable template source.
   * @param option Bundle options. The URL defaults to the handle's file path.
   * @return The parsed bundle, null for a null handle, or an invalid bundle on failure.
   */
  public static TemplateBundle fromResourceHandle(
      @Nullable LynxResourceHandle handle, @Nullable TemplateBundleOption option) {
    if (handle == null) {
      return null;
    }
    TemplateBundle result = new TemplateBundle();
    String url = option != null && option.getUrl() != null ? option.getUrl() : handle.getFilePath();
    if (!checkIfEnvPrepared()) {
      result.initialize(0, 0, url, "Lynx Env is not prepared", null);
      return result;
    }
    TraceEvent.beginSection(TraceEventDef.TEMPLATE_BUNDLE_FROM_TEMPLATE);
    LynxDevToolPool devToolPool = null;
    try {
      if (LynxEnv.inst().isLynxDebugEnabled()) {
        devToolPool = new LynxDevToolPool(url, option != null && option.getDebuggable());
      }
      // Error message, PageConfig and size all describe the same acquired snapshot.
      int[] size = new int[1];
      Object[] options = new Object[] {null, null, size};
      // Capture the selected service once. A previously loaded native library must not override
      // a subsequently selected custom service.
      ILynxSecurityService service =
          LynxServiceCenter.inst().getService(ILynxSecurityService.class);
      // With no Java service, the native parser independently consults the typed registry.
      boolean nativeVerification = service != null && service.initializeNativeVerification();
      long ptr = nativeParseTemplateFromResourceHandle(handle, url, options,
          option != null && option.getSkipCSS(),
          devToolPool != null ? devToolPool.getNativePtr() : 0, result, service, nativeVerification,
          url.getBytes(StandardCharsets.UTF_8));
      result.initialize(ptr, size[0], url, (String) options[0], (ReadableMap) options[1]);
      if (result.isValid()) {
        result.mCleanupTask.setDevToolPool(devToolPool);
        devToolPool = null;
      }
      result.initWithOption(option);
      return result;
    } finally {
      if (devToolPool != null) {
        devToolPool.destroy();
      }
      TraceEvent.endSection(TraceEventDef.TEMPLATE_BUNDLE_FROM_TEMPLATE);
    }
  }

  private static TemplateBundle internalBuildTemplate(TemplateBundle bundle, byte[] template,
      ByteBuffer buffer, String url, @Nullable TemplateBundleOption option) {
    TemplateBundle result = bundle == null ? new TemplateBundle() : bundle;
    int length;
    if (template != null || buffer != null) {
      length = buffer != null ? buffer.limit() : template.length;
      TraceEvent.beginSection(TraceEventDef.TEMPLATE_BUNDLE_FROM_TEMPLATE);
      LynxDevToolPool devToolPool = null;
      try {
        if (checkIfEnvPrepared()) {
          SecurityResult securityResult = verifyTasm(result, template, buffer, url);
          if (!securityResult.isVerified()) {
            result.initialize(0, length, url,
                "template verify failed, error message: " + securityResult.getErrorMsg(), null);
            return result;
          }
          boolean debuggable = option != null && option.getDebuggable();
          boolean skipCSS = option != null && option.getSkipCSS();
          if (LynxEnv.inst().isLynxDebugEnabled()) {
            devToolPool = new LynxDevToolPool(url, debuggable);
          }
          // 0: string, error message
          // 1: ReadableMap, pageConfig
          Object[] options = new Object[2];
          long ptr = 0;
          long devToolPoolPtr = devToolPool != null ? devToolPool.getNativePtr() : 0;
          if (buffer != null) {
            ptr = nativeParseTemplateFromByteBuffer(buffer, url, options, skipCSS, devToolPoolPtr);
          } else {
            ptr = nativeParseTemplateFromByteArray(template, url, options, skipCSS, devToolPoolPtr);
          }
          result.initialize(ptr, length, url, (String) options[0], (ReadableMap) options[1]);
          if (result.isValid()) {
            result.mCleanupTask.setDevToolPool(devToolPool);
            devToolPool = null;
          }
        } else {
          result.initialize(0, length, url, "Lynx Env is not prepared", null);
        }
      } finally {
        if (devToolPool != null) {
          devToolPool.destroy();
        }
        TraceEvent.endSection(TraceEventDef.TEMPLATE_BUNDLE_FROM_TEMPLATE);
      }
    }
    return result;
  }

  /**
   * @apidoc
   * @brief Input Lynx Bundle binary content and return the parsed `TemplateBundle` object.
   * @param template Template binary content.
   * @return The `TemplateBundle` object.
   * @note When the input `template` is `null`, this method returns `null` directly.
   * @note When the input `template` is not a correct `Lynx` template data,
   * an invalid `TemplateBundle` is returned.
   */
  public static TemplateBundle fromTemplate(byte[] template) {
    return fromTemplate(template, null);
  }

  /**
   * @apidoc
   * @brief Input ByteBuffer that represents Lynx Bundle content and return the parsed
   * `TemplateBundle` object.
   * @param buffer ByteBuffer that represents Lynx Bundle content
   * @return The `TemplateBundle` object.
   * @note When the input `buffer` is `null`, this method returns `null` directly.
   * @note When the input `buffer` is not `DirectByteBuffer`, returns an invalid TemplateBundle.
   * @note When the input `template` is not a correct `Lynx` template data,
   * an invalid `TemplateBundle` is returned.
   */
  public static TemplateBundle fromTemplate(ByteBuffer buffer, TemplateBundleOption option) {
    String url = option != null ? option.getUrl() : null;
    if (buffer == null) {
      return null;
    }

    if (!buffer.isDirect()) {
      LLog.i(TAG, "TemplateBundle only supports DirectByteBuffer.");
      TemplateBundle result = new TemplateBundle();
      result.initialize(
          0, buffer.limit(), url, "TemplateBundle only supports DirectByteBuffer.", null);
      return result;
    }
    TemplateBundle result = internalBuildTemplate(new TemplateBundle(), null, buffer, url, option);
    result.initWithOption(option);
    return result;
  }

  public static TemplateBundle fromTemplate(byte[] template, TemplateBundleOption option) {
    if (template == null) {
      return null;
    }
    String url = option != null ? option.getUrl() : null;
    TemplateBundle result =
        internalBuildTemplate(new TemplateBundle(), template, null, url, option);
    result.initWithOption(option);
    return result;
  }

  public boolean initWithTemplate(ByteBuffer buffer, TemplateBundleOption option) {
    String url = option != null ? option.getUrl() : null;
    if (buffer == null || isInitialized()) {
      return false;
    }

    if (!buffer.isDirect()) {
      LLog.i(TAG, "TemplateBundle only supports DirectByteBuffer.");
      return initialize(
          0, buffer.limit(), url, "TemplateBundle only supports DirectByteBuffer.", null);
    }
    internalBuildTemplate(this, null, buffer, url, option);
    initWithOption(option);
    return true;
  }

  public boolean initWithTemplate(ByteBuffer buffer) {
    return initWithTemplate(buffer, null);
  }

  public boolean initWithTemplate(byte[] template, TemplateBundleOption option) {
    if (template == null || isInitialized()) {
      return false;
    }
    String url = option != null ? option.getUrl() : null;
    internalBuildTemplate(this, template, null, url, option);
    initWithOption(option);
    return true;
  }

  public boolean initWithTemplate(byte[] template) {
    return initWithTemplate(template, null);
  }

  @CalledByNative
  private static TemplateBundle fromNative(long nativePtr, ReadableMap pageConfigMap) {
    // TODO(nihao.royal) add template size & template url for recycled TemplateBundle.
    String errMsg = nativePtr == 0 ? "native TemplateBundle doesn't exist" : null;
    TemplateBundle result = new TemplateBundle();
    result.initialize(nativePtr, 0, null, errMsg, pageConfigMap);
    return result;
  }

  private void initWithOption(TemplateBundleOption option) {
    if (!isValid()) {
      return;
    }
    nativeInitWithOption(getNativePtr(), option != null ? option.getContextPoolSize() : 0,
        option != null && option.getEnableContextAutoRefill());
  }

  /**
   * @apidoc
   * @brief Read the content of the `extraInfo` field configured in the `pageConfig` of the
   * front-end template.
   *
   * @return When the front-end does not configure `extraInfo` or is called on an empty
   *     `TemplateBundle` object,
   * it returns `null`, else it returns the `extraInfo` field.
   */
  public Map<String, Object> getExtraInfo() {
    if (extraInfo == null) {
      if (checkIfEnvPrepared() && isValid()) {
        extraInfo = new HashMap<>();
        Object data = nativeGetExtraInfo(getNativePtr());
        if (data instanceof Map) {
          extraInfo.putAll((Map<String, Object>) data);
        }
      }
    }
    return extraInfo;
  }

  /**
   * @apidoc
   * @brief Whether the TemplateBundle contains a Valid ElementBundle.
   * @returns True if valid, else false.
   */
  public boolean isElementBundleValid() {
    boolean valid = false;
    if (checkIfEnvPrepared() && isValid()) {
      valid = nativeGetContainsElementTree(getNativePtr());
    }
    return valid;
  }

  /**
   * @apidoc
   * @brief Returns the custom section associated with the specified key.
   * @param key The key of the custom section.
   * @return The raw bytes of the custom section, or {@code null} when the bundle is invalid, the
   *     key does not exist, or the custom section has an unsupported type.
   */
  @Nullable
  public byte[] getCustomSection(@NonNull String key) {
    if (!checkIfEnvPrepared() || !isValid() || TextUtils.isEmpty(key)) {
      return null;
    }
    return nativeGetCustomSection(getNativePtr(), key);
  }

  /**
   * Get the size of current template.
   * @apidoc
   * @returns Template size.
   */
  public int getTemplateSize() {
    return this.templateSize;
  }

  /**
   *
   * @return Native ptr of TemplateBundle
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public long getNativePtr() {
    return mCleanupTask.getNativePtr();
  }

  /**
   * @apidoc
   * @brief Release the `Native` memory held by the current `TemplateBundle` object.
   * After executing the `release` method, the `TemplateBundle` will become the `inValid` state.
   */
  public synchronized void release() {
    boolean shouldReleaseNative = checkIfEnvPrepared() && getNativePtr() != 0;
    if (shouldReleaseNative && onReleaseCallback != null) {
      onReleaseCallback.onRelease();
      onReleaseCallback = null;
    }
    // Keep release() synchronous on every calling thread. CleanupReference.cleanupNow() ignores
    // UI-thread calls for worker-thread cleanup tasks, so run this idempotent task directly here.
    mCleanupTask.run();
  }

  /**
   * @apidoc
   * @brief Determines whether the current `TemplateBundle` object is valid.
   * @return `true` if the current `TemplateBundle` object is valid, else `false`.
   */
  public boolean isValid() {
    return getNativePtr() != 0;
  }

  public boolean isInitialized() {
    return initialized;
  }

  private static boolean checkIfEnvPrepared() {
    return LynxEnv.inst().isNativeLibraryLoaded();
  }

  @CalledByNative
  private static Object decodeByteBuffer(ByteBuffer buffer) {
    if (buffer != null) {
      return LepusBuffer.INSTANCE.decodeMessage(buffer);
    }
    return null;
  }

  /**
   * @apidoc
   * Post a task to generate bytecode for a given template bundle.
   * The task will be executed in a background thread.
   * @param bytecodeSourceUrl The source url of the template.
   * @param useV8 Whether to generate bytecode for V8 engine instead of QuickJS.
   * @param callback When generate finished, this will response the result.
   */
  public void postJsCacheGenerationTask(
      String bytecodeSourceUrl, boolean useV8, @Nullable LynxBytecodeCallback callback) {
    if (!isValid() || TextUtils.isEmpty(bytecodeSourceUrl)) {
      return;
    }
    nativePostJsCacheGenerationTask(getNativePtr(), bytecodeSourceUrl, useV8, callback);
  }

  /**
   * @apidoc
   * @brief Start a sub-thread task to generate the `js code cache` of the current template.
   * @param bytecodeSourceUrl The `url` of the current template.
   * @param useV8 Whether to generate `V8 Code Cache`, otherwise generate `QuickJS Code Cache`.
   */
  public void postJsCacheGenerationTask(String bytecodeSourceUrl, boolean useV8) {
    postJsCacheGenerationTask(bytecodeSourceUrl, useV8, null);
  }

  /**
   * @apidoc
   * @brief Asynchronously loads LepusNG bytecode into every MTSRuntime pre-created for this
   *     TemplateBundle.
   * @param url Source URL associated with the bytecode.
   * @param bytecode LepusNG bytecode to load.
   * @param callback Invoked on the preload worker after all pre-created runtimes load successfully.
   *     It is not invoked when validation or loading fails.
   * @note Context auto-refill must be disabled through TemplateBundleOption before calling this
   *     method. All required contexts must be constructed first; do not call constructContext after
   *     preload is accepted.
   * @return Whether the preload task was accepted. Returns false when context auto-refill is
   *     enabled.
   */
  public boolean preload(String url, byte[] bytecode, @Nullable PlatformCallBack callback) {
    if (!isValid() || TextUtils.isEmpty(url) || bytecode == null || bytecode.length == 0) {
      return false;
    }
    return nativePreload(getNativePtr(), url, bytecode, callback);
  }

  /**
   * @apidoc
   * @brief When `TemplateBundle` is an invalid object, use this method to
   * obtain the exception information that occurred during template parsing
   * @return The exception information.
   */
  public String getErrorMessage() {
    return errorMsg;
  }

  /**
   * Return the sourceUrl of passing template.
   * @return sourceUrl
   */
  public String getUrl() {
    return url;
  }

  /**
   * Deprecated now, please use TemplateBundleOption
   */
  @Deprecated
  public boolean constructContext(int count) {
    return checkIfEnvPrepared() && isValid() && nativeConstructContext(getNativePtr(), count);
  }

  /**
   * Get PageConfig from TemplateBundle
   * @return PageConfig
   */
  @RestrictTo({RestrictTo.Scope.LIBRARY})
  public PageConfig getPageConfig() {
    return pageConfig;
  }

  /**
   * Deprecated now, please use TemplateBundleOption
   */
  @Deprecated
  public boolean constructContext() {
    return constructContext(1);
  }

  void setOnReleaseCallback(OnReleaseCallback callback) {
    onReleaseCallback = callback;
  }
  private static native void nativePostJsCacheGenerationTask(
      long bundle, String bytecodeSourceUrl, boolean useV8, LynxBytecodeCallback callback);
  private static native boolean nativePreload(
      long bundle, String url, byte[] bytecode, PlatformCallBack callback);

  private static native long nativeParseTemplateFromResourceHandle(LynxResourceHandle handle,
      String url, Object[] options, boolean skipCSS, long devToolPool, ILynxSecurityTarget target,
      ILynxSecurityService service, boolean nativeVerification, byte[] urlBytes);
  private static native long nativeParseTemplateFromByteArray(
      byte[] temp, String url, Object[] options, boolean skipCSS, long devToolPoolPtr);
  private static native long nativeParseTemplateFromByteBuffer(
      ByteBuffer bytes, String url, Object[] options, boolean skipCSS, long devToolPoolPtr);
  private static native void nativeReleaseBundle(long ptr);
  private static native Object nativeGetExtraInfo(long ptr);
  private static native boolean nativeGetContainsElementTree(long ptr);
  private static native byte[] nativeGetCustomSection(long ptr, String key);

  private static native boolean nativeConstructContext(long ptr, int count);

  private static native void nativeInitWithOption(
      long ptr, int contextPoolSize, boolean enableContextAutoRefill);
}

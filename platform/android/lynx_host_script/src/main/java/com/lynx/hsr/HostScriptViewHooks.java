// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.hsr;

import android.content.Context;
import android.util.DisplayMetrics;
import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.VisibleForTesting;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.LynxBackgroundRuntimeOptions;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxError;
import com.lynx.tasm.LynxHostScriptViewHooks;
import com.lynx.tasm.LynxLoadMeta;
import com.lynx.tasm.LynxLoadMode;
import com.lynx.tasm.LynxLoadOption;
import com.lynx.tasm.LynxUpdateMeta;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.LynxViewClient;
import com.lynx.tasm.TemplateData;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.utils.DisplayMetricsHolder;
import com.lynx.tasm.utils.UIThreadUtils;
import java.io.File;
import java.io.IOException;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Iterator;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Debug-engine View registration, Host Script View commands and UI-domain interception entries.
 */
@Keep
final class HostScriptViewHooks implements LynxHostScriptViewHooks.Delegate {
  static final HostScriptViewHooks INSTANCE = new HostScriptViewHooks();
  private static final String TAG = "HostScriptViewHooks";
  private static final long UNAVAILABLE_ID = -1L;
  // Where a load reads its template from; native code names them in events.
  private static final int SOURCE_URL = 0;
  private static final int SOURCE_BYTES = 1;
  private static final int SOURCE_BUFFER = 2;
  private static final int SOURCE_BUNDLE = 3;
  // Matches lynx::shell::InterceptKind values checked in host_script_view_hooks_android.cc.
  private static final int KIND_LOAD_TEMPLATE = 1;
  private static final int KIND_UPDATE_META_DATA = 2;
  private static final int KIND_CREATE = 6;
  // Shared View command, property and JSON payload keys.
  private static final String CMD_LOAD_TEMPLATE = "loadTemplate";
  private static final String CMD_LOAD_SSR = "loadSSR";
  private static final String CMD_HYDRATE_SSR = "hydrateSSR";
  private static final String CMD_UPDATE_META_DATA = "updateMetaData";
  private static final String CMD_RELOAD_TEMPLATE = "reloadTemplate";
  private static final String CMD_SEND_GLOBAL_EVENT = "sendGlobalEvent";
  private static final String CMD_UPDATE_VIEWPORT = "updateViewport";
  private static final String KEY_URL = "url";
  private static final String KEY_INITIAL_DATA = "initialData";
  private static final String KEY_GLOBAL_PROPS = "globalProps";
  private static final String KEY_UPDATE_DATA = "updateData";
  private static final String KEY_WIDTH = "width";
  private static final String KEY_HEIGHT = "height";
  private static final String PROP_DEBUG_ROUTER_SESSION_ID = "debugRouterSessionId";
  private static volatile boolean sEnabled;
  // Set once by the debug engine; Release engines never register Views.
  private static volatile boolean sRegistryAvailable;
  // The View whose Host Script command is running, until its first load or update consumes it.
  private static long sScriptCommandView = UNAVAILABLE_ID;

  private static final class SessionIdMethodCache {
    final Class<?> ownerClass;
    @Nullable final Method method;

    SessionIdMethodCache(Class<?> ownerClass, @Nullable Method method) {
      this.ownerClass = ownerClass;
      this.method = method;
    }
  }

  private static volatile SessionIdMethodCache sSessionIdMethod;

  private HostScriptViewHooks() {}

  @CalledByNative
  private static String getHostScriptResourceRoot() {
    Context context = LynxEnv.inst().getAppContext();
    if (context == null) {
      return "";
    }
    try {
      File parent = context.getExternalFilesDir(null);
      if (parent == null) {
        return "";
      }
      File root = new File(parent, "hsr");
      if (!root.isDirectory() && !root.mkdirs()) {
        return "";
      }
      return root.getCanonicalPath();
    } catch (IOException | SecurityException error) {
      return "";
    }
  }

  @CalledByNative
  private static void setEnabled(boolean enabled) {
    UIThreadUtils.assertOnUiThread();
    sEnabled = enabled;
  }

  @CalledByNative
  private static void setRegistryAvailable() {
    sRegistryAvailable = true;
  }

  @Override
  public boolean isEnabled() {
    return sEnabled;
  }

  @Override
  public void registerView(@NonNull LynxView view, long viewId) {
    register(view, viewId);
  }

  @Override
  public void unregisterView(long viewId) {
    unregister(viewId);
  }

  @Override
  public void clearViewUrl(long viewId) {
    if (sRegistryAvailable) {
      nativeClearViewUrl(viewId);
    }
  }

  @Nullable
  @Override
  public LynxViewBuilder beforeCreate(
      @Nullable Context context, @Nullable LynxViewBuilder builder) {
    return dispatchBeforeCreate(context, builder);
  }

  @NonNull
  @Override
  public LynxLoadMeta beforeLoadTemplate(long viewId, @NonNull LynxLoadMeta meta) {
    return dispatchBeforeLoadTemplate(viewId, meta);
  }

  @NonNull
  @Override
  public LynxUpdateMeta beforeUpdateMetaData(long viewId, @NonNull LynxUpdateMeta meta) {
    return dispatchBeforeUpdateMetaData(viewId, meta);
  }

  @Nullable
  @Override
  public TemplateData beforeUpdateGlobalProps(long viewId, @Nullable TemplateData props) {
    return dispatchBeforeUpdateGlobalProps(viewId, props);
  }

  @Override
  public long beforeUpdateViewport(long viewId, int widthMeasureSpec, int heightMeasureSpec) {
    return dispatchBeforeUpdateViewport(viewId, widthMeasureSpec, heightMeasureSpec);
  }

  /**
   * Registers an initialized View as operable by Host Script, whether or not DevTool is enabled
   * yet. It stays registered until destroyed and is never retained by the registry.
   */
  static void register(LynxView view, final long viewId) {
    if (!sRegistryAvailable || viewId == UNAVAILABLE_ID) {
      return;
    }
    view.addLynxViewClient(new LynxViewClient() {
      @Override
      public void onLoadSuccess() {
        nativeNotifyView(viewId, "loadSuccess", 0, null);
      }

      @Override
      public void onFirstScreen() {
        nativeNotifyView(viewId, "firstScreen", 0, null);
      }

      @Override
      public void onPageUpdate() {
        nativeNotifyView(viewId, "pageUpdate", 0, null);
      }

      @Override
      public void onDataUpdated() {
        nativeNotifyView(viewId, "dataUpdated", 0, null);
      }

      @Override
      public void onUpdateDataWithoutChange() {
        nativeNotifyView(viewId, "dataUpdated", 0, null);
      }

      @Override
      public void onReceivedError(LynxError error) {
        if (error != null) {
          nativeNotifyView(viewId, "error", error.getErrorCode(), error.getSummaryMessage());
        }
      }
    });
    String url = view.getTemplateUrl();
    nativeRegisterView(viewId, view, url == null ? "" : url);
  }

  // Engine replacement also calls LynxViewClient.onDestroy; only the platform View owns this entry.
  static void unregister(long viewId) {
    if (!sRegistryAvailable || viewId == UNAVAILABLE_ID) {
      return;
    }
    nativeUnregisterView(viewId);
  }

  /**
   * Runs one Host Script command synchronously on the UI thread. When {@code marksOrigin} is set,
   * the first load or update of the same View inside the command reports origin "host-script";
   * nested host operations, including those on other Views, keep origin "host".
   */
  @VisibleForTesting
  static void runScriptCommand(long viewId, boolean marksOrigin, Runnable command) {
    long previous = sScriptCommandView;
    sScriptCommandView = marksOrigin ? viewId : UNAVAILABLE_ID;
    try {
      command.run();
    } catch (Throwable throwable) {
      nativeNotifyView(viewId, "error", -1, throwable.toString());
    } finally {
      sScriptCommandView = previous;
    }
  }

  @VisibleForTesting
  static boolean consumeScriptOrigin(long viewId) {
    if (viewId == UNAVAILABLE_ID || sScriptCommandView != viewId) {
      return false;
    }
    sScriptCommandView = UNAVAILABLE_ID;
    return true;
  }

  /** Records the URL a load commits, after any interceptor patch. */
  private static void commitUrl(long viewId, @Nullable String url) {
    if (sRegistryAvailable && viewId != UNAVAILABLE_ID) {
      nativeUpdateUrl(viewId, url == null ? "" : url);
    }
  }

  /**
   * Dispatches view.loadTemplate before the template is fetched. SSR loads are not covered.
   */
  static LynxLoadMeta dispatchBeforeLoadTemplate(long viewId, LynxLoadMeta meta) {
    // Consume the command origin even when this load is not intercepted.
    boolean fromScript = consumeScriptOrigin(viewId);
    if (!sEnabled || meta.getLoadMode() == LynxLoadMode.RENDER_SSR
        || meta.getLoadMode() == LynxLoadMode.HYDRATE_SSR
        || !nativeHasHandler(KIND_LOAD_TEMPLATE)) {
      commitUrl(viewId, meta.getUrl());
      return meta;
    }
    // Mirrors the source precedence of the load itself.
    int source = SOURCE_URL;
    int size = 0;
    if (meta.isBundleValid()) {
      source = SOURCE_BUNDLE;
    } else if (meta.isByteBufferValid()) {
      source = SOURCE_BUFFER;
      size = meta.getByteBuffer().capacity();
    } else if (meta.isBinaryValid()) {
      source = SOURCE_BYTES;
      size = meta.getTemplateBinary().length;
    }
    String url = meta.getUrl() == null ? "" : meta.getUrl();
    Object[] patch =
        nativeDispatchLoadTemplate(viewId, url.getBytes(StandardCharsets.UTF_8), source, size,
            nativePtr(meta.getInitialData()), nativePtr(meta.getGlobalProps()), fromScript);
    LynxLoadMeta resolved = meta;
    if (patch != null) {
      try {
        resolved = applyLoadPatch(meta,
            new JSONObject(new String((byte[]) patch[0], StandardCharsets.UTF_8)),
            (byte[]) patch[1]);
      } catch (JSONException e) {
        LLog.e(TAG, "view.loadTemplate patch was not applied: " + e.getMessage());
      }
    }
    commitUrl(viewId, resolved.getUrl());
    return resolved;
  }

  /** Dispatches view.updateMetaData before platform caches consume the update fragments. */
  static LynxUpdateMeta dispatchBeforeUpdateMetaData(long viewId, LynxUpdateMeta meta) {
    boolean fromScript = consumeScriptOrigin(viewId);
    if (!sEnabled || !nativeHasHandler(KIND_UPDATE_META_DATA)) {
      return meta;
    }
    byte[] patch = nativeDispatchUpdateMetaData(viewId, nativePtr(meta.getUpdatedData()),
        nativePtr(meta.getUpdatedGlobalProps()), fromScript);
    if (patch == null) {
      return meta;
    }
    try {
      return applyUpdatePatch(meta, new JSONObject(new String(patch, StandardCharsets.UTF_8)));
    } catch (JSONException e) {
      LLog.e(TAG, "view.updateMetaData patch was not applied: " + e.getMessage());
      return meta;
    }
  }

  /** Routes a host's direct global props update through view.updateMetaData. */
  @Nullable
  static TemplateData dispatchBeforeUpdateGlobalProps(long viewId, @Nullable TemplateData props) {
    if (!sEnabled || !nativeHasHandler(KIND_UPDATE_META_DATA)) {
      return props;
    }
    return dispatchBeforeUpdateMetaData(
        viewId, new LynxUpdateMeta.Builder().setUpdatedGlobalProps(props).build())
        .getUpdatedGlobalProps();
  }

  /**
   * Dispatches view.create before a View reads its builder. A patch applies to an isolated copy,
   * so the caller's builder, which may build other Views, is never changed.
   */
  @Nullable
  static LynxViewBuilder dispatchBeforeCreate(
      @Nullable Context context, @Nullable LynxViewBuilder builder) {
    if (!sEnabled || builder == null || !nativeHasHandler(KIND_CREATE)) {
      return builder;
    }
    try {
      byte[] patch = nativeDispatchCreate(
          createRequest(context, builder).toString().getBytes(StandardCharsets.UTF_8));
      if (patch == null) {
        return builder;
      }
      LynxViewBuilder copy = copyBuilder(builder);
      applyCreatePatch(copy, new JSONObject(new String(patch, StandardCharsets.UTF_8)));
      return copy;
    } catch (JSONException | ReflectiveOperationException e) {
      LLog.e(TAG, "view.create patch was not applied: " + e);
      return builder;
    }
  }

  private static LynxViewBuilder copyBuilder(LynxViewBuilder source)
      throws ReflectiveOperationException {
    LynxViewBuilder copy = new LynxViewBuilder();
    for (Class<?> type = LynxViewBuilder.class; type != null && type != Object.class;
         type = type.getSuperclass()) {
      for (Field field : type.getDeclaredFields()) {
        if (Modifier.isStatic(field.getModifiers())) {
          continue;
        }
        field.setAccessible(true);
        Object value = field.get(source);
        if (value instanceof LynxBackgroundRuntimeOptions) {
          value = new LynxBackgroundRuntimeOptions((LynxBackgroundRuntimeOptions) value);
        }
        field.set(copy, value);
      }
    }
    Map<String, String> sourceConfig = source.getLynxViewConfig();
    copy.setLynxViewConfig(sourceConfig == null ? new HashMap<>() : new HashMap<>(sourceConfig));
    return copy;
  }

  private static JSONObject createRequest(Context context, LynxViewBuilder builder)
      throws JSONException {
    JSONObject request = new JSONObject();
    request.put("threadStrategy", builder.getThreadStrategy().id());
    request.put("enableJSRuntime", builder.isEnableJSRuntime());
    request.put("enableAirStrictMode", builder.isEnableAirStrictMode());
    request.put("enableMTSModule", builder.isEnableMTSModule());
    if (builder.hasPresetMeasureSpec()) {
      request.put("presetMeasuredSpec",
          size(builder.getPresetWidthMeasureSpec(), builder.getPresetHeightMeasureSpec()));
    }
    if (builder.getScreenWidth() > 0 && builder.getScreenHeight() > 0) {
      request.put("screenSize", size(builder.getScreenWidth(), builder.getScreenHeight()));
    }
    Float density = builder.getDensity();
    if (density != null) {
      request.put("density", density.doubleValue());
    }
    request.put("fontScale", (double) builder.getFontScale());
    request.put("forceDarkAllowed", builder.getForceDarkAllowed());
    Map<String, String> config = builder.getLynxViewConfig();
    if (config != null) {
      request.put("lynxViewConfig", new JSONObject(config));
    }
    DisplayMetrics metrics = DisplayMetricsHolder.getRealScreenDisplayMetrics(context);
    if (metrics != null) {
      request.put("deviceScreenSize", size(metrics.widthPixels, metrics.heightPixels));
    }
    return request;
  }

  // Native code validated every field; absent fields keep the builder's value.
  private static void applyCreatePatch(LynxViewBuilder builder, JSONObject patch)
      throws JSONException {
    if (patch.has("threadStrategy")) {
      int id = patch.getInt("threadStrategy");
      for (ThreadStrategyForRendering strategy : ThreadStrategyForRendering.values()) {
        if (strategy.id() == id) {
          builder.setThreadStrategyForRendering(strategy);
        }
      }
    }
    if (patch.has("enableJSRuntime")) {
      builder.setEnableJSRuntime(patch.getBoolean("enableJSRuntime"));
    }
    if (patch.has("enableAirStrictMode")) {
      builder.setEnableAirStrictMode(patch.getBoolean("enableAirStrictMode"));
    }
    if (patch.has("enableMTSModule")) {
      builder.setEnableMTSModule(patch.getBoolean("enableMTSModule"));
    }
    if (patch.has("forceDarkAllowed")) {
      builder.setForceDarkAllowed(patch.getBoolean("forceDarkAllowed"));
    }
    if (patch.has("presetMeasuredSpec")) {
      JSONObject specs = patch.getJSONObject("presetMeasuredSpec");
      builder.setPresetMeasuredSpec(specs.getInt("width"), specs.getInt("height"));
    }
    if (patch.has("screenSize")) {
      JSONObject screen = patch.getJSONObject("screenSize");
      builder.setScreenSize(screen.getInt("width"), screen.getInt("height"));
    }
    if (patch.has("density")) {
      builder.setDensity((float) patch.getDouble("density"));
    }
    if (patch.has("fontScale")) {
      builder.setFontScale((float) patch.getDouble("fontScale"));
    }
    if (patch.has("lynxViewConfig")) {
      Map<String, String> config = builder.getLynxViewConfig();
      JSONObject values = patch.getJSONObject("lynxViewConfig");
      for (Iterator<String> keys = values.keys(); keys.hasNext();) {
        String key = keys.next();
        config.put(key, values.getString(key));
      }
    }
  }

  /** Returns packed (widthMeasureSpec << 32) | (heightMeasureSpec & 0xffffffffL). */
  static long dispatchBeforeUpdateViewport(
      long viewId, int widthMeasureSpec, int heightMeasureSpec) {
    if (!sEnabled) {
      return ((long) widthMeasureSpec << 32) | (heightMeasureSpec & 0xffffffffL);
    }
    return nativeDispatchUpdateViewport(viewId, widthMeasureSpec, heightMeasureSpec);
  }

  private static JSONObject size(int width, int height) throws JSONException {
    return new JSONObject().put(KEY_WIDTH, width).put(KEY_HEIGHT, height);
  }

  private static LynxUpdateMeta applyUpdatePatch(LynxUpdateMeta meta, JSONObject values)
      throws JSONException {
    TemplateData data = meta.getUpdatedData();
    TemplateData globalProps = meta.getUpdatedGlobalProps();
    return new LynxUpdateMeta.Builder()
        .setUpdatedData(
            values.has(KEY_UPDATE_DATA) ? templateData(values.get(KEY_UPDATE_DATA), data) : data)
        .setUpdatedGlobalProps(values.has(KEY_GLOBAL_PROPS)
                ? templateData(values.get(KEY_GLOBAL_PROPS), globalProps)
                : globalProps)
        .build();
  }

  private static LynxLoadMeta applyLoadPatch(LynxLoadMeta meta, JSONObject patch, byte[] bytes)
      throws JSONException {
    // Decode every replacement before building the patched request. A malformed patch must leave
    // the original request intact, including its template source.
    String url = patch.has(KEY_URL) ? patch.getString(KEY_URL) : meta.getUrl();
    // Native code only reports a source that differs from the original.
    JSONObject source = patch.optJSONObject("source");
    byte[] binaryData = source == null ? meta.getTemplateBinary()
                                       : ("bytes".equals(source.getString("kind")) ? bytes : null);
    TemplateData initialData = patch.has(KEY_INITIAL_DATA)
        ? templateData(patch.get(KEY_INITIAL_DATA), meta.getInitialData())
        : meta.getInitialData();
    TemplateData globalProps = patch.has(KEY_GLOBAL_PROPS)
        ? templateData(patch.get(KEY_GLOBAL_PROPS), meta.getGlobalProps())
        : meta.getGlobalProps();
    LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
    builder.setUrl(url);
    if (source == null) {
      builder.setTemplateBundle(meta.getTemplateBundle());
      builder.setByteBuffer(meta.getByteBuffer());
    }
    builder.setBinaryData(binaryData);
    builder.setInitialData(initialData);
    builder.setGlobalProps(globalProps);
    builder.setLoadMode(meta.getLoadMode());
    for (LynxLoadOption option : meta.getLoadOption()) {
      builder.addLoadOption(option);
    }
    builder.setLynxViewConfig(meta.getLynxViewConfig());
    return builder.build();
  }

  // Keeps the original's processor and read-only state for replaced data.
  @Nullable
  private static TemplateData templateData(Object value, @Nullable TemplateData original) {
    if (value == JSONObject.NULL) {
      return null;
    }
    TemplateData data = TemplateData.fromString(value.toString());
    if (original != null) {
      if (original.processorName() != null) {
        data.markState(original.processorName());
      }
      if (original.isReadOnly()) {
        data.markReadOnly();
      }
    }
    return data;
  }

  private static long nativePtr(@Nullable TemplateData data) {
    if (data == null) {
      return 0;
    }
    data.flush();
    return data.getNativePtr();
  }

  // paramsJsonBytes and binary may be null. Do not put parameter annotations on
  // @CalledByNative methods because jni_generator parses them as Java types.
  @CalledByNative
  private static boolean dispatchCommand(
      LynxView view, long viewId, String op, byte[] paramsJsonBytes, byte[] binary) {
    if (view == null || op == null) {
      return false;
    }
    final JSONObject params;
    try {
      String raw = paramsJsonBytes == null || paramsJsonBytes.length == 0
          ? "{}"
          : new String(paramsJsonBytes, StandardCharsets.UTF_8);
      params = new JSONObject(raw);
    } catch (JSONException e) {
      nativeNotifyView(viewId, "error", -1, e.toString());
      return false;
    }
    switch (op) {
      case CMD_LOAD_TEMPLATE:
        loadTemplate(view, viewId, binary, params.optString(KEY_URL, ""),
            optJsonObjectString(params, KEY_INITIAL_DATA),
            optJsonObjectString(params, KEY_GLOBAL_PROPS), optNonEmptyString(params, "processor"),
            params.optBoolean("readOnly", false));
        return true;
      case CMD_LOAD_SSR:
        loadSSR(view, viewId, binary, params.optString(KEY_URL, ""),
            optJsonObjectString(params, KEY_INITIAL_DATA), false);
        return true;
      case CMD_HYDRATE_SSR:
        loadSSR(view, viewId, binary, params.optString(KEY_URL, ""),
            optJsonObjectString(params, KEY_INITIAL_DATA), true);
        return true;
      case CMD_UPDATE_META_DATA:
        updateMetaData(view, viewId, optJsonObjectString(params, KEY_UPDATE_DATA),
            optJsonObjectString(params, KEY_GLOBAL_PROPS));
        return true;
      case CMD_RELOAD_TEMPLATE:
        reloadTemplate(view, viewId, optJsonObjectString(params, "data"),
            optJsonObjectString(params, KEY_GLOBAL_PROPS));
        return true;
      case CMD_SEND_GLOBAL_EVENT:
        sendGlobalEvent(view, viewId, params.optString("name", ""), params.opt("params"));
        return true;
      case CMD_UPDATE_VIEWPORT:
        updateViewport(view, viewId, params.optInt(KEY_WIDTH, 0), params.optInt(KEY_HEIGHT, 0),
            params.optBoolean("needLayout", true));
        return true;
      default:
        LLog.w(TAG, "Unsupported Host Script View command: " + op);
        return false;
    }
  }

  // May be called from any Host Script context thread; returns a JSON-encoded value or null.
  @Nullable
  @CalledByNative
  private static String queryProperty(LynxView view, String key) {
    if (view == null || key == null) {
      return null;
    }
    if (KEY_URL.equals(key)) {
      String url = view.getTemplateUrl();
      return JSONObject.quote(url == null ? "" : url);
    }
    if (PROP_DEBUG_ROUTER_SESSION_ID.equals(key)) {
      int sessionId = getSessionId(view);
      return sessionId > 0 ? Integer.toString(sessionId) : "null";
    }
    return null;
  }

  // May be called from any Host Script context thread; catch destroy races and missing methods.
  private static int getSessionId(LynxView view) {
    if (view == null) {
      return 0;
    }
    try {
      Object inspector = view.getBaseInspectorController();
      if (inspector == null) {
        return 0;
      }
      Class<?> ownerClass = inspector.getClass();
      SessionIdMethodCache cache = sSessionIdMethod;
      Method method;
      if (cache != null && cache.ownerClass == ownerClass) {
        method = cache.method;
      } else {
        method = findSessionIdMethod(ownerClass);
        sSessionIdMethod = new SessionIdMethodCache(ownerClass, method);
      }
      if (method == null) {
        return 0;
      }
      Object result = method.invoke(inspector);
      return result instanceof Integer ? (Integer) result : 0;
    } catch (ReflectiveOperationException | RuntimeException e) {
      return 0;
    }
  }

  @Nullable
  private static Method findSessionIdMethod(Class<?> ownerClass) {
    try {
      Method method = ownerClass.getMethod("getSessionID");
      method.setAccessible(true);
      return method;
    } catch (NoSuchMethodException | SecurityException e) {
      return null;
    }
  }

  @Nullable
  private static String optJsonObjectString(JSONObject params, String key) {
    if (!params.has(key) || params.isNull(key)) {
      return null;
    }
    Object value = params.opt(key);
    if (value instanceof JSONObject) {
      return value.toString();
    }
    return value instanceof String ? (String) value : null;
  }

  @Nullable
  private static String optNonEmptyString(JSONObject params, String key) {
    if (!params.has(key) || params.isNull(key)) {
      return null;
    }
    Object value = params.opt(key);
    if (!(value instanceof String)) {
      return null;
    }
    String text = (String) value;
    return text.isEmpty() ? null : text;
  }

  // Data, props and processor JSON may be null.
  private static void loadTemplate(LynxView view, long viewId, @Nullable byte[] templateBytes,
      String url, @Nullable String initialDataJson, @Nullable String globalPropsJson,
      @Nullable String processorName, boolean readOnly) {
    runScriptCommand(viewId, true, () -> {
      LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
      builder.setUrl(url);
      if (templateBytes != null && templateBytes.length > 0) {
        builder.setBinaryData(templateBytes);
      }
      TemplateData initialData = createTemplateData(initialDataJson, processorName, readOnly);
      if (initialData != null) {
        builder.setInitialData(initialData);
      }
      TemplateData globalProps = createTemplateData(globalPropsJson, null, false);
      if (globalProps != null) {
        builder.setGlobalProps(globalProps);
      }
      view.loadTemplate(builder.build());
    });
  }

  private static void loadSSR(LynxView view, long viewId, @Nullable byte[] ssrBytes, String url,
      @Nullable String initialDataJson, boolean hydrate) {
    runScriptCommand(viewId, false, () -> {
      TemplateData initialData = createTemplateData(initialDataJson, null, false);
      if (hydrate) {
        view.ssrHydrate(ssrBytes, url, initialData);
      } else {
        view.renderSSR(ssrBytes, url, initialData);
      }
    });
  }

  private static void updateMetaData(
      LynxView view, long viewId, @Nullable String dataJson, @Nullable String globalPropsJson) {
    runScriptCommand(viewId, true, () -> {
      LynxUpdateMeta.Builder builder = new LynxUpdateMeta.Builder();
      if (dataJson != null) {
        builder.setUpdatedData(createTemplateData(dataJson, null, false));
      }
      if (globalPropsJson != null) {
        builder.setUpdatedGlobalProps(createTemplateData(globalPropsJson, null, false));
      }
      view.updateMetaData(builder.build());
    });
  }

  private static void reloadTemplate(
      LynxView view, long viewId, @Nullable String dataJson, @Nullable String globalPropsJson) {
    runScriptCommand(viewId, false, () -> {
      TemplateData data = createTemplateData(dataJson, null, false);
      TemplateData globalProps = createTemplateData(globalPropsJson, null, false);
      view.reloadTemplate(data == null ? TemplateData.empty() : data, globalProps);
    });
  }

  private static void sendGlobalEvent(
      LynxView view, long viewId, String name, @Nullable Object rawParams) {
    runScriptCommand(viewId, false, () -> {
      JavaOnlyArray params;
      try {
        JSONArray array;
        if (rawParams instanceof JSONArray) {
          array = (JSONArray) rawParams;
        } else if (rawParams instanceof String) {
          array = new JSONArray((String) rawParams);
        } else {
          throw new IllegalArgumentException("Event params must be a JSON array");
        }
        params = (JavaOnlyArray) eventParam(array);
      } catch (JSONException e) {
        throw new IllegalArgumentException(e);
      }
      view.sendGlobalEvent(name, params);
    });
  }

  private static void updateViewport(
      LynxView view, long viewId, int widthMeasureSpec, int heightMeasureSpec, boolean needLayout) {
    runScriptCommand(
        viewId, false, () -> view.updateViewport(widthMeasureSpec, heightMeasureSpec, needLayout));
  }

  // Nested containers and JSON null must also use values understood by the bridge.
  @Nullable
  private static Object eventParam(Object value) throws JSONException {
    if (value == JSONObject.NULL) {
      return null;
    }
    if (value instanceof JSONArray) {
      JSONArray array = (JSONArray) value;
      JavaOnlyArray result = new JavaOnlyArray();
      for (int i = 0; i < array.length(); i++) {
        result.add(eventParam(array.get(i)));
      }
      return result;
    }
    if (value instanceof JSONObject) {
      JSONObject object = (JSONObject) value;
      JavaOnlyMap result = new JavaOnlyMap();
      Iterator<String> keys = object.keys();
      while (keys.hasNext()) {
        String key = keys.next();
        result.put(key, eventParam(object.get(key)));
      }
      return result;
    }
    return value;
  }

  @Nullable
  private static TemplateData createTemplateData(
      @Nullable String json, @Nullable String processorName, boolean readOnly) {
    if (json == null || json.isEmpty()) {
      return null;
    }
    TemplateData data = TemplateData.fromString(json);
    if (processorName != null && !processorName.isEmpty()) {
      data.markState(processorName);
    }
    if (readOnly) {
      data.markReadOnly();
    }
    return data;
  }

  private static native void nativeRegisterView(long viewId, LynxView view, String url);
  private static native void nativeUnregisterView(long viewId);
  private static native void nativeClearViewUrl(long viewId);
  private static native void nativeUpdateUrl(long viewId, String url);
  private static native void nativeNotifyView(long viewId, String event, int code, String message);

  @Nullable
  private static native byte[] nativeDispatchUpdateMetaData(
      long viewId, long updateData, long globalProps, boolean fromScript);

  // Returns {patch JSON bytes, replacement template bytes or null}, or null when unchanged.
  @Nullable
  private static native Object[] nativeDispatchLoadTemplate(long viewId, byte[] url, int source,
      int size, long initialData, long globalProps, boolean fromScript);

  private static native boolean nativeHasHandler(int kind);

  @Nullable private static native byte[] nativeDispatchCreate(byte[] request);

  private static native long nativeDispatchUpdateViewport(
      long viewId, int widthMeasureSpec, int heightMeasureSpec);
}

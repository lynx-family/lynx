// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm;

import static com.lynx.tasm.eventreport.LynxEventReporter.INSTANCE_ID_UNKNOWN;
import static com.lynx.tasm.performance.timing.TimingConstants.HOST_PLATFORM_LAYOUT_END;
import static com.lynx.tasm.performance.timing.TimingConstants.HOST_PLATFORM_LAYOUT_START;
import static com.lynx.tasm.performance.timing.TimingConstants.HOST_PLATFORM_MEASURE_END;
import static com.lynx.tasm.performance.timing.TimingConstants.HOST_PLATFORM_MEASURE_START;

import android.content.Context;
import android.graphics.Canvas;
import android.os.Build;
import android.os.Looper;
import android.text.TextUtils;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.WindowManager;
import androidx.annotation.AnyThread;
import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RequiresApi;
import androidx.annotation.RestrictTo;
import androidx.annotation.UiThread;
import com.lynx.devtoolwrapper.LogBoxLogLevel;
import com.lynx.devtoolwrapper.LynxBaseInspectorController;
import com.lynx.devtoolwrapper.LynxBaseInspectorOwner;
import com.lynx.devtoolwrapper.LynxDevtool;
import com.lynx.jsbridge.JSModule;
import com.lynx.jsbridge.LynxModuleFactory;
import com.lynx.jsbridge.RuntimeLifecycleListener;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.LynxConsumer;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.base.trace.TransferTrace;
import com.lynx.tasm.behavior.ILynxUIRenderer;
import com.lynx.tasm.behavior.ImageInterceptor;
import com.lynx.tasm.behavior.KeyboardEvent;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.herotransition.HeroTransitionManager;
import com.lynx.tasm.behavior.ui.IDrawChildHook;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.MeaningfulPaintingArea;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIBody.UIBodyView;
import com.lynx.tasm.behavior.ui.UIGroup;
import com.lynx.tasm.behavior.ui.transfer.UITransfer;
import com.lynx.tasm.core.LynxEngineProxy;
import com.lynx.tasm.core.LynxThreadPool;
import com.lynx.tasm.core.VSyncMonitor;
import com.lynx.tasm.element.LynxElement;
import com.lynx.tasm.element.LynxElementCallback;
import com.lynx.tasm.element.LynxElementOwner;
import com.lynx.tasm.eventreport.LynxEventReporter;
import com.lynx.tasm.featurecount.LynxFeatureCounter;
import com.lynx.tasm.group.ILynxViewGroup;
import com.lynx.tasm.service.security.ILynxSecurityTarget;
import com.lynx.tasm.theme.LynxTheme;
import com.lynx.tasm.transfer.LynxTransferClient;
import com.lynx.tasm.transfer.LynxTransferListener;
import com.lynx.tasm.transfer.LynxTransferManager;
import com.lynx.tasm.transfer.LynxTransferredView;
import com.lynx.tasm.utils.CallStackUtil;
import com.lynx.tasm.utils.DisplayMetricsHolder;
import com.lynx.tasm.utils.UIThreadUtils;
import java.io.File;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;

/**
 * @apidoc
 * @brief Similar to WebView in native developing. Renders bundle within host application’s context.
 */
@Keep
public class LynxView extends UIBodyView implements ILynxSecurityTarget {
  protected LynxTemplateRender mLynxTemplateRender;
  private boolean mCanDispatchTouchEvent;
  private boolean mConsumeSlideEvent = false;
  protected boolean mDispatchTouchEventToDev = true;
  private final static String VIEW_TAG = "lynxview";
  private final static String TAG = "LynxView";
  private boolean mIsAccessibilityDisabled = false;
  private boolean mDisableDrawChildHook = false;
  private volatile KeyboardEvent mKeyboardEvent;
  /**
   * Unique identifier generated when LynxView is added to a LynxViewGroup,
   * assigned by the view group's ID generation mechanism.
   */
  private int mLynxViewId = 0;
  /**
   * Lifecycle state flag indicating whether the onLoad event has been triggered.
   * Set to true after the first dispatchDraw call.
   */
  private boolean mOnLoadFired = false;
  private boolean mIsPrePaintingStage = false;
  private WeakReference<ILynxViewGroup> mLynxViewGroupRef;

  private String mUrl;
  private volatile boolean mHasReportedAccessFromNonUiThread = false;
  private static final Looper sMainLooper = Looper.getMainLooper();

  private int mCurrentWidthMeasureSpec = -1;
  private int mCurrentHeightMeasureSpec = -1;

  private boolean isInPrePainting = false;
  private boolean mDestroyed = false;
  private boolean mReportedCreation = false;
  private final LynxTransferManager mTransferManager = new LynxTransferManager();

  public LynxView(Context context) {
    super(context);
  }

  public LynxView(Context context, AttributeSet attrs) {
    super(context, attrs);
  }

  @Keep
  public LynxView(Context context, LynxViewBuilder builder) {
    super(context);
    initWithLynxViewBuilder(builder);
  }

  public LynxView(Context context, @NonNull ILynxEngine templateRender) {
    super(context);
    mLynxTemplateRender = (LynxTemplateRender) templateRender;
    initialize(context, null);
  }

  public int getLynxViewId() {
    return mLynxViewId;
  }

  /**
   * method to initialize a LynxView with a prepared LynxViewBuilder.
   *
   * @param builder
   */
  public void initWithLynxViewBuilder(LynxViewBuilder builder) {
    builder = LynxHostScriptViewHooks.beforeCreate(getContext(), builder);
    mLynxUIRender = builder.createLynxUIRenderer();
    if (builder.lynxBackgroundRuntime != null) {
      initLynxViewWithRuntime(getContext(), builder);
      return;
    }

    LLog.i(TAG, "new lynxview detail " + this);
    mLynxUIRender.onInitBodyView(
        this, getContext(), builder.getLynxRuntimeOptions().getLynxGroup());
    initialize(getContext(), builder);
    if (builder.lynxViewGroup != null) {
      mLynxViewId = builder.lynxViewGroup.generateNextLynxViewID();
      builder.lynxViewGroup.addLynxView(mLynxViewId, this);
      mLynxViewGroupRef = new WeakReference<>(builder.lynxViewGroup);
    }
  }

  private void initialize(Context context, LynxViewBuilder builder) {
    setFocusableInTouchMode(true);

    // TODO(linxs):to be deleted after 3.2
    if (!LynxEnv.inst().enableFreshRateOpt()) {
      VSyncMonitor.setCurrentWindowManager(
          (WindowManager) context.getSystemService(Context.WINDOW_SERVICE));
    }

    initLynxTemplateRender(context, builder);
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && isAttachedToWindow()) {
      syncAttachedVisibilityForVsync();
    }
    mDisableDrawChildHook = mLynxUIRender.disableBindDrawChildHook();
    if (!mReportedCreation) {
      mReportedCreation = true;
      LynxHostScriptViewHooks.register(this, mLynxTemplateRender);
    }
  }

  private void initLynxViewWithRuntime(Context context, LynxViewBuilder builder) {
    LynxBackgroundRuntime runtime = builder.lynxBackgroundRuntime;
    LLog.w(TAG, "init LynxView with runtime, " + runtime);
    if (!runtime.attachToLynxView()) {
      throw new RuntimeException("Build LynxView using an used LynxBackgroundRuntime: " + runtime);
    }

    LynxModuleFactory manager = runtime.getModuleFactory();
    manager.addModuleParamWrapperIfAbsent(builder.getLynxRuntimeOptions().getWrappers());

    builder.getLynxRuntimeOptions().merge(runtime.getLynxRuntimeOptions());

    initialize(context, builder);
  }

  private void initLynxTemplateRender(Context context, LynxViewBuilder builder) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.attachLynxView(this);
      return;
    }

    // isAccessibilityDisabled() is called when init LynxTemplateRender
    mIsAccessibilityDisabled = mLynxUIRender.isAccessibilityDisabled();
    mLynxTemplateRender = new LynxTemplateRender(context, this, builder);
  }

  public LynxContext getLynxContext() {
    LynxTemplateRender render = mLynxTemplateRender;
    if (render != null) {
      return render.getLynxContext();
    }
    return null;
  }

  /**
   * Experimental API. Creates a component in this view's loaded template and returns a stable
   * native container. Call on the UI thread after {@link LynxViewClient#onLoadSuccess()}.
   * The template must register the component and listen for transfer events on lynx.getNative().
   *
   * <p>The returned container may initially be empty. Rendering errors use this LynxView's existing
   * error callbacks. This method does not load another template or create another runtime.
   *
   * @param componentName the registered component name
   * @param initialProps initial component props
   * @throws IllegalStateException if the template has not finished loading or has been destroyed
   * @throws IllegalArgumentException if the component name is empty
   */
  @UiThread
  @NonNull
  public LynxTransferredView loadTransfer(
      @NonNull String componentName, @NonNull ReadableMap initialProps) {
    return loadTransfer(componentName, initialProps, null);
  }

  /**
   * Creates a managed transfer with optional synchronous UI-thread lifecycle callbacks.
   * onLoadStart is called before this method returns; use the view passed to the callback.
   */
  @UiThread
  @NonNull
  public LynxTransferredView loadTransfer(@NonNull String componentName,
      @NonNull ReadableMap initialProps, @Nullable LynxTransferClient client) {
    UIThreadUtils.assertOnUiThread();
    if (componentName == null || componentName.isEmpty()) {
      throw new IllegalArgumentException("componentName must not be empty.");
    }
    if (mDestroyed || mLynxTemplateRender == null || !mLynxTemplateRender.isTransferReady()) {
      throw new IllegalStateException("loadTransfer requires a loaded template.");
    }
    return mTransferManager.loadTransfer(this, componentName, initialProps, client);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void dispatchTransferEvent(String type, JavaOnlyMap data) {
    if (mDestroyed || mLynxTemplateRender == null || !mLynxTemplateRender.isTransferReady()) {
      LLog.w(TAG, "Ignoring " + type + ": the transfer's template is no longer available.");
      return;
    }
    mLynxTemplateRender.dispatchTransferEvent(type, data);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void releaseTransferredView(String id) {
    mTransferManager.releaseTransferredView(id);
  }

  void clearTransferredViews() {
    mTransferManager.clearTransferredViews();
  }

  /**
   * Experimental API. This API is unstable and may change or be removed without notice.
   *
   * <p>Registers a listener that can take ownership of views created by {@code <transfer-view>}
   * nodes. The listener is also called synchronously for existing transfer views that have not yet
   * been accepted by another listener.
   *
   * @param listener the listener that receives transfer view lifecycle callbacks
   */
  public void registerTransferListener(@NonNull LynxTransferListener listener) {
    mTransferManager.registerTransferListener(listener);
  }

  /**
   * Experimental API. This API is unstable and may change or be removed without notice.
   *
   * <p>Unregisters a transfer listener. The listener will no longer receive dataset or removal
   * callbacks for transfer views that it previously accepted.
   *
   * @param listener the listener to unregister
   */
  public void unregisterTransferListener(@NonNull LynxTransferListener listener) {
    mTransferManager.unregisterTransferListener(listener);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public boolean dispatchTransferCreate(
      @NonNull String id, @NonNull UITransfer owner, @NonNull View view) {
    return mTransferManager.dispatchTransferCreate(id, owner, view);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void dispatchTransferDatasetUpdate(@NonNull View view, @Nullable ReadableMap dataset) {
    mTransferManager.dispatchTransferDatasetUpdate(view, dataset);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void dispatchTransferRemove(@NonNull String id, @NonNull View view) {
    // UI teardown can remove transfers after the template context has been cleared.
    LynxContext context = getLynxContext();
    if (context != null) {
      TransferTrace.begin(TraceEventDef.TRANSFER_REMOVE, context.getInstanceId(), id, -1);
    }
    mTransferManager.dispatchTransferRemove(id, view);
    if (context != null) {
      TransferTrace.end(TraceEventDef.TRANSFER_REMOVE);
    }
  }

  /**
   * Borrows the current C++ LynxShell pointer for the platform-view C API. Use it
   * synchronously from JNI on the UI thread while this view owns its renderer.
   * Returns 0 if the handle is unavailable.
   */
  @UiThread
  public long getLynxShellHandle() {
    return mDestroyed || mLynxTemplateRender == null ? 0
                                                     : mLynxTemplateRender.getLynxShellHandle(this);
  }

  public void reloadAndInit() {
    clearTransferredViews();
    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    if (lynxUIRenderer != null) {
      lynxUIRenderer.onReloadAndInitUIThreadPart();
    }
    removeAllViews();
  }

  @Override
  public Object getTag() {
    return VIEW_TAG;
  }

  @Override
  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public boolean isAccessibilityDisabled() {
    return mIsAccessibilityDisabled;
  }

  public LynxBaseInspectorOwner getBaseInspectorOwner() {
    if (mLynxTemplateRender != null) {
      LynxDevtool devTool = mLynxTemplateRender.getDevTool();
      if (devTool != null) {
        return devTool.getBaseInspectorOwner();
      }
    }
    return null;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public LynxBaseInspectorController getBaseInspectorController() {
    if (mLynxTemplateRender != null) {
      LynxDevtool devTool = mLynxTemplateRender.getDevTool();
      if (devTool != null) {
        return devTool.getBaseInspectorController();
      }
    }
    return null;
  }

  /**
   * @apidoc
   * @brief Supplement key performance data before loading the Lynx page.
   * @param extraTiming Used to supplement key performance data before loading the Lynx page.
   */
  public void setExtraTiming(TimingHandler.ExtraTimingInfo extraTiming) {
    if (extraTiming == null || mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.setExtraTiming(extraTiming);
  }

  /**
   * Set whether to enable long task monitor.
   *
   * @param enabled Whether to enable long task monitor.
   * Pass LynxBooleanOption.Unset to use the default behavior, i.e. the env value
   * of `enable_long_task_timing`(injected via the LynxTrailService).
   * Pass LynxBooleanOption.True to enable long task monitor.
   * Pass LynxBooleanOption.False to disable long task monitor.
   *
   * @note This method is only effective when PageConfig is not configured with
   * kEnableLongTaskTiming.
   */
  public void setLongTaskMonitorEnabled(LynxBooleanOption enabled) {
    mLynxTemplateRender.setLongTaskMonitorEnabled(enabled);
    LynxContext lynxContext = getLynxContext();
    if (lynxContext != null) {
      lynxContext.setLongTaskMonitorEnabled(enabled);
    }
  }

  /**
   * Set whether to enable fluency metics collection.
   *
   * @param enabled Whether to enable fluency metics collection.
   * Pass LynxBooleanOption.Unset to use the default behavior, i.e. the env value
   * of `ENABLE_FLUENCY_TRACE`(injected via the LynxTrailService).
   * Pass LynxBooleanOption.True to enable fluency metrics collection.
   * Pass LynxBooleanOption.False to disable fluency metrics collection.
   *
   * @note This method is only effective when PageConfig is not configured with
   * kEnableLynxScrollFluency.
   */
  public void setFluencyTracerEnabled(LynxBooleanOption enabled) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.setFluencyTracerEnabled(enabled);
    }
  }

  /**
   * Put parameters for reporting events, overriding old values if the parameters already exist.
   * @param params common parameters for report events, these values will be merged with params of
   *     EventReporter.onEvent.
   */
  public void putParamsForReportingEvents(final Map<String, Object> params) {
    if (params == null || mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.putExtraParamsForReportingEvents(params);
  }

  @RestrictTo({RestrictTo.Scope.LIBRARY_GROUP})
  @AnyThread
  @LynxTemplateRender.RenderPhaseName
  public String getRenderPhase() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.getRenderPhase();
    }
    return null;
  }

  public HashMap<String, Object> getAllTimingInfo() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.getAllTimingInfo();
    }
    return null;
  }

  /**
   * Please use {@link LynxView#setExtraTiming(TimingHandler.ExtraTimingInfo)} first!
   *
   * This interface is used to supplement key performance data before loading the Lynx page.
   *
   * <p> Unfortunately, due to version compatibility considerations, the dictionary keys in this
   * method are all hardcoded. Please do not modify any strings in this method!!!
   *
   * @return void
   */
  @Deprecated
  public void setExtraTiming(Map<String, Long> extraTiming) {
    if (extraTiming == null || mLynxTemplateRender == null) {
      return;
    }
    TimingHandler.ExtraTimingInfo info = new TimingHandler.ExtraTimingInfo();
    if (extraTiming.containsKey("open_time")) {
      info.mOpenTime = extraTiming.get("open_time");
    }
    if (extraTiming.containsKey("container_init_start")) {
      info.mContainerInitStart = extraTiming.get("container_init_start");
    }
    if (extraTiming.containsKey("container_init_end")) {
      info.mContainerInitEnd = extraTiming.get("container_init_end");
    }
    if (extraTiming.containsKey("prepare_template_start")) {
      info.mPrepareTemplateStart = extraTiming.get("prepare_template_start");
    }
    if (extraTiming.containsKey("prepare_template_end")) {
      info.mPrepareTemplateEnd = extraTiming.get("prepare_template_end");
    }
    mLynxTemplateRender.setExtraTiming(info);
  }

  @Override
  public void bindDrawChildHook(IDrawChildHook hook) {
    if (mDisableDrawChildHook) {
      return;
    }

    super.bindDrawChildHook(hook);
  }

  public void onEnterForeground() {
    checkAccessFromNonUiThread("onEnterForeground");

    LLog.i(TAG, "onEnterForeground " + this.toString());

    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.onEnterForeground();
    }

    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    if (lynxUIRenderer != null) {
      lynxUIRenderer.onEnterForeground();
    }
  }

  /**
   * Enter background
   */
  public void onEnterBackground() {
    checkAccessFromNonUiThread("onEnterBackground");

    LLog.i(TAG, "onEnterBackground" + this.toString());

    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.onEnterBackground();
    }

    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    if (lynxUIRenderer != null) {
      lynxUIRenderer.onEnterBackground();
    }
  }

  /**
   * Requests asynchronous page-out of this view's shared QuickJS runtime memory.
   */
  public void pageOutJSRuntimeMemory() {
    checkAccessFromNonUiThread("pageOutJSRuntimeMemory");
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.pageOutJSRuntimeMemory();
    }
  }

  /**
   * @apidoc
   * @brief Register lifecycle event observer for `LynxView`.
   * @param client The structure implemented by the client and registered to
   * the `LynxView` instance is used to obtain the callbacks of each process
   * in the `LynxView` lifecycle
   */
  public void addLynxViewClient(LynxViewClient client) {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.addLynxViewClient(client);
  }

  public void addLynxViewClientV2(LynxViewClientV2 client) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.addLynxViewClientV2(client);
    }
  }

  /**
   * EXPERIMENTAL API
   * Called on UI thread.
   * Updating the screen size for lynxview.
   * Updating the screen size does not trigger a re-layout.
   * It will be useful for the screen size change, like screen rotation.
   * It can make some css properties based on rpx shows better.
   * Multiple views are not supported with different settings!
   *
   * ATTENTION: In most cases, Should call this function with REAL screen metrics.
   * May use {@link DisplayMetricsHolder#getRealScreenDisplayMetrics(Context)}
   * to get real screen metrics.
   * @param width(px) screen width
   * @param height(px) screen screen
   */
  public void updateScreenMetrics(int width, int height) {
    checkAccessFromNonUiThread("updateScreenMetrics");
    if (mLynxTemplateRender == null) {
      return;
    }
    DisplayMetricsHolder.updateDisplayMetrics(width, height);
    mLynxTemplateRender.updateScreenMetrics(width, height);
  }

  /**
   * Updates the supplied inset categories on the UI thread. Omitted categories keep their values.
   * Geometry uses screen coordinates in dp.
   */
  public void updateInsets(@NonNull LynxViewInsets insets) {
    checkAccessFromNonUiThread("updateInsets");
    if (mLynxTemplateRender != null)
      mLynxTemplateRender.updateInsets(insets);
  }

  /**
   * @apidoc
   * @brief Remove `LynxView` lifecycle event monitoring.
   * @param client The structure implemented by the client and registered to the
   * `LynxView` instance is used to obtain the callbacks of each process in the LynxView life cycle.
   */
  public void removeLynxViewClient(LynxViewClient client) {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.removeLynxViewClient(client);
  }

  public void removeLynxViewClientV2(LynxViewClientV2 client) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.removeLynxViewClientV2(client);
    }
  }

  public void setImageInterceptor(ImageInterceptor interceptor) {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.setImageInterceptor(interceptor);
  }

  public void setAsyncImageInterceptor(ImageInterceptor interceptor) {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.setAsyncImageInterceptor(interceptor);
  }

  /**
   * @apidoc
   * @brief Pause setTimeout, setInterval, microtasks, requestAnimationFrame and
   * animation vsync of the current `LynxView`, similar to
   * `WebView.pauseTimers()` but only affects the current view. Lifecycle events
   * are not triggered.
   * Timers which become due while paused run after `resume()`.
   */
  public void pause() {
    checkAccessFromNonUiThread("pause");
    LLog.i(TAG, "pause " + this.toString());
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.pause();
    }
  }

  /**
   * @apidoc
   * @brief Resume the timers, microtasks, requestAnimationFrame and animation
   * vsync paused by `pause()`.
   */
  public void resume() {
    checkAccessFromNonUiThread("resume");
    LLog.i(TAG, "resume " + this.toString());
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.resume();
    }
  }

  public void pauseRootLayoutAnimation() {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.pauseRootLayoutAnimation();
  }

  public void resumeRootLayoutAnimation() {
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.resumeRootLayoutAnimation();
  }

  /**
   * Render template with url from remote through template provider.
   *
   * @param templateUrl
   * @param templateData
   */
  public void renderTemplateUrl(@NonNull String templateUrl, final TemplateData templateData) {
    LLog.i(TAG, "renderTemplateUrl " + templateUrl + "with templateData in" + this.toString());
    mUrl = templateUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateUrl(templateUrl, templateData);
  }

  public void renderTemplateUrl(@NonNull String templateUrl, final String jsonData) {
    LLog.i(TAG, "renderTemplateUrl " + templateUrl + "with jsonData in" + this.toString());
    mUrl = templateUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateUrl(templateUrl, jsonData);
  }

  public void renderTemplateUrl(@NonNull String templateUrl, final Map<String, Object> data) {
    LLog.i(TAG, "renderTemplateUrl " + templateUrl + "with Map in" + this.toString());
    mUrl = templateUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateUrl(templateUrl, data);
  }

  public JSModule getJSModule(String module) {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.getJSModule(module);
  }

  /**
   * @apidoc
   * @brief Send global events to the front end through the client,
   * and the front end can listen to the event through `GlobalEventEmitter`.
   * @param name Global event name.
   * @param params Parameters carried by global events.
   */
  @Override
  public void sendGlobalEvent(String name, JavaOnlyArray params) {
    if (LynxEnv.inst().isHighlightTouchEnabled()) {
      showMessageOnConsole(TAG + ": send global event " + name + " for lynx " + hashCode(),
          LogBoxLogLevel.Info.ordinal());
    }
    LLog.i(TAG, "LynxView sendGlobalEvent " + name + " with this: " + this.toString());
    LynxTemplateRender render = mLynxTemplateRender;
    if (render == null) {
      LLog.e(TAG,
          "LynxVew sendGlobalEvent failed since mLynxTemplateRender is null with this: "
              + this.toString());
      return;
    }
    if (render.shouldSendEventToMainThread()) {
      triggerEventBus(name, params);
    }
    render.sendGlobalEvent(name, params);
  }

  public void sendGlobalEventToLepus(String name, List<Object> params) {
    if (LynxEnv.inst().isHighlightTouchEnabled()) {
      showMessageOnConsole(TAG + ": send global event " + name + " to lepus for lynx " + hashCode(),
          LogBoxLogLevel.Info.ordinal());
    }
    checkAccessFromNonUiThread("sendGlobalEventToLepus");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.sendGlobalEventToLepus(name, params);
  }

  /**
   * Render given template using a base scheme url.
   *
   * @param template
   * @param templateData
   * @param baseUrl
   */
  public void renderTemplateWithBaseUrl(
      byte[] template, TemplateData templateData, String baseUrl) {
    LLog.i(TAG, "renderTemplateWithBaseUrl " + baseUrl + "with templateData in " + this.toString());
    mUrl = baseUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateWithBaseUrl(template, templateData, baseUrl);
  }

  public void renderTemplateWithBaseUrl(byte[] template, Map<String, Object> data, String baseUrl) {
    LLog.i(TAG, "renderTemplateWithBaseUrl " + baseUrl + "with map in " + this.toString());
    mUrl = baseUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateWithBaseUrl(template, data, baseUrl);
  }

  public void renderTemplateWithBaseUrl(byte[] template, String templateData, String baseUrl) {
    LLog.i(TAG, "renderTemplateWithBaseUrl " + baseUrl + "with string data in" + this.toString());
    mUrl = baseUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateWithBaseUrl(template, templateData, baseUrl);
  }

  public void renderTemplate(byte[] template, Map<String, Object> initData) {
    LLog.i(TAG, "renderTemplate with init data in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplate(template, initData);
  }

  public void renderTemplate(byte[] template, TemplateData templateData) {
    LLog.i(TAG, "renderTemplate with templateData in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplate(template, templateData);
  }

  /**
   * Load LynxView with a pre-decoded template.js
   * Load LynxView with a pre-decoded template.js with {@link TemplateBundle#fromTemplate(byte[])}},
   * it can be used for LynxTemplateBundle reuse.
   *
   * @param bundle The pre-decoded template.js with {@link TemplateBundle#fromTemplate(byte[])}}
   * @param templateData The initData to be used when render first screen.
   */
  public void renderTemplateBundle(
      @NonNull TemplateBundle bundle, TemplateData templateData, String baseUrl) {
    LLog.i(TAG, "renderTemplateBundle with templateData in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderTemplateBundle(bundle, templateData, baseUrl);
  }

  /**
   * @apidoc
   * @brief Using [`LynxLoadMeta`](../lynx-load-meta.mdx) to render `LynxView`,
   * it is the main entrance for the client to load `Lynx` templates.
   * @param meta Lynx template loads metadata, and developers use this data structure
   * to specify optional data loaded by the template.
   */
  @AnyThread
  public void loadTemplate(@NonNull LynxLoadMeta meta) {
    if (meta == null) {
      return;
    }
    if (meta.getLoadMode() == LynxLoadMode.PRE_PAINTING
        || meta.getLoadMode() == LynxLoadMode.PRE_PAINTING_DRAW) {
      mIsPrePaintingStage = true;
    }
    if (isLayoutRequested() && LynxLoadMode.PRE_PAINTING == meta.getLoadMode()) {
      /**
       * When LynxView is created, isLayoutRequested native flag is set to true by default.
       * Previously, when implementing pre_painting, request layout is blocked
       * until updateData by client is invoked.
       *
       * However, since isLayoutRequested flag is true, immediately after block is removed,
       * LynxView onMeasure/onLayout is invoked, causing text with
       * pre_painting data(cached data) is shown, which is not expected.
       *
       * Trigger measure & layout before loadTemplate with pre_painting mode
       * to consume isLayoutRequested native flags to mitigate this unexpected behavior.
       */
      isInPrePainting = true;
      if (this.getChildCount() > 0) {
        removeAllViewsInLayout();
      }

      ViewGroup.LayoutParams lp = this.getLayoutParams();
      int widthMeasureSpec = MeasureSpec.makeMeasureSpec(
          (lp != null && lp.width >= 0) ? lp.width : 0, MeasureSpec.EXACTLY);
      int heightMeasureSpec = MeasureSpec.makeMeasureSpec(
          (lp != null && lp.height >= 0) ? lp.height : 0, MeasureSpec.EXACTLY);
      this.measure(widthMeasureSpec, heightMeasureSpec);

      this.layout(0, 0, (lp != null && lp.width >= 0) ? lp.width : 0,
          (lp != null && lp.height >= 0) ? lp.height : 0);
      isInPrePainting = false;
    }

    LLog.i(TAG, "loadTemplate with LynxLoadMeta in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.loadTemplate(meta);
  }

  /**
   * EXPERIMENTAL API
   * @apidoc
   * @brief Loads a LynxML source document with initial template data.
   *
   * LynxML is a single-file template format that packs the main-thread script,
   * background-thread script, and style of a card into one XML-like document.
   * The source is parsed and built into a template bundle at load time.
   * Both this API and the LynxML format are experimental and may change in
   * future releases.
   * @param source The complete contents of the LynxML file.
   * @param url The URL used to resolve resources referenced by the template.
   * @param data The initial data used to render the first screen.
   */
  @AnyThread
  public void loadLynxML(@NonNull String source, @NonNull String url, @Nullable TemplateData data) {
    if (source == null || url == null) {
      return;
    }
    mUrl = url;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.loadLynxML(source, url, data);
  }

  /**
   * Render with ssr data.
   * SSR data is a kind of file format which is generated by server runtime of Lynx on server side.
   * The data represented the objects to be rendered on the page.
   * And with ssr data, the first screen will be rendered extremely fast.
   * But the ssr data doesn't contains the logic of page, the page won't be interactable if rendered
   * only with ssr data. To make the lynx view interactable, call ssrHydrate api with the page
   * template to attach the events.
   *
   * @param data The binary ssr data
   * @param ssrUrl The url of ssr data
   * @param injectedData The data to be forwarded to the placeholders placed when rendering on
   *     server.
   */
  public void renderSSR(
      @NonNull byte[] data, @NonNull String ssrUrl, final Map<String, Object> injectedData) {
    LLog.d(TAG, "renderSSR " + ssrUrl);
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.renderSSR(data, ssrUrl, injectedData);
  }

  /**
   * Render with ssr data.
   * SSR data is a kind of file format which is generated by server runtime of Lynx on server side.
   * The data represented the objects to be rendered on the page.
   * And with ssr data, the first screen will be rendered extremely fast.
   * But the ssr data doesn't contains the logic of page, the page won't be interactable if rendered
   * only with ssr data. To make the lynx view interactable, call ssrHydrate api with the page
   * template to attach the events.
   *
   * @param data The binary ssr data
   * @param ssrUrl The url of ssr data
   * @param templateData The data to be forwarded to the placeholders placed when rendering on
   *     server.
   */
  public void renderSSR(
      @NonNull byte[] data, @NonNull String ssrUrl, final TemplateData templateData) {
    LLog.d(TAG, "renderSSR " + ssrUrl);
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderSSR(data, ssrUrl, templateData);
  }

  /**
   * Render with ssr data.
   * SSR data is a kind of file format which is generated by server runtime of Lynx on server side.
   * The data represented the objects to be rendered on the page.
   * And with ssr data, the first screen will be rendered extremely fast.
   * But the ssr data doesn't contains the logic of page, the page won't be interactable if rendered
   * only with ssr data. To make the lynx view interactable, call ssrHydrate api with the page
   * template to attach the events.
   *
   * @param ssrUrl The url of ssr data
   * @param templateData The data to be forwarded to the placeholders placed when rendering on
   *     server.
   */
  public void renderSSRUrl(@NonNull String ssrUrl, final TemplateData templateData) {
    LLog.d(TAG, "renderSSRUrl " + ssrUrl);
    mUrl = ssrUrl;
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.renderSSRUrl(ssrUrl, templateData);
  }

  /**
   * Render with ssr data.
   * SSR data is a kind of file format which is generated by server runtime of Lynx on server side.
   * The data represented the objects to be rendered on the page.
   * And with ssr data, the first screen will be rendered extremely fast.
   * But the ssr data doesn't contains the logic of page, the page won't be interactable if rendered
   * only with ssr data. To make the lynx view interactable, call ssrHydrate api with the page
   * template to attach the events.
   *
   * @param ssrUrl The url of ssr data
   * @param injectedData The data to be forwarded to the placeholders placed when rendering on
   *     server.
   */
  public void renderSSRUrl(@NonNull String ssrUrl, final Map<String, Object> injectedData) {
    LLog.d(TAG, "renderSSRUrl " + ssrUrl);
    mUrl = ssrUrl;
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.renderSSRUrl(ssrUrl, injectedData);
  }

  /**
   * Attach page logic to a LynxView rendered with renderSSR.
   * Calling this api will make LynxView rendered with SSR data interactable and behave just like a
   * normal lynxview.
   *
   * @param tem The binary of the template
   * @param url The url of the template
   * @param data The init data of the template
   */
  public void ssrHydrate(
      @NonNull byte[] template, @NonNull String hydrateUrl, final Map<String, Object> data) {
    LLog.d(TAG,
        "ssrHydrate " + hydrateUrl + (data == null ? "" : (" with data in " + data.toString())));
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.ssrHydrateWithBaseUrl(template, data, hydrateUrl);
  }

  /**
   * Attach page logic to a LynxView rendered with renderSSR.
   * Calling this api will make LynxView rendered with SSR data interactable and behave just like a
   * normal lynxview.
   *
   * @param tem The binary of the template
   * @param url The url of the template
   * @param data The init data of the template
   */
  public void ssrHydrate(
      @NonNull byte[] template, @NonNull String hydrateUrl, final TemplateData data) {
    LLog.d(TAG,
        "ssrHydrate " + hydrateUrl + (data == null ? "" : (" with data in " + data.toString())));
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.ssrHydrateWithBaseUrl(template, data, hydrateUrl);
  }

  /**
   * Attach page logic to a LynxView rendered with renderSSR.
   * Calling this api will make LynxView rendered with SSR data interactable and behave just like a
   * normal lynxview.
   *
   * @param hydrateUrl The url of the template
   * @param data The init data of the template
   */
  public void ssrHydrateUrl(@NonNull String hydrateUrl, final Map<String, Object> data) {
    if (data != null) {
      LLog.d(TAG, "ssrHydrateUrl  " + hydrateUrl + " with data in " + data.toString());
    } else {
      LLog.d(TAG, "ssrHydrateUrl  " + hydrateUrl);
    }
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.ssrHydrateUrl(hydrateUrl, data);
  }

  /**
   * Attach page logic to a LynxView rendered with renderSSR.
   * Calling this api will make LynxView rendered with SSR data interactable and behave just like a
   * normal lynxview.
   *
   * @param hydrateUrl The url of the template
   * @param data The init data of the template
   */
  public void ssrHydrateUrl(@NonNull String hydrateUrl, final TemplateData data) {
    LLog.d(TAG, "ssrHydrateUrl  " + hydrateUrl + " with data in " + data.toString());
    if (mLynxTemplateRender == null) {
      return;
    }

    mLynxTemplateRender.ssrHydrateUrl(hydrateUrl, data);
  }

  @Nullable
  public String getTemplateUrl() {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.getTemplateUrl();
  }

  public void updateData(String json) {
    this.updateData(json, null);
  }

  public void updateData(String json, String processorName) {
    checkAccessFromNonUiThread("updateData");
    LLog.i(TAG, "updateData with json in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.updateData(json, processorName);
    if (mIsPrePaintingStage) {
      mIsPrePaintingStage = false;
    } else {
      triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_DATA_CHANGED, true);
    }
  }

  /**
   * Normally, updateData before renderTemplate does not take effect. If you want to cache the data
   * updated before renderTemplate and use it together when renderTemplate, please set
   * EnablePreUpdateData option in LynxViewBuilder.
   */
  public void updateData(TemplateData data) {
    checkAccessFromNonUiThread("updateData");
    LLog.i(TAG, "updateData with data in " + data.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.updateData(data, false);
    if (mIsPrePaintingStage) {
      mIsPrePaintingStage = false;
    } else {
      triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_DATA_CHANGED, true);
    }
  }

  /**
   * @apidoc
   * @brief Using [LynxUpdateMeta](/api/lynx-native-api/lynx-update-meta) to update `LynxView`,
   * it is the main entrance for the client to update template data.
   * @param meta Lynx template update metadata, developers use this data structure to
   * specify the optional data content of the update template.
   */
  @AnyThread
  public void updateMetaData(LynxUpdateMeta meta) {
    // TODO(nihao.royal) migrate updateData/updateGlobalProps to this api later~
    checkAccessFromNonUiThread("updateMetaData");
    if (mLynxTemplateRender != null && meta != null) {
      mLynxTemplateRender.updateMetaData(meta);
      if (mIsPrePaintingStage) {
        mIsPrePaintingStage = false;
      } else {
        triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_DATA_CHANGED, true);
      }
    }
  }

  /**
   Clear current data and update with the given data.
   If you want to clear the current data only, you can pass an Empty LynxTemplateData
   */
  public void resetData(TemplateData data) {
    checkAccessFromNonUiThread("resetData");
    LLog.i(TAG, "resetData with json in " + String.valueOf(data));
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.resetData(data);
    if (mIsPrePaintingStage) {
      mIsPrePaintingStage = false;
    } else {
      triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_DATA_CHANGED, true);
    }
  }

  /**
   * Reload template with data
   * Clear current data and update with the given data.
   * If you want to clear the current data only, you can pass an Empty LynxTemplateData.
   * The lifecycle and sub-component's data would be renewed.
   */
  public void reloadTemplate(TemplateData data) {
    reloadTemplate(data, null);
  }
  /**
   * Reload template with data and globalProps.
   * @param globalProps default : null. Global props will be reset by new non null globalProps.
   *     Empty globalProps could overwrite the original props, but null object will do nothing.
   */
  public void reloadTemplate(TemplateData data, TemplateData globalProps) {
    checkAccessFromNonUiThread("reloadTemplate");
    LLog.i(TAG,
        "reloadTemplate with data: " + String.valueOf(data)
            + ", with globalProps:" + String.valueOf(globalProps));
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.reloadTemplate(data, globalProps);
  }

  /**
   * Register lazy bundle with TemplateBundle.
   * Use the parsed TemplateBundle to preload a lazy bundle, making lazy bundle ready in
   * a flash
   * @return Whether the bundle is successfully registered into lynx view. Reasons for failure may
   *     include: the url or bundle is invalid; the bundle does not come from a lazy bundle
   *     template.
   * @param url url of lazy bundle
   * @param bundle parsed bundle of lazy bundle
   */
  public boolean registerLazyBundle(@NonNull String url, @NonNull TemplateBundle bundle) {
    LLog.i(TAG, "register lazy bundle with TemplateBundle: " + url);
    if (mLynxTemplateRender == null) {
      return false;
    }
    return mLynxTemplateRender.registerLazyBundle(url, bundle);
  }

  /**
   * Deprecated, please use {@link #registerLazyBundle(String, TemplateBundle)} instead.
   *
   * @deprecated Use {@link #registerLazyBundle(String, TemplateBundle)} instead.
   */
  @Deprecated
  public boolean registerDynamicComponent(@NonNull String url, @NonNull TemplateBundle bundle) {
    return registerLazyBundle(url, bundle);
  }

  /**
   * **EXPERIMENTAL API**
   *
   * Method to acquire current LynxView card data by Key.
   * Called IN **UI Thread**.
   *
   * Attentions: should be called after lynxview template loaded.
   * @param keys keys to be acquired.
   */
  public @Nullable Map<String, Object> getPageDataByKey(String[] keys) {
    checkAccessFromNonUiThread("getPageDataByKey");
    if (keys == null || keys.length == 0) {
      LLog.i(TAG, "getPageDataByKey called with empty keys.");
      return null;
    }
    if (mLynxTemplateRender == null) {
      return null;
    }

    return mLynxTemplateRender.getPageDataByKey(keys);
  }

  /**
   * Update GlobalProps by Increment. This can be called after LoadTemplate
   * @param props
   */
  public void updateGlobalProps(@NonNull Map<String, Object> props) {
    updateGlobalProps(TemplateData.fromMap(props));
  }

  /**
   * Update GlobalProps by Increment. This can be called after LoadTemplate
   * @param props If props is null or isEmpty, global props will not be updated
   */
  public void updateGlobalProps(@NonNull TemplateData props) {
    checkAccessFromNonUiThread("updateGlobalProps");
    if (mLynxTemplateRender == null) {
      return;
    }
    props = LynxHostScriptViewHooks.beforeUpdateGlobalProps(mLynxTemplateRender, props);
    mLynxTemplateRender.updateGlobalProps(props);
  }

  int getCurrentWidthMeasureSpec() {
    return mCurrentWidthMeasureSpec;
  }

  int getCurrentHeightMeasureSpec() {
    return mCurrentHeightMeasureSpec;
  }

  private void onTraceEventBegin(String eventName, Callable<HashMap<String, String>> generateMap) {
    if (!TraceEvent.isTracingStarted()) {
      return;
    }
    HashMap<String, String> map = new HashMap<String, String>();
    map.put(TraceEventDef.INSTANCE_ID,
        getLynxContext() != null ? String.valueOf(getLynxContext().getInstanceId()) : "null");
    map.put(TraceEventDef.LYNX_VIEW, this.toString());

    if (generateMap != null) {
      try {
        HashMap<String, String> extraMap = generateMap.call();
        map.putAll(extraMap);
      } catch (Exception e) {
        map.put(TraceEventDef.EXCEPTION, e.toString());
      }
    }

    TraceEvent.beginSection(eventName, map);
  }

  private void onTraceEventEnd(String eventName) {
    if (!TraceEvent.isTracingStarted()) {
      return;
    }
    TraceEvent.endSection(eventName);
  }

  private void putPendingPipelineIdsToMap(Map<String, String> extraMap) {
    if (mLynxTemplateRender != null && mLynxTemplateRender.getPerformanceController() != null) {
      JavaOnlyArray pipelineIds =
          mLynxTemplateRender.getPerformanceController().getPendingPaintEndPipelineIds();
      StringBuilder builder = new StringBuilder();
      for (Object pipelineId : pipelineIds) {
        if (builder.length() > 0) {
          builder.append(",");
        }
        builder.append(String.valueOf(pipelineId));
      }
      extraMap.put(TraceEventDef.PIPELINE_IDS, builder.toString());
    }
  }

  @Override
  protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    if (mDestroyed) {
      setMeasuredDimension(0, 0);
      return;
    }
    onTraceEventBegin(TraceEventDef.LYNX_VIEW_ON_MEASURE, new Callable<HashMap<String, String>>() {
      @Override
      public HashMap<String, String> call() throws Exception {
        HashMap<String, String> extraMap = new HashMap<>();
        extraMap.put(TraceEventDef.WIDTH_MEASURE_SPEC, String.valueOf(widthMeasureSpec));
        extraMap.put(TraceEventDef.HEIGHT_MEASURE_SPEC, String.valueOf(heightMeasureSpec));
        putPendingPipelineIdsToMap(extraMap);
        return extraMap;
      }
    });

    mCurrentWidthMeasureSpec = widthMeasureSpec;
    mCurrentHeightMeasureSpec = heightMeasureSpec;

    LLog.d("Lynx",
        "onMeasure:" + hashCode() + ", width" + MeasureSpec.toString(widthMeasureSpec) + ", height"
            + MeasureSpec.toString(heightMeasureSpec));

    if (mLynxTemplateRender == null || isInPrePainting) {
      super.onMeasure(widthMeasureSpec, heightMeasureSpec);
      onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_MEASURE);
      return;
    }
    int resolvedWidthSpec = widthMeasureSpec;
    int resolvedHeightSpec = heightMeasureSpec;
    if (LynxHostScriptViewHooks.isEnabled()) {
      long specs = LynxHostScriptViewHooks.beforeUpdateViewport(
          mLynxTemplateRender, widthMeasureSpec, heightMeasureSpec);
      resolvedWidthSpec = (int) (specs >>> 32);
      resolvedHeightSpec = (int) specs;
      mCurrentWidthMeasureSpec = resolvedWidthSpec;
      mCurrentHeightMeasureSpec = resolvedHeightSpec;
    }
    mLynxTemplateRender.markHostPlatformTiming(HOST_PLATFORM_MEASURE_START);
    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();

    if (lynxUIRenderer != null) {
      boolean shouldInvokeNativeViewMethod = lynxUIRenderer.shouldInvokeNativeViewMethod();
      boolean isFragmentLayerRender =
          getLynxContext() != null && getLynxContext().isFragmentLayerRenderOn();
      if (mLynxTemplateRender.isEnableReuseEngine()) {
        UIGroup<UIBodyView> rootUI = getLynxUIRoot();
        if (rootUI instanceof UIBody) {
          ((UIBody) rootUI).rebuildViewTree();
        }
      }
      mLynxTemplateRender.onMeasure(resolvedWidthSpec, resolvedHeightSpec);
      if (shouldInvokeNativeViewMethod || isFragmentLayerRender) {
        super.onMeasure(resolvedWidthSpec, resolvedHeightSpec);
      }
    } else {
      onMeasureWhenDetach(resolvedWidthSpec, resolvedHeightSpec);
    }

    mLynxTemplateRender.markHostPlatformTiming(HOST_PLATFORM_MEASURE_END);
    onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_MEASURE);
  }

  @Keep
  @Override
  protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
    onTraceEventBegin(TraceEventDef.LYNX_VIEW_ON_LAYOUT, new Callable<HashMap<String, String>>() {
      @Override
      public HashMap<String, String> call() throws Exception {
        HashMap<String, String> extraMap = new HashMap<>();
        extraMap.put(TraceEventDef.PARAMS,
            "" + changed + " " + left + " " + top + " " + right + " " + bottom);
        putPendingPipelineIdsToMap(extraMap);
        return extraMap;
      }
    });

    if (mLynxTemplateRender == null || isInPrePainting) {
      onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_LAYOUT);
      return;
    }
    mLynxTemplateRender.markHostPlatformTiming(HOST_PLATFORM_LAYOUT_START);
    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    if ((lynxUIRenderer != null)) {
      if (lynxUIRenderer.shouldInvokeNativeViewMethod()) {
        super.onLayout(changed, left, top, right, bottom);
      }
      if (getLynxContext() != null && getLynxContext().isFragmentLayerRenderOn()) {
        // PlatformRenderer uses native layout pass to update frame.
        super.onLayout(changed, left, top, right, bottom);
      }

      mLynxTemplateRender.onLayout(changed, left, top, right, bottom);
    } else {
      onLayoutWhenDetach();
    }

    if (changed && getLynxContext() != null && getLynxContext().useRelativeKeyboardHeightApi()) {
      KeyboardEvent keyboardEvent = mKeyboardEvent;
      if (keyboardEvent != null && keyboardEvent.isStart()) {
        keyboardEvent.detectKeyboardChangeAndSendEvent();
      }
    }
    mLynxTemplateRender.markHostPlatformTiming(HOST_PLATFORM_LAYOUT_END);
    onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_LAYOUT);
  }

  @Keep
  public void updateData(Map<String, Object> data) {
    this.updateData(data, null);
  }

  public void updateData(Map<String, Object> data, String processorName) {
    checkAccessFromNonUiThread("updateData");
    LLog.i(TAG, "updateData with map in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.updateData(data, processorName);
  }

  /**
   * @apidoc
   * @brief The client updates the `LynxView` view size.
   * @param widthMeasureSpec Current `LynxView` width.
   * @param heightMeasureSpec Current `LynxView` height.
   * @param needLayout whether needs to triggerLayout.
   */
  public void updateViewport(int widthMeasureSpec, int heightMeasureSpec, boolean needLayout) {
    onTraceEventBegin(
        TraceEventDef.LYNX_VIEW_UPDATE_VIEWPORT, new Callable<HashMap<String, String>>() {
          @Override
          public HashMap<String, String> call() throws Exception {
            HashMap<String, String> extraMap = new HashMap<>();
            extraMap.put(TraceEventDef.WIDTH_MEASURE_SPEC, String.valueOf(widthMeasureSpec));
            extraMap.put(TraceEventDef.HEIGHT_MEASURE_SPEC, String.valueOf(heightMeasureSpec));
            extraMap.put(TraceEventDef.NEED_LAYOUT, String.valueOf(needLayout));
            return extraMap;
          }
        });

    mCurrentWidthMeasureSpec = widthMeasureSpec;
    mCurrentHeightMeasureSpec = heightMeasureSpec;

    checkAccessFromNonUiThread("updateViewport");
    if (mLynxTemplateRender == null) {
      return;
    }
    if (LynxHostScriptViewHooks.isEnabled()) {
      long specs = LynxHostScriptViewHooks.beforeUpdateViewport(
          mLynxTemplateRender, widthMeasureSpec, heightMeasureSpec);
      mCurrentWidthMeasureSpec = (int) (specs >>> 32);
      mCurrentHeightMeasureSpec = (int) specs;
    }
    mLynxTemplateRender.updateViewport(
        mCurrentWidthMeasureSpec, mCurrentHeightMeasureSpec, needLayout);
    onTraceEventEnd(TraceEventDef.LYNX_VIEW_UPDATE_VIEWPORT);
  }

  /**
   * @apidoc
   * @brief The client updates the `LynxView` view size.
   * @param widthMeasureSpec Current `LynxView` width.
   * @param heightMeasureSpec Current `LynxView` height.
   */
  public void updateViewport(int widthMeasureSpec, int heightMeasureSpec) {
    checkAccessFromNonUiThread("updateViewport");
    updateViewport(widthMeasureSpec, heightMeasureSpec, true);
  }

  /**
   * @apidoc
   * @brief Changing the font scaling ratio in client settings
   * will automatically change the text size.
   * @param scale The new font scaling ratio.
   */
  public void updateFontScale(float scale) {
    checkAccessFromNonUiThread("updateFontScale");
    int instanceId = -1;
    if (mLynxTemplateRender != null && mLynxTemplateRender.getLynxContext() != null) {
      instanceId = mLynxTemplateRender.getLynxContext().getInstanceId();
    }
    LynxFeatureCounter.count(LynxFeatureCounter.JAVA_UPDATE_FONT_SCALE, instanceId);
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.updateFontScale(scale);
  }

  /**
   * @apidoc
   * @brief Update the preferred color scheme for this LynxView.
   * @param scheme The color scheme value.
   */
  public void updateColorScheme(LynxColorScheme scheme) {
    checkAccessFromNonUiThread("updateColorScheme");
    if (mLynxTemplateRender == null || scheme == null) {
      return;
    }
    mLynxTemplateRender.updateColorScheme(scheme);
  }

  /**
   * @apidoc
   * @brief After `LynxView` becomes unavailable, you need to actively call this method
   * to release the `LynxView` memory, otherwise there will be a memory leak.
   */
  public void destroy() {
    if (mDestroyed) {
      return;
    }
    mDestroyed = true;
    LynxHostScriptViewHooks.unregister(mLynxTemplateRender);
    LLog.i(TAG, "lynxview destroy " + this.toString());
    triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_DESTROY, true);
    TraceEvent.beginSection(TraceEventDef.DESTORY_LYNXVIEW);
    if (mLynxViewGroupRef != null) {
      final ILynxViewGroup group = mLynxViewGroupRef.get();
      if (group != null) {
        group.removeLynxView(mLynxViewId);
      }
    }

    if (mKeyboardEvent != null) {
      mKeyboardEvent.stop();
    }

    mTransferManager.clearTransfers();

    if (mLynxTemplateRender != null) {
      HeroTransitionManager.inst().onLynxViewDestroy(this);
      mLynxTemplateRender.onDetachedFromWindow();
      mLynxTemplateRender.destroy();
      mLynxTemplateRender = null;
    }

    if (mA11yWrapper != null) {
      mA11yWrapper.onDestroy();
    }

    TraceEvent.endSection(TraceEventDef.DESTORY_LYNXVIEW);
  }

  public ThreadStrategyForRendering getThreadStrategyForRendering() {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.getThreadStrategyForRendering();
  }

  @Override
  public boolean dispatchKeyEvent(KeyEvent event) {
    if ((lynxUIRenderer() == null) || (!lynxUIRenderer().needHandleDispatchKeyEvent())) {
      return super.dispatchKeyEvent(event);
    }

    boolean consumed = lynxUIRenderer().dispatchKeyEvent(event);

    if (consumed && mLynxTemplateRender != null) {
      mLynxTemplateRender.onDispatchInputEvent(event);
    }

    return consumed;
  }

  /**
   * If set enableEventThrough in index.json and users touch on LynxRootUI, return false to let
   * LynxView not consume events. Otherwise, call super.dispatchTouchEvent(ev) to let
   * onInterceptTouchEvent & onTouchEvent decide whether to consume events. Call
   * mLynxTemplateRender.onDispatchTouchEvent only when LynxView can consume event to avoid
   * debugging menu pop up after click.
   */
  @Keep
  @Override
  public boolean dispatchTouchEvent(MotionEvent ev) {
    try {
      int action = ev.getAction();
      if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_UP
          || action == MotionEvent.ACTION_CANCEL) {
        LLog.i("Lynx",
            "LynxView dispatchTouchEvent, this: " + hashCode() + ", touch: " + ev.getActionMasked()
                + " x: " + ev.getX() + " y: " + ev.getY());
      }

      if (mLynxTemplateRender == null) {
        return super.dispatchTouchEvent(ev);
      }

      ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
      if ((lynxUIRenderer != null) && lynxUIRenderer.shouldInvokeNativeViewMethod()) {
        return super.dispatchTouchEvent(ev);
      }

      if (isChildLynxPageUI()) {
        return super.dispatchTouchEvent(ev);
      }

      if (action == MotionEvent.ACTION_DOWN) {
        if (LynxEnv.inst().isHighlightTouchEnabled()) {
          showMessageOnConsole(TAG + ": dispatch touch for lynx " + hashCode()
                  + ", touch: " + action + " x: " + ev.getX() + " y: " + ev.getY(),
              LogBoxLogLevel.Info.ordinal());
        }
        mCanDispatchTouchEvent = true;
        mConsumeSlideEvent = false;
      }

      boolean consumed = false;
      if (mCanDispatchTouchEvent) {
        // Dispatch event to sub ui
        float originX = ev.getX(), originY = ev.getY();
        consumed = mLynxTemplateRender.dispatchTouchEvent(ev);
        ev.setLocation(originX, originY);
        // If consumed && mLynxTemplateRender.blockNativeEvent(ev), call
        // getParent().requestDisallowInterceptTouchEvent(true) to consume event;
        if (consumed && mLynxTemplateRender.blockNativeEvent(ev) && getParent() != null) {
          LLog.i(
              "Lynx", "LynxView dispatchTouchEvent blockNativeEvent true for lynx " + hashCode());
          getParent().requestDisallowInterceptTouchEvent(true);
        }
      }
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        if (LynxEnv.inst().isHighlightTouchEnabled()) {
          showMessageOnConsole(TAG + ": dispatch touch for lynx " + hashCode()
                  + ", touch: " + action + " x: " + ev.getX() + " y: " + ev.getY(),
              LogBoxLogLevel.Info.ordinal());
        }
        mCanDispatchTouchEvent = false;
      }

      // If consumed, let ViewGroup call onTouchEvent. Otherwise, return false.
      if (consumed) {
        if (mDispatchTouchEventToDev) {
          // Dispatch event to devtool only when LynxView can consume event to avoid
          // debugging menu pop up after click.
          mLynxTemplateRender.onDispatchInputEvent(ev);
        }
        // If not consumeSlideEvent, call super.dispatchTouchEvent let other view consume the
        // events. Otherwise, return true such that only LynxView can consume the events, which
        // means only the consume-slide-event ui can respond the slide events.
        if (!mConsumeSlideEvent) {
          mConsumeSlideEvent = mLynxTemplateRender.consumeSlideEvent(ev);
        }
        if (mConsumeSlideEvent) {
          LLog.i(
              "Lynx", "LynxView dispatchTouchEvent consumeSlideEvent true for lynx " + hashCode());
          return true;
        } else {
          return super.dispatchTouchEvent(ev);
        }
      }
    } catch (Throwable e) {
      if (mLynxTemplateRender != null) {
        LynxError error = new LynxError(LynxSubErrorCode.E_EVENT_EXCEPTION,
            "An exception occurred during dispatchTouchEvent(): " + e.getMessage(),
            "This error is caught by native, please ask Lynx for help", LynxError.LEVEL_ERROR);
        error.setCallStack(CallStackUtil.getStackTraceStringTrimmed(e));
        mLynxTemplateRender.onErrorOccurred(error);
      }
    }
    return false;
  }

  /**
   * Used to output logs to the console of DevTool. This function is effective only when DevTool is
   * connected.
   * @param msg Message wanted.
   * @param level The log level.
   */
  private void showMessageOnConsole(String msg, int level) {
    LynxBaseInspectorController controller = getBaseInspectorController();
    if (controller == null) {
      return;
    }
    controller.showMessageOnConsole(msg, level);
  }

  @Keep
  @Override
  public boolean onInterceptTouchEvent(MotionEvent ev) {
    try {
      LLog.i("Lynx", "LynxView onInterceptTouchEvent, this: " + hashCode());

      if (isChildLynxPageUI()) {
        return super.onInterceptTouchEvent(ev);
      }

      if (mLynxTemplateRender != null && mCanDispatchTouchEvent) {
        if (mLynxTemplateRender.onInterceptTouchEvent(ev)) {
          ViewParent p = getParent();
          if (p != null) {
            p.requestDisallowInterceptTouchEvent(true);
          }
          return true;
        }
      }
      return super.onInterceptTouchEvent(ev);
    } catch (Throwable e) {
      if (mLynxTemplateRender != null) {
        LynxError error = new LynxError(LynxSubErrorCode.E_EVENT_EXCEPTION,
            "An exception occurred during onInterceptTouchEvent(): " + e.getMessage(),
            "This error is caught by native, please ask Lynx for help", LynxError.LEVEL_ERROR);
        error.setCallStack(CallStackUtil.getStackTraceStringTrimmed(e));
        mLynxTemplateRender.onErrorOccurred(error);
      }
    }
    return false;
  }

  @Keep
  @Override
  public boolean onTouchEvent(MotionEvent ev) {
    try {
      LLog.i("Lynx", "LynxView onTouchEvent, this: " + hashCode());
      if (isChildLynxPageUI()) {
        return super.onTouchEvent(ev);
      }

      if (mLynxTemplateRender != null) {
        if (mCanDispatchTouchEvent) {
          mLynxTemplateRender.onTouchEvent(ev);
        }

        if (!mLynxTemplateRender.blockNativeEvent(ev) || getParent() == null) {
          super.onTouchEvent(ev);
        }
      }

      // In case when there is no children interested in handling touch event, we
      // return true from
      // the root view in order to receive subsequent events related to that gesture
      return true;
    } catch (Throwable e) {
      if (mLynxTemplateRender != null) {
        LynxError error = new LynxError(LynxSubErrorCode.E_EVENT_EXCEPTION,
            "An exception occurred during onTouchEvent(): " + e.getMessage(),
            "This error is caught by native, please ask Lynx for help", LynxError.LEVEL_ERROR);
        error.setCallStack(CallStackUtil.getStackTraceStringTrimmed(e));
        mLynxTemplateRender.onErrorOccurred(error);
      }
    }
    return false;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public TemplateData getTemplateData() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.getTemplateData();
    }
    return null;
  }

  @Override
  protected void dispatchDraw(Canvas canvas) {
    onTraceEventBegin(TraceEventDef.LYNX_VIEW_ON_DRAW, new Callable<HashMap<String, String>>() {
      @Override
      public HashMap<String, String> call() throws Exception {
        HashMap<String, String> extraMap = new HashMap<>();
        putPendingPipelineIdsToMap(extraMap);
        return extraMap;
      }
    });
    super.dispatchDraw(canvas);
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.onRootViewDraw(canvas);
    }
    if (!mOnLoadFired && !mIsPrePaintingStage) {
      mOnLoadFired = true;
      triggerEmbeddedModeLifecycle(DefaultLogicExecutor.LIFECYCLE_EVENT_ON_LOAD, true);
    }
    onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_DRAW);
  }

  private void triggerEmbeddedModeLifecycle(String name, boolean needData) {
    if (mLynxTemplateRender == null) {
      return;
    }
    LynxContext context = mLynxTemplateRender.getLynxContext();
    if (context == null || !context.isEmbeddedModeOn() || !mLynxTemplateRender.hasLogicExecutor()) {
      return;
    }
    UIThreadUtils.runOnUiThread(new Runnable() {
      @Override
      public void run() {
        if (mLynxTemplateRender == null) {
          return;
        }
        if (TraceEvent.isTracingStarted()) {
          Map<String, String> map = new HashMap<>();
          map.put("lifecycle", name);
          TraceEvent.beginSection(TraceEventDef.TRIGGER_EMBEDDED_MODE_LIFECYCLE, map);
        }
        JavaOnlyMap event = new JavaOnlyMap();
        event.put(DefaultLogicExecutor.EVENT_METHOD, name);
        if (needData) {
          if (mLynxTemplateRender != null) {
            TemplateData templateData = mLynxTemplateRender.getTemplateData();
            event.put(DefaultLogicExecutor.EVENT_ARGS, templateData);
          }
        }
        if (mLynxTemplateRender != null) {
          mLynxTemplateRender.onLynxEvent(event);
        }
        if (TraceEvent.isTracingStarted()) {
          TraceEvent.endSection(TraceEventDef.TRIGGER_EMBEDDED_MODE_LIFECYCLE);
        }
      }
    });
  }

  @Keep
  @Override
  protected void onAttachedToWindow() {
    onTraceEventBegin(TraceEventDef.LYNX_VIEW_ON_ATTACH_TO_WINDOW, null);

    // ensure super attach before ui owner attach
    super.onAttachedToWindow();
    LLog.i("Lynx", "onAttachedToWindow:" + hashCode());
    if (mLynxTemplateRender != null) {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
        syncAttachedVisibilityForVsync();
      }
      // ui owner attach here
      mLynxTemplateRender.onAttachedToWindow();
    }

    onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_ATTACH_TO_WINDOW);
  }

  // An initially hidden view may not receive onVisibilityAggregated at attach.
  private void syncAttachedVisibilityForVsync() {
    mLynxTemplateRender.setViewVisibilityForVsync(isShown() && getWindowVisibility() == VISIBLE);
  }

  @RequiresApi(Build.VERSION_CODES.N)
  @Override
  public void onVisibilityAggregated(boolean isVisible) {
    super.onVisibilityAggregated(isVisible);
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.setViewVisibilityForVsync(isVisible);
    }
  }

  @Keep
  @Override
  protected void onDetachedFromWindow() {
    onTraceEventBegin(TraceEventDef.LYNX_VIEW_ON_DETACHED_FROM_WINDOW, null);

    LLog.i("Lynx", "onDetachedFromWindow:" + hashCode());
    if (mLynxTemplateRender != null) {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
        mLynxTemplateRender.setViewVisibilityForVsync(false);
      }
      // ui owner detach here
      mLynxTemplateRender.onDetachedFromWindow();
    }
    // ensure super detach after ui owner detach
    super.onDetachedFromWindow();

    onTraceEventEnd(TraceEventDef.LYNX_VIEW_ON_DETACHED_FROM_WINDOW);
  }

  /**
   * @apidoc
   * @brief Find `UIView` based on name attribute.
   * @param name The name attribute of the view specified by the front end in the layout file.
   * @return The `UIView` node corresponding to the name attribute.
   */
  @Nullable
  public View findViewByName(String name) {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.findViewByName(name);
  }

  /**
   * @apidoc
   * @brief Find `LynxUI` nodes based on the name attribute.
   * @param name The name attribute of the view specified by the front end in the layout file.
   * @return The `LynxUI` node corresponding to the name attribute.
   */
  @Nullable
  public LynxBaseUI findUIByName(String name) {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.findUIByName(name);
  }

  /**
   * @apidoc
   * @brief Find `UIView` based on `idSelector` property.
   * @param id The id attribute of the view specified by the front end in the layout file.
   * @return The `UIView` node corresponding to the idSelector attribute.
   */
  @Nullable
  public View findViewByIdSelector(String id) {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.findViewByIdSelector(id);
  }

  /**
   * @apidoc
   * @brief Find `LynxUI` nodes based on the idSelector attribute.
   * @param id The id attribute of the view specified by the front end in the layout file.
   * @return The `LynxUI` node corresponding to the idSelector attribute.
   */
  @Nullable
  public LynxBaseUI findUIByIdSelector(String id) {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.findUIByIdSelector(id);
  }

  public UIGroup<UIBodyView> getLynxUIRoot() {
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.getLynxRootUI();
  }

  /**
   * @apidoc
   *
   * @brief Obtains the root LynxElement for this LynxView.
   * @param callback Receives the root LynxElement, or null if no root is available.
   */
  public void getLynxElementRoot(@NonNull LynxElementCallback<LynxElement> callback) {
    if (callback == null) {
      return;
    }
    UIThreadUtils.runOnUiThread(() -> {
      LynxContext lynxContext = getLynxContext();
      if (mLynxTemplateRender == null || lynxContext == null) {
        callback.onResult(null);
        return;
      }
      LynxEngineProxy proxy = mLynxTemplateRender.getEngineProxy();
      if (proxy == null) {
        callback.onResult(null);
        return;
      }
      LynxElementOwner owner = new LynxElementOwner(proxy, lynxContext);
      proxy.queryLynxElementRoot(result -> {
        int sign = result instanceof Integer ? (Integer) result : -1;
        callback.onResult(owner.element(sign));
      });
    });
  }

  /**
   * @apidoc
   * @brief Queues a QuickJS heap snapshot on the background scripting thread, then writes it to the
   *     given file on a dedicated I/O thread.
   * @param outputFile Absolute destination file. Its parent directory must already exist. Existing
   *     file content is replaced.
   * @param callback Receives true on a background thread if the snapshot is saved successfully, or
   *     false if validation, scheduling, capture, or file output fails. May be null.
   * @deprecated Use {@link #takeHeapSnapshot(File, LynxConsumer, String)} with type "bts_vm".
   */
  @AnyThread
  @Deprecated
  public void takeBTSHeapSnapshot(
      @NonNull File outputFile, @Nullable LynxConsumer<Boolean> callback) {
    takeHeapSnapshot(
        outputFile, callback == null ? null : error -> callback.accept(error == null), "bts_vm");
  }

  /**
   * @apidoc
   * @brief Captures a QuickJS heap snapshot and writes it asynchronously. Capture triggers GC and
   *     clears retained console messages. Diagnostics are summarized and source locations included.
   * @param outputFile Absolute destination file. Its parent directory must exist. Existing content
   *     is replaced.
   * @param callback Receives null on success or an error message on failure, on a background
   *     thread. May be null.
   * @param type "mts" captures the page's main MTS VM; "bts_page" captures its tracked slot in a
   *     shared BTS VM, or the whole VM if not shared; "bts_vm" captures the whole BTS VM. Shared
   *     page captures require memory slot tracking to have been enabled. Unsupported engines fail.
   */
  @AnyThread
  public void takeHeapSnapshot(
      @NonNull File outputFile, @Nullable LynxConsumer<String> callback, @NonNull String type) {
    LynxTemplateRender templateRender = mLynxTemplateRender;
    if (templateRender == null) {
      dispatchHeapSnapshotError(callback, "LynxView destroyed");
    } else {
      templateRender.takeHeapSnapshot(outputFile.getAbsolutePath(), callback, type);
    }
  }

  /**
   * @apidoc
   * @brief Captures allocations remaining in a destroyed page's QuickJS BTS memory slot. Requires
   *     previously enabled memory slot tracking and a surviving shared VM. Capture triggers GC and
   *     clears retained console messages; diagnostics are summarized and source locations included.
   * @param outputFile Absolute destination file. Its parent directory must exist. Existing content
   *     is replaced.
   * @param callback Receives null on success or an error message on failure, on a background
   *     thread. May be null.
   * @param instanceId The instance ID saved before destroying the LynxView.
   */
  @AnyThread
  public static void takeBtsResidualHeapSnapshot(
      @NonNull File outputFile, @Nullable LynxConsumer<String> callback, int instanceId) {
    if (!LynxEnv.inst().isNativeLibraryLoaded()) {
      dispatchHeapSnapshotError(callback, "Native library unavailable");
    } else {
      LynxJNI.nativeTakeBtsResidualHeapSnapshot(
          outputFile.getAbsolutePath().getBytes(StandardCharsets.UTF_8), callback, instanceId);
    }
  }

  static void dispatchHeapSnapshotError(@Nullable LynxConsumer<String> callback, String error) {
    if (callback != null) {
      LynxThreadPool.getBriefIOExecutor().execute(() -> callback.accept(error));
    }
  }

  @UiThread
  public void syncFlush() {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.syncFlush();
    }
  }

  @Nullable
  public LynxBaseUI findUIByIndex(int index) {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.findUIByIndex(index);
    }
    return null;
  }

  @Override
  public void setOnClickListener(@Nullable OnClickListener listener) {
    // Workaround: In some usage scenarios user may set click listener on LynxView and
    // cause "click twice" issue, need to clear focusableInTouchMode flag in this case.
    // Attention: This may have impact on input focus scenarios, when clearFocus()
    // is called, current focus may be set to the first focusable component in some devices.
    setFocusableInTouchMode(listener == null);
    super.setOnClickListener(listener);
  }

  @Override
  public void setVisibility(int visibility) {
    super.setVisibility(visibility);
    LLog.i("Lynx", "setVisibility:" + hashCode() + " " + visibility);
  }

  @Override
  public void runOnTasmThread(Runnable runnable) {
    checkAccessFromNonUiThread("runOnTasmThread");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.runOnTasmThread(runnable);
  }

  /**
   * start lynx runtime if runtime is pending.
   */
  public void startLynxRuntime() {
    checkAccessFromNonUiThread("startLynxRuntime");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.startLynxRuntime();
  }

  /**
   * start or pause the UI operations.
   * @param enableUIFlush if enableUIFlush is false, lynx will pause UI operations until
   *     processRender is called.
   */
  public void setEnableUIFlush(boolean enableUIFlush) {
    checkAccessFromNonUiThread("setEnableUIFlush");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.setEnableUIFlush(enableUIFlush);
  }

  /**
   * Turn on flush flag and flushing UI Operations.
   */
  @UiThread
  public void processRender() {
    checkAccessFromNonUiThread("processRender");
    if (mLynxTemplateRender == null) {
      return;
    }
    LLog.i(TAG, "LynxView call processRender in " + this.toString());
    mLynxTemplateRender.processRender();
  }

  public boolean enableJSRuntime() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.enableJSRuntime();
    }
    // default is true
    return true;
  }

  /**
   * send global event to lepus runtime(for lynx air)
   *
   * @param name   event name
   * @param params context for event
   */
  public void triggerEventBus(String name, List<Object> params) {
    checkAccessFromNonUiThread("triggerEventBus");
    LynxTemplateRender render = mLynxTemplateRender;
    if (render == null) {
      return;
    }
    render.triggerEventBus(name, params);
  }

  public boolean enableAirStrictMode() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.enableAirStrictMode();
    }
    // default is false
    return false;
  }

  public KeyboardEvent getKeyboardEvent() {
    KeyboardEvent keyboardEvent = mKeyboardEvent;
    if (keyboardEvent != null) {
      return keyboardEvent;
    }

    LynxContext lynxContext = getLynxContext();
    if (lynxContext == null) {
      return null;
    }

    synchronized (this) {
      if (mKeyboardEvent == null) {
        mKeyboardEvent = new KeyboardEvent(lynxContext);
      }
      return mKeyboardEvent;
    }
  }

  /**
   * Enable user bytecode. Controls bytecode for files other than lynx_core.js, such as
   * app-service.js.
   * @param enableUserBytecode if bytecode should bw enabled.
   * @param url Source url of the template.
   *            SourceUrl will be used to mark js files in bytecode.
   *            If the js file changes while url remains the same, code
   *            cache knows the js file is updated and will remove the
   *            cache generated by the former version of the js file.
   */
  public void setEnableUserBytecode(boolean enableUserBytecode, String url) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.setEnableBytecode(enableUserBytecode, url);
    }
  }

  private void checkAccessFromNonUiThread(String method) {
    LynxContext lynxContext = getLynxContext();
    if (lynxContext == null || !lynxContext.enableEventReporter()) {
      return;
    }
    boolean sEnableCheckAccessFromNonUiThread = LynxEnv.inst().enableCheckAccessFromNonUIThread();
    if (!sEnableCheckAccessFromNonUiThread || mHasReportedAccessFromNonUiThread) {
      return;
    }

    if (sMainLooper == Looper.myLooper() || TextUtils.isEmpty(mUrl)) {
      return;
    }

    mHasReportedAccessFromNonUiThread = true;
    Map<String, Object> props = new HashMap<>();
    props.put(LynxEventReporter.PROP_NAME_URL, mUrl);
    props.put(LynxEventReporter.PROP_NAME_LYNX_SDK_VERSION, LynxEnv.inst().getLynxVersion());
    props.put("method", method);
    LynxEventReporter.onEvent(
        "lynxsdk_access_lynxview_from_non_ui_thread", props, INSTANCE_ID_UNKNOWN);
  }

  /**
   * Set Storage for Lynx From TemplateData.
   *
   * @param key shared-data-key
   * @param value shared-data
   */
  public void setSessionStorageItem(String key, TemplateData value) {
    checkAccessFromNonUiThread("setSessionStorageItem");
    if (value != null && mLynxTemplateRender != null) {
      mLynxTemplateRender.setSessionStorageItem(key, value);
    }
  }

  /**
   * Get Storage for Lynx.
   *
   * @param key shared-data-key
   * @param callback callback to getSharedData.
   */
  public void getSessionStorageItem(String key, PlatformCallBack callback) {
    checkAccessFromNonUiThread("getSessionStorageItem");
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.getSessionStorageItem(key, callback);
    }
  }

  /**
   * subscribe storage listener for specified key
   *
   * @param key shared-data-key
   * @param callBack callback to getSharedData.
   * @return listenerId.
   */
  public double subscribeSessionStorage(String key, PlatformCallBack callBack) {
    checkAccessFromNonUiThread("subscribeSessionStorage");
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.subscribeSessionStorage(key, callBack);
    }
    return PlatformCallBack.InvalidId;
  }

  /**
   * unsubscribe storage listener for specified key
   *
   * @param key shared-data-key.
   * @param id listenerId.
   */
  public void unsubscribeSessionStorage(String key, double id) {
    checkAccessFromNonUiThread("removeGlobalSharedDataListener");
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.unsubscribeSessionStorage(key, id);
    }
  }

  public void attachEngineToUIThread() {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.attachEngineToUIThread();
    }
  }

  public void detachEngineFromUIThread() {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.detachEngineFromUIThread();
    }
  }

  public ILynxUIRenderer lynxUIRenderer() {
    if (mLynxTemplateRender != null) {
      return mLynxTemplateRender.lynxUIRenderer();
    }
    return null;
  }

  public static LynxViewBuilder builder() {
    return new LynxViewBuilder();
  }

  @Keep
  @Deprecated
  public static LynxViewBuilder builder(Context context) {
    return new LynxViewBuilder();
  }

  @Deprecated
  public void setTheme(LynxTheme theme) {
    LynxContext lynxContext = getLynxContext();
    if (lynxContext != null) {
      LynxFeatureCounter.count(
          LynxFeatureCounter.JAVA_SET_THEME_ANDROID, lynxContext.getInstanceId());
    }
    checkAccessFromNonUiThread("setTheme");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.setTheme(theme);
  }

  @Deprecated
  public void setTheme(ByteBuffer rawTheme) {
    LynxContext lynxContext = getLynxContext();
    if (lynxContext != null) {
      LynxFeatureCounter.count(
          LynxFeatureCounter.JAVA_SET_THEME_ANDROID, lynxContext.getInstanceId());
    }
    checkAccessFromNonUiThread("setTheme");
    if (mLynxTemplateRender == null || rawTheme == null) {
      return;
    }
    mLynxTemplateRender.setTheme(rawTheme);
  }

  @Deprecated
  public LynxTheme getTheme() {
    LynxContext lynxContext = getLynxContext();
    if (lynxContext != null) {
      LynxFeatureCounter.count(
          LynxFeatureCounter.JAVA_GET_THEME_ANDROID, lynxContext.getInstanceId());
    }
    if (mLynxTemplateRender == null) {
      return null;
    }
    return mLynxTemplateRender.getTheme();
  }

  /**
   * Deprecated, please use {@link #registerLazyBundle(String, TemplateBundle)} instead.
   * <p>
   * Preload lazy bundles with urls.
   * If you want to improve the efficiency of the first-screen display of lazy bundles, you
   * can preload them.
   */
  @Deprecated
  public void preloadDynamicComponents(@NonNull String[] urls) {
    checkAccessFromNonUiThread("preloadDynamicComponents");
    LLog.i(TAG, "preload lazy bundles: " + TextUtils.join(", ", urls));
    if (mLynxTemplateRender == null || urls == null || urls.length == 0) {
      return;
    }
    mLynxTemplateRender.preloadLazyBundles(urls);
  }

  /**
   * Get template's version. Should be called after loadTemplate, return empty string otherwise.
   */
  @Deprecated
  public String getPageVersion() {
    return mLynxTemplateRender == null ? "" : mLynxTemplateRender.getPageVersion();
  }

  /**
   * Deprecated, please use {@link #getPageDataByKey(String[])} instead.
   * <p>
   * Method to acquire current LynxView card data.
   * Called IN UI Thread.
   * Attentions: should be called after lynxview template loaded.
   *
   * @param callback callback to acquire result.
   */
  @Deprecated
  public void getCurrentData(LynxGetDataCallback callback) {
    checkAccessFromNonUiThread("getCurrentData");
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.getCurrentData(callback);
  }

  /**
   * Must be called before LoadTemplate
   * <p>
   * Deprecated Since Version Lynx2.3. You should use {@link LynxView#updateGlobalProps(Map)}
   * instead.
   */
  @Deprecated
  public void setGlobalProps(Map<String, Object> props) {
    checkAccessFromNonUiThread("setGlobalProps");
    if (mLynxTemplateRender == null) {
      return;
    }
    TemplateData data = TemplateData.fromMap(props);
    data = LynxHostScriptViewHooks.beforeUpdateGlobalProps(mLynxTemplateRender, data);
    mLynxTemplateRender.updateGlobalProps(data);
  }

  /**
   * Must be called before LoadTemplate
   * <p>
   * Deprecated Since Version Lynx2.3. You should use {@link LynxView#updateGlobalProps(Map)}
   * instead.
   */
  @Deprecated
  public void setGlobalProps(TemplateData props) {
    checkAccessFromNonUiThread("setGlobalProps");
    if (mLynxTemplateRender == null) {
      return;
    }
    props = LynxHostScriptViewHooks.beforeUpdateGlobalProps(mLynxTemplateRender, props);
    mLynxTemplateRender.updateGlobalProps(props);
  }

  /**
   * @return Performance data
   * @deprecated Forced retrieval of performance data is obsolete and always returns null.
   * Instead, override the method {@link LynxViewClient#onFirstLoadPerfReady(LynxPerfMetric)}
   * to collect performance data.
   */
  @Nullable
  @Deprecated
  public LynxPerfMetric forceGetPerf() {
    return null;
  }

  /**
   * Prefer using inheritance to log onMeasure.
   * Experimental method, avoid using it if possible.
   * Returns the duration of the first onMeasure.
   * If it returns -1, onMeasure has not occurred.
   *
   * @return The duration of the first onMeasure.
   */
  @Deprecated
  public long getFirstMeasureTime() {
    if (mLynxTemplateRender == null) {
      return -1;
    }
    return mLynxTemplateRender.getFirstMeasureTime();
  }

  /**
   * renderTemplate without UIFlush, always used with processRender
   *
   * @deprecated Please use {@link #loadTemplate(LynxLoadMeta)} instead.
   */
  @Deprecated
  public void processLayout(@NonNull String templateUrl, final TemplateData templateData) {
    LLog.i(TAG, "processLayout " + templateUrl + "with templateData in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.processLayout(templateUrl, templateData);
  }

  /**
   * renderSSRUrl without UIFlush, always used with processRender
   *
   * @deprecated Please use {@link #loadTemplate(LynxLoadMeta)} instead.
   */
  @Deprecated
  public void processLayoutWithSSRUrl(@NonNull String ssrUrl, final TemplateData templateData) {
    LLog.i(TAG, "processLayoutWithSSRUrl in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.processLayoutWithSSRUrl(ssrUrl, templateData);
  }

  /**
   * renderTemplateBundle without UIFlush, always used with processRender
   *
   * @deprecated Please use {@link #loadTemplate(LynxLoadMeta)} instead.
   */
  @Deprecated
  public void processLayoutWithTemplateBundle(
      @NonNull final TemplateBundle bundle, final TemplateData templateData, String baseUrl) {
    LLog.i(TAG, "processLayoutWithTemplateBundle in " + this.toString());
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.processLayoutWithTemplateBundle(bundle, templateData, baseUrl);
  }

  /**
   * Deprecated api, please use {@link #updateFontScale(float)} instead.
   */
  @Deprecated
  public void updateFontScacle(float scale) {
    checkAccessFromNonUiThread("updateFontScale");
    int instanceId = -1;
    if (mLynxTemplateRender != null && mLynxTemplateRender.getLynxContext() != null) {
      instanceId = mLynxTemplateRender.getLynxContext().getInstanceId();
    }
    LynxFeatureCounter.count(LynxFeatureCounter.JAVA_UPDATE_FONT_SCALE, instanceId);
    if (mLynxTemplateRender == null) {
      return;
    }
    mLynxTemplateRender.updateFontScale(scale);
  }

  public LynxConfigInfo getLynxConfigInfo() {
    return new LynxConfigInfo.Builder().buildLynxConfigInfo();
  }

  @Override
  public List<MeaningfulPaintingArea> getMeaningfulPaintingAreas() {
    if (getLynxContext() == null) {
      return null;
    }
    if (!getLynxContext().isEmbeddedModeOn()) {
      return null;
    }
    return mLynxUIRender.getMeaningfulPaintingAreas();
  }

  public void getMeaningfulPaintingAreas(
      @NonNull LynxConsumer<List<MeaningfulPaintingArea>> callback) {
    UIThreadUtils.runOnUiThreadImmediately(() -> {
      if (getLynxContext() == null || !getLynxContext().isEmbeddedModeOn()) {
        callback.accept(java.util.Collections.emptyList());
        return;
      }
      mLynxUIRender.getMeaningfulPaintingAreas(callback);
    });
  }

  /**
   * Deprecated, please use {@link #setEnableUserBytecode(boolean, boolean)} instead.
   */
  public void setEnableUserCodeCache(boolean enableUserCodeCache, String url) {
    setEnableUserBytecode(enableUserCodeCache, url);
  }

  @Override
  public void setAttachLynxPageUICallback(attachLynxPageUICallback callback) {
    if (mLynxTemplateRender != null) {
      mLynxTemplateRender.setAttachLynxPageUICallback(callback);
    }
  }

  /**
   * add a runtime lifecycle listener
   * @param listener for listen event
   */
  public void addRuntimeLifecycleListener(@NonNull RuntimeLifecycleListener listener) {
    if (null != mLynxTemplateRender) {
      mLynxTemplateRender.addRuntimeLifecycleListener(listener);
    }
  }

  @Override
  public LynxViewBuilder getLynxViewBuilder() {
    return null != mLynxTemplateRender ? mLynxTemplateRender.getLynxViewBuilder() : null;
  }
}

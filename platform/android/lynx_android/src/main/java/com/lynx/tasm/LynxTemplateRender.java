// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm;

import static android.view.View.MeasureSpec;

import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.text.TextUtils;
import android.util.DisplayMetrics;
import android.util.SparseArray;
import android.view.InputEvent;
import android.view.MotionEvent;
import android.view.View;
import androidx.annotation.AnyThread;
import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import androidx.annotation.StringDef;
import com.lynx.BuildConfig;
import com.lynx.devtoolwrapper.LynxDevtool;
import com.lynx.devtoolwrapper.LynxDevtoolGlobalHelper;
import com.lynx.jsbridge.CommonModuleCreator;
import com.lynx.jsbridge.IContextFinder;
import com.lynx.jsbridge.JSModule;
import com.lynx.jsbridge.LynxAccessibilityModule;
import com.lynx.jsbridge.LynxExposureModule;
import com.lynx.jsbridge.LynxExtensionModule;
import com.lynx.jsbridge.LynxFetchModule;
import com.lynx.jsbridge.LynxIntersectionObserverModule;
import com.lynx.jsbridge.LynxModuleFactory;
import com.lynx.jsbridge.LynxResourceModule;
import com.lynx.jsbridge.LynxSetModule;
import com.lynx.jsbridge.LynxTextInfoModule;
import com.lynx.jsbridge.LynxUIMethodModule;
import com.lynx.jsbridge.RuntimeLifecycleListener;
import com.lynx.jsbridge.network.LynxFetchModuleEventSender;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.CleanupReference;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.LynxConsumer;
import com.lynx.tasm.base.LynxPageLoadListener;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.ILynxUIRenderer;
import com.lynx.tasm.behavior.ImageInterceptor;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxIntersectionObserverManager;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.event.EventTarget;
import com.lynx.tasm.behavior.herotransition.HeroTransitionManager;
import com.lynx.tasm.behavior.shadow.ChoreographerLayoutTick;
import com.lynx.tasm.behavior.shadow.LayoutTick;
import com.lynx.tasm.behavior.shadow.MeasureMode;
import com.lynx.tasm.behavior.shadow.ViewLayoutTick;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.UIBody.UIBodyView;
import com.lynx.tasm.behavior.ui.UIGroup;
import com.lynx.tasm.behavior.ui.frame.LynxFrameView;
import com.lynx.tasm.common.LepusBuffer;
import com.lynx.tasm.core.JSProxy;
import com.lynx.tasm.core.LynxEngineProxy;
import com.lynx.tasm.core.LynxLayoutProxy;
import com.lynx.tasm.core.resource.LynxResourceLoader;
import com.lynx.tasm.event.LynxCustomEvent;
import com.lynx.tasm.eventreport.LynxEventReporter;
import com.lynx.tasm.group.ILynxViewConfigProvider;
import com.lynx.tasm.group.ILynxViewGroup;
import com.lynx.tasm.group.ILynxViewRuntimeCacheManager;
import com.lynx.tasm.performance.PerformanceController;
import com.lynx.tasm.performance.TimingOption;
import com.lynx.tasm.performance.fsp.MeaningfulContentSnapshot;
import com.lynx.tasm.performance.longtasktiming.LynxLongTaskMonitor;
import com.lynx.tasm.performance.timing.TimingConstants;
import com.lynx.tasm.provider.*;
import com.lynx.tasm.recording.LynxFrameRecorder;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.template.LynxTemplateResourceFetcher;
import com.lynx.tasm.service.ILynxExtensionService;
import com.lynx.tasm.service.ILynxTrailService;
import com.lynx.tasm.service.ILynxTrailServiceExtension;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.service.security.ILynxSecurityService;
import com.lynx.tasm.service.security.ILynxSecurityTarget;
import com.lynx.tasm.service.security.SecurityResult;
import com.lynx.tasm.theme.LynxTheme;
import com.lynx.tasm.utils.*;
import java.lang.Runnable;
import java.lang.annotation.Retention;
import java.lang.annotation.RetentionPolicy;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONObject;

// TODO(heshan): merge the init logics.
public class LynxTemplateRender
    implements ILynxEngine, ILynxErrorReceiver, EventEmitter.LynxEventFallback {
  private static final String TAG = "LynxTemplateRender";
  // Must match kLockFreeLifecycle in lynx_template_render_android.cc.
  private static final long NATIVE_LIFECYCLE_LOCK_FREE = -1L;

  private static final class RenderLynxContext extends LynxContext {
    private final WeakReference<LynxTemplateRender> mRenderRef;

    RenderLynxContext(Context base, DisplayMetrics screenMetrics, LynxTemplateRender render) {
      super(base, screenMetrics);
      mRenderRef = new WeakReference<>(render);
    }

    @Override
    public void handleException(Exception e) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.onExceptionOccurred(LynxSubErrorCode.E_EXCEPTION_PLATFORM, e, null);
      }
    }

    @Override
    public void handleException(Exception e, JSONObject userDefinedInfo) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.onExceptionOccurred(LynxSubErrorCode.E_EXCEPTION_PLATFORM, e, userDefinedInfo);
      }
    }

    @Deprecated
    @RestrictTo(RestrictTo.Scope.LIBRARY)
    @Override
    public void handleException(Exception e, int errCode) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.onExceptionOccurred(errCode, e, null);
      }
    }

    @Deprecated
    @RestrictTo(RestrictTo.Scope.LIBRARY)
    @Override
    public void handleException(Exception e, int errCode, JSONObject userDefinedInfo) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.onExceptionOccurred(errCode, e, userDefinedInfo);
      }
    }

    @Override
    @RestrictTo(RestrictTo.Scope.LIBRARY)
    public void handleLynxError(LynxError error) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.onErrorOccurred(error);
      }
    }

    @Override
    @RestrictTo(RestrictTo.Scope.LIBRARY)
    public void runOnLayoutThread(Runnable runnable) {
      LynxTemplateRender render = mRenderRef.get();
      if (render != null) {
        render.runOnLayoutThread(runnable);
      }
    }
  }

  private final TemplateAssembler mTemplateAssembler = new TemplateAssembler();

  private InnerPageLoadListener mPageLoadListener;
  private ViewLayoutTick mViewLayoutTick;
  private int mPreWidthMeasureSpec;
  private int mPreHeightMeasureSpec;

  private LynxContext mLynxContext;
  private LynxBackgroundRuntime mRuntime;

  private Map<String, String> mOriginLynxViewConfig;

  private String mUrl;
  private volatile boolean reload = false;
  private LynxSSRHelper mSSRHelper;
  private boolean mHasDestroy = false;
  /**
   * Whether LynxView is destroying.
   */
  private boolean mDestroying = false;

  private boolean mHasPageStart;

  private ThreadStrategyForRendering mThreadStrategyForRendering;
  private final LynxViewClientGroup mClient = new LynxViewClientGroup();
  private final LynxViewClientGroupV2 mClientV2 = new LynxViewClientGroupV2();
  private LynxViewBuilder mLynxViewBuilder;

  // TODO: absolutly, templateBundle should note be the indicator of EngineReuse.
  private TemplateBundle mTemplateBundle;
  private ILynxViewConfigProvider mLynxViewConfigProvider;
  private ILynxViewGroup mLynxViewGroup;
  private ILynxViewRuntimeCacheManager mCacheManager;
  private ILynxLogicExecutor mLogicExecutor;

  protected LynxBackgroundRuntimeOptions mLynxRuntimeOptions;
  protected LynxModuleFactory mModuleFactory;
  private LynxIntersectionObserverManager mIntersectionObserverManager;
  private boolean mHasEnvPrepared;
  private boolean mWillContentSizeChange;
  @Nullable protected UIBodyView mBodyView;
  private boolean mAsyncRender;
  private LynxTheme mTheme;
  private TemplateData globalProps;
  @Keep private LynxResourceLoader mResourceLoader;
  private long mFirstMeasureTime = -1;
  private List<TemplateData> updatedDataList = new CopyOnWriteArrayList<>();

  private Context mContext;
  @Keep private LynxDevtool mDevTool;

  private long mInitStart;
  private long mInitEnd;
  private volatile boolean mIsMemoryCollecting = false;

  private boolean mEnablePendingJsTask = false;
  private boolean mEnableGenericResourceFetcher = false;

  // Event lynx_open_page
  private static final String EVENT_NAME_LYNX_OPEN_PAGE = "lynxsdk_open_page";

  // Relayout should be triggered after screen size is changed,
  private boolean mShouldUpdateViewport = true;
  // for fontscale
  private float mFontScale = 1.0f;
  private LynxBooleanOption mLongTaskMonitorEnabled = LynxBooleanOption.UNSET;
  private boolean mEnableUIFlush = true;

  private List<Map<String, Object>> componentsData;
  private boolean mVsyncAlignedFlushEnabled = true;
  private static final boolean VSYNC_ALIGNED_FLUSH_EXP_SWITCH =
      LynxEnv.getBooleanFromExternalEnv(LynxEnvKey.VSYNC_ALIGNED_FLUSH_EXP_KEY, false);

  private ILynxUIRenderer mLynxUIRender;

  private LynxInfoReportHelper mReportHelper = new LynxInfoReportHelper();

  private PerformanceController mPerformanceController = new PerformanceController();

  // LynxView render phase consts
  @Retention(RetentionPolicy.SOURCE)
  @StringDef({RENDER_PHASE_SETUP, RENDER_PHASE_UPDATE})
  public @interface RenderPhaseName {}

  public static final String RENDER_PHASE_SETUP = "setup";
  public static final String RENDER_PHASE_UPDATE = "update";

  // Render phase of current LynxView with available value setup/update
  @NonNull private volatile String mRenderPhase = RENDER_PHASE_SETUP;

  private AbsTemplateProvider mTemplateProvider;

  private boolean mEnableSyncFlush;
  private boolean mHasSubmittedViewport = false;
  private boolean mHasFragmentLayerRenderSyncFlushed = false;

  private boolean mForceLayoutOnBackgroundThread =
      LynxEnv.inst().shouldForceLayoutOnBackgroundThread();
  private boolean mEnableSkipUpdateViewportOnInitWhenMeasureSpecEmpty;

  private boolean mEnableJSRuntime;

  private boolean mEnableAirStrictMode;

  private JSProxy mJSProxy;
  private LynxGroup mGroup;
  private LynxEngineProxy mEngineProxy;

  // Serializes lazy layout proxy creation with native shell destruction.
  private final Object mNativeShellLifecycleLock = new Object();
  private volatile LynxLayoutProxy mLayoutProxy;

  private Map<Double, PlatformCallBack> platformCallBackMap = new HashMap<>();

  private AtomicBoolean mIsDestroyed = new AtomicBoolean(true);
  private boolean mEnableNativeLifecycleOptimization;
  private long mNativeLifecycle;
  // Destory mNativeLifecycle when no reference to LynxTemplateRender.
  private CleanupReference mCleanupReference = null;

  private volatile NativeFacade mNativeFacade;
  private long mNativePtr = 0;
  private volatile LynxLogContext mLogContext = LynxLogContext.UNAVAILABLE;

  @Keep @Nullable private LynxResourceLoader mLoader;

  private AtomicInteger mLynxGetDataCounter = new AtomicInteger(0);
  private SparseArray<LynxGetDataCallback> mCallbackSparseArray = new SparseArray<>();

  private int mEmbeddedMode;
  private boolean mEnableReuseEngine;
  private boolean mEnableCacheEngine;
  private boolean mIsEngineFromReuse;
  private boolean mMarkEngineInUseFlag;
  private WeakReference<TasmPlatformInvoker> mTasmPlatformInvoker;
  // Used to adapt to the reusable judgment of multiple entries into the Pipeline
  // in the MostOnTASM
  // thread mode.
  private AtomicInteger mEmbeddedPipelineCounter = new AtomicInteger(0);

  private TemplateData mTemplateData = TemplateData.fromMap(new HashMap<>());
  @Nullable private volatile StaticPageHost mStaticPageHost;
  @Nullable private LynxEngine mLynxEngineRef;

  private LynxModuleFactory mMainThreadModuleFactory;
  @Keep
  public LynxTemplateRender(Context context, UIBodyView bodyView, LynxViewBuilder builder) {
    init(context, bodyView, builder);
  }
  // async render

  LynxTemplateRender(Context context, LynxViewBuilder builder) {
    init(context, null, builder);
  }
  // async render

  LynxTemplateRender(LynxViewBuilder builder) {
    init(null, null, builder);
  }

  /**
   * Cast BodyView to LynxView because DevTool and SecurityService still need it.
   * TODO(zhoupeng.z): review this methde after decoupling LynxView from DevTool
   * and SecurityService
   */
  private LynxView getLynxView() {
    if (mBodyView instanceof LynxView) {
      return (LynxView) mBodyView;
    } else if (mBodyView instanceof LynxFrameView) {
      return ((LynxFrameView) mBodyView).getRootView();
    }
    return null;
  }

  private String formatLynxMessage(String action) {
    // $timestamp create/renderTemplate/reset/reload/update/destory LynxView
    // $sessionid
    // <$schema(optional for create lynxview without schema)>
    long timestamp = System.currentTimeMillis();
    StringBuilder builder = new StringBuilder();
    builder.append(String.valueOf(timestamp)).append(" ");
    builder.append(action).append(" LynxView ");
    if (mLynxContext != null && !TextUtils.isEmpty(mLynxContext.getLynxSessionID())) {
      builder.append(mLynxContext.getLynxSessionID()).append(" ");
    }
    if (mUrl != null) {
      builder.append(mUrl);
    }
    return builder.toString();
  }

  private boolean checkEnableGenericResourceFetcher(LynxBooleanOption enable) {
    if (enable == LynxBooleanOption.UNSET) {
      return LynxEnv.inst().enableGenericResourceFetcher();
    }
    return enable == LynxBooleanOption.TRUE;
  }

  private void init(@Nullable Context context, UIBodyView bodyView, LynxViewBuilder builder) {
    TraceEvent.beginSection(TraceEventDef.TEMPLATE_RENDER_INIT);
    ILynxTrailService trailService = LynxServiceCenter.inst().getService(ILynxTrailService.class);
    if (trailService instanceof ILynxTrailServiceExtension) {
      ((ILynxTrailServiceExtension) trailService).parseLynxViewBuilder(builder);
    }

    mInitStart = System.currentTimeMillis();
    mContext = context;
    mBodyView = bodyView;
    mLynxViewConfigProvider = builder;
    mLogicExecutor = builder.getLogicExecutor();
    mLynxViewGroup = builder.lynxViewGroup;
    if (builder.lynxViewGroup instanceof ILynxViewRuntimeCacheManager) {
      mCacheManager = (ILynxViewRuntimeCacheManager) builder.lynxViewGroup;
    }

    mLynxViewBuilder = builder;
    mEnableNativeLifecycleOptimization = builder.isNativeLifecycleOptimizationEnabled();
    if (mLynxViewGroup != null && mLynxViewGroup.isTemplateBundleReady()) {
      mTemplateBundle = mLynxViewGroup.getTemplateBundle();
    }

    mEmbeddedMode = mLynxViewConfigProvider.getEmbeddedMode();

    // Set embedded mode for PerformanceController
    mPerformanceController.setEmbeddedMode(EmbeddedMode.isBaseModeEnable(mEmbeddedMode));
    mPerformanceController.setPerformanceObserver(mClientV2);
    mPerformanceController.setEmbeddedTimingClient(mClient);

    mEnableReuseEngine = EmbeddedMode.isEnginePoolEnable(mEmbeddedMode) && mTemplateBundle != null;

    mThreadStrategyForRendering = mLynxViewConfigProvider.getThreadStrategy();

    // try to get engine from LynxViewGroup;
    if (mCacheManager != null && mCacheManager.isEngineCacheEnabled()) {
      mEnableCacheEngine = true;
      mLynxEngineRef = mCacheManager.getLynxEngine();
      ensureLynxEngine();
    } else if (mEnableReuseEngine) {
      reuseLynxEngine();
    } else {
      mLynxUIRender = lynxUIRenderer();
    }

    mRuntime = builder.lynxBackgroundRuntime;
    mTemplateProvider = builder.templateProvider;
    mEnableSyncFlush = mLynxViewConfigProvider.isEnableSyncFlush();
    mEnableJSRuntime = mLynxViewConfigProvider.isEnableJSRuntime();
    mEnableGenericResourceFetcher =
        checkEnableGenericResourceFetcher(mLynxViewConfigProvider.isEnableGenericResourceFetcher());
    mEnableAirStrictMode = mLynxViewConfigProvider.isEnableAirStrictMode();
    builder.lynxBackgroundRuntime = null;

    if (mBodyView != null) {
      mBodyView.setTimingCollector(mPerformanceController);
    }
    mLynxRuntimeOptions =
        new LynxBackgroundRuntimeOptions(mLynxViewConfigProvider.getLynxRuntimeOptions());

    mAsyncRender = (mThreadStrategyForRendering == ThreadStrategyForRendering.MULTI_THREADS
        || mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM);

    // Force enabling layout thread when mForceLayoutOnBackgroundThread is enabled.
    if (mForceLayoutOnBackgroundThread) {
      mThreadStrategyForRendering = mAsyncRender ? ThreadStrategyForRendering.MULTI_THREADS
                                                 : ThreadStrategyForRendering.PART_ON_LAYOUT;
    }

    mHasEnvPrepared = LynxEnv.inst().isNativeLibraryLoaded();
    ensureViewId();
    mVsyncAlignedFlushEnabled = VSYNC_ALIGNED_FLUSH_EXP_SWITCH
        && LynxEnv.inst().getVsyncAlignedFlushGlobalSwitch()
        && isThreadStrategySupportVsyncAlignedFlush();
    mFontScale = mLynxViewConfigProvider.getFontScale();
    mOriginLynxViewConfig = builder.lynxViewConfig;
    mEnablePendingJsTask = mLynxViewConfigProvider.isEnablePendingJsTask();

    // Caller may to set up virtual screen metrics, so we have to get screen_metrics
    // with
    // lynxcontent.mVirtualScreenMetric(). The Global screen_metrics cannot be
    // deleted for
    // compatibility, some caller still using its related interface.
    DisplayMetricsHolder.updateOrInitDisplayMetrics(context, mLynxViewConfigProvider.getDensity());
    DisplayMetrics screenMetrics = DisplayMetricsHolder.getScreenDisplayMetrics();
    int screenWidth = mLynxViewConfigProvider.getScreenWidth();
    int screenHeight = mLynxViewConfigProvider.getScreenHeight();
    if (screenWidth != DisplayMetricsHolder.UNDEFINE_SCREEN_SIZE_VALUE
        && screenHeight != DisplayMetricsHolder.UNDEFINE_SCREEN_SIZE_VALUE) {
      screenMetrics.widthPixels = screenWidth;
      screenMetrics.heightPixels = screenHeight;
    }

    // Prepare for env
    mLynxContext = new RenderLynxContext(
        context != null ? context : LynxEnv.inst().getAppContext(), screenMetrics, this);
    mLynxContext.setRuntimeCacheManager(this.mCacheManager);
    mTemplateAssembler.setLynxContext(mLynxContext);

    mLynxContext.setEmbeddedMode(mEmbeddedMode);
    mLynxContext.setEnableReuseEngine(mEnableReuseEngine || mEnableCacheEngine);
    mLynxContext.setPerfController(mPerformanceController);
    mLynxContext.setTapSlop(builder.getTapSlop());

    mLynxContext.setUIBodyView(mBodyView);
    mLynxContext.setForceDarkAllowed(mLynxViewConfigProvider.getForceDarkAllowed());
    mLynxContext.setContextData(mLynxViewConfigProvider.getContextData());
    mEnableSkipUpdateViewportOnInitWhenMeasureSpecEmpty = getBooleanFromLynxViewConfig(
        LynxEnvKey.ENABLE_SKIP_UPDATE_VIEWPORT_ON_INIT_WHEN_MEASURE_SPEC_EMPTY,
        LynxEnv.inst().enableSkipUpdateViewportOnInitWhenMeasureSpecEmpty());
    if (mLynxViewBuilder.mImageCustomParam != null) {
      mLynxContext.setImageCustomParam(mLynxViewBuilder.mImageCustomParam);
    }
    if (mLynxViewBuilder.mLynxImageConfig != null) {
      mLynxContext.setLynxImageConfig(mLynxViewBuilder.mLynxImageConfig);
    }
    if (mEnableJSRuntime) {
      // TODO(chenyouhui): Move this function call to a more appropriate place.
      ILynxExtensionService extensionService =
          LynxServiceCenter.inst().getService(ILynxExtensionService.class);
      if (extensionService != null) {
        extensionService.onLynxViewSetup(mLynxContext, mLynxRuntimeOptions.getLynxGroup(),
            mLynxViewConfigProvider.getBehaviorRegistry());
      }
    }
    LynxEnv.inst().initNativeUIThread();
    init(context);

    // TODO: update viewport only if the builder has preset measure spec
    int widthMeasureSpec = mLynxViewConfigProvider.getPresetWidthMeasureSpec();
    int heightMeasureSpec = mLynxViewConfigProvider.getPresetHeightMeasureSpec();
    // for auto concurrency or layout on background thread,
    // if width measure spec and height measure spec have not been preset,
    // use screen width as width measure spec by default
    // in order to avoid relayout when onMeasure in the maximum extent.
    // TODO(heshan): consider use screen width by default to avoid relayout
    if (mForceLayoutOnBackgroundThread && widthMeasureSpec == 0 && heightMeasureSpec == 0) {
      widthMeasureSpec = MeasureSpec.makeMeasureSpec(
          mLynxContext.getResources().getDisplayMetrics().widthPixels, MeasureSpec.EXACTLY);
    }

    boolean isNeedUpdateViewportOnInit = true;

    if (mEnableReuseEngine && mIsEngineFromReuse) {
      // When the Engine is successfully reused, it is unnecessary to update the
      // viewport during the
      // LynxView initialization process.
      isNeedUpdateViewportOnInit = false;
    } else if ((mEmbeddedMode & EmbeddedMode.LAYOUT_IN_ELEMENT) > 0) {
      isNeedUpdateViewportOnInit = false;
      if (mLynxViewConfigProvider.hasPresetMeasureSpec()) {
        // Only init the viewport while the measure spec is pre defined. Or the viewport
        // is
        // meaningless.
        isNeedUpdateViewportOnInit = true;
      }
    } else if (mEnableSkipUpdateViewportOnInitWhenMeasureSpecEmpty && widthMeasureSpec == 0
        && heightMeasureSpec == 0) {
      isNeedUpdateViewportOnInit = false;
    }
    if (isNeedUpdateViewportOnInit) {
      updateViewport(widthMeasureSpec, heightMeasureSpec);
    }

    mClient.addClient(LynxEnv.inst().getLynxViewClient());
    mClient.addClient(new LogLynxViewClient());

    setupReusedEngineConfig();

    mInitEnd = System.currentTimeMillis();
    setMsTiming(TimingHandler.CREATE_LYNX_START, mInitStart, null);
    setMsTiming(TimingHandler.CREATE_LYNX_END, mInitEnd, null);
    LLog.i(TAG, formatLynxMessage("create"));
    TraceEvent.endSection(TraceEventDef.TEMPLATE_RENDER_INIT);
  }

  private void reuseLynxEngine() {
    // Try to get an engine from the cache pool.
    tryReuseLynxEngineFromPool();

    if (mLynxEngineRef == null) {
      // Failed to get from the pool, create a new one.
      // This wrapper won't be cached because it doesn't have the Element/UI Tree
      // context yet.
      ensureLynxEngine();
      mIsEngineFromReuse = false;
    }
    if (mTemplateData != null) {
      mTemplateData.setEnableJSData(false);
    }
  }

  // ensures that the LynxEngine is non-null;
  private void ensureLynxEngine() {
    if (mLynxEngineRef == null) {
      mLynxEngineRef = new LynxEngine(mTemplateBundle, this);
      mLynxUIRender = lynxUIRenderer();
      // Cache the platform-level reuse object.
      mLynxEngineRef.setLynxUIRenderer(mLynxUIRender);
      mLynxEngineRef.attachCurrentTemplateRender(this);
    } else {
      // successfully retrieved an engine; detach from previous lynxView.
      setupReusedLynxEngine();
    }
  }

  private void setLynxInternalModules(LynxModuleFactory factory) {
    factory.registerModule(
        LynxIntersectionObserverModule.NAME, LynxIntersectionObserverModule.class, null);
    factory.registerModule(LynxUIMethodModule.NAME, LynxUIMethodModule.class, null);
    factory.registerModule(LynxTextInfoModule.NAME, LynxTextInfoModule.class, null);
    factory.registerModule(LynxAccessibilityModule.NAME, LynxAccessibilityModule.class, null);
    factory.registerModule(LynxSetModule.NAME, LynxSetModule.class, null);
    factory.registerModule(LynxResourceModule.NAME, LynxResourceModule.class, null);
    factory.registerModule(LynxExposureModule.NAME, LynxExposureModule.class, null);
  }

  private void setUserModules(LynxModuleFactory factory) {
    factory.setLynxModuleExtraData(mLynxViewBuilder.lynxModuleExtraData);
    factory.addModuleParamWrapper(mLynxRuntimeOptions.getWrappers());
  }

  private void setUpMainThreadModuleFactory() {
    if (!mLynxViewBuilder.isEnableMTSModule()) {
      return;
    }
    mMainThreadModuleFactory = new LynxModuleFactory();
    // bind common module creator
    IContextFinder contextFinder = new IContextFinder() {
      private WeakReference<Context> mContext = new WeakReference<>(mLynxContext);

      @NonNull
      @Override
      public WeakReference<Context> findContext(@Nullable String instanceId) {
        return mContext;
      }

      @Override
      public void registerContext(
          @Nullable String instanceId, @Nullable WeakReference<Context> context) {}
    };
    mMainThreadModuleFactory.bind(new CommonModuleCreator(contextFinder));
    // set internal modules
    setLynxInternalModules(mMainThreadModuleFactory);
    // set user modules
    setUserModules(mMainThreadModuleFactory);
  }

  private void setUpBackgroundThreadModuleFactory() {
    // Only use shared module factory when enableSharedModule is true in
    // LynxViewGroup.
    if (mLynxViewGroup != null && mLynxViewGroup.getSharedModuleFactory() != null) {
      LLog.v(TAG,
          "NativeModule:LynxTemplateRender setUpBackgroundThreadModuleFactory mLynxViewGroup: "
              + mLynxViewGroup);
      mModuleFactory = mLynxViewGroup.getSharedModuleFactory();
      IContextFinder contextFinder = mModuleFactory.currentContextFinder();
      contextFinder.registerContext(
          String.valueOf(mLynxContext.getInstanceId()), new WeakReference<>(mLynxContext));
    } else {
      if (mRuntime != null) {
        mModuleFactory = mRuntime.getModuleFactory();
      } else {
        mModuleFactory = new LynxModuleFactory();
        mModuleFactory.registerModuleAuthValidator(mLynxRuntimeOptions.getModuleAuthValidator());
      }
      final LynxViewClient client = mLynxContext.getLynxViewClient();
      Runnable factoryRunnable = new Runnable() {
        @Override
        public void run() {
          if (client != null) {
            if (mDestroying || mHasDestroy) {
              LLog.i("LynxModuleFactory", "lynx invoke onLynxViewAndJSRuntimeDestroy");
              client.onLynxViewAndJSRuntimeDestroy();
            }
          }
        }
      };
      mModuleFactory.setLifecycleListener(new LynxModuleFactory.AbstractLifecycleListener() {
        @Override
        public void onDestroy() {
          UIThreadUtils.runOnUiThread(factoryRunnable);
        }
      });
      // bind common module creator or reset context finder for reused runtime
      IContextFinder contextFinder = new IContextFinder() {
        private WeakReference<Context> mContext = new WeakReference<>(mLynxContext);

        @NonNull
        @Override
        public WeakReference<Context> findContext(@Nullable String instanceId) {
          return mContext;
        }

        @Override
        public void registerContext(
            @Nullable String instanceId, @Nullable WeakReference<Context> context) {}
      };
      if (mRuntime != null) {
        mModuleFactory.resetContextFinder(contextFinder);
      } else {
        mModuleFactory.bind(new CommonModuleCreator(contextFinder));
      }
      // set user modules
      setUserModules(mModuleFactory);
      // set internal modules
      setLynxInternalModules(mModuleFactory);
      // set fetch module , only in background thread
      LynxFetchModuleEventSender eventSender = new LynxFetchModuleEventSender();
      eventSender.setWeakContext(mLynxContext);
      mModuleFactory.registerModule(LynxFetchModule.NAME, LynxFetchModule.class, eventSender);
    }
    mNativeFacade.setModuleFactory(mModuleFactory);
  }

  private void tryReuseLynxEngineFromPool() {
    if (mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM) {
      return;
    }
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_TRY_REUSE_ENGINE);
    // Try to get an engine from the cache pool.
    mLynxEngineRef = LynxEnginePool.getInstance().pollEngineFromPool(
        mTemplateBundle, mThreadStrategyForRendering);
    if (mLynxEngineRef != null) {
      // Successfully retrieved an engine from the pool.
      // detach from previous lynxView.
      setupReusedLynxEngine();
      mIsEngineFromReuse = true;
    }
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_TRY_REUSE_ENGINE);
  }

  private void setupReusedLynxEngine() {
    mLynxEngineRef.updateLynxEngineState(LynxEngine.LynxEngineState.ON_REUSING);
    mLynxEngineRef.detachFromLynxView();
    mLynxUIRender = mLynxEngineRef.getLynxUIRenderer();
    mLynxUIRender.attachBodyView(mBodyView, mLynxContext, mContext);
    mLynxEngineRef.attachCurrentTemplateRender(this);
    mTasmPlatformInvoker = new WeakReference<>(mLynxEngineRef.getTasmPlatformInvoker());
    if (mTasmPlatformInvoker.get() != null) {
      mTasmPlatformInvoker.get().setNativeFacade(mNativeFacade);
    }
    setupReusedEngineConfig();
  }

  private void setupReusedEngineConfig() {
    if (!isEnableReuseEngine()) {
      return;
    }
    if (mLynxEngineRef != null) {
      if (mLynxEngineRef.hasLoaded()) {
        PageConfig.attachPageConfig(mTemplateBundle != null ? mTemplateBundle.getPageConfig()
                                                            : mLynxEngineRef.getPageConfig(),
            mLynxContext, mLynxUIRender);
      }
      if (!mLynxEngineRef.hasLoaded() && mTasmPlatformInvoker != null) {
        mLynxEngineRef.setTasmPlatformInvoker(mTasmPlatformInvoker.get());
      }
    }
  }

  public boolean enableAirStrictMode() {
    return mEnableAirStrictMode;
  }

  public boolean shouldSendEventToMainThread() {
    NativeFacade nativeFacade = mNativeFacade;
    return !mHasDestroy && (nativeFacade == null || nativeFacade.shouldSendEventToMainThread());
  }

  void showErrorMessage(final LynxError error) {
    if (mDevTool != null) {
      mDevTool.showErrorMessage(error);
    }
  }

  boolean isEnableReuseEngine() {
    return mEnableReuseEngine || mEnableCacheEngine;
  }

  public LynxContext getLynxContext() {
    return mLynxContext;
  }

  public PerformanceController getPerformanceController() {
    return mPerformanceController;
  }

  public UIGroup<UIBodyView> getLynxRootUI() {
    return (mLynxUIRender != null) ? mLynxUIRender.getLynxRootUI() : null;
  }

  public LynxDevtool getDevTool() {
    return mDevTool;
  }

  public void onEnterForeground() {
    onEnterForeground(true);
  }

  public void onEnterBackground() {
    onEnterBackground(true);
  }

  public void updateScreenMetrics(int width, int height) {
    LynxContext context = mLynxContext;
    if (mNativePtr == 0 || context == null) {
      return;
    }
    if (width != context.getScreenMetrics().widthPixels
        || height != context.getScreenMetrics().heightPixels) {
      mShouldUpdateViewport = true;
      context.updateScreenSize(width, height);
      nativeUpdateScreenMetrics(mNativePtr, mNativeLifecycle, width, height,
          context.getScreenMetrics().density, mLynxUIRender.getUIDelegatePtr());
      if (mDevTool != null) {
        mDevTool.updateScreenMetrics(width, height, context.getScreenMetrics().density);
      }
    }
  }

  public void addLynxViewClient(LynxViewClient client) {
    if (client == null)
      return;
    mClient.addClient(client);
  }

  public void addLynxViewClientV2(LynxViewClientV2 client) {
    mClientV2.addClient(client);
  }

  public void removeLynxViewClient(LynxViewClient client) {
    if (client == null)
      return;
    if (mClient != null) {
      mClient.removeClient(client);
    }
  }

  public void removeLynxViewClientV2(LynxViewClientV2 client) {
    mClientV2.removeClient(client);
  }

  private void setMsTiming(final String key, final long msTimestamp, final String pipelineID) {
    mPerformanceController.setMsTiming(key, msTimestamp, pipelineID);
  }

  public void setExtraTiming(TimingHandler.ExtraTimingInfo extraTiming) {
    String eventName = "LynxTemplateRender.setExtraTiming";
    onTraceEventBegin(eventName);
    mPerformanceController.setExtraTiming(extraTiming);
    onTraceEventEnd(eventName);
  }

  public void setFluencyTracerEnabled(LynxBooleanOption enabled) {
    if (mLynxContext != null) {
      mLynxContext.getFluencyTraceHelper().setEnabledBySampling(enabled);
    }
  }

  public void setLongTaskMonitorEnabled(LynxBooleanOption enabled) {
    UIThreadUtils.assertOnUiThread();

    mLongTaskMonitorEnabled = enabled;
    if (mNativePtr != 0) {
      nativeSetLongTaskMonitorDisabled(
          mNativePtr, mNativeLifecycle, enabled == LynxBooleanOption.FALSE);
    }
  }

  public void putExtraParamsForReportingEvents(final Map<String, Object> params) {
    String eventName = "LynxTemplateRender.putExtraParamsForReportEvents";
    onTraceEventBegin(eventName);
    if (mLynxContext != null && mLynxContext.enableEventReporter()) {
      int instanceId = mLynxContext.getInstanceId();
      LynxEventReporter.putExtraParams(params, instanceId);
    }
    onTraceEventEnd(eventName);
  }

  public HashMap<String, Object> getAllTimingInfo() {
    if (mNativePtr != 0) {
      return nativeGetAllTimingInfo(mNativePtr, mNativeLifecycle);
    }
    return null;
  }

  String getLynxUITree() {
    byte[] result = nativeGetLynxUITree(lynxUIRenderer().getUIDelegatePtr());
    return result != null ? new String(result, StandardCharsets.UTF_8) : "";
  }

  String getUINodeInfo(int id) {
    byte[] result = nativeGetUINodeInfo(lynxUIRenderer().getUIDelegatePtr(), id);
    return result != null ? new String(result, StandardCharsets.UTF_8) : "";
  }

  int setUIStyle(int id, String name, String content) {
    return nativeSetUIStyle(lynxUIRenderer().getUIDelegatePtr(), id, name, content);
  }

  /**
   * Get render phase of current LynxView
   *
   * @return render phase of current LynxView
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  @AnyThread
  @RenderPhaseName
  public String getRenderPhase() {
    return mRenderPhase;
  }

  public void setImageInterceptor(ImageInterceptor interceptor) {
    if (mLynxContext != null) {
      mLynxContext.setImageInterceptor(interceptor);
    }
  }

  public void setAsyncImageInterceptor(ImageInterceptor interceptor) {
    if (mLynxContext != null) {
      mLynxContext.setAsyncImageInterceptor(interceptor);
    }
  }

  private void reloadAndInit() {
    synchronized (this) {
      if (mHasDestroy) {
        return;
      }
      if (!reload) {
        reload = true;
        return;
      }
    }
    // When reload the page, we need send disexposure events before JSRuntime destroyed to ensure
    // the front end can receive events.
    LynxContext lynxContext = mLynxContext;
    if (lynxContext != null) {
      lynxContext.clearExposure();
    }
    if (!UIThreadUtils.runOnUiThreadSync(this::reloadAndInitUIThreadPart)) {
      return;
    }
    reloadAndInitInternal();
  }

  private synchronized void reloadAndInitInternal() {
    if (mHasDestroy) {
      return;
    }
    if (reload) {
      onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_RELOAD_AND_INIT);
      mHasPageStart = false;
      mSSRHelper = null;
      mRenderPhase = RENDER_PHASE_SETUP;

      if (globalProps != null) {
        globalProps = globalProps.deepClone();
      }
      int lastInstanceId = LynxEventReporter.INSTANCE_ID_UNKNOWN;
      if (mNativePtr != 0) {
        if (mLynxContext != null && mLynxContext.enableEventReporter()) {
          lastInstanceId = mLynxContext.getInstanceId();
          LynxEventReporter.removeGenericInfo(lastInstanceId);
        }
        destroyLynxEngine();
      }

      int tempPreWidthMeasureSpec = mPreWidthMeasureSpec;
      int tempPreHeightMeasureSpec = mPreHeightMeasureSpec;
      mPreWidthMeasureSpec = 0;
      mPreHeightMeasureSpec = 0;
      ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
      if (lynxUIRenderer != null) {
        lynxUIRenderer.onReloadAndInitAnyThreadPart();
      }
      if (mLynxContext != null) {
        mLynxContext.reset();
      }
      createLynxEngine(lastInstanceId);
      updateViewport(tempPreWidthMeasureSpec, tempPreHeightMeasureSpec);

      setMsTiming(TimingHandler.CREATE_LYNX_START, mInitStart, null);
      setMsTiming(TimingHandler.CREATE_LYNX_END, mInitEnd, null);
      onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_RELOAD_AND_INIT);
    } else {
      reload = true;
    }
  }

  private void reloadAndInitUIThreadPart() {
    ILynxUIRenderer uiRenderer = lynxUIRenderer();
    if (uiRenderer != null) {
      uiRenderer.onReloadAndInitUIThreadPart();
    }
    if (mBodyView != null) {
      mBodyView.removeAllViews();
    }
  }

  /**
   * Get template's version. Should be called after loadTemplate, return empty
   * string otherwise.
   */
  public String getPageVersion() {
    return mLynxContext == null ? "" : mLynxContext.getPageVersion();
  }

  public void pauseRootLayoutAnimation() {
    if (mLynxUIRender != null) {
      mLynxUIRender.pauseRootLayoutAnimation();
    }
  }

  public void resumeRootLayoutAnimation() {
    if (mLynxUIRender != null) {
      mLynxUIRender.resumeRootLayoutAnimation();
    }
  }

  private LayoutTick createLayoutTickForCurrentStrategy() {
    if (mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI) {
      mViewLayoutTick = new ViewLayoutTick(mBodyView);
      return mViewLayoutTick;
    }
    return new ChoreographerLayoutTick(mLynxContext);
  }

  private TasmPlatformInvoker tasmPlatformInvoker() {
    TasmPlatformInvoker tasmPlatformInvoker;
    if (mTasmPlatformInvoker != null && mTasmPlatformInvoker.get() != null) {
      tasmPlatformInvoker = mTasmPlatformInvoker.get();
      tasmPlatformInvoker.setNativeFacade(mNativeFacade);
    } else {
      tasmPlatformInvoker = new TasmPlatformInvoker(mNativeFacade);
      mTasmPlatformInvoker = new WeakReference<>(tasmPlatformInvoker);
    }
    return tasmPlatformInvoker;
  }

  private void createLynxEngine(final int lastInstanceId) {
    if (!checkIfEnvPrepared()) {
      return;
    }
    ensureViewId();
    if (!mIsDestroyed.compareAndSet(true, false)) {
      return;
    }
    TraceEvent.beginSection(TraceEventDef.TEMPLATE_RENDER_CREATE_TASM);
    LayoutTick layoutTick = createLayoutTickForCurrentStrategy();

    LLog.i(TAG,
        "mEnableGenericResourceFetcher: " + mEnableGenericResourceFetcher + " render: " + this);
    if (mEnableGenericResourceFetcher) {
      mLynxContext.setGenericResourceFetcher(
          mLynxViewConfigProvider.getLynxGenericResourceFetcher());
      mLynxContext.setMediaResourceFetcher(mLynxViewConfigProvider.getLynxMediaResourceFetcher());
      mLynxContext.setTemplateResourceFetcher(
          mLynxViewConfigProvider.getLynxTemplateResourceFetcher());
    }

    mPageLoadListener = new InnerPageLoadListener();
    mGroup = mLynxViewBuilder.getLynxGroup();
    mLoader = new LynxResourceLoader(null, mLynxViewBuilder.fetcher, this,
        mLynxContext.getTemplateResourceFetcher(), mLynxContext.getGenericResourceFetcher());
    mLynxContext.setEnableAutoExpose(mLynxViewConfigProvider.isEnableAutoExpose());
    mNativeFacade = new NativeFacade(mLynxViewBuilder.isEnableJSRuntime(), new TASMCallback());
    DisplayMetrics screenMetrics = mLynxContext.getScreenMetrics();
    long runtimeWrapperPtr = (mRuntime == null) ? 0 : mRuntime.getNativePtr();
    long whiteBoardPtr = (mGroup == null) ? 0 : mGroup.getWhiteBoardPtr();

    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    lynxUIRenderer.onCreateTemplateRenderer(mLynxContext, mPageLoadListener,
        mThreadStrategyForRendering, mLynxViewConfigProvider.getBehaviorRegistry(), layoutTick);

    TasmPlatformInvoker tasmPlatformInvoker = tasmPlatformInvoker();
    boolean enableVSyncAligned = mLynxViewConfigProvider.isEnableVSyncAlignedMessageLoop()
        || LynxEnv.inst().enableVSyncAlignedMessageLoopGlobal();
    setUpMainThreadModuleFactory();
    mNativePtr = nativeCreate(mLogContext.viewId, runtimeWrapperPtr, mNativeFacade,
        mPerformanceController.isEmbeddedMode() ? null : mPerformanceController, mLoader,
        mThreadStrategyForRendering.id(), mLynxViewConfigProvider.isEnableLayoutSafepoint(),
        mLynxViewBuilder.enableLayoutOnly, screenMetrics.widthPixels, screenMetrics.heightPixels,
        screenMetrics.density, LynxEnv.inst().getLocale(), mLynxViewBuilder.isEnableJSRuntime(),
        mLynxViewConfigProvider.isEnableMultiAsyncThread(),
        mLynxViewConfigProvider.isEnablePreUpdateData(), enableVSyncAligned,
        mLynxViewConfigProvider.isEnableAsyncHydration(),
        mGroup != null && mGroup.enableJSGroupThread(), getJSGroupThreadNameIfNeed(),
        tasmPlatformInvoker, whiteBoardPtr, lynxUIRenderer.getUIDelegatePtr(),
        lynxUIRenderer.useInvokeUIMethod(), mLongTaskMonitorEnabled == LynxBooleanOption.FALSE,
        mForceLayoutOnBackgroundThread, mLynxViewConfigProvider.isEnableUnifiedPipeline(),
        mEmbeddedMode, mLogicExecutor != null, mLynxViewBuilder.isDebuggable(),
        mLynxEngineRef == null ? 0 : mLynxEngineRef.getNativePtr(),
        mMainThreadModuleFactory != null ? mMainThreadModuleFactory : null);

    lynxUIRenderer.attachNativeFacade(mNativeFacade);
    lynxUIRenderer.setLynxEngineForPlatformContextRef(mNativePtr);
    if (mEnableNativeLifecycleOptimization) {
      mNativeLifecycle = NATIVE_LIFECYCLE_LOCK_FREE;
    } else {
      mNativeLifecycle = nativeLifecycleCreate();
      mCleanupReference = new CleanupReference(this, new CleanupOnUiThread(mNativeLifecycle), true);
    }
    mLynxContext.setListNodeInfoFetcher(new ListNodeInfoFetcher(this));
    mLynxContext.setEnableVSyncAligned(enableVSyncAligned);
    if (mDevTool != null) {
      mDevTool.onTemplateAssemblerCreated(mNativePtr);
    }

    LynxProviderRegistry providerRegistry = new LynxProviderRegistry();
    for (Map.Entry<String, LynxResourceProvider> global :
        LynxEnv.inst().getResourceProvider().entrySet()) {
      providerRegistry.addLynxResourceProvider(global.getKey(), global.getValue());
    }
    for (Map.Entry<String, LynxResourceProvider> local :
        mLynxRuntimeOptions.getAllResourceProviders()) {
      providerRegistry.addLynxResourceProvider(local.getKey(), local.getValue());
    }
    mLynxContext.setProviderRegistry(providerRegistry);

    mLynxContext.setFontLoader(mLynxViewBuilder.fontLoader);
    mLynxContext.setImageFetcher(mLynxViewBuilder.imageFetcher);
    mLynxContext.setLynxExtraData(mLynxViewBuilder.lynxModuleExtraData);

    mNativeFacade.setLynxContext(mLynxContext);
    int instanceId = nativeGetInstanceId(mNativePtr, mNativeLifecycle);
    if (instanceId >= 0) {
      mLynxContext.setInstanceId(instanceId);
      mPerformanceController.setInstanceId(instanceId);
    }
    if (mBodyView != null) {
      mBodyView.setInstanceId(mLynxContext.getInstanceId());
      mClient.setInstanceId(mLynxContext.getInstanceId());
      mClientV2.setInstanceId(mLynxContext.getInstanceId());
    }

    if (mLynxContext != null && mLynxContext.enableEventReporter()) {
      LynxEventReporter.updateGenericInfo(LynxEventReporter.PROP_NAME_THREAD_MODE,
          mThreadStrategyForRendering.id(), mLynxContext.getInstanceId());
      LynxEventReporter.moveExtraParams(lastInstanceId, mLynxContext.getInstanceId());
    }

    if (null != mLynxContext && mLogicExecutor == null) {
      // lepus module need this module factory to init. when remove lepus module, this
      // module setup will be removed. The factory is required by the JS runtime, so it
      // can only be skipped when both JS runtime and lepus module are disabled.
      if (enableJSRuntime() || mLynxViewBuilder.isEnableLepusModule()) {
        setUpBackgroundThreadModuleFactory();
      }
      // only init LynxRuntime if enableJSRuntime is true.
      if (enableJSRuntime()) {
        mResourceLoader = new LynxResourceLoader(mLynxRuntimeOptions, mLynxViewBuilder.fetcher,
            this, mLynxContext.getTemplateResourceFetcher(),
            mLynxContext.getGenericResourceFetcher());
        if (mRuntime != null) {
          // In LynxbakcgroundRuntime Standalone, we create and init a LynxRuntime without
          // LynxShell. During LynxTemplateRender creation, this runtime is used to create
          // LynxShell. Here we don't need to init the LynxRuntime which is already
          // inited, but we
          // we need to bind it to LynxShell.
          attachPiper(mRuntime, mModuleFactory);

        } else {
          initPiper();
        }
        // extension dependent on piper, should init after piper init.
        setUpExtensionModules();
        if (mDevTool != null) {
          mDevTool.onRegisterModule(mModuleFactory);
        }
        mLynxContext.setJSProxy(mJSProxy);
      }
    }

    mIntersectionObserverManager = new LynxIntersectionObserverManager(mLynxContext, mJSProxy);
    mLynxContext.setIntersectionObserverManager(mIntersectionObserverManager);

    initEngineAndLayoutProxies();

    EventEmitter eventEmitter = new LynxEventEmitter(mEngineProxy);
    eventEmitter.registerEventReporter(mNativeFacade);
    eventEmitter.registerEventFallback(this);
    mLynxContext.setEventEmitter(eventEmitter);

    setThemeInternal(mTheme);

    updateGlobalPropsInternal(globalProps);

    if (mFontScale != 1.0f) {
      nativeSetFontScale(mNativePtr, mNativeLifecycle, mFontScale);
    }
    LynxColorScheme colorScheme = mLynxViewConfigProvider.getColorScheme();
    if (colorScheme != LynxColorScheme.LIGHT) {
      nativeUpdateColorScheme(mNativePtr, mNativeLifecycle, colorScheme.id(), true);
    }
    nativeOnLynxEngineCreated(mNativePtr, lynxUIRenderer().getUIDelegatePtr());

    TraceEvent.endSection(TraceEventDef.TEMPLATE_RENDER_CREATE_TASM);
  }

  private void setUpExtensionModules() {
    Map<String, LynxExtensionModule> modules = mLynxContext.getExtensionModules();
    for (String key : modules.keySet()) {
      LynxExtensionModule module = modules.get(key);
      long delegatePtr = module.getExtensionDelegatePtr();
      if (delegatePtr == 0) {
        LLog.e(TAG, "Fail to get extension delegate");
        continue;
      }
      nativeSetExtensionDelegate(mNativePtr, mNativeLifecycle, delegatePtr);
      module.setUp();
    }
  }

  private void notifyExtensionModulesTemplateLoad(String url) {
    if (!mLynxViewBuilder.isEnableJSRuntime()) {
      LLog.e(TAG, "notifyExtensionModulesTemplateLoad failed, isEnableJSRuntime is false");
      return;
    }
    Map<String, LynxExtensionModule> modules = mLynxContext.getExtensionModules();
    for (String key : modules.keySet()) {
      LynxExtensionModule module = modules.get(key);
      module.onTemplateLoad(url);
    }
  }

  private void init(Context context) {
    TraceEvent.beginSection(TraceEventDef.TEMPLATE_RENDER_INIT_WITH_CONTEXT);
    reload = false;
    mHasPageStart = false;
    mHasDestroy = false;
    mDestroying = false;
    mLynxContext.setImageInterceptor(mClient); // for compatible with the old ImageInterceptor
    // TODO(zhoupeng.z): Currently the LynxViewClient in LynxContext is only used to
    // report errors,
    // make it compatible with LynxViewClientV2
    mLynxContext.setLynxViewClient(mClient);
    mLynxContext.setLynxViewClientV2(mClientV2);

    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    lynxUIRenderer.onInitLynxTemplateRender(mLynxContext,
        mLynxViewConfigProvider.getBehaviorRegistry(), mBodyView, mLongTaskMonitorEnabled);
    if (LynxEnv.inst().isLynxDebugEnabled()) {
      // TODO(zhoupeng.z): DevTool should accept UIBodyView
      if (mRuntime != null) {
        mDevTool = mRuntime.getDevtool();
        mDevTool.attach(getLynxView(), this);
      } else {
        mDevTool = new LynxDevtool(getLynxView(), this, mLynxViewConfigProvider.isDebuggable());
      }
      mDevTool.attachLynxUIOwner(lynxUIRenderer.lynxUIOwner());
      WeakReference<LynxTemplateRender> mWeakRef = new WeakReference<>(this);
    }

    createLynxEngine(LynxEventReporter.INSTANCE_ID_UNKNOWN);

    if (context == null) {
      // Disable UIFlush before attaching lynxView
      lynxUIRenderer.setContextFree(true);
      setEnableUIFlush(false);
    }

    TraceEvent.endSection(TraceEventDef.TEMPLATE_RENDER_INIT_WITH_CONTEXT);
  }

  /**
   * Render template with url from remote through template provider.
   *
   * @param templateUrl
   * @param templateData
   */
  public void renderTemplateUrl(@NonNull String templateUrl, final TemplateData templateData) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setUrl(templateUrl);
    metaBuilder.setInitialData(templateData);
    loadTemplate(metaBuilder.build());
  }

  public void renderTemplateUrl(@NonNull String templateUrl, final String jsonData) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setUrl(templateUrl);
    metaBuilder.setInitialData(TemplateData.fromString(jsonData));
    loadTemplate(metaBuilder.build());
  }

  public void renderTemplateUrl(@NonNull String templateUrl, final Map<String, Object> data) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setUrl(templateUrl);
    metaBuilder.setInitialData(TemplateData.fromMap(data));
    loadTemplate(metaBuilder.build());
  }

  public void renderSSRUrl(@NonNull String ssrUrl, final Map<String, Object> injectedData) {
    renderSSRUrlInternal(
        ssrUrl, new InnerSSRLoadedCallback(ssrUrl, TemplateData.fromMap(injectedData)));
  }

  public void renderSSRUrl(@NonNull String ssrUrl, final TemplateData templateData) {
    renderSSRUrlInternal(ssrUrl, new InnerSSRLoadedCallback(ssrUrl, templateData));
  }

  // only for ssr hydrate.
  private void onLoadTemplateFromSSRPage() {
    if (mSSRHelper != null && mSSRHelper.isHydrateStarted()) {
      reload = false;
      mSSRHelper.onHydrateExecuting();
    }
  }

  public void ssrHydrateUrl(@NonNull String hydrateUrl, final Map<String, Object> data) {
    if (mSSRHelper != null && mSSRHelper.isHydratePending()) {
      mSSRHelper.onHydrateStart();
    }
    renderTemplateUrl(hydrateUrl, data);
  }

  public void ssrHydrateUrl(@NonNull String hydrateUrl, final TemplateData data) {
    if (mSSRHelper != null && mSSRHelper.isHydratePending()) {
      mSSRHelper.onHydrateStart();
    }
    renderTemplateUrl(hydrateUrl, data);
  }

  public JSModule getJSModule(String module) {
    if (mLynxContext != null) {
      return mLynxContext.getJSModule(module);
    }
    return null;
  }

  public void sendGlobalEvent(String name, JavaOnlyArray params) {
    // When SSR hydrate status is pending、beginning or failed, a global event will
    // be sent to SSR
    // runtime to be consumed. But this global event will also be cached so that
    // when runtimeReady
    // it behaves as normal global event.
    JavaOnlyArray finalParams = params;
    if (mSSRHelper != null && mSSRHelper.shouldSendEventToSSR()) {
      // Send global event to SSR
      if (checkIfEnvPrepared() && mNativePtr != 0) {
        ByteBuffer buffer = LepusBuffer.INSTANCE.encodeMessage(params);
        nativeSendSsrGlobalEvent(
            mNativePtr, mNativeLifecycle, name, buffer, buffer == null ? 0 : buffer.position());
      }
      // process params
      finalParams = mSSRHelper.processEventParams(params);
    }

    LynxContext context = mLynxContext;
    if (checkIfEnvPrepared() && context != null) {
      context.sendGlobalEvent(name, finalParams);
    } else {
      LLog.e(TAG, "sendGlobalEvent error, can't get GlobalEventEmitter in " + this.toString());
    }
    context = mLynxContext;
    if (context != null && context.isEmbeddedModeOn()) {
      JavaOnlyMap args = new JavaOnlyMap();
      args.putString(DefaultLogicExecutor.EVENT_METHOD, DefaultLogicExecutor.GLOBAL_EVENT_METHOD);
      args.putString(DefaultLogicExecutor.GLOBAL_EVENT_NAME, name);
      args.putArray(DefaultLogicExecutor.GLOBAL_EVENT_PARAMS, finalParams);
      onLynxEvent(args);
    }
  }

  public void sendGlobalEventToLepus(String name, List<Object> params) {
    if (checkIfEnvPrepared() && mNativePtr != 0) {
      ByteBuffer buffer = LepusBuffer.INSTANCE.encodeMessage(params);
      nativeSendGlobalEventToLepus(
          mNativePtr, mNativeLifecycle, name, buffer, buffer == null ? 0 : buffer.position());
    } else {
      LLog.e(TAG, "sendGlobalEventToLepus error, Env not prepared in " + this.toString());
    }
  }

  public void triggerEventBus(String name, List<Object> params) {
    if (checkIfEnvPrepared() && mNativePtr != 0) {
      ByteBuffer buffer = LepusBuffer.INSTANCE.encodeMessage(params);
      nativeTriggerEventBus(
          mNativePtr, mNativeLifecycle, name, buffer, buffer == null ? 0 : buffer.position());
    } else {
      LLog.e(TAG, "triggerEventBus error, Env not prepared in " + this.toString());
    }
  }

  public void updateGlobalProps(TemplateData props) {
    LLog.d(TAG, "updateGlobalProps with url: " + getTemplateUrl());
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_SET_GLOBAL_PROPS);
    if (checkIfEnvPrepared() && (mNativePtr != 0) && props != null) {
      internalMergeGlobalPropsSafely(props);
      updateGlobalPropsInternal(globalProps);
    }
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_SET_GLOBAL_PROPS);
  }

  private void renderSSRUrlInternal(@NonNull String templateUrl, InnerSSRLoadedCallback callback) {
    if (!checkIfEnvPrepared()) {
      onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_ENV_NOT_READY,
          "LynxEnv has not been prepared successfully!");
      return;
    }
    onTraceEventBegin("LynxTemplateRender.renderSSRUrlInternal");
    String[] urls = processUrl(templateUrl);
    setUrl(urls[0]);
    updateGenericInfoURL(urls[0]);
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
    LynxTemplateResourceFetcher templateFetcher = mLynxContext.getTemplateResourceFetcher();
    if (templateFetcher != null) {
      LynxResourceRequest request = new LynxResourceRequest(
          templateUrl, LynxResourceRequest.LynxResourceType.LynxResourceTypeTemplate);
      templateFetcher.fetchSSRData(request, new LynxResourceCallback<byte[]>() {
        @Override
        public void onResponse(LynxResourceResponse<byte[]> response) {
          switch (response.getState()) {
            case SUCCESS:
              callback.onSuccess(response.getData());
              break;
            case FAILED:
              callback.onFailed(response.getError().getMessage());
              break;
          }
        }
      });
    } else {
      legacyLoadTemplateWithProvider(templateUrl, callback);
    }
    onTraceEventEnd("LynxTemplateRender.renderSSRUrlInternal");
  }

  private void renderTemplateUrlInternal(
      @NonNull String templateUrl, InnerLoadedCallback callback) {
    if (!checkIfEnvPrepared()) {
      onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_ENV_NOT_READY,
          "LynxEnv has not been prepared successfully!");
      return;
    }
    onTraceEventBegin("LynxTemplateRender.renderTemplate");
    if (templateUrl != null) {
      String[] urls = processUrl(templateUrl);

      if (mDevTool != null) {
        TemplateData initialData =
            callback.metaData != null ? callback.metaData.initialData : callback.mTemplateData;
        mDevTool.onLoadFromURL(urls[0], urls[1], initialData, callback.mData, callback.mJsonData);
      }
    }

    if (mLynxContext == null) {
      LLog.e(TAG, "renderTemplate error, can't get LynxContext in " + this.toString());
      return;
    }

    if (mLynxViewGroup != null && mLynxViewGroup.getLynxTemplateResourceFetcher() != null) {
      // if we have attached to a LynxViewGroup, use it to fetch template
      loadTemplateWithLynxViewGroup(callback);
    } else if (mLynxContext.getTemplateResourceFetcher() != null) {
      loadTemplateWithGenericResourceFetcher(templateUrl, callback);
    } else {
      legacyLoadTemplateWithProvider(templateUrl, callback);
    }
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
    onTraceEventEnd("LynxTemplateRender.renderTemplate");
  }

  private void loadTemplateWithLynxViewGroup(InnerLoadedCallback callback) {
    mLynxViewGroup.fetchTemplateBundle(resp -> {
      switch (resp.getState()) {
        case SUCCESS:
          TemplateBundle bundle = resp.getData();
          callback.onSuccess(bundle);
          break;
        case FAILED:
          callback.onFailed(resp.getError().getMessage());
          break;
      }
    });
  }

  private void loadTemplateWithGenericResourceFetcher(
      @NonNull String templateUrl, InnerLoadedCallback callback) {
    LynxTemplateResourceFetcher templateFetcher = mLynxContext.getTemplateResourceFetcher();
    if (templateFetcher != null) {
      LynxResourceRequest request = new LynxResourceRequest(
          templateUrl, LynxResourceRequest.LynxResourceType.LynxResourceTypeTemplate);
      templateFetcher.fetchTemplate(request, response -> {
        switch (response.getState()) {
          case SUCCESS:
            TemplateBundle templateBundle = response.getData().getTemplateBundle();
            if (templateBundle != null && templateBundle.isValid()) {
              callback.onSuccess(templateBundle);
            } else if (response.getData().getResourceHandle() != null) {
              callback.onSuccess(response.getData().getResourceHandle());
            } else if (response.getData().getTemplateBuffer() != null) {
              callback.onSuccess(response.getData().getTemplateBuffer());
            } else {
              callback.onSuccess(response.getData().getTemplateBinary());
            }
            break;
          case FAILED:
            callback.onFailed(response.getError().getMessage());
            break;
          default:
            break;
        }
      });
    }
  }

  private void legacyLoadTemplateWithProvider(
      @NonNull String templateUrl, AbsTemplateProvider.Callback callback) {
    if (TextUtils.isEmpty(templateUrl)) {
      onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE,
          TAG + " template url is null or TemplateProvider is not init");
      return;
    }
    dispatchOnPageStart(mUrl);
    mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_START, null);
    mTemplateProvider.loadTemplate(mUrl, callback);
  }

  private boolean checkIfEnvPrepared() {
    return mHasEnvPrepared;
  }

  private synchronized void ensureViewId() {
    if (mLogContext.viewId != LynxLogContext.UNAVAILABLE_ID
        || !LynxEnv.inst().isNativeLibraryLoaded()) {
      return;
    }
    mLogContext = new LynxLogContext(
        nativeGenerateViewId(), LynxLogContext.UNAVAILABLE_ID, LynxLogContext.UNAVAILABLE_ID);
  }

  LynxLogContext getLogContextSnapshot() {
    return mLogContext;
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
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setBinaryData(template);
    metaBuilder.setInitialData(templateData);
    metaBuilder.setUrl(baseUrl);
    loadTemplate(metaBuilder.build());
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
  }

  public void renderTemplateWithBaseUrl(byte[] template, Map<String, Object> data, String baseUrl) {
    TemplateData templateData = TemplateData.fromMap(data);
    templateData.markReadOnly();
    renderTemplateWithBaseUrl(template, templateData, baseUrl);
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
  }

  public void renderTemplateWithBaseUrl(byte[] template, String stringData, String baseUrl) {
    TemplateData templateData = TemplateData.fromString(stringData);
    templateData.markReadOnly();
    setUrl(baseUrl);
    renderTemplateWithBaseUrl(template, templateData, baseUrl);
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
  }

  public void ssrHydrateWithBaseUrl(
      @NonNull byte[] template, final Map<String, Object> data, @NonNull String hydrateUrl) {
    if (mSSRHelper != null && mSSRHelper.isHydratePending()) {
      mSSRHelper.onHydrateStart();
    }
    renderTemplateWithBaseUrl(template, data, hydrateUrl);
  }

  public void ssrHydrateWithBaseUrl(
      @NonNull byte[] template, final TemplateData data, @NonNull String hydrateUrl) {
    if (mSSRHelper != null && mSSRHelper.isHydratePending()) {
      mSSRHelper.onHydrateStart();
    }
    renderTemplateWithBaseUrl(template, data, hydrateUrl);
  }

  private void setUrl(String url) {
    if (TextUtils.isEmpty(url)) {
      return;
    }
    mUrl = url;
    LynxEnv.inst().setLastUrl(mUrl);
    if (mLynxContext != null) {
      mLynxContext.setTemplateUrl(mUrl);
    }
    notifyExtensionModulesTemplateLoad(url);
  }

  private void prepareLynxEngineIfNeeded() {
    if (!checkIfEnvPrepared()) {
      onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_ENV_NOT_READY,
          "LynxEnv has not been prepared successfully!");
      return;
    }

    if (mSSRHelper != null) {
      onLoadTemplateFromSSRPage();
    }

    mWillContentSizeChange = true;
    if (mNativePtr != 0) {
      nativeMarkDirty(mNativePtr, mNativeLifecycle);
    }
    // client will return perf
    reloadAndInit();

    // Update the url info to generic info after the shell is rebuilt, because the
    // rebuilt shell
    // generates a new instance ID.
    updateGenericInfoURL(mUrl);
    if (mNativeFacade != null) {
      mNativeFacade.setTemplateLoadClient(mClient);
      dispatchOnPageStart(mUrl);
      // TODO(zhoumingsong.smile) move attachToDebugBridge to dispatchOnPageStart
      // Due to lynxDevTool UI session limitations, we cannot do this yet
      if (mDevTool != null) {
        mDevTool.attachToDebugBridge(mUrl);
      }
    }
  }

  private void updateGenericInfoURL(String url) {
    if (mLynxContext == null) {
      return;
    }
    int instanceId = mLynxContext.getInstanceId();
    HashMap<String, Object> propMap = new HashMap<String, Object>();
    propMap.put(LynxEventReporter.PROP_NAME_THREAD_MODE, mThreadStrategyForRendering.id());
    if (url != null) {
      propMap.put(LynxEventReporter.PROP_NAME_URL, url);
      // TODO(kechenglong): Remove relative_path.
      propMap.put(LynxEventReporter.PROP_NAME_RELATIVE_PATH, url);
      if (!mLynxContext.isEmbeddedModeOn() && mReportHelper != null) {
        mReportHelper.reportLynxCrashContext(LynxInfoReportHelper.KEY_LAST_LYNX_URL, url);
      }
    }
    LynxEventReporter.updateGenericInfo(propMap, instanceId);
  }

  public void renderTemplate(final byte[] template, final Map<String, Object> initData) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setBinaryData(template);
    TemplateData initialData = TemplateData.fromMap(initData);
    initialData.markReadOnly();
    metaBuilder.setInitialData(initialData);
    loadTemplate(metaBuilder.build());
  }

  public void renderTemplate(final byte[] template, final TemplateData templateData) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setBinaryData(template);
    metaBuilder.setInitialData(templateData);
    loadTemplate(metaBuilder.build());
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void renderTemplateBundle(
      final TemplateBundle bundle, final TemplateData templateData, String baseUrl) {
    LynxLoadMeta.Builder metaBuilder = new LynxLoadMeta.Builder();
    metaBuilder.setTemplateBundle(bundle);
    metaBuilder.setInitialData(templateData);
    metaBuilder.setUrl(baseUrl);
    loadTemplate(metaBuilder.build());
  }

  /**
   * Load LynxTemplate with a wrapped load metaInfo data structure
   * Load metaInfo data structure contains a pre-decoded template.js/lynx initData
   *
   * @param metaData LynxLoadMeta data structure
   */
  @AnyThread
  public void loadTemplate(final LynxLoadMeta metaData) {
    loadTemplate(metaData, null, false);
  }

  private void loadTemplate(final LynxLoadMeta metaData,
      @Nullable final LynxResourceHandle retainedHandle, final boolean ownsRetainedHandle) {
    if (mHasDestroy) {
      if (ownsRetainedHandle && retainedHandle != null) {
        retainedHandle.invalidate();
      }
      return;
    }
    String eventName = "LynxTemplateRender.loadTemplateWithMeta";
    onTraceEventBegin(eventName);
    if ((!mAsyncRender || reload) && !UIThreadUtils.isOnUiThread()) {
      // Acquire independent ownership only before an asynchronous thread handoff.
      final LynxResourceHandle asyncHandle = ownsRetainedHandle
          ? retainedHandle
          : (!metaData.isBundleValid() && metaData.resourceHandle != null
                  ? metaData.resourceHandle.retain()
                  : null);
      UIThreadUtils.runOnUiThread(new Runnable() {
        @Override
        public void run() {
          loadTemplate(metaData, asyncHandle, asyncHandle != null);
        }
      });
      onTraceEventEnd(eventName);
      return;
    }

    LynxResourceHandle activeHandle = ownsRetainedHandle
        ? retainedHandle
        : (!metaData.isBundleValid() ? metaData.resourceHandle : null);
    try {
      if (activeHandle != null && metaData.getLoadMode() == LynxLoadMode.RENDER_SSR) {
        onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE,
            "Resource handles contain templates, not SSR data");
        return;
      }
      // Static-page direct data has no standard-data fallback, so a failed preparation must stop
      // this load.
      boolean isLoadPreparationSuccessful = prepareStaticPageLoad(metaData);
      if (!isLoadPreparationSuccessful) {
        return;
      }

      if (metaData.getLoadMode() == LynxLoadMode.PRE_PAINTING) {
        if (mBodyView != null) {
          mBodyView.setShouldInterceptRequestLayout(true);
        }
        mLynxContext.setInPreLoad(true);
      }

      if (metaData.getLoadMode() == LynxLoadMode.RENDER_SSR) {
        renderSSRWithMetaData(metaData);
        return;
      }

      if (mSSRHelper != null && mSSRHelper.isHydratePending()
          && metaData.getLoadMode() == LynxLoadMode.HYDRATE_SSR) {
        mSSRHelper.onHydrateStart();
      }

      TimingOption timingOption = TimingOption.createTimingOption(TimingConstants.LOAD_BUNDLE,
          TimingConstants.LOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());
      if (mPerformanceController.isEmbeddedMode()) {
        mPerformanceController.markTiming(TimingConstants.LOAD_BUNDLE_START, null);
      }
      setUrl(metaData.getUrl());
      renderWithLoadMeta(metaData, timingOption, activeHandle);
      LLog.i(TAG, formatLynxMessage("renderTemplate"));
      if (mStaticPageHost == null && metaData.initialData != null) {
        postRenderOrUpdateData(metaData.initialData);
      }
    } finally {
      if (ownsRetainedHandle && retainedHandle != null) {
        retainedHandle.invalidate();
      }
      onTraceEventEnd(eventName);
    }
  }

  @AnyThread
  void loadLynxML(final String source, final String url, final TemplateData initialData) {
    if (mHasDestroy || source == null || url == null) {
      return;
    }
    String eventName = "LynxTemplateRender.loadLynxML";
    onTraceEventBegin(eventName);
    if ((!mAsyncRender || reload) && !UIThreadUtils.isOnUiThread()) {
      UIThreadUtils.runOnUiThread(new Runnable() {
        @Override
        public void run() {
          loadLynxML(source, url, initialData);
        }
      });
      onTraceEventEnd(eventName);
      return;
    }

    TimingOption timingOption = TimingOption.createTimingOption(TimingConstants.LOAD_BUNDLE,
        TimingConstants.LOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());
    if (mPerformanceController.isEmbeddedMode()) {
      mPerformanceController.markTiming(TimingConstants.LOAD_BUNDLE_START, null);
    }
    setUrl(url);
    renderLynxML(source, url, initialData, timingOption);
    LLog.i(TAG, formatLynxMessage("renderLynxML"));
    if (initialData != null) {
      postRenderOrUpdateData(initialData);
    }
    onTraceEventEnd(eventName);
  }

  // init lynxEngine with info in LynxLoadMeta
  private void initLynxEngineWithLoadMeta(LynxLoadMeta loadMeta) {
    if (mNativePtr != 0) {
      if (loadMeta.enableProcessLayout()) {
        setEnableUIFlush(false);
      }

      // Inject platform config
      Map<String, String> lynxViewConfig = loadMeta.lynxViewConfig;
      if (lynxViewConfig == null || lynxViewConfig.isEmpty()) {
        // Default platform config from LynxView Builder.
        lynxViewConfig = mOriginLynxViewConfig;
      }

      if (lynxViewConfig != null) {
        String platformConfig =
            lynxViewConfig.get(LynxViewBuilderProperty.PLATFORM_CONFIG.getKey());
        if (platformConfig != null) {
          nativeSetPlatformConfig(mNativePtr, mNativeLifecycle, platformConfig);
        }
      }

      if (mStaticPageHost == null) {
        // update GlobalProps, take globalProps in lynxViewGroup into consideration
        if (mLynxViewGroup != null) {
          this.updateGlobalProps(mLynxViewGroup.getGlobalProps());
        }
        if (loadMeta.isGlobalPropsValid()) {
          this.updateGlobalProps(loadMeta.getGlobalProps());
        }
      }
    }
  }

  private boolean tryRenderByReuseLynxRender(TemplateData data) {
    String eventName = "LynxTemplateRender.tryRenderByReuseLynxRender";
    onTraceEventBegin(eventName);
    if (mLynxEngineRef == null) {
      tryReuseLynxEngineFromPool();
      if (mLynxEngineRef != null) {
        LLog.i(TAG, "call nativeReattachLynxEngineWrapper." + this);
        nativeReattachLynxEngineWrapper(mNativePtr, mNativeLifecycle, mLynxEngineRef.getNativePtr(),
            mEngineProxy != null ? mEngineProxy.getNativePtr() : 0);
        updateGenericInfoURL(mUrl);
        if (mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI
            && mThreadStrategyForRendering != mLynxEngineRef.getThreadStrategy()) {
          attachEngineToUIThread();
        }
        if ((mBodyView instanceof LynxView) && getLynxView() != null
            && getLynxView().getCurrentWidthMeasureSpec() >= 0
            && getLynxView().getCurrentHeightMeasureSpec() >= 0) {
          updateViewport(getLynxView().getCurrentWidthMeasureSpec(),
              getLynxView().getCurrentHeightMeasureSpec(), false);
        }
        dispatchOnPageStart(mUrl);
        updateData(data, true);
        onTraceEventEnd(eventName);
        return true;
      }
      fallbackNewEngine(false);
    } else if (mLynxEngineRef.hasLoaded()) {
      if ((mBodyView instanceof LynxView) && getLynxView() != null
          && getLynxView().getCurrentWidthMeasureSpec() >= 0
          && getLynxView().getCurrentHeightMeasureSpec() >= 0) {
        updateViewport(getLynxView().getCurrentWidthMeasureSpec(),
            getLynxView().getCurrentHeightMeasureSpec(), false);
      }
      updateGenericInfoURL(mUrl);
      dispatchOnPageStart(mUrl);
      updateData(data, true);
      onTraceEventEnd(eventName);
      return true;
    }
    onTraceEventEnd(eventName);
    return false;
  }

  private void renderLynxML(
      String source, String url, TemplateData initialData, TimingOption timingOption) {
    if (mLynxContext == null) {
      LLog.e(TAG, "renderLynxML with null LynxContext");
      return;
    }

    if (mLynxContext.isEmbeddedModeOn() && getLynxView() != null && (mBodyView instanceof LynxView)
        && getLynxView().getCurrentWidthMeasureSpec() >= 0
        && getLynxView().getCurrentHeightMeasureSpec() >= 0) {
      updateViewport(getLynxView().getCurrentWidthMeasureSpec(),
          getLynxView().getCurrentHeightMeasureSpec(), false);
    }

    prepareLynxEngineIfNeeded();
    loadLynxMLInternal(source, initialData, url, new TASMCallback(), timingOption);
  }

  private void renderWithLoadMeta(final LynxLoadMeta metaData, TimingOption timingOption,
      @Nullable LynxResourceHandle retainedHandle) {
    LynxLoadMode loadMode = metaData.loadMode;
    boolean isPrePainting =
        LynxLoadMode.PRE_PAINTING == loadMode || LynxLoadMode.PRE_PAINTING_DRAW == loadMode;

    if (mLynxContext == null) {
      LLog.e(TAG, "renderWithLoadMeta with null LynxContext");
      return;
    }

    if (mLogicExecutor != null && metaData.getInitialData() != null) {
      metaData.getInitialData().setEnableJSData(false);
      mTemplateData.updateWithTemplateData(metaData.getInitialData());
    }

    if (mEnableReuseEngine || mEnableCacheEngine) {
      if (tryRenderByReuseLynxRender(metaData.initialData)) {
        return;
      }
    }

    if (mLynxContext.isEmbeddedModeOn() && getLynxView() != null && (mBodyView instanceof LynxView)
        && getLynxView().getCurrentWidthMeasureSpec() >= 0
        && getLynxView().getCurrentHeightMeasureSpec() >= 0) {
      updateViewport(getLynxView().getCurrentWidthMeasureSpec(),
          getLynxView().getCurrentHeightMeasureSpec(), false);
    }

    TemplateBundle selectedBundle = metaData.isBundleValid() ? metaData.bundle : null;
    if (selectedBundle == null && retainedHandle == null && metaData.resourceHandle == null
        && mTemplateBundle != null && mTemplateBundle.isValid()) {
      selectedBundle = mTemplateBundle;
    }
    if (selectedBundle != null) {
      if (mEnableReuseEngine) {
        mEmbeddedPipelineCounter.incrementAndGet();
      }

      TemplateBundle bundle = selectedBundle;
      if (mDevTool != null) {
        mDevTool.onLoadFromBundle(bundle, metaData.initialData, metaData.url);
      }
      this.prepareLynxEngineIfNeeded();
      this.initLynxEngineWithLoadMeta(metaData);
      boolean enableDumpElementTree = metaData.enableDumpElementTree();
      LLog.i(TAG,
          "LoadMeta with bundle, pre-painting: " + isPrePainting
              + " ,pre-painting with draw:" + (LynxLoadMode.PRE_PAINTING_DRAW == loadMode)
              + " enableDumpElementTree: " + enableDumpElementTree);
      loadTemplateBundle(bundle, metaData.url, metaData.initialData, isPrePainting,
          metaData.loadOptions, new TASMCallback(), timingOption);
    } else if (retainedHandle != null) {
      if (mEnableReuseEngine) {
        mEmbeddedPipelineCounter.incrementAndGet();
      }
      String effectiveUrl = metaData.url != null ? metaData.url : retainedHandle.getFilePath();
      if (mDevTool != null) {
        byte[] devToolBytes = retainedHandle.readAllBytes();
        if (devToolBytes != null) {
          mDevTool.onLoadFromLocalFile(devToolBytes, metaData.initialData, effectiveUrl);
        }
      }
      this.prepareLynxEngineIfNeeded();
      this.initLynxEngineWithLoadMeta(metaData);
      boolean enableRecycleTemplateBundle = metaData.enableRecycleTemplateBundle();
      LLog.i(TAG,
          "LoadMeta with ResourceHandle, pre-painting: " + isPrePainting
              + " ,pre-painting with draw:" + (LynxLoadMode.PRE_PAINTING_DRAW == loadMode)
              + " enableRecycleTemplateBundle: " + enableRecycleTemplateBundle);
      nativeLoadTemplate(effectiveUrl != null ? effectiveUrl : "", null, null, retainedHandle,
          isPrePainting, enableRecycleTemplateBundle, metaData.initialData, metaData.loadOptions,
          timingOption, new TASMCallback());
    } else if (metaData.isByteBufferValid()) {
      if (mEnableReuseEngine) {
        mEmbeddedPipelineCounter.incrementAndGet();
      }
      this.prepareLynxEngineIfNeeded();
      this.initLynxEngineWithLoadMeta(metaData);
      boolean enableRecycleTemplateBundle = metaData.enableRecycleTemplateBundle();
      LLog.i(TAG,
          "LoadMeta with ByteBuffer, pre-painting: " + isPrePainting
              + " ,pre-painting with draw:" + (LynxLoadMode.PRE_PAINTING_DRAW == loadMode)
              + " enableRecycleTemplateBundle: " + enableRecycleTemplateBundle);
      loadTemplateByteBuffer(metaData.byteBuffer, metaData.initialData, metaData.url, isPrePainting,
          metaData.loadOptions, enableRecycleTemplateBundle, new TASMCallback(), timingOption);
    } else if (metaData.isBinaryValid()) {
      if (mEnableReuseEngine) {
        mEmbeddedPipelineCounter.incrementAndGet();
      }
      if (mDevTool != null) {
        mDevTool.onLoadFromLocalFile(metaData.binaryData, metaData.initialData, metaData.url);
      }
      this.prepareLynxEngineIfNeeded();
      this.initLynxEngineWithLoadMeta(metaData);
      boolean enableRecycleTemplateBundle = metaData.enableRecycleTemplateBundle();
      LLog.i(TAG,
          "LoadMeta with binary, pre-painting: " + isPrePainting
              + " ,pre-painting with draw:" + (LynxLoadMode.PRE_PAINTING_DRAW == loadMode)
              + " enableRecycleTemplateBundle: " + enableRecycleTemplateBundle);
      loadTemplate(metaData.binaryData, metaData.initialData, metaData.url, isPrePainting,
          enableRecycleTemplateBundle, new TASMCallback(), timingOption);
    } else {
      LLog.i(TAG,
          "LoadMeta with url, pre-painting: " + isPrePainting + " ,pre-painting with draw:"
              + (LynxLoadMode.PRE_PAINTING_DRAW == loadMode) + " url: " + metaData.url);
      renderTemplateUrlInternal(metaData.url, new InnerLoadedCallback(metaData.url, metaData));
    }
  }

  private void renderSSRWithMetaData(final LynxLoadMeta metaData) {
    if (metaData.isBinaryValid()) {
      renderSSR(metaData.binaryData, metaData.url, metaData.initialData);
    } else if (!metaData.url.isEmpty()) {
      renderSSRUrlInternal(
          metaData.url, new InnerSSRLoadedCallback(metaData.url, metaData.initialData));
    } else {
      LLog.e(TAG, "SSR rendering failed: Binary data is invalid or URL is empty.");
    }
  }

  public void renderSSR(final byte[] ssr, final String url, final TemplateData templateData) {
    if (mHasDestroy) {
      return;
    }
    if (mDevTool != null) {
      mDevTool.onLoadFromLocalFile(ssr, templateData, url);
    }
    if ((!mAsyncRender || reload) && !UIThreadUtils.isOnUiThread()) {
      UIThreadUtils.runOnUiThread(new Runnable() {
        @Override
        public void run() {
          renderSSR(ssr, url, templateData);
        }
      });
      return;
    }
    prepareForRenderSSR(ssr, url);
    if (mNativePtr != 0) {
      loadSSRData(url, ssr, templateData, new TASMCallback());
    }
    postRenderOrUpdateData(templateData);
  }

  public void renderSSR(final byte[] ssr, final String url, final Map<String, Object> data) {
    TemplateData templateData = TemplateData.fromMap(data);
    templateData.markReadOnly();
    renderSSR(ssr, url, templateData);
  }

  public void prepareForRenderSSR(final byte[] ssr, final String url) {
    setUrl(url);
    updateGenericInfoURL(url);
    LLog.i(TAG, formatLynxMessage("renderTemplate"));
    if (!checkIfEnvPrepared()) {
      onErrorOccurred(
          LynxSubErrorCode.E_SSR_LOAD_UNINITIALIZED, "LynxEnv has not been prepared successfully!");
      return;
    }

    mWillContentSizeChange = true;
    if (mNativePtr != 0) {
      nativeMarkDirty(mNativePtr, mNativeLifecycle);
    }

    reloadAndInit();
    // waiting for hydrate

    mSSRHelper = new LynxSSRHelper();
    mSSRHelper.onLoadSSRDataStart();
    if (mLynxContext != null && mLynxContext.enableEventReporter()) {
      LynxEventReporter.updateGenericInfo(
          LynxEventReporter.PROP_NAME_ENABLE_SSR, true, mLynxContext.getInstanceId());
    }
    if (mNativePtr != 0) {
      nativeSetSSRTimingData(mNativePtr, mNativeLifecycle, url, ssr.length);
    }
  }

  @Nullable
  public String getTemplateUrl() {
    return mUrl == null ? "" : mUrl;
  }

  public void setTheme(LynxTheme theme) {
    if (theme == null) {
      return;
    }

    if (mTheme == null) {
      mTheme = theme;
    } else {
      mTheme.replaceWithTheme(theme);
    }

    if (!checkIfEnvPrepared() || (mNativePtr == 0)) {
      return;
    }

    setThemeInternal(theme);
  }

  public void setTheme(@NonNull ByteBuffer rawTheme) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      return;
    }

    nativeUpdateConfig(mNativePtr, mNativeLifecycle, rawTheme, rawTheme.position());
  }

  public LynxTheme getTheme() {
    return mTheme;
  }

  public void updateData(String json, String processorName) {
    TemplateData templateData = TemplateData.fromString(json);
    templateData.markState(processorName);
    templateData.markReadOnly();
    this.updateData(templateData, false);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public TemplateData getTemplateData() {
    return mTemplateData.shallowClone();
  }

  public void updateMetaData(LynxUpdateMeta meta) {
    LynxContext context = mLynxContext;
    if (context == null) {
      return;
    }
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_UPDATE_META_DATE);
    if (context.isEmbeddedModeOn()) {
      mPerformanceController.markTiming(
          com.lynx.tasm.performance.timing.TimingConstants.UPDATE_DATA_START, "");
    }
    TemplateData data = meta.getUpdatedData();
    TemplateData updatedGlobalPropsInput = meta.getUpdatedGlobalProps();
    if (shouldHandleStaticPageMetaData(data, updatedGlobalPropsInput)) {
      handleStaticPageMetaData(data, updatedGlobalPropsInput);
      onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_UPDATE_META_DATE);
      return;
    }
    if (mLynxContext != null && mLogicExecutor != null && data != null) {
      data.setEnableJSData(false);
      mTemplateData.updateWithTemplateData(data);
    }

    if (data != null && mDevTool != null) {
      mDevTool.onTemplateDataChanged(data);
    }

    if (mEnableReuseEngine) {
      if (mLynxEngineRef == null) {
        tryReuseLynxEngineFromPool();
        if (mLynxEngineRef == null) {
          fallbackNewEngine(false);
          renderTemplateBundle(mTemplateBundle, mTemplateData, mUrl);
          onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_UPDATE_META_DATE);
          return;
        } else {
          LLog.i(TAG, "call nativeReattachLynxEngineWrapper");
          nativeReattachLynxEngineWrapper(mNativePtr, mNativeLifecycle,
              mLynxEngineRef.getNativePtr(),
              mEngineProxy != null ? mEngineProxy.getNativePtr() : 0);
          if (mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI
              && mThreadStrategyForRendering != mLynxEngineRef.getThreadStrategy()) {
            attachEngineToUIThread();
          }
        }
      }
      mEmbeddedPipelineCounter.incrementAndGet();
    }

    if (context.isInPreLoad()) {
      LLog.i(TAG, "updateData after pre load, url:" + mUrl);
      if (mBodyView != null) {
        mBodyView.setShouldInterceptRequestLayout(false);
      }
      context.setInPreLoad(false);
    }

    TemplateData updatedGlobalProps = null;
    if (updatedGlobalPropsInput != null) {
      // globalProps in merged in platform.
      // if passing globalProps is nil means globalProps should not be updated, pass
      // nil downwards.
      // if passing globalProps is not nil means globalProps should be updated, pass
      // merged
      // globalProps downwards.
      internalMergeGlobalPropsSafely(updatedGlobalPropsInput);
      updatedGlobalProps = globalProps;
    }
    if (mNativePtr != 0) {
      updateMetaDataInternal(data, updatedGlobalProps);
    }
    postRenderOrUpdateData(data);
    postRenderOrUpdateData(updatedGlobalProps);
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_UPDATE_META_DATE);
  }

  private boolean shouldHandleStaticPageMetaData(
      @Nullable TemplateData data, @Nullable TemplateData globalPropsUpdate) {
    return mStaticPageHost != null || TemplateData.isForStaticPage(data)
        || TemplateData.isForStaticPage(globalPropsUpdate);
  }

  private void handleStaticPageMetaData(
      @Nullable TemplateData data, @Nullable TemplateData globalPropsUpdate) {
    synchronized (this) {
      if (mHasDestroy || mDestroying) {
        return;
      }
      if ((data != null && !TemplateData.isForStaticPage(data))
          || (globalPropsUpdate != null && !TemplateData.isForStaticPage(globalPropsUpdate))) {
        LLog.e(TAG, "Static page direct data cannot be mixed with standard TemplateData");
        return;
      }

      StaticPageHost host = mStaticPageHost;
      if (host == null) {
        if (mHasPageStart) {
          LLog.e(TAG, "Static page direct metadata must be set before loadTemplate");
          return;
        }
        host = new StaticPageHost(this::runOnTasmThread);
        mStaticPageHost = host;
      }

      Map<String, Object> mergedGlobalProps = host.updateMetaData(data, globalPropsUpdate);
      if (globalPropsUpdate != null) {
        globalProps = TemplateData.createForStaticPage(mergedGlobalProps);
        if (mDevTool != null) {
          mDevTool.onGlobalPropsChanged(globalProps);
        }
      }
    }
  }

  /**
   * Prepares the platform-side host for a static-page direct load. This is a no-op for a standard
   * Lynx load.
   *
   * @return {@code true} when preparation is not needed or succeeds. {@code false} when this is a
   *     static-page direct load but its platform host or input cannot be prepared. The caller must
   *     stop because direct data intentionally has no standard Lynx data fallback, and continuing
   *     would run the load with missing data or an incomplete host binding.
   */
  private boolean prepareStaticPageLoad(LynxLoadMeta loadMeta) {
    TemplateData initialData = loadMeta.getInitialData();
    TemplateData loadGlobalProps = loadMeta.isGlobalPropsValid() ? loadMeta.getGlobalProps() : null;
    TemplateData groupGlobalProps = mLynxViewGroup == null ? null : mLynxViewGroup.getGlobalProps();
    StaticPageHost host = mStaticPageHost;
    if (host == null && !TemplateData.isForStaticPage(initialData)
        && !TemplateData.isForStaticPage(loadGlobalProps)
        && !TemplateData.isForStaticPage(groupGlobalProps)) {
      return true;
    }

    synchronized (this) {
      if (mHasDestroy || mDestroying) {
        return false;
      }
      host = mStaticPageHost;
      if (host != null && host.isRegistered()) {
        LLog.e(TAG, "Repeated loadTemplate is not supported for a static page direct load");
        return false;
      }
      // Page data has no standard-data fallback. Global props may use standard TemplateData and are
      // materialized once when the direct load is registered.
      if (!StaticPageHost.isStaticPageDataOrNull(initialData)) {
        LLog.e(TAG, "Static page direct load requires static page initial data");
        return false;
      }
      if (mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM
          || mEnableReuseEngine || mEnableCacheEngine
          || loadMeta.getLoadMode() == LynxLoadMode.RENDER_SSR
          || loadMeta.getLoadMode() == LynxLoadMode.HYDRATE_SSR) {
        LLog.e(TAG, "Static page direct data does not support the current rendering configuration");
        return false;
      }
      int instanceId = mLynxContext.getInstanceId();
      if (instanceId < 0) {
        LLog.e(TAG, "Static page direct data requires a valid Lynx instance id");
        return false;
      }

      if (host == null) {
        host = new StaticPageHost(this::runOnTasmThread);
        mStaticPageHost = host;
      }
      Map<String, Object> registeredGlobalProps =
          host.register(instanceId, initialData, globalProps, groupGlobalProps, loadGlobalProps);
      globalProps = registeredGlobalProps == null
          ? null
          : TemplateData.createForStaticPage(registeredGlobalProps);
      if (mDevTool != null && globalProps != null) {
        // Static-page loading skips the standard global-props update path. Report the final merged
        // value so DevTool observes the same load-time global props.
        mDevTool.onGlobalPropsChanged(globalProps);
      }
      return true;
    }
  }

  /**
   * The business logic may call loadTemplate in the sub-thread, and the Merge and
   * Recycle methods
   * of GlobalProps will be triggered in different threads, leading to thread-safe
   * issues. The
   * design of TemplateData itself is not thread-safe, so we only protect the
   * operations of internal
   * GlobalProps here.
   */
  private synchronized void internalMergeGlobalPropsSafely(TemplateData newGlobalProps) {
    if (globalProps == null) {
      globalProps = TemplateData.fromMap(new HashMap<String, Object>());
    }
    globalProps.updateWithTemplateData(newGlobalProps);
    if (mDevTool != null) {
      mDevTool.onGlobalPropsChanged(globalProps);
    }
  }

  /**
   * The business logic may call loadTemplate in the sub-thread, and the Merge and
   * Recycle methods
   * of GlobalProps will be triggered in different threads, leading to thread-safe
   * issues. The
   * design of TemplateData itself is not thread-safe, so we only protect the
   * operations of internal
   * GlobalProps here.
   */
  private synchronized void recycleGlobalPropsSafely() {
    if (globalProps != null) {
      globalProps.recycle();
      globalProps = null;
    }
  }

  // called before updateData.
  private boolean prepareUpdateData(TemplateData data) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      return false;
    }

    if (data == null) {
      LLog.e(TAG, "updateData with null TemplateData");
      return false;
    }

    data.flush();
    if (data.getNativePtr() == 0) {
      LLog.e(TAG, "updateData with TemplateData after flush is nullptr");
      return false;
    }
    mWillContentSizeChange = true;
    if (mNativePtr != 0) {
      nativeMarkDirty(mNativePtr, mNativeLifecycle);
    }
    return true;
  }

  // called after renderTemplate or updateData.
  private void postRenderOrUpdateData(TemplateData data) {
    if (data != null) {
      if (LynxEnv.inst().enableClearUpdatedDataList()) {
        data.bindContext(mLynxContext);
      } else {
        // add to updatedList and recycle it manually at destroy period.
        updatedDataList.add(data);
        LLog.i(TAG,
            "retain TemplateData for lifecycle, url=" + getTemplateUrl() + ", data=" + data
                + ", listSize=" + updatedDataList.size());
      }
    }
  }

  public void updateData(TemplateData data, boolean is_reuse_engine) {
    String eventName = "LynxTemplateRender.updateData";
    onTraceEventBegin(eventName);

    if (data != null && mDevTool != null) {
      mDevTool.onTemplateDataChanged(data);
    }

    if (mEnableReuseEngine) {
      mEmbeddedPipelineCounter.incrementAndGet();
    }

    LynxContext context = mLynxContext;
    if (context == null) {
      return;
    }
    if (context.isInPreLoad()) {
      LLog.i(TAG, "updateData after pre load, url:" + mUrl);
      if (mBodyView != null) {
        mBodyView.setShouldInterceptRequestLayout(false);
      }
      context.setInPreLoad(false);
    }
    if (prepareUpdateData(data)) {
      data.markConsumed();
      nativeUpdateDataByPreParsedData(mNativePtr, mNativeLifecycle, data.getNativePtr(),
          data.processorName(), data.isReadOnly(), data, is_reuse_engine);
    }
    postRenderOrUpdateData(data);
    onTraceEventEnd(eventName);
  }

  public void resetData(TemplateData data) {
    String eventName = "LynxTemplateRender.resetData";
    onTraceEventBegin(eventName);
    if (prepareUpdateData(data)) {
      if (data != null && mDevTool != null) {
        mDevTool.onTemplateDataReset(data);
      }
      nativeResetDataByPreParsedData(mNativePtr, mNativeLifecycle, data.getNativePtr(),
          data.processorName(), data.isReadOnly(), data);
    }
    postRenderOrUpdateData(data);
    LLog.i(TAG, formatLynxMessage("reset"));
    onTraceEventEnd(eventName);
  }

  public void reloadTemplate(TemplateData data, TemplateData newGlobalProps) {
    LLog.d(TAG, "reloadTemplate with url: " + getTemplateUrl());
    String eventName = "LynxTemplateRender.reloadTemplate";
    onTraceEventBegin(eventName);

    TimingOption timingOption =
        TimingOption.createTimingOption(TimingConstants.RELOAD_BUNDLE_FROM_NATIVE,
            TimingConstants.RELOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());

    if (prepareUpdateData(data)) {
      if (newGlobalProps != null) {
        globalProps = newGlobalProps;
      }
      LynxViewClientV2.LynxPipelineInfo pipelineInfo = new LynxViewClientV2.LynxPipelineInfo(mUrl);
      pipelineInfo.addPipelineOrigin(
          LynxViewClientV2.LynxPipelineInfo.LynxPipelineOrigin.LYNX_RELOAD);
      mClientV2.onPageStarted(getLynxView(), pipelineInfo);
      long propsNativePtr = 0;
      if (newGlobalProps != null) {
        newGlobalProps.flush();
        propsNativePtr = newGlobalProps.getNativePtr();
      }
      if (mLynxContext != null && mLynxContext.getEnableExposureWhenReload()) {
        mLynxContext.stopExposure(null);
        mLynxContext.resumeExposure();
      }
      /**
       * Empty props should overwrite the original global props and null props should
       * do nothing,
       * but these two kinds of props' nativePtr are both 0. So have to pass the
       * object to let
       * native know what kind of props Java is passing
       */
      timingOption.markTiming(TimingConstants.FFI_START);
      nativeReloadTemplate(mNativePtr, mNativeLifecycle, data.getNativePtr(), propsNativePtr,
          data.processorName(), data.isReadOnly(), newGlobalProps, data,
          timingOption.toJavaOnlyMap());
    }
    postRenderOrUpdateData(data);
    LLog.i(TAG, formatLynxMessage("reload"));
    onTraceEventEnd(eventName);
  }

  public void preloadLazyBundles(String[] urls) {
    nativePreloadLazyBundles(mNativePtr, mNativeLifecycle, urls);
  }

  public void getCurrentData(LynxGetDataCallback callback) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      callback.onFail("LynxView Not Initialized Yet");
      return;
    }

    int tag = mLynxGetDataCounter.incrementAndGet();
    mCallbackSparseArray.put(tag, callback);
    nativeGetDataAsync(mNativePtr, mNativeLifecycle, tag);
  }

  public Map<String, Object> getPageDataByKey(String[] keys) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      return null;
    }

    Object pageData = nativeGetPageDataByKey(mNativePtr, mNativeLifecycle, keys);
    Map<String, Object> result = new HashMap<>();
    if (pageData instanceof Map) {
      result.putAll((Map<String, Object>) pageData);
    }
    return result;
  }

  @Keep
  public void updateData(Map<String, Object> data, String processorName) {
    TemplateData templateData = TemplateData.fromMap(data);
    templateData.markState(processorName);
    templateData.markReadOnly();
    this.updateData(templateData, false);
    LLog.i(TAG, formatLynxMessage("update"));
  }

  public void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    markEngineInUse();
    boolean needLongTaskMonitor = false;
    if (mLynxContext != null) {
      needLongTaskMonitor = LynxLongTaskMonitor.willProcessTask(
          "LynxTemplateRender.Measure", mLynxContext.getInstanceId(), mLongTaskMonitorEnabled);
    }
    long startTime = 0;
    if (mFirstMeasureTime == -1) {
      startTime = System.currentTimeMillis();
    }

    if (mForceLayoutOnBackgroundThread && !mAsyncRender) {
      maybeSyncLayoutResultDuringLayoutOnBackgroundThread(widthMeasureSpec, heightMeasureSpec);
    } else {
      if (mEnableSyncFlush) {
        if ((mEmbeddedMode & EmbeddedMode.FRAGMENT_LAYER_RENDER) > 0) {
          // `reload` becomes true once load starts. Reuse it so Fragment Layer only attempts an
          // automatic sync flush in the first onMeasure after the initial load.
          if (reload && !mHasFragmentLayerRenderSyncFlushed) {
            mHasFragmentLayerRenderSyncFlushed = true;
            doSyncFlush();
          }
        } else {
          syncFlush();
        }
      }
      updateViewport(widthMeasureSpec, heightMeasureSpec);
      // if not has first screen means first layout not finish
      // need pending for layout finish avoid first screen show nothing
      if (mThreadStrategyForRendering == ThreadStrategyForRendering.PART_ON_LAYOUT
          && mNativePtr != 0 && mWillContentSizeChange) {
        nativeSyncFetchLayoutResult(mNativePtr, mNativeLifecycle);
        mWillContentSizeChange = false;
      }

      // Trigger layout if needs to notify that android layout is starting
      if (mViewLayoutTick != null) {
        mViewLayoutTick.triggerLayout();
      }

      // TODO(heshan):merge syncFlush, syncFetchLayoutResult and flush as one method.
      if (getEnableVsyncAlignedFlush()) {
        nativeFlush(mNativePtr, mNativeLifecycle);
        mWillContentSizeChange = false;
      }
    }

    if (mFirstMeasureTime == -1) {
      mFirstMeasureTime = System.currentTimeMillis() - startTime;
    }
    if (needLongTaskMonitor) {
      LynxLongTaskMonitor.didProcessTask();
    }

    if (mLynxUIRender != null) {
      mLynxUIRender.performInnerMeasure(widthMeasureSpec, heightMeasureSpec);
    }
    markEngineIdle();
    return;
  }

  public void markHostPlatformTiming(final String key) {
    if (mPerformanceController != null) {
      mPerformanceController.markHostPlatformTiming(key);
    }
  }

  private void maybeSyncLayoutResultDuringLayoutOnBackgroundThread(
      int widthMeasureSpec, int heightMeasureSpec) {
    if (!mWillContentSizeChange) {
      updateViewport(widthMeasureSpec, heightMeasureSpec);

      if (getEnableVsyncAlignedFlush()) {
        nativeFlush(mNativePtr, mNativeLifecycle);
      }
      return;
    }

    // If the viewport does not need to be updated,
    // retrieve the layout result from the background thread.
    if (mPreWidthMeasureSpec == widthMeasureSpec && mPreHeightMeasureSpec == heightMeasureSpec
        && !mShouldUpdateViewport) {
      // TODO(heshan): Optimize the logic of SyncFetchLayoutResult.
      nativeSyncFetchLayoutResult(mNativePtr, mNativeLifecycle);
      mWillContentSizeChange = false;
      return;
    }

    mShouldUpdateViewport = false;

    // If the viewport needs to be updated, it implies that a reflow is required.
    // In this case, update the viewport on the current thread and relayout.
    enforceRelayoutOnCurrentThreadWithUpdatedViewport(widthMeasureSpec, heightMeasureSpec);

    mWillContentSizeChange = false;
  }

  private void enforceRelayoutOnCurrentThreadWithUpdatedViewport(
      int widthMeasureSpec, int heightMeasureSpec) {
    // TODO(heshan): Merge with the similar logic of updateViewport
    int widthMode = MeasureMode.fromMeasureSpec(widthMeasureSpec);
    int width = MeasureSpec.getSize(widthMeasureSpec);
    int heightMode = MeasureMode.fromMeasureSpec(heightMeasureSpec);
    int height = MeasureSpec.getSize(heightMeasureSpec);

    nativeEnforceRelayoutOnCurrentThreadWithUpdatedViewport(
        mNativePtr, mNativeLifecycle, width, widthMode, height, heightMode);

    mPreWidthMeasureSpec = widthMeasureSpec;
    mPreHeightMeasureSpec = heightMeasureSpec;
  }

  public void onLayout(boolean changed, int left, int top, int right, int bottom) {
    if (mEnableReuseEngine && mLynxEngineRef == null) {
      return;
    }
    if (mLynxUIRender != null) {
      mLynxUIRender.onLayout(changed, left, top, right, bottom);
    }
  }

  private void onTraceEventBegin(String eventName) {
    if (!TraceEvent.isTracingStarted()) {
      return;
    }
    HashMap map = new HashMap<String, String>();
    if (mLynxContext != null) {
      map.put(TraceEventDef.INSTANCE_ID, String.valueOf(mLynxContext.getInstanceId()));
      map.put(TraceEventDef.LYNX_VIEW,
          mLynxContext.getLynxView() != null ? mLynxContext.getLynxView().toString() : "null");
    }
    TraceEvent.beginSection(TraceEvent.CATEGORY_VITALS, eventName, map);
  }

  private void onTraceEventEnd(String eventName) {
    if (!TraceEvent.isTracingStarted()) {
      return;
    }
    TraceEvent.endSection(TraceEvent.CATEGORY_VITALS, eventName);
  }

  private boolean getEnableVsyncAlignedFlush() {
    return mVsyncAlignedFlushEnabled && isVsyncAlignedFlushPageConfigEnabled();
  }

  private boolean isVsyncAlignedFlushPageConfigEnabled() {
    return mLynxContext != null && mLynxContext.getEnableVsyncAlignedFlush();
  }

  private boolean isThreadStrategySupportVsyncAlignedFlush() {
    return mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI
        || mThreadStrategyForRendering == ThreadStrategyForRendering.PART_ON_LAYOUT;
  }

  private boolean getBooleanFromLynxViewConfig(LynxEnvKey key, boolean defaultValue) {
    if (mOriginLynxViewConfig == null) {
      return defaultValue;
    }
    String value = mOriginLynxViewConfig.get(key.getDescription());
    if (TextUtils.isEmpty(value)) {
      return defaultValue;
    }
    String normalizedValue = value.trim();
    if ("1".equals(normalizedValue) || "true".equalsIgnoreCase(normalizedValue)) {
      return true;
    }
    if ("0".equals(normalizedValue) || "false".equalsIgnoreCase(normalizedValue)) {
      return false;
    }
    return defaultValue;
  }

  public void updateViewport(int widthMeasureSpec, int heightMeasureSpec) {
    updateViewport(widthMeasureSpec, heightMeasureSpec, true);
  }

  void updateViewport(int widthMeasureSpec, int heightMeasureSpec, boolean needLayout) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      return;
    }

    if (mPreWidthMeasureSpec == widthMeasureSpec && mPreHeightMeasureSpec == heightMeasureSpec
        && !mShouldUpdateViewport) {
      LLog.i(TAG,
          "updateViewport is unnecessary, because the size of the cache are the same as the size "
              + "to be set.");
      return;
    }

    if (mShouldUpdateViewport) {
      mShouldUpdateViewport = false;
    }

    int widthMode = MeasureMode.fromMeasureSpec(widthMeasureSpec);
    int width = MeasureSpec.getSize(widthMeasureSpec);
    int heightMode = MeasureMode.fromMeasureSpec(heightMeasureSpec);
    int height = MeasureSpec.getSize(heightMeasureSpec);
    // TODO: sync and async mode / should post to thread if not work on ui thread
    nativeUpdateViewport(mNativePtr, mNativeLifecycle, width, widthMode, height, heightMode,
        mLynxContext.getScreenMetrics().density, mLynxUIRender.getUIDelegatePtr(), needLayout);
    // UNSPECIFIED maps to an indefinite native viewport and still counts as a submission.
    mHasSubmittedViewport = true;
    mPreWidthMeasureSpec = widthMeasureSpec;
    mPreHeightMeasureSpec = heightMeasureSpec;
  }

  public void updateFontScale(float scale) {
    if (!checkIfEnvPrepared() || mNativePtr == 0) {
      return;
    }
    nativeUpdateFontScale(mNativePtr, mNativeLifecycle, scale);
  }

  /**
   * Update the preferred color scheme.
   * @param scheme The color scheme value.
   */
  public void updateColorScheme(LynxColorScheme scheme) {
    if (!checkIfEnvPrepared() || mNativePtr == 0 || scheme == null) {
      return;
    }
    nativeUpdateColorScheme(mNativePtr, mNativeLifecycle, scheme.id(), false);
  }

  public void destroy() {
    String eventName = "LynxTemplateRender.destroy";
    onTraceEventBegin(eventName);

    StaticPageHost staticPageHost;
    synchronized (this) {
      mDestroying = true;
      staticPageHost = mStaticPageHost;
      mStaticPageHost = null;
    }

    // When destroy the page, we need send disexposure events before JSRuntime
    // destroyed to ensure
    // the front end can receive events.
    if (mLynxContext != null) {
      mLynxContext.clearExposure();
      int instanceId = mLynxContext.getInstanceId();
      LynxFrameRecorder.inst().stopRecording(instanceId);
      LynxFrameRecorder.inst().clearFrameCallback(instanceId);
    }
    if (staticPageHost != null) {
      staticPageHost.clear();
    }
    recycleUpdatedDataList();
    recycleGlobalPropsSafely();
    destroyNative();
    onTraceEventBegin(TraceEventDef.CLIENT_REPORT_COMPONENT_INFO);
    mClient.onReportComponentInfo(new HashSet<>());
    onTraceEventEnd(TraceEventDef.CLIENT_REPORT_COMPONENT_INFO);
    ILynxExtensionService extensionService =
        LynxServiceCenter.inst().getService(ILynxExtensionService.class);
    if (extensionService != null) {
      extensionService.onLynxViewDestroy(mLynxContext);
    }
    if (mLynxContext != null && mLynxContext.getProviderRegistry() != null) {
      mLynxContext.getProviderRegistry().clear();
    }
    mLynxContext = null;
    if (mLynxUIRender != null) {
      mLynxUIRender.onDestroy();
    }
    LLog.i(TAG, formatLynxMessage("destroy"));
    onTraceEventEnd(eventName);
  }

  @Override
  protected void finalize() throws Throwable {
    super.finalize();
    destroyNative();
  }

  private void recycleUpdatedDataList() {
    for (TemplateData data : updatedDataList) {
      data.recycle();
    }
    updatedDataList.clear();
  }

  private void destroyNative() {
    mDestroying = true;
    LLog.i(TAG, "destroyNative url " + getTemplateUrl() + " in " + this.toString());
    if (mDevTool != null) {
      mDevTool.destroy();
      mDevTool = null;
    }
    if (mNativePtr != 0) {
      // remove generic info of template instance before destroy.
      if (mLynxContext != null && mLynxContext.enableEventReporter()) {
        LynxEventReporter.clearCache(mLynxContext.getInstanceId());
      }
      destroyLynxEngine();
    }

    mHasDestroy = true;
    mDestroying = false;
  }

  public final ThreadStrategyForRendering getThreadStrategyForRendering() {
    return mThreadStrategyForRendering;
  }

  private void dispatchOnPageStart(final String url) {
    LLog.i(TAG, "dispatchOnPageStart url " + url + " in " + this.toString());
    if (mHasPageStart || null == mClient) {
      return;
    }
    mHasPageStart = true;
    if (mLynxContext != null && mLynxContext.enableEventReporter()) {
      LynxEventReporter.onEvent(EVENT_NAME_LYNX_OPEN_PAGE, null, mLynxContext.getInstanceId());
    }
    TraceEvent.instant(TraceEvent.CATEGORY_VITALS, TraceEventDef.TEMPLATE_RENDER_START_LOAD);

    onTraceEventBegin(TraceEventDef.CLIENT_ON_PAGE_START);
    mClient.onPageStart(url);
    LynxViewClientV2.LynxPipelineInfo pipelineInfo = new LynxViewClientV2.LynxPipelineInfo(url);
    pipelineInfo.addPipelineOrigin(
        LynxViewClientV2.LynxPipelineInfo.LynxPipelineOrigin.LYNX_FIRST_SCREEN);
    mClientV2.onPageStarted(getLynxView(), pipelineInfo);
    onTraceEventEnd(TraceEventDef.CLIENT_ON_PAGE_START);
  }

  private void dispatchLoadSuccess(int templateSize) {
    LLog.i(TAG, "dispatchLoadSuccess templateSize in " + this.toString());
    if (null == mClient) {
      return;
    }
    onTraceEventBegin(TraceEventDef.CLIENT_ON_LOAD_SUCCESS);
    mClient.onLoadSuccess();
    onTraceEventEnd(TraceEventDef.CLIENT_ON_LOAD_SUCCESS);
  }

  @Deprecated
  public void onErrorOccurred(int errCode, String errorMsg) {
    onErrorOccurred(new LynxError(errCode, errorMsg, null, LynxError.LEVEL_ERROR));
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  @Override
  public void onErrorOccurred(final LynxError error) {
    if (error == null || !error.isValid()) {
      LLog.e(TAG, "receive invalid error");
      return;
    }
    error.setTemplateUrl(mUrl);
    if (mLynxContext != null) {
      error.setCardVersion(mLynxContext.getPageVersion());
    }
    // show message in logbox
    showErrorMessage(error);
    if (mSSRHelper != null) {
      mSSRHelper.onErrorOccurred(error.getType(), error);
    }
    if (!error.isLogBoxOnly()) {
      if (mLynxContext != null && mLynxContext.enableEventReporter()) {
        // report error
        int instanceId = mLynxContext == null ? LynxEventReporter.INSTANCE_ID_UNKNOWN
                                              : mLynxContext.getInstanceId();
        LynxEventReporter.onEvent(LynxEventReporter.LYNX_SDK_ERROR_EVENT, instanceId,
            new LynxEventReporter.PropsBuilder() {
              @Override
              public Map<String, Object> build() {
                Map<String, Object> props = new HashMap<>();
                props.put("code", error.getErrorCode());
                props.put("level", error.getLevel() == null ? "" : error.getLevel());
                props.put("summary_message", error.getSummaryMessage());
                return props;
              }
            });
      }
      // dispatch to clients who listen
      dispatchError(error.getType(), error);
    }

    LLog.e(TAG,
        "LynxTemplateRender " + this.toString() + ": onErrorOccurred type " + error.getType()
            + ",errCode:" + error.getErrorCode() + ",detail:" + error.getMsg());
  }

  private void onExceptionOccurred(int errCode, Throwable throwable, JSONObject userDefineInfo) {
    if (throwable == null) {
      LLog.e(TAG, "receive null exception");
      return;
    }
    String stack = CallStackUtil.getStackTraceStringTrimmed(throwable);

    LynxError error = new LynxError(
        errCode, throwable.getMessage(), null, LynxError.LEVEL_ERROR, LynxError.JAVA_ERROR);
    error.setCallStack(stack);
    error.setUserDefineInfo(userDefineInfo);
    onErrorOccurred(error);
  }

  private void dispatchError(int type, LynxError lynxError) {
    // Compatible with old API
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_DISPATCH_ERROR);
    int errorCode = lynxError.getErrorCode();
    if (errorCode == LynxErrorBehavior.EB_APP_BUNDLE_LOAD) {
      mClient.onLoadFailed(lynxError.getMsg());
    } else {
      mClient.onReceivedError(lynxError.getMsg());
    }
    mClient.onReceivedError(lynxError);
    if (errorCode == LynxErrorBehavior.EB_BTS_RUNTIME_ERROR) {
      mClient.onReceivedJSError(lynxError);
    } else if (type == LynxError.NATIVE_ERROR) {
      mClient.onReceivedNativeError(lynxError);
    } else {
      mClient.onReceivedJavaError(lynxError);
    }
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_DISPATCH_ERROR);
  }

  private void updateMemoryUsage() {
    if (mIsMemoryCollecting) {
      return;
    }

    if (!PerformanceController.isMemoryMonitorEnabled()) {
      return;
    }
    mIsMemoryCollecting = true;

    long delayMs = 2000;
    // Since resources are usually loaded asynchronously, such as images downloaded
    // asynchronously
    // from the network, it is necessary to delay the collection of memory so as to
    // collect as much
    // resource memory as possible.
    UIThreadUtils.runOnUiThread(new UpdateMemoryUsageTask(this), delayMs);
  }

  private class InnerSSRLoadedCallback implements AbsTemplateProvider.Callback {
    private TemplateData mTemplateData;
    private String mUrl;

    public InnerSSRLoadedCallback(String url, TemplateData templateData) {
      this.mTemplateData = templateData;
      this.mUrl = url;
    }

    @Override
    public void onSuccess(byte[] template) {
      if (mDevTool != null) {
        mDevTool.attachToDebugBridge(mUrl);
      }

      if (mDevTool != null) {
        mDevTool.onTemplateLoadSuccess(template);
      }
      mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_END, null);

      renderSSR(template, mUrl, mTemplateData);
    }

    @Override
    public void onFailed(String msg) {
      // indeed, there is no need to trigger onFailed on UIThread.
      // TODO(nihao.royal): remove post logic after lynxViewClientV2 in refined.
      final String stack =
          CallStackUtil.getStackTraceStringTrimmed(new Throwable("Fetch template resource failed"));
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          String error_msg = "Error occurred while fetching app bundle resource";
          LynxError error =
              new LynxError(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE, error_msg);
          error.setRootCause(msg);
          error.setCallStack(stack);
          onErrorOccurred(error);
        }
      });
    }
  }

  private class InnerLoadedCallback implements AbsTemplateProvider.Callback {
    private TemplateData mTemplateData;
    private String mJsonData;
    private final String mUrl;
    private Map<String, Object> mData;
    private LynxLoadMeta metaData;

    public InnerLoadedCallback(String url, LynxLoadMeta metaData) {
      this.mUrl = url;
      this.metaData = metaData;
    }

    public InnerLoadedCallback(String url, String jsonData) {
      mJsonData = jsonData;
      mUrl = url;
    }

    public InnerLoadedCallback(String url, TemplateData data) {
      mTemplateData = data;
      mUrl = url;
    }

    public InnerLoadedCallback(String url, Map<String, Object> data) {
      mData = data;
      mUrl = url;
    }

    @Override
    public void onSuccess(byte[] template) {
      // indeed, there is no need to trigger onFailed on UIThread.
      // TODO(nihao.royal): remove post logic later.
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          if (template == null || template.length == 0) {
            onFailed("Source is null!");
            return;
          }
          if (mDevTool != null) {
            mDevTool.attachToDebugBridge(mUrl);
          }

          if (mDevTool != null) {
            mDevTool.onTemplateLoadSuccess(template);
          }
          mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_END, null);

          if (metaData == null) {
            TemplateData templateData;
            if (mTemplateData != null) {
              templateData = mTemplateData;
            } else if (mData != null) {
              templateData = TemplateData.fromMap(mData);
            } else {
              templateData = TemplateData.fromString(mJsonData == null ? "" : mJsonData);
            }
            renderTemplateWithBaseUrl(template, templateData, processUrl(mUrl)[0]);
          } else {
            // if loading with LynxLoadMeta.
            TimingOption timingOption = TimingOption.createTimingOption(TimingConstants.LOAD_BUNDLE,
                TimingConstants.LOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());
            if (mPerformanceController.isEmbeddedMode()) {
              mPerformanceController.markTiming(TimingConstants.LOAD_BUNDLE_START, null);
            }
            metaData.binaryData = template;
            renderWithLoadMeta(metaData, timingOption, null);
          }
        }
      });
    }

    private LynxLoadMeta getOrCreateLoadMeta(boolean setUrl) {
      if (metaData != null) {
        return metaData;
      }
      TemplateData templateData;
      if (mTemplateData != null) {
        templateData = mTemplateData;
      } else if (mData != null) {
        templateData = TemplateData.fromMap(mData);
      } else {
        templateData = TemplateData.fromString(mJsonData == null ? "" : mJsonData);
      }
      LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
      if (setUrl) {
        builder.setUrl(mUrl);
      }
      builder.setInitialData(templateData);
      return builder.build();
    }

    private TimingOption createLoadTimingOption() {
      TimingOption timingOption = TimingOption.createTimingOption(TimingConstants.LOAD_BUNDLE,
          TimingConstants.LOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());
      if (mPerformanceController.isEmbeddedMode()) {
        mPerformanceController.markTiming(TimingConstants.LOAD_BUNDLE_START, null);
      }
      return timingOption;
    }

    public void onSuccess(@NonNull ByteBuffer buffer) {
      if (buffer == null || buffer.limit() == 0) {
        onFailed("ByteBuffer is null!");
        return;
      }
      if (mDevTool != null) {
        mDevTool.attachToDebugBridge(mUrl);
      }
      // TODO(nihao.royal): support devtool.
      mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_END, null);
      LynxLoadMeta meta = getOrCreateLoadMeta(false);
      meta.byteBuffer = buffer;
      renderWithLoadMeta(meta, createLoadTimingOption(), null);
    }

    public void onSuccess(@NonNull LynxResourceHandle handle) {
      if (mHasDestroy) {
        return;
      }
      if (mDevTool != null) {
        mDevTool.attachToDebugBridge(mUrl);
      }
      mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_END, null);
      renderWithLoadMeta(getOrCreateLoadMeta(true), createLoadTimingOption(), handle);
    }

    /**
     * Success with TemplateBundle, it's only used with genericResourceFetcher.
     */
    public void onSuccess(@NonNull TemplateBundle templateBundle) {
      if (!templateBundle.isValid()) {
        onFailed("template bundle is invalid.");
        return;
      }
      if (mDevTool != null) {
        mDevTool.attachToDebugBridge(mUrl);
      }

      if (mDevTool != null) {
        mDevTool.onLoadFromBundle(templateBundle, mTemplateData, mUrl);
      }
      mPerformanceController.markTiming(TimingHandler.PREPARE_TEMPLATE_END, null);

      if (metaData == null) {
        TemplateData templateData;
        if (mTemplateData != null) {
          templateData = mTemplateData;
        } else if (mData != null) {
          templateData = TemplateData.fromMap(mData);
        } else {
          templateData = TemplateData.fromString(mJsonData == null ? "" : mJsonData);
        }
        renderTemplateBundle(templateBundle, templateData, mUrl);
      } else {
        // if loading with LynxLoadMeta.
        TimingOption timingOption = TimingOption.createTimingOption(TimingConstants.LOAD_BUNDLE,
            TimingConstants.LOAD_BUNDLE_START, mPerformanceController.isEmbeddedMode());
        if (mPerformanceController.isEmbeddedMode()) {
          mPerformanceController.markTiming(TimingConstants.LOAD_BUNDLE_START, null);
        }
        metaData.bundle = templateBundle;
        renderWithLoadMeta(metaData, timingOption, null);
      }
    }

    @Override
    public void onFailed(String msg) {
      // indeed, there is no need to trigger onFailed on UIThread.
      // TODO(nihao.royal): remove post logic after lynxViewClientV2 in refined.
      final String stack =
          CallStackUtil.getStackTraceStringTrimmed(new Throwable("Fetch template resource failed"));
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          String error_msg = "Error occurred while fetching app bundle resource";
          LynxError error =
              new LynxError(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE, error_msg);
          error.setRootCause(msg);
          error.setCallStack(stack);
          onErrorOccurred(error);
        }
      });
    }
  }

  public class InnerPageLoadListener implements LynxPageLoadListener {
    @Override
    public void onFirstScreen() {
      LLog.i(TAG, "onFirstScreen");
      ILynxUIRenderer lynxUIRenderer = mLynxUIRender;
      if (lynxUIRenderer != null) {
        lynxUIRenderer.setFirstLayout();
      }
      try {
        // run on ui thread.
        UIThreadUtils.runOnUiThread(new Runnable() {
          @Override
          public void run() {
            if (mClient != null) {
              mClient.onFirstScreen();
            }
          }
        });
      } catch (Throwable e) {
        e.printStackTrace();
      }
    }

    @Override
    public void onPageUpdate() {
      try {
        // run on ui thread.
        LLog.i(TAG, "onPageUpdate");
        UIThreadUtils.runOnUiThread(new Runnable() {
          @Override
          public void run() {
            if (mClient != null) {
              onTraceEventBegin(TraceEventDef.CLIENT_ON_PAGE_UPDATE);
              mClient.onPageUpdate();
              onTraceEventEnd(TraceEventDef.CLIENT_ON_PAGE_UPDATE);
            }
          }
        });
        if (mDevTool != null) {
          mDevTool.onPageUpdate();
        }
        updateMemoryUsage();
      } catch (Throwable e) {
        e.printStackTrace();
      }
    }

    @Override
    public void onUpdateDataWithoutChange() {
      LLog.i(TAG, "InnerPageLoadListener.onUpdateDataWithoutChange");
      try {
        // run on ui thread.
        UIThreadUtils.runOnUiThread(new Runnable() {
          @Override
          public void run() {
            if (mClient != null) {
              onTraceEventBegin(TraceEventDef.CLIENT_ON_UPDATE_WITHOUT_CHANGE);
              mClient.onUpdateDataWithoutChange();
              onTraceEventEnd(TraceEventDef.CLIENT_ON_UPDATE_WITHOUT_CHANGE);
            }
          }
        });
      } catch (Throwable e) {
        e.printStackTrace();
      }
    }
  }

  private boolean markEngineInUse() {
    if (mEnableReuseEngine && mLynxEngineRef == null) {
      return false;
    }
    if (mLynxEngineRef != null && mLynxEngineRef.tryBeReusing()) {
      mMarkEngineInUseFlag = true;
      return true;
    }
    return false;
  }

  private void markEngineIdle() {
    if (mEnableReuseEngine && mLynxEngineRef != null && mMarkEngineInUseFlag) {
      mMarkEngineInUseFlag = false;
      mLynxEngineRef.updateLynxEngineState(LynxEngine.LynxEngineState.READY_BE_REUSED);
    }
  }

  public boolean dispatchTouchEvent(MotionEvent ev) {
    checkEngineFallbackAndLoad(false);
    // stop FSP tracer when user interaction happens.
    if (mPerformanceController != null) {
      mPerformanceController.stopFSPTracerByUserInteraction();
    }
    return mLynxUIRender != null && mLynxUIRender.onTouchEvent(ev, null);
  }

  public boolean consumeSlideEvent(MotionEvent ev) {
    return mLynxUIRender != null && mLynxUIRender.consumeSlideEvent(ev);
  }

  public boolean blockNativeEvent(MotionEvent ev) {
    return mLynxUIRender != null && mLynxUIRender.blockNativeEvent(ev);
  }

  public boolean onInterceptTouchEvent(MotionEvent ev) {
    return mLynxUIRender != null && mLynxUIRender.onInterceptTouchEvent(ev);
  }

  public void onTouchEvent(MotionEvent ev) {}

  public void onRootViewDraw(Canvas canvas) {
    if (mLynxContext != null) {
      mLynxContext.onRootViewDraw(canvas);
    }
  }

  public void onAttachedToWindow() {
    if (mEnableReuseEngine && mLynxEngineRef != null
        && mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM) {
      // Once the Engine in MostOnTASM mode is attached on the window, it is not
      // allowed to be
      // reused.
      disableEngineBeReused();
    }
    String eventName = "lynxview onAttachedToWindow " + this;
    LLog.i(TAG, eventName);
    onTraceEventBegin(eventName);
    onEnterForeground(false);

    if (mLynxUIRender != null) {
      mLynxUIRender.onAttach();
    }

    if (mLynxContext != null) {
      mLynxContext.onAttachedToWindow();
    }
    onTraceEventEnd(eventName);
  }

  public void onDetachedFromWindow() {
    String eventName = "lynxview onDetachedFromWindow " + this.toString();
    LLog.i(TAG, eventName);
    onTraceEventBegin(eventName);
    if (mLynxUIRender != null) {
      TraceEvent.beginSection(TraceEventDef.CLIENT_ON_REPORT_COMPONENT);
      mClient.onReportComponentInfo(new HashSet<>());
      TraceEvent.endSection(TraceEventDef.CLIENT_ON_REPORT_COMPONENT);
      mLynxUIRender.onDetach();
    }

    onEnterBackground(false);
    onTraceEventEnd(eventName);
  }

  // when called onEnterForeground/onEnterBackground
  // directly by LynxView, force onShow/onHide,
  // else by onAttachedToWindow/onDetachedFromWindow,
  // need check autoExpose or not
  private void onEnterForeground(boolean forceChangeStatus) {
    LLog.i(TAG, "onEnterForeground. force: " + forceChangeStatus);
    if (mDevTool != null) {
      mDevTool.onEnterForeground();
    }

    if ((mNativePtr != 0) && (forceChangeStatus || getAutoExpose())) {
      nativeOnEnterForeground(mNativePtr, mNativeLifecycle);
    }

    if (mLynxUIRender != null) {
      mLynxUIRender.onEnterForegroundInternal();
    }
  }

  private void onEnterBackground(boolean forceChangeStatus) {
    LLog.i(TAG, "onEnterBackground. force: " + forceChangeStatus);
    if (mDevTool != null) {
      mDevTool.onEnterBackground();
    }

    if ((mNativePtr != 0) && (forceChangeStatus || getAutoExpose())) {
      nativeOnEnterBackground(mNativePtr, mNativeLifecycle);
    }

    if (mLynxUIRender != null) {
      mLynxUIRender.onEnterBackgroundInternal();
    }
  }

  private boolean checkEngineFallbackAndLoad(boolean enableAsync) {
    if (mEnableReuseEngine && mLynxEngineRef == null) {
      fallbackNewEngine(enableAsync);
      LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
      builder.addLoadOption(LynxLoadOption.RENDER_FOR_RECREATE_ENGINE);
      builder.setInitialData(mTemplateData);
      builder.setUrl(mUrl);
      builder.setTemplateBundle(mTemplateBundle);
      loadTemplate(builder.build());
      mLynxUIRender.lynxUIOwner().performMeasure();
      mLynxUIRender.lynxUIOwner().performLayout();
      return true;
    }
    return false;
  }

  private synchronized void fallbackNewEngine(boolean enable_async) {
    if (!UIThreadUtils.isOnUiThread()) {
      LLog.e(TAG, "fallbackNewEngine should be called on ui thread, url: " + mUrl);
      return;
    }
    if (mHasDestroy) {
      return;
    }
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_FALLBACK_NEW_ENGINE);
    LLog.i(TAG, "call fallbackNewEngine enable_async:" + enable_async);

    mEnableReuseEngine = false;
    reload = false;
    mHasPageStart = false;
    mSSRHelper = null;
    mRenderPhase = RENDER_PHASE_SETUP;

    if (mLynxContext != null) {
      mLynxContext.clearExposure();
    }

    if (globalProps != null) {
      globalProps = globalProps.deepClone();
    }

    int lastInstanceId = LynxEventReporter.INSTANCE_ID_UNKNOWN;
    if (mNativePtr != 0 && !LynxEnv.inst().enableFallbackNewEngineRebuild()) {
      destroyLynxEngine();
    }

    int tempPreWidthMeasureSpec = mPreWidthMeasureSpec;
    int tempPreHeightMeasureSpec = mPreHeightMeasureSpec;
    mPreWidthMeasureSpec = 0;
    mPreHeightMeasureSpec = 0;

    mLynxEngineRef = null;
    mIsEngineFromReuse = false;
    recreateLynxUIRenderer();
    if (mLynxContext != null) {
      mLynxContext.reset();
    }
    if (mLynxUIRender != null) {
      mLynxUIRender.onInitLynxTemplateRender(mLynxContext,
          mLynxViewConfigProvider.getBehaviorRegistry(), mBodyView, mLongTaskMonitorEnabled);
      if (mDevTool != null) {
        mDevTool.attachLynxUIOwner(mLynxUIRender.lynxUIOwner());
      }
    }
    mThreadStrategyForRendering = enable_async ? ThreadStrategyForRendering.MOST_ON_TASM
                                               : ThreadStrategyForRendering.ALL_ON_UI;

    if (mNativePtr != 0 && LynxEnv.inst().enableFallbackNewEngineRebuild()) {
      TasmPlatformInvoker tasmPlatformInvoker = tasmPlatformInvoker();
      LayoutTick layoutTick = createLayoutTickForCurrentStrategy();
      mLynxUIRender.onCreateTemplateRenderer(mLynxContext, mPageLoadListener,
          mThreadStrategyForRendering, mLynxViewConfigProvider.getBehaviorRegistry(), layoutTick);

      nativeRebuildLynxEngine(mNativePtr, mNativeLifecycle, mLynxUIRender.getUIDelegatePtr(),
          tasmPlatformInvoker, mMainThreadModuleFactory != null ? mMainThreadModuleFactory : null);
      mLynxUIRender.attachNativeFacade(mNativeFacade);
      mLynxUIRender.setLynxEngineForPlatformContextRef(mNativePtr);

      initEngineAndLayoutProxies();

      EventEmitter eventEmitter = new LynxEventEmitter(mEngineProxy);
      eventEmitter.registerEventReporter(mNativeFacade);
      eventEmitter.registerEventFallback(this);
      mLynxContext.setEventEmitter(eventEmitter);

      nativeOnLynxEngineCreated(mNativePtr, lynxUIRenderer().getUIDelegatePtr());
    } else {
      createLynxEngine(lastInstanceId);
    }
    updateViewport(tempPreWidthMeasureSpec, tempPreHeightMeasureSpec);

    mLynxContext.markFallbackProcess(true);
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_FALLBACK_NEW_ENGINE);
  }

  private String[] processUrl(String url) {
    ArrayList<String> res = new ArrayList<String>();
    String template = url;
    String postUrl = "";
    String[] list = url.split("=|&");
    for (int i = 0; i + 1 < list.length; i += 2) {
      if (list[i].equalsIgnoreCase("compile_path") || list[i].equalsIgnoreCase("compilePath")) {
        template = list[i + 1];
      } else if (list[i].equalsIgnoreCase("post_url") || list[i].equalsIgnoreCase("postUrl")) {
        postUrl = list[i + 1];
      }
    }
    res.add(template);
    res.add(postUrl);
    return res.toArray(new String[res.size()]);
  }

  @Nullable
  public View findViewByName(String name) {
    LynxBaseUI uiByName = findUIByName(name);
    if (uiByName instanceof LynxUI) {
      return ((LynxUI) uiByName).getView();
    }
    return null;
  }

  @Nullable
  public LynxBaseUI findUIByName(String name) {
    return (mLynxUIRender != null) ? mLynxUIRender.findLynxUIByName(name) : null;
  }

  @Nullable
  public View findViewByIdSelector(String id) {
    LynxBaseUI uiById = findUIByIdSelector(id);
    if (uiById instanceof LynxUI) {
      return ((LynxUI) uiById).getView();
    }
    return null;
  }

  @Nullable
  public LynxBaseUI findUIByIdSelector(String id) {
    return (mLynxUIRender != null) ? mLynxUIRender.findLynxUIByIdSelector(id) : null;
  }

  public boolean attachLynxView(@NonNull final LynxView lynxView) {
    if (mBodyView != null) {
      LLog.e(TAG, "already attached " + lynxView);
      return false;
    }
    mContext = lynxView.getContext();
    Activity curActivity = ContextUtils.getActivity(mContext);
    if (TraceEvent.isTracingStarted()) {
      Map<String, String> traceProps = new HashMap<>();
      traceProps.put("curActivity", curActivity != null ? curActivity.toString() : "");
      TraceEvent.beginSection(TraceEventDef.TEMPLATE_RENDER_ATTACH_LYNX_VIEW, traceProps);
    }

    LLog.i(TAG, "LynxTemplateRender(" + this + ") is attached on lynxView:" + lynxView);
    ILynxUIRenderer lynxUIRenderer = lynxUIRenderer();
    mBodyView = lynxView;
    mBodyView.setLynxUIRendererInternal(lynxUIRenderer);
    if (mDevTool != null) {
      mDevTool.attachContext(mContext);
    }

    if (mViewLayoutTick != null) {
      mViewLayoutTick.attach(mBodyView);
    }
    mBodyView.setTimingCollector(mPerformanceController);
    lynxUIRenderer.attachBodyView(lynxView, mLynxContext, mContext);
    if (curActivity != null) {
      lynxUIRenderer.setContextFree(false);
      nativeSetContextHasAttached(mNativePtr, mNativeLifecycle);
    }

    if (mDevTool != null) {
      mDevTool.attach(lynxView);
    }
    if (TraceEvent.isTracingStarted()) {
      TraceEvent.endSection(TraceEventDef.TEMPLATE_RENDER_ATTACH_LYNX_VIEW);
    }
    return true;
  }

  public long getFirstMeasureTime() {
    return mFirstMeasureTime;
  }

  public class TASMCallback implements NativeFacade.Callback {
    private static final String DEFAULT_ENTRY = "__Card__";

    public TASMCallback() {}

    @Override
    public void onLogContextUpdated(long viewId, long engineId, long runtimeId) {
      mLogContext = new LynxLogContext(viewId, engineId, runtimeId);
    }

    void setEmbeddedTiming(String key, long usTimestamp, String pipelineID) {
      mPerformanceController.setEmbeddedTiming(key, usTimestamp, pipelineID);
    }

    @Override
    public void onLoaded(int templateSize) {
      LLog.i(TAG, "TASMCallback.onLoaded");
      HeroTransitionManager.inst().executeEnterAnim(mBodyView, null);
      if (mClient != null) {
        dispatchLoadSuccess(templateSize);
      }
      LynxUIOwner uiOwner = mLynxUIRender.lynxUIOwner();
      if (uiOwner != null && mPerformanceController != null) {
        mPerformanceController.startFSPTracer(() -> {
          // run on ui thread
          if (uiOwner != null) {
            MeaningfulContentSnapshot snapshot = uiOwner.getMeaningfulPaintingAreas();
            if (snapshot != null) {
              snapshot.takeScreenshot(mLynxUIRender);
            }
            return snapshot;
          }
          return null;
        });
      }
      mRenderPhase = RENDER_PHASE_UPDATE;
    }

    @Override
    public void onSSRHydrateFinished() {
      if (mSSRHelper != null) {
        mSSRHelper.onHydrateFinished();
      }
    }

    @Override
    public void onRuntimeReady() {
      LLog.i(TAG, "TASMCallback.onRuntimeReady");
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_RUNTIME_READY);
        mClient.onRuntimeReady();
        onTraceEventEnd(TraceEventDef.CLIENT_ON_RUNTIME_READY);
      }
    }

    @Override
    public void onDataUpdated() {
      LLog.i(TAG, "TASMCallback.onDataUpdated");
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_DATA_UPDATED);
        mClient.onDataUpdated();
        onTraceEventEnd(TraceEventDef.CLIENT_ON_DATA_UPDATED);
      }
    }

    @Override
    public void onPageChanged(boolean isFirstScreen) {
      LLog.i(TAG,
          isFirstScreen ? "TASMCallback.onPageChanged isFirstScreen:true"
                        : "TASMCallback.onPageChanged isFirstScreen:false");
      if (isFirstScreen) {
        // TODO(heshan):remove PageLoadListener.
        mPageLoadListener.onFirstScreen();
      } else {
        mPageLoadListener.onPageUpdate();
      }
    }

    @Override
    public void onDynamicComponentPerfReady(HashMap<String, Object> perf) {
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_DYNAMIC_COMPONENT_PERF);
        mClient.onDynamicComponentPerfReady(perf);
        onTraceEventEnd(TraceEventDef.CLIENT_ON_DYNAMIC_COMPONENT_PERF);
      }
    }

    @Override
    public void onErrorOccurred(LynxError error) {
      LLog.i(TAG, "TASMCallback.onErrorOccurred");
      LynxTemplateRender.this.onErrorOccurred(error);
    }

    @Override
    public void onThemeUpdatedByJs(LynxTheme theme) {
      if (theme == null)
        return;

      if (mTheme == null) {
        mTheme = theme;
      } else {
        mTheme.replaceWithTheme(theme);
      }
    }

    @Override
    public String translateResourceForTheme(String resId, String themedKey) {
      ThemeResourceProvider provider = LynxEnv.inst().getThemeResourceProviderProvider();
      if (provider != null) {
        try {
          if (themedKey != null && themedKey.isEmpty()) {
            themedKey = null;
          }
          return provider.translateResourceForTheme(resId, mTheme, themedKey, getLynxView());
        } catch (Throwable e) {
          LLog.d(TAG, "translateResourceForTheme exception " + e.toString());
        }
      }
      return null;
    }

    // issue: #1510
    @Override
    public void onModuleFunctionInvoked(String module, String method, int error_code) {
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_MODULE_FUNCTION);
        mClient.onModuleMethodInvoked(module, method, error_code);
        onTraceEventEnd(TraceEventDef.CLIENT_ON_MODULE_FUNCTION);
      }
    }

    @Override
    public void onPageConfigDecoded(PageConfig config) {
      if (isEnableReuseEngine() && mLynxEngineRef != null) {
        mLynxEngineRef.setPageConfig(config);
      }
      PageConfig.attachPageConfig(config, mLynxContext, mLynxUIRender);
    }

    @Override
    public void onRunPipelineFinished() {}

    @Override
    public void onJSBInvoked(Map<String, Object> jsbInfo) {
      if (mClient != null) {
        mClient.onJSBInvoked(jsbInfo);
      }
    }

    @Override
    public void onCallJSBFinished(Map<String, Object> timing) {
      if (mClient != null) {
        mClient.onCallJSBFinished(timing);
      }
      if (LynxDevtoolGlobalHelper.getInstance().isRemoteDebugAvailable()) {
        int instanceId = LynxEventReporter.INSTANCE_ID_UNKNOWN;
        if (mLynxContext != null) {
          instanceId = mLynxContext.getInstanceId();
        }
        LynxDevtoolGlobalHelper.getInstance().onPerfMetricsEvent(
            "lynxsdk_jsb_timing", new JSONObject(timing), instanceId);
      }
    }

    @Override
    public void onUpdateDataWithoutChange() {
      LLog.i(TAG, "TemplateRenderCallback.onUpdateDataWithoutChange");
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_UPDATE_WITHOUT_CHANGE);
        mClient.onUpdateDataWithoutChange();
        onTraceEventEnd(TraceEventDef.CLIENT_ON_UPDATE_WITHOUT_CHANGE);
      }
    }

    @Override
    public void onTemplateBundleReady(TemplateBundle bundle) {
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_TEMPLATE_BUNDLE_READY);
        mClient.onTemplateBundleReady(bundle);
        onTraceEventEnd(TraceEventDef.CLIENT_ON_TEMPLATE_BUNDLE_READY);
      }
    }

    @Override
    public void onReceiveMessageEvent(ReadableMap event) {
      if (mDevTool != null) {
        mDevTool.onReceiveMessageEvent(event);
      }
    }

    @Override
    public void onTASMFinishedByNative() {
      if (mClient != null) {
        onTraceEventBegin(TraceEventDef.CLIENT_ON_TASM_FINISHED_BY_NATIVE);
        mClient.onTASMFinishedByNative();
        tryRegisterLynxEngineReused();
        onTraceEventEnd(TraceEventDef.CLIENT_ON_TASM_FINISHED_BY_NATIVE);
      }
    }

    @Override
    public void onUpdateI18nResource(String key, String bytes, int status) {
      nativeUpdateI18nResource(mNativePtr, mNativeLifecycle, key, bytes, status);
    }

    @Override
    public void onUIMethodInvoked(final int cb, JavaOnlyMap res) {
      if (enableAirStrictMode()) {
        if (mEngineProxy != null) {
          ByteBuffer buffer = LepusBuffer.INSTANCE.encodeMessage(res);
          mEngineProxy.invokeLepusApiCallback(cb, DEFAULT_ENTRY, buffer);
        }
      } else if (mJSProxy != null) {
        mJSProxy.callJSApiCallbackWithValue(cb, res);
      }
    }

    @Override
    public void onClearNativePipelineTimingInfo() {
      nativeClearPipelineTimingInfo(mNativePtr, mNativeLifecycle);
    }

    @Override
    public void onEventCapture(long targetID, boolean isCatch, long eventID) {
      if (mLynxContext != null && mLynxContext.getLynxUIOwner() != null) {
        EventTarget target = mLynxContext.getLynxUIOwner().findLynxUIBySign((int) targetID);
        if (target != null) {
          target.onEventCapture(isCatch, eventID);
        }
      }
    }

    @Override
    public void onEventBubble(long targetID, boolean isCatch, long eventID) {
      if (mLynxContext != null && mLynxContext.getLynxUIOwner() != null) {
        EventTarget target = mLynxContext.getLynxUIOwner().findLynxUIBySign((int) targetID);
        if (target != null) {
          target.onEventBubble(isCatch, eventID);
        }
      }
    }

    @Override
    public void onEventFire(long targetID, boolean isStop, long eventID) {
      if (mLynxContext != null && mLynxContext.getLynxUIOwner() != null) {
        EventTarget target = mLynxContext.getLynxUIOwner().findLynxUIBySign((int) targetID);
        if (target != null) {
          target.onEventFire(isStop, eventID);
        }
      }
    }

    @Override
    public void onLynxEvent(ReadableMap event) {
      if (mLogicExecutor != null) {
        mLogicExecutor.onLynxEvent(getLynxView(), event);
      }
    }
  }

  public void onLynxEvent(ReadableMap event) {
    if (mLogicExecutor != null) {
      mLogicExecutor.onLynxEvent(getLynxView(), event);
    }
  }

  boolean hasLogicExecutor() {
    return mLogicExecutor != null;
  }

  @Nullable
  public LynxBaseUI findUIByIndex(int index) {
    return (mLynxUIRender != null) ? mLynxUIRender.findLynxUIByIndex(index) : null;
  }

  public void onDispatchInputEvent(InputEvent ev) {
    if (mDevTool != null) {
      mDevTool.onRootViewInputEvent(ev);
    }
  }

  public Map<String, Object> getAllJsSource() {
    return mNativePtr != 0 ? nativeGetAllJsSource(mNativePtr, mNativeLifecycle) : null;
  }

  boolean takeBTSHeapSnapshot(
      @NonNull String outputPath, @Nullable LynxConsumer<Boolean> callback) {
    if (!checkIfEnvPrepared() || mNativePtr == 0 || !isNativeLifecycleValid(mNativeLifecycle)
        || mIsDestroyed.get() || mHasDestroy || mDestroying) {
      return false;
    }
    return nativeTakeBTSHeapSnapshotToFile(mNativePtr, mNativeLifecycle, outputPath, callback);
  }

  @CalledByNative
  static void dispatchBTSHeapSnapshotResult(LynxConsumer<Boolean> callback, boolean success) {
    if (callback != null) {
      callback.accept(success);
    }
  }

  public boolean enableJSRuntime() {
    return mEnableJSRuntime;
  }

  public void syncFlush() {
    if ((mEmbeddedMode & EmbeddedMode.FRAGMENT_LAYER_RENDER) > 0) {
      LLog.i(TAG, "Skip syncFlush in Fragment Layer.");
      return;
    }
    doSyncFlush();
  }

  private void doSyncFlush() {
    String eventName = "LynxTemplateRender.syncFlush";
    onTraceEventBegin(eventName);
    UIThreadUtils.assertOnUiThread();
    if (mEmbeddedMode > 0 && !mHasSubmittedViewport) {
      LLog.i(TAG, "Skip syncFlush without a submitted viewport.");
      onTraceEventEnd(eventName);
      return;
    }
    if (mAsyncRender && !mIsDestroyed.get()) {
      LLog.i(TAG, "syncFlush wait layout finish");
      if (mNativePtr != 0) {
        nativeFlush(mNativePtr, mNativeLifecycle);
      }
    }
    onTraceEventEnd(eventName);
  }

  public void runOnTasmThread(Runnable runnable) {
    if (mEngineProxy == null) {
      LLog.i(TAG, "runOnTasmThread failed, engine proxy is null.");
      return;
    }

    mEngineProxy.dispatchTaskToLynxEngine(runnable);
  }

  public void startLynxRuntime() {
    if (mNativePtr != 0) {
      // Once LynxView starts its LynxRuntime, user expects that
      // LynxRuntime is always running, reload/load operations
      // on such LynxView shouldn't enable PendingJsTask.
      mEnablePendingJsTask = false;
      nativeStartRuntime(mNativePtr, mNativeLifecycle);
    }
  }

  @Deprecated
  public void processLayout(@NonNull String templateUrl, final TemplateData templateData) {
    setEnableUIFlush(false);
    renderTemplateUrl(templateUrl, templateData);
  }

  @Deprecated
  public void processLayoutWithSSRUrl(@NonNull String ssrUrl, final TemplateData templateData) {
    setEnableUIFlush(false);
    renderSSRUrl(ssrUrl, templateData);
  }

  @Deprecated
  public void processLayoutWithTemplateBundle(
      final TemplateBundle bundle, final TemplateData templateData, String baseUrl) {
    setEnableUIFlush(false);
    renderTemplateBundle(bundle, templateData, baseUrl);
  }

  public void setEnableUIFlush(boolean enableUIFlush) {
    if (mNativePtr != 0 && mEnableUIFlush != enableUIFlush) {
      mEnableUIFlush = enableUIFlush;
      nativeSetEnableUIFlush(mNativePtr, mNativeLifecycle, enableUIFlush);
    }
  }

  public void processRender() {
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_PROCESS_RENDER);
    if (mNativePtr != 0 && !mEnableUIFlush) {
      setEnableUIFlush(true);
      nativeProcessRender(mNativePtr, mNativeLifecycle);
    }
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_PROCESS_RENDER);
  }

  public void setEnableBytecode(boolean enableUserBytecode, String url) {
    if (mLynxRuntimeOptions.isEnableUserBytecode() == enableUserBytecode
        && Objects.equals(mLynxRuntimeOptions.getBytecodeSourceUrl(), url)) {
      return;
    }
    mLynxRuntimeOptions.setEnableUserBytecode(enableUserBytecode);
    mLynxRuntimeOptions.setBytecodeSourceUrl(url);
    if (mNativePtr != 0) {
      nativeSetEnableBytecode(mNativePtr, mNativeLifecycle, enableUserBytecode, url);
    }
  }

  public void setSessionStorageItem(String key, TemplateData data) {
    LLog.d(TAG, "setSessionStorageItem with key: " + key);
    if ((mNativePtr != 0) && (data != null) && (!TextUtils.isEmpty(key))) {
      data.flush();
      long ptr = data.getNativePtr();
      if (ptr == 0) {
        LLog.e(TAG, "setSessionStorageItem with zero data! key: " + key);
        return;
      }
      nativeSetSessionStorageItem(
          mNativePtr, mNativeLifecycle, key, data.getNativePtr(), data.isReadOnly());
    }
  }

  public void getSessionStorageItem(String key, PlatformCallBack callback) {
    LLog.d(TAG, "getSessionStorageItem with key: " + key);
    if ((!TextUtils.isEmpty(key)) && (mNativePtr != 0)) {
      nativeGetSessionStorageItem(mNativePtr, mNativeLifecycle, key, callback);
    }
  }

  public double subscribeSessionStorage(String key, PlatformCallBack callBack) {
    LLog.d(TAG, "subscribeSessionStorage with key: " + key);
    if ((!TextUtils.isEmpty(key)) && (mNativePtr != 0)) {
      double listenerId =
          nativeSubscribeSessionStorage(mNativePtr, mNativeLifecycle, key, callBack);
      platformCallBackMap.put(listenerId, callBack);
      return listenerId;
    }
    return PlatformCallBack.InvalidId;
  }

  public void unsubscribeSessionStorage(String key, double id) {
    LLog.d(TAG, "unsubscribeSessionStorage with key: " + key);
    if ((!TextUtils.isEmpty(key)) && (mNativePtr != 0) && (PlatformCallBack.InvalidId != id)) {
      nativeUnsubscribeSessionStorage(mNativePtr, mNativeLifecycle, key, id);
      platformCallBackMap.remove(id);
    }
  }

  public void attachEngineToUIThread() {
    if (mNativePtr != 0) {
      if (!UIThreadUtils.isOnUiThread()) {
        LLog.e(TAG, "attachEngineToUIThread should be called on ui thread, url: " + mUrl);
        return;
      }
      if (checkEngineFallbackAndLoad(false)) {
        onThreadStrategyUpdated();
        return;
      }
      switch (mThreadStrategyForRendering) {
        case MOST_ON_TASM:
          mThreadStrategyForRendering = ThreadStrategyForRendering.ALL_ON_UI;
          if (mEnableReuseEngine && mLynxEngineRef != null) {
            markEngineInUse();
            mLynxEngineRef.setThreadStrategy(ThreadStrategyForRendering.ALL_ON_UI);
          }
          break;
        case MULTI_THREADS:
          mThreadStrategyForRendering = ThreadStrategyForRendering.PART_ON_LAYOUT;
          break;
        default:
          return;
      }
      nativeAttachEngineToUIThread(mNativePtr, mNativeLifecycle);
      onThreadStrategyUpdated();
      markEngineIdle();
    }
  }

  public void detachEngineFromUIThread() {
    if (mNativePtr != 0) {
      if (!UIThreadUtils.isOnUiThread()) {
        LLog.e(TAG, "detachEngineFromUIThread should be called on ui thread, url: " + mUrl);
        return;
      }
      synchronized (this) {
        if (mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI
            && mStaticPageHost != null && mStaticPageHost.isRegistered()) {
          LLog.e(TAG, "Static page direct load does not support switching to MOST_ON_TASM");
          return;
        }
      }
      if (checkEngineFallbackAndLoad(true)) {
        onThreadStrategyUpdated();
        return;
      }
      switch (mThreadStrategyForRendering) {
        case ALL_ON_UI:
          mThreadStrategyForRendering = ThreadStrategyForRendering.MOST_ON_TASM;
          disableEngineBeReused();
          break;
        case PART_ON_LAYOUT:
          mThreadStrategyForRendering = ThreadStrategyForRendering.MULTI_THREADS;
          break;
        default:
          return;
      }
      nativeDetachEngineFromUIThread(mNativePtr, mNativeLifecycle);
      onThreadStrategyUpdated();
    }
  }

  private void onThreadStrategyUpdated() {
    mAsyncRender = (mThreadStrategyForRendering == ThreadStrategyForRendering.MULTI_THREADS
        || mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM);
    if (mLynxContext != null) {
      if (mLynxContext.enableEventReporter()) {
        LynxEventReporter.updateGenericInfo(LynxEventReporter.PROP_NAME_THREAD_MODE,
            mThreadStrategyForRendering.id(), mLynxContext.getInstanceId());
      }
      if (mThreadStrategyForRendering == ThreadStrategyForRendering.MOST_ON_TASM
          || mThreadStrategyForRendering == ThreadStrategyForRendering.ALL_ON_UI) {
        mLynxContext.setLayoutThreadChanged(true);
      }
    }
  }

  private void disableEngineBeReused() {
    mEnableReuseEngine = false;
    if (mLynxEngineRef != null) {
      mLynxEngineRef.destroy();
      mLynxEngineRef = null;
    }
  }

  private void loadTemplateByteBuffer(ByteBuffer buffer, TemplateData initData, String url,
      boolean isPrePainting, int options, boolean enableRecycleTemplateBundle,
      NativeFacade.Callback callback, TimingOption timingOption) {
    if (buffer == null) {
      LLog.e(TAG, "Load Template with null template");
      return;
    }

    nativeLoadTemplate(url, null, buffer, null, isPrePainting, enableRecycleTemplateBundle,
        initData, options, timingOption, callback);
  }

  private void loadTemplate(byte[] template, TemplateData initData, String url,
      boolean isPrePainting, boolean enableRecycleTemplateBundle, NativeFacade.Callback callback,
      TimingOption timingOption) {
    if (template == null) {
      LLog.e(TAG, "Load Template with null template");
      return;
    }

    nativeLoadTemplate(url, template, null, null, isPrePainting, enableRecycleTemplateBundle,
        initData, 0, timingOption, callback);
  }

  private void loadLynxMLInternal(String source, TemplateData initData, String url,
      NativeFacade.Callback callback, TimingOption timingOption) {
    NativeFacade facade = mNativeFacade;
    long nativePtr = mNativePtr;
    long nativeLifecycle = mNativeLifecycle;
    if (facade == null || nativePtr == 0 || !isNativeLifecycleValid(nativeLifecycle)) {
      LLog.e(TAG, "Load LynxML before inited");
      return;
    }
    if (source == null) {
      LLog.e(TAG, "Load LynxML with null source");
      return;
    }

    if (mDevTool != null) {
      mDevTool.attachToDebugBridge(url);
    }
    facade.setUrl(url);
    facade.setCallback(callback);
    byte[] sourceBytes = source.getBytes(StandardCharsets.UTF_8);
    facade.setSize(sourceBytes.length);

    long initDataNativePtr = 0;
    String processorName = null;
    boolean readOnly = false;
    if (initData != null) {
      initData.flush();
      initDataNativePtr = initData.getNativePtr();
      processorName = initData.processorName();
      readOnly = initData.isReadOnly();
      initData.markConsumed();
    }

    timingOption.markTiming(TimingConstants.FFI_START);
    nativeLoadLynxML(nativePtr, nativeLifecycle, url, sourceBytes, initDataNativePtr, readOnly,
        processorName, initData, timingOption.toJavaOnlyMap());
  }

  private void loadTemplateBundle(TemplateBundle bundle, String url, TemplateData initData,
      boolean isPrePainting, int options, NativeFacade.Callback callback,
      TimingOption timingOption) {
    NativeFacade facade = mNativeFacade;
    long nativePtr = mNativePtr;
    long nativeLifecycle = mNativeLifecycle;
    if ((facade == null) || (nativePtr == 0) || !isNativeLifecycleValid(nativeLifecycle)) {
      LLog.e(TAG, "LoadTemplateBundle before inited");
      return;
    }
    if (bundle == null || !bundle.isValid()) {
      String errorMsg = "LoadTemplateBundle with null bundle or invalid bundle";
      LLog.e(TAG, errorMsg);
      LynxError lynxError = new LynxError(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_BUNDLE, errorMsg);
      lynxError.setRootCause(bundle == null ? "bundle is null" : bundle.getErrorMessage());
      facade.reportError(lynxError);
      return;
    }

    long initDataNativePtr = 0;
    String processorName = null;
    boolean read_only = false;
    if (initData != null) {
      initData.flush();
      initDataNativePtr = initData.getNativePtr();
      processorName = initData.processorName();
      read_only = initData.isReadOnly();
      initData.markConsumed();
    }

    if (initDataNativePtr == 0) {
      LLog.e(TAG, "LoadTemplateBundle with zero templateData");
    }

    facade.setUrl(url);
    facade.setCallback(callback);
    facade.setSize(bundle.getTemplateSize());
    if (mDevTool != null) {
      mDevTool.attachToDebugBridge(url);
    }
    PageConfig.attachPageConfig(bundle.getPageConfig(), mLynxContext, mLynxUIRender);
    timingOption.markTiming(TimingConstants.FFI_START);
    nativeLoadTemplateBundleByPreParsedData(nativePtr, nativeLifecycle, url, bundle.getNativePtr(),
        isPrePainting, initDataNativePtr, read_only, processorName, initData, options,
        timingOption.toJavaOnlyMap());
  }

  private void loadSSRData(
      String url, byte[] ssr, TemplateData templateData, NativeFacade.Callback callback) {
    NativeFacade facade = mNativeFacade;
    long nativePtr = mNativePtr;
    long nativeLifecycle = mNativeLifecycle;
    if ((facade == null) || (nativePtr == 0) || !isNativeLifecycleValid(nativeLifecycle)) {
      LLog.e(TAG, "Load ssr data before inited");
      return;
    }
    if (ssr == null) {
      LLog.e(TAG, "Load ssr data  with null template");
      return;
    }
    long templateDataNativePtr = 0;
    String processorName = null;
    boolean readOnly = false;
    if (templateData != null) {
      templateData.flush();
      templateDataNativePtr = templateData.getNativePtr();
      processorName = templateData.processorName();
      readOnly = templateData.isReadOnly();
    }
    facade.setCallback(callback);
    nativeLoadSSRDataByPreParsedData(nativePtr, nativeLifecycle, url, ssr, templateDataNativePtr,
        readOnly, processorName, templateData);
  }

  private void nativeLoadTemplate(String url, byte[] template, ByteBuffer buffer,
      @Nullable LynxResourceHandle handle, boolean isPrePainting,
      boolean enableRecycleTemplateBundle, TemplateData templateData, int option,
      TimingOption timingOption, NativeFacade.Callback callback) {
    NativeFacade facade = mNativeFacade;
    long nativePtr = mNativePtr;
    long nativeLifecycle = mNativeLifecycle;
    if (facade == null || nativePtr == 0 || !isNativeLifecycleValid(nativeLifecycle)) {
      LLog.e(TAG, "Load Template before inited");
      return;
    }

    ILynxSecurityService securityService =
        LynxServiceCenter.inst().getService(ILynxSecurityService.class);
    if (handle == null && securityService != null) {
      // Do Security Check;
      timingOption.markTiming(TimingConstants.VERIFY_TASM_START);
      SecurityResult result = securityService.verifyTASM(
          getLynxView(), template, buffer, url, ILynxSecurityService.LynxTasmType.TYPE_TEMPLATE);
      timingOption.markTiming(TimingConstants.VERIFY_TASM_END);
      if (!result.isVerified()) {
        facade.reportError(new LynxError(
            LynxSubErrorCode.E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE, result.getErrorMsg()));
        return;
      }
    }

    if (mDevTool != null) {
      mDevTool.attachToDebugBridge(url);
    }
    facade.setUrl(url);
    facade.setCallback(callback);

    long templateDataNativePtr = 0;
    String processorName = null;
    boolean readOnly = false;
    if (templateData != null) {
      templateData.flush();
      templateDataNativePtr = templateData.getNativePtr();
      processorName = templateData.processorName();
      readOnly = templateData.isReadOnly();
      templateData.markConsumed();
    }

    if (handle != null) {
      int[] resultMeta = new int[2];
      byte[] errorBytes;
      try {
        boolean nativeVerification =
            securityService != null && securityService.initializeNativeVerification();
        errorBytes = nativeLoadTemplateResourceHandleByPreParsedData(nativePtr, nativeLifecycle,
            url, handle, isPrePainting, enableRecycleTemplateBundle, templateDataNativePtr,
            readOnly, processorName, templateData, option, timingOption.toJavaOnlyMap(),
            getLynxView(), securityService, nativeVerification,
            url.getBytes(StandardCharsets.UTF_8), resultMeta);
      } catch (RuntimeException | LinkageError error) {
        onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE, error.toString());
        return;
      }
      if (errorBytes != null) {
        String errorMessage = new String(errorBytes, StandardCharsets.UTF_8);
        if (resultMeta[1] == LynxSubErrorCode.E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE) {
          facade.reportError(
              new LynxError(LynxSubErrorCode.E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE, errorMessage));
        } else {
          onErrorOccurred(LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE, errorMessage);
        }
        return;
      }
      if (resultMeta[0] > 0) {
        facade.setSize(resultMeta[0]);
      }
      return;
    }

    // SecurityService is null, or Verified;
    timingOption.markTiming(TimingConstants.FFI_START);

    if (buffer != null) {
      facade.setSize(buffer.position());
      nativeLoadTemplateBufferByPreParsedData(nativePtr, nativeLifecycle, url, buffer,
          isPrePainting, enableRecycleTemplateBundle, templateDataNativePtr, readOnly,
          processorName, templateData, option, timingOption.toJavaOnlyMap());
    } else if (template != null) {
      facade.setSize(template.length);
      nativeLoadTemplateByPreParsedData(nativePtr, nativeLifecycle, url, template, isPrePainting,
          enableRecycleTemplateBundle, templateDataNativePtr, readOnly, processorName, templateData,
          option, timingOption.toJavaOnlyMap());
    } else {
      LLog.e(TAG, "loadTemplate with empty template or buffer.");
    }
  }

  public boolean registerLazyBundle(String url, TemplateBundle bundle) {
    String errorMsg = null;
    String originCause = null;
    if (TextUtils.isEmpty(url)) {
      errorMsg = "url is empty";
    } else if (bundle == null) {
      errorMsg = "bundle is null";
    } else if (!bundle.isValid()) {
      errorMsg = "bundle is invalid";
      originCause = bundle.getErrorMessage();
    } else if (!nativeRegisterLazyBundle(
                   mNativePtr, mNativeLifecycle, url, bundle.getNativePtr())) {
      errorMsg = "input bundle is not from a valid template bundle.";
    }
    if (errorMsg != null) {
      LynxError lynxError = new LynxError(LynxSubErrorCode.E_LAZY_BUNDLE_LOAD_BAD_BUNDLE, errorMsg);
      lynxError.setRootCause(originCause);
      lynxError.addCustomInfo("component_url", url);
      if (mNativeFacade != null) {
        mNativeFacade.reportError(lynxError);
      }
      return false;
    }
    return true;
  }

  public synchronized void updateGlobalPropsInternal(TemplateData globalProps) {
    if (globalProps == null) {
      return;
    }
    globalProps.flush();
    long propPtr = globalProps.getNativePtr();
    if (propPtr == 0) {
      LLog.e(TAG, "updateGlobalProps with zero templateData");
      return;
    }
    nativeUpdateGlobalProps(mNativePtr, mNativeLifecycle, propPtr);
  }

  private void attachPiper(LynxBackgroundRuntime runtime, LynxModuleFactory moduleFactory) {
    mNativeFacade.setModuleFactory(moduleFactory);

    nativeAttachRuntime(mNativePtr, mNativeLifecycle, runtime.getNativePtr());
    String jsGroupThreadName = getJSGroupThreadNameIfNeed();
    WeakReference<LynxContext> weakContext = mNativeFacade.getLynxContext();
    mJSProxy = new JSProxy(mNativePtr, weakContext, jsGroupThreadName);
    mNativeFacade.setJSProxy(mJSProxy);
    LynxContext context = weakContext.get();
    if (context != null) {
      LLog.i(TAG, "set JSGroupThreadName to lynx context: " + jsGroupThreadName);
      context.setJSGroupThreadName(jsGroupThreadName);
    }
  }

  public LynxEngineProxy getEngineProxy() {
    return mEngineProxy;
  }

  private void initPiper() {
    TraceEvent.beginSection(TraceEventDef.TEMPLATE_RENDER_INIT_PIPER);
    initPiperInternal();
    TraceEvent.endSection(TraceEventDef.TEMPLATE_RENDER_INIT_PIPER);
  }

  private void initPiperInternal() {
    boolean useQuickJSEngine = mLynxRuntimeOptions.useQuickJSEngine();
    if (useQuickJSEngine) {
      LLog.i(TAG, "force use quick js engine");
    } else {
      LLog.i(TAG, "useQuickJSEngine is false");
    }

    nativeInitRuntime(mNativePtr, mResourceLoader, mModuleFactory, getGroupID(),
        getMonitoringGroupLabel(), getPreloadJSPath(), mLynxRuntimeOptions.getBytecodeSourceUrl(),
        mLynxRuntimeOptions.calcRuntimeFlags(false, mEnablePendingJsTask),
        lynxUIRenderer().getUIDelegatePtr());
    String jsGroupThreadName = getJSGroupThreadNameIfNeed();
    WeakReference<LynxContext> weakContext = mNativeFacade.getLynxContext();
    mJSProxy = new JSProxy(mNativePtr, weakContext, jsGroupThreadName);
    mNativeFacade.setJSProxy(mJSProxy);
    if (weakContext.get() != null) {
      LLog.i(TAG, "set JSGroupThreadName to lynx context: " + jsGroupThreadName);
      weakContext.get().setJSGroupThreadName(jsGroupThreadName);
    }
  }

  private void runOnLayoutThread(Runnable runnable) {
    if (runnable == null) {
      return;
    }
    LynxLayoutProxy layoutProxy = getOrCreateLayoutProxy();
    if (layoutProxy != null) {
      layoutProxy.runOnLayoutThread(runnable);
    }
  }

  @Nullable
  private LynxLayoutProxy getOrCreateLayoutProxy() {
    LynxLayoutProxy layoutProxy = mLayoutProxy;
    if (layoutProxy != null) {
      return layoutProxy;
    }
    synchronized (mNativeShellLifecycleLock) {
      layoutProxy = mLayoutProxy;
      if (layoutProxy == null && !mIsDestroyed.get() && mNativePtr != 0) {
        layoutProxy = new LynxLayoutProxy(mNativePtr);
        mLynxContext.setLayoutProxy(layoutProxy);
        mLayoutProxy = layoutProxy;
      }
      return layoutProxy;
    }
  }

  private void initEngineAndLayoutProxies() {
    mEngineProxy = new LynxEngineProxy(mNativePtr);
    mNativeFacade.setEngineProxy(mEngineProxy);
    if (mLynxContext == null) {
      LLog.e(TAG, "mLynxContext is null, can not set LayoutProxy");
    } else {
      mLynxContext.setEngineProxy(mEngineProxy);
    }
  }

  // TODO(hexionghui): This interface will be deleted later. Since
  // LynxSendCustomEventRunnable
  // relies on this interface, it cannot be deleted temporarily.
  public void sendCustomEvent(@NonNull LynxCustomEvent event) {
    LynxContext context = mLynxContext;
    if (context == null) {
      LLog.e(
          TAG, "sendCustomEvent event: " + event.getName() + " failed since mLynxContext is null.");
      return;
    }
    if (context.getEventEmitter() == null) {
      LLog.e(TAG,
          "sendCustomEvent event: " + event.getName()
              + " failed since mLynxContext.getEventEmitter() is null.");
      return;
    }
    context.getEventEmitter().sendCustomEvent(event);
  }

  public long getListEngineProxy() {
    return nativeGetListEngineProxy(mNativePtr, mNativeLifecycle);
  }

  public JavaOnlyMap getListPlatformInfo(int listSign) {
    return nativeGetListPlatformInfo(mNativePtr, mNativeLifecycle, listSign);
  }

  public void renderChild(int listSign, int index, long operationId) {
    nativeRenderChild(mNativePtr, mNativeLifecycle, listSign, index, operationId);
  }

  public void updateChild(int listSign, int oldSign, int newIndex, long operationId) {
    nativeUpdateChild(mNativePtr, mNativeLifecycle, listSign, oldSign, newIndex, operationId);
  }

  public void removeChild(int listSign, int childSign) {
    nativeRemoveChild(mNativePtr, mNativeLifecycle, listSign, childSign);
  }

  public int obtainChild(
      int listSign, int index, long operationId, boolean enableReuseNotification) {
    return nativeObtainChild(
        mNativePtr, mNativeLifecycle, listSign, index, operationId, enableReuseNotification);
  }

  public void recycleChild(int listSign, int childSign) {
    nativeRecycleChild(mNativePtr, mNativeLifecycle, listSign, childSign);
  }

  public void obtainChildAsync(int listSign, int index, long operationId) {
    nativeObtainChildAsync(mNativePtr, mNativeLifecycle, listSign, index, operationId);
  }

  public void recycleChildAsync(int listSign, int childSign) {
    nativeRecycleChildAsync(mNativePtr, mNativeLifecycle, listSign, childSign);
  }

  public void scrollByListContainer(
      int containerSign, float x, float y, float originalX, float originalY) {
    nativeScrollByListContainer(
        mNativePtr, mNativeLifecycle, containerSign, x, y, originalX, originalY);
  }

  public void scrollToPosition(
      int containerSign, int position, float offset, int align, boolean smooth) {
    nativeScrollToPosition(
        mNativePtr, mNativeLifecycle, containerSign, position, offset, align, smooth);
  }

  public void scrollStopped(int containerSign) {
    nativeScrollStopped(mNativePtr, mNativeLifecycle, containerSign);
  }

  private String getJSGroupThreadNameIfNeed() {
    if (mGroup != null && mGroup.enableJSGroupThread()) {
      return mGroup.getJSGroupThreadNameOrDefault();
    }
    return "";
  }

  long getLynxShellHandle(LynxView owner) {
    if (!UIThreadUtils.isOnUiThread() || mBodyView != owner || mNativeLifecycle == 0
        || mIsDestroyed.get() || mHasDestroy || mDestroying
        || (mLynxEngineRef != null && !mLynxEngineRef.isCurrentTemplateRender(this))) {
      return 0;
    }
    return mNativePtr;
  }

  private void destroyLynxEngine() {
    synchronized (mNativeShellLifecycleLock) {
      if (!mIsDestroyed.compareAndSet(false, true)) {
        return;
      }
    }
    boolean shouldCacheLynxEngine = shouldCacheLynxEngine();
    if (mLynxUIRender != null && !shouldCacheLynxEngine) {
      mLynxUIRender.onDestroyTemplateRenderer();
    }

    if (mNativeFacade != null) {
      mNativeFacade.destroyAnyThreadPart();
    }

    // need ensure destroy native on ui thread
    UIThreadUtils.runOnUiThreadImmediately(
        new DestroyTask(mNativePtr, mNativeLifecycle, this, mNativeFacade));
    mRuntime = null;

    if (shouldCacheLynxEngine) {
      LynxEngine lynxEngine = mLynxEngineRef;
      lynxEngine.detachFromLynxView();
      mCacheManager.setLynxEngine(lynxEngine);
    } else if (mEnableReuseEngine && mLynxEngineRef != null
        && (mLynxEngineRef.tryBeReusing() || !mLynxEngineRef.hasLoaded())) {
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          mLynxEngineRef.destroy();
        }
      });
    }

    if (platformCallBackMap != null) {
      platformCallBackMap.clear();
    }

    if (mJSProxy != null) {
      mJSProxy.destroy();
      mJSProxy = null;
    }

    if (mEngineProxy != null) {
      mEngineProxy.destroy();
    }

    LynxLayoutProxy layoutProxy = mLayoutProxy;
    mLayoutProxy = null;
    if (layoutProxy != null) {
      layoutProxy.destroy();
    }
    mTasmPlatformInvoker = null;
    mNativeFacade = null;
    mNativeLifecycle = 0;
    mNativePtr = 0;
  }

  private boolean shouldCacheLynxEngine() {
    return mEnableCacheEngine && mCacheManager != null && mLynxEngineRef != null
        && mLynxEngineRef.hasLoaded();
  }

  private static class DestroyTask implements Runnable {
    private long mNativePtr;
    private long mNativeLifecycle;
    private volatile NativeFacade mNativeFacade;
    private LynxTemplateRender mRenderer;

    public DestroyTask(long nativePtr, long nativeLifecycle, LynxTemplateRender renderer,
        NativeFacade nativeFacade) {
      mNativePtr = nativePtr;
      mNativeLifecycle = nativeLifecycle;
      mRenderer = nativePtr != 0 ? renderer : null;
      mNativeFacade = nativeFacade;
    }

    @Override
    public void run() {
      LynxTemplateRender renderer = mRenderer;
      if (mNativePtr != 0 && renderer != null) {
        synchronized (renderer.mNativeShellLifecycleLock) {
          if (mNativeLifecycle == NATIVE_LIFECYCLE_LOCK_FREE
              || nativeLifecycleTryTerminate(mNativeLifecycle)) {
            nativeDestroy(mNativePtr);
            mNativePtr = 0;
            mNativeLifecycle = 0;
            mRenderer = null;
          } else {
            // retry later
            UIThreadUtils.runOnUiThread(this, 1);
          }
        }
      }
      if (mNativeFacade != null) {
        mNativeFacade.destroyUiThreadPart();
        mNativeFacade = null;
      }
    }
  }

  private static class UpdateMemoryUsageTask implements Runnable {
    private final WeakReference<LynxTemplateRender> mRenderRef;

    UpdateMemoryUsageTask(LynxTemplateRender render) {
      mRenderRef = new WeakReference<>(render);
    }

    @Override
    public void run() {
      LynxTemplateRender render = mRenderRef.get();
      if (render == null) {
        return;
      }
      render.mIsMemoryCollecting = false;
      PerformanceController perfController = render.mPerformanceController;
      if (perfController == null) {
        return;
      }
      ILynxUIRenderer renderer = render.mLynxUIRender;
      if (renderer == null) {
        return;
      }
      LynxUIOwner uiOwner = renderer.lynxUIOwner();
      if (uiOwner == null) {
        return;
      }
      perfController.updateMemoryUsage(uiOwner.getMemoryUsage());
    }
  }

  // Remember: this MUST be a static class, to avoid an implicit ref back to the
  // owning ReferredObject instance which would defeat GC of that object.
  private static class CleanupOnUiThread implements Runnable {
    private long mNativePtr;

    public CleanupOnUiThread(long nativePtr) {
      mNativePtr = nativePtr;
    }

    @Override
    public void run() {
      if (mNativePtr == 0) {
        return;
      }
      nativeLifecycleDestroy(mNativePtr);
      mNativePtr = 0;
    }
  }

  private boolean getAutoExpose() {
    return mLynxContext != null && mLynxContext.getAutoExpose();
  }

  private boolean isNativeLifecycleValid(long nativeLifecycle) {
    return nativeLifecycle != 0;
  }

  private String getGroupID() {
    return mGroup != null ? mGroup.getID() : LynxGroup.SINGNLE_GROUP;
  }

  private String getMonitoringGroupLabel() {
    if (mGroup == null) {
      return "";
    }
    String groupLabel = mGroup.getMonitoringGroupLabel();
    return groupLabel != null ? groupLabel : "";
  }

  @Nullable
  private String[] getPreloadJSPath() {
    return mGroup != null ? mGroup.getPreloadJSPaths() : null;
  }

  private void recreateLynxUIRenderer() {
    mLynxUIRender = mLynxViewConfigProvider.getUIRendererCreator().createLynxUIRender();
    mBodyView.setLynxUIRendererInternal(mLynxUIRender);
  }

  public ILynxUIRenderer lynxUIRenderer() {
    if (mLynxUIRender == null) {
      if (mBodyView != null) {
        mLynxUIRender = mBodyView.getLynxUIRendererInternal();
      } else {
        // for context free.
        mLynxUIRender = mLynxViewConfigProvider.getUIRendererCreator().createLynxUIRender();
      }
    }
    return mLynxUIRender;
  }

  void dispatchMessageEvent(ReadableMap event) {
    if (mNativePtr != 0) {
      nativeDispatchMessageEvent(mNativePtr, mNativeLifecycle, event);
    }
  }

  private void updateMetaDataInternal(TemplateData data, TemplateData globalProps) {
    if (data == null && globalProps == null) {
      LLog.e(TAG, "updateMetaData with null data and null globalProps.");
      return;
    }

    long dataPtr = 0;
    String processorName = null;
    boolean readOnly = false;
    if (data != null) {
      data.flush();
      dataPtr = data.getNativePtr();
      processorName = data.processorName();
      readOnly = data.isReadOnly();
    }

    long globalPropsPtr = 0;
    if (globalProps != null) {
      globalProps.flush();
      globalPropsPtr = globalProps.getNativePtr();
    }

    nativeUpdateMetaData(
        mNativePtr, mNativeLifecycle, dataPtr, processorName, readOnly, data, globalPropsPtr);
  }

  private void setThemeInternal(LynxTheme theme) {
    if (theme == null) {
      return;
    }

    HashMap<String, HashMap> configMap = new HashMap<String, HashMap>();
    theme.addToHashMap(configMap, "theme");

    ByteBuffer buffer = LepusBuffer.INSTANCE.encodeMessage(configMap);
    if (buffer != null) {
      nativeUpdateConfig(mNativePtr, mNativeLifecycle, buffer, buffer.position());
    }
  }

  private void tryRegisterLynxEngineReused() {
    if (mEnableCacheEngine && mLynxEngineRef != null) {
      mLynxEngineRef.updateLynxEngineState(LynxEngine.LynxEngineState.READY_BE_REUSED);
      return;
    }
    if (!mEnableReuseEngine) {
      return;
    }

    if (mLynxContext != null && mLynxUIRender != null && mLynxUIRender.getLynxRootUI() != null) {
      mLynxContext.setPlatformMeasureWidthCache(mLynxUIRender.getLynxRootUI().getWidth());
      mLynxContext.setPlatformMeasureHeightCache(mLynxUIRender.getLynxRootUI().getHeight());
    }

    if (mLynxEngineRef != null) {
      // When registering into the cache, we do not remove the reference or actively
      // detach it to
      // support on-demand processing.
      int currentEmbeddedPipelineCounter = mEmbeddedPipelineCounter.decrementAndGet();
      if (currentEmbeddedPipelineCounter == 0) {
        mLynxEngineRef.registerLynxEngineReused();
      } else {
        LLog.e(TAG,
            "Can not call registerLynxEngineReused, because next pipeline is running. "
                + "mEmbeddedPipelineCounter:" + mEmbeddedPipelineCounter.get());
      }
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public LynxViewBuilder getLynxViewBuilder() {
    LynxViewBuilder builder =
        new LynxViewBuilder().setLynxViewGroup(mLynxViewBuilder.lynxViewGroup);
    builder.setUIRendererCreator(mLynxViewBuilder.getUIRendererCreator())
        .setFontLoader(mLynxViewBuilder.fontLoader)
        .setImageFetcher(mLynxViewBuilder.imageFetcher)
        .setLynxImageConfig(mLynxViewBuilder.mLynxImageConfig)
        .setImageCustomParam(mLynxViewBuilder.mImageCustomParam)
        .setFontScale(mLynxViewBuilder.getFontScale())
        .setColorScheme(mLynxViewBuilder.getColorScheme())
        .setEnablePreUpdateData(true)
        .setEnableMultiAsyncThread(mLynxViewBuilder.isEnableMultiAsyncThread())
        .setEnableNativeLifecycleOptimization(
            mLynxViewBuilder.isNativeLifecycleOptimizationEnabled())
        .setLynxGroup(mLynxViewBuilder.getLynxGroup())
        .setDynamicComponentFetcher(mLynxViewBuilder.fetcher)
        .setEnableUnifiedPipeline(mLynxViewBuilder.isEnableUnifiedPipeline())
        .setEnableGenericResourceFetcher(
            mLynxViewBuilder.getLynxRuntimeOptions().isEnableGenericResourceFetcher());

    builder.mergeLynxRuntimeOptions(mLynxViewBuilder.getLynxRuntimeOptions())
        .setScreenSize(mLynxViewBuilder.getScreenWidth(), mLynxViewBuilder.getScreenHeight())
        .setThreadStrategyForRendering(mLynxViewBuilder.getThreadStrategy());
    builder.setCustomBehaviorRegistry(mLynxViewBuilder.getBehaviorRegistry());
    Float density = mLynxViewBuilder.getDensity();
    if (density != null) {
      builder.setDensity(density);
    }
    return builder;
  }

  void detachLynxEngineWrapper() {
    if (!mEnableReuseEngine && !mEnableCacheEngine) {
      return;
    }
    onTraceEventBegin(TraceEventDef.TEMPLATE_RENDER_DETACH_LYNX_ENGINE);
    if (getLynxContext() != null && getLynxContext().getUIBody() != null) {
      getLynxContext().getUIBody().detachUIBodyView();
    }
    if (mLynxEngineRef != null) {
      mLynxUIRender = null;
      if (mBodyView != null) {
        mBodyView.setLynxUIRendererInternal(null);
      }
      mLynxEngineRef = null;
      mTasmPlatformInvoker = null;
      LLog.i(TAG, this + ", call detachLynxEngineWrapper");
      if (mNativePtr != 0) {
        nativeDetachLynxEngineWrapper(mNativePtr, mNativeLifecycle);
      }
    }
    onTraceEventEnd(TraceEventDef.TEMPLATE_RENDER_DETACH_LYNX_ENGINE);
  }

  public void setAttachLynxPageUICallback(UIBodyView.attachLynxPageUICallback callback) {
    if (mLynxContext != null && mLynxContext.getLynxUIOwner() != null) {
      mLynxContext.getLynxUIOwner().setAttachLynxPageUICallback(callback);
    }
  }

  @Override
  public void checkFallbackForLynxEvent(boolean enableAsync) {
    checkEngineFallbackAndLoad(enableAsync);
  }

  @CalledByNative
  private void getDataBack(ByteBuffer buffer, int tag) {
    LynxGetDataCallback callback = mCallbackSparseArray.get(tag);
    Object object = LepusBuffer.INSTANCE.decodeMessage(buffer);
    if (object instanceof Map) {
      callback.onSuccess(JavaOnlyMap.from(((Map) object)));
    } else {
      callback.onFail("LynxView GetData Failed");
    }
  }

  @CalledByNative
  private static Object decodeByteBuffer(ByteBuffer buffer) {
    if (buffer != null) {
      return LepusBuffer.INSTANCE.decodeMessage(buffer);
    }
    return null;
  }

  @RestrictTo({RestrictTo.Scope.LIBRARY})
  public void addRuntimeLifecycleListener(@NonNull RuntimeLifecycleListener listener) {
    if (null == listener || null == mJSProxy) {
      LLog.w(TAG, "add a null lifecycle listener or js proxy is null.");
      return;
    }
    mJSProxy.addLifecycleListener(listener);
  }

  public static class LogLynxViewClient extends LynxViewClient {
    private long mStartLoadTime = 0;

    @Override
    public void onPageStart(String url) {
      mStartLoadTime = System.currentTimeMillis();
    }

    @Override
    public void onLoadSuccess() {
      LLog.d(TAG, "onLoadSuccess time: " + (System.currentTimeMillis() - mStartLoadTime));
    }

    @Override
    public void onFirstScreen() {
      LLog.d(TAG, "onFirstScreen time: " + (System.currentTimeMillis() - mStartLoadTime));
    }

    @Override
    public void onPageUpdate() {
      LLog.d(TAG, "onPageUpdate time:" + (System.currentTimeMillis() - mStartLoadTime));
    }

    @Override
    public void onDataUpdated() {
      LLog.d(TAG, "onDataUpdated time:" + (System.currentTimeMillis() - mStartLoadTime));
    }
  }

  private static native long nativeGenerateViewId();

  private static native long nativeCreate(long viewId, long runtimePtr, Object nativeFacade,
      Object performanceController, Object loader, int renderStrategy,
      boolean enableLayoutSafePoint, boolean enableLayoutOnly, int screenWidth, int screenHeight,
      float density, String locale, boolean enableJSRuntime, boolean enableMultiAsyncThread,
      boolean enablePreUpdateData, boolean enableVSyncAlignedMessageLoop,
      boolean enableAsyncHydration, boolean enableJSGroupThread, String jsGroupThreadName,
      Object tasmPlatformInvoker, long whiteboard, long uiDelegate, boolean useInvokeUIMethod,
      boolean longTaskMonitorDisabled, boolean forceLayoutOnBackgroundThread,
      boolean enableUnifiedPipeline, int embeddedMode, boolean has_logic_executor,
      boolean debuggable, long enginePtr, Object moduleFactory);

  private static native void nativeRebuildLynxEngine(
      long ptr, long lifecycle, long uiDelegate, Object tasmPlatformInvoker, Object moduleFactory);

  private static native void nativeDestroy(long ptr);

  private static native long nativeLifecycleCreate();

  private static native boolean nativeLifecycleTryTerminate(long lifecycle);

  private static native void nativeLifecycleDestroy(long lifecycle);

  private static native int nativeGetInstanceId(long ptr, long lifecycle);

  private static native void nativeAttachRuntime(long ptr, long lifecycle, long backgroundRuntime);

  private static native void nativeInitRuntime(long ptr, LynxResourceLoader resourceLoader,
      LynxModuleFactory moduleFactory, String groupId, String monitoringGroupLabel,
      String[] preloadJSPaths, String bytecodeSourceUrl, int runtimeFlags, long uiDelegate);

  private static native void nativeOnLynxEngineCreated(long ptr, long uiDelegatePtr);

  private static native byte[] nativeGetLynxUITree(long uiDelegatePtr);

  private static native byte[] nativeGetUINodeInfo(long uiDelegatePtr, int id);

  private static native int nativeSetUIStyle(
      long uiDelegatePtr, int id, String name, String content);

  private static native void nativeStartRuntime(long ptr, long lifecycle);

  private static native void nativeProcessRender(long ptr, long lifecycle);

  private static native void nativeSetEnableUIFlush(
      long ptr, long lifecycle, boolean enableUIFlush);

  private static native void nativeOnEnterForeground(long ptr, long lifecycle);

  private static native void nativeOnEnterBackground(long ptr, long lifecycle);

  // load template && component
  // FIXME(songshourui.null): only use templateData later
  private static native void nativeLoadSSRDataByPreParsedData(long ptr, long lifecycle, String url,
      byte[] temp, long data, boolean readOnly, String processorName, TemplateData templateData);

  // FIXME(songshourui.null): only use templateData later
  private static native void nativeLoadTemplateByPreParsedData(long ptr, long lifecycle, String url,
      byte[] temp, boolean isPrePainting, boolean enableRecycleTemplateBundle, long data,
      boolean readOnly, String processorName, TemplateData templateData, int options,
      ReadableMap timingOption);

  private static native void nativeLoadLynxML(long ptr, long lifecycle, String url, byte[] source,
      long data, boolean readOnly, String processorName, TemplateData templateData,
      ReadableMap timingOption);

  // FIXME(songshourui.null): only use templateData later
  private static native void nativeLoadTemplateBundleByPreParsedData(long ptr, long lifecycle,
      String url, long bundlePtr, boolean isPrePainting, long data, boolean readOnly,
      String processorName, TemplateData templateData, int options, ReadableMap timingOption);

  private static native void nativeLoadTemplateBufferByPreParsedData(long ptr, long lifecycle,
      String url, ByteBuffer temp, boolean isPrePainting, boolean enableRecycleTemplateBundle,
      long data, boolean readOnly, String processorName, TemplateData templateData, int options,
      ReadableMap timingOption);

  private static native byte[] nativeLoadTemplateResourceHandleByPreParsedData(long ptr,
      long lifecycle, String url, LynxResourceHandle handle, boolean isPrePainting,
      boolean enableRecycleTemplateBundle, long data, boolean readOnly, String processorName,
      TemplateData templateData, int options, ReadableMap timingOption, ILynxSecurityTarget target,
      ILynxSecurityService service, boolean nativeVerification, byte[] urlBytes, int[] resultMeta);

  private static native void nativePreloadLazyBundles(long ptr, long lifecycle, String[] urls);

  private static native boolean nativeRegisterLazyBundle(
      long ptr, long lifecycle, String url, long bundlePtr);

  // update data
  // FIXME(songshourui.null): only use templateData later
  private static native void nativeUpdateDataByPreParsedData(long ptr, long lifecycle, long dataPtr,
      String processorName, boolean readOnly, TemplateData templateData, boolean is_reuse_engine);

  private static native void nativeUpdateMetaData(long ptr, long lifecycle, long dataPtr,
      String processorName, boolean readOnly, TemplateData templateData, long globalPropsPtr);

  // FIXME(songshourui.null): only use templateData later
  private static native void nativeResetDataByPreParsedData(long ptr, long lifecycle, long dataPtr,
      String processorName, boolean readOnly, TemplateData templateData);

  // FIXME(songshourui.null): only use templateData later
  private static native void nativeReloadTemplate(long ptr, long lifecycle, long dataPtr,
      long propPtr, String dataProcessorName, boolean dataReadOnly, Object globalProps,
      TemplateData templateData, ReadableMap timingOption);

  private static native void nativeUpdateConfig(
      long ptr, long lifecycle, ByteBuffer buffer, int length);

  private static native void nativeUpdateGlobalProps(long ptr, long lifecycle, long data);

  private static native void nativeUpdateScreenMetrics(
      long ptr, long lifecycle, int width, int height, float scale, long uiDelegate);

  private static native void nativeSetFontScale(long ptr, long lifecycle, float scale);

  private static native void nativeSetPlatformConfig(long ptr, long lifecycle, String jsonString);

  private static native void nativeUpdateFontScale(long ptr, long lifecycle, float scale);

  private static native void nativeUpdateColorScheme(
      long ptr, long lifecycle, int scheme, boolean useActLite);

  // layout
  private static native void nativeUpdateViewport(long ptr, long lifecycle, int width,
      int widthMode, int height, int heightMode, float scale, long uiDelegate, boolean needLayout);

  private static native void nativeSyncFetchLayoutResult(long ptr, long lifecycle);

  private static native void nativeEnforceRelayoutOnCurrentThreadWithUpdatedViewport(
      long ptr, long lifecycle, int width, int widthMode, int height, int heightMode);

  private static native void nativeSendGlobalEventToLepus(
      long ptr, long lifecycle, String name, ByteBuffer buffer, int length);

  private static native void nativeSendSsrGlobalEvent(
      long ptr, long lifecycle, String name, ByteBuffer buffer, int length);

  private static native void nativeTriggerEventBus(
      long ptr, long lifecycle, String name, ByteBuffer buffer, int length);

  // fetch data in native
  private native void nativeGetDataAsync(long ptr, long lifecycle, int tag);

  private static native Object nativeGetPageDataByKey(long ptr, long lifecycle, String[] keys);

  private static native JavaOnlyMap nativeGetAllJsSource(long ptr, long lifecycle);

  private static native boolean nativeTakeBTSHeapSnapshotToFile(
      long ptr, long lifecycle, String outputPath, Object callback);

  // list methods
  private static native void nativeRenderChild(
      long ptr, long lifecycle, int listSign, int index, long operationId);

  private static native void nativeUpdateChild(
      long ptr, long lifecycle, int listSign, int oldSign, int newIndex, long operationId);

  private static native void nativeRemoveChild(
      long ptr, long lifecycle, int listSign, int childSign);

  private static native int nativeObtainChild(long ptr, long lifecycle, int listSign, int index,
      long operationId, boolean enableReuseNotification);

  private static native void nativeRecycleChild(
      long ptr, long lifecycle, int listSign, int childSign);

  private static native void nativeObtainChildAsync(
      long ptr, long lifecycle, int listSign, int index, long operationId);

  private static native void nativeRecycleChildAsync(
      long ptr, long lifecycle, int listSign, int childSign);

  private native void nativeScrollByListContainer(
      long ptr, long lifecycle, int sign, float x, float y, float originalX, float originalY);

  private native void nativeScrollToPosition(
      long ptr, long lifecycle, int sign, int position, float offset, int align, boolean smooth);

  private native void nativeScrollStopped(long ptr, long lifecycle, int sign);

  private static native long nativeGetListEngineProxy(long ptr, long lifecycle);

  private static native JavaOnlyMap nativeGetListPlatformInfo(
      long ptr, long lifecycle, int listSign);

  private static native void nativeUpdateI18nResource(
      long ptr, long lifecycle, String key, String bytes, int status);

  private static native void nativeMarkDirty(long ptr, long lifecycle);

  private static native void nativeFlush(long ptr, long lifecycle);

  private static native void nativeSyncPackageExternalPath(long ptr, String path);

  private static native void nativeSetEnableBytecode(
      long ptr, long lifecycle, boolean enable, String url);

  private static native void nativeDispatchMessageEvent(
      long ptr, long lifecycle, ReadableMap event);

  private native void nativeSetSSRTimingData(long ptr, long lifecycle, String url, long data_size);

  private native JavaOnlyMap nativeGetAllTimingInfo(long ptr, long lifecycle);

  private native void nativeClearPipelineTimingInfo(long ptr, long lifecycle);

  private native void nativeSetLongTaskMonitorDisabled(long ptr, long lifecycle, boolean disabled);

  private native void nativeSetSessionStorageItem(
      long ptr, long lifecycle, String key, long value, boolean readonly);

  private native void nativeGetSessionStorageItem(
      long ptr, long lifecycle, String key, PlatformCallBack callback);

  private native double nativeSubscribeSessionStorage(
      long ptr, long lifecycle, String key, PlatformCallBack callBack);

  private native void nativeUnsubscribeSessionStorage(
      long ptr, long lifecycle, String key, double id);

  private native void nativeAttachEngineToUIThread(long ptr, long lifecycle);

  private native void nativeDetachEngineFromUIThread(long ptr, long lifecycle);

  private native void nativeSetExtensionDelegate(long ptr, long lifecycle, long delegatePtr);

  private native void nativeSetContextHasAttached(long ptr, long lifecycle);

  public native void nativeReattachLynxEngineWrapper(
      long ptr, long lifecycle, long engine_ptr, long proxy_ptr);

  public native void nativeDetachLynxEngineWrapper(long ptr, long lifecycle);
}

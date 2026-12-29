// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior;

import static android.os.Build.VERSION.SDK_INT;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.RenderNode;
import android.os.Build;
import android.text.TextUtils;
import android.util.DisplayMetrics;
import androidx.annotation.AnyThread;
import androidx.annotation.MainThread;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import com.lynx.devtoolwrapper.LynxBaseInspectorOwner;
import com.lynx.jsbridge.JSModule;
import com.lynx.jsbridge.LynxExtensionModule;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.ReadableArray;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.react.bridge.ReadableMapKeySetIterator;
import com.lynx.tasm.*;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.LynxConsumer;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.render.NativePaintingContext;
import com.lynx.tasm.behavior.shadow.ShadowNode;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxFlattenUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIBody.UIBodyView;
import com.lynx.tasm.behavior.ui.UIExposure;
import com.lynx.tasm.behavior.ui.accessibility.LynxAccessibilityWrapper;
import com.lynx.tasm.behavior.ui.frame.LynxFrameView;
import com.lynx.tasm.core.JSProxy;
import com.lynx.tasm.core.LynxEngineProxy;
import com.lynx.tasm.core.LynxLayoutProxy;
import com.lynx.tasm.event.LynxCustomEvent;
import com.lynx.tasm.eventreport.LynxEventReporter;
import com.lynx.tasm.fluency.FluencySample;
import com.lynx.tasm.fluency.FluencyTraceHelper;
import com.lynx.tasm.fontface.FontFace;
import com.lynx.tasm.group.ILynxViewRuntimeCacheManager;
import com.lynx.tasm.image.LynxImageConfig;
import com.lynx.tasm.image.model.LynxImageFetcher;
import com.lynx.tasm.loader.LynxFontFaceLoader;
import com.lynx.tasm.performance.PerformanceController;
import com.lynx.tasm.provider.LynxProviderRegistry;
import com.lynx.tasm.recording.LynxFrameRecorder;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import com.lynx.tasm.resourceprovider.media.LynxMediaResourceFetcher;
import com.lynx.tasm.resourceprovider.template.LynxTemplateResourceFetcher;
import com.lynx.tasm.service.ILynxTextService;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.utils.FontFaceParser;
import com.lynx.tasm.utils.LynxConstants;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONObject;

public abstract class LynxContext extends LynxBaseContext implements ExceptionHandler {
  private static final String TAG = "LynxContext";
  private static final String UIAPPEAREVENT = "uiappear";
  private static final String UIDISAPPEAREVENT = "uidisappear";

  private static ILynxTextService sLynxTextService;

  private ImageInterceptor mImageInterceptor;
  private ImageInterceptor mAsyncImageInterceptor;
  private JavaOnlyMap mCSSKeyframes = null;
  private final Map<String, ReadableMap> mCSSFontFaces = new HashMap<>();
  private EventEmitter mEventEmitter;
  private TouchEventDispatcher mTouchEventDispatcher = null;
  private IListNodeInfoFetcher mListNodeInfoFetcher;
  private WeakReference<JSProxy> mJSProxy;
  private WeakReference<PerformanceController> mPerfController = null;

  private WeakReference<LynxEngineProxy> mEngineProxy;
  private WeakReference<LynxLayoutProxy> mLayoutProxy;
  private UIBody mUIBody;
  private Map<String, FontFace> mParsedFontFace;
  private WeakReference<LynxUIOwner> mLynxUIOwner;
  private WeakReference<LynxIntersectionObserverManager> mIntersectionObserverManager;
  private String mTemplateUrl = null;
  private String mJSGroupThreadName = null;
  private Map<String, Object> mSharedData;
  private LynxViewClient mLynxViewClient = null;
  private WeakReference<LynxViewClientV2> mLynxViewClientV2 = null;
  private WeakReference<UIBodyView> mBodyView = null;
  private WeakReference<ShadowNodeOwner> mShadowNodeOwnerRef;
  private DisplayMetrics mVirtualScreenMetrics;
  private Boolean mEnableAsyncLoadImage;
  private LynxProviderRegistry providerRegistry;
  private LynxFontFaceLoader.Loader fontLoader;
  private List<PatchFinishListener> mPatchFinishListeners;
  private UIExposure mExposure = null;
  private ILynxViewRuntimeCacheManager lynxViewGroup;
  // for fresco monitor
  private Object mFrescoCallerContext = null;
  // for fresco disk cache choice
  private boolean mEnableImageSmallDiskCache = false;

  private boolean mPrefetchImageOnCreate = false;
  // default value is false
  private boolean mEnableAsyncImageCallback = false;

  private boolean mEnableImageResourceHint = false;

  private LynxBooleanOption mLongTaskMonitorEnabled = LynxBooleanOption.UNSET;

  private Map<String, Object> mContextData;

  private int mPlatformMeasureWidthCache;
  private int mPlatformMeasureHeightCache;

  private boolean mInPreLoad;

  // This ID is generated within LynxShell and represents the template instance.
  // mInstanceId is always a non-negative value, initialized to -1.
  // The instance ID is a unique identifier for each LynxShell created, incrementing automatically
  // with each creation. Note that within the same process, each instance ID is unique, but across
  // multiple processes, instance IDs may repeat. The primary purpose of instanceID is to
  // differentiate performance data among different LynxView instances within the same process.
  public static final int INSTANCE_ID_DEFAULT = -1;
  private int mInstanceId = INSTANCE_ID_DEFAULT;

  // Flatten UI enable force dark mode
  private boolean mForceDarkAllowed;
  private static boolean sSupportUsageHint = true;
  private Map<String, String> mImageCustomParams;
  private LynxImageConfig mLynxImageConfig;
  private Object mLynxExtraData;
  // Asynchronous image request switch controlled by client
  private boolean mForceImageAsyncRequest = false;

  private FluencyTraceHelper mFluencyTraceHelper;
  private volatile FluencySample.PageSampling mFluencyPageSampling;

  // generic resource fetcher api
  private LynxGenericResourceFetcher genericResourceFetcher;
  private LynxMediaResourceFetcher mediaResourceFetcher;
  private LynxTemplateResourceFetcher templateResourceFetcher;

  // Temporary flags for custom fetchers (experimental API)
  private boolean hasCustomGenericFetcher;
  private boolean hasCustomMediaFetcher;
  private boolean hasCustomTemplateFetcher;

  private Map<String, LynxExtensionModule> mExtensionModules = new HashMap<>();
  private LynxImageFetcher mImageFetcher;
  private Float mFontScale;

  private boolean mEnableVSyncAligned;

  private boolean mEnableAutoExpose;

  private PageConfig mPageConfig;

  private int embeddedMode = EmbeddedMode.UNSET;

  private final boolean mSkipViewInvalidate =
      LynxEnv.getBooleanFromExternalEnv(LynxEnvKey.ENABLE_SKIP_VIEW_INVALIDATE, false);

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public boolean canSkipViewInvalidate() {
    return mSkipViewInvalidate && !isFragmentLayerRenderOn();
  }

  private volatile boolean isFallbackProcess = false;

  private boolean mLayoutThreadChanged = false;

  private boolean mEnableEngineReuse = false;

  private String tapSlop = TouchEventDispatcher.mTapSlopDefault;

  private LynxFrameViewProvider mLynxFrameViewProvider;
  @Nullable private ClaySnapshotProvider mClaySnapshotProvider;
  private final LynxFrameRecorder.FrameCallback mFrameCallback = new ContextFrameCallback(this);

  public LynxContext(Context base, DisplayMetrics screenMetrics) {
    super(base);
    mVirtualScreenMetrics = screenMetrics;
    if (sLynxTextService == null) {
      sLynxTextService = LynxServiceCenter.inst().getService(ILynxTextService.class);
    }
  }

  public void setPlatformMeasureHeightCache(int platformMeasureHeightCache) {
    this.mPlatformMeasureHeightCache = platformMeasureHeightCache;
  }

  public void setPlatformMeasureWidthCache(int platformMeasureWidthCache) {
    this.mPlatformMeasureWidthCache = platformMeasureWidthCache;
  }

  public int getPlatformMeasureWidthCache() {
    return mPlatformMeasureWidthCache;
  }

  public int getPlatformMeasureHeightCache() {
    return mPlatformMeasureHeightCache;
  }

  /**
   * @brief Get the current font scale
   *
   * @details This method returns the current font scale. If `mFontScale` is null,
   * it initializes it with the system's font scale and marks it as initialized.
   *
   * @return float The current font scale
   */
  public float getFontScale() {
    if (mFontScale == null) {
      mFontScale = getResources().getConfiguration().fontScale;
    }
    return mFontScale;
  }

  /**
   * @brief check whether enable eventReporter
   * @return false if embedMode is open
   */
  public boolean enableEventReporter() {
    return !isEmbeddedModeOn();
  }

  /**
   * @brief check whether enable TimingAPI
   * @return false if and only if embedMode is open
   */
  public boolean enableTiming() {
    return !isEmbeddedModeOn();
  }

  /**
   * @brief check whether embedMode is open
   */
  public boolean isEmbeddedModeOn() {
    return (embeddedMode & EmbeddedMode.EMBEDDED_MODE_BASE) > 0;
  }

  public boolean isFallbackProcess() {
    return isFallbackProcess;
  }

  public void markFallbackProcess(boolean enable) {
    isFallbackProcess = enable;
    if (!enable && getUIBodyView() != null) {
      getUIBodyView().clearNodeIndexImageMap();
      getUIBodyView().markNeedRemoveExistingViews();
      getUIBodyView().removeExistingViews();
    }
  }

  public boolean isLayoutInElementModeOn() {
    return (embeddedMode & (EmbeddedMode.LAYOUT_IN_ELEMENT | EmbeddedMode.FRAGMENT_LAYER_RENDER))
        > 0;
  }

  /**
   * @brief check whether enables use the native `Fragment` based UI renderer
   */
  public boolean isFragmentLayerRenderOn() {
    return (embeddedMode & EmbeddedMode.FRAGMENT_LAYER_RENDER) > 0;
  }

  /**
   * @brief check whether enable to use the Text service
   */
  public boolean isTextServiceModeOn() {
    return (embeddedMode & EmbeddedMode.USE_TEXT_SERVICE) > 0;
  }

  /**
   * @brief check whether engine reuse ability is enabled
   */
  public boolean isEnginePoolEnabled() {
    return this.mEnableEngineReuse;
  }

  /**
   * @brief set whether reuse engined is enabled
   * @param enable
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setEnableReuseEngine(boolean enable) {
    this.mEnableEngineReuse = enable;
  }

  /**
   * @brief embedMode setter
   * @param embeddedMode switch, normally set from LynxViewBuilder
   */
  public void setEmbeddedMode(@EmbeddedMode.Mode int embeddedMode) {
    this.embeddedMode = embeddedMode;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setTapSlop(String tapSlop) {
    this.tapSlop = tapSlop;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public String getTapSlop() {
    return this.tapSlop;
  }

  /**
   * Sets a custom provider for creating LynxFrameView instances.
   * When set, the provider will be used instead of the default LynxFrameView constructor.
   * @param provider The LynxFrameViewProvider to use for creating LynxFrameView instances
   */
  public void setLynxFrameViewProvider(LynxFrameViewProvider provider) {
    this.mLynxFrameViewProvider = provider;
  }

  /**
   * Gets the custom provider for creating LynxFrameView instances.
   * @return The current LynxFrameViewProvider, or null if not set
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public LynxFrameViewProvider getLynxFrameViewProvider() {
    return this.mLynxFrameViewProvider;
  }

  public void setClaySnapshotProvider(@Nullable ClaySnapshotProvider provider) {
    this.mClaySnapshotProvider = provider;
  }

  @Nullable
  public ClaySnapshotProvider getClaySnapshotProvider() {
    return this.mClaySnapshotProvider;
  }

  /**
   * @brief set lynxview runtime cache manager;
   * @param cacheManager
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setRuntimeCacheManager(ILynxViewRuntimeCacheManager cacheManager) {
    this.lynxViewGroup = cacheManager;
  }

  /**
   * @brief acquire the lynxview runtime cache manager;
   * @return lynxViewGroup instance
   */
  public ILynxViewRuntimeCacheManager getRuntimeCacheManager() {
    return this.lynxViewGroup;
  }

  /**
   * @brief getTextService
   */
  public ILynxTextService getTextService() {
    return sLynxTextService;
  }

  public void setEnableAsyncLoadImage(boolean b) {
    this.mEnableAsyncLoadImage = b;
  }

  public boolean isEnableAsyncLoadImage() {
    return mEnableAsyncLoadImage != null && mEnableAsyncLoadImage;
  }

  public LynxBooleanOption getLongTaskMonitorEnabled() {
    return mLongTaskMonitorEnabled;
  }

  public void setLongTaskMonitorEnabled(LynxBooleanOption enabled) {
    mLongTaskMonitorEnabled = enabled;
  }

  public void setPerfController(PerformanceController perfController) {
    if (perfController != null) {
      mPerfController = new WeakReference<>(perfController);
    }
  }

  public PerformanceController getPerfController() {
    if (mPerfController == null) {
      return null;
    }
    return mPerfController.get();
  }

  public void onPageConfigDecoded(PageConfig config) {
    mPageConfig = config;
    PerformanceController perfController = getPerfController();
    if (perfController != null) {
      perfController.onPageConfigDecoded(config);
    }
  }

  /**
   * @brief switch for LynxView onShow onHide event
   */
  public void setEnableAutoExpose(boolean enableAutoExpose) {
    mEnableAutoExpose = enableAutoExpose;
  }

  /**
   * @brief switch for LynxView onShow onHide event
   */
  public boolean getAutoExpose() {
    if (mEnableAutoExpose) {
      if (null == mPageConfig) {
        LLog.e(TAG, "PageConfig is null.GetAutoExpose get default true!");
        return true; // default true
      } else {
        return mPageConfig.isAutoExpose();
      }
    }
    return false;
  }

  /**
   * @brief get PageVersion from PageConfig
   */
  public String getPageVersion() {
    if (null == mPageConfig) {
      LLog.e(TAG, "PageConfig is null.GetPageVersion get default error;");
      return "error";
    } else {
      return mPageConfig.getPageVersion();
    }
  }

  /**
   * Get the probability of enabling Lynx Fluency Monitor in this context.
   *
   * @return double value of the probability
   */
  public double getEnableLynxScrollFluency() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableLynxScrollFluency();
    }
    return -1.0;
  }

  public boolean getEnableTransformedTouchPosition() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableTransformedTouchPosition();
    }
    return false;
  }

  boolean getEnableCurrentTargetTouchPosition() {
    return mPageConfig != null && mPageConfig.getEnableCurrentTargetTouchPosition();
  }

  /**
   * @brief switch for enable VsyncAlignedFlush
   */
  public boolean getEnableVsyncAlignedFlush() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableVsyncAlignedFlush();
    }
    return false;
  }

  public boolean isAsyncRedirect() {
    if (null != mPageConfig) {
      return mPageConfig.isAsyncRedirect();
    }
    return false;
  }

  public boolean isSyncImageAttach() {
    if (null != mPageConfig) {
      return mPageConfig.isSyncImageAttach();
    }
    return true;
  }

  public boolean isPrefetchImageOnCreate() {
    return mPrefetchImageOnCreate;
  }

  public boolean isEnableCheckLocalImage() {
    if (null != mPageConfig) {
      return mPageConfig.isEnableCheckLocalImage();
    }
    return true;
  }

  public boolean isEnableAsyncRequestImage() {
    if (null != mPageConfig) {
      return mPageConfig.isEnableAsyncRequestImage();
    }
    return false;
  }

  public boolean isEnableAsyncImageCallback() {
    return mEnableAsyncImageCallback;
  }

  public boolean isForceImageAsyncRequest() {
    return mForceImageAsyncRequest;
  }

  public boolean isUseImagePostProcessor() {
    if (null != mPageConfig) {
      return mPageConfig.isUseImagePostProcessor();
    }
    return false;
  }

  public boolean getEnableLoadImageFromService() {
    if (null != mPageConfig) {
      return mPageConfig.isEnableLoadImageFromService();
    }
    return true;
  }

  public boolean getDefaultOverflowVisible() {
    if (null != mPageConfig) {
      return mPageConfig.getDefaultOverflowVisible();
    }
    return false;
  }

  public boolean isAsyncInitTTVideoEngine() {
    if (null != mPageConfig) {
      return mPageConfig.isAsyncInitTTVideoEngine();
    }
    return false;
  }

  public boolean getEnableFiberArch() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableFiberArc();
    }
    return false;
  }

  public boolean getCssAlignWithLegacyW3c() {
    if (null != mPageConfig) {
      return mPageConfig.isCssAlignWithLegacyW3c();
    }
    return false;
  }

  public boolean isEnableNewGesture() {
    if (null != mPageConfig) {
      return mPageConfig.isEnableNewGesture();
    }
    return false;
  }

  public boolean getEnableRawInput() {
    return mPageConfig != null && mPageConfig.getEnableRawInput();
  }

  public boolean getEnableIntersectionObserverInitialRatioCompatibility() {
    return mPageConfig != null
        && mPageConfig.getEnableIntersectionObserverInitialRatioCompatibility();
  }

  public boolean getEnableMultiTouch() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableMultiTouch();
    }
    return false;
  }

  public boolean isEnablePlatformGesture() {
    if (null != mPageConfig) {
      return mPageConfig.isEnablePlatformGesture();
    }
    return false;
  }

  public FluencyTraceHelper getFluencyTraceHelper() {
    if (mFluencyTraceHelper == null) {
      mFluencyTraceHelper = new FluencyTraceHelper(this);
    }
    return mFluencyTraceHelper;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void beginFluencySamplingLoad(@Nullable String pageId) {
    mFluencyPageSampling =
        pageId != null && enableEventReporter() ? FluencySample.beginPageSampling(pageId) : null;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  @Nullable
  public FluencySample.PageSampling getFluencyPageSampling() {
    return mFluencyPageSampling;
  }

  public DisplayMetrics getScreenMetrics() {
    return mVirtualScreenMetrics;
  }

  public void updateScreenSize(int screenWidth, int screenHeight) {
    mVirtualScreenMetrics.widthPixels = screenWidth;
    mVirtualScreenMetrics.heightPixels = screenHeight;
    if (mExposure != null) {
      mExposure.updateWindowSize(this);
    }
  }

  public void setImageInterceptor(ImageInterceptor imageInterceptor) {
    mImageInterceptor = imageInterceptor;
  }

  public void setAsyncImageInterceptor(ImageInterceptor imageInterceptor) {
    mAsyncImageInterceptor = imageInterceptor;
  }

  public ImageInterceptor imageInterceptor() {
    return mImageInterceptor;
  }

  public ImageInterceptor getAsyncImageInterceptor() {
    return mAsyncImageInterceptor;
  }

  public boolean getEnableImageSmallDiskCache() {
    return mEnableImageSmallDiskCache;
  }

  public void setEnableImageSmallDiskCache(boolean enable) {
    this.mEnableImageSmallDiskCache = enable;
  }

  public void setPrefetchImageOnCreate(boolean enable) {
    this.mPrefetchImageOnCreate = enable;
  }

  public void setEnableAsyncImageCallback(boolean enable) {
    this.mEnableAsyncImageCallback = enable;
  }

  public void setForceImageAsyncRequest(boolean enable) {
    this.mForceImageAsyncRequest = enable;
  }

  public void setLynxViewClient(LynxViewClient lynxViewClient) {
    this.mLynxViewClient = lynxViewClient;
  }

  public LynxViewClient getLynxViewClient() {
    return mLynxViewClient;
  }

  public void setLynxViewClientV2(LynxViewClientV2 lynxViewClientV2) {
    this.mLynxViewClientV2 = new WeakReference<>(lynxViewClientV2);
  }

  void notifyIntrinsicContentSizeChanged(int width, int height) {
    LynxViewClientV2 client = mLynxViewClientV2 == null ? null : mLynxViewClientV2.get();
    if (client != null) {
      client.onIntrinsicContentSizeChanged(width, height);
    }
  }

  public void notifyResourceLoaded(@NonNull LynxViewClientV2.LynxResourceLoadInfo info) {
    final WeakReference<LynxViewClientV2> weakLynxViewClientV2 = mLynxViewClientV2;
    if (weakLynxViewClientV2 == null) {
      return;
    }
    LynxEventReporter.runOnReportThread(new Runnable() {
      @Override
      public void run() {
        LynxViewClientV2 lynxViewClientV2 = weakLynxViewClientV2.get();
        if (lynxViewClientV2 != null) {
          lynxViewClientV2.onResourceLoaded(info);
        }
      }
    });
  }

  private void notifyLynxFrame(@NonNull JSONObject frame) {
    final WeakReference<LynxViewClientV2> weakLynxViewClientV2 = mLynxViewClientV2;
    if (weakLynxViewClientV2 == null) {
      return;
    }
    LynxEventReporter.runOnReportThread(new Runnable() {
      @Override
      public void run() {
        LynxViewClientV2 lynxViewClientV2 = weakLynxViewClientV2.get();
        if (lynxViewClientV2 != null) {
          lynxViewClientV2.onLynxFrame(frame);
        }
      }
    });
  }

  /**
   * use {@link #setUIBodyView(UIBodyView)} instead
   */
  @Deprecated
  public void setLynxView(LynxView lynxview) {
    setUIBodyView(lynxview);
  }

  public void setUIBodyView(UIBodyView bodyView) {
    setHasLynxViewAttached(bodyView != null);
    LLog.i("LynxUIRenderer", "lynxContext setUIBodyView" + bodyView + this);
    this.mBodyView = new WeakReference<>(bodyView);
  }

  /**
   * Provide unique LynxView sessionID like "$currentTimestamp-$lynxViewIdentify" format
   * @return LynxSessionID generated in LynxTemplateRender
   */
  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  @NonNull
  @AnyThread
  @Deprecated
  public String getLynxSessionID() {
    return "";
  }

  public LynxView getLynxView() {
    UIBodyView bodyView = getUIBodyView();
    if (bodyView instanceof LynxView) {
      return (LynxView) bodyView;
    } else if (bodyView instanceof LynxFrameView) {
      return ((LynxFrameView) bodyView).getRootView();
    }
    return null;
  }

  public UIBodyView getBodyView() {
    return getUIBodyView();
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public UIBodyView getUIBodyView() {
    return mBodyView != null ? mBodyView.get() : null;
  }

  /**
   * use {@link #reportResourceError(String, String, String)} instead
   */
  @Deprecated
  public void reportResourceError(String errMsg) {
    if (this.mLynxViewClient != null) {
      this.mLynxViewClient.onReceivedError(
          new LynxError(errMsg, LynxSubErrorCode.E_RESOURCE_CUSTOM));
    }
  }

  public void reportResourceError(String src, String type, String error_msg) {
    reportResourceError(LynxSubErrorCode.E_RESOURCE_CUSTOM, src, type, error_msg);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void reportResourceError(int code, String src, String type, String error_msg) {
    LynxError error = new LynxError(code, error_msg);
    reportResourceError(src, type, error);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void reportResourceError(String src, String type, LynxError error) {
    if (this.mLynxViewClient == null || error == null) {
      return;
    }
    error.setTemplateUrl(mTemplateUrl);
    error.addCustomInfo(LynxError.LYNX_ERROR_KEY_RESOURCE_URL, src);
    error.addCustomInfo(LynxError.LYNX_ERROR_KEY_RESOURCE_TYPE, type);
    this.mLynxViewClient.onReceivedError(error);
  }

  public void setTouchEventDispatcher(TouchEventDispatcher dispatcher) {
    mTouchEventDispatcher = dispatcher;
  }

  public TouchEventDispatcher getTouchEventDispatcher() {
    return mTouchEventDispatcher;
  }

  public void onGestureRecognized() {
    if (mTouchEventDispatcher != null) {
      mTouchEventDispatcher.onGestureRecognized();
    }
  }

  public void onGestureRecognized(int sign) {
    if (mTouchEventDispatcher != null) {
      mTouchEventDispatcher.onGestureRecognized(sign);
    }
  }

  public void onGestureRecognized(LynxBaseUI ui) {
    if (mTouchEventDispatcher != null) {
      mTouchEventDispatcher.onGestureRecognized(ui);
    }
  }

  public void onPropsChanged(LynxBaseUI ui) {
    if (mTouchEventDispatcher != null) {
      mTouchEventDispatcher.onPropsChanged(ui);
    }
  }

  public boolean isTouchMoving() {
    if (mTouchEventDispatcher != null) {
      return mTouchEventDispatcher.isTouchMoving();
    }

    return false;
  }

  public void setEventEmitter(EventEmitter eventEmitter) {
    mEventEmitter = eventEmitter;
  }

  public EventEmitter getEventEmitter() {
    return mEventEmitter;
  }

  public IListNodeInfoFetcher getListNodeInfoFetcher() {
    return mListNodeInfoFetcher;
  }

  public void setListNodeInfoFetcher(IListNodeInfoFetcher listNodeInfoFetcher) {
    this.mListNodeInfoFetcher = listNodeInfoFetcher;
  }

  public void setIntersectionObserverManager(LynxIntersectionObserverManager manager) {
    mIntersectionObserverManager = new WeakReference<>(manager);
  }

  public LynxIntersectionObserverManager getIntersectionObserverManager() {
    if (mIntersectionObserverManager == null) {
      return null;
    }
    return mIntersectionObserverManager.get();
  }

  public Long getRuntimeId() {
    JSProxy proxy = mJSProxy.get();
    return proxy != null ? proxy.getRuntimeId() : null;
  }

  public void setJSProxy(JSProxy proxy) {
    mJSProxy = new WeakReference<>(proxy);
  }

  public void setLayoutProxy(LynxLayoutProxy proxy) {
    mLayoutProxy = new WeakReference<>(proxy);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void setEngineProxy(LynxEngineProxy proxy) {
    mEngineProxy = proxy == null ? null : new WeakReference<>(proxy);
  }

  void reportExternalMemory(long totalSize, long garbageSize) {
    LynxEngineProxy proxy = mEngineProxy == null ? null : mEngineProxy.get();
    if (proxy != null) {
      proxy.reportExternalMemory(totalSize, garbageSize);
    }
  }

  public JSModule getJSModule(String module) {
    if (mJSProxy == null) {
      return null;
    }
    JSProxy proxy = mJSProxy.get();
    if (proxy != null) {
      return proxy.getJSModule(module);
    }
    return null;
  }

  public void sendKeyEvent(int keyCode, String name) {
    JSModule eventEmitter = getJSModule("GlobalEventEmitter");
    if (eventEmitter == null) {
      LLog.e(LynxConstants.TAG, "sendGlobalEvent error, can't get GlobalEventEmitter");
      return;
    }

    JavaOnlyArray args = new JavaOnlyArray();
    args.pushString(name);
    JavaOnlyArray param = new JavaOnlyArray();
    param.pushString(name);
    param.pushInt(keyCode);
    args.pushArray(param);
    eventEmitter.fire("emit", args);
  }

  public void sendGlobalEvent(String name, JavaOnlyArray params) {
    LLog.i(TAG, "LynxContext sendGlobalEvent " + name + " with this: " + this.toString());

    JSModule eventEmitter = getJSModule("GlobalEventEmitter");
    if (eventEmitter == null) {
      LLog.e(TAG,
          "LynxContext sendGlobalEvent failed since eventEmitter is null with this: "
              + this.toString());
      return;
    }
    JavaOnlyArray args = new JavaOnlyArray();
    args.pushString(name);
    args.pushArray(params);
    if (eventEmitter != null) {
      eventEmitter.fire("emit", args);
    } else {
      LLog.e(LynxConstants.TAG, "sendGlobalEvent error, can't get GlobalEventEmitter");
    }
  }

  // now override when create by LynxTemplateRender
  public abstract void handleException(Exception e);
  public void handleException(Exception e, JSONObject userDefinedInfo) {}

  /**
   * @deprecated The error code of an exception should always be LYNX_ERROR_EXCEPTION
   * instead of being manually assigned. Please use handleException(Exception).
   */
  @Deprecated
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void handleException(Exception e, int errCode) {}

  /**
   * @deprecated The error code of an exception should always be LYNX_ERROR_EXCEPTION
   * instead of being manually assigned. Please use handleException(Exception, JSONObject).
   */
  @Deprecated
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void handleException(Exception e, int errCode, JSONObject userDefinedInfo) {}

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void handleLynxError(LynxError error) {}

  public void removeAnimationKeyframe(String removeName) {
    if (mCSSKeyframes != null) {
      mCSSKeyframes.remove(removeName);
    }
  }

  public void setKeyframes(ReadableMap keyframes) {
    if (mCSSKeyframes == null) {
      mCSSKeyframes = new JavaOnlyMap();
    }
    if (keyframes != null) {
      mCSSKeyframes.merge(keyframes);
    }
  }

  public void setFontFaces(ReadableMap fontFaces) {
    if (fontFaces == null) {
      return;
    }
    synchronized (mCSSFontFaces) {
      ReadableMapKeySetIterator iterator = fontFaces.keySetIterator();
      while (iterator.hasNextKey()) {
        String key = iterator.nextKey();
        ReadableMap map = fontFaces.getMap(key);
        if (map == null) {
          continue;
        }
        mCSSFontFaces.put(key, map);
      }
    }
  }

  public ReadableMap getKeyframes(String name) {
    // map <%,<id, value>>
    if (mCSSKeyframes == null) {
      return null;
    }
    return mCSSKeyframes.hasKey(name) ? mCSSKeyframes.getMap(name) : null;
  }

  public Map getFontFaces(String name) {
    synchronized (mCSSFontFaces) {
      ReadableMap fontFace = null;
      if (mCSSFontFaces.containsKey(name)) {
        fontFace = mCSSFontFaces.get(name);
      }
      if (fontFace != null) {
        return fontFace.asHashMap();
      } else {
        return null;
      }
    }
  }

  public FontFace getFontFace(String fontFamily) {
    // TOOD(zhouzhuangzhuang):remove parse logic from LynxContext.
    String[] fonts = fontFamily.split(",");
    for (String family : fonts) {
      family = FontFaceParser.trim(family);
      if (TextUtils.isEmpty(family)) {
        continue;
      }
      synchronized (FontFaceParser.class) {
        if (mParsedFontFace == null) {
          mParsedFontFace = new HashMap<>();
        }
        FontFace fontFace = mParsedFontFace.get(family);
        if (fontFace == null) {
          fontFace = FontFaceParser.parse(this, family);
        } else {
          return fontFace;
        }
        if (fontFace != null) {
          mParsedFontFace.put(family, fontFace);
          return fontFace;
        }
      }
    }
    return null;
  }

  public String getTemplateUrl() {
    return mTemplateUrl;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  @Nullable
  public String getJSGroupThreadName() {
    return mJSGroupThreadName;
  }

  public void setTemplateUrl(String url) {
    mTemplateUrl = url;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void setJSGroupThreadName(String lynxGroupName) {
    mJSGroupThreadName = lynxGroupName;
  }

  public void setLynxUIOwner(LynxUIOwner owner) {
    mLynxUIOwner = new WeakReference<>(owner);
  }

  public UIExposure getExposure() {
    return mExposure;
  }

  public LynxUIOwner getLynxUIOwner() {
    return mLynxUIOwner.get();
  }

  public void setPlatformEventRootActive(int rootSign, boolean active) {
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null && owner.getPaintingContext() != null) {
      owner.getPaintingContext().setPlatformEventRootActive(rootSign, active);
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void notifyInputRootStateChanged(int rootSign, boolean attached, boolean focused) {
    if (!getEnableRawInput()) {
      return;
    }
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner == null || owner.getRootSign() < 0) {
      return;
    }
    int pageSign = owner.getRootSign();
    LynxCustomEvent event =
        new LynxCustomEvent(pageSign, attached ? "rootfocuschanged" : "rootdetach");
    event.addDetail("pageSign", pageSign);
    event.addDetail("eventRoot", rootSign);
    if (attached) {
      event.addDetail("focused", focused);
      // Only the main root can restore the Page's attachment state.
      if (rootSign == pageSign) {
        event.addDetail("attached", true);
      }
    }
    getEventEmitter().sendCustomEvent(event);
  }

  public void setPlatformEventRootOffset(int rootSign, float offsetX, float offsetY) {
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null && owner.getPaintingContext() != null) {
      owner.getPaintingContext().setPlatformEventRootOffset(rootSign, offsetX, offsetY);
    }
  }

  public void setPlatformEventRootSize(int rootSign, float width, float height) {
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null && owner.getPaintingContext() != null) {
      owner.getPaintingContext().setPlatformEventRootSize(rootSign, width, height);
    }
  }

  public int hitTestAndCachePlatformEventBehavior(int rootSign, float pointX, float pointY) {
    LynxUIOwner owner = mLynxUIOwner.get();
    IPaintingContext paintingContext = owner != null ? owner.getPaintingContext() : null;
    if (paintingContext == null) {
      return IPaintingContext.EVENT_BEHAVIOR_NONE;
    }
    return paintingContext.hitTestAndCachePlatformEventBehavior(rootSign, pointX, pointY);
  }

  public LynxBaseUI findLynxUIByName(@NonNull String name) {
    LynxBaseUI ui = null;
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null) {
      ui = owner.findLynxUIByName(name);
    }
    return ui;
  }

  public UIBody getUIBody() {
    return mUIBody;
  }

  public void setUIBody(UIBody mUIBody) {
    this.mUIBody = mUIBody;
  }

  public void putSharedData(String key, Object value) {
    if (mSharedData == null) {
      mSharedData = new HashMap<>();
    }
    mSharedData.put(key, value);
  }

  public Object getSharedData(String key) {
    if (mSharedData == null) {
      return null;
    }
    return mSharedData.get(key);
  }

  public <T> T getSharedData(String key, Class<T> type) {
    if (mSharedData == null) {
      return null;
    }
    Object result = mSharedData.get(key);
    if (type.isInstance(result)) {
      return type.cast(result);
    }
    return null;
  }

  public LynxBaseUI findLynxUIByIdSelector(@NonNull String idSelector, LynxBaseUI container) {
    LynxBaseUI ui = null;
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null) {
      ui = owner.findLynxUIByIdSelector(idSelector, container);
    }
    return ui;
  }

  public LynxBaseUI findLynxUIBySign(int sign) {
    LynxBaseUI ui = null;
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null) {
      ui = owner.getNode(sign);
    }
    return ui;
  }

  public LynxBaseUI findLynxUIByComponentId(String componentId) {
    LynxUIOwner owner = mLynxUIOwner.get();
    return owner != null ? owner.findLynxUIByComponentId(componentId) : null;
  }

  public void invokeUIMethod(
      String sign, ReadableArray nodes, String method, ReadableMap params, Callback callback) {
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null) {
      owner.invokeUIMethod(sign, nodes, method, params, callback);
    }
  }

  // issue: #1510
  public void reportModuleCustomError(String message) {
    mLynxViewClient.onReceivedError(
        new LynxError(message, LynxSubErrorCode.E_NATIVE_MODULES_CUSTOM_ERROR));
  }
  public void setShadowNodeOwner(ShadowNodeOwner shadowNodeOwner) {
    mShadowNodeOwnerRef = new WeakReference<>(shadowNodeOwner);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void markTextLayoutDirty(int sign) {
    // LayoutInElement paragraphs have no ShadowNode. Call this on TASM.
    ShadowNodeOwner owner = mShadowNodeOwnerRef != null ? mShadowNodeOwnerRef.get() : null;
    if (owner != null && !owner.isDestroyed() && owner.mLayoutNodeManager.mNativePtr != 0) {
      owner.mLayoutNodeManager.markDirty(sign);
    }
  }

  public ShadowNode findShadowNodeBySign(int sign) {
    ShadowNodeOwner owner = mShadowNodeOwnerRef.get();
    if (owner != null) {
      return owner.getShadowNode(sign);
    }
    return null;
  }

  /**
   * @brief Find shadow node by sign and run task on layout thread
   * @detail Find shadownode by sign, and run task on layout thread,
   * if shadownode is not found, task will not be run.
   * @param sign shadow node id
   * @param task  task to run on layout thread
   */
  public void findShadowNodeAndRunTask(int sign, LynxConsumer<ShadowNode> task) {
    runOnLayoutThread(() -> {
      ShadowNodeOwner owner = mShadowNodeOwnerRef.get();
      if (owner != null) {
        ShadowNode node = owner.getShadowNode(sign);
        task.accept(node);
      }
    });
  }

  public LynxBaseInspectorOwner getBaseInspectorOwner() {
    LynxView lynxView = getLynxView();
    return lynxView != null ? lynxView.getBaseInspectorOwner() : null;
  }

  public void setProviderRegistry(LynxProviderRegistry providerRegistry) {
    this.providerRegistry = providerRegistry;
  }

  public LynxProviderRegistry getProviderRegistry() {
    return providerRegistry;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setGenericResourceFetcher(LynxGenericResourceFetcher genericResourceFetcher) {
    this.genericResourceFetcher = genericResourceFetcher;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public @Nullable LynxGenericResourceFetcher getGenericResourceFetcher() {
    return !hasCustomGenericFetcher ? this.genericResourceFetcher : null;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setMediaResourceFetcher(LynxMediaResourceFetcher mediaResourceFetcher) {
    this.mediaResourceFetcher = mediaResourceFetcher;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public @Nullable LynxMediaResourceFetcher getMediaResourceFetcher() {
    return !hasCustomMediaFetcher ? this.mediaResourceFetcher : null;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setTemplateResourceFetcher(LynxTemplateResourceFetcher templateResourceFetcher) {
    this.templateResourceFetcher = templateResourceFetcher;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public @Nullable LynxTemplateResourceFetcher getTemplateResourceFetcher() {
    return !hasCustomTemplateFetcher ? this.templateResourceFetcher : null;
  }

  /**
   * This is a temporary workaround to disable the new fetcher mechanism
   * (GenericFetcher/MediaFetcher/TemplateFetcher) when a custom fetcher is present, because the
   * container has not yet been adapted to support custom fetchers for these new types.
   * TODO: This logic should be removed once the container is updated to handle custom fetchers
   * correctly.
   */
  public void setHasCustomGenericFetcher(boolean hasCustomGenericFetcher) {
    LLog.i(TAG, "setHasCustomGenericFetcher: " + hasCustomGenericFetcher);
    this.hasCustomGenericFetcher = hasCustomGenericFetcher;
  }

  public void setHasCustomMediaFetcher(boolean hasCustomMediaFetcher) {
    LLog.i(TAG, "setHasCustomMediaFetcher: " + hasCustomMediaFetcher);
    this.hasCustomMediaFetcher = hasCustomMediaFetcher;
  }

  public void setHasCustomTemplateFetcher(boolean hasCustomTemplateFetcher) {
    LLog.i(TAG, "setHasCustomTemplateFetcher: " + hasCustomTemplateFetcher);
    this.hasCustomTemplateFetcher = hasCustomTemplateFetcher;
  }

  public void setFontLoader(LynxFontFaceLoader.Loader fontLoader) {
    this.fontLoader = fontLoader;
  }

  @Nullable
  public LynxFontFaceLoader.Loader getFontLoader() {
    return fontLoader;
  }

  public Object getFrescoCallerContext() {
    return mFrescoCallerContext;
  }

  /**
   * inject business custom Info for fresco monitor
   * @param frescoCallerContext business custom Info
   */
  public void setFrescoCallerContext(Object frescoCallerContext) {
    this.mFrescoCallerContext = frescoCallerContext;
  }

  public void runOnTasmThread(Runnable runnable) {
    UIBodyView bodyView = getUIBodyView();
    if (bodyView != null) {
      bodyView.runOnTasmThread(runnable);
    }
  }

  @MainThread
  void registerPatchFinishListener(@NonNull PatchFinishListener listener) {
    if (mPatchFinishListeners == null) {
      mPatchFinishListeners = new ArrayList<>();
    }
    mPatchFinishListeners.add(listener);
  }

  @MainThread
  public void unregisterPatchFinishListener(@NonNull PatchFinishListener listener) {
    if (mPatchFinishListeners != null) {
      mPatchFinishListeners.remove(listener);
    }
  }

  @MainThread
  List<PatchFinishListener> getPatchFinishListeners() {
    return mPatchFinishListeners;
  }

  public boolean isTextRefactorEnabled() {
    if (null != mPageConfig) {
      return mPageConfig.isTextRefactorEnabled();
    }
    return false;
  }

  public boolean isNewClipModeEnabled() {
    if (null != mPageConfig) {
      return mPageConfig.isNewClipModeEnabled();
    }
    return false;
  }

  public boolean isTextOverflowEnabled() {
    if (null != mPageConfig) {
      return mPageConfig.isTextOverflowEnabled();
    }
    return false;
  }

  public boolean isTextBoringLayoutEnabled() {
    if (null != mPageConfig) {
      return mPageConfig.isTextBoringLayoutEnabled();
    }
    return false;
  }

  public boolean isTextLayoutCacheEnabled() {
    if (null != mPageConfig) {
      return mPageConfig.isTextLayoutCacheEnabled();
    }
    return true;
  }

  public boolean useRelativeKeyboardHeightApi() {
    if (null != mPageConfig) {
      return mPageConfig.useRelativeKeyboardHeightApi();
    }
    return false;
  }

  public boolean getDefaultTextIncludePadding() {
    if (null != mPageConfig) {
      return mPageConfig.getDefaultTextIncludePadding();
    }
    return false;
  }

  public boolean getEnableDisexposureWhenLynxHidden() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableDisexposureWhenLynxHidden();
    }
    return true;
  }

  public boolean getEnableExposureWhenLayout() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableExposureWhenLayout();
    }
    return false;
  }

  public boolean getEnableExposureWhenReload() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableExposureWhenReload();
    }
    return false;
  }

  public void reset() {
    synchronized (mCSSFontFaces) {
      mCSSFontFaces.clear();
    }

    if (mTouchEventDispatcher != null) {
      mTouchEventDispatcher.reset();
    }

    if (mExposure != null) {
      mExposure.clear();
    }

    if (mIntersectionObserverManager != null) {
      LynxIntersectionObserverManager intersectionObserverManager =
          mIntersectionObserverManager.get();
      if (intersectionObserverManager != null) {
        intersectionObserverManager.clear();
      }
    }
  }

  public void destory() {
    mFluencyPageSampling = null;
    if (mExposure != null) {
      mExposure.clear();
    }

    if (mIntersectionObserverManager != null) {
      LynxIntersectionObserverManager intersectionObserverManager =
          mIntersectionObserverManager.get();
      if (intersectionObserverManager != null) {
        intersectionObserverManager.clear();
      }
    }
  }

  public void clearExposure() {
    if (mExposure != null) {
      mExposure.clear();
    }
  }

  public void stopExposure(HashMap<String, Object> options) {
    if (mExposure != null) {
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          mExposure.stopExposure(options);
        }
      });
    }
  }
  public void resumeExposure() {
    if (mExposure != null) {
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          mExposure.resumeExposure();
        }
      });
    }
  }

  public void addUIToExposedMap(LynxBaseUI ui) {
    addUIToExposedMap(ui, null, null, null);
  }

  public void addUIToExposedMap(LynxBaseUI ui, @Nullable String uniqueID,
      @Nullable JavaOnlyMap data, @Nullable JavaOnlyMap options) {
    // Since the exposure node using the custom event method can also set the exposure-related
    // properties, we choose to check whether the node is bound to the relevant event here to avoid
    // modifying it in multiple places.
    if (uniqueID == null && ui.getEvents() != null
        && (ui.getEvents().containsKey(UIAPPEAREVENT)
            || ui.getEvents().containsKey(UIDISAPPEAREVENT))) {
      if (mExposure == null) {
        initUIExposure();
      }
      JavaOnlyMap customOption = new JavaOnlyMap();
      customOption.put("sendCustom", true);
      mExposure.addUIToExposedMap(ui, String.valueOf(ui.getSign()), null, customOption);
    }

    // Native components can call this interface to reuse the exposure capability.
    if (uniqueID != null || ui.getExposureID() != null) {
      if (mExposure == null) {
        initUIExposure();
      }
      mExposure.addUIToExposedMap(ui, uniqueID, data, options);
    }
  }

  public void removeUIFromExposedMap(LynxBaseUI ui) {
    removeUIFromExposedMap(ui, null);
  }

  public void removeUIFromExposedMap(LynxBaseUI ui, @Nullable String uniqueID) {
    // Since the exposure node using the custom event method can also set the exposure-related
    // properties, we choose to check whether the node is bound to the relevant event here to avoid
    // modifying it in multiple places.
    if (uniqueID == null && ui.getEvents() != null
        && (ui.getEvents().containsKey(UIAPPEAREVENT)
            || ui.getEvents().containsKey(UIDISAPPEAREVENT))) {
      if (mExposure == null) {
        initUIExposure();
      }
      mExposure.removeUIFromExposedMap(ui, String.valueOf(ui.getSign()));
    }

    // Native components can call this interface to reuse the exposure capability.
    if (uniqueID != null || ui.getExposureID() != null) {
      if (mExposure == null) {
        initUIExposure();
      }
      mExposure.removeUIFromExposedMap(ui, uniqueID);
    }
  }

  public void onRootViewDraw(Canvas canvas) {
    if (mExposure != null) {
      mExposure.onRootViewDraw(canvas);
    }
    if (mIntersectionObserverManager != null) {
      LynxIntersectionObserverManager intersectionObserverManager =
          mIntersectionObserverManager.get();
      if (intersectionObserverManager != null) {
        intersectionObserverManager.onRootViewDraw(canvas);
      }
    }
  }

  public void onAttachedToWindow() {
    if (mExposure != null) {
      mExposure.onAttachedToWindow();
    }
    // TODO(jiyishen): call newIntersectionObserver onAttachedToWindow.
  }

  public boolean getEnableFlattenTranslateZ() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableFlattenTranslateZ();
    }
    return false;
  }

  public boolean enableEventThrough() {
    if (null != mPageConfig) {
      return mPageConfig.enableEventThrough();
    }
    return false;
  }

  public boolean enableEventThroughInheritFromPage() {
    if (null != mPageConfig) {
      return mPageConfig.enableEventThroughInheritFromPage();
    }
    return false;
  }

  public boolean getEnableNewSticky() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableNewSticky();
    }
    return false;
  }

  public boolean getEnableNativeInteraction() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableNativeInteraction();
    }
    return false;
  }

  public boolean getEnableAutoNonFlatten() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableAutoNonFlatten();
    }
    return false;
  }

  /**
   * @brief switch for enable CreateViewAsync
   */
  public boolean getEnableCreateViewAsync() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableCreateViewAsync();
    }
    return false;
  }

  /**
   * @brief switch for is using new swiper
   */
  public boolean isUseNewSwiper() {
    if (null != mPageConfig) {
      return mPageConfig.isUseNewSwiper();
    }
    return false;
  }

  public int getObserverFrameRate() {
    if (null != mPageConfig) {
      return mPageConfig.getObserverFrameRate();
    }
    return 20;
  }

  public boolean getEnableExposureUIMargin() {
    if (null != mPageConfig) {
      return mPageConfig.getEnableExposureUIMargin();
    }
    return false;
  }

  public int getLongPressDuration() {
    if (null != mPageConfig) {
      return mPageConfig.getLongPressDuration();
    }
    return -1;
  }

  public int getMapContainerType() {
    if (null != mPageConfig) {
      return mPageConfig.getMapContainerType();
    }
    return 0;
  }

  public LynxAccessibilityWrapper getLynxAccessibilityWrapper() {
    if (mUIBody != null) {
      return mUIBody.getLynxAccessibilityWrapper();
    }
    return null;
  }

  public void setContextData(HashMap<String, Object> contextData) {
    this.mContextData = contextData;
  }

  public Map getContextData() {
    return mContextData;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public int getInstanceId() {
    return mInstanceId;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setInstanceId(int instanceId) {
    if (mInstanceId != INSTANCE_ID_DEFAULT && mInstanceId != instanceId) {
      LynxFrameRecorder.inst().stopRecording(mInstanceId);
      LynxFrameRecorder.inst().clearFrameCallback(mInstanceId);
    }
    this.mInstanceId = instanceId;
    if (!isLayoutInElementModeOn()) {
      syncFrameRecorderCallback();
    }
  }

  private void syncFrameRecorderCallback() {
    if (mInstanceId == INSTANCE_ID_DEFAULT) {
      return;
    }
    LynxFrameRecorder.inst().setFrameCallback(mInstanceId, mFrameCallback);
  }

  private static final class ContextFrameCallback implements LynxFrameRecorder.FrameCallback {
    private final WeakReference<LynxContext> mContextRef;

    private ContextFrameCallback(LynxContext context) {
      mContextRef = new WeakReference<>(context);
    }

    @Override
    public void onLynxFrame(JSONObject frame) {
      LynxContext context = mContextRef.get();
      if (context != null) {
        context.notifyLynxFrame(frame);
      }
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setInPreLoad(boolean preload) {
    mInPreLoad = preload;
    if (mEventEmitter != null) {
      mEventEmitter.setInPreLoad(preload);
    }
  }

  public void setEnableImageResourceHint(boolean enable) {
    this.mEnableImageResourceHint = enable;
  }

  public boolean getEnableImageResourceHint() {
    return this.mEnableImageResourceHint;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setImageCustomParam(Map<String, String> imageCustomParam) {
    mImageCustomParams = imageCustomParam;
  }

  public Map<String, String> getImageCustomParam() {
    return mImageCustomParams;
  }

  public void setLynxImageConfig(LynxImageConfig imageConfig) {
    mLynxImageConfig = imageConfig;
  }

  public LynxImageConfig getLynxImageConfig() {
    return mLynxImageConfig;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setImageFetcher(LynxImageFetcher fetcher) {
    mImageFetcher = fetcher;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public LynxImageFetcher getImageFetcher() {
    return mImageFetcher;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void setLynxExtraData(Object extraData) {
    mLynxExtraData = extraData;
  }
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public Object getLynxExtraData() {
    return mLynxExtraData;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public boolean isInPreLoad() {
    return mInPreLoad;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void runOnJSThread(Runnable runnable) {
    if (runnable == null) {
      return;
    }
    JSProxy proxy = mJSProxy.get();
    if (proxy == null) {
      return;
    }
    proxy.runOnJSThread(runnable);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void runOnLayoutThread(Runnable runnable) {
    if (runnable == null) {
      return;
    }
    if (mLayoutProxy == null) {
      return;
    }
    LynxLayoutProxy layoutProxy = mLayoutProxy.get();
    if (layoutProxy == null) {
      return;
    }
    layoutProxy.runOnLayoutThread(runnable);
  }

  public void setForceDarkAllowed(boolean allowed) {
    mForceDarkAllowed = allowed;
    if (allowed && SDK_INT >= Build.VERSION_CODES.Q && sSupportUsageHint
        && LynxFlattenUI.sSetUsageHint == null) {
      try {
        LynxFlattenUI.sSetUsageHint = RenderNode.class.getMethod("setUsageHint", int.class);
      } catch (NoSuchMethodException e) {
        sSupportUsageHint = false;
        LLog.e(TAG, "NoSuchMethodException: setUsageHint");
      }
    }
  }

  public boolean getForceDarkAllowed() {
    return mForceDarkAllowed;
  }

  @Deprecated
  public void setEnableAutoConcurrency(boolean enable) {}

  @Deprecated
  public boolean getEnableAutoConcurrency() {
    return false;
  }

  /**
   * @brief init UIExposure.
   * @detail create UIExposure instance and set rootUI & callback for UIExposure. Call only when
   * necessary to implement lazy loading.
   */
  public void initUIExposure() {
    mExposure = new UIExposure();
    LynxUIOwner owner = mLynxUIOwner.get();
    if (owner != null) {
      mExposure.setRootUI(owner.getRootUI());
    }
    final WeakReference<LynxContext> weakContext = new WeakReference<>(this);
    mExposure.setCallback(new UIExposure.ExposureCallback(weakContext));
    mExposure.updateWindowSize(this);
  }

  /**
   * @brief init TouchEventDispatcher when it's null.
   * @detail create TouchEventDispatcher instance and init some config. Call when it is uncertain
   * whether the TouchEventDispatcher has been created.
   */
  public void EnsureEventDispatcher() {
    if (mTouchEventDispatcher != null) {
      return;
    }
    UIBodyView bodyView = getUIBodyView();
    if (bodyView == null) {
      return;
    }
    ILynxUIRenderer lynxUIRenderer = bodyView.getLynxUIRendererInternal();
    if (lynxUIRenderer != null && lynxUIRenderer instanceof LynxUIRenderer) {
      ((LynxUIRenderer) lynxUIRenderer).EnsureEventDispatcher();
    }
  }

  // This is a experimental API, it is unstable and may break at any time.
  @RestrictTo({RestrictTo.Scope.LIBRARY_GROUP})
  public void setExtensionModuleForKey(LynxExtensionModule module, String key) {
    if (module == null) {
      return;
    }
    mExtensionModules.put(key, module);
  }

  // This is a experimental API, it is unstable and may break at any time.
  @RestrictTo({RestrictTo.Scope.LIBRARY_GROUP})
  public LynxExtensionModule getExtensionModuleByKey(String key) {
    return mExtensionModules.get(key);
  }

  // This is a experimental API, it is unstable and may break at any time.
  @RestrictTo({RestrictTo.Scope.LIBRARY})
  public Map<String, LynxExtensionModule> getExtensionModules() {
    return mExtensionModules;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void setEnableVSyncAligned(boolean enable) {
    mEnableVSyncAligned = enable;
  }
  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public boolean getEnableVSyncAligned() {
    return mEnableVSyncAligned;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public boolean hasLayoutThreadChanged() {
    return mLayoutThreadChanged;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
  public void setLayoutThreadChanged(boolean layoutThreadChanged) {
    this.mLayoutThreadChanged = layoutThreadChanged;
  }
}

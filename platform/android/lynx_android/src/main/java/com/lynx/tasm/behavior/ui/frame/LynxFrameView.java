// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.frame;

import android.content.Context;
import android.graphics.Canvas;
import android.util.AttributeSet;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.tasm.EmbeddedMode;
import com.lynx.tasm.LynxLoadMeta;
import com.lynx.tasm.LynxTemplateRender;
import com.lynx.tasm.LynxUpdateMeta;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.LynxViewClientV2.LynxResourceLoadInfo;
import com.lynx.tasm.TemplateBundle;
import com.lynx.tasm.TemplateData;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.shadow.MeasureResult;
import com.lynx.tasm.behavior.shadow.ShadowNode;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.UIBody.UIBodyView;
import com.lynx.tasm.event.LynxDetailEvent;
import com.lynx.tasm.performance.performanceobserver.PerformanceEntry;
import com.lynx.tasm.resourceprovider.LynxResourceRequest.LynxResourceType;
import java.lang.ref.WeakReference;
import java.util.HashMap;

@RestrictTo(RestrictTo.Scope.LIBRARY)
public final class LynxFrameView extends UIBodyView {
  private static final String TAG = "LynxFrameView";
  static final String EVENT_LOAD_METRICS = "loadmetrics";
  private static final String DETAIL_KEY_URL = "url";
  private static final String DETAIL_KEY_MODE = "mode";
  private static final String DETAIL_KEY_ENTRY = "entry";
  private static final String MODE_EMBEDDED = "embedded";
  private static final String MODE_STANDARD = "standard";
  private LynxTemplateRender mRender;
  private String mUrl;
  private WeakReference<LynxView> mRootView = null;
  private FrameEventCallback mFrameEventCallback;
  private int mSign;
  private LynxContext mContext;
  private boolean mIsBundleLoaded = false;
  @Nullable private FrameManager.Batch mFrameBatch;
  @Nullable private TemplateBundle mPendingFirstBundle;
  private boolean mIsIntrinsicSizeConsumed = true;
  private int mContentWidth = -1;
  private int mContentHeight = -1;
  private volatile boolean mDestroyed = false;
  private TemplateData mInitData = null;
  private TemplateData mGlobalProps = null;
  private boolean mAutoWidth = false;
  private boolean mAutoHeight = false;
  private int mWidthMode = MeasureSpec.EXACTLY;
  private int mHeightMode = MeasureSpec.EXACTLY;
  private int mEmbeddedMode = EmbeddedMode.UNSET;
  private UIBodyView.attachLynxPageUICallback mAttachLynxPageUICallback;
  private int mPresetWidth = -1;
  private int mPresetHeight = -1;
  private Boolean mEnableMultiAsyncThread = null;
  private ThreadStrategyForRendering mThreadStrategy = null;
  private final FramePerformanceClient mFramePerformanceClient = new FramePerformanceClient(this);

  interface FrameEventCallback {
    void onIntrinsicContentSizeChanged(int width, int height);
  }

  public LynxFrameView(Context context) {
    super(context);
  }

  public LynxFrameView(Context context, AttributeSet attrs) {
    super(context, attrs);
  }

  void init(LynxContext context) {
    mContext = context;
    UIBodyView bodyView = mContext.getUIBodyView();
    if (bodyView != null) {
      if (bodyView instanceof LynxView) {
        mRootView = new WeakReference<>((LynxView) bodyView);
      } else if (bodyView instanceof LynxFrameView) {
        mRootView = new WeakReference<>(((LynxFrameView) bodyView).getRootView());
      }
    }
  }

  private boolean ensureRenderCreated(boolean enableParallelRender) {
    if (mRender != null && mLynxUIRender != null) {
      return true;
    }

    UIBodyView bodyView = mContext.getUIBodyView();
    if (bodyView == null) {
      LLog.e(TAG, "ensureRenderCreated failed, bodyView is null");
      return false;
    }

    // Only read the host's shadow tree when layout runs on this same UI thread.
    if (enableParallelRender && !mAutoWidth && !mAutoHeight
        && !hasInitializedSize(mContentWidth, mContentHeight)
        && bodyView.getThreadStrategyForRendering() == ThreadStrategyForRendering.ALL_ON_UI
        && !mContext.hasLayoutThreadChanged()) {
      ShadowNode node = mContext.findShadowNodeBySign(mSign);
      if (node instanceof FrameShadowNode) {
        MeasureResult size = ((FrameShadowNode) node).getInitialSize();
        if (size != null) {
          mContentWidth = Math.round(size.getWidthResult());
          mContentHeight = Math.round(size.getHeightResult());
        }
      }
    }

    LynxViewBuilder builder = bodyView.getLynxViewBuilder();
    builder.setEnablePreUpdateData(true);
    builder.setEmbeddedMode(mEmbeddedMode);
    if (mEnableMultiAsyncThread != null) {
      builder.setEnableMultiAsyncThread(mEnableMultiAsyncThread);
    }
    if (mThreadStrategy != null) {
      builder.setThreadStrategyForRendering(mThreadStrategy);
    }
    if (enableParallelRender && hasInitializedSize(mContentWidth, mContentHeight)) {
      builder.setPresetMeasuredSpec(MeasureSpec.makeMeasureSpec(mContentWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mContentHeight, mHeightMode));
    } else if (mPresetWidth != -1 || mPresetHeight != -1) {
      builder.setPresetMeasuredSpec(
          MeasureSpec.makeMeasureSpec(mPresetWidth == -1 ? 0 : mPresetWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mPresetHeight == -1 ? 0 : mPresetHeight, mHeightMode));
    }
    FrameManager.Batch batch = enableParallelRender
        ? FrameManager.getOrCreateFrameManager(mContext).configure(builder)
        : null;
    mLynxUIRender = builder.createLynxUIRenderer();
    mRender = new LynxTemplateRender(mContext, this, builder);

    if (mRender == null || mLynxUIRender == null) {
      LLog.e(TAG, "ensureRenderCreated failed, render or ui renderer creation returned null");
      return false;
    }

    if (batch != null && batch.add(this, mRender)) {
      mFrameBatch = batch;
    }

    // These image hooks are installed on the context after the host view is built.
    mRender.setImageInterceptor(mContext.imageInterceptor());
    mRender.setAsyncImageInterceptor(mContext.getAsyncImageInterceptor());
    LynxContext childContext = mRender.getLynxContext();
    if (childContext != null) {
      childContext.setFrescoCallerContext(mContext.getFrescoCallerContext());
    }
    attachFramePerformanceClientIfNeeded();
    if (mAttachLynxPageUICallback != null) {
      mRender.setAttachLynxPageUICallback(mAttachLynxPageUICallback);
      mAttachLynxPageUICallback = null;
    }
    return true;
  }

  public void setSign(int sign) {
    mSign = sign;
  }

  void setFrameEventCallback(FrameEventCallback callback) {
    mFrameEventCallback = callback;
  }

  /**
   * Get root view of this LynxFrameView.
   * @return root view of this LynxFrameView.
   */
  public LynxView getRootView() {
    return mRootView == null ? null : mRootView.get();
  }

  boolean loadBundle(TemplateBundle bundle, boolean enableParallelRender) {
    if (!ensureRenderCreated(enableParallelRender)) {
      LLog.e(TAG, "create render failed");
      return false;
    }

    // The host may deliver the bundle just before the first layout in the same UI turn.
    if (mFrameBatch != null && !mIsBundleLoaded
        && !hasInitializedSize(mContentWidth, mContentHeight)) {
      mPendingFirstBundle = bundle;
    } else {
      renderBundle(bundle);
    }
    return true;
  }

  void loadPendingBundle() {
    if (mPendingFirstBundle != null) {
      TemplateBundle bundle = mPendingFirstBundle;
      mPendingFirstBundle = null;
      renderBundle(bundle);
    }
  }

  private void renderBundle(TemplateBundle bundle) {
    if (hasInitializedSize(mContentWidth, mContentHeight)) {
      mRender.updateViewport(MeasureSpec.makeMeasureSpec(mContentWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mContentHeight, mHeightMode));
    } else if (mPresetWidth != -1 || mPresetHeight != -1) {
      mRender.updateViewport(
          MeasureSpec.makeMeasureSpec(mPresetWidth == -1 ? 0 : mPresetWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mPresetHeight == -1 ? 0 : mPresetHeight, mHeightMode));
    }

    LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
    builder.setUrl(mUrl);
    builder.setTemplateBundle(bundle);

    TemplateData initData = mInitData;
    TemplateData globalProps = mGlobalProps;
    mInitData = null;
    mGlobalProps = null;
    builder.setInitialData(initData);
    builder.setGlobalProps(globalProps);

    mRender.loadTemplate(builder.build());
    mIsBundleLoaded = true;
  }

  public void updateLayout(int width, int height) {
    if (TraceEvent.isTracingStarted()) {
      HashMap<String, String> traceProps = new HashMap<>();
      int widthMeasureSpec = MeasureSpec.makeMeasureSpec(width, mWidthMode);
      int heightMeasureSpec = MeasureSpec.makeMeasureSpec(height, mHeightMode);
      traceProps.put(TraceEventDef.WIDTH_MEASURE_SPEC, MeasureSpec.toString(widthMeasureSpec));
      traceProps.put(TraceEventDef.HEIGHT_MEASURE_SPEC, MeasureSpec.toString(heightMeasureSpec));
      TraceEvent.instant(
          TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_UPDATE_LAYOUT, traceProps);
    }
    // Reconcile rounding and insets before the batch posts its completion markers.
    if (mFrameBatch != null && mIsBundleLoaded
        && (width != mContentWidth || height != mContentHeight)) {
      mRender.updateViewport(MeasureSpec.makeMeasureSpec(width, mWidthMode),
          MeasureSpec.makeMeasureSpec(height, mHeightMode));
    }
    mContentWidth = width;
    mContentHeight = height;
    loadPendingBundle();
  }

  void setAutoWidth(boolean value) {
    if (mAutoWidth == value) {
      return;
    }
    mAutoWidth = value;
    mWidthMode = value ? MeasureSpec.UNSPECIFIED : MeasureSpec.EXACTLY;
    if (mIsBundleLoaded && hasInitializedSize(mContentWidth, mContentHeight)) {
      mRender.updateViewport(MeasureSpec.makeMeasureSpec(mContentWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mContentHeight, mHeightMode));
    }
  }

  void setAutoHeight(boolean value) {
    if (mAutoHeight == value) {
      return;
    }
    mAutoHeight = value;
    mHeightMode = value ? MeasureSpec.UNSPECIFIED : MeasureSpec.EXACTLY;
    if (mIsBundleLoaded && hasInitializedSize(mContentWidth, mContentHeight)) {
      mRender.updateViewport(MeasureSpec.makeMeasureSpec(mContentWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(mContentHeight, mHeightMode));
    }
  }

  void setPresetWidth(int width) {
    if (width < 0) {
      return;
    }
    mPresetWidth = width;
  }

  void setPresetHeight(int height) {
    if (height < 0) {
      return;
    }
    mPresetHeight = height;
  }

  void setEnableMultiAsyncThread(Boolean value) {
    mEnableMultiAsyncThread = value;
  }

  void setThreadStrategy(double value) {
    if (mRender != null) {
      return;
    }
    mThreadStrategy = value >= 0 && value <= 3 && value == (int) value
        ? ThreadStrategyForRendering.values()[(int) value]
        : null;
  }

  void setInitData(long dataPtr) {
    TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_SET_INIT_DATA);
    mInitData = updatePendingTemplateData(mInitData, dataPtr);
  }

  void setInitData(TemplateData data) {
    TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_SET_INIT_DATA);
    mInitData = data;
  }

  void setGlobalProps(long dataPtr) {
    TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_SET_GLOBAL_PROPS);
    mGlobalProps = updatePendingTemplateData(mGlobalProps, dataPtr);
  }

  void setGlobalProps(TemplateData data) {
    TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_SET_GLOBAL_PROPS);
    mGlobalProps = data;
  }

  private TemplateData updatePendingTemplateData(TemplateData currentData, long dataPtr) {
    if (currentData != null) {
      if (currentData.getNativePtr() == dataPtr) {
        return currentData;
      }
      currentData.recycle();
    }
    return dataPtr == 0 ? null : TemplateData.fromNativeDataPtr(dataPtr);
  }

  void onPropsUpdated() {
    if (!mIsBundleLoaded || mRender == null) {
      return;
    }

    if (mInitData == null && mGlobalProps == null) {
      return;
    }

    TemplateData initData = mInitData;
    TemplateData globalProps = mGlobalProps;
    mInitData = null;
    mGlobalProps = null;
    LynxUpdateMeta meta = new LynxUpdateMeta.Builder()
                              .setUpdatedData(initData)
                              .setUpdatedGlobalProps(globalProps)
                              .build();
    mRender.updateMetaData(meta);
  }

  public void setUrl(String url) {
    mUrl = url;
  }

  String getUrl() {
    return mUrl == null ? "" : mUrl;
  }

  @Override
  public void runOnTasmThread(Runnable runnable) {
    if (mRender != null) {
      mRender.runOnTasmThread(runnable);
    }
  }

  @Override
  public ThreadStrategyForRendering getThreadStrategyForRendering() {
    return mRender != null ? mRender.getThreadStrategyForRendering()
                           : ThreadStrategyForRendering.ALL_ON_UI;
  }

  public void setEmbeddedMode(@EmbeddedMode.Mode int mode) {
    if (mEmbeddedMode != EmbeddedMode.UNSET) {
      LLog.e(TAG, "setEmbeddedMode failed, embeddedMode is already set");
      return;
    }
    mEmbeddedMode = mode;
  }

  private boolean hasInitializedSize(int width, int height) {
    return width != -1 && height != -1;
  }

  private void recyclePendingTemplateData() {
    if (mInitData != null) {
      mInitData.recycle();
      mInitData = null;
    }
    if (mGlobalProps != null) {
      mGlobalProps.recycle();
      mGlobalProps = null;
    }
  }

  @Override
  protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    if (TraceEvent.isTracingStarted()) {
      HashMap<String, String> traceProps = new HashMap<>();
      traceProps.put(TraceEventDef.WIDTH_MEASURE_SPEC, MeasureSpec.toString(widthMeasureSpec));
      traceProps.put(TraceEventDef.HEIGHT_MEASURE_SPEC, MeasureSpec.toString(heightMeasureSpec));
      TraceEvent.instant(
          TraceEvent.CATEGORY_DEFAULT, TraceEventDef.LYNX_FRAME_VIEW_ON_MEASURE, traceProps);
    }

    if (!mIsBundleLoaded || mRender == null) {
      super.onMeasure(widthMeasureSpec, heightMeasureSpec);
      return;
    }

    int targetWidth = mContentWidth;
    int targetHeight = mContentHeight;
    if (!mIsIntrinsicSizeConsumed) {
      if (mWidthMode != MeasureSpec.EXACTLY) {
        targetWidth = getIntrinsicWidth();
      }
      if (mHeightMode != MeasureSpec.EXACTLY) {
        targetHeight = getIntrinsicHeight();
      }
      mIsIntrinsicSizeConsumed = true;
    }

    if (hasInitializedSize(targetWidth, targetHeight)) {
      if (TraceEvent.isTracingStarted()) {
        HashMap<String, String> traceProps = new HashMap<>();
        int targetWidthMeasureSpec = MeasureSpec.makeMeasureSpec(targetWidth, mWidthMode);
        int targetHeightMeasureSpec = MeasureSpec.makeMeasureSpec(targetHeight, mHeightMode);
        traceProps.put(
            TraceEventDef.WIDTH_MEASURE_SPEC, MeasureSpec.toString(targetWidthMeasureSpec));
        traceProps.put(
            TraceEventDef.HEIGHT_MEASURE_SPEC, MeasureSpec.toString(targetHeightMeasureSpec));
        TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT,
            TraceEventDef.LYNX_FRAME_VIEW_ON_MEASURE_TARGET, traceProps);
      }
      mRender.onMeasure(MeasureSpec.makeMeasureSpec(targetWidth, mWidthMode),
          MeasureSpec.makeMeasureSpec(targetHeight, mHeightMode));
    } else {
      super.onMeasure(widthMeasureSpec, heightMeasureSpec);
    }
  }

  @Override
  protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
    if (mRender != null) {
      mRender.onLayout(changed, left, top, right, bottom);
    }
  }

  @Override
  public void setIntrinsicContentSize(int width, int height) {
    if (width == getIntrinsicWidth() && height == getIntrinsicHeight()) {
      return;
    }
    LLog.i(TAG, "LynxFrameView::setIntrinsicContentSize width:" + width + " height:" + height);

    if (TraceEvent.isTracingStarted()) {
      HashMap<String, String> traceProps = new HashMap<>();
      traceProps.put("width", String.valueOf(width));
      traceProps.put("height", String.valueOf(height));
      TraceEvent.instant(TraceEvent.CATEGORY_DEFAULT,
          TraceEventDef.LYNX_FRAME_VIEW_SET_INTRINSIC_CONTENT_SIZE, traceProps);
    }

    mContext.findShadowNodeAndRunTask(mSign, (node) -> {
      if (node instanceof FrameShadowNode) {
        ((FrameShadowNode) node).updateIntrinsicContentSize(width, height);
      }
    });
    mIsIntrinsicSizeConsumed = false;
    super.setIntrinsicContentSize(width, height);
    onFrameIntrinsicContentSizeChanged(width, height);
  }

  @Override
  public void setAttachLynxPageUICallback(attachLynxPageUICallback callback) {
    if (mRender != null) {
      mRender.setAttachLynxPageUICallback(callback);
    } else {
      mAttachLynxPageUICallback = callback;
    }
  }

  @Override
  public LynxViewBuilder getLynxViewBuilder() {
    return null != mRender ? mRender.getLynxViewBuilder() : null;
  }

  void processRender() {
    mFrameBatch = null;
    if (!mDestroyed && mRender != null) {
      mRender.processRender();
    }
  }

  void destroy() {
    if (mDestroyed) {
      return;
    }
    mDestroyed = true;
    mPendingFirstBundle = null;
    if (mFrameBatch != null) {
      mFrameBatch.cancel(this);
      mFrameBatch = null;
    }

    LLog.i(TAG, "lynxframeview destroy " + this.toString());
    TraceEvent.beginSection(TraceEventDef.DESTORY_LYNXFRAMEVIEW);
    if (mRender != null) {
      detachFramePerformanceClientIfNeeded();
      mRender.onDetachedFromWindow();
      mRender.destroy();
      mRender = null;
    }
    recyclePendingTemplateData();
    TraceEvent.endSection(TraceEventDef.DESTORY_LYNXFRAMEVIEW);
  }

  @Override
  protected void dispatchDraw(Canvas canvas) {
    super.dispatchDraw(canvas);
    if (mRender != null) {
      mRender.onRootViewDraw(canvas);
    }
  }

  @Override
  public void sendGlobalEvent(String name, JavaOnlyArray params) {
    if (mRender != null) {
      mRender.sendGlobalEvent(name, params);
    }
  }

  private void attachFramePerformanceClientIfNeeded() {
    if (mRender != null) {
      mRender.addLynxViewClientV2(mFramePerformanceClient);
    }
  }

  void onFrameImageLoaded(LynxResourceLoadInfo info) {
    if (!mDestroyed && mContext != null
        && info.getResourceType() == LynxResourceType.LynxResourceTypeImage) {
      mContext.notifyResourceLoaded(info);
    }
  }

  private void detachFramePerformanceClientIfNeeded() {
    if (mRender != null) {
      mRender.removeLynxViewClientV2(mFramePerformanceClient);
    }
  }

  static HashMap<String, Object> buildFrameLoadMetricsDetail(
      @NonNull PerformanceEntry entry, String url, boolean isEmbeddedMode) {
    HashMap<String, Object> detail = new HashMap<>();
    detail.put(DETAIL_KEY_URL, url == null ? "" : url);
    detail.put(DETAIL_KEY_MODE, isEmbeddedMode ? MODE_EMBEDDED : MODE_STANDARD);
    detail.put(
        DETAIL_KEY_ENTRY, entry.rawMap == null ? new HashMap<>() : new HashMap<>(entry.rawMap));
    return detail;
  }

  void onFrameLoadMetricsEvent(@NonNull PerformanceEntry entry) {
    if (mContext == null || mContext.getEventEmitter() == null
        || mContext.getLynxUIOwner() == null) {
      return;
    }
    LynxBaseUI ui = mContext.getLynxUIOwner().findLynxUIBySign(mSign);
    if (ui == null || ui.getEvents() == null || !ui.getEvents().containsKey(EVENT_LOAD_METRICS)) {
      return;
    }
    mContext.getEventEmitter().sendCustomEvent(new LynxDetailEvent(mSign, EVENT_LOAD_METRICS,
        buildFrameLoadMetricsDetail(entry, mUrl, EmbeddedMode.isBaseModeEnable(mEmbeddedMode))));
  }

  void onFrameIntrinsicContentSizeChanged(int width, int height) {
    FrameEventCallback callback = mFrameEventCallback;
    if (callback != null) {
      callback.onIntrinsicContentSizeChanged(width, height);
    }
  }
}

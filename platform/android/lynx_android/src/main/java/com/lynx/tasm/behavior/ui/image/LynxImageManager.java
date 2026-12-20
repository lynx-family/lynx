// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.image;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.os.Looper;
import android.os.SystemClock;
import android.text.TextUtils;
import android.util.Log;
import android.view.View;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.Dynamic;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.react.bridge.ReadableMapKeySetIterator;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxError;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIMethodConstants;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.render.IRendererHost;
import com.lynx.tasm.behavior.render.RoundedRectangle;
import com.lynx.tasm.behavior.shadow.ShadowNode;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxFlattenUI;
import com.lynx.tasm.behavior.ui.ViewInfo;
import com.lynx.tasm.behavior.ui.utils.BackgroundDrawable;
import com.lynx.tasm.core.LynxThreadPool;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.event.LynxDetailEvent;
import com.lynx.tasm.group.ILynxViewRuntimeCacheManager;
import com.lynx.tasm.image.AutoSizeImage;
import com.lynx.tasm.image.ImageContent;
import com.lynx.tasm.image.ImageErrorCodeUtils;
import com.lynx.tasm.image.ImageEventHelper;
import com.lynx.tasm.image.ImageUtils;
import com.lynx.tasm.image.LynxImageConfig;
import com.lynx.tasm.image.LynxImageMediaFetcherProxy;
import com.lynx.tasm.image.LynxImageRequestDelegate;
import com.lynx.tasm.image.LynxImageRequestOptions;
import com.lynx.tasm.image.LynxImageRequestResult;
import com.lynx.tasm.image.LynxScaleTypeDrawable;
import com.lynx.tasm.image.ScalingUtils;
import com.lynx.tasm.image.model.AnimationListener;
import com.lynx.tasm.image.model.BitmapPostProcessor;
import com.lynx.tasm.image.model.DiskCacheChoice;
import com.lynx.tasm.image.model.ImageBlurPostProcessor;
import com.lynx.tasm.image.model.ImageInfo;
import com.lynx.tasm.image.model.ImageLoadListener;
import com.lynx.tasm.image.model.ImageRequestInfo;
import com.lynx.tasm.image.model.ImageRequestInfoBuilder;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.media.LynxMediaResourceFetcher;
import com.lynx.tasm.resourceprovider.media.OptionalBool;
import com.lynx.tasm.utils.ColorUtils;
import com.lynx.tasm.utils.UIThreadUtils;
import com.lynx.tasm.utils.UnitUtils;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import org.json.JSONException;
import org.json.JSONObject;

public class LynxImageManager implements Drawable.Callback {
  public static final String TAG = "LynxImageManager";
  private static final String FADE_IN_STYLE = "fadeIn";
  private static final int FADE_IN_DURATION_MS = 300;
  private static final int IMAGE_MODE_SCALE_TO_FILL = 0;
  private static final int IMAGE_MODE_ASPECT_FIT = 1;
  private static final int IMAGE_MODE_ASPECT_FILL = 2;
  private static final int IMAGE_MODE_CENTER = 3;

  public static final int kFlagImageLoadEvent = 1;
  public static final int kFlagImageErrorEvent = 1 << 1;
  private static final int kFlagImageStartPlayEvent = 1 << 2;
  private static final int kFlagImageCurrentLoopEvent = 1 << 3;
  private static final int kFlagImageFinalLoopEvent = 1 << 4;
  private static final int kFlagImageLoadStartEvent = 1 << 5;

  private long dirtyFlags = 0;

  private static final long SRC_CHANGED = 1 << 1;

  private static final long PLACEHOLDER_CHANGED = (1 << 2);

  private static final long CAP_INSETS_CHANGED = (1 << 3);

  private static final long MODE_CHANGED = (1 << 4);

  private static final long BLUR_RADIUS_CHANGED = (1 << 5);

  private static final long AUTO_SIZE_CHANGED = (1 << 6);

  private static final long TINT_COLOR_CHANGED = (1 << 7);

  private static final long ASYNC_REQUEST_CHANGED = (1 << 8);

  private static final long LAYOUT_CHANGED = (1 << 9);

  private static final long BORDER_CHANGED = (1 << 10);

  private static final long DOWN_SAMPLING_SCALE_CHANGED = (1 << 11);

  private static final long BORDER_RADIUS_CHANGED = (1 << 12);

  private static final long REGION_TO_DECODE_CHANGED = (1 << 13);

  private final LynxContext mContext;

  private final LynxImageLoader mImageLoader;

  private final @Nullable LynxImageRequestDelegate mImageRequestDelegate;

  private final @Nullable Object mImageCallerContext;

  private final boolean mRendererImage;
  private volatile boolean mDestroyed;
  private String mSrc;
  private LynxDetailEvent mLastImageResult;
  private boolean mPendingReload;

  private String mPlaceholder;

  private boolean mSkipRedirection;

  private boolean mDeferInvalidation;

  private boolean mDisableDefaultPlaceholder;

  private boolean mEnableResourceHint;

  private boolean mEnableCustomGifDecoder;
  @Nullable private Boolean mSkipContentLengthCheck;
  private boolean mEnableLowMemoryDecode;

  private LynxScaleTypeDrawable mImageDrawable;

  private LynxScaleTypeDrawable mPlaceholderDrawable;
  private boolean mIsPiercedImage;

  private String mCapInsets;
  private String mCapInsetsScale;

  private ScalingUtils.ScaleType mMode = ScalingUtils.ScaleType.FIT_XY;

  private String mBlurRadius;

  private boolean mAutoSize;
  private boolean mFixedSizeMode;

  private int mLoopCount = 0;

  private Bitmap.Config mBitmapConfig;

  private boolean mAutoPlay = true;

  private int mFadeDurationMs = 0;

  private long mImageFadeStartTimeMs = -1;

  private String mTintColor;

  private boolean mEnableAsyncRequest = true;

  private int mPaddingLeft;

  private int mPaddingTop;

  private int mPaddingRight;

  private int mPaddingBottom;

  private int mViewWidth;

  private int mViewHeight;

  private int mPreFetchWidth;

  private int mPreFetchHeight;

  private boolean mAwaitLocalCache;

  private boolean mUseLocalCache;

  private boolean mDisableDefaultResize;

  private ImageRequestInfo mCurImageRequest;

  private ImageRequestInfo mCurPlaceholderRequest;

  private float mBorderLeftWidth;

  private float mBorderRightWidth;

  private float mBorderTopWidth;

  private float mBorderBottomWidth;

  private float[] mBorderRadius;

  private RectF mBorderWidthRect = new RectF(0, 0, 0, 0);

  private int mImageWidth;

  private int mImageHeight;

  private long mBitmapMemorySizeBytes;

  private ShadowNode mAutoSizeShadowNode = null;

  private boolean mNeedRetryAutoSize;

  private LynxBaseUI mUI;

  private ViewInfo mViewInfo;

  private View mView = null;

  private IRendererHost mRendererHost;

  private final boolean mAsyncRedirect;

  private final LynxMediaResourceFetcher mMediaResourceFetcher;

  private boolean mEnableCheckLocalImage = false;

  private boolean mEnableStartPlayEvent;
  private boolean mEnableCurrentLoopEvent;
  private boolean mEnableAllLoopEvent;
  private boolean mEnableOnLoad;
  private boolean mEnableOnLoadStart;

  private boolean mEnableOnError;

  private int mEventMask = -1;
  private int mFallbackSign = -1;

  private OptionalBool mSrcRedirectCheckResult = OptionalBool.UNDEFINED;
  private OptionalBool mPlaceHolderRedirectCheckResult = OptionalBool.UNDEFINED;

  private final String EVENT_START_PLAY = "startplay";

  private final String EVENT_CURRENT_LOOP_COMPLETE = "currentloopcomplete";

  private final String EVENT_ALL_LOOP_COMPLETE = "finalloopcomplete";

  private static final String EVENT_LOAD_START = "loadstart";
  public static final String EVENT_LOAD = "load";

  public static final String EVENT_ERROR = "error";

  private static final String HTTP_PREFIX = "http";

  private static final int IMAGE_ORIGIN_UNKNOWN = -1;

  private static final int IMAGE_ORIGIN_MEMORY_BITMAP = 5;

  private ColorFilter mColorFilter = null;

  private ImageRequestInfo mPreImageRequestInfo = null;

  private @Nullable BackgroundDrawable.RoundRectPath mInnerClipPathForBorderRadius;

  private boolean mIsPixelated = false;

  private boolean mEnableSmoothAnimation = false;

  private boolean mEnableProgressiveRendering = false;

  private Map<String, String> mCustomParams = new HashMap<>();

  private boolean mEnableReportInfo = false;

  private boolean mEnableImageEventReport = false;

  private float mImageSRScale = 0;

  private boolean mCacheKeyPathOnly = false;

  private @Nullable Rect mRegionToDecode;

  private long mStartTimeStamp = 0;

  private long mFinishTimeStamp = 0;

  private static class ImageRequestHandle implements ImageLoadListener {
    private final ImageLoadListener mSrcLoadListenerImpl;
    private final ArrayList<Runnable> mRunnableList = new ArrayList<>();

    public ImageRequestHandle(ImageLoadListener srcLoadListener) {
      mSrcLoadListenerImpl = srcLoadListener;
    }

    synchronized public void tryHandleResult() {
      if (mRunnableList.isEmpty()) {
        return;
      }

      for (Runnable runnable : mRunnableList) {
        runnable.run();
      }

      mRunnableList.clear();
    }

    synchronized private void handleCallback(Runnable runnable) {
      mRunnableList.add(runnable);
      UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
        @Override
        public void run() {
          tryHandleResult();
        }
      });
    }

    @Override
    synchronized public void onRequestSubmit(ImageRequestInfo imageRequestInfo) {
      handleCallback(new Runnable() {
        @Override
        public void run() {
          mSrcLoadListenerImpl.onRequestSubmit(imageRequestInfo);
        }
      });
    }

    @Override
    synchronized public void onSuccess(
        @Nullable ImageContent imageContent, ImageRequestInfo requestInfo, ImageInfo imageInfo) {
      handleCallback(new Runnable() {
        @Override
        public void run() {
          mSrcLoadListenerImpl.onSuccess(imageContent, requestInfo, imageInfo);
        }
      });
    }

    @Override
    synchronized public void onFailure(int errorCode, Throwable throwable) {
      handleCallback(new Runnable() {
        @Override
        public void run() {
          mSrcLoadListenerImpl.onFailure(errorCode, throwable);
        }
      });
    }

    @Override
    synchronized public void onImageMonitorInfo(JSONObject monitorInfo) {
      handleCallback(new Runnable() {
        @Override
        public void run() {
          mSrcLoadListenerImpl.onImageMonitorInfo(monitorInfo);
        }
      });
    }
  }

  private final ImageLoadListener mSrcLoadListenerInner = new ImageLoadListener() {
    @Override
    public void onRequestSubmit(ImageRequestInfo imageRequestInfo) {}

    @Override
    public void onSuccess(
        @Nullable ImageContent imageContent, ImageRequestInfo requestInfo, ImageInfo imageInfo) {
      if (!TextUtils.equals(
              requestInfo.getUrl(), mCurImageRequest != null ? mCurImageRequest.getUrl() : null)) {
        return;
      }
      if (imageContent != null) {
        if (mIsPixelated) {
          imageContent.setFilterBitmap(false);
        }
        if (imageInfo.isAnim()) {
          imageContent.setCallback(LynxImageManager.this);
        }
      }
      if (mDeferInvalidation) {
        releaseImage(mPreImageRequestInfo);
        releaseDrawable(mImageDrawable);
        mPreImageRequestInfo = null;

        if (mImageDrawable != null) {
          mImageDrawable.releaseImageSource();
          mImageDrawable = null;
        }
      }
      mImageDrawable = new LynxScaleTypeDrawable(imageContent, mMode);
      if (!TextUtils.isEmpty(mCapInsets)) {
        mImageDrawable.setCapInsets(mCapInsets, mCapInsetsScale);
      }
      mImageWidth = imageInfo.getWidth();
      mImageHeight = imageInfo.getHeight();
      Bitmap bitmap = imageContent != null ? imageContent.getBitmap() : null;
      Bitmap.Config bitmapConfig = mBitmapConfig;
      if (bitmap != null && !bitmap.isRecycled()) {
        bitmapConfig = bitmap.getConfig();
        mBitmapMemorySizeBytes =
            calculateBitmapMemorySizeBytes(bitmap.getWidth(), bitmap.getHeight(), bitmapConfig);
      } else {
        mBitmapMemorySizeBytes =
            calculateBitmapMemorySizeBytes(mImageWidth, mImageHeight, bitmapConfig);
      }
      ILynxViewRuntimeCacheManager cacheManager = mContext.getRuntimeCacheManager();
      if (cacheManager != null) {
        cacheManager.setBitmapSizeCache(requestInfo.getUrl(), mImageWidth, mImageHeight);
      }
      justSizeIfNeeded();
      if (mColorFilter != null) {
        mImageDrawable.setColorFilter(mColorFilter);
      }
      configureBounds(mImageDrawable);
      startImageTransitionIfNeeded();
      onImageLoadSuccess(mImageWidth, mImageHeight);
      reportImageSuccess(imageInfo, bitmapConfig);
      invalidate();
      onImageRequestFinished(requestInfo, 0, null, imageInfo.getOrigin());
    }

    @Override
    public void onFailure(int errorCode, Throwable throwable) {
      LLog.e(TAG, "onFailed src:" + mSrc + ",with reason:" + throwable.getMessage());
      final int categoryCode = ImageErrorCodeUtils.checkImageExceptionCategory(errorCode);
      String error = throwable.getMessage();
      if (TextUtils.isEmpty(error)) {
        error = Log.getStackTraceString(throwable);
        if (error != null && error.length() > 200) {
          error = error.substring(0, 200);
        }
      }
      LynxError lynxError = new LynxError(
          categoryCode, "Android LynxImageManager loading image failed", "", LynxError.LEVEL_ERROR);
      lynxError.setRootCause(error);
      onImageLoadError(lynxError, categoryCode, errorCode);
      reportImageFailure(errorCode, error);
      if (mCurImageRequest != null) {
        onImageRequestFinished(mCurImageRequest, errorCode, throwable, IMAGE_ORIGIN_UNKNOWN);
      }
    }

    @Override
    public void onImageMonitorInfo(JSONObject monitorInfo) {
      if (mEnableReportInfo) {
        sendLoadWithReportInfo(monitorInfo);
      }
    }
  };

  private final ImageRequestHandle mSrcLoadListener = new ImageRequestHandle(mSrcLoadListenerInner);
  private final ImageLoadListener mPlaceHolderListener = new ImageLoadListener() {
    @Override
    public void onRequestSubmit(ImageRequestInfo imageRequestInfo) {}

    @Override
    public void onSuccess(
        @Nullable ImageContent imageContent, ImageRequestInfo requestInfo, ImageInfo imageInfo) {
      if (!TextUtils.equals(requestInfo.getUrl(),
              mCurPlaceholderRequest != null ? mCurPlaceholderRequest.getUrl() : null)) {
        return;
      }
      mPlaceholderDrawable = new LynxScaleTypeDrawable(imageContent, mMode);
      configureBounds(mPlaceholderDrawable);
      invalidate();
    }

    @Override
    public void onFailure(int errorCode, Throwable throwable) {}

    @Override
    public void onImageMonitorInfo(JSONObject monitorInfo) {}
  };

  private final AnimationListener mAnimationListener = new AnimationListener() {
    @Override
    public void onAnimationStart(Drawable drawable) {
      if (shouldEmitStartPlayEvent()) {
        sendCustomEvent(EVENT_START_PLAY);
      }
    }

    @Override
    public void onAnimationFinalLoop(Drawable drawable) {
      if (shouldEmitFinalLoopEvent()) {
        // It needs to send EVENT_CURRENT_LOOP_COMPLETE to ensure that both ends are consistent
        sendCustomEvent(EVENT_ALL_LOOP_COMPLETE);
      }
    }

    @Override
    public void onAnimationCurrentLoop(Drawable drawable) {
      if (shouldEmitCurrentLoopEvent()) {
        sendCustomEvent(EVENT_CURRENT_LOOP_COMPLETE);
      }
    }
  };
  private Rect mDrawableBounds;

  public LynxImageManager(LynxContext context) {
    this(context, false);
  }

  public LynxImageManager(LynxContext context, boolean rendererImage) {
    mRendererImage = rendererImage;
    mContext = context;
    mImageLoader = new LynxImageLoader(mContext.getImageFetcher());
    mMediaResourceFetcher = new LynxImageMediaFetcherProxy(mContext);
    mAsyncRedirect =
        (mContext.getMediaResourceFetcher() != null || mContext.getAsyncImageInterceptor() != null);
    mEnableCheckLocalImage = mContext.isEnableCheckLocalImage();
    LynxImageConfig imageConfig = mContext.getLynxImageConfig();
    mImageRequestDelegate = imageConfig == null ? null : imageConfig.getImageRequestDelegate();
    Object callerContext = mContext.getFrescoCallerContext();
    if (mImageRequestDelegate != null) {
      Object imageCallerContext = mImageRequestDelegate.getImageCallerContext();
      if (imageCallerContext != null) {
        callerContext = imageCallerContext;
      }
    }
    mImageCallerContext = callerContext;
    if (imageConfig != null) {
      mEnableProgressiveRendering = imageConfig.getEnableProgressiveRendering();
      if (imageConfig.getImageCustomParam() != null) {
        mCustomParams.putAll(imageConfig.getImageCustomParam());
      }
    }
    mEnableImageEventReport = LynxEnv.inst().enableImageEventReport();
  }

  public void onNodeReload() {
    mPendingReload = true;
  }

  public void onPatchFinish() {
    LynxDetailEvent result = mPendingReload ? mLastImageResult : null;
    mPendingReload = false;
    // Property updates can precede onNodeReady, which starts the new request.
    if (result == null
        || isDirty(SRC_CHANGED | BLUR_RADIUS_CHANGED | DOWN_SAMPLING_SCALE_CHANGED
            | REGION_TO_DECODE_CHANGED)) {
      return;
    }
    if (mContext != null && getEventSign() >= 0
        && (EVENT_LOAD.equals(result.getName()) ? shouldEmitLoadEvent() : shouldEmitErrorEvent())) {
      mContext.getEventEmitter().sendCustomEvent(new LynxDetailEvent(
          getEventSign(), result.getName(), new HashMap<>(result.eventParams())));
    }
  }

  private void sendImageResult(LynxDetailEvent result) {
    mLastImageResult = result;
    // A real callback fulfills the pending notification for this request.
    mPendingReload = false;
    mContext.getEventEmitter().sendCustomEvent(result);
  }

  // region setProps
  public void setSkipRedirection(boolean skipRedirection) {
    mSkipRedirection = skipRedirection;
  }

  public void setDeferInvalidation(boolean defer) {
    mDeferInvalidation = defer;
  }

  public void setDisableDefaultPlaceholder(boolean disable) {
    mDisableDefaultPlaceholder = disable;
  }

  public void setEnableResourceHint(boolean enable) {
    mEnableResourceHint = enable;
  }

  public void setEnableLowMemoryDecode(boolean enable) {
    mEnableLowMemoryDecode = enable;
  }

  public void setSkipContentLengthCheck(boolean skip) {
    mSkipContentLengthCheck = skip;
  }

  public void setEnableCustomGifDecoder(boolean enable) {
    mEnableCustomGifDecoder = enable;
  }

  public void setSrc(String src) {
    if (!TextUtils.equals(src, mSrc)) {
      mLastImageResult = null;
      mSrc = src;
      dirtyFlags |= SRC_CHANGED;
    }
  }

  String getSrc() {
    return mSrc;
  }

  public void markSrcDirty() {
    dirtyFlags |= SRC_CHANGED;
  }

  public void setPlaceholder(String placeholder) {
    if (!TextUtils.equals(placeholder, mPlaceholder)) {
      mPlaceholder = placeholder;
      dirtyFlags |= PLACEHOLDER_CHANGED;
    }
  }

  public void setCapInsets(String capInsets) {
    if (!TextUtils.equals(capInsets, mCapInsets)) {
      mCapInsets = capInsets;
      dirtyFlags |= CAP_INSETS_CHANGED;
    }
  }

  public void setCapInsetsBackUp(String capInsetsBackUp) {
    if (!TextUtils.equals(capInsetsBackUp, mCapInsets)) {
      mCapInsets = capInsetsBackUp;
      dirtyFlags |= CAP_INSETS_CHANGED;
    }
  }

  public void setMode(@Nullable String mode) {
    setMode(getMode(mode));
    mFixedSizeMode = "widthFix".equals(mode) || "heightFix".equals(mode);
  }

  public void setMode(int mode) {
    setMode(getMode(mode));
  }

  private void setMode(ScalingUtils.ScaleType scaleType) {
    if (!Objects.equals(scaleType, mMode)) {
      mMode = scaleType;
      dirtyFlags |= MODE_CHANGED;
    }
  }

  public void setBlurRadius(String radius) {
    if (!TextUtils.equals(radius, mBlurRadius)) {
      mBlurRadius = radius;
      dirtyFlags |= BLUR_RADIUS_CHANGED;
    }
  }

  public void setAutoSize(boolean autoSize) {
    if (autoSize != mAutoSize) {
      mAutoSize = autoSize;
      dirtyFlags |= AUTO_SIZE_CHANGED;
    }
  }

  private boolean usesAutoSize() {
    return mAutoSize || mFixedSizeMode;
  }

  public void setLoopCount(int count) {
    if (count <= 0) {
      count = 0;
    }
    mLoopCount = count;
  }

  public void setImageConfig(Bitmap.Config config) {
    mBitmapConfig = config;
  }

  public void setAutoPlay(boolean autoPlay) {
    mAutoPlay = autoPlay;
  }

  public void setTintColor(String color) {
    if (!TextUtils.equals(color, mTintColor)) {
      mTintColor = color;
      if (ColorUtils.isValid(mTintColor)) {
        mColorFilter =
            new PorterDuffColorFilter(ColorUtils.parse(mTintColor), PorterDuff.Mode.SRC_IN);
      } else {
        mColorFilter = null;
      }
      dirtyFlags |= TINT_COLOR_CHANGED;
    }
  }

  public void setImageTransitionStyle(String style) {
    if (FADE_IN_STYLE.equals(style)) {
      mFadeDurationMs = FADE_IN_DURATION_MS;
    } else {
      mFadeDurationMs = 0;
    }
  }

  public void setAsyncRequest(boolean enable) {
    if (mEnableAsyncRequest != enable) {
      mEnableAsyncRequest = enable;
      dirtyFlags |= ASYNC_REQUEST_CHANGED;
    }
  }

  public void setPreFetchWidth(String width) {
    mPreFetchWidth =
        (int) UnitUtils.toPxWithDisplayMetrics(width, 0, 0, 0, 0, -1, mContext.getScreenMetrics());
  }

  public void setCapInsetsScale(String capInsetsScale) {
    if (!TextUtils.equals(capInsetsScale, mCapInsetsScale)) {
      mCapInsetsScale = capInsetsScale;
      dirtyFlags |= CAP_INSETS_CHANGED;
    }
  }

  public void setPreFetchHeight(String height) {
    mPreFetchHeight =
        (int) UnitUtils.toPxWithDisplayMetrics(height, 0, 0, 0, 0, -1, mContext.getScreenMetrics());
  }

  public void setLocalCache(@Nullable Dynamic localCache) {
    ImageUtils.LocalCacheState state = ImageUtils.parseLocalCache(localCache);
    mUseLocalCache = state.mUseLocalCache;
    mAwaitLocalCache = state.mAwaitLocalCache;
  }

  public void setDisableDefaultResize(boolean disable) {
    mDisableDefaultResize = disable;
  }

  public void setLynxBaseUI(LynxBaseUI ui) {
    mUI = ui;
  }

  public void setViewInfo(ViewInfo viewInfo) {
    mViewInfo = viewInfo;
  }

  public void setView(View view) {
    mView = view;
  }

  public void setRendererHost(IRendererHost rendererHost) {
    mRendererHost = rendererHost;
  }

  public void setEventMask(int eventMask) {
    mEventMask = eventMask;
  }

  public void setFallbackSign(int sign) {
    mFallbackSign = sign;
  }

  private int getEventSign() {
    if (mUI != null) {
      return mUI.getSign();
    }
    return mFallbackSign;
  }

  private boolean shouldEmitLoadStartEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageLoadStartEvent) != 0;
    }
    return mEnableOnLoadStart;
  }

  private boolean shouldEmitLoadEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageLoadEvent) != 0;
    }
    return mEnableOnLoad;
  }

  private boolean shouldEmitErrorEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageErrorEvent) != 0;
    }
    return mEnableOnError;
  }

  private boolean shouldEmitStartPlayEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageStartPlayEvent) != 0;
    }
    return mEnableStartPlayEvent;
  }

  private boolean shouldEmitCurrentLoopEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageCurrentLoopEvent) != 0;
    }
    return mEnableCurrentLoopEvent;
  }

  private boolean shouldEmitFinalLoopEvent() {
    if (mEventMask >= 0) {
      return (mEventMask & kFlagImageFinalLoopEvent) != 0;
    }
    return mEnableAllLoopEvent;
  }

  void setIsPixelated(boolean isPixelated) {
    this.mIsPixelated = isPixelated;
  }

  // endregion

  // region UIMethod
  public void updatePropertiesInterval(ReadableMap props) {
    if (TraceEvent.isTracingStarted()) {
      TraceEvent.beginSection(TraceEventDef.IMAGE_MANAGER_UPDATE_PROPS_INTERVAL);
    }
    ReadableMapKeySetIterator iterator = props.keySetIterator();
    while (iterator.hasNextKey()) {
      String name = iterator.nextKey();
      switch (name) {
        case PropsConstants.ENABLE_IMAGE_ASYNC_REQUEST:
          setAsyncRequest(props.getBoolean(name, false));
          break;
        case PropsConstants.AUTO_SIZE:
          setAutoSize(props.getBoolean(name, false));
          break;
        case PropsConstants.AUTO_PLAY:
          setAutoPlay(props.getBoolean(name, true));
          break;
        case PropsConstants.BLUR_RADIUS:
          setBlurRadius(props.getString(name));
          break;
        case PropsConstants.CAP_INSETS_BACKUP:
          setCapInsetsBackUp(props.getString(name));
          break;
        case PropsConstants.CAP_INSETS_SCALE:
          setCapInsetsScale(props.getString(name));
          break;
        case PropsConstants.CAP_INSETS:
          setCapInsets(props.getString(name));
          break;
        case PropsConstants.DEFER_SRC_INVALIDATION:
          setDeferInvalidation(props.getBoolean(name, false));
          break;
        case PropsConstants.DISABLE_DEFAULT_PLACEHOLDER:
          setDisableDefaultPlaceholder(props.getBoolean(name, false));
          break;
        case PropsConstants.DISABLE_DEFAULT_RESIZE:
          setDisableDefaultResize(props.getBoolean(name, false));
          break;
        case PropsConstants.ANDROID_ENABLE_LOW_MEMORY_DECODE:
          setEnableLowMemoryDecode(props.getBoolean(name, false));
          break;
        case PropsConstants.ANDROID_SKIP_CONTENT_LENGTH_CHECK:
          setSkipContentLengthCheck(props.getBoolean(name, false));
          break;
        case PropsConstants.ENABLE_CUSTOM_GIF_DECODER:
          setEnableCustomGifDecoder(props.getBoolean(name, false));
          break;
        case PropsConstants.ENABLE_RESOURCE_HINT:
          setEnableResourceHint(props.getBoolean(name, false));
          break;
        case PropsConstants.IAMGE_CONFIG:
          setImageConfig(props.getString(name));
          break;
        case PropsConstants.LOCAL_CACHE:
          setLocalCache(props.getDynamic(name));
          break;
        case PropsConstants.LOOP_COUNT:
          setLoopCount(props.getInt(name, 0));
          break;
        case PropsConstants.MODE:
          setMode(props.getString(name));
          break;
        case PropsConstants.PLACEHOLDER:
          setPlaceholder(props.getString(name));
          break;
        case PropsConstants.IMAGE_TRANSITION_STYLE:
          setImageTransitionStyle(props.getString(name));
          break;
        case PropsConstants.PRE_FETCH_HEIGHT:
          setPreFetchHeight(props.getString(name));
          break;
        case PropsConstants.PRE_FETCH_WIDTH:
          setPreFetchWidth(props.getString(name));
          break;
        case PropsConstants.SKIP_REDIRECTION:
          setSkipRedirection(props.getBoolean(name, false));
          break;
        case PropsConstants.SRC:
          setSrc(props.getString(name));
          break;
        case PropsConstants.TINT_COLOR:
          setTintColor(props.getString(name));
          break;
        case PropsConstants.IMAGE_ENABLE_SMOOTH_ANIMATION:
          setSmoothAnimation(props.getBoolean(name, false));
          break;
        case PropsConstants.IMAGE_ENABLE_PROGRESSIVE_RENDERING:
          setProgressiveRendering(props.getBoolean(name, false));
          break;
        case PropsConstants.IMAGE_ADDITIONAL_CUSTOM_INFO:
          setImageCustomParams(props.getMap(name));
          break;
        case PropsConstants.ENABLE_REPORT_INFO:
          setEnableReportInfo(props.getBoolean(name, false));
          break;
        case PropsConstants.IMAGE_ENABLE_SUPER_RESOLUTION: {
          float srScale = 0;
          if (props.getBoolean(name)) {
            srScale = 1.0f;
          }
          setImageSRScale(srScale);
          break;
        }
        case PropsConstants.IMAGE_SUPER_RESOLUTION_SCALE:
          setImageSRScale((float) props.getDouble(name, 0.0));
          break;
        case PropsConstants.ANDROID_CACHE_KEY_PATH_ONLY:
          setCacheKeyPathOnly(props.getBoolean(name, false));
          break;
        case PropsConstants.REGION_TO_DECODE:
          setRegionToDecode(props.getMap(name));
          break;
      }
    }
    updateRedirectCheckResult();
    TraceEvent.endSection(TraceEventDef.IMAGE_MANAGER_UPDATE_PROPS_INTERVAL);
  }

  public void pauseAnimation(ReadableMap params, Callback callback) {
    if (mImageDrawable != null && mImageLoader.pauseAnimation(mImageDrawable.getAnimDrawable())) {
      callback.invoke(LynxUIMethodConstants.SUCCESS, "Animation paused.");
    } else {
      callback.invoke(LynxUIMethodConstants.PARAM_INVALID, "Not support pause yet");
    }
  }

  public void resumeAnimation(ReadableMap params, Callback callback) {
    if (mImageDrawable != null && mImageLoader.resumeAnimation(mImageDrawable.getAnimDrawable())) {
      callback.invoke(LynxUIMethodConstants.SUCCESS, "Animation resumed.");
    } else {
      callback.invoke(LynxUIMethodConstants.PARAM_INVALID, "Not support resume yet");
    }
  }

  public void stopAnimation(ReadableMap params, Callback callback) {
    if (mImageDrawable != null && mImageLoader.stopAnimation(mImageDrawable.getAnimDrawable())) {
      callback.invoke(LynxUIMethodConstants.SUCCESS, "Animation stopped.");
    } else {
      callback.invoke(LynxUIMethodConstants.PARAM_INVALID, "Not support stop yet");
    }
  }

  public void startAnimate(ReadableMap params, Callback callback) {
    if (mImageDrawable != null && mImageLoader.startAnimation(mImageDrawable.getAnimDrawable())) {
      callback.invoke(LynxUIMethodConstants.SUCCESS, "Animation started.");
    } else {
      callback.invoke(LynxUIMethodConstants.PARAM_INVALID, "Not support start yet");
    }
  }

  // endregion

  void updateRedirectCheckResult() {
    if (mSkipRedirection) {
      return;
    }
    if (!mEnableCheckLocalImage) {
      return;
    }
    boolean needUpdateSrc = isDirty(SRC_CHANGED);
    boolean needUpdatePlaceholder = isDirty(PLACEHOLDER_CHANGED);
    LynxResourceRequest srcRequest = null;
    LynxResourceRequest placeholderRequest = null;
    if (needUpdateSrc) {
      if (mImageLoader.canParseUrl(mSrc)) {
        mSrcRedirectCheckResult = OptionalBool.FALSE;
      } else {
        mSrcRedirectCheckResult = mMediaResourceFetcher.isLocalResource(mSrc);
      }
      if (mSrcRedirectCheckResult != OptionalBool.FALSE) {
        srcRequest = new LynxResourceRequest(
            mSrc, LynxResourceRequest.LynxResourceType.LynxResourceTypeImage);
      }
    }
    if (needUpdatePlaceholder) {
      if (mImageLoader.canParseUrl(mPlaceholder)) {
        mPlaceHolderRedirectCheckResult = OptionalBool.FALSE;
      } else {
        mPlaceHolderRedirectCheckResult = mMediaResourceFetcher.isLocalResource(mPlaceholder);
      }
      if (mPlaceHolderRedirectCheckResult != OptionalBool.FALSE) {
        placeholderRequest = new LynxResourceRequest(
            mPlaceholder, LynxResourceRequest.LynxResourceType.LynxResourceTypeImage);
      }
    }

    if (Thread.currentThread() != Looper.getMainLooper().getThread() || !mAsyncRedirect) {
      if (srcRequest != null) {
        mSrc = mMediaResourceFetcher.shouldRedirectUrl(srcRequest);
      }
      if (placeholderRequest != null) {
        mPlaceholder = mMediaResourceFetcher.shouldRedirectUrl(placeholderRequest);
      }
    } else if (srcRequest != null || placeholderRequest != null) {
      LynxResourceRequest finalSrcRequest = srcRequest;
      LynxResourceRequest finalPlaceholderRequest = placeholderRequest;
      if (srcRequest != null) {
        dirtyFlags &= ~SRC_CHANGED;
      }
      if (placeholderRequest != null) {
        dirtyFlags &= ~PLACEHOLDER_CHANGED;
      }
      LynxThreadPool.getBriefIOExecutor().execute(() -> {
        boolean srcUpdated = false;
        boolean placeHolderUpdated = false;
        if (finalPlaceholderRequest != null) {
          mPlaceholder = mMediaResourceFetcher.shouldRedirectUrl(finalPlaceholderRequest);
          placeHolderUpdated = true;
        }
        if (finalSrcRequest != null) {
          mSrc = mMediaResourceFetcher.shouldRedirectUrl(finalSrcRequest);
          srcUpdated = true;
        }

        boolean finalSrcUpdated = srcUpdated;
        boolean finalPlaceHolderUpdated = placeHolderUpdated;
        UIThreadUtils.runOnUiThread(() -> {
          if (finalSrcUpdated) {
            dirtyFlags |= SRC_CHANGED;
          }
          if (finalPlaceHolderUpdated) {
            dirtyFlags |= PLACEHOLDER_CHANGED;
          }
          onNodeReady();
        });
      });
    }
  }

  public void onPropsUpdated() {}

  private void updateImageSource() {
    mLastImageResult = null;
    if (TraceEvent.isTracingStarted()) {
      TraceEvent.beginSection(TraceEventDef.IMAGE_MANAGER_UPDATE_IMAGE_SOURCE);
    }
    int width = 0;
    int height = 0;
    boolean needRequest = true;
    if (mViewWidth > 0 && mViewHeight > 0) {
      width = mViewWidth;
      height = mViewHeight;
    } else if (mPreFetchWidth > 0 && mPreFetchHeight > 0) {
      width = mPreFetchWidth;
      height = mPreFetchHeight;
    } else if (!usesAutoSize()) {
      needRequest = false;
    }
    if (needRequest) {
      int finalWidth = width;
      int finalHeight = height;
      LynxThreadPool.postUIOperationTask(new Runnable() {
        @Override
        public void run() {
          tryFetchImageFromService(finalWidth, finalHeight);
        }
      });
    }
    TraceEvent.endSection(TraceEventDef.IMAGE_MANAGER_UPDATE_IMAGE_SOURCE);
  }

  private void updatePlaceholderSource() {
    if (TraceEvent.isTracingStarted()) {
      TraceEvent.beginSection(TraceEventDef.IMAGE_MANAGER_UPDATE_PLACEHOLDER_SOURCE);
    }
    int width = 0;
    int height = 0;
    boolean needRequest = true;
    if (mViewWidth > 0 && mViewHeight > 0) {
      width = mViewWidth;
      height = mViewHeight;
    } else if (mPreFetchWidth > 0 && mPreFetchHeight > 0) {
      width = mPreFetchWidth;
      height = mPreFetchHeight;
    } else {
      needRequest = false;
    }
    if (needRequest) {
      tryFetchPlaceholderFromService(width, height);
    }
    TraceEvent.endSection(TraceEventDef.IMAGE_MANAGER_UPDATE_PLACEHOLDER_SOURCE);
  }

  public void onNodeReady() {
    // An async redirect started before Renderer attachment can finish afterwards.
    // Only the Fragment's manager should load images for a Renderer-backed UIImage.
    if (mUI instanceof UIImage && ((UIImage) mUI).getView().getRenderer() != null) {
      return;
    }
    // set one more time, need opt
    updateNodeProps();
    invalidate();
  }

  public void updateNodeProps() {
    // Clear DOWN_SAMPLING_SCALE_CHANGED to avoid duplicate requests on size changes when resize is
    // disabled (via enable-resource-hint/auto-size/disable-default-resize). mCurImageRequest !=
    // null ensures we only intercept duplicate requests, preventing accidental drops of the
    // deferred first request missing layout size.
    if (isDirty(DOWN_SAMPLING_SCALE_CHANGED)
        && (mDisableDefaultResize || usesAutoSize() || mEnableResourceHint)
        && mCurImageRequest != null) {
      dirtyFlags &= ~DOWN_SAMPLING_SCALE_CHANGED;
    }
    if (isDirty(MODE_CHANGED) && mImageDrawable != null) {
      mImageDrawable.setScaleType(mMode);
    }
    if (isDirty(CAP_INSETS_CHANGED) && mImageDrawable != null) {
      mImageDrawable.setCapInsets(mCapInsets, mCapInsetsScale);
    }
    if (isDirty(TINT_COLOR_CHANGED) && mImageDrawable != null) {
      mImageDrawable.setColorFilter(mColorFilter);
    }

    if (isDirty(PLACEHOLDER_CHANGED)) {
      releaseImage(mCurPlaceholderRequest);
      releaseDrawable(mPlaceholderDrawable);
      if (mPlaceholderDrawable != null) {
        mPlaceholderDrawable.releaseImageSource();
        mPlaceholderDrawable = null;
      }
      mCurPlaceholderRequest = null;
      updatePlaceholderSource();
    }

    if (isDirty(SRC_CHANGED) || isDirty(BLUR_RADIUS_CHANGED) || isDirty(DOWN_SAMPLING_SCALE_CHANGED)
        || isDirty(REGION_TO_DECODE_CHANGED)) {
      if (!mDeferInvalidation) {
        releaseImage(mCurImageRequest); // TODO(linxs:) to be removed!
        releaseDrawable(mImageDrawable); // TODO(linxs:) it's better to move to ImageContent to do
        // release drawable?
        if (mImageDrawable != null) {
          mImageDrawable.releaseImageSource();
          mImageDrawable = null;
        }

        mCurImageRequest = null;
        mImageWidth = 0;
        mImageHeight = 0;
        mBitmapMemorySizeBytes = 0;
      } else {
        mPreImageRequestInfo = mCurImageRequest;
      }
      updateImageSource();
    }
    if (isDirty(LAYOUT_CHANGED) || isDirty(BORDER_CHANGED) || isDirty(BORDER_RADIUS_CHANGED)) {
      updateDrawingBounds();
    }

    if (mNeedRetryAutoSize) {
      mNeedRetryAutoSize = false;
      if (usesAutoSize()) {
        justSizeIfNeeded();
      }
    }
    dirtyFlags = 0;
  }

  private void releaseImage(ImageRequestInfo requestInfo) {
    if (requestInfo != null) {
      mImageLoader.releaseImage(requestInfo);
    }
  }

  private void releaseDrawable(Drawable drawable) {
    if (drawable != null) {
      mImageLoader.releaseAnimDrawable(drawable.getCurrent());
    }
  }

  private ImageRequestInfo createImageRequest(int width, int height, String url, boolean isSrc) {
    if (TextUtils.isEmpty(url)) {
      return null;
    }
    ImageRequestInfoBuilder builder = new ImageRequestInfoBuilder();
    builder.setUrl(url)
        .setResizeWidth(width)
        .setResizeHeight(height)
        .setLoopCount(mLoopCount)
        .setCallerContext(mImageCallerContext)
        .setEnableAnimationAutoPlay(mAutoPlay)
        .setEnableDownSampling(!mDisableDefaultResize && !usesAutoSize())
        .setEnableAsyncRequest(mEnableAsyncRequest)
        .setEnableGifLiteDecoder(mEnableCustomGifDecoder)
        .setEnableLowMemoryDecode(mEnableLowMemoryDecode)
        .setEnableResourceHint(mEnableResourceHint)
        .setSmoothAnimation(mEnableSmoothAnimation)
        .setProgressiveRendering(mEnableProgressiveRendering)
        .setEnableReportInfo(mEnableReportInfo)
        .setCacheKeyPathOnly(mCacheKeyPathOnly);

    if (mSkipContentLengthCheck != null) {
      builder.setSkipContentLengthCheck(mSkipContentLengthCheck);
    }

    if (mImageSRScale > 0.0f) {
      builder.setImageSRScale(mImageSRScale);
    }
    if (!mCustomParams.isEmpty()) {
      builder.setCustomParam(mCustomParams);
    } else if (mContext.getImageCustomParam() != null) {
      builder.setCustomParam(mContext.getImageCustomParam());
    }
    if (mBitmapConfig != null) {
      builder.setBitmapConfig(mBitmapConfig);
    }
    if (mContext.getEnableImageSmallDiskCache()) {
      builder.setDiskCacheChoice(DiskCacheChoice.SMALL_DISK);
    }
    boolean hasBlurPostProcessor = false;
    if (!TextUtils.isEmpty(mBlurRadius)) {
      float radius = UnitUtils.toPxWithDisplayMetrics(
          mBlurRadius, 0, 0, 0, 0, -1, mContext.getScreenMetrics());
      if (radius > 0) {
        ImageBlurPostProcessor postProcessor = new ImageBlurPostProcessor((int) radius);
        List<BitmapPostProcessor> postProcessors = new ArrayList<>();
        postProcessors.add(postProcessor);
        builder.setBitmapPostProcessor(postProcessors);
        // The native blur processor requires ARGB_8888.
        builder.setBitmapConfig(Bitmap.Config.ARGB_8888);
        hasBlurPostProcessor = true;
      }
    }
    if (mRegionToDecode != null) {
      builder.setRegionToDecode(mRegionToDecode);
    }
    if (isSrc) {
      LynxImageRequestOptions requestOptions = prepareImageRequest(builder.build());
      // The renderer image may be destroyed while the host prepares the request.
      if (mRendererImage && mDestroyed) {
        return null;
      }
      mIsPiercedImage = requestOptions != null && requestOptions.isPiercedImage();
      if (mIsPiercedImage) {
        if (mPreImageRequestInfo != mCurImageRequest) {
          releaseImage(mPreImageRequestInfo);
        }
        mPreImageRequestInfo = null;
        releaseAllImage();
        invalidate();
        return null;
      }
      if (requestOptions != null) {
        if (!TextUtils.isEmpty(requestOptions.getFinalUrl())) {
          builder.setUrl(requestOptions.getFinalUrl());
        }
        if (requestOptions.getFallbackUrls() != null) {
          builder.setFallbackUrls(requestOptions.getFallbackUrls());
        }
        if (requestOptions.getUseRGB565() && !hasBlurPostProcessor) {
          builder.setBitmapConfig(
              mImageSRScale <= 0 ? Bitmap.Config.RGB_565 : Bitmap.Config.ARGB_8888);
        }
      }
    }
    return builder.build();
  }

  public void tryFetchImageFromService(int width, int height) {
    AnimationListener animationListener =
        (shouldEmitFinalLoopEvent() || shouldEmitStartPlayEvent() || shouldEmitCurrentLoopEvent())
        ? mAnimationListener
        : null;
    String requestUrl = mSrc;
    if (mRendererImage) {
      // Resolve on the existing image request worker, before constructing the cache key.
      requestUrl = resolveRendererImageUrl(requestUrl);
      if (mDestroyed) {
        return;
      }
    }
    ImageRequestInfo requestInfo = createImageRequest(width, height, requestUrl, true);
    if (requestInfo != null) {
      mLastImageResult = null;
      mCurImageRequest = requestInfo;
      mStartTimeStamp = System.currentTimeMillis();
      if (shouldEmitLoadStartEvent() && getEventSign() >= 0) {
        LynxDetailEvent event = new LynxDetailEvent(getEventSign(), EVENT_LOAD_START);
        event.addDetail("url", mSrc);
        mContext.getEventEmitter().sendCustomEvent(event);
      }
      mImageLoader.fetchImage(requestInfo, mSrcLoadListener, animationListener, mContext);
    }
  }

  private LynxImageRequestOptions prepareImageRequest(@NonNull ImageRequestInfo requestInfo) {
    if (mImageRequestDelegate == null || !isHttpImageRequest(requestInfo)) {
      return null;
    }
    try {
      return mImageRequestDelegate.prepareImageRequest(requestInfo);
    } catch (Exception exception) {
      LLog.e(TAG, "prepareImageRequest failed: " + Log.getStackTraceString(exception));
      return null;
    }
  }

  private void onImageRequestFinished(@NonNull ImageRequestInfo requestInfo, int errorCode,
      @Nullable Throwable throwable, int imageOrigin) {
    if (mImageRequestDelegate == null || !isHttpImageRequest(requestInfo)) {
      return;
    }
    mImageRequestDelegate.onImageRequestFinished(
        requestInfo, new LynxImageRequestResult(errorCode, throwable, imageOrigin));
  }

  private static boolean isHttpImageRequest(@NonNull ImageRequestInfo requestInfo) {
    String url = requestInfo.getUrl();
    return url != null && url.startsWith(HTTP_PREFIX);
  }

  private String resolveRendererImageUrl(String url) {
    if (TextUtils.isEmpty(url) || !mEnableCheckLocalImage || mSkipRedirection
        || mImageLoader.canParseUrl(url)
        || mMediaResourceFetcher.isLocalResource(url) == OptionalBool.FALSE) {
      return url;
    }
    return mMediaResourceFetcher.shouldRedirectUrl(
        new LynxResourceRequest(url, LynxResourceRequest.LynxResourceType.LynxResourceTypeImage));
  }

  public void tryFetchPlaceholderFromService(int width, int height) {
    if (mImageDrawable != null) {
      return;
    }
    String url = mPlaceholder;
    if (mRendererImage) {
      url = resolveRendererImageUrl(url);
      if (mDestroyed || mImageDrawable != null) {
        return;
      }
    }
    ImageRequestInfo requestInfo = createImageRequest(width, height, url, false);
    if (requestInfo != null) {
      mCurPlaceholderRequest = requestInfo;
      mImageLoader.fetchImage(requestInfo, mPlaceHolderListener, null, mContext);
    }
  }

  public void destroy() {
    mDestroyed = true;
    mLastImageResult = null;
    releaseAllImage();
  }

  private void releaseAllImage() {
    releaseImage(mCurImageRequest);
    releaseImage(mCurPlaceholderRequest);
    releaseDrawable(mImageDrawable);
    releaseDrawable(mPlaceholderDrawable);
    mCurImageRequest = null;
    mCurPlaceholderRequest = null;
    mImageWidth = 0;
    mImageHeight = 0;
    mBitmapMemorySizeBytes = 0;

    if (mImageDrawable != null) {
      mImageDrawable.releaseImageSource();
      mImageDrawable = null;
    }

    if (mPlaceholderDrawable != null) {
      mPlaceholderDrawable.releaseImageSource();
      mPlaceholderDrawable = null;
    }
  }

  public void tryHandleResult() {
    if (mSrcLoadListener == null) {
      return;
    }
    mSrcLoadListener.tryHandleResult();
  }

  public void updateInnerClipPathForBorderRadius(RoundedRectangle rect) {
    if (rect == null || !rect.hasBorderRadius()) {
      mInnerClipPathForBorderRadius = null;
      return;
    }
    mInnerClipPathForBorderRadius = new BackgroundDrawable.RoundRectPath();
    mInnerClipPathForBorderRadius.updateValue(rect.getRect(), rect.getBorderRadii());
  }

  public void onDraw(Canvas canvas) {
    mSrcLoadListener.tryHandleResult();

    canvas.save();
    if (mInnerClipPathForBorderRadius != null && mInnerClipPathForBorderRadius.path != null) {
      canvas.clipPath(mInnerClipPathForBorderRadius.path);
    }
    if (mViewWidth > 0 && mViewHeight > 0) {
      drawImageWithTransition(canvas);
    }
    canvas.restore();
  }

  private void startImageTransitionIfNeeded() {
    if (mFadeDurationMs > 0) {
      mImageFadeStartTimeMs = SystemClock.uptimeMillis();
    } else {
      mImageFadeStartTimeMs = -1;
    }
  }

  private void drawImageWithTransition(Canvas canvas) {
    if (mImageDrawable == null) {
      if (mPlaceholderDrawable != null) {
        mPlaceholderDrawable.draw(canvas);
      }
      return;
    }
    if (mImageFadeStartTimeMs < 0 || mFadeDurationMs <= 0) {
      mImageDrawable.draw(canvas);
      return;
    }

    long elapsedMs = SystemClock.uptimeMillis() - mImageFadeStartTimeMs;
    if (elapsedMs >= mFadeDurationMs) {
      mImageFadeStartTimeMs = -1;
      mImageDrawable.setAlpha(255);
      mImageDrawable.draw(canvas);
      return;
    }

    // Keep the placeholder only during the fade, not behind a loaded transparent image.
    if (mPlaceholderDrawable != null) {
      mPlaceholderDrawable.draw(canvas);
    }
    int alpha = (int) (255 * elapsedMs / mFadeDurationMs);
    mImageDrawable.setAlpha(alpha);
    mImageDrawable.draw(canvas);
    mImageDrawable.setAlpha(255);
    invalidate();
  }

  void updateDrawingBoundsIfNeeded() {
    if (!isDirty(LAYOUT_CHANGED)) {
      return;
    }
    // Some layout updates are not followed by onNodeReady. Keep requests deferred.
    updateDrawingBounds();
    dirtyFlags &= ~LAYOUT_CHANGED;
    invalidate();
  }

  private void updateDrawingBounds() {
    configureBounds(mImageDrawable);
    configureBounds(mPlaceholderDrawable);
    if (mBorderRadius != null && mBorderRadius.length > 0) {
      if (mInnerClipPathForBorderRadius == null) {
        mInnerClipPathForBorderRadius = new BackgroundDrawable.RoundRectPath();
      }
      mInnerClipPathForBorderRadius.updateValue(
          new Rect(
              mPaddingLeft, mPaddingTop, mViewWidth - mPaddingRight, mViewHeight - mPaddingBottom),
          mBorderRadius, mBorderWidthRect, 1.0f, false);
    }
  }

  private void configureBounds(Drawable drawable) {
    mDrawableBounds = new Rect(0, 0, mViewWidth, mViewHeight);
    mDrawableBounds.left = (int) (mDrawableBounds.left + mBorderLeftWidth + mPaddingLeft);
    mDrawableBounds.top = (int) (mDrawableBounds.top + mBorderTopWidth + mPaddingTop);
    mDrawableBounds.right = (int) (mDrawableBounds.right - mBorderRightWidth - mPaddingRight);
    mDrawableBounds.bottom = (int) (mDrawableBounds.bottom - mBorderBottomWidth - mPaddingBottom);
    if (drawable != null) {
      drawable.setBounds(mDrawableBounds);
    }
  }

  public int getImageWidth() {
    return mImageWidth;
  }

  public int getImageHeight() {
    return mImageHeight;
  }

  public void updateDrawableBounds(Rect bounds) {
    if (mImageDrawable != null && !bounds.equals(mImageDrawable.getBounds())) {
      mImageDrawable.setBounds(bounds);
    }
  }

  public void invalidate() {
    if (mUI != null) {
      mUI.invalidateMeaningfulPaintingArea();
    }

    if (mViewInfo != null) {
      mViewInfo.invalidateMeaningfulPaintingArea();
    }

    // TODO(songshourui.null): The invalidate method is only called asynchronously (on a non-main
    // thread) when generating ViewInfo asynchronously. Therefore, the code checks whether the
    // current thread is the main thread. If it is not the main thread, the invalidate execution is
    // skipped directly.
    if (!UIThreadUtils.isOnUiThread()) {
      return;
    }

    if (mUI != null) {
      mUI.invalidate();
    }

    if (mViewInfo != null) {
      mViewInfo.invalidate();
    }

    if (mRendererHost != null) {
      // A flattened renderer must invalidate its draw cache and draw parent,
      // not just the Android View returned by its host.
      mRendererHost.invalidateForRenderer();
    } else if (mView != null) {
      mView.invalidate();
    }
  }

  public void setEvents(Map<String, EventsListener> events) {
    if (events == null) {
      return;
    }
    mEnableStartPlayEvent = false;
    mEnableCurrentLoopEvent = false;
    mEnableAllLoopEvent = false;
    mEnableOnLoad = false;
    mEnableOnLoadStart = false;
    mEnableOnError = false;
    if (events.containsKey(EVENT_START_PLAY)) {
      mEnableStartPlayEvent = true;
    }
    if (events.containsKey(EVENT_CURRENT_LOOP_COMPLETE)) {
      mEnableCurrentLoopEvent = true;
    }
    if (events.containsKey(EVENT_ALL_LOOP_COMPLETE)) {
      mEnableAllLoopEvent = true;
    }
    if (events.containsKey(EVENT_LOAD_START)) {
      mEnableOnLoadStart = true;
    }
    if (events.containsKey(EVENT_LOAD)) {
      mEnableOnLoad = true;
    }
    if (events.containsKey(EVENT_ERROR)) {
      mEnableOnError = true;
    }
  }

  public void onLayoutUpdated(
      int width, int height, int paddingLeft, int paddingRight, int paddingTop, int paddingBottom) {
    if (width != mViewWidth || height != mViewHeight) {
      if (width > mViewWidth || height > mViewHeight) {
        dirtyFlags |= DOWN_SAMPLING_SCALE_CHANGED;
      }
      mViewWidth = width;
      mViewHeight = height;
      dirtyFlags |= LAYOUT_CHANGED;
    }
    if (mPaddingTop != paddingTop || mPaddingRight != paddingRight
        || mPaddingBottom != paddingBottom || mPaddingLeft != paddingLeft) {
      mPaddingTop = paddingTop;
      mPaddingRight = paddingRight;
      mPaddingLeft = paddingLeft;
      mPaddingBottom = paddingBottom;
      dirtyFlags |= LAYOUT_CHANGED;
    }
  }

  ScalingUtils.ScaleType getMode(String prop) {
    ScalingUtils.ScaleType alignment = ScalingUtils.getAlignmentScaleType(prop);
    if (alignment != null) {
      return alignment;
    }
    ScalingUtils.ScaleType mode;
    if ("aspectFit".equals(prop) || "widthFix".equals(prop) || "heightFix".equals(prop)) {
      mode = ScalingUtils.ScaleType.FIT_CENTER;
    } else if ("aspectFill".equals(prop)) {
      mode = ScalingUtils.ScaleType.CENTER_CROP;
    } else if ("center".equals(prop)) {
      mode = ScalingUtils.ScaleType.CENTER;
    } else {
      mode = ScalingUtils.ScaleType.FIT_XY;
    }
    return mode;
  }

  ScalingUtils.ScaleType getMode(int mode) {
    switch (mode) {
      case IMAGE_MODE_ASPECT_FIT:
        return ScalingUtils.ScaleType.FIT_CENTER;
      case IMAGE_MODE_ASPECT_FILL:
        return ScalingUtils.ScaleType.CENTER_CROP;
      case IMAGE_MODE_CENTER:
        return ScalingUtils.ScaleType.CENTER;
      case IMAGE_MODE_SCALE_TO_FILL:
      default:
        return ScalingUtils.ScaleType.FIT_XY;
    }
  }

  private boolean isDirty(long flag) {
    return (dirtyFlags & flag) != 0;
  }

  public void setImageConfig(String config) {
    if (config == null || config.equalsIgnoreCase("")) {
      mBitmapConfig = null;
      return;
    }
    if (config.equalsIgnoreCase("RGB_565")) {
      mBitmapConfig = Bitmap.Config.RGB_565;
    } else if (config.equalsIgnoreCase("ARGB_8888")) {
      mBitmapConfig = Bitmap.Config.ARGB_8888;
    }
  }

  @Override
  public void invalidateDrawable(@NonNull Drawable who) {
    UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
      @Override
      public void run() {
        invalidate();
      }
    });
  }

  @Override
  public void scheduleDrawable(@NonNull Drawable who, @NonNull Runnable what, long when) {
    UIThreadUtils.runOnUiThreadAtTime(what, who, when);
  }

  @Override
  public void unscheduleDrawable(@NonNull Drawable who, @NonNull Runnable what) {
    UIThreadUtils.removeCallbacks(what, who);
  }

  public void setBorderWidth(RectF borderRect) {
    mBorderWidthRect = borderRect;
    float borderTop = mBorderWidthRect.top;
    float borderBottom = mBorderWidthRect.bottom;
    float borderLeft = mBorderWidthRect.left;
    float borderRight = mBorderWidthRect.right;
    if (mBorderTopWidth != borderTop) {
      mBorderTopWidth = borderTop;
      dirtyFlags |= BORDER_CHANGED;
    }
    if (mBorderLeftWidth != borderLeft) {
      mBorderLeftWidth = borderLeft;
      dirtyFlags |= BORDER_CHANGED;
    }

    if (mBorderRightWidth != borderRight) {
      mBorderRightWidth = borderRight;
      dirtyFlags |= BORDER_CHANGED;
    }

    if (mBorderBottomWidth != borderBottom) {
      mBorderBottomWidth = borderBottom;
      dirtyFlags |= BORDER_CHANGED;
    }
  }

  public void justSizeIfNeeded() {
    if (mImageWidth == 0 || mImageHeight == 0 || !usesAutoSize()) {
      return;
    }
    if (mUI == null) {
      final int imageWidth = mImageWidth;
      final int imageHeight = mImageHeight;
      final int viewWidth = mViewWidth;
      final int viewHeight = mViewHeight;
      mContext.findShadowNodeAndRunTask(getEventSign(), (node) -> {
        if (node instanceof AutoSizeImage) {
          ((AutoSizeImage) node)
              .justSizeIfNeeded(true, imageWidth, imageHeight, viewWidth, viewHeight);
        }
      });
      return;
    }
    if (mAutoSizeShadowNode == null) {
      mAutoSizeShadowNode = mUI.getLynxContext().findShadowNodeBySign(mUI.getSign());
    }
    if (!(mAutoSizeShadowNode instanceof AutoSizeImage)) {
      mNeedRetryAutoSize = true;
      return;
    }
    ((AutoSizeImage) mAutoSizeShadowNode)
        .justSizeIfNeeded(
            usesAutoSize(), mImageWidth, mImageHeight, mUI.getWidth(), mUI.getHeight());
  }

  private void sendCustomEvent(String eventName) {
    int sign = getEventSign();
    if (mContext != null && sign >= 0) {
      LynxDetailEvent event = new LynxDetailEvent(sign, eventName);
      mContext.getEventEmitter().sendCustomEvent(event);
    }
  }

  protected void onImageLoadSuccess(int width, int height) {
    if (shouldEmitLoadEvent()) {
      sendLoadEvent(width, height);
    }
  }

  protected void onImageLoadError(LynxError error, int categorizedCode, int imageErrorCode) {
    handlerFailure(error, categorizedCode, imageErrorCode);
  }

  private void sendLoadEvent(int width, int height) {
    int sign = getEventSign();
    if (mContext != null && sign >= 0 && !mEnableReportInfo) {
      LynxDetailEvent event = new LynxDetailEvent(sign, EVENT_LOAD);
      event.addDetail("height", height);
      event.addDetail("width", width);
      sendImageResult(event);
    }
  }

  private void sendLoadWithReportInfo(JSONObject monitorInfo) {
    int sign = getEventSign();
    if (mContext != null && sign >= 0 && mEnableReportInfo && monitorInfo != null) {
      LynxDetailEvent event = new LynxDetailEvent(sign, EVENT_LOAD);
      Iterator<String> keys = monitorInfo.keys();
      while (keys.hasNext()) {
        String key = keys.next();
        Object value = null;
        try {
          value = monitorInfo.get(key);
        } catch (JSONException e) {
          LLog.e(TAG, e.getMessage());
        }
        event.addDetail(key, value);
      }
      event.addDetail("src", mSrc);
      event.addDetail("width", mImageWidth);
      event.addDetail("height", mImageHeight);
      event.addDetail("view_width", mViewWidth);
      event.addDetail("view_height", mViewHeight);
      event.addDetail("memoryCost", mBitmapMemorySizeBytes);
      event.addDetail("load_start", mStartTimeStamp);
      event.addDetail("load_finish", mFinishTimeStamp);
      event.addDetail("cost", mFinishTimeStamp - mStartTimeStamp);

      sendImageResult(event);
    }
  }

  private void handlerFailure(LynxError lynxError, int categorizedCode, int imageErrorCode) {
    int sign = getEventSign();
    if (mContext == null || sign < 0) {
      return;
    }

    if (mUI != null) {
      lynxError.addCustomInfo("node_index", Integer.toString(mUI.getNodeIndex()));
    }

    if (shouldEmitErrorEvent()) {
      LynxDetailEvent event = new LynxDetailEvent(sign, EVENT_ERROR);
      event.addDetail("errMsg", lynxError.getSummaryMessage() + ": " + lynxError.getRootCause());
      event.addDetail(ImageErrorCodeUtils.LYNX_IMAGE_CATEGORIZED_CODE_KEY, categorizedCode);
      event.addDetail(ImageErrorCodeUtils.LYNX_IMAGE_ERROR_CODE_KEY, imageErrorCode);
      sendImageResult(event);
    }

    if (mUI != null) {
      lynxError.addCustomInfo(
          LynxError.LYNX_ERROR_KEY_IMAGE_CATEGORIZED_CODE, String.valueOf(categorizedCode));
      mContext.reportResourceError(mSrc, "image", lynxError);
    }
  }

  private void reportImageSuccess(ImageInfo imageInfo, @Nullable Bitmap.Config bitmapConfig) {
    mFinishTimeStamp = System.currentTimeMillis();
    JSONObject info = getSizeInfo(imageInfo.isAnim(), bitmapConfig);
    int memoryCost = (int) mBitmapMemorySizeBytes;
    boolean hitMemoryCache = imageInfo.getOrigin() == IMAGE_ORIGIN_MEMORY_BITMAP;
    monitorReporter(
        mSrc, true, hitMemoryCache, mStartTimeStamp, mFinishTimeStamp, memoryCost, info);
    reportImageInfo(mSrc, true, hitMemoryCache, mStartTimeStamp, mFinishTimeStamp, 0, memoryCost);
    reportImageEvent(mSrc, 0, hitMemoryCache, imageInfo.getOrigin(), mStartTimeStamp,
        mFinishTimeStamp, isFlattenUI(), mImageWidth, mImageHeight);
  }

  private void reportImageFailure(int errorCode, @Nullable String errorMessage) {
    mFinishTimeStamp = System.currentTimeMillis();
    monitorReporter(mSrc, false, false, mStartTimeStamp, mFinishTimeStamp, 0, null);
    reportImageInfo(mSrc, false, false, mStartTimeStamp, mFinishTimeStamp, errorCode, 0);
    reportImageEvent(mSrc, errorCode, false, IMAGE_ORIGIN_UNKNOWN, mStartTimeStamp,
        mFinishTimeStamp, isFlattenUI(), 0, 0);
  }

  private void monitorReporter(String url, boolean isSuccess, boolean hitCache, long startTimeStamp,
      long finishTimeStamp, int memoryCost, JSONObject info) {
    if (mEnableImageEventReport) {
      ImageEventHelper.monitorReporter(
          mContext, url, isSuccess, hitCache, startTimeStamp, finishTimeStamp, memoryCost, info);
    }
  }

  private void reportImageInfo(String url, boolean isSuccess, boolean hitCache, long startTimeStamp,
      long finishTimeStamp, int errorCode, int memoryCost) {
    if (mEnableImageEventReport) {
      ImageEventHelper.reportImageInfo(mContext, url, isSuccess, hitCache, startTimeStamp,
          finishTimeStamp, memoryCost, errorCode);
    }
  }

  private void reportImageEvent(String url, int errorCode, boolean hitMemoryCache, int imageOrigin,
      long startTimeStamp, long finishTimeStamp, boolean isFlattenUI, int width, int height) {
    if (mEnableImageEventReport && url != null && url.startsWith(HTTP_PREFIX)) {
      ImageEventHelper.reportImageEvent(mContext, url, errorCode, hitMemoryCache, imageOrigin,
          startTimeStamp, finishTimeStamp, isFlattenUI, width, height, mCustomParams);
    }
  }

  private JSONObject getSizeInfo(boolean isAnim, @Nullable Bitmap.Config bitmapConfig) {
    try {
      JSONObject info = new JSONObject();
      info.put("viewWidth", mViewWidth);
      info.put("viewHeight", mViewHeight);
      info.put("width", mImageWidth);
      info.put("height", mImageHeight);
      info.put("config", bitmapConfig == null ? Bitmap.Config.ARGB_8888 : bitmapConfig);
      info.put("isFlattenAnim", isAnim && isFlattenUI() ? 1 : 0);
      return info;
    } catch (JSONException e) {
      LLog.e(TAG, "getSizeInfo error: " + e.getMessage());
    }
    return null;
  }

  private boolean isFlattenUI() {
    return mUI instanceof LynxFlattenUI;
  }

  public void setBorderRadius(float[] borderRadius, boolean radiusSizeChanged) {
    if (mBorderRadius == null || radiusSizeChanged) {
      dirtyFlags |= BORDER_RADIUS_CHANGED;
    }
    mBorderRadius = borderRadius;
  }

  public Drawable getSrcImageDrawable() {
    return mImageDrawable;
  }

  long getBitmapMemorySizeBytes() {
    if (mImageDrawable == null) {
      return 0;
    }
    return mBitmapMemorySizeBytes;
  }

  private long calculateBitmapMemorySizeBytes(
      int width, int height, @Nullable Bitmap.Config bitmapConfig) {
    if (width <= 0 || height <= 0) {
      return 0;
    }
    try {
      return ImageUtils.getSizeInByteForBitmap(
          width, height, bitmapConfig == null ? Bitmap.Config.ARGB_8888 : bitmapConfig);
    } catch (UnsupportedOperationException e) {
      LLog.w(TAG, "Unsupported bitmap config when reporting image memory usage: " + bitmapConfig);
      return 0;
    }
  }

  public Boolean getHasContent() {
    return mImageDrawable != null || mPlaceholderDrawable != null;
  }

  private void setSmoothAnimation(boolean enable) {
    mEnableSmoothAnimation = enable;
  }

  private void setProgressiveRendering(boolean enable) {
    mEnableProgressiveRendering = enable;
  }

  private void setImageCustomParams(ReadableMap map) {
    if (!mCustomParams.isEmpty()) {
      mCustomParams.clear();
    }
    if (map != null) {
      ReadableMapKeySetIterator iter = map.keySetIterator();
      while (iter.hasNextKey()) {
        String key = iter.nextKey();
        mCustomParams.put(key, map.getString(key, ""));
      }
    }
  }

  public void setRendererImageCustomParams(@Nullable Map<String, String> params) {
    if (params == null) {
      LynxImageConfig config = mContext.getLynxImageConfig();
      params = config != null && config.getImageCustomParam() != null
          ? new HashMap<>(config.getImageCustomParam())
          : new HashMap<>();
    }
    mCustomParams = params;
  }

  public void setEnableReportInfo(boolean enable) {
    mEnableReportInfo = enable;
  }

  private void setImageSRScale(float scale) {
    mImageSRScale = scale;
  }

  private void setCacheKeyPathOnly(boolean enable) {
    mCacheKeyPathOnly = enable;
  }

  void setRegionToDecode(ReadableMap region) {
    Rect rect = ImageUtils.parseRegionToDecode(region);
    if (!Objects.equals(rect, mRegionToDecode)) {
      mRegionToDecode = rect;
      dirtyFlags |= REGION_TO_DECODE_CHANGED;
    }
  }
}

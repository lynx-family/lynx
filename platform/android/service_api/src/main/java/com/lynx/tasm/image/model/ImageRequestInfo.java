// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.image.model;

import android.graphics.Bitmap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

public class ImageRequestInfo {
  private final String mUrl;

  private final List<String> mFallbackUrls;

  private final int mResizeWidth;

  private final int mResizeHeight;

  private final int mLoopCount;

  private final Bitmap.Config mConfig;

  private final boolean mEnableResourceHint;

  // TODO(chengjunnan) Perhaps better abstraction is needed here
  private final boolean mEnableGifLiteDecoder;
  private final Boolean mSkipContentLengthCheck;
  private final boolean mEnableLowMemoryDecode;

  private boolean mEnableDownSampling = true;

  private final Map<String, String> mCustomParam;

  private final @CacheChoice int mCacheChoice;

  private @DiskCacheChoice Integer mDiskCacheChoice = null;

  private final boolean mEnableAsyncRequest;

  private final List<BitmapPostProcessor> mProcessors;
  private Object mCallerContext;

  private boolean mAutoPlay;

  private boolean mUseLocalCache;

  private boolean mForceStaticImage = false;

  private boolean mEnableSmoothAnimation = false;

  private boolean mEnableProgressiveRendering = false;

  private boolean mEnableReportInfo = false;

  private boolean mCacheKeyPathOnly = false;

  private float mImageSRScale = 0;

  private final android.graphics.Rect mRegionToDecode;

  // Whether an image needs premultiplication: Libraries like Fresco default to premultiplying
  // decoded images, but a switch lets you disable this and handle it yourself when needed.
  // This should NOT be set to false for images to be directly drawn by the view system or through a
  // Canvas. The view system and Canvas assume all drawn images are pre-multiplied to simplify
  // draw-time blending, and will throw a RuntimeException when un-premultiplied are drawn. This is
  // likely only useful if you want to manipulate raw encoded image data, e.g. with RenderScript or
  // custom OpenGL.
  // Notice!!!: This config is only used in decodeImage method.
  private boolean mEnablePremultiplied = true;

  public ImageRequestInfo(ImageRequestInfoBuilder builder) {
    mUrl = builder.getUrl();
    mFallbackUrls = builder.getFallbackUrls();
    mResizeWidth = builder.getResizeWidth();
    mEnableAsyncRequest = builder.isEnableAsyncRequest();
    mDiskCacheChoice = builder.getDiskCacheChoice();
    mResizeHeight = builder.getResizeHeight();
    mLoopCount = builder.getLoopCount();
    mConfig = builder.getConfig();
    mEnableGifLiteDecoder = builder.enableGifLiteDecoder();
    mSkipContentLengthCheck = builder.getSkipContentLengthCheckOverride();
    mEnableLowMemoryDecode = builder.isEnableLowMemoryDecode();
    mCustomParam = builder.getCustomParam();
    mCacheChoice = builder.getCacheChoice();
    mProcessors = builder.getProcessors();
    mEnableResourceHint = builder.isEnableResourceHint();
    mEnableDownSampling = builder.isEnableDownSampling();
    mCallerContext = builder.getCallerContext();
    mAutoPlay = builder.isEnableAnimationAutoPlay();
    mUseLocalCache = builder.isUseLocalCache();
    mForceStaticImage = builder.isForceStaticImage();
    mEnablePremultiplied = builder.isEnablePremultiplied();
    mEnableSmoothAnimation = builder.isEnableSmoothAnimation();
    mEnableProgressiveRendering = builder.isEnableProgressiveRendering();
    mEnableReportInfo = builder.isEnableReportInfo();
    mCacheKeyPathOnly = builder.isCacheKeyPathOnly();
    mImageSRScale = builder.getmImageSRScale();
    mRegionToDecode = builder.getRegionToDecode();
  }

  public String getUrl() {
    return mUrl;
  }

  /** Returns fallback URLs in request order, or {@code null} when none were provided. */
  public List<String> getFallbackUrls() {
    return mFallbackUrls;
  }

  public int getResizeWidth() {
    return mResizeWidth;
  }

  public int getResizeHeight() {
    return mResizeHeight;
  }

  public int getLoopCount() {
    return mLoopCount;
  }

  public Bitmap.Config getConfig() {
    return mConfig;
  }

  public boolean isEnableLowMemoryDecode() {
    return mEnableLowMemoryDecode;
  }

  public boolean isSkipContentLengthCheck() {
    return Boolean.TRUE.equals(mSkipContentLengthCheck);
  }

  /** Whether this request explicitly overrides the image library's content length check. */
  public boolean hasSkipContentLengthCheck() {
    return mSkipContentLengthCheck != null;
  }

  public boolean isEnableGifLiteDecoder() {
    return mEnableGifLiteDecoder;
  }

  public boolean isEnablePremultiplied() {
    return mEnablePremultiplied;
  }

  public Map<String, String> getCustomParam() {
    return mCustomParam;
  }

  public @CacheChoice int getCacheChoice() {
    return mCacheChoice;
  }

  public List<BitmapPostProcessor> getProcessors() {
    return mProcessors;
  }

  public boolean isEnableResourceHint() {
    return mEnableResourceHint;
  }

  public boolean isEnableDownSampling() {
    return mEnableDownSampling;
  }

  public boolean isUseLocalCache() {
    return mUseLocalCache;
  }

  public boolean isForceStaticImage() {
    return mForceStaticImage;
  }

  public @DiskCacheChoice Integer getDiskCacheChoice() {
    return mDiskCacheChoice;
  }

  public boolean isEnableAsyncRequest() {
    return mEnableAsyncRequest;
  }

  public Object getCallerContext() {
    return mCallerContext;
  }

  public boolean isAutoPlay() {
    return mAutoPlay;
  }

  public boolean isEnableSmoothAnimation() {
    return mEnableSmoothAnimation;
  }

  public boolean isEnableProgressiveRendering() {
    return mEnableProgressiveRendering;
  }

  public boolean isEnableReportInfo() {
    return mEnableReportInfo;
  }

  public boolean isCacheKeyPathOnly() {
    return mCacheKeyPathOnly;
  }

  public float getImageSRScale() {
    return mImageSRScale;
  }

  public android.graphics.Rect getRegionToDecode() {
    return mRegionToDecode;
  }

  @Override
  public boolean equals(Object o) {
    if (this == o)
      return true;
    if (o == null || getClass() != o.getClass())
      return false;

    ImageRequestInfo that = (ImageRequestInfo) o;

    if (mResizeWidth != that.mResizeWidth)
      return false;
    if (mResizeHeight != that.mResizeHeight)
      return false;
    if (mEnableResourceHint != that.mEnableResourceHint)
      return false;
    if (mEnableGifLiteDecoder != that.mEnableGifLiteDecoder)
      return false;
    if (!Objects.equals(mSkipContentLengthCheck, that.mSkipContentLengthCheck))
      return false;
    if (mEnableDownSampling != that.mEnableDownSampling)
      return false;
    if (mEnableLowMemoryDecode != that.mEnableLowMemoryDecode)
      return false;
    if (mEnableAsyncRequest != that.mEnableAsyncRequest)
      return false;
    if (!Objects.equals(mUrl, that.mUrl))
      return false;
    if (!Objects.equals(mFallbackUrls, that.mFallbackUrls))
      return false;
    if (mConfig != that.mConfig)
      return false;
    if (!Objects.equals(mRegionToDecode, that.mRegionToDecode))
      return false;
    return Objects.equals(mProcessors, that.mProcessors);
  }

  @Override
  public int hashCode() {
    int result = mUrl != null ? mUrl.hashCode() : 0;
    result = 31 * result + (mFallbackUrls != null ? mFallbackUrls.hashCode() : 0);
    result = 31 * result + mResizeWidth;
    result = 31 * result + mResizeHeight;
    result = 31 * result + (mConfig != null ? mConfig.hashCode() : 0);
    result = 31 * result + (mEnableResourceHint ? 1 : 0);
    result = 31 * result + (mEnableGifLiteDecoder ? 1 : 0);
    result = 31 * result + Objects.hashCode(mSkipContentLengthCheck);
    result = 31 * result + (mEnableDownSampling ? 1 : 0);
    result = 31 * result + (mEnableAsyncRequest ? 1 : 0);
    result = 31 * result + (mEnableLowMemoryDecode ? 1 : 0);
    result = 31 * result + (mProcessors != null ? mProcessors.hashCode() : 0);
    result = 31 * result + (mRegionToDecode != null ? mRegionToDecode.hashCode() : 0);
    return result;
  }
}

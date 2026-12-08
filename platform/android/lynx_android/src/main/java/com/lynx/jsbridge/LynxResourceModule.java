// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.jsbridge;

import android.os.Build;
import android.util.Pair;
import androidx.annotation.Nullable;
import androidx.annotation.RequiresApi;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.ReadableArray;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.react.bridge.ReadableType;
import com.lynx.tasm.LynxError;
import com.lynx.tasm.LynxSubErrorCode;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.TraceEvent;
import com.lynx.tasm.base.trace.TraceEventDef;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.core.LynxThreadPool;
import com.lynx.tasm.fontface.FontFaceManager;
import com.lynx.tasm.image.ImageContent;
import com.lynx.tasm.image.model.ImageInfo;
import com.lynx.tasm.image.model.ImageLoadListener;
import com.lynx.tasm.image.model.ImageRequestInfo;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import com.lynx.tasm.service.ILynxImageService;
import com.lynx.tasm.service.ILynxResourceService;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.ref.WeakReference;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;
import org.json.JSONObject;

public class LynxResourceModule extends LynxContextModule {
  public static final String NAME = "LynxResourceModule";
  public static final String DATA_KEY = "data";
  public static final String URI_KEY = "uri";
  public static final String TYPE_KEY = "type";
  public static final String PARAMS_KEY = "params";
  public static final String CODE_KEY = "code";
  public static final String MSG_KEY = "msg";
  public static final String DETAIL_KEY = "details";

  public static final String IMAGE_TYPE = "image";
  public static final String VIDEO_TYPE = "video";
  public static final String AUDIO_TYPE = "audio";
  public static final String FONT_TYPE = "font";

  public static final long DEFAULT_MEDIA_SIZE = 500 * 1024;

  private static final String PARAM_ERROR_FIX_SUGGESTION =
      "Please check the parameters passed to Lynx resource prefetch module.";

  private static final String RESOURCE_SERVICE_ERROR_FIX_SUGGESTION =
      "If it is a parameter error, please check the parameters passed in. If the Resource service does not exist, it may be due to an error that occurred while creating the resource service through reflection. Please contact the client RD for help.";

  private static final String AWAIT_TIMEOUT_MSG =
      "The prefetch task did not complete within the specified timeout.";

  private interface PrefetchInternalCallback {
    void onComplete(int code, String msg);
  }

  private final AtomicBoolean mDestroyed = new AtomicBoolean();
  private ILynxImageService mImagePrefetchHelper;

  @RequiresApi(api = Build.VERSION_CODES.KITKAT)
  public LynxResourceModule(LynxContext context) {
    super(context);
    mImagePrefetchHelper = LynxServiceCenter.inst().getService(ILynxImageService.class);
    if (mImagePrefetchHelper == null) {
      reportError(LynxSubErrorCode.E_RESOURCE_MODULE_IMG_PREFETCH_HELPER_NOT_EXIST,
          "An exception occurred when try to get image prefetch helper.",
          "An error occurred while attempting to create a Java object "
              + "ImagePrefetchHelper through reflection. This may be due to a "
              + "change in the constructor interface of ImagePrefetchHelper, or "
              + "because ImagePrefetchHelper is located in a plugin that is not "
              + "ready. If you are unable to resolve this issue, you can seek "
              + "help from the client RD.",
          null, null);
    }
  }

  /**
   * Reads bytes through the page fetcher. Set options.sync to request a synchronous fetch.
   * The callback receives the resource bytes, or null on failure.
   */
  @LynxMethod
  void readBytes(@Nullable String uri, @Nullable ReadableMap options, @Nullable Callback callback) {
    if (callback == null || mDestroyed.get()) {
      return;
    }
    LynxGenericResourceFetcher fetcher = mLynxContext.getGenericResourceFetcher();
    if (fetcher == null || uri == null || uri.isEmpty()) {
      callback.invoke((Object) null);
      return;
    }
    LynxResourceRequest request = new LynxResourceRequest(
        uri, LynxResourceRequest.LynxResourceType.LynxResourceTypeGeneric, mLynxContext);
    boolean sync = options != null && options.getBoolean("sync", false);
    request.setAsyncMode(sync ? LynxResourceRequest.AsyncMode.EXACTLY_SYNC
                              : LynxResourceRequest.AsyncMode.EXACTLY_ASYNC);
    AtomicBoolean destroyed = mDestroyed;
    Runnable fetch = () -> {
      if (destroyed.get()) {
        return;
      }
      AtomicBoolean completed = new AtomicBoolean();
      LynxResourceCallback<byte[]> result = response -> {
        if (!completed.compareAndSet(false, true) || destroyed.get()) {
          return;
        }
        byte[] data =
            response != null && response.getState() == LynxResourceResponse.ResponseState.SUCCESS
            ? response.getData()
            : null;
        if (!destroyed.get()) {
          callback.invoke(data);
        }
      };
      try {
        fetcher.fetchResource(request, result);
      } catch (RuntimeException e) {
        result.onResponse(null);
      }
    };
    if (sync) {
      fetch.run();
    } else {
      LynxThreadPool.getBriefIOExecutor().execute(fetch);
    }
  }

  @Override
  public void destroy() {
    mDestroyed.set(true);
    super.destroy();
  }

  @LynxMethod
  void cancelResourcePrefetch(final ReadableMap data, final Callback callback) {
    TraceEvent.beginSection(TraceEventDef.CANCEL_RESOURCE_PREFETCH);

    JavaOnlyMap allResults = resourcePrefetch(data, true);

    TraceEvent.endSection(TraceEventDef.CANCEL_RESOURCE_PREFETCH);
    if (callback != null) {
      callback.invoke(allResults);
    }
  }

  @LynxMethod
  void requestResourcePrefetch(
      final ReadableMap data, final Callback callback, @Nullable final ReadableMap config) {
    TraceEvent.beginSection(TraceEventDef.REQUEST_RESOURCE_PREFETCH);

    boolean awaitComplete = false;
    long awaitTimeout = 60000;
    if (config != null) {
      awaitComplete = config.getBoolean("awaitComplete", awaitComplete);
      awaitTimeout = config.getLong("awaitTimeout", awaitTimeout);
    }

    JavaOnlyMap allResults = null;
    if (awaitComplete) {
      LLog.i(NAME, " start resourcePrefetchAwaitComplete with timeout: " + awaitTimeout);
      resourcePrefetchAwaitComplete(data, callback, awaitTimeout);
    } else {
      allResults = resourcePrefetch(data, false);
    }

    TraceEvent.endSection(TraceEventDef.REQUEST_RESOURCE_PREFETCH);
    if (allResults != null && callback != null) {
      callback.invoke(allResults);
    }
  }

  @LynxMethod
  public void requestResourcePrefetchImage(final ReadableMap data, final Callback callback) {
    String uri = data.getString(URI_KEY, null);
    ReadableMap params = data.getMap(PARAMS_KEY, null);
    int code = 0;
    String msg = "";
    if (uri == null) {
      code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
      msg = "Parameters error in Lynx resource prefetch module! 'uri' is null.";
      reportError(code, msg, PARAM_ERROR_FIX_SUGGESTION, null, null);
      if (callback != null) {
        callback.invoke(createResult(code, msg));
      }
      return;
    }
    if (mImagePrefetchHelper == null) {
      code = LynxSubErrorCode.E_RESOURCE_MODULE_IMG_PREFETCH_HELPER_NOT_EXIST;
      msg = "Image prefetch helper do not exist!";
      reportError(code, msg, RESOURCE_SERVICE_ERROR_FIX_SUGGESTION, null, null);
      if (callback != null) {
        callback.invoke(createResult(code, msg));
      }
      return;
    }
    mImagePrefetchHelper.prefetchImage(uri, mLynxContext.getFrescoCallerContext(),
        (Map<String, Object>) params, new ImageLoadListener() {
          private void invokeCallback(int code, String msg) {
            if (callback != null) {
              callback.invoke(createResult(code, msg));
            }
          }

          @Override
          public void onRequestSubmit(ImageRequestInfo imageRequestInfo) {
            // Do nothing
          }

          // imageContent, requestInfo, and imageInfo are null and cannot be used.
          @Override
          public void onSuccess(@Nullable ImageContent imageContent, ImageRequestInfo requestInfo,
              ImageInfo imageInfo) {
            invokeCallback(0, "");
          }

          @Override
          public void onFailure(int errorCode, Throwable throwable) {
            invokeCallback(errorCode, "prefetch image failed");
          }

          @Override
          public void onImageMonitorInfo(JSONObject monitorInfo) {
            // Do nothing
          }
        });
  }

  private JavaOnlyMap resourcePrefetch(final ReadableMap data, final boolean isCancel) {
    JavaOnlyMap allResults = createResult(LynxSubErrorCode.E_SUCCESS, "");
    ReadableArray resArray = data.getArray(DATA_KEY, null);
    if (resArray == null) {
      int globalCode = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
      String globalMsg =
          "Parameters error in Lynx resource prefetch module! Value of 'data' should be an array.";
      reportError(
          globalCode, globalMsg, PARAM_ERROR_FIX_SUGGESTION, null, isCancel ? "cancel" : "request");
      allResults.putInt(CODE_KEY, globalCode);
      allResults.putString(MSG_KEY, globalMsg);
    } else {
      JavaOnlyArray resultArray = new JavaOnlyArray();
      for (int i = 0; i < resArray.size(); ++i) {
        Integer code = LynxSubErrorCode.E_SUCCESS;
        String msg = "";
        JavaOnlyMap result = createResult(code, msg);
        String uri = "";
        if (resArray.getType(i) != ReadableType.Map) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
          msg =
              "Parameters error in Lynx resource prefetch module! The prefetch data should be a map.";
        } else {
          ReadableMap resData = resArray.getMap(i);
          uri = resData.getString(URI_KEY, null);
          String type = resData.getString(TYPE_KEY, null);
          ReadableMap params = resData.getMap(PARAMS_KEY, null);
          if (uri == null || type == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
            msg = "Parameters error in Lynx resource prefetch module! 'uri' or 'type' is null.";
          } else {
            Pair<Integer, String> resultPair = isCancel
                ? cancelResourcePrefetchInternal(uri, type, params)
                : requestResourcePrefetchInternal(uri, type, params);
            code = resultPair.first;
            msg = resultPair.second;
            result.putString(URI_KEY, uri);
            result.putString(TYPE_KEY, type);
          }
        }
        if (code != LynxSubErrorCode.E_SUCCESS) {
          reportError(code, msg, RESOURCE_SERVICE_ERROR_FIX_SUGGESTION, uri,
              isCancel ? "cancel" : "request");
        }
        result.putInt(CODE_KEY, code);
        result.putString(MSG_KEY, msg);
        resultArray.pushMap(result);
      }
      allResults.putArray(DETAIL_KEY, resultArray);
    }
    return allResults;
  }

  private void resourcePrefetchAwaitComplete(
      final ReadableMap data, final Callback callback, long awaitTimeout) {
    final JavaOnlyMap allResults = createResult(LynxSubErrorCode.E_SUCCESS, "");
    final ReadableArray resArray = data.getArray(DATA_KEY, null);
    if (resArray == null) {
      int globalCode = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
      String globalMsg =
          "Parameters error in Lynx resource prefetch module! Value of 'data' should be an array.";
      reportError(globalCode, globalMsg, PARAM_ERROR_FIX_SUGGESTION, null, "request");
      allResults.putInt(CODE_KEY, globalCode);
      allResults.putString(MSG_KEY, globalMsg);
      if (callback != null) {
        callback.invoke(allResults);
      }
      return;
    }

    final int totalCount = resArray.size();
    if (totalCount == 0) {
      if (callback != null) {
        callback.invoke(allResults);
      }
      return;
    }
    final int[] completedCount = {0};
    final boolean[] isCallbackInvoked = {false};
    final JavaOnlyArray resultArray = new JavaOnlyArray();
    allResults.putArray(DETAIL_KEY, resultArray);

    final WeakReference<LynxResourceModule> weakModule = new WeakReference<>(this);

    UIThreadUtils.runOnUiThread(new Runnable() {
      @Override
      public void run() {
        LynxResourceModule module = weakModule.get();
        if (module == null || module.mLynxContext == null) {
          return;
        }
        module.mLynxContext.runOnJSThread(new Runnable() {
          @Override
          public void run() {
            if (!isCallbackInvoked[0]) {
              isCallbackInvoked[0] = true;
              allResults.putInt(CODE_KEY, LynxSubErrorCode.E_RESOURCE_MODULE_AWAIT_TIMEOUT);
              allResults.putString(MSG_KEY, AWAIT_TIMEOUT_MSG);
              LynxResourceModule module = weakModule.get();
              if (module != null) {
                module.reportError(LynxSubErrorCode.E_RESOURCE_MODULE_AWAIT_TIMEOUT,
                    AWAIT_TIMEOUT_MSG, RESOURCE_SERVICE_ERROR_FIX_SUGGESTION, null, "request");
              }
              if (callback != null) {
                LLog.i(NAME, " timeout invoke, count: " + completedCount[0]);
                callback.invoke(allResults);
              }
            }
          }
        });
      }
    }, awaitTimeout);

    for (int i = 0; i < totalCount; ++i) {
      final String uri;
      final String type;
      final ReadableMap params;
      final Integer initialCode;
      final String initialMsg;

      if (resArray.getType(i) != ReadableType.Map) {
        initialCode = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
        initialMsg =
            "Parameters error in Lynx resource prefetch module! The prefetch data should be a map.";
        uri = "";
        type = "";
        params = null;
      } else {
        ReadableMap resData = resArray.getMap(i);
        uri = resData.getString(URI_KEY, "");
        type = resData.getString(TYPE_KEY, "");
        params = resData.getMap(PARAMS_KEY, null);
        if (uri == null || type == null || uri.isEmpty() || type.isEmpty()) {
          initialCode = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
          initialMsg =
              "Parameters error in Lynx resource prefetch module! 'uri' or 'type' is null.";
        } else {
          initialCode = LynxSubErrorCode.E_SUCCESS;
          initialMsg = "";
        }
      }

      PrefetchInternalCallback internalCallback = new PrefetchInternalCallback() {
        @Override
        public void onComplete(final int code, final String msg) {
          LynxResourceModule module = weakModule.get();
          if (module == null || module.mLynxContext == null) {
            return;
          }
          if (code != LynxSubErrorCode.E_SUCCESS) {
            module.reportError(code, msg, RESOURCE_SERVICE_ERROR_FIX_SUGGESTION, uri, "request");
          }

          module.mLynxContext.runOnJSThread(new Runnable() {
            @Override
            public void run() {
              if (isCallbackInvoked[0]) {
                return;
              }
              JavaOnlyMap result = createResult(code, msg);
              result.putString(URI_KEY, uri);
              result.putString(TYPE_KEY, type);

              resultArray.pushMap(result);
              completedCount[0]++;
              LLog.i(NAME, "onComplete:" + uri + " msg:" + msg + " count:" + completedCount[0]);
              if (completedCount[0] == totalCount && callback != null) {
                isCallbackInvoked[0] = true;
                callback.invoke(allResults);
              }
            }
          });
        }
      };

      if (initialCode != LynxSubErrorCode.E_SUCCESS) {
        internalCallback.onComplete(initialCode, initialMsg);
      } else {
        requestResourcePrefetchInternalAwaitComplete(uri, type, params, internalCallback);
      }
    }
  }

  private Pair<Integer, String> requestResourcePrefetchInternal(
      String uri, String type, @Nullable ReadableMap params) {
    Integer code = LynxSubErrorCode.E_SUCCESS;
    String msg = "";
    switch (type) {
      case IMAGE_TYPE: {
        if (mImagePrefetchHelper == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_IMG_PREFETCH_HELPER_NOT_EXIST;
          msg = "Image prefetch helper do not exist!";
          break;
        }
        mImagePrefetchHelper.prefetchImage(
            uri, mLynxContext.getFrescoCallerContext(), (Map<String, Object>) params);
        break;
      }
      case FONT_TYPE: {
        FontFaceManager.getInstance().prefetchFont(mLynxContext, uri, params, null);
        break;
      }
      case AUDIO_TYPE:
      case VIDEO_TYPE: {
        if (params == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
          msg = "missing preloadKey!";
        } else {
          String preloadKey = params.getString("preloadKey", null);
          String videoID = params.getString("videoID", null);
          long size = params.getLong("size", DEFAULT_MEDIA_SIZE);
          ILynxResourceService service =
              LynxServiceCenter.inst().getService(ILynxResourceService.class);
          if (service == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_RESOURCE_SERVICE_NOT_EXIST;
            msg = "Resource service do not exist!";
          } else if (preloadKey == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
            msg = "missing preloadKey!";
          } else {
            service.preloadMedia(uri, preloadKey, videoID, size, null);
          }
        }
        break;
      }
      default: {
        code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
        msg = "Parameters error! Unknown type :" + type;
        break;
      }
    }
    LLog.i("LynxResourceModule", "requestResourcePrefetch uri: " + uri + " type: " + type);
    return new Pair<>(code, msg);
  }

  private void requestResourcePrefetchInternalAwaitComplete(final String uri, final String type,
      @Nullable final ReadableMap params, final PrefetchInternalCallback callback) {
    Integer code = LynxSubErrorCode.E_SUCCESS;
    String msg = "";
    boolean isAsync = false;
    switch (type) {
      case IMAGE_TYPE: {
        if (mImagePrefetchHelper == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_IMG_PREFETCH_HELPER_NOT_EXIST;
          msg = "Image prefetch helper do not exist!";
          break;
        }
        isAsync = true;
        mImagePrefetchHelper.prefetchImage(uri, mLynxContext.getFrescoCallerContext(),
            (Map<String, Object>) params, new ImageLoadListener() {
              @Override
              public void onRequestSubmit(ImageRequestInfo imageRequestInfo) {}

              @Override
              public void onSuccess(@Nullable ImageContent imageContent,
                  ImageRequestInfo requestInfo, ImageInfo imageInfo) {
                callback.onComplete(LynxSubErrorCode.E_SUCCESS, "");
              }

              @Override
              public void onFailure(int errorCode, Throwable throwable) {
                callback.onComplete(errorCode, "prefetch image failed");
              }

              @Override
              public void onImageMonitorInfo(JSONObject monitorInfo) {
                // Do nothing
              }
            });
        break;
      }
      case FONT_TYPE: {
        isAsync = true;
        FontFaceManager.getInstance().prefetchFont(
            mLynxContext, uri, params, new FontFaceManager.FontFacePrefetchListener() {
              @Override
              public void onComplete(int code, String msg) {
                callback.onComplete(code, msg);
              }
            });
        break;
      }
      case AUDIO_TYPE:
      case VIDEO_TYPE: {
        if (params == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
          msg = "missing preloadKey!";
        } else {
          String preloadKey = params.getString("preloadKey", null);
          String videoID = params.getString("videoID", null);
          long size = params.getLong("size", DEFAULT_MEDIA_SIZE);
          ILynxResourceService service =
              LynxServiceCenter.inst().getService(ILynxResourceService.class);
          if (service == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_RESOURCE_SERVICE_NOT_EXIST;
            msg = "Resource service do not exist!";
          } else if (preloadKey == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
            msg = "missing preloadKey!";
          } else {
            isAsync = true;
            service.preloadMedia(
                uri, preloadKey, videoID, size, new ILynxResourceService.PreloadMediaCallback() {
                  @Override
                  public void onComplete(int code, String msg) {
                    callback.onComplete(code, msg);
                  }
                });
          }
        }
        break;
      }
      default: {
        code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
        msg = "Parameters error! Unknown type :" + type;
        break;
      }
    }
    if (!isAsync) {
      callback.onComplete(code, msg);
    }
    LLog.i("LynxResourceModule",
        "requestResourcePrefetchInternalAwaitComplete uri: " + uri + " type: " + type);
  }

  private Pair<Integer, String> cancelResourcePrefetchInternal(
      String uri, String type, @Nullable ReadableMap params) {
    Integer code = LynxSubErrorCode.E_SUCCESS;
    String msg = "";
    switch (type) {
      case IMAGE_TYPE: {
        if (mImagePrefetchHelper == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_IMG_PREFETCH_HELPER_NOT_EXIST;
          msg = "Image prefetch helper do not exist!";
          break;
        }
        // TODO:@wujintian cancel prefetch image
        break;
      }
      case AUDIO_TYPE:
      case VIDEO_TYPE: {
        if (params == null) {
          code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
          msg = "missing preloadKey!";
        } else {
          String preloadKey = params.getString("preloadKey", null);
          String videoID = params.getString("videoID", null);
          ILynxResourceService service =
              LynxServiceCenter.inst().getService(ILynxResourceService.class);
          if (service == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_RESOURCE_SERVICE_NOT_EXIST;
            msg = "Resource service do not exist!";
          } else if (preloadKey == null) {
            code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
            msg = "missing preloadKey!";
          } else {
            service.cancelPreloadMedia(preloadKey, videoID);
          }
        }
        break;
      }
      default: {
        code = LynxSubErrorCode.E_RESOURCE_MODULE_PARAMS_ERROR;
        msg = "Parameters error! Unknown type :" + type;
        break;
      }
    }
    LLog.i("LynxResourceModule", "requestResourcePrefetch uri: " + uri + " type: " + type);
    return new Pair<>(code, msg);
  }

  private void reportError(int code, String msg, String fixSuggestion, @Nullable String uri,
      @Nullable String actionType) {
    LynxError error = new LynxError(code, msg, fixSuggestion, LynxError.LEVEL_ERROR);
    if (uri != null) {
      error.addCustomInfo("resourceUri", uri);
    }
    if (actionType != null) {
      error.addCustomInfo("actionType", actionType);
    }
    mLynxContext.handleLynxError(error);
  }

  /** Creates a simple result map with code/msg preset. */
  private JavaOnlyMap createResult(int code, String msg) {
    JavaOnlyMap result = new JavaOnlyMap();
    result.putInt(CODE_KEY, code);
    result.putString(MSG_KEY, msg);
    return result;
  }
}

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtool;

import android.text.TextUtils;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.EditText;
import android.widget.Toast;
import androidx.annotation.Keep;
import com.lynx.devtool.helper.EmulateTouchHelper;
import com.lynx.devtool.helper.LepusDebugInfoHelper;
import com.lynx.devtool.helper.PointerEventDispatcher;
import com.lynx.devtool.helper.ScreenCapturer;
import com.lynx.devtool.helper.ScreenCastHelper;
import com.lynx.devtool.helper.UITreeHelper;
import com.lynx.devtoolwrapper.IDevToolDelegate;
import com.lynx.devtoolwrapper.ScreenshotMode;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.recorder.LynxDebugInfoRecorder;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.base.PageReloadHelper;
import com.lynx.tasm.behavior.LynxUIMethodConstants;
import com.lynx.tasm.behavior.LynxUIOwner;
import java.lang.ref.WeakReference;

public class DevToolPlatformAndroidDelegate {
  private static final String TAG = "DevToolPlatformAndroidDelegate";
  static final String NO_DEBUG_INFO_FOUND_BY_URL = "NO_DEBUG_INFO_FOUND_BY_URL";
  private long mFacadePtr;

  // UITree
  private UITreeHelper mUITreeHelper;

  // EmulateTouch
  private EmulateTouchHelper mTouchHelper;

  // Synthetic pointer event injection
  private PointerEventDispatcher mInputEventDispatcher;

  // PageReload
  private PageReloadHelper mReloadHelper;

  private IDevToolDelegate mDevToolDelegate = null;

  // LynxView
  private WeakReference<LynxView> mLynxView;

  // ConsoleDelegateManager
  private ConsoleDelegateManager mConsoleDelegateManager;

  // ScreenCast
  private ScreenCastHelper mCastHelper;

  private LepusDebugInfoHelper mLepusDebugInfoHelper;

  // DebugInfo
  private LynxDebugInfoRecorder mDebugInfoRecorder;

  @Keep
  public DevToolPlatformAndroidDelegate(LynxView lynxView) {
    mUITreeHelper = new UITreeHelper();
    mConsoleDelegateManager = new ConsoleDelegateManager();
    mLynxView = new WeakReference<>(lynxView);
    mLepusDebugInfoHelper = new LepusDebugInfoHelper();

    mCastHelper = new ScreenCastHelper(this, lynxView);

    mFacadePtr = nativeCreateDevToolPlatformFacade();

    mTouchHelper = new EmulateTouchHelper(mLynxView);

    mInputEventDispatcher = new PointerEventDispatcher(lynxView);

    mReloadHelper = null;

    mDebugInfoRecorder = null;
  }

  public void attachLynxUIOwner(LynxUIOwner uiOwner) {
    if (mUITreeHelper != null) {
      mUITreeHelper.attachLynxUIOwner(uiOwner);
    }
  }

  public void setReloadHelper(PageReloadHelper reloadHelper) {
    mReloadHelper = reloadHelper;
  }

  public void setDebugInfoInterceptor(LynxDebugInfoRecorder debugInfoRecorder) {
    mDebugInfoRecorder = debugInfoRecorder;
  }

  @CalledByNative
  public String getDebugInfoByUrl(String url) {
    if (mDebugInfoRecorder != null) {
      String debugInfo = mDebugInfoRecorder.getDebugInfo(url);
      if (debugInfo != null) {
        return debugInfo;
      }
    }
    return NO_DEBUG_INFO_FOUND_BY_URL;
  }

  public long getNativePtr() {
    return mFacadePtr;
  }

  public void setDevToolDelegate(IDevToolDelegate devToolDelegate) {
    mDevToolDelegate = devToolDelegate;
  }

  public void setLynxInspectorConsoleDelegate(Object delegate) {
    if (mConsoleDelegateManager != null && mFacadePtr != 0) {
      mConsoleDelegateManager.setLynxInspectorConsoleDelegate(delegate, this, mFacadePtr);
    }
  }

  public void getConsoleObject(String objectId, boolean needStringify, Callback callback) {
    if (mConsoleDelegateManager != null && mFacadePtr != 0) {
      mConsoleDelegateManager.getConsoleObject(objectId, needStringify, callback, this, mFacadePtr);
    }
  }

  @CalledByNative
  public void scrollIntoViewFromUI(int nodeId) {
    if (mDevToolDelegate != null) {
      mDevToolDelegate.scrollIntoViewFromUI(nodeId);
    }
  }

  @CalledByNative
  public int findNodeIdForLocationFromUI(float x, float y, String mode) {
    if (mDevToolDelegate != null) {
      return mDevToolDelegate.getNodeForLocation(x, y, mode);
    }
    return 0;
  }

  @CalledByNative
  public void onConsoleMessage(String msg) {
    if (mConsoleDelegateManager != null) {
      mConsoleDelegateManager.onConsoleMessage(msg);
    }
  }

  @CalledByNative
  public void onConsoleObject(String detail, int callbackId) {
    if (mConsoleDelegateManager != null) {
      mConsoleDelegateManager.onConsoleObject(detail, callbackId);
    }
  }

  @CalledByNative
  public void startCasting(int quality, int max_width, int max_height, String screenshot_mode,
      String format, boolean enableBetterScreencast, boolean enableJpegDelta) {
    if (mCastHelper != null) {
      mCastHelper.startCasting(quality, max_width, max_height, screenshot_mode, format,
          mDevToolDelegate, enableBetterScreencast, enableJpegDelta);
    }
  }

  @CalledByNative
  public long getTemplateDataPtr() {
    if (mReloadHelper != null) {
      return mReloadHelper.getTemplateDataPtr();
    }
    return 0;
  }

  @CalledByNative
  public String getTemplateJsInfo(int offset, int size) {
    if (mReloadHelper != null) {
      return mReloadHelper.getTemplateJsInfo(offset, size);
    }
    return "";
  }

  public void dispatchScreencastVisibilityChanged(boolean status) {
    if (mFacadePtr != 0) {
      nativeDispatchScreencastVisibilityChanged(mFacadePtr, status);
    }
  }

  @CalledByNative
  public void onAckReceived() {
    if (mCastHelper != null) {
      mCastHelper.onAckReceived();
    }
  }

  @CalledByNative
  public void onScreencastFrameAck(int frameId, boolean frameApplied) {
    if (mCastHelper != null) {
      mCastHelper.onScreencastFrameAck(frameId, frameApplied);
    }
  }

  @CalledByNative
  public void sendCardPreview() {
    if (mCastHelper != null) {
      mCastHelper.sendCardPreview(mDevToolDelegate);
    }
  }

  @CalledByNative
  public String getLynxUITree() {
    // Clay uses the renderer delegate; non-Clay renderers use mUITreeHelper below.
    if (mDevToolDelegate != null && mDevToolDelegate.isClayRenderer()) {
      return mDevToolDelegate.getLynxUITree();
    }
    if (mUITreeHelper != null) {
      return mUITreeHelper.getLynxUITree();
    }
    return "";
  }

  @CalledByNative
  public String getUINodeInfo(int id) {
    if (mDevToolDelegate != null && mDevToolDelegate.isClayRenderer()) {
      return mDevToolDelegate.getUINodeInfo(id);
    }
    if (mUITreeHelper != null) {
      return mUITreeHelper.getUINodeInfo(id);
    }
    return "";
  }

  @CalledByNative
  public int setUIStyle(int id, String name, String content) {
    if (mDevToolDelegate != null && mDevToolDelegate.isClayRenderer()) {
      return mDevToolDelegate.setUIStyle(id, name, content);
    }
    if (mUITreeHelper != null) {
      return mUITreeHelper.setUIStyle(id, name, content);
    }
    return -1;
  }

  public void sendCardPreviewData(String data) {
    if (mFacadePtr != 0) {
      nativeSendLynxScreenshotCapturedEvent(mFacadePtr, data);
    }
  }

  public void sendScreenCast(String bitmap, ScreenCapturer.ScreenMetadata metadata,
      float pageScaleFactor, float timeCost) {
    if (bitmap == null || metadata == null) {
      return;
    }
    if (mFacadePtr != 0) {
      nativeSendPageScreencastFrameEvent(mFacadePtr, bitmap, metadata.mOffsetTop, pageScaleFactor,
          metadata.mDeviceWidth, metadata.mDeviceHeight, metadata.mScrollOffsetX,
          metadata.mScrollOffsetY, metadata.mTimestamp);
    }
  }

  public void sendConsoleEvent(String text, int level, long timestamp) {
    if (mFacadePtr != 0) {
      nativeSendConsoleEvent(mFacadePtr, text, level, timestamp);
    }
  }

  public void sendOptimizedScreenCast(
      String data, float deviceWidth, float deviceHeight, double timestamp, int[] frame) {
    if (mFacadePtr != 0) {
      nativeSendOptimizedScreencastFrameEvent(
          mFacadePtr, data, deviceWidth, deviceHeight, timestamp, frame);
    }
  }

  public void sendLayerTreeDidChangeEvent() {
    if (mFacadePtr != 0) {
      nativeSendLayerTreeDidChangeEvent(mFacadePtr);
    }
  }

  @CalledByNative
  public void stopCasting() {
    if (mCastHelper != null) {
      mCastHelper.stopCasting();
    }
  }

  public void continueCasting() {
    if (mCastHelper != null) {
      mCastHelper.continueCasting();
    }
  }

  public void pauseCasting() {
    if (mCastHelper != null) {
      mCastHelper.pauseCasting();
    }
  }

  @CalledByNative
  void pageReload(boolean ignoreCache, String templateBin, boolean fromTemplateFragments,
      int templateSize, String reloadUrl) {
    if (mReloadHelper != null) {
      LynxView lynxView = mLynxView.get();
      if (lynxView != null) {
        Toast.makeText(lynxView.getContext(), "Start to download & reload...", Toast.LENGTH_SHORT)
            .show();
      }
      mReloadHelper.reload(
          ignoreCache, templateBin, fromTemplateFragments, templateSize, reloadUrl);
    }
  }

  @CalledByNative
  void navigate(String url) {
    if (mReloadHelper != null) {
      mReloadHelper.navigate(url);
    }
  }

  public void sendCDPEvent(String message) {
    if (mFacadePtr != 0) {
      nativeSendCDPEvent(mFacadePtr, message);
    }
  }

  public String getTemplateUrl() {
    if (mReloadHelper != null) {
      return mReloadHelper.getURL();
    }
    LLog.w(TAG, "mReloadHelper == null");
    return "";
  }

  public void attach(LynxView lynxView) {
    mLynxView = new WeakReference<>(lynxView);
    if (mCastHelper != null) {
      mCastHelper.attach(lynxView);
    }
    if (mTouchHelper != null) {
      mTouchHelper.attach(lynxView);
    }
    if (mInputEventDispatcher != null) {
      mInputEventDispatcher.attach(lynxView);
    }
  }

  public String getLepusDebugInfoUrl(String fileName) {
    if (mFacadePtr != 0) {
      return nativeGetLepusDebugInfoUrl(mFacadePtr, fileName);
    }
    return "";
  }

  @CalledByNative
  public String getLepusDebugInfo(String url) {
    if (mLepusDebugInfoHelper != null) {
      return mLepusDebugInfoHelper.getDebugInfo(url);
    }
    return "";
  }

  public void destroy() {
    stopCasting();
    if (mInputEventDispatcher != null) {
      mInputEventDispatcher.detach();
      mInputEventDispatcher = null;
    }
    if (mFacadePtr != 0) {
      nativeDestroyDevToolPlatformFacade(mFacadePtr);
    }
    mFacadePtr = 0;
  }

  @CalledByNative
  public boolean emulateTouch(final String type, final int x, final int y, final float deltaX,
      final float deltaY, final String button) {
    if (mTouchHelper == null || mDevToolDelegate == null) {
      LLog.w(TAG, "Touch emulation ignored because the helper or delegate is unavailable.");
      return false;
    }
    LynxView lynxView = mLynxView.get();
    if (lynxView == null) {
      LLog.w(TAG, "Touch emulation ignored because the LynxView is unavailable.");
      return false;
    }
    float scale = lynxView.getLynxContext().getResources().getDisplayMetrics().density;
    mTouchHelper.emulateTouchInCaptureMode(type, (int) (x * scale + 0.5f), (int) (y * scale + 0.5f),
        deltaX * scale + 0.5f, deltaY * scale + 0.5f, button,
        mCastHelper.getCaptureMode(mDevToolDelegate));
    return true;
  }

  @CalledByNative
  private double[] convertLegacyTouchPoint(double x, double y) {
    PointerEventDispatcher dispatcher = mInputEventDispatcher;
    IDevToolDelegate delegate = mDevToolDelegate;
    LynxView lynxView = mLynxView.get();
    if (dispatcher == null || mCastHelper == null || delegate == null || lynxView == null
        || lynxView.getLynxContext() == null) {
      return null;
    }
    float density = lynxView.getLynxContext().getResources().getDisplayMetrics().density;
    boolean fullscreen =
        ScreenshotMode.SCREEN_SHOT_MODE_FULL_SCREEN.equals(mCastHelper.getCaptureMode(delegate));
    return dispatcher.convertLegacyTouchPoint(x, y, density, fullscreen);
  }

  @CalledByNative
  public boolean injectPointerEvent(final int type, final int[] pointerIds, final float[] xs,
      final float[] ys, final int actionPointerId, final float deltaX, final float deltaY,
      final int modifiers, final long timestampUs) {
    // Cache to a local so a concurrent destroy() cannot null the field between check and use.
    final PointerEventDispatcher dispatcher = mInputEventDispatcher;
    return dispatcher != null
        && dispatcher.injectPointerEvent(
            type, pointerIds, xs, ys, actionPointerId, modifiers, timestampUs);
  }

  @CalledByNative
  public void focus(final int nodeId) {
    LynxView lynxView = mLynxView.get();
    if (lynxView == null || lynxView.getLynxContext() == null) {
      return;
    }
    LynxUIOwner uiOwner = lynxView.getLynxContext().getLynxUIOwner();
    if (uiOwner == null) {
      return;
    }
    uiOwner.invokeUIMethodForSelectorQuery(nodeId, "focus", new JavaOnlyMap(), new Callback() {
      @Override
      public void invoke(Object... args) {
        if (args == null || args.length == 0 || !(args[0] instanceof Integer)
            || ((Integer) args[0]) == LynxUIMethodConstants.SUCCESS) {
          return;
        }
        Object detail = args.length > 1 ? args[1] : "";
        LLog.w(TAG,
            "DOM.focus failed for nodeId " + nodeId + ", code: " + args[0] + ", data: " + detail);
      }
    });
  }

  @CalledByNative
  public void insertText(final String text) {
    if (text == null) {
      return;
    }
    LynxView lynxView = mLynxView.get();
    if (lynxView == null) {
      return;
    }
    View focusedView = lynxView.findFocus();
    if (focusedView == null && lynxView.getRootView() != null) {
      focusedView = lynxView.getRootView().findFocus();
    }
    if (!(focusedView instanceof EditText)) {
      LLog.w(TAG, "Input.insertText ignored because no EditText is focused.");
      return;
    }

    EditText editText = (EditText) focusedView;
    InputConnection inputConnection = editText.onCreateInputConnection(new EditorInfo());
    if (inputConnection != null && inputConnection.commitText(text, 1)) {
      return;
    }

    int selectionStart = editText.getSelectionStart();
    int selectionEnd = editText.getSelectionEnd();
    if (selectionStart < 0 || selectionEnd < 0) {
      editText.getText().append(text);
      return;
    }
    int textLength = editText.getText().length();
    int start = Math.min(textLength, Math.max(0, Math.min(selectionStart, selectionEnd)));
    int end = Math.min(textLength, Math.max(0, Math.max(selectionStart, selectionEnd)));
    editText.getText().replace(start, end, text);
  }

  @CalledByNative
  public float[] getTransformValue(int sign, float[] padBorderMarginLayout) {
    if (mDevToolDelegate != null) {
      return mDevToolDelegate.getTransformValue(sign, padBorderMarginLayout);
    }
    return new float[0];
  }

  @CalledByNative
  public float[] getRectToWindow() {
    if (mUITreeHelper != null) {
      return mUITreeHelper.getRectToWindow();
    }
    return new float[] {0, 0, 0, 0};
  }

  @CalledByNative
  public static String getLynxVersion() {
    return LynxEnv.inst().getLynxVersion();
  }

  @CalledByNative
  public void onReceiveTemplateFragment(String data, boolean eof) {
    if (mReloadHelper != null) {
      mReloadHelper.onReceiveTemplateFragment(data, eof);
    }
  }

  @CalledByNative
  public int[] getViewLocationOnScreen() {
    int[] res = {-1, -1};
    if (mUITreeHelper != null) {
      mUITreeHelper.getViewLocationOnScreen(res);
      return res;
    }
    return res;
  }

  @CalledByNative
  void sendEventToVM(String vmType, String eventName, String data) {
    if (mDevToolDelegate != null && !TextUtils.isEmpty(vmType) && !TextUtils.isEmpty(eventName)) {
      JavaOnlyMap map = new JavaOnlyMap();
      map.putString("type", eventName);
      map.putString("data", data != null ? data : "");
      // Note this will be checked by `TemplateAssembler::GetContextProxy`, accepted values are from
      // `lynx::runtime::ContextProxy::Type` Currently, only `DevTool` will send message to VM.
      map.putString("origin", "Devtool");
      map.putString("target", vmType);
      mDevToolDelegate.onDispatchMessageEvent(map);
    }
  }
  private native long nativeCreateDevToolPlatformFacade();
  private native void nativeSendOptimizedScreencastFrameEvent(long facadePtr, String data,
      float deviceWidth, float deviceHeight, double timestamp, int[] frame);
  private native void nativeDestroyDevToolPlatformFacade(long facadePtr);
  private native void nativeSendPageScreencastFrameEvent(long facadePtr, String data,
      float offsetTop, float pageScaleFactor, float deviceWidth, float deviceHeight,
      float scrollOffsetX, float scrollOffsetY, float timestamp);
  private native void nativeDispatchScreencastVisibilityChanged(long facadePtr, boolean status);
  private native void nativeSendLynxScreenshotCapturedEvent(long facadePtr, String data);
  public native void nativeFlushConsoleMessages(long facadePtr);
  public native void nativeGetConsoleObject(
      long facadePtr, String objectId, boolean needStringify, int callbackId);
  private native void nativeSendConsoleEvent(
      long facadePtr, String text, int level, long timestamp);
  private native void nativeSendLayerTreeDidChangeEvent(long facadePtr);
  private native String nativeGetLepusDebugInfoUrl(long facadePtr, String fileName);
  private native void nativeSendCDPEvent(long facadePtr, String message);
}

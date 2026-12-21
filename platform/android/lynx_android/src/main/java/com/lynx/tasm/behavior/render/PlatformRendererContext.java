// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import android.graphics.Matrix;
import android.graphics.Path;
import android.graphics.PointF;
import android.graphics.RectF;
import android.os.Build;
import android.text.Layout;
import android.text.Spanned;
import android.util.DisplayMetrics;
import android.util.LruCache;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.ReadableArray;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.react.bridge.mapbuffer.ReadableCompactArrayBuffer;
import com.lynx.react.bridge.mapbuffer.ReadableMapBuffer;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.LLog;
import com.lynx.tasm.behavior.Behavior;
import com.lynx.tasm.behavior.BehaviorRegistry;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIMethodConstants;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.shadow.ShadowNode;
import com.lynx.tasm.behavior.shadow.ShadowNodeType;
import com.lynx.tasm.behavior.shadow.TextLayout;
import com.lynx.tasm.behavior.shadow.TextMeasurerProvider;
import com.lynx.tasm.behavior.shadow.text.EventTargetSpan;
import com.lynx.tasm.behavior.shadow.text.TextMeasurer;
import com.lynx.tasm.behavior.shadow.text.TextUpdateBundle;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.image.LynxImageManager;
import com.lynx.tasm.behavior.ui.list.container.UIListContainer;
import com.lynx.tasm.behavior.ui.scroll.AndroidScrollView;
import com.lynx.tasm.behavior.ui.view.UIComponent;
import com.lynx.tasm.behavior.utils.LynxUIMethodsExecutor;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.gesture.detector.GestureDetector;
import com.lynx.tasm.performance.PerformanceController;
import com.lynx.tasm.service.ILynxTextService.Page;
import com.lynx.tasm.utils.DisplayMetricsHolder;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.Runnable;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public class PlatformRendererContext implements TextMeasurerProvider {
  final private static String TAG = "PlatformRendererContext";

  public static final class PlatformRendererType {
    public static final int kUnknown = 0;
    public static final int kView = 1;
    public static final int kPage = 2;
    public static final int kScroll = 3;
    public static final int kText = 4;
    public static final int kImage = 5;
    public static final int kList = 6;
    public static final int kListItem = 7;
    public static final int kExtended = 8;
  }

  private static final int IMAGE_PAINT_INFO_MODE = 1;
  private static final int IMAGE_PAINT_INFO_BLUR_RADIUS = 2;
  private static final int IMAGE_PAINT_INFO_AUTO_SIZE = 3;
  private static final int IMAGE_PAINT_INFO_PLACEHOLDER = 4;
  private static final int IMAGE_PAINT_INFO_TINT_COLOR = 5;
  private static final int IMAGE_PAINT_INFO_CAP_INSETS = 6;
  private static final int IMAGE_PAINT_INFO_CAP_INSETS_SCALE = 7;
  private static final int IMAGE_PAINT_INFO_SKIP_REDIRECTION = 8;
  private static final int IMAGE_PAINT_INFO_AUTOPLAY = 9;
  private static final int IMAGE_PAINT_INFO_LOOP_COUNT = 10;

  WeakReference<UIBody.UIBodyView> mRootView = null;

  HashMap<Integer, IRendererHost> mViewHolder = new HashMap<>();

  private static final class ImageUIMethodTarget {
    final int imageKey;
    final LynxImageManager imageManager;

    ImageUIMethodTarget(int imageKey, LynxImageManager imageManager) {
      this.imageKey = imageKey;
      this.imageManager = imageManager;
    }
  }

  private final HashMap<Integer, ImageUIMethodTarget> mImageUIMethodTargets = new HashMap<>();
  private final HashMap<Integer, Integer> mImageUIMethodSignsByKey = new HashMap<>();

  static final int OWNER_CLIP_PATH_INDEX = -1;
  private static final int MAX_CACHED_PATHS = 256;
  private static final int PATH_KIND_RECT = 0;
  private static final int PATH_KIND_ROUNDED_RECT = 1;
  private static final int PATH_KIND_COMMANDS = 2;
  private static final int PATH_VERB_BEGIN = 0;
  private static final int PATH_VERB_LINE = 1;
  private static final int PATH_VERB_QUAD = 2;
  private static final int PATH_VERB_CUBIC = 3;
  private static final int PATH_VERB_CLOSE = 4;
  private static final int PATH_VERB_END = 5;

  private static final class PathEntry {
    private Path mWinding;
    private Path mEvenOdd;

    PathEntry(@Nullable Path path, int rule) {
      if (path == null) {
        return;
      }
      if (rule == 1) {
        path.setFillType(Path.FillType.EVEN_ODD);
        mEvenOdd = path;
      } else {
        path.setFillType(Path.FillType.WINDING);
        mWinding = path;
      }
    }

    @Nullable
    Path get(int rule) {
      if (rule == 1) {
        if (mEvenOdd == null && mWinding != null) {
          mEvenOdd = new Path(mWinding);
          mEvenOdd.setFillType(Path.FillType.EVEN_ODD);
        }
        return mEvenOdd;
      }
      if (mWinding == null && mEvenOdd != null) {
        mWinding = new Path(mEvenOdd);
        mWinding.setFillType(Path.FillType.WINDING);
      }
      return mWinding;
    }
  }

  private static final PathEntry FAILED_PATH = new PathEntry(null, 0);
  @Nullable private LruCache<Long, PathEntry> mPaths;

  @Nullable private PlatformFocusTarget mFocusedTarget = null;

  private LynxContext mContext;
  private BehaviorRegistry mBehaviorRegistry;
  private long mNativePtr = 0;
  private TextLayout mTextLayout;
  private volatile boolean mDestroyed = false;

  private ConcurrentHashMap<Integer, Object> mExtraDatas = new ConcurrentHashMap<>();

  // TextMeasurer instance for text measurement functionality
  private TextMeasurer mTextMeasurer = null;

  public TextMeasurer getTextMeasurer() {
    return mTextMeasurer;
  }

  public PlatformRendererContext(@Nullable UIBody.UIBodyView rootView, LynxContext context,
      BehaviorRegistry behaviorRegistry) {
    if (rootView != null) {
      this.mRootView = new WeakReference<>(rootView);
    }
    this.mContext = context;
    this.mBehaviorRegistry = behaviorRegistry;
    this.mNativePtr = nativeCreateEmbeddedViewContext(this);

    // Initialize TextMeasurer if layout mode is enabled
    if (context != null && context.isLayoutInElementModeOn()) {
      this.mTextMeasurer = new TextMeasurer(context);
      mTextLayout = new TextLayout(this);
    }
  }

  public void setRootView(@NonNull UIBody.UIBodyView rootView) {
    this.mRootView = new WeakReference<>(rootView);
  }

  public LynxContext getLynxContext() {
    return mContext;
  }

  public long getNativePtr() {
    return mNativePtr;
  }

  @CalledByNative
  public float[] getRootViewLocationOnScreen() {
    float[] res = new float[] {0, 0};
    UIBody.UIBodyView view = mRootView != null ? mRootView.get() : null;
    if (view != null) {
      int[] location = new int[2];
      view.getLocationOnScreen(location);
      res[0] = location[0];
      res[1] = location[1];
    }
    return res;
  }

  void publishLayoutPosition(int sign, float x, float y) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateLayoutPosition(mNativePtr, sign, x, y);
    }
  }

  private native void nativeUpdateLayoutPosition(long nativePtr, int sign, float x, float y);

  void publishScrollOffset(int sign, float x, float y) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateScrollOffset(mNativePtr, sign, x, y);
    }
  }

  private native void nativeUpdateScrollOffset(long nativePtr, int sign, float x, float y);

  void publishViewTransform(int sign, float[] matrix) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateViewTransform(mNativePtr, sign, matrix);
    }
  }

  private native void nativeUpdateViewTransform(long nativePtr, int sign, float[] matrix);

  void publishStickyOffset(int sign, float x, float y, boolean sticky) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateStickyOffset(mNativePtr, sign, x, y, sticky);
    }
  }

  private native void nativeUpdateStickyOffset(
      long nativePtr, int sign, float x, float y, boolean sticky);

  void publishSiblingOrder(int sign, int order) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateSiblingOrder(mNativePtr, sign, order);
    }
  }

  private native void nativeUpdateSiblingOrder(long nativePtr, int sign, int order);

  void publishIsOnTree(int sign, boolean isOnTree) {
    if (!mDestroyed && mNativePtr != 0) {
      nativeUpdateIsOnTree(mNativePtr, sign, isOnTree);
    }
  }

  private native void nativeUpdateIsOnTree(long nativePtr, int sign, boolean isOnTree);

  // Returns null while the root view is not attached to a window.
  @CalledByNative
  float[] getRootViewLocationInWindow() {
    UIBody.UIBodyView view = mRootView != null ? mRootView.get() : null;
    if (view == null || view.getWindowToken() == null) {
      return null;
    }
    int[] location = new int[2];
    view.getLocationInWindow(location);
    return new float[] {location[0], location[1]};
  }

  @CalledByNative
  public boolean requestRootFocus(int rootSign, boolean focused) {
    IRendererHost host = mViewHolder.get(rootSign);
    View view = host != null ? host.getView() : mRootView != null ? mRootView.get() : null;
    if (view == null || view.getWindowToken() == null || (focused && !view.hasWindowFocus())) {
      return false;
    }
    if (focused) {
      view.setFocusableInTouchMode(true);
      return view.requestFocus();
    }
    view.clearFocus();
    return !view.hasFocus();
  }

  @CalledByNative
  public void applyListScrollState(
      int sign, float x, float y, float width, float height, boolean managed) {
    UIListContainer list = getCUIListContainer(sign);
    if (list != null) {
      list.applyComposeScrollState(x, y, width, height, managed);
    }
  }

  @CalledByNative
  public float[] getScreenSize() {
    float[] res = new float[] {0, 0};
    if (mContext != null) {
      DisplayMetrics metrics = DisplayMetricsHolder.getRealScreenDisplayMetrics(mContext);
      res[0] = metrics.widthPixels;
      res[1] = metrics.heightPixels;
    }
    return res;
  }

  @CalledByNative
  float[] getRendererHostScrollOffset(int sign) {
    float[] res = new float[] {0, 0};
    IRendererHost host = mViewHolder.get(sign);
    if (host instanceof AndroidScrollView) {
      AndroidScrollView scrollView = (AndroidScrollView) host;
      res[0] = scrollView.getRealScrollX();
      res[1] = scrollView.getRealScrollY();
    } else if (host != null) {
      res[0] = host.getRendererHostScrollX();
      res[1] = host.getRendererHostScrollY();
    }
    return res;
  }

  @CalledByNative
  boolean isRendererHostScrollable(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    Renderer renderer = host != null ? host.getRenderer() : null;
    LynxBaseUI uiHost = renderer != null ? renderer.getUIHost() : null;
    return renderer != null
        && (host.isRendererHostScrollContainer() || (uiHost != null && uiHost.isScrollable()));
  }

  @CalledByNative
  private void invokeUIMethod(
      int sign, String method, ReadableMap params, long nativePtr, int callbackId) {
    Callback callback = createInvokeUIMethodCallback(nativePtr, callbackId);
    UIThreadUtils.runOnUiThreadImmediately(new Runnable() {
      @Override
      public void run() {
        if (mDestroyed || mNativePtr == 0) {
          return;
        }
        IRendererHost host = mViewHolder.get(sign);
        if (host != null && host.invokeUIMethod(method, params, callback)) {
          return;
        }
        ImageUIMethodTarget imageTarget = mImageUIMethodTargets.get(sign);
        if (imageTarget != null && invokeImageUIMethod(imageTarget, method, params, callback)) {
          return;
        }
        LynxBaseUI ui = findUIMethodTarget(sign);
        if (ui != null) {
          LynxUIMethodsExecutor.invokeMethod(ui, method, params,
              (Object... args)
                  -> UIThreadUtils.runOnUiThreadImmediately(() -> callback.invoke(args)));
        } else {
          callback.invoke(LynxUIMethodConstants.NO_UI_FOR_NODE, "node does not have a LynxUI");
        }
      }
    });
  }

  private Callback createInvokeUIMethodCallback(long nativePtr, int callbackId) {
    return (Object... args) -> {
      if (mDestroyed || mNativePtr == 0 || nativePtr == 0 || callbackId < 0) {
        return;
      }
      if (args == null || args.length == 0) {
        nativeInvokeUIMethodCallback(
            nativePtr, callbackId, LynxUIMethodConstants.SUCCESS, new JavaOnlyArray());
        return;
      }
      if (args[0] instanceof Number) {
        int code = ((Number) args[0]).intValue();
        Object[] data = new Object[args.length - 1];
        if (args.length > 1) {
          System.arraycopy(args, 1, data, 0, args.length - 1);
        }
        nativeInvokeUIMethodCallback(nativePtr, callbackId, code, JavaOnlyArray.of(data));
        return;
      }
      nativeInvokeUIMethodCallback(
          nativePtr, callbackId, LynxUIMethodConstants.SUCCESS, JavaOnlyArray.of(args));
    };
  }

  private boolean invokeImageUIMethod(
      ImageUIMethodTarget target, String method, ReadableMap params, Callback callback) {
    switch (method) {
      case "pauseAnimation":
        target.imageManager.pauseAnimation(params, callback);
        return true;
      case "resumeAnimation":
        target.imageManager.resumeAnimation(params, callback);
        return true;
      case "stopAnimation":
        target.imageManager.stopAnimation(params, callback);
        return true;
      case "startAnimate":
        target.imageManager.startAnimate(params, callback);
        return true;
      default:
        return false;
    }
  }

  private LynxBaseUI findUIMethodTarget(int sign) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    return owner != null ? owner.getNode(sign) : null;
  }

  PointF convertPointInViewToScreen(int sign, PointF point) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.e(TAG, "convertPointInViewToScreen failed since can not find target host.");
      return point;
    }
    return host.convertPointInRendererHostToScreen(point);
  }

  public int getTargetWidth(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.e(TAG, "getTargetWidth failed since can not find target view.");
      return 0;
    }

    return host.getRendererHostWidth();
  }

  public int getTargetHeight(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.e(TAG, "getTargetHeight failed since can not find target view.");
      return 0;
    }

    return host.getRendererHostHeight();
  }

  public int getMeaningfulPaintingAreaVisibleStatus(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null || host.getView() == null) {
      return View.VISIBLE;
    }
    return host.getView().getVisibility();
  }

  public float getMeaningfulPaintingAreaAlpha(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null || host.getView() == null) {
      return 1.f;
    }
    Renderer renderer = host.getRenderer();
    return renderer != null ? renderer.getOpacity() : host.getView().getAlpha();
  }

  public float getMeaningfulPaintingAreaScaleX(int sign) {
    return getMeaningfulPaintingAreaScale(sign, true);
  }

  public float getMeaningfulPaintingAreaScaleY(int sign) {
    return getMeaningfulPaintingAreaScale(sign, false);
  }

  private float getMeaningfulPaintingAreaScale(int sign, boolean scaleX) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null || host.getView() == null) {
      return 1.f;
    }
    View view = host.getView();
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
      Matrix animationMatrix = view.getAnimationMatrix();
      if (animationMatrix != null && !animationMatrix.isIdentity()) {
        float[] values = new float[9];
        // cspell:ignore MSCALE MSKEW
        animationMatrix.getValues(values);
        if (scaleX) {
          return (float) Math.hypot(values[Matrix.MSCALE_X], values[Matrix.MSKEW_Y]);
        }
        return (float) Math.hypot(values[Matrix.MSKEW_X], values[Matrix.MSCALE_Y]);
      }
    }
    return scaleX ? view.getScaleX() : view.getScaleY();
  }

  @CalledByNative
  public void createPlatformRenderer(int sign, int type) {
    switch (type) {
      case PlatformRendererType.kView:
      case PlatformRendererType.kText:
      case PlatformRendererType.kImage:
      // TODO(songshourui.null): Support <list>, <list-item> and <scroll-view>'s platform view
      // later, use ContainerRenderer for now
      case PlatformRendererType.kList:
      case PlatformRendererType.kListItem:
      case PlatformRendererType.kScroll: {
        ContainerRenderer view = new ContainerRenderer(mContext);
        Renderer renderer = view.createRenderer(this, sign);
        renderer.setRenderHost(view);
        view.setRenderer(renderer);
        mViewHolder.put(sign, view);
        view.invalidate();
        break;
      }
      case PlatformRendererType.kPage: {
        LynxUIOwner owner = mContext.getLynxUIOwner();
        if (owner != null) {
          owner.setRootSign(sign);
          owner.setNode(sign, mContext.getUIBody());
        }
        UIBody.UIBodyView view = mRootView.get();
        if (view != null) {
          view.setWillNotDraw(false);
          view.invalidate();
          Renderer renderer = view.createRenderer(this, sign);
          renderer.setUIHost((LynxUI) mContext.getUIBody());
          renderer.setRenderHost(view);
          view.setRenderer(renderer);
          mViewHolder.put(sign, view);
        }
        break;
      }
      default:
        // TODO: support customized PlatformRendererHostView.
        break;
    }
  }

  @CalledByNative
  public int getTagInfo(String tagName) {
    int info = 0;
    Behavior behavior;
    try {
      behavior = mBehaviorRegistry.get(tagName);
    } catch (RuntimeException ignored) {
      // When BehaviorRegistry cannot find Behavior by tagName, it will throw RuntimeException.
      // However, a tag without corresponding Behavior is NOT virtual by default.
      // Here is no exception in logic, so just ignore the RuntimeException.
      return info;
    }
    ShadowNode node = null;
    if (behavior != null) {
      node = behavior.createShadowNode();
    }
    if (node != null) {
      info |= ShadowNodeType.CUSTOM;
      if (node.isVirtual()) {
        info |= ShadowNodeType.VIRTUAL;
      }
    } else {
      info |= ShadowNodeType.COMMON;
    }
    return info;
  }

  // Called during flush, before the renderer's main-thread creation is queued.
  @CalledByNative
  boolean canPreparePlatformRenderer(String tagName) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    if (mDestroyed || owner == null || "page".equals(tagName)
        || !LynxEnv.inst().getCreateViewAsync() || !owner.getEnableCreateViewAsync()
        || owner.isContextFree()
        // Fallback may reuse attached views; never touch those on a worker.
        || mContext.isFallbackProcess()) {
      return false;
    }
    try {
      Behavior behavior = mBehaviorRegistry != null ? mBehaviorRegistry.get(tagName) : null;
      if (behavior == null || behavior.supportFragmentLayerRenderer()
          || !owner.behaviorSupportCreateAsync(tagName)) {
        return false;
      }
    } catch (RuntimeException ignored) {
      return false;
    }
    return true;
  }

  // Preparation runs on the shared scheduler worker or assisting UI thread.
  @CalledByNative
  Runnable preparePlatformRenderer(int sign, String tagName, PropBundle initData) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    if (mDestroyed || owner == null) {
      return null;
    }
    Runnable prepared = null;
    try {
      if (canPreparePlatformRenderer(tagName)) {
        prepared = owner.prepareViewForRenderer(sign, tagName,
            initData != null ? initData.getProps() : null,
            initData != null ? initData.getEventHandlers() : null,
            initData != null ? initData.getGestures() : null);
      }
    } catch (Throwable error) {
      LLog.e(TAG, "Adapted renderer construction failed: " + error);
    }
    final Runnable complete = prepared;
    return () -> {
      UIThreadUtils.assertOnUiThread();
      if (!mDestroyed && mContext.getLynxUIOwner() == owner) {
        createPlatformExtendedRenderer(sign, tagName, initData, complete);
      }
    };
  }

  public void createPlatformExtendedRenderer(int sign, String tagName, PropBundle initData) {
    createPlatformExtendedRenderer(sign, tagName, initData, null);
  }

  @CalledByNative
  void createPlatformExtendedRendererWithPreparation(
      int sign, String tagName, PropBundle initData, Runnable preparation) {
    if (preparation != null) {
      preparation.run();
    } else {
      createPlatformExtendedRenderer(sign, tagName, initData);
    }
  }

  private void createPlatformExtendedRenderer(
      int sign, String tagName, PropBundle initData, Runnable complete) {
    UIThreadUtils.assertOnUiThread();
    if (mDestroyed) {
      return;
    }
    if (complete == null && mBehaviorRegistry != null) {
      Behavior behavior = mBehaviorRegistry.get(tagName);
      if (behavior != null && behavior.supportFragmentLayerRenderer()) {
        IRendererHost host = behavior.createPlatformRendererHost(mContext);
        if (host != null) {
          Renderer renderer = host.createRenderer(this, sign);
          renderer.setRenderHost(host);
          host.setRenderer(renderer);
          mViewHolder.put(sign, host);
          host.getView().invalidate();
          updateRendererAttributes(host, initData);
          return;
        }
      }
    }

    LynxUIOwner owner = mContext.getLynxUIOwner();
    if (owner != null) {
      ReadableMap initialProps = initData != null ? initData.getProps() : null;
      ReadableArray eventListeners = initData != null ? initData.getEventHandlers() : null;
      ReadableArray gestureDetectors = initData != null ? initData.getGestures() : null;
      if (complete != null) {
        complete.run();
      } else {
        owner.createView(
            sign, tagName, initialProps, null, eventListeners, false, sign, gestureDetectors);
      }
      if (mDestroyed || mContext.getLynxUIOwner() != owner) {
        return;
      }
      LynxBaseUI createdUI = owner.getNode(sign);
      LynxBaseUI rendererHostUI = resolveRendererHostUI(createdUI);
      IRendererHost host = resolveRendererHost(rendererHostUI);
      if (host != null) {
        Renderer renderer = host.createRenderer(this, sign);
        renderer.setUIHost(rendererHostUI);
        renderer.setRenderHost(host);
        host.setRenderer(renderer);
        mViewHolder.put(sign, host);
        host.setWillNotDrawForRenderer(false);
        host.setClipChildrenForRenderer(false);
        host.invalidateForRenderer();
        updateRendererAttributes(host, initData);
        return;
      }
      owner.cleanupCreatedView(sign, tagName, initialProps);
    }

    // For extended platform renderers, we need to create a custom view based on the tag name
    // Currently, we'll create a ContainerRenderer as a fallback, but in the future
    // we should look up the actual class based on the tag name
    ContainerRenderer view = new ContainerRenderer(mContext);
    Renderer renderer = view.createRenderer(this, sign);
    renderer.setRenderHost(view);
    view.setRenderer(renderer);
    mViewHolder.put(sign, view);
    view.invalidate();
    updateRendererAttributes(view, initData);
  }

  @Nullable
  private LynxBaseUI resolveRendererHostUI(@Nullable LynxBaseUI ui) {
    if (ui instanceof LynxUI && ui.isOverlay()) {
      LynxUI transitionUI = ((LynxUI) ui).getTransitionUI();
      if (transitionUI != null) {
        return transitionUI;
      }
    }
    return ui;
  }

  @Nullable
  private IRendererHost resolveRendererHost(@Nullable LynxBaseUI ui) {
    if (ui instanceof IRendererHost) {
      return (IRendererHost) ui;
    }
    if (ui instanceof LynxUI && ((LynxUI) ui).getView() instanceof IRendererHost) {
      return (IRendererHost) ((LynxUI) ui).getView();
    }
    return null;
  }

  void updatePlatformFocus(int targetSign, int rendererHostSign) {
    PlatformFocusTarget nextTarget = resolvePlatformFocusTarget(targetSign, rendererHostSign);
    PlatformFocusTarget previousTarget = mFocusedTarget;
    if (previousTarget != null && previousTarget.isSameObject(nextTarget)) {
      mFocusedTarget = nextTarget;
      return;
    }

    boolean nextFocusable = nextTarget.isFocusable();
    boolean previousFocusable = previousTarget != null && previousTarget.isFocusable();
    // Keep the same ordering as the existing focus transition: focus the new target before
    // notifying the previous target that it lost focus.
    mFocusedTarget = nextTarget;
    if (nextFocusable) {
      nextTarget.onFocusChanged(true, previousFocusable);
    }
    if (previousFocusable) {
      previousTarget.onFocusChanged(false, nextFocusable);
    }
  }

  private PlatformFocusTarget resolvePlatformFocusTarget(int targetSign, int rendererHostSign) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    LynxBaseUI ui = owner != null ? owner.getNode(targetSign) : null;

    IRendererHost host = mViewHolder.get(targetSign);
    if (host == null) {
      host = mViewHolder.get(rendererHostSign);
    }
    if (ui == null && host != null) {
      Renderer renderer = host.getRenderer();
      ui = renderer != null ? renderer.getUIHost() : null;
    }
    return new PlatformFocusTarget(targetSign, rendererHostSign, ui, host);
  }

  private static final class PlatformFocusTarget {
    private final int mTargetSign;
    private final int mRendererHostSign;
    @Nullable private final LynxBaseUI mUI;
    @Nullable private final IRendererHost mRendererHost;

    PlatformFocusTarget(int targetSign, int rendererHostSign, @Nullable LynxBaseUI ui,
        @Nullable IRendererHost rendererHost) {
      mTargetSign = targetSign;
      mRendererHostSign = rendererHostSign;
      mUI = ui;
      mRendererHost = rendererHost;
    }

    boolean isSameObject(PlatformFocusTarget target) {
      Object object = getFocusObject();
      Object targetObject = target.getFocusObject();
      if (object != null || targetObject != null) {
        return object == targetObject;
      }
      return mTargetSign == target.mTargetSign && mRendererHostSign == target.mRendererHostSign;
    }

    boolean containsSign(int sign) {
      return mTargetSign == sign || mRendererHostSign == sign;
    }

    boolean isFocusable() {
      if (mUI != null) {
        return mUI.isFocusable();
      }
      View view = mRendererHost != null ? mRendererHost.getView() : null;
      return view != null && view.isFocusable();
    }

    void onFocusChanged(boolean hasFocus, boolean isFocusTransition) {
      if (mUI != null) {
        mUI.onFocusChanged(hasFocus, isFocusTransition);
        return;
      }
      View view = mRendererHost != null ? mRendererHost.getView() : null;
      if (view == null) {
        return;
      }
      if (hasFocus) {
        view.requestFocus();
      } else {
        view.clearFocus();
      }
    }

    @Nullable
    private Object getFocusObject() {
      return mUI != null ? mUI : mRendererHost;
    }
  }

  @CalledByNative
  public void destroyPlatformRenderer(int sign) {
    if (mFocusedTarget != null && mFocusedTarget.containsSign(sign)) {
      mFocusedTarget = null;
    }
    LynxUIOwner owner = mContext.getLynxUIOwner();
    boolean shouldRemoveFromNativeParent = false;
    if (owner != null && owner.getNode(sign) != null) {
      LynxBaseUI child = owner.getNode(sign);
      shouldRemoveFromNativeParent = !(child.getParent() instanceof LynxBaseUI);
      owner.destroy(-1, child.getSign());
    }

    IRendererHost host = mViewHolder.get(sign);
    try {
      if (host != null) {
        View hostView = host.getView();
        if (shouldRemoveFromNativeParent && hostView != null) {
          View parent = (View) hostView.getParent();
          if (parent instanceof ViewGroup) {
            ((ViewGroup) parent).removeView(hostView);
          }
        }
        Renderer renderer = host.getRenderer();
        if (renderer != null) {
          renderer.onDestroy();
        }
      }
    } finally {
      mViewHolder.remove(sign);
    }
  }

  @CalledByNative
  void insertPlatformRenderer(int parent, int child, int index, boolean shouldUpdateUIOwner) {
    IRendererHost childHost = mViewHolder.get(child);
    if (childHost != null && childHost.getRenderer() != null) {
      childHost.getRenderer().mParentSign = parent;
    }
    LynxUIOwner owner = mContext.getLynxUIOwner();
    LynxBaseUI parentUI = owner != null ? owner.getNode(parent) : null;
    LynxBaseUI childUI = owner != null ? owner.getNode(child) : null;
    if (shouldUpdateUIOwner && parentUI != null && childUI != null) {
      owner.insert(parent, child, index);
      return;
    }
    if (!shouldUpdateUIOwner && childUI != null && childUI.isOverlay()) {
      return;
    }

    IRendererHost hParent = mViewHolder.get(parent);
    IRendererHost hChild = mViewHolder.get(child);
    if (hParent == null || hChild == null) {
      return;
    }
    if (!(hParent.getView() instanceof ViewGroup)) {
      return;
    }
    ViewGroup parentView = (ViewGroup) hParent.getView();
    View childView = hChild.getView();
    if (childView == null) {
      return;
    }
    // A surviving View can still belong to a removed renderer's ViewGroup.
    ViewParent oldParent = childView.getParent();
    if (oldParent instanceof ViewGroup) {
      ((ViewGroup) oldParent).removeView(childView);
    }
    int count = parentView.getChildCount();
    if (index == -1 || index >= count) {
      parentView.addView(childView);
    } else {
      parentView.addView(childView, index);
    }
  }

  @CalledByNative
  public void invalidatePlatformRenderer(int sign) {
    IRendererHost host = mViewHolder.get(sign);
    if (host != null) {
      host.invalidateForRenderer();
    }
  }

  @Nullable
  private UIListContainer getCUIListContainer(int sign) {
    if (mDestroyed || mContext == null) {
      return null;
    }
    LynxUIOwner owner = mContext.getLynxUIOwner();
    LynxBaseUI ui = owner != null ? owner.getNode(sign) : null;
    IRendererHost host = mViewHolder.get(sign);
    Renderer renderer = host != null ? host.getRenderer() : null;
    if (ui instanceof UIListContainer && renderer != null && renderer.getUIHost() == ui) {
      return (UIListContainer) ui;
    }
    return null;
  }

  @CalledByNative
  public void insertListItemNode(int listSign, int childSign) {
    UIListContainer list = getCUIListContainer(listSign);
    if (list != null) {
      LynxBaseUI child = mContext.getLynxUIOwner().getNode(childSign);
      if (child instanceof UIComponent) {
        list.insertListItemNode(child);
      }
    }
  }

  @CalledByNative
  public void removeListItemNode(int listSign, int childSign) {
    UIListContainer list = getCUIListContainer(listSign);
    if (list != null) {
      LynxBaseUI child = mContext.getLynxUIOwner().getNode(childSign);
      if (child instanceof UIComponent) {
        list.removeView(child);
      }
    }
  }

  @CalledByNative
  public void updateContentSizeAndOffset(
      int listSign, float contentSize, float deltaX, float deltaY) {
    UIListContainer list = getCUIListContainer(listSign);
    if (list != null) {
      list.updateContentSizeAndOffset(contentSize, deltaX, deltaY);
    }
  }

  @CalledByNative
  public void updatePlatformRendererLayoutMetrics(
      int sign, int left, int top, int width, int height) {
    if (mDestroyed || mContext == null) {
      return;
    }
    LynxUIOwner owner = mContext.getLynxUIOwner();
    LynxBaseUI ui = owner != null ? owner.getNode(sign) : null;
    IRendererHost host = mViewHolder.get(sign);
    Renderer renderer = host != null ? host.getRenderer() : null;
    if (!(ui instanceof UIComponent) || renderer == null || renderer.getUIHost() != ui) {
      return;
    }
    // List item NodeReady needs the natural frame before the display list arrives.
    // Keep layout callbacks and view invalidation in the display-list frame update.
    ui.updateLayoutSize(width, height);
    ui.syncLayoutFrame(left, top, width, height);
  }

  @CalledByNative
  public void updatePlatformRendererFrame(int sign, boolean needClip, int left, int top, int width,
      int height, int dx, int dy, int paddingLeft, int paddingTop, int paddingRight,
      int paddingBottom, int marginLeft, int marginTop, int marginRight, int marginBottom,
      int borderLeftWidth, int borderTopWidth, int borderRightWidth, int borderBottomWidth) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.d(TAG, "host renderer not found for sign: " + sign);
      return;
    }
    host.getRenderer().setLynxFrame(needClip, left, top, left + width, top + height, dx, dy);

    LynxUIOwner owner = mContext.getLynxUIOwner();
    if (owner != null) {
      LynxBaseUI ui = owner.getNode(sign);
      if (ui != null) {
        int layoutLeft = left + dx;
        int layoutTop = top + dy;
        if (sign == owner.getRootSign() && ui == mContext.getUIBody()) {
          // The page root's content is laid out by the Renderer directly on the UIBodyView,
          // so it must not go through the legacy UIOwner layout path. Only sync the minimal
          // layout data on the UIBody without running any layout lifecycle: the fields are
          // still read by the FSP snapshot, the intersection observer, accessibility bounds
          // and requestUIInfo.
          ui.updateLayoutSize(width, height);
          ui.syncLayoutFrame(layoutLeft, layoutTop, width, height);
        } else {
          owner.updateLayout(sign, layoutLeft, layoutTop, width, height, paddingLeft, paddingTop,
              paddingRight, paddingBottom, marginLeft, marginTop, marginRight, marginBottom,
              borderLeftWidth, borderTopWidth, borderRightWidth, borderBottomWidth, null, null, 0,
              sign);
        }
      }
    }

    host.requestLayoutForRenderer();
    host.getRenderer().invalidate(Renderer.INVALIDATE_PARENT | Renderer.INVALIDATE_DISPLAY_LIST);
  }

  @CalledByNative
  void updatePlatformRendererAttributes(int sign, PropBundle propBundle) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.d(TAG, "host renderer not found for sign: " + sign);
      return;
    }

    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    LynxBaseUI ui = owner != null ? owner.getNode(sign) : null;
    if (ui != null) {
      ReadableMap props = propBundle != null ? propBundle.getProps() : null;
      Map<String, EventsListener> listeners = EventsListener.convertEventListeners(
          propBundle != null ? propBundle.getEventHandlers() : null);
      Map<Integer, GestureDetector> detectors = GestureDetector.convertGestureDetectors(
          propBundle != null ? propBundle.getGestures() : null);
      owner.updateProperties(
          sign, false, props != null ? new StylesDiffMap(props) : null, listeners, detectors);
    }

    updateRendererAttributes(host, propBundle);
  }

  private void updateRendererAttributes(IRendererHost host, PropBundle propBundle) {
    Renderer renderer = host.getRenderer();
    if (renderer != null) {
      renderer.applyAttributes(propBundle);
    }
  }

  @CalledByNative
  public void updatePlatformRendererSubtreeProperties(int sign, ByteBuffer buffer, int count) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.d(TAG, "host renderer not found for sign: " + sign);
      return;
    }

    // Get the renderer
    Renderer renderer = host.getRenderer();
    if (renderer != null) {
      buffer.order(java.nio.ByteOrder.nativeOrder());
      renderer.applySubtreeProperties(buffer, count);
    }
  }

  @CalledByNative
  public void updatePlatformExtraData(int sign, Object extraData) {
    IRendererHost host = mViewHolder.get(sign);
    if (host == null) {
      LLog.d(TAG, "host renderer not found for sign: " + sign);
      return;
    }

    // Get the renderer
    Renderer renderer = host.getRenderer();
    if (renderer != null) {
      renderer.updateExtraData(extraData);
    }
  }

  public LynxImageManager getImage(int imageKey) {
    UIBody.UIBodyView rootView = mRootView.get();
    if (rootView != null) {
      return rootView.peekImageAccordingToNodeIndex(imageKey);
    }
    return null;
  }

  // Keep these bits in sync with ImagePaintInfo::Change.
  private static final int IMAGE_MODE_CHANGED = 1 << 0;
  private static final int IMAGE_BLUR_CHANGED = 1 << 1;
  private static final int IMAGE_AUTO_SIZE_CHANGED = 1 << 2;
  private static final int IMAGE_PLACEHOLDER_CHANGED = 1 << 7;
  private static final int IMAGE_TINT_CHANGED = 1 << 8;
  private static final int IMAGE_CAP_INSETS_CHANGED = 1 << 9;
  private static final int IMAGE_CAP_INSETS_SCALE_CHANGED = 1 << 10;
  private static final int IMAGE_SKIP_REDIRECTION_CHANGED = 1 << 11;
  private static final int IMAGE_AUTOPLAY_CHANGED = 1 << 12;
  private static final int IMAGE_LOOP_COUNT_CHANGED = 1 << 13;

  @CalledByNative
  boolean updateImage(int imageKey, int sign, String src, ReadableMapBuffer paintInfo, int changes,
      int width, int height, int eventMask) {
    LynxImageManager imageManager = getImage(imageKey);
    if (imageManager == null) {
      return false;
    }
    imageManager.setFallbackSign(sign);
    imageManager.setEventMask(eventMask);
    imageManager.setSrc(src);
    applyImagePaintInfo(imageManager, paintInfo, changes);
    // These options are consumed when building a request, not by the existing drawable.
    if ((changes
            & (IMAGE_AUTO_SIZE_CHANGED | IMAGE_SKIP_REDIRECTION_CHANGED | IMAGE_AUTOPLAY_CHANGED
                | IMAGE_LOOP_COUNT_CHANGED))
        != 0) {
      imageManager.markSrcDirty();
    }
    imageManager.onLayoutUpdated(width, height, 0, 0, 0, 0);
    imageManager.onNodeReady();
    return true;
  }

  private void applyImagePaintInfo(
      LynxImageManager imageManager, ReadableMapBuffer paintInfo, int changes) {
    if (paintInfo == null) {
      return;
    }
    if ((changes & IMAGE_MODE_CHANGED) != 0) {
      imageManager.setMode(paintInfo.getInt(IMAGE_PAINT_INFO_MODE));
    }
    if ((changes & IMAGE_BLUR_CHANGED) != 0) {
      imageManager.setBlurRadius(paintInfo.getString(IMAGE_PAINT_INFO_BLUR_RADIUS, null));
    }
    if ((changes & IMAGE_AUTO_SIZE_CHANGED) != 0) {
      imageManager.setAutoSize(paintInfo.getBoolean(IMAGE_PAINT_INFO_AUTO_SIZE, false));
    }
    if ((changes & IMAGE_PLACEHOLDER_CHANGED) != 0) {
      imageManager.setPlaceholder(paintInfo.getString(IMAGE_PAINT_INFO_PLACEHOLDER, null));
    }
    if ((changes & IMAGE_TINT_CHANGED) != 0) {
      imageManager.setTintColor(paintInfo.getString(IMAGE_PAINT_INFO_TINT_COLOR, null));
    }
    if ((changes & IMAGE_CAP_INSETS_CHANGED) != 0) {
      imageManager.setCapInsets(paintInfo.getString(IMAGE_PAINT_INFO_CAP_INSETS, null));
    }
    if ((changes & IMAGE_CAP_INSETS_SCALE_CHANGED) != 0) {
      imageManager.setCapInsetsScale(
          Double.toString(paintInfo.getDouble(IMAGE_PAINT_INFO_CAP_INSETS_SCALE, 1.0)));
    }
    if ((changes & IMAGE_SKIP_REDIRECTION_CHANGED) != 0) {
      imageManager.setSkipRedirection(
          paintInfo.getBoolean(IMAGE_PAINT_INFO_SKIP_REDIRECTION, false));
    }
    if ((changes & IMAGE_AUTOPLAY_CHANGED) != 0) {
      imageManager.setAutoPlay(paintInfo.getBoolean(IMAGE_PAINT_INFO_AUTOPLAY, true));
    }
    if ((changes & IMAGE_LOOP_COUNT_CHANGED) != 0) {
      imageManager.setLoopCount(paintInfo.getInt(IMAGE_PAINT_INFO_LOOP_COUNT, 0));
    }
  }

  @CalledByNative
  void createImage(int sign, String src, ReadableMapBuffer paintInfo,
      ReadableMap additionalCustomInfo, int width, int height, int eventMask, int imageKey,
      boolean disableDefaultResize) {
    // Create Image managed by LynxImageManager and register to UIBodyView
    LynxImageManager imageManager = new LynxImageManager(mContext, /* rendererImage= */ true);
    imageManager.setFallbackSign(sign);
    imageManager.setEventMask(eventMask);
    if (additionalCustomInfo != null) {
      imageManager.setImageCustomParams(additionalCustomInfo);
    }
    imageManager.setSrc(src);
    imageManager.setDisableDefaultResize(disableDefaultResize);
    applyImagePaintInfo(imageManager, paintInfo, -1);
    imageManager.onLayoutUpdated(width, height, 0, 0, 0, 0);
    UIBody.UIBodyView rootView = mRootView.get();
    if (rootView != null) {
      rootView.registerImageAccordingToNodeIndex(imageKey, imageManager);
    }
    if (!disableDefaultResize) {
      ImageUIMethodTarget previousTarget =
          mImageUIMethodTargets.put(sign, new ImageUIMethodTarget(imageKey, imageManager));
      if (previousTarget != null) {
        mImageUIMethodSignsByKey.remove(previousTarget.imageKey);
      }
      mImageUIMethodSignsByKey.put(imageKey, sign);
    }
    imageManager.onNodeReady();
  }

  @CalledByNative
  public void destroyImage(int imageKey) {
    // Remove and release the image source from UIBodyView
    UIBody.UIBodyView rootView = mRootView.get();
    if (rootView != null) {
      LynxImageManager imageManager = rootView.obtainImageAccordingToNodeIndex(imageKey);
      if (imageManager != null) {
        imageManager.destroy();
      }
    }
    Integer sign = mImageUIMethodSignsByKey.remove(imageKey);
    if (sign != null) {
      ImageUIMethodTarget target = mImageUIMethodTargets.get(sign);
      if (target != null && target.imageKey == imageKey) {
        mImageUIMethodTargets.remove(sign);
      }
    }
  }

  @Nullable
  LynxImageManager getImageUIMethodTarget(int sign) {
    ImageUIMethodTarget target = mImageUIMethodTargets.get(sign);
    return target != null ? target.imageManager : null;
  }

  Page getTextBundle(int sign) {
    return (Page) mExtraDatas.get(sign);
  }

  private static void appendTextEventTargetRegion(
      ArrayList<Float> result, int sign, float left, float top, float right, float bottom) {
    if (right <= left || bottom <= top) {
      return;
    }
    // Keep the full 32-bit sign while sharing one compact float array with geometry.
    result.add(Float.intBitsToFloat(sign));
    result.add(left);
    result.add(top);
    result.add(right - left);
    result.add(bottom - top);
  }

  private static void appendLayoutRegions(
      ArrayList<Float> result, int sign, Layout layout, int start, int end, PointF offset) {
    if (start < 0 || start >= end || end > layout.getText().length()) {
      return;
    }
    int startLine = layout.getLineForOffset(start);
    int endLine = layout.getLineForOffset(end - 1);
    float offsetX = offset != null ? offset.x : 0.f;
    float offsetY = offset != null ? offset.y : 0.f;
    for (int line = startLine; line <= endLine; ++line) {
      int lineStart = layout.getLineStart(line);
      int lineEnd = layout.getLineEnd(line);
      int rangeStart = Math.max(start, lineStart);
      int rangeEnd = Math.min(end, lineEnd);
      if (rangeStart >= rangeEnd) {
        continue;
      }
      // A soft-wrap boundary belongs to both adjacent lines. Use the current
      // line bounds instead of resolving the offset against the other line.
      boolean isRtl = layout.getParagraphDirection(line) == Layout.DIR_RIGHT_TO_LEFT;
      float lineStartX = isRtl ? layout.getLineRight(line) : layout.getLineLeft(line);
      float lineEndX = isRtl ? layout.getLineLeft(line) : layout.getLineRight(line);
      float startX = rangeStart == lineStart ? lineStartX : layout.getPrimaryHorizontal(rangeStart);
      float endX = rangeEnd == lineEnd ? lineEndX : layout.getPrimaryHorizontal(rangeEnd);
      appendTextEventTargetRegion(result, sign, Math.min(startX, endX) + offsetX,
          layout.getLineTop(line) + offsetY, Math.max(startX, endX) + offsetX,
          layout.getLineBottom(line) + offsetY);
    }
  }

  @CalledByNative
  private float[] getTextEventTargetRegions(int sign, int[] targetRanges) {
    if (targetRanges == null || targetRanges.length % 3 != 0) {
      return new float[0];
    }
    ArrayList<Float> result = new ArrayList<>();
    if (mContext != null && mContext.isTextServiceModeOn()) {
      Page page = getTextBundle(sign);
      if (page == null) {
        return new float[0];
      }
      for (int i = 0; i < targetRanges.length; i += 3) {
        int targetSign = targetRanges[i];
        float[] rects = page.getSelectionRects(targetRanges[i + 1], targetRanges[i + 2]);
        if (rects == null || rects.length % 4 != 0) {
          continue;
        }
        for (int j = 0; j < rects.length; j += 4) {
          appendTextEventTargetRegion(result, targetSign, rects[j], rects[j + 1],
              rects[j] + rects[j + 2], rects[j + 1] + rects[j + 3]);
        }
      }
    } else if (mTextMeasurer != null) {
      Object data = mTextMeasurer.takeTextLayout(sign);
      if (data instanceof TextUpdateBundle) {
        TextUpdateBundle bundle = (TextUpdateBundle) data;
        Layout layout = bundle.getTextLayout();
        if (layout != null && layout.getText() instanceof Spanned) {
          Spanned text = (Spanned) layout.getText();
          EventTargetSpan[] spans = text.getSpans(0, text.length(), EventTargetSpan.class);
          Map<Integer, EventTargetSpan> spansBySign = new HashMap<>();
          for (EventTargetSpan span : spans) {
            if (span.isClickable()) {
              int target = span.getSign();
              // A truncation ancestor can have a body span and a separate token span.
              spansBySign.put(target, spansBySign.containsKey(target) ? null : span);
            }
          }
          // Native ranges list nested targets from inner to outer in both layout
          // paths. Split targets already have each range mapped to the fitted text.
          for (int i = 0; i < targetRanges.length; i += 3) {
            int target = targetRanges[i];
            EventTargetSpan span = spansBySign.get(target);
            if (span == null && !spansBySign.containsKey(target)) {
              continue;
            }
            int start = span == null ? targetRanges[i + 1] : text.getSpanStart(span);
            int end = span == null ? targetRanges[i + 2] : text.getSpanEnd(span);
            appendLayoutRegions(
                result, target, layout, start, end, bundle.getTextTranslateOffset());
          }
        }
      }
    }
    float[] regions = new float[result.size()];
    for (int i = 0; i < result.size(); ++i) {
      regions[i] = result.get(i);
    }
    return regions;
  }

  @CalledByNative
  public void updateTextBundle(int sign, long textBundle) {
    // Update the text layout bundle for the specified sign
    Page page = mContext.getTextService().createPage(textBundle);
    if (page != null) {
      mExtraDatas.put(sign, page);
    }
  }

  @CalledByNative
  public void destroyTextBundle(final int sign) {
    // Destroy the text layout bundle for the specified sign
    UIThreadUtils.runOnUiThread(new Runnable() {
      @Override
      public void run() {
        Page page = (Page) mExtraDatas.remove(sign);
        if (page != null) {
          page.destroy();
        }
      }
    });
  }

  @CalledByNative
  public void finishLayoutOperation(int componentId, long operationId, boolean isFirstScreen) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    if (owner == null) {
      return;
    }
    owner.onLayoutFinish(componentId, operationId);
  }

  @CalledByNative
  void setNeedMarkPaintEndTiming(String pipelineId) {
    PerformanceController perfController = mContext != null ? mContext.getPerfController() : null;
    if (perfController != null) {
      perfController.setNeedMarkPaintEndTiming(pipelineId);
    }
  }

  @CalledByNative
  public void onNodeReadyBatch(int[] signs) {
    if (signs == null) {
      return;
    }
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    if (owner == null) {
      return;
    }
    for (int sign : signs) {
      if (owner.getNode(sign) == null) {
        continue;
      }
      owner.onNodeReady(sign);
    }
  }

  @CalledByNative
  private void finishTasmOperation(long operationId) {
    LynxUIOwner owner = mContext != null ? mContext.getLynxUIOwner() : null;
    if (owner == null) {
      return;
    }
    owner.onTasmFinish(operationId);
  }

  @CalledByNative
  void removePlatformRendererFromParent(int parent, int sign, boolean shouldUpdateUIOwner) {
    IRendererHost removedHost = mViewHolder.get(sign);
    if (removedHost != null && removedHost.getRenderer() != null) {
      removedHost.getRenderer().onRemoveFromParent();
    }
    LynxUIOwner owner = mContext.getLynxUIOwner();
    LynxBaseUI parentUI = owner != null ? owner.getNode(parent) : null;
    LynxBaseUI childUI = owner != null ? owner.getNode(sign) : null;
    if (shouldUpdateUIOwner && parentUI != null && childUI != null) {
      owner.remove(parent, sign);
      return;
    }
    if (!shouldUpdateUIOwner && childUI != null && childUI.isOverlay()) {
      return;
    }

    IRendererHost host = mViewHolder.get(sign);
    if (host != null) {
      View hostView = host.getView();
      if (hostView != null && hostView.getParent() instanceof ViewGroup) {
        ((ViewGroup) hostView.getParent()).removeView(hostView);
      }
    }
  }

  ByteBuffer getDisplayListItemsBuffer(int id) {
    if (mDestroyed || mNativePtr == 0) {
      return null;
    }
    return makeReadOnlyDisplayListBuffer(
        nativeGetDisplayListItemsBuffer(mNativePtr, id, DisplayListApplier.DISPLAY_LIST_ITEM_SIZE));
  }

  ByteBuffer getDisplayListDataBuffer(int id) {
    if (mDestroyed || mNativePtr == 0) {
      return null;
    }
    return makeReadOnlyDisplayListBuffer(nativeGetDisplayListDataBuffer(mNativePtr, id));
  }

  private static boolean isFinite(float value) {
    return !Float.isNaN(value) && !Float.isInfinite(value);
  }

  private static boolean isValidRect(float x, float y, float width, float height) {
    return isFinite(x) && isFinite(y) && isFinite(width) && isFinite(height) && width >= 0f
        && height >= 0f && isFinite(x + width) && isFinite(y + height);
  }

  @Nullable
  static Path decodePath(@Nullable byte[] data) {
    if (data == null || data.length < 4) {
      return null;
    }
    ByteBuffer buffer = ByteBuffer.wrap(data).order(ByteOrder.nativeOrder());
    int kind = buffer.getInt();
    Path path = new Path();
    if (kind == PATH_KIND_RECT) {
      if (data.length != 20) {
        return null;
      }
      float x = buffer.getFloat();
      float y = buffer.getFloat();
      float width = buffer.getFloat();
      float height = buffer.getFloat();
      if (!isValidRect(x, y, width, height)) {
        return null;
      }
      path.addRect(x, y, x + width, y + height, Path.Direction.CW);
    } else if (kind == PATH_KIND_ROUNDED_RECT) {
      if (data.length != 52) {
        return null;
      }
      float x = buffer.getFloat();
      float y = buffer.getFloat();
      float width = buffer.getFloat();
      float height = buffer.getFloat();
      if (!isValidRect(x, y, width, height)) {
        return null;
      }
      float[] radii = new float[8];
      for (int i = 0; i < 8; i++) {
        radii[i] = buffer.getFloat();
        if (!isFinite(radii[i]) || radii[i] < 0f) {
          return null;
        }
      }
      path.addRoundRect(new RectF(x, y, x + width, y + height), radii, Path.Direction.CW);
    } else if (kind == PATH_KIND_COMMANDS) {
      if (data.length < 12) {
        return null;
      }
      int pointCount = buffer.getInt();
      int commandCount = buffer.getInt();
      if (pointCount < 0 || commandCount < 0) {
        return null;
      }
      long expectedBytes = 12L + (long) pointCount * 8L + (long) commandCount * 4L;
      if (expectedBytes != data.length) {
        return null;
      }
      int pointOffset = 12;
      int pointsEnd = pointOffset + pointCount * 8;
      int commandOffset = pointsEnd;
      boolean hasSubpath = false;
      for (int i = 0; i < commandCount; i++) {
        int verb = buffer.getInt(commandOffset + i * 4);
        switch (verb) {
          case PATH_VERB_BEGIN: {
            if (pointOffset + 8 > pointsEnd) {
              return null;
            }
            float x = buffer.getFloat(pointOffset);
            float y = buffer.getFloat(pointOffset + 4);
            if (!isFinite(x) || !isFinite(y)) {
              return null;
            }
            path.moveTo(x, y);
            pointOffset += 8;
            hasSubpath = true;
            break;
          }
          case PATH_VERB_LINE: {
            if (!hasSubpath || pointOffset + 8 > pointsEnd) {
              return null;
            }
            float x = buffer.getFloat(pointOffset);
            float y = buffer.getFloat(pointOffset + 4);
            if (!isFinite(x) || !isFinite(y)) {
              return null;
            }
            path.lineTo(x, y);
            pointOffset += 8;
            break;
          }
          case PATH_VERB_QUAD: {
            if (!hasSubpath || pointOffset + 16 > pointsEnd) {
              return null;
            }
            float cx = buffer.getFloat(pointOffset);
            float cy = buffer.getFloat(pointOffset + 4);
            float x = buffer.getFloat(pointOffset + 8);
            float y = buffer.getFloat(pointOffset + 12);
            if (!isFinite(cx) || !isFinite(cy) || !isFinite(x) || !isFinite(y)) {
              return null;
            }
            path.quadTo(cx, cy, x, y);
            pointOffset += 16;
            break;
          }
          case PATH_VERB_CUBIC: {
            if (!hasSubpath || pointOffset + 24 > pointsEnd) {
              return null;
            }
            float c1x = buffer.getFloat(pointOffset);
            float c1y = buffer.getFloat(pointOffset + 4);
            float c2x = buffer.getFloat(pointOffset + 8);
            float c2y = buffer.getFloat(pointOffset + 12);
            float x = buffer.getFloat(pointOffset + 16);
            float y = buffer.getFloat(pointOffset + 20);
            if (!isFinite(c1x) || !isFinite(c1y) || !isFinite(c2x) || !isFinite(c2y) || !isFinite(x)
                || !isFinite(y)) {
              return null;
            }
            path.cubicTo(c1x, c1y, c2x, c2y, x, y);
            pointOffset += 24;
            break;
          }
          case PATH_VERB_CLOSE:
            if (!hasSubpath) {
              return null;
            }
            path.close();
            hasSubpath = false;
            break;
          case PATH_VERB_END:
            if (!hasSubpath) {
              return null;
            }
            hasSubpath = false;
            break;
          default:
            return null;
        }
      }
      if (pointOffset != pointsEnd) {
        return null;
      }
    } else {
      return null;
    }
    path.setFillType(Path.FillType.WINDING);
    return path;
  }

  long getPathKey(int id, int index) {
    return mNativePtr != 0 ? nativeGetPathKey(mNativePtr, id, index) : 0;
  }

  @Nullable
  byte[] loadPathBytes(int id, int index) {
    return mNativePtr != 0 ? nativeGetPath(mNativePtr, id, index) : null;
  }

  @Nullable
  Path getPath(int id, int index, int fillRule) {
    UIThreadUtils.assertOnUiThread();
    if (mDestroyed || mNativePtr == 0 || fillRule < 0 || fillRule > 1) {
      return null;
    }
    long key = getPathKey(id, index);
    if (mDestroyed || key == 0) {
      return null;
    }
    PathEntry entry = mPaths != null ? mPaths.get(key) : null;
    if (entry == null) {
      Path built = decodePath(loadPathBytes(id, index));
      if (mDestroyed) {
        return null;
      }
      if (mPaths == null) {
        mPaths = new LruCache<>(MAX_CACHED_PATHS);
      }
      entry = built == null ? FAILED_PATH : new PathEntry(built, fillRule);
      mPaths.put(key, entry);
    }
    return entry.get(fillRule);
  }

  @Nullable
  Path getOwnerClipPath(int id, int fillRule) {
    return getPath(id, OWNER_CLIP_PATH_INDEX, fillRule);
  }

  static ByteBuffer makeReadOnlyDisplayListBuffer(ByteBuffer buffer) {
    return buffer == null ? null : buffer.asReadOnlyBuffer().order(ByteOrder.nativeOrder());
  }

  public TextLayout getTextLayout() {
    return mTextLayout;
  }

  /**
   * Implements TextMeasurerProvider.measureText to delegate to the TextMeasurer instance.
   * This allows PlatformRendererContext to provide text measurement functionality directly.
   */
  @Override
  public float[] measureText(int sign, float width, int widthMode, float height, int heightMode,
      float[] inlineViewLayoutResult) {
    if (mTextMeasurer != null) {
      return mTextMeasurer.measureText(
          sign, width, widthMode, height, heightMode, inlineViewLayoutResult);
    }
    // Return default measurement if TextMeasurer is not available
    return new float[] {0.0f, 0.0f};
  }

  /**
   * Implements TextMeasurerProvider.dispatchLayoutBefore to delegate to the TextMeasurer instance.
   * This allows PlatformRendererContext to handle layout dispatch functionality directly.
   */
  @Override
  public void dispatchLayoutBefore(int sign, ReadableCompactArrayBuffer buffer) {
    if (mTextMeasurer != null) {
      mTextMeasurer.dispatchLayoutBefore(sign, buffer);
    }
  }

  @Override
  public float[] align(int sign) {
    if (mTextMeasurer != null) {
      return mTextMeasurer.align(sign);
    }
    return new float[0];
  }

  @Override
  public void destroyText(int sign) {
    if (mTextMeasurer != null) {
      mTextMeasurer.releaseLayoutObject(sign);
    }
  }

  native long nativeCreateEmbeddedViewContext(PlatformRendererContext jThis);

  private native ByteBuffer nativeGetDisplayListItemsBuffer(
      long nativePtr, int id, int expectedItemSize);
  private native ByteBuffer nativeGetDisplayListDataBuffer(long nativePtr, int id);
  private native long nativeGetPathKey(long nativePtr, int id, int index);
  private native byte[] nativeGetPath(long nativePtr, int id, int index);

  native void nativeDestroy(long nativePtr);

  private native void nativeInvokeUIMethodCallback(
      long nativePtr, int callbackId, int code, Object params);

  public void destroy() {
    if (mDestroyed) {
      return;
    }
    mDestroyed = true;

    if (mNativePtr != 0) {
      nativeDestroy(mNativePtr);
    }
    mNativePtr = 0;
    mFocusedTarget = null;
    mViewHolder.clear();
    mImageUIMethodTargets.clear();
    mImageUIMethodSignsByKey.clear();
    if (mPaths != null) {
      mPaths.evictAll();
    }

    for (Object value : mExtraDatas.values()) {
      if (value instanceof Page) {
        ((Page) value).destroy();
      }
    }
    mExtraDatas.clear();

    mTextMeasurer = null;
    mTextLayout = null;
    UIBody.UIBodyView root = mRootView.get();
    if (root != null) {
      root.clearNodeIndexImageMap();
    }
  }
}

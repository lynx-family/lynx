// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.View;
import android.view.ViewGroup;
import androidx.annotation.NonNull;
import androidx.core.view.ViewCompat;
import com.lynx.BuildConfig;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.tasm.behavior.ui.list.container.UIListContainer;
import com.lynx.tasm.behavior.ui.scroll.AndroidScrollView;
import java.util.ArrayList;
import java.util.Collections;

public class Renderer {
  private static final String TAG = "NativeUIRenderer.Renderer";
  public static final int INVALIDATE_PARENT = 1;
  public static final int INVALIDATE_DISPLAY_LIST = 1 << 1;
  public static final int REPAINT_TYPE_DRAW_ONLY = 1;
  public static final int REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW = 2;

  private static final int SUBTREE_PROPERTY_SIZE = 68; // 4 + 64 = 68 bytes
  private static final int TYPE_OFFSET = 0;
  private static final int DATA_OFFSET = 4;
  private static final int SUBTREE_OP_TRANSFORM = 0;
  private static final int SUBTREE_OP_OPACITY = 1;
  private static final int SUBTREE_OP_FILTER = 2;

  private final Rect mLynxFrame = new Rect();
  private final Point mRenderOffset = new Point();
  private final int mSign;
  private final PlatformRendererContext mPlatformRendererContext;
  private DisplayListApplier mDisplayListApplier = null;
  private java.nio.ByteBuffer mDisplayListItemsBuffer = null;
  private java.nio.ByteBuffer mDisplayListDataBuffer = null;
  private IRendererHost mRenderHost;
  private LynxBaseUI mUIHost;
  // Native wrappers and UIOwner parents can differ from the renderer tree.
  int mParentSign = -1;
  private boolean mNativeInteractionEnabled;
  private boolean mHasStickyPosition;
  private boolean mNeedsTreeStateRestore;
  private boolean mPublishesChildDrawingOrder;
  private Matrix mViewTransform;
  private float[] mViewTransformValues;
  private int mSiblingOrder = -1;
  private int mScrollDx;
  private int mScrollDy;
  private boolean mClipToFrame;
  private ScrollClip mScrollClip;

  private int mRepaintType = REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW;
  private float mOpacity = 1f;
  private boolean mHasDrawCallbacks;
  private boolean mNeedsOutsetOpacityLayer;
  private RectF mOpacityLayerBounds;
  private int mOpacityLayerSaveCount;

  public void setLynxFrame(boolean needClip, int l, int t, int r, int b, int dx, int dy) {
    mLynxFrame.set(l + dx, t + dy, r + dx, b + dy);
    if (BuildConfig.enable_web_positioning) {
      mClipToFrame = needClip;
    }
    mRenderOffset.set(dx, dy);
    if (mRenderHost == null) {
      return;
    }
    if (needClip) {
      mRenderHost.applyRendererClipBounds(
          true, new Rect(0, 0, mLynxFrame.width(), mLynxFrame.height()));
    } else {
      View self = mRenderHost.getView();
      if (self != null && self.getParent() instanceof ViewGroup) {
        ViewGroup parent = (ViewGroup) self.getParent();
        parent.setClipChildren(false);
        parent.setClipToPadding(false);
      }
      mRenderHost.applyRendererClipBounds(false, null);
    }
  }

  // A positioned child can be painted outside its native scroll view. Keep
  // its unscrolled frame intact for the next layout and for hit testing.
  // Return false to request the shapes when this host has just been recreated.
  boolean applyScrollProjection(int dx, int dy, boolean clip, boolean clipSelfOnly, int left,
      int top, int right, int bottom, float[] clips, int count, ScrollClip.Shapes shapes) {
    if (!BuildConfig.enable_web_positioning) {
      return true;
    }
    View view = mRenderHost != null ? mRenderHost.getView() : null;
    if (view == null) {
      return true;
    }
    if (count > 0 && shapes == null && (mScrollClip == null || !mScrollClip.hasShapes(count))) {
      return false;
    }
    if (dx != mScrollDx) {
      view.offsetLeftAndRight(dx - mScrollDx);
      mScrollDx = dx;
    }
    if (dy != mScrollDy) {
      view.offsetTopAndBottom(dy - mScrollDy);
      mScrollDy = dy;
    }
    if (!clip && mScrollClip == null) {
      return true;
    }
    if (mScrollClip == null) {
      mScrollClip = new ScrollClip();
    }
    boolean hadCanvasClip = mScrollClip.needsCanvas(view);
    Rect bounds = mScrollClip.bounds;
    if (clip) {
      mScrollClip.decorationsOnly = clipSelfOnly;
      mScrollClip.update(view, left, top, right, bottom, clips, count, shapes);
      if (mClipToFrame && !bounds.intersect(0, 0, mLynxFrame.width(), mLynxFrame.height())) {
        bounds.setEmpty();
      }
      mScrollClip.resolveCorners();
    } else {
      mScrollClip = null;
      bounds.set(0, 0, mLynxFrame.width(), mLynxFrame.height());
    }
    if (hadCanvasClip || (clip && mScrollClip.needsCanvas(view))) {
      view.invalidate();
    }
    if (!(view instanceof AndroidScrollView)) {
      mRenderHost.applyRendererClipBounds((clip && !clipSelfOnly) || mClipToFrame, bounds);
    }
    return true;
  }

  // Native wrappers do not appear in the event tree. Fold their layout and
  // scrolling into each direct renderer child's content position, leaving the
  // host's own CSS transform and child scrolling to C++ hit testing.
  public void publishChildPositions() {
    publishChildPositions(null, 0);
  }

  public void publishChildPositions(View translatedChild, float translationY) {
    if (mRenderHost == null || !(mRenderHost.getView() instanceof ViewGroup)) {
      return;
    }
    ViewGroup root = (ViewGroup) mRenderHost.getView();
    float scrollX = 0;
    float scrollY = 0;
    if (isScrollContainer()) {
      scrollX = mRenderHost.getRendererHostScrollX();
      scrollY = mRenderHost.getRendererHostScrollY();
      publishScrollOffset(scrollX, scrollY);
    }
    publishChildPositions(root, scrollX - root.getScrollX(), scrollY - root.getScrollY(),
        translatedChild, translationY);
  }

  private void publishChildPositions(
      ViewGroup parent, float x, float y, View translatedChild, float translationY) {
    for (int i = 0; i < parent.getChildCount(); i++) {
      View child = parent.getChildAt(i);
      float left = x + child.getLeft();
      float top = y + child.getTop();
      Renderer renderer =
          child instanceof IRendererHost ? ((IRendererHost) child).getRenderer() : null;
      if (renderer != null && renderer.mParentSign == mSign) {
        renderer.publishIsOnTree(true);
        if (BuildConfig.enable_web_positioning) {
          left -= renderer.mScrollDx;
          top -= renderer.mScrollDy;
        }
        renderer.mPlatformRendererContext.publishLayoutPosition(
            renderer.mSign, left, top + (child == translatedChild ? translationY : 0));
      } else if (renderer == null && child instanceof ViewGroup) {
        publishChildPositions((ViewGroup) child,
            left + child.getTranslationX() - child.getScrollX(),
            top + child.getTranslationY() - child.getScrollY(), translatedChild, translationY);
      }
    }
  }

  // Opt-in containers use native wrapper order rather than logical child order.
  public void publishChildDrawingOrder() {
    if (mRenderHost != null && mRenderHost.getView() instanceof ViewGroup) {
      mPublishesChildDrawingOrder = true;
      publishChildDrawingOrder((ViewGroup) mRenderHost.getView(), 0);
    }
  }

  private int publishChildDrawingOrder(ViewGroup parent, int order) {
    ArrayList<View> children = new ArrayList<>(parent.getChildCount());
    for (int i = 0; i < parent.getChildCount(); i++) {
      children.add(parent.getChildAt(i));
    }
    // Equal-Z children retain their native insertion order.
    Collections.sort(
        children, (left, right) -> Float.compare(ViewCompat.getZ(left), ViewCompat.getZ(right)));
    for (View child : children) {
      Renderer renderer =
          child instanceof IRendererHost ? ((IRendererHost) child).getRenderer() : null;
      if (renderer != null && renderer.mParentSign == mSign) {
        renderer.publishSiblingOrder(order++);
      } else if (renderer == null && child instanceof ViewGroup) {
        order = publishChildDrawingOrder((ViewGroup) child, order);
      }
    }
    return order;
  }

  private boolean isScrollContainer() {
    return mRenderHost != null
        && (mRenderHost.isRendererHostScrollContainer() || mUIHost instanceof UIListContainer
            || (mUIHost != null && mUIHost.isScrollable()));
  }

  void publishHostScrollOffset() {
    // Detached children restore their offset when the native parent reattaches them.
    if (mNeedsTreeStateRestore) {
      return;
    }
    if (mRenderHost instanceof AndroidScrollView) {
      AndroidScrollView view = (AndroidScrollView) mRenderHost;
      publishScrollOffset(view.getRealScrollX(), view.getRealScrollY());
    } else if (isScrollContainer()) {
      publishScrollOffset(
          mRenderHost.getRendererHostScrollX(), mRenderHost.getRendererHostScrollY());
    }
  }

  public void publishScrollOffset(float x, float y) {
    mPlatformRendererContext.publishScrollOffset(mSign, x, y);
  }

  public void publishViewTransform(boolean enabled) {
    if (!enabled) {
      if (mViewTransform != null) {
        mViewTransform = null;
        mViewTransformValues = null;
        mPlatformRendererContext.publishViewTransform(mSign, null);
      }
      return;
    }
    View view = mRenderHost != null ? mRenderHost.getView() : null;
    if (view == null) {
      return;
    }
    if (mViewTransform == null) {
      mViewTransform = new Matrix();
      // Row-major 3x3 matrix followed by the untransformed host width/height.
      mViewTransformValues = new float[11];
    }
    mViewTransform.set(view.getMatrix());
    if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q) {
      Matrix animation = view.getAnimationMatrix();
      if (animation != null) {
        // Android draws the property transform inside the animation (CSS) matrix.
        mViewTransform.postConcat(animation);
      }
    }
    mViewTransform.getValues(mViewTransformValues);
    mViewTransformValues[9] = view.getWidth();
    mViewTransformValues[10] = view.getHeight();
    mPlatformRendererContext.publishViewTransform(mSign, mViewTransformValues);
  }

  public void publishStickyOffset(float x, float y, boolean sticky) {
    if (!sticky && !mHasStickyPosition) {
      return;
    }
    mHasStickyPosition = sticky;
    mPlatformRendererContext.publishStickyOffset(mSign, x, y, sticky);
  }

  public void publishSiblingOrder(int order) {
    if (mSiblingOrder != order) {
      mSiblingOrder = order;
      mPlatformRendererContext.publishSiblingOrder(mSign, order);
    }
  }

  public void publishIsOnTree(boolean isOnTree) {
    boolean restore = isOnTree && mNeedsTreeStateRestore;
    mNeedsTreeStateRestore = !isOnTree;
    if (!isOnTree) {
      mViewTransform = null;
      mViewTransformValues = null;
      mHasStickyPosition = false;
      mSiblingOrder = -1;
    }
    mPlatformRendererContext.publishIsOnTree(mSign, isOnTree);
    if (restore) {
      publishHostScrollOffset();
    }
  }

  void onRemoveFromParent() {
    mParentSign = -1;
    publishViewTransform(false);
    if (mSiblingOrder != -1) {
      // Drawing ranks belong to the old native parent, not the new container.
      publishIsOnTree(false);
    }
  }

  public Point getRenderOffset() {
    return mRenderOffset;
  }

  public Rect getLynxFrame() {
    return mLynxFrame;
  }

  public Renderer(@NonNull PlatformRendererContext platformRendererContext, int sign) {
    mPlatformRendererContext = platformRendererContext;
    mSign = sign;
    LynxContext context = platformRendererContext.getLynxContext();
    mNativeInteractionEnabled = context != null && context.getEnableNativeInteraction();
  }

  void setRenderHost(IRendererHost renderHost) {
    mRenderHost = renderHost;
  }

  public IRendererHost getRendererHost() {
    return mRenderHost;
  }

  public com.lynx.tasm.behavior.LynxContext getLynxContext() {
    return mPlatformRendererContext.getLynxContext();
  }

  int getSign() {
    return mSign;
  }

  public LynxBaseUI getUIHost() {
    return mUIHost;
  }

  public void setUIHost(LynxBaseUI uiHost) {
    mUIHost = uiHost;
  }

  public void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    // TODO(linxs): Rename this to performMeasureChildren and remove the unused measure
    // spec parameters, since this method only measures renderer host children.
    if (mRenderHost == null) {
      return;
    }
    ViewGroup viewGroup = mRenderHost.getRendererChildViewGroup();
    if (viewGroup == null) {
      return;
    }
    for (int i = 0; i < viewGroup.getChildCount(); i++) {
      View child = viewGroup.getChildAt(i);
      if (child instanceof IRendererHost) {
        Renderer childRenderer = ((IRendererHost) child).getRenderer();
        if (childRenderer == null) {
          continue;
        }
        Rect childFrame = childRenderer.getLynxFrame();
        child.measure(
            View.MeasureSpec.makeMeasureSpec(childFrame.width(), View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(childFrame.height(), View.MeasureSpec.EXACTLY));
      }
    }
  }

  public void onLayout(boolean changed, int l, int t, int r, int b) {
    // TODO(linxs): Rename this to performLayoutChildren, since this method only lays out
    // renderer host children.
    if (mRenderHost == null) {
      return;
    }
    ViewGroup viewGroup = mRenderHost.getRendererChildViewGroup();
    if (viewGroup == null) {
      return;
    }
    for (int i = 0; i < viewGroup.getChildCount(); i++) {
      View child = viewGroup.getChildAt(i);
      if (child instanceof IRendererHost) {
        Renderer childRenderer = ((IRendererHost) child).getRenderer();
        if (childRenderer == null) {
          continue;
        }
        Rect childFrame = childRenderer.getLynxFrame();
        int dx = BuildConfig.enable_web_positioning ? childRenderer.mScrollDx : 0;
        int dy = BuildConfig.enable_web_positioning ? childRenderer.mScrollDy : 0;
        child.layout(childFrame.left + dx, childFrame.top + dy, childFrame.right + dx,
            childFrame.bottom + dy);
        if (childRenderer.mNeedsTreeStateRestore && childRenderer.mParentSign == mSign
            && child.getParent() == viewGroup) {
          childRenderer.publishIsOnTree(true);
        }
        if (mUIHost instanceof UIListContainer) {
          // Sticky translation and CSS transforms are published/applied separately.
          childRenderer.mPlatformRendererContext.publishLayoutPosition(
              childRenderer.mSign, child.getLeft() - dx, child.getTop() - dy);
        }
      }
    }
  }

  public void onDraw(Canvas canvas) {
    mOpacityLayerSaveCount = 0;
    mHasDrawCallbacks = true;
    prepareDisplayList();
    if (BuildConfig.enable_web_positioning) {
      mDisplayListApplier.setDecorationScrollClip(
          mScrollClip != null && mScrollClip.decorationsOnly ? mScrollClip : null);
      if (mScrollClip != null && !mScrollClip.decorationsOnly
          && mScrollClip.needsCanvas(mRenderHost.getView())) {
        mScrollClip.saveCount = canvas.save();
        mScrollClip.clipCanvas(canvas, mRenderHost.getView());
      }
    }
    mDisplayListApplier.reset();
    updateOpacityLayer();
    if (mNeedsOutsetOpacityLayer) {
      mOpacityLayerSaveCount =
          canvas.saveLayerAlpha(mOpacityLayerBounds, (int) (mOpacity * 255), Canvas.ALL_SAVE_FLAG);
    }
  }

  void applyOpacity(float opacity) {
    boolean opacityChanged = mOpacity != opacity;
    boolean wasUsingLayer = mNeedsOutsetOpacityLayer;
    mOpacity = opacity;
    updateOpacityLayer();
    if ((opacityChanged && mNeedsOutsetOpacityLayer) || wasUsingLayer != mNeedsOutsetOpacityLayer) {
      mRenderHost.invalidateForRenderer();
    }
  }

  float getOpacity() {
    return mNeedsOutsetOpacityLayer ? mOpacity : mRenderHost.getView().getAlpha();
  }

  private void updateOpacityLayer() {
    View view = mRenderHost != null ? mRenderHost.getView() : null;
    if (view == null) {
      return;
    }
    mNeedsOutsetOpacityLayer = false;
    if (mHasDrawCallbacks && mOpacity < 1f) {
      prepareDisplayList();
      if (mOpacityLayerBounds == null) {
        mOpacityLayerBounds = new RectF();
      }
      mOpacityLayerBounds.set(0, 0, mLynxFrame.width(), mLynxFrame.height());
      mDisplayListApplier.includeRootShadowBounds(mOpacityLayerBounds);
      if (BuildConfig.enable_web_positioning && mDisplayListApplier.rootSplitsScrollClip()) {
        // Fixed children can paint on either side of the scrolled group.
        // A null layer bound on a recording canvas still clips to the host.
        View root = view.getRootView();
        mOpacityLayerBounds.inset(-root.getWidth(), -root.getHeight());
      }
      mNeedsOutsetOpacityLayer = mOpacityLayerBounds.left < 0 || mOpacityLayerBounds.top < 0
          || mOpacityLayerBounds.right > mLynxFrame.width()
          || mOpacityLayerBounds.bottom > mLynxFrame.height();
    }
    // Android's automatic alpha layer clips to the View bounds. Composite
    // overflowing shadows and split scroll groups in the draw callbacks.
    // Other hosts keep the RenderNode alpha fast path.
    float viewAlpha = mNeedsOutsetOpacityLayer && mOpacity > 0f ? 1f : mOpacity;
    if (view.getAlpha() != viewAlpha) {
      view.setAlpha(viewAlpha);
    }
  }

  private void prepareDisplayList() {
    if (mRepaintType == REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW) {
      mDisplayListItemsBuffer = mPlatformRendererContext.getDisplayListItemsBuffer(mSign);
      mDisplayListDataBuffer = mPlatformRendererContext.getDisplayListDataBuffer(mSign);
    }
    if (mDisplayListApplier == null) {
      mDisplayListApplier = new DisplayListApplier(
          mDisplayListItemsBuffer, mDisplayListDataBuffer, mPlatformRendererContext, mRenderHost);
    } else if (mRepaintType == REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW) {
      mDisplayListApplier.setBuffer(mDisplayListItemsBuffer, mDisplayListDataBuffer);
    }
    mRepaintType = REPAINT_TYPE_DRAW_ONLY;
  }

  public void beforeDrawHost(Canvas canvas) {
    if (mDisplayListApplier == null) {
      return;
    }
    mDisplayListApplier.drawTillNextView(canvas, 0, true);
  }

  public void beforeDrawChild(Canvas canvas, View child) {
    if (mDisplayListApplier == null) {
      canvas.save();
      return;
    }
    mDisplayListApplier.drawTillNextView(canvas);
    canvas.save();
    if (child instanceof IRendererHost) {
      IRendererHost childHost = (IRendererHost) child;
      Renderer childRenderer = childHost.getRenderer();
      if (childRenderer != null) {
        canvas.translate(-childRenderer.getRenderOffset().x, -childRenderer.getRenderOffset().y);
      }
    }
  }

  public void afterDrawChild(Canvas canvas, View child) {
    canvas.restore();
  }

  public void afterDispatchDraw(Canvas canvas) {
    afterDispatchDraw(canvas, 0);
  }

  public void afterDispatchDraw(Canvas canvas, int viewportSaveCount) {
    afterDispatchDraw(canvas, viewportSaveCount, true);
  }

  public void afterDispatchDraw(Canvas canvas, int viewportSaveCount, boolean stopInDrawView) {
    if (mDisplayListApplier == null) {
      if (viewportSaveCount != 0) {
        canvas.restoreToCount(viewportSaveCount);
      }
      return;
    }
    mDisplayListApplier.drawTillNextView(canvas, viewportSaveCount, stopInDrawView);
    mDisplayListApplier.reset();
    if (mOpacityLayerSaveCount != 0) {
      canvas.restoreToCount(mOpacityLayerSaveCount);
      mOpacityLayerSaveCount = 0;
    }
    if (BuildConfig.enable_web_positioning && mScrollClip != null && mScrollClip.saveCount != 0) {
      canvas.restoreToCount(mScrollClip.saveCount);
      mScrollClip.saveCount = 0;
    }
  }

  public void invalidate(int invalidateMask) {
    if (getRendererHost() == null) {
      return;
    }
    if ((invalidateMask & INVALIDATE_DISPLAY_LIST) != 0) {
      mRepaintType = REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW;
      updateOpacityLayer();
    }
    mRenderHost.invalidateForRenderer();
    if ((invalidateMask & INVALIDATE_PARENT) != 0 && mRenderHost.getView() != null
        && mRenderHost.getView().getParent() instanceof View) {
      ((View) mRenderHost.getView().getParent()).invalidate();
    }
  }

  public void updateAttributes(PropBundle props) {}

  // Common properties must be applied even when custom renderers do not call super.
  final void applyAttributes(PropBundle props) {
    if (props != null && props.contains(PropsConstants.NATIVE_INTERACTION_ENABLED)) {
      mNativeInteractionEnabled =
          props.getProps().getBoolean(PropsConstants.NATIVE_INTERACTION_ENABLED, false);
    }
    updateAttributes(props);
  }

  /**
   * Returns the current native-interaction-enabled value without changing the host clickable
   * state.
   */
  public boolean isNativeInteractionEnabled() {
    return mNativeInteractionEnabled;
  }

  public void updateExtraData(Object extraData) {}
  public void onDestroy() {
    mParentSign = -1;
    mDisplayListApplier = null;
    mDisplayListItemsBuffer = null;
    mDisplayListDataBuffer = null;
  }

  public void applySubtreeProperties(java.nio.ByteBuffer buffer, int count) {
    IRendererHost rendererHost = getRendererHost();
    if (buffer == null || count <= 0 || rendererHost == null) {
      return;
    }

    // iterate all SubtreeProperty
    for (int i = 0; i < count; i++) {
      // caculate current position in the buffer
      int position = i * SUBTREE_PROPERTY_SIZE;
      buffer.position(position);

      // read type (int)
      int type = buffer.getInt();

      // read data according to the type
      if (type == SUBTREE_OP_TRANSFORM) {
        float[] transform = new float[16];
        for (int j = 0; j < 16; j++) {
          transform[j] = buffer.getFloat();
        }
        IRendererHost parentHost = mSiblingOrder >= 0 && mParentSign >= 0
            ? mPlatformRendererContext.mViewHolder.get(mParentSign)
            : null;
        Renderer parentRenderer = parentHost != null ? parentHost.getRenderer() : null;
        boolean updateOrder = parentRenderer != null && parentRenderer.mPublishesChildDrawingOrder;
        View view = rendererHost.getView();
        float oldZ = updateOrder && view != null ? ViewCompat.getZ(view) : 0;
        rendererHost.applyRendererTransform(transform);
        if (mViewTransform != null) {
          publishViewTransform(true);
        }
        if (updateOrder && view != null && oldZ != ViewCompat.getZ(view)) {
          parentRenderer.publishChildDrawingOrder();
        }
      } else if (type == SUBTREE_OP_OPACITY) {
        float opacity = buffer.getFloat();
        rendererHost.applyRendererOpacity(opacity);
      } else if (type == SUBTREE_OP_FILTER) {
        int filterType = buffer.getInt();
        float amount = buffer.getFloat();
        rendererHost.applyRendererHostFilter(filterType, amount);
      }
    }
  }

  public static Matrix createTransformMatrix(float[] transform) {
    Matrix matrix = new Matrix();
    float[] values = new float[9];
    // C++ Matrix44 is column-major: [m00, m10, m20, m30, m01, m11, m21, m31, m02, m12, m22, m32,
    // m03, m13, m23, m33] Android Matrix.setValues expects row-major: [scaleX, skewX, transX,
    // skewY, scaleY, transY, persp0, persp1, persp2]
    values[0] = transform[0]; // m00 -> scaleX
    values[1] = transform[4]; // m01 -> skewX
    values[2] = transform[12]; // m03 -> transX
    values[3] = transform[1]; // m10 -> skewY
    values[4] = transform[5]; // m11 -> scaleY
    values[5] = transform[13]; // m13 -> transY
    values[6] = transform[3]; // m30 -> persp0
    values[7] = transform[7]; // m31 -> persp1
    values[8] = transform[15]; // m33 -> persp2
    matrix.setValues(values);
    return matrix;
  }
}

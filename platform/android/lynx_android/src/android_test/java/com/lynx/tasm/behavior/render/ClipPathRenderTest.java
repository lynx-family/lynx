// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyInt;
import static org.mockito.ArgumentMatchers.eq;
import static org.mockito.Mockito.clearInvocations;
import static org.mockito.Mockito.doAnswer;
import static org.mockito.Mockito.doCallRealMethod;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.times;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import android.app.Application;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.View;
import androidx.test.annotation.UiThreadTest;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.LynxEnv;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class ClipPathRenderTest {
  private static final int SIGN = 812;
  private static final int DETACHED_SIGN = SIGN + 100;
  private static final int CLIP = NativeDisplayListBuilder.PATH_CLIP;
  private static final int OWNER = NativeDisplayListBuilder.PATH_OWNER_CLIP;
  private final ArrayList<NativeDisplayListBuilder> mLists = new ArrayList<>();
  private Context mApp;
  private PlatformRendererContext mContext;
  private IRendererHost mHost;
  private View mHostView;
  private Renderer mRenderer;
  private NativeDisplayListBuilder mPathContext;

  @Before
  public void setUp() {
    mApp = InstrumentationRegistry.getInstrumentation().getTargetContext().getApplicationContext();
    LynxEnv.inst().init((Application) mApp, null, null, null, null);
    NativeDisplayListBuilder.ensureRegistered();
    mContext = mock(PlatformRendererContext.class);
    doCallRealMethod().when(mContext).getPath(eq(DETACHED_SIGN), anyInt(), anyInt());
    mHost = mock(IRendererHost.class);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      mPathContext = new NativeDisplayListBuilder();
      setField(mContext, "mNativePtr", mPathContext.createRendererContext(mContext, SIGN + 1));
      mHostView = new View(mApp);
      mHostView.layout(0, 0, 100, 100);
      when(mHost.getView()).thenReturn(mHostView);
    });
  }

  @After
  public void tearDown() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      if (mRenderer != null) {
        mRenderer.onDestroy();
      }
      setField(mContext, "mNativePtr", 0L);
      for (int i = mLists.size() - 1; i >= 0; i--) {
        mLists.get(i).close();
      }
      mLists.clear();
      mPathContext.close();
    });
  }

  private NativeDisplayListBuilder list() {
    NativeDisplayListBuilder list = new NativeDisplayListBuilder().usePathContext(mPathContext);
    mLists.add(list);
    return list;
  }

  private Path getPathObject(NativeDisplayListBuilder source, int index, int rule) {
    doAnswer(call -> source.getPathKey(call.getArgument(1)))
        .when(mContext)
        .getPathKey(eq(DETACHED_SIGN), anyInt());
    doAnswer(call -> source.getPathBytes(call.getArgument(1)))
        .when(mContext)
        .loadPathBytes(eq(DETACHED_SIGN), anyInt());
    return mContext.getPath(DETACHED_SIGN, index, rule);
  }

  private static Object field(Object object, String name) {
    try {
      Class<?> owner = object instanceof PlatformRendererContext ? PlatformRendererContext.class
                                                                 : object.getClass();
      Field field = owner.getDeclaredField(name);
      field.setAccessible(true);
      return field.get(object);
    } catch (ReflectiveOperationException error) {
      throw new AssertionError(error);
    }
  }

  private static void setField(Object object, String name, Object value) {
    try {
      Field field = PlatformRendererContext.class.getDeclaredField(name);
      field.setAccessible(true);
      field.set(object, value);
    } catch (ReflectiveOperationException error) {
      throw new AssertionError(error);
    }
  }

  private DisplayListApplier applier(NativeDisplayListBuilder list) {
    doAnswer(call -> getPathObject(list, call.getArgument(1), call.getArgument(2)))
        .when(mContext)
        .getPath(eq(SIGN), anyInt(), anyInt());
    DisplayListApplier applier =
        new DisplayListApplier(list.toItemsBuffer(), list.toDataBuffer(), mContext, mHost);
    applier.setOwnerSign(SIGN);
    return applier;
  }

  private static Bitmap draw(Path path) {
    Bitmap bitmap = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    Paint paint = new Paint();
    paint.setColor(Color.RED);
    Canvas canvas = new Canvas(bitmap);
    canvas.clipPath(path);
    canvas.drawRect(0, 0, 100, 100, paint);
    return bitmap;
  }

  private static RectF bounds(Path path) {
    RectF bounds = new RectF();
    path.computeBounds(bounds, true);
    return bounds;
  }

  private NativeDisplayListBuilder rendererState() {
    mRenderer = new Renderer(mContext, SIGN);
    mRenderer.setRenderHost(mHost);
    mRenderer.setLynxFrame(false, 0, 0, 100, 100, 0, 0);
    NativeDisplayListBuilder state = list();
    setField(mContext, "mNativePtr", state.createRendererContext(mContext, SIGN));
    doCallRealMethod().when(mContext).getDisplayListItemsBuffer(SIGN);
    doCallRealMethod().when(mContext).getDisplayListDataBuffer(SIGN);
    doCallRealMethod().when(mContext).getPathKey(eq(SIGN), anyInt());
    doCallRealMethod().when(mContext).loadPathBytes(eq(SIGN), anyInt());
    doCallRealMethod().when(mContext).getPath(eq(SIGN), anyInt(), anyInt());
    doCallRealMethod().when(mContext).getOwnerClipPath(eq(SIGN), anyInt());
    doAnswer(call -> {
      ByteBuffer properties = call.getArgument(1);
      properties.order(ByteOrder.nativeOrder());
      mRenderer.applySubtreeProperties(properties, call.getArgument(2));
      return null;
    })
        .when(mContext)
        .updatePlatformRendererSubtreeProperties(eq(SIGN), any(), anyInt());
    return state;
  }

  private Bitmap drawNativeHost() {
    Bitmap bitmap = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(bitmap);
    // Match Android View.draw(Canvas), which translates only by the host View's own scroll.
    int scrollX = mHostView.getScrollX();
    int scrollY = mHostView.getScrollY();
    int count = canvas.getSaveCount();
    canvas.translate(-scrollX, -scrollY);
    mRenderer.onDraw(canvas);
    mRenderer.beforeDrawHost(canvas);
    View child = new View(mApp);
    child.layout(0, 0, 100, 100);
    child.setBackgroundColor(Color.GREEN);
    canvas.save();
    canvas.translate(scrollX, scrollY);
    child.draw(canvas);
    canvas.restore();
    mRenderer.afterDispatchDraw(canvas);
    canvas.translate(scrollX, scrollY);
    assertEquals(count, canvas.getSaveCount());
    return bitmap;
  }

  @Test
  @UiThreadTest
  public void displayListBuffersStayDirectAndZeroPathSkipsPathLookup() {
    NativeDisplayListBuilder state = rendererState();
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .recordBox(0, 0, 100, 100)
        .fill(Color.RED, 0)
        .linearGradient(new int[] {Color.RED, Color.RED}, new float[] {0, 1}, 0, 0, 0, 0, 90)
        .end()
        .installIntoRenderer(state);
    ByteBuffer itemsWithoutPaths = mContext.getDisplayListItemsBuffer(SIGN);
    ByteBuffer dataWithoutPaths = mContext.getDisplayListDataBuffer(SIGN);
    assertNotNull(itemsWithoutPaths);
    assertTrue(itemsWithoutPaths.isDirect());
    assertTrue(itemsWithoutPaths.isReadOnly());
    assertNotNull(dataWithoutPaths);
    assertTrue(dataWithoutPaths.isDirect());
    assertTrue(dataWithoutPaths.isReadOnly());
    clearInvocations(mContext);
    DisplayListApplier noPathApplier =
        new DisplayListApplier(itemsWithoutPaths, dataWithoutPaths, mContext, mHost);
    noPathApplier.setOwnerSign(SIGN);
    noPathApplier.drawTillNextView(
        new Canvas(Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888)));
    verify(mContext, never()).getPath(anyInt(), anyInt(), anyInt());
    assertNull(field(noPathApplier, "mPaths"));

    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(CLIP, 30, 30, 1, 40, 40)
        .recordBox(0, 0, 100, 100)
        .fill(Color.BLUE, 0)
        .end()
        .installIntoRenderer(state);
    ByteBuffer itemsWithPaths = mContext.getDisplayListItemsBuffer(SIGN);
    ByteBuffer dataWithPaths = mContext.getDisplayListDataBuffer(SIGN);
    assertNotNull(itemsWithPaths);
    assertTrue(itemsWithPaths.isDirect());
    assertTrue(itemsWithPaths.isReadOnly());
    DisplayListApplier pathApplier =
        new DisplayListApplier(itemsWithPaths, dataWithPaths, mContext, mHost);
    pathApplier.setOwnerSign(SIGN);
    Bitmap frame1 = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    pathApplier.drawTillNextView(new Canvas(frame1));
    assertEquals(Color.BLUE, frame1.getPixel(45, 45));
    assertEquals(Color.TRANSPARENT, frame1.getPixel(15, 15));
    verify(mContext, times(1)).getPath(SIGN, 0, 1);

    // Subsequent redraws reuse DisplayListApplier's resolved cache without querying context again.
    pathApplier.reset();
    Bitmap frame2 = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    pathApplier.drawTillNextView(new Canvas(frame2));
    assertEquals(Color.BLUE, frame2.getPixel(45, 45));
    verify(mContext, times(1)).getPath(SIGN, 0, 1);
  }

  @Test
  @UiThreadTest
  public void scopedClipPlacementAndSiblingRestoration() {
    NativeDisplayListBuilder list = list()
                                        .begin(0, 0, 0, 0, 100, 100)
                                        .begin(1, 0, 5, 7, 100, 100)
                                        .rectPath(CLIP, 10, 12, 0, 3, 4)
                                        .recordBox(0, 0, 100, 100)
                                        .fill(Color.RED, 0)
                                        .end()
                                        .recordBox(50, 50, 10, 10)
                                        .fill(Color.BLUE, 1)
                                        .end();
    Bitmap bitmap = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(bitmap);
    int count = canvas.getSaveCount();
    applier(list).drawTillNextView(canvas);
    assertEquals(count, canvas.getSaveCount());
    assertEquals(Color.RED, bitmap.getPixel(10, 15));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(5, 5));
    assertEquals(Color.BLUE, bitmap.getPixel(55, 55));
  }

  @Test
  @UiThreadTest
  public void scopedClipCoversNativeChildAndRestoresForSibling() {
    NativeDisplayListBuilder source = list()
                                          .begin(SIGN, 0, 0, 0, 100, 100)
                                          .rectPath(CLIP, 20, 20, 0, 10, 10)
                                          .drawView(22, 0, 0)
                                          .end();
    when(mContext.getDisplayListItemsBuffer(SIGN)).thenReturn(source.toItemsBuffer());
    when(mContext.getDisplayListDataBuffer(SIGN)).thenReturn(source.toDataBuffer());
    doAnswer(call -> getPathObject(source, call.getArgument(1), call.getArgument(2)))
        .when(mContext)
        .getPath(eq(SIGN), anyInt(), anyInt());
    mRenderer = new Renderer(mContext, SIGN);
    mRenderer.setRenderHost(mHost);
    View child = new View(mApp);
    child.layout(0, 0, 100, 100);
    child.setBackgroundColor(Color.GREEN);
    Bitmap bitmap = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(bitmap);
    int count = canvas.getSaveCount();
    mRenderer.onDraw(canvas);
    mRenderer.beforeDrawChild(canvas, child);
    child.draw(canvas);
    mRenderer.afterDrawChild(canvas, child);
    mRenderer.afterDispatchDraw(canvas);
    assertEquals(count, canvas.getSaveCount());
    assertEquals(Color.GREEN, bitmap.getPixel(20, 20));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(50, 50));
    Paint paint = new Paint();
    paint.setColor(Color.BLUE);
    canvas.drawRect(50, 50, 60, 60, paint);
    assertEquals(Color.BLUE, bitmap.getPixel(55, 55));
  }

  @Test
  @UiThreadTest
  public void scopedClipNonFiniteOffsetFailsClosedWithoutCorruptingCanvas() {
    for (float badOffset : new float[] {Float.NaN, Float.POSITIVE_INFINITY}) {
      NativeDisplayListBuilder source = list()
                                            .begin(0, 0, 0, 0, 100, 100)
                                            .begin(1, 0, 0, 0, 100, 100)
                                            .rectPath(CLIP, 30, 30, 0, badOffset, 5f)
                                            .recordBox(0, 0, 100, 100)
                                            .fill(Color.RED, 0)
                                            .end()
                                            .recordBox(50, 50, 15, 15)
                                            .fill(Color.BLUE, 1)
                                            .end();
      Bitmap bitmap = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
      Canvas canvas = new Canvas(bitmap);
      int count = canvas.getSaveCount();
      applier(source).drawTillNextView(canvas);
      assertEquals(count, canvas.getSaveCount());
      assertEquals(Color.TRANSPARENT, bitmap.getPixel(10, 10));
      assertEquals(Color.BLUE, bitmap.getPixel(55, 55));
    }
  }

  @Test
  @UiThreadTest
  @SuppressWarnings("unchecked")
  public void ownerUpdatesUseNewPropertyTableAndRetainContent() {
    NativeDisplayListBuilder state = rendererState();
    NativeDisplayListBuilder initial = list()
                                           .begin(SIGN, 0, 0, 0, 100, 100)
                                           .rectPath(OWNER, 20, 20, 0, 0, 0)
                                           .rectPath(CLIP, 100, 100, 0, 0, 0)
                                           .recordBox(0, 0, 100, 100)
                                           .fill(Color.RED, 0)
                                           .end();
    Path oldClip = getPathObject(initial, 0, 0);
    Path contentClip = getPathObject(initial, 1, 0);
    initial.installIntoRenderer(state);
    Bitmap first = drawNativeHost();
    assertEquals(Color.GREEN, first.getPixel(10, 10));
    assertEquals(Color.TRANSPARENT, first.getPixel(50, 10));
    Object content = field(mRenderer, "mDisplayListItemsBuffer");
    SparseArray<Path> contentPaths =
        (SparseArray<Path>) field(field(mRenderer, "mDisplayListApplier"), "mPaths");
    assertNotNull(contentPaths);
    assertSame(contentClip, contentPaths.get((1 << 1) | 0));
    NativeDisplayListBuilder update = list().rectPath(OWNER, 20, 20, 1, 40, 0);
    Path newClip = getPathObject(update, 0, 1);
    update.installIntoRenderer(state);
    update.close();
    assertSame(newClip, mContext.getOwnerClipPath(SIGN, 1));
    assertNotSame(oldClip, newClip);
    Bitmap second = drawNativeHost();
    assertEquals(Color.TRANSPARENT, second.getPixel(10, 10));
    assertEquals(Color.GREEN, second.getPixel(50, 10));
    assertSame(content, field(mRenderer, "mDisplayListItemsBuffer"));
    assertSame(contentPaths, field(field(mRenderer, "mDisplayListApplier"), "mPaths"));
    list().clearOwnerClip().installIntoRenderer(state);
    Bitmap cleared = drawNativeHost();
    assertEquals(Color.GREEN, cleared.getPixel(10, 10));
    assertEquals(Color.GREEN, cleared.getPixel(50, 10));
    assertSame(content, field(mRenderer, "mDisplayListItemsBuffer"));
    assertSame(contentPaths, field(field(mRenderer, "mDisplayListApplier"), "mPaths"));
    verify(mContext, times(1)).getDisplayListItemsBuffer(SIGN);
    verify(mContext, times(1)).getDisplayListDataBuffer(SIGN);
    assertEquals(Path.FillType.WINDING, oldClip.getFillType());
    assertEquals(Color.RED, draw(oldClip).getPixel(10, 10));
  }

  @Test
  @UiThreadTest
  public void multipleOwnerClipPropertiesInOneBatchResolveOnlyFinalClip() {
    NativeDisplayListBuilder state = rendererState();
    clearInvocations(mContext, mHost);
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 10, 10, 0, 0, 0)
        .rectPath(OWNER, 20, 20, 1, 40, 40)
        .end()
        .installIntoRenderer(state);
    verify(mContext, times(1)).getOwnerClipPath(SIGN, 1);
    verify(mHost, times(1)).invalidateForRenderer();
    Bitmap bitmap = drawNativeHost();
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(5, 5));
    assertEquals(Color.GREEN, bitmap.getPixel(50, 50));
  }

  @Test
  @UiThreadTest
  public void noopClearAndUnchangedOwnerClipDoNotInvalidate() {
    NativeDisplayListBuilder state = rendererState();
    clearInvocations(mContext, mHost);
    list().clearOwnerClip().installIntoRenderer(state);
    verify(mHost, never()).invalidateForRenderer();

    NativeDisplayListBuilder reuseSource = list().rectPath(OWNER, 20, 20, 0, 10, 15);
    list().reusePath(reuseSource, 0, OWNER, 0, 10, 15).installIntoRenderer(state);
    verify(mHost, times(1)).invalidateForRenderer();

    clearInvocations(mHost);
    list().reusePath(reuseSource, 0, OWNER, 0, 10, 15).installIntoRenderer(state);
    verify(mHost, never()).invalidateForRenderer();

    list().reusePath(reuseSource, 0, OWNER, 0, 30, 15).installIntoRenderer(state);
    verify(mHost, times(1)).invalidateForRenderer();

    clearInvocations(mHost);
    list().clearOwnerClip().installIntoRenderer(state);
    verify(mHost, times(1)).invalidateForRenderer();
    assertEquals(0f, (Float) field(mRenderer, "mOwnerClipX"), 0f);
    assertEquals(0f, (Float) field(mRenderer, "mOwnerClipY"), 0f);

    clearInvocations(mHost);
    list().clearOwnerClip().installIntoRenderer(state);
    verify(mHost, never()).invalidateForRenderer();
  }

  @Test
  @UiThreadTest
  public void ownerPlacementIgnoresRenderOffsetAndAnchorsToHostViewScroll() {
    NativeDisplayListBuilder state = rendererState();
    mRenderer.setLynxFrame(false, 0, 0, 100, 100, 7, 9);
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 20, 20, 0, 20, 20)
        .end()
        .installIntoRenderer(state);
    Path path = mContext.getOwnerClipPath(SIGN, 0);
    Bitmap unScrolled = drawNativeHost();
    assertEquals(Color.TRANSPARENT, unScrolled.getPixel(15, 15));
    assertEquals(Color.GREEN, unScrolled.getPixel(25, 25));
    assertEquals(Color.GREEN, unScrolled.getPixel(35, 35));
    assertEquals(Color.TRANSPARENT, unScrolled.getPixel(45, 45));
    assertEquals(new RectF(0, 0, 20, 20), bounds(path));

    mHostView.scrollTo(15, 25);
    Bitmap scrolled = drawNativeHost();
    assertEquals(Color.TRANSPARENT, scrolled.getPixel(15, 15));
    assertEquals(Color.GREEN, scrolled.getPixel(25, 25));
    assertEquals(Color.GREEN, scrolled.getPixel(35, 35));
    assertEquals(Color.TRANSPARENT, scrolled.getPixel(45, 45));
  }

  @Test
  @UiThreadTest
  public void ownerPlacementIgnoresInnerScrollContainerOffset() {
    NativeDisplayListBuilder state = rendererState();
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 20, 20, 0, 20, 20)
        .end()
        .installIntoRenderer(state);
    mHostView.scrollTo(0, 0);
    // Simulate SwiperView, where getRendererHostScrollX/Y reflects an inner ViewPager rather
    // than the drawing host View's own scroll offset.
    when(mHost.getRendererHostScrollX()).thenReturn(200);
    when(mHost.getRendererHostScrollY()).thenReturn(300);
    Bitmap bitmap = drawNativeHost();
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(15, 15));
    assertEquals(Color.GREEN, bitmap.getPixel(25, 25));
    assertEquals(Color.GREEN, bitmap.getPixel(35, 35));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(45, 45));
  }

  @Test
  @UiThreadTest
  public void destroyDuringDrawStillRestoresOwnerClip() {
    NativeDisplayListBuilder state = rendererState();
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 20, 20, 0, 12, 18)
        .end()
        .installIntoRenderer(state);
    Canvas canvas = new Canvas(Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888));
    int count = canvas.getSaveCount();
    mRenderer.onDraw(canvas);
    mRenderer.beforeDrawHost(canvas);
    mRenderer.onDestroy();
    mRenderer.afterDispatchDraw(canvas);
    assertEquals(count, canvas.getSaveCount());
    assertEquals(0f, (Float) field(mRenderer, "mOwnerClipX"), 0f);
    assertEquals(0f, (Float) field(mRenderer, "mOwnerClipY"), 0f);
  }

  @Test
  @UiThreadTest
  public void invalidOwnerClipDoesNotClearTheLayerClip() {
    NativeDisplayListBuilder state = rendererState();
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 20, 20, 0, 0, 0)
        .end()
        .installIntoRenderer(state);
    assertEquals(Color.GREEN, drawNativeHost().getPixel(10, 10));
    list().svgPath(OWNER, "M0 0L10", 1, 0, 0, 0).installIntoRenderer(state);
    assertNull(mContext.getOwnerClipPath(SIGN, 0));
    Bitmap bitmap = drawNativeHost();
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(10, 10));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(50, 50));
  }

  @Test
  @UiThreadTest
  public void ownerClipComposesWithOutsetOpacityLayer() {
    NativeDisplayListBuilder state = rendererState();
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .rectPath(OWNER, 40, 40, 0, 10, 10)
        .recordBox(0, 0, 100, 100)
        .fill(Color.RED, 0)
        .recordBox(-20, -10, 100, 100)
        .boxShadow(1, 0, Color.BLUE, 0f, 0)
        .end()
        .installIntoRenderer(state);
    mRenderer.applyOpacity(0.5f);
    Bitmap bitmap = drawNativeHost();
    assertTrue((Boolean) field(mRenderer, "mNeedsOutsetOpacityLayer"));
    int insideAlpha = Color.alpha(bitmap.getPixel(25, 25));
    assertTrue("Expected semi-transparent pixel, got alpha " + insideAlpha,
        insideAlpha > 0 && insideAlpha < 255);
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(5, 5));
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(60, 60));
  }

  @Test
  @UiThreadTest
  @SuppressWarnings("unchecked")
  public void nonAndroidSourceOnlyClipPathFailsClosedInApplier() {
    NativeDisplayListBuilder source = list()
                                          .begin(0, 0, 0, 0, 100, 100)
                                          .sourceOnlyRectPath(CLIP, 40, 40, 0, 0, 0)
                                          .recordBox(0, 0, 100, 100)
                                          .fill(Color.RED, 0)
                                          .end();
    DisplayListApplier pathApplier = applier(source);
    Bitmap frame1 = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(frame1);
    int count = canvas.getSaveCount();
    pathApplier.drawTillNextView(canvas);
    assertEquals(count, canvas.getSaveCount());
    assertEquals(Color.TRANSPARENT, frame1.getPixel(20, 20));
    SparseArray<Path> cache = (SparseArray<Path>) field(pathApplier, "mPaths");
    assertNotNull(cache);
    int slot = cache.indexOfKey(0);
    assertTrue(slot >= 0);
    assertNull(cache.valueAt(slot));
    verify(mContext, times(1)).getPath(SIGN, 0, 0);

    // Failed path resolution must stay cached as null without re-querying context.
    pathApplier.reset();
    Bitmap frame2 = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888);
    pathApplier.drawTillNextView(new Canvas(frame2));
    assertEquals(Color.TRANSPARENT, frame2.getPixel(20, 20));
    verify(mContext, times(1)).getPath(SIGN, 0, 0);
  }
}

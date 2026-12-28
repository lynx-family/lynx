// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.ArgumentMatchers.anyInt;
import static org.mockito.ArgumentMatchers.eq;
import static org.mockito.Mockito.doAnswer;
import static org.mockito.Mockito.doCallRealMethod;
import static org.mockito.Mockito.mock;

import android.app.Application;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PathMeasure;
import android.graphics.RectF;
import android.util.LruCache;
import androidx.core.graphics.PathParser;
import androidx.test.annotation.UiThreadTest;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.LynxEnv;
import java.lang.ref.WeakReference;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.concurrent.ConcurrentHashMap;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class PathDataTest {
  private static final int SIGN = 812;
  private static final int CLIP = NativeDisplayListBuilder.PATH_CLIP;
  private final ArrayList<NativeDisplayListBuilder> mLists = new ArrayList<>();
  private Context mApp;
  private PlatformRendererContext mContext;
  private NativeDisplayListBuilder mPathContext;
  private long mPathContextPtr;

  @Before
  public void setUp() {
    mApp = InstrumentationRegistry.getInstrumentation().getTargetContext().getApplicationContext();
    LynxEnv.inst().init((Application) mApp, null, null, null, null);
    NativeDisplayListBuilder.ensureRegistered();
    mContext = mock(PlatformRendererContext.class);
    doCallRealMethod().when(mContext).getPath(anyInt(), anyInt(), anyInt());
    doCallRealMethod().when(mContext).getOwnerClipPath(anyInt(), anyInt());
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      mPathContext = new NativeDisplayListBuilder();
      mPathContextPtr = mPathContext.createRendererContext(mContext, SIGN + 1);
      setField(mContext, "mNativePtr", mPathContextPtr);
    });
  }

  @After
  public void tearDown() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      setField(mContext, "mNativePtr", 0L);
      for (int i = mLists.size() - 1; i >= 0; i--) mLists.get(i).close();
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
        .getPathKey(eq(SIGN), anyInt());
    doAnswer(call -> source.getPathBytes(call.getArgument(1)))
        .when(mContext)
        .loadPathBytes(eq(SIGN), anyInt());
    return mContext.getPath(SIGN, index, rule);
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

  private void prepareContextForDestroy() {
    NativeDisplayListBuilder destroyState = list();
    setField(mContext, "mNativePtr", destroyState.createRendererContext(mContext, SIGN + 2));
    setField(mContext, "mViewHolder", new HashMap<>());
    setField(mContext, "mImageUIMethodTargets", new HashMap<>());
    setField(mContext, "mImageUIMethodSignsByKey", new HashMap<>());
    setField(mContext, "mExtraDatas", new ConcurrentHashMap<>());
    setField(mContext, "mRootView", new WeakReference<>(null));
    doCallRealMethod().when(mContext).destroy();
  }

  @SuppressWarnings("unchecked")
  private LruCache<Long, Object> pathEntries() {
    return (LruCache<Long, Object>) field(mContext, "mPaths");
  }

  private Object onlyPathEntry() {
    LruCache<Long, Object> entries = pathEntries();
    assertNotNull(entries);
    assertEquals(1, entries.size());
    return entries.snapshot().values().iterator().next();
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

  @Test
  @UiThreadTest
  public void primitivesAndRequiredVariantReuseAndLazyCacheInit() {
    assertNull(pathEntries());
    NativeDisplayListBuilder rect = list().rectPath(CLIP, 20, 30, 0, 0, 0);
    assertNull(pathEntries());
    Path path = getPathObject(rect, 0, 0);
    assertNotNull(pathEntries());
    assertEquals(1, pathEntries().size());
    Object entry = onlyPathEntry();
    assertSame(path, field(entry, "mWinding"));
    assertNull(field(entry, "mEvenOdd"));
    assertEquals(new RectF(0, 0, 20, 30), bounds(path));
    assertSame(path, getPathObject(rect, 0, 0));
    assertNull(getPathObject(rect, -1, 0));
    assertNull(getPathObject(rect, 0, 2));
    NativeDisplayListBuilder rounded =
        list().rectPath(CLIP, 20, 30, 0, 0, 0, 10, 10, 2, 2, 3, 3, 4, 4);
    Path round = getPathObject(rounded, 0, 0);
    assertEquals(new RectF(0, 0, 20, 30), bounds(round));
    Bitmap bitmap = draw(round);
    assertEquals(Color.TRANSPARENT, bitmap.getPixel(0, 0));
    assertEquals(Color.RED, bitmap.getPixel(10, 15));
    assertEquals(Color.TRANSPARENT,
        draw(getPathObject(list().rectPath(CLIP, 0, 20, 0, 0, 0), 0, 0)).getPixel(0, 10));
  }

  @Test
  @UiThreadTest
  public void packedCommandsPreserveCurvesAndCloseContinuation() {
    Path path = getPathObject(list().commandPath(CLIP, 0, 0, 0), 0, 0);
    assertEquals(new RectF(0, 0, 50, 40), bounds(path));
    PathMeasure measure = new PathMeasure(path, false);
    assertTrue(measure.isClosed());
    assertTrue(measure.getLength() > 90);
    assertTrue(measure.nextContour());
    assertFalse(measure.isClosed());
    assertEquals(Math.sqrt(50), measure.getLength(), 0.01);
    float[] point = new float[2];
    assertTrue(measure.getPosTan(measure.getLength(), point, null));
    assertArrayEquals(new float[] {5, 5}, point, 0.01f);
    assertTrue(measure.nextContour());
    assertEquals(10, measure.getLength(), 0.01);
    assertFalse(measure.nextContour());
    assertEquals(Color.RED, draw(path).getPixel(10, 15));
  }

  @Test
  @UiThreadTest
  public void svgCompactArcFlagsRelativeCommandsAndScale() {
    Path path = getPathObject(
        list().svgPath(CLIP, "m1e1 1e1 a5 5 0 01 10 0 l0 10 h-10z", 2, 0, 0, 0), 0, 0);
    assertNotNull(path);
    RectF rect = bounds(path);
    assertEquals(20, rect.left, 0.01);
    assertEquals(10, rect.top, 0.01);
    assertEquals(40, rect.right, 0.01);
    assertEquals(40, rect.bottom, 0.01);
    assertEquals(Color.RED, draw(path).getPixel(30, 30));
    assertEquals(Color.TRANSPARENT, draw(path).getPixel(10, 10));
    Path zeroArc =
        getPathObject(list().svgPath(CLIP, "M0 0A0 5 0 0 1 20 0L20 20L0 20Z", 1, 0, 0, 0), 0, 0);
    assertNotNull(zeroArc);
    assertEquals(Color.RED, draw(zeroArc).getPixel(15, 5));
    assertNotNull(
        getPathObject(list().svgPath(CLIP, "m1e2 3 A10 20 45 01-2.5 .3z", 1, 0, 0, 0), 0, 0));
    Path afterClose = getPathObject(
        list().svgPath(CLIP, "M10 10L20 10L20 20Z m25 0 l5 0 l0 5z", 1, 0, 0, 0), 0, 0);
    assertEquals(new RectF(10, 10, 40, 20), bounds(afterClose));
    assertEquals(Color.RED, draw(afterClose).getPixel(38, 11));
    for (String data : new String[] {"M0 0L20 20S-20 20 0 0", "M0 0L20 20T-20 20"}) {
      Path legacy = PathParser.createPathFromPathData(data);
      Path converted = getPathObject(list().svgPath(CLIP, data, 1, 0, 0, 0), 0, 0);
      assertNotNull(converted);
      assertEquals(bounds(legacy), bounds(converted));
    }
  }

  @Test
  @UiThreadTest
  public void svgArcGeometryMatchesLegacyAcrossFlagsRotationAndScale() {
    for (int large = 0; large <= 1; large++) {
      for (int sweep = 0; sweep <= 1; sweep++) {
        for (int rotation : new int[] {0, 37, 90}) {
          for (float scale : new float[] {1, 1.5f}) {
            String data = "M10 20A20 12 " + rotation + " " + large + " " + sweep + " 45 40L10 45Z";
            Path expected = PathParser.createPathFromPathData(data);
            Matrix matrix = new Matrix();
            matrix.setScale(scale, scale);
            expected.transform(matrix);
            Path actual = getPathObject(list().svgPath(CLIP, data, scale, 0, 0, 0), 0, 0);
            assertNotNull(data, actual);
            PathMeasure expectedMeasure = new PathMeasure(expected, false);
            PathMeasure actualMeasure = new PathMeasure(actual, false);
            assertEquals(data, expectedMeasure.getLength(), actualMeasure.getLength(), 0.02);
            float[] expectedPoint = new float[2], actualPoint = new float[2];
            for (int i = 0; i <= 64; i++) {
              assertTrue(expectedMeasure.getPosTan(
                  expectedMeasure.getLength() * i / 64, expectedPoint, null));
              assertTrue(
                  actualMeasure.getPosTan(actualMeasure.getLength() * i / 64, actualPoint, null));
              assertArrayEquals(data, expectedPoint, actualPoint, 0.02f);
            }
            Bitmap expectedClip = draw(expected), actualClip = draw(actual);
            int different = 0;
            for (int y = 0; y < 100; y++) {
              for (int x = 0; x < 100; x++) {
                if (expectedClip.getPixel(x, y) != actualClip.getPixel(x, y))
                  different++;
              }
            }
            assertTrue(data + ": " + different + " clip pixels differ", different <= 8);
          }
        }
      }
    }
  }

  @Test
  @UiThreadTest
  public void fillRuleVariantsNeverMutateExistingPaths() {
    NativeDisplayListBuilder source =
        list().svgPath(CLIP, "M0 0H40V40H0Z M10 10H30V30H10Z", 1, 0, 0, 0);
    Path winding = getPathObject(source, 0, 0);
    Path evenOdd = getPathObject(source, 0, 1);
    assertNotSame(winding, evenOdd);
    assertSame(winding, getPathObject(source, 0, 0));
    assertSame(evenOdd, getPathObject(source, 0, 1));
    assertEquals(Path.FillType.WINDING, winding.getFillType());
    assertEquals(Path.FillType.EVEN_ODD, evenOdd.getFillType());
    assertEquals(Color.RED, draw(winding).getPixel(20, 20));
    assertEquals(Color.TRANSPARENT, draw(evenOdd).getPixel(20, 20));
    assertEquals(Color.RED, draw(winding).getPixel(20, 20));
  }

  @Test
  @UiThreadTest
  public void invalidSvgClipsFailClosedAndCacheFailure() {
    for (String data : new String[] {"M0 0L20 0L20", "L10 10", "M1e100 0", "M3e38 0l3e38 0",
             "M0 0 A1 1 0 2 1 10 10", "M0 0A1 1 0", "M0 0A1 1 0 0", "M0 0Z 1"}) {
      NativeDisplayListBuilder source = list().svgPath(CLIP, data, 1, 0, 0, 0);
      assertNull(data, getPathObject(source, 0, 0));
      assertNull(data, getPathObject(source, 0, 0));
    }
    assertNull(getPathObject(list().svgPath(CLIP, "M3e38 0", 2, 0, 0, 0), 0, 0));
    assertNull(getPathObject(list().svgPath(CLIP, "M0 0H10V10Z", 0, 0, 0, 0), 0, 0));
    assertNull(getPathObject(list().svgPath(CLIP, "M0 0H10V10Z", -1, 0, 0, 0), 0, 0));
    assertNull(getPathObject(list().svgPath(CLIP, "M0 0H10V10Z", Float.NaN, 0, 0, 0), 0, 0));
  }

  @Test
  @UiThreadTest
  public void decodePathRejectsMalformedBinaryPayloads() {
    assertNull(PlatformRendererContext.decodePath(null));
    assertNull(PlatformRendererContext.decodePath(new byte[0]));
    assertNull(PlatformRendererContext.decodePath(new byte[3]));
    ByteBuffer badKind = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    badKind.putInt(99);
    assertNull(PlatformRendererContext.decodePath(badKind.array()));
    ByteBuffer shortRect = ByteBuffer.allocate(16).order(ByteOrder.nativeOrder());
    shortRect.putInt(0);
    assertNull(PlatformRendererContext.decodePath(shortRect.array()));
    ByteBuffer shortRRect = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    shortRRect.putInt(1);
    assertNull(PlatformRendererContext.decodePath(shortRRect.array()));
    ByteBuffer badVerb = ByteBuffer.allocate(16).order(ByteOrder.nativeOrder());
    badVerb.putInt(2).putInt(0).putInt(1).putInt(77);
    assertNull(PlatformRendererContext.decodePath(badVerb.array()));
    ByteBuffer trailingPoints = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    trailingPoints.putInt(2).putInt(1).putInt(0).putFloat(1f).putFloat(2f);
    assertNull(PlatformRendererContext.decodePath(trailingPoints.array()));

    // Non-finite and negative geometry must fail closed.
    ByteBuffer nanRect = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    nanRect.putInt(0).putFloat(Float.NaN).putFloat(0f).putFloat(10f).putFloat(10f);
    assertNull(PlatformRendererContext.decodePath(nanRect.array()));
    ByteBuffer negRect = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    negRect.putInt(0).putFloat(0f).putFloat(0f).putFloat(-5f).putFloat(10f);
    assertNull(PlatformRendererContext.decodePath(negRect.array()));
    ByteBuffer overflowRect = ByteBuffer.allocate(20).order(ByteOrder.nativeOrder());
    overflowRect.putInt(0).putFloat(3e38f).putFloat(0f).putFloat(3e38f).putFloat(10f);
    assertNull(PlatformRendererContext.decodePath(overflowRect.array()));
    ByteBuffer negRadius = ByteBuffer.allocate(52).order(ByteOrder.nativeOrder());
    negRadius.putInt(1).putFloat(0f).putFloat(0f).putFloat(10f).putFloat(10f).putFloat(-1f);
    assertNull(PlatformRendererContext.decodePath(negRadius.array()));
    ByteBuffer infCmd = ByteBuffer.allocate(24).order(ByteOrder.nativeOrder());
    infCmd.putInt(2).putInt(1).putInt(1).putFloat(Float.POSITIVE_INFINITY).putFloat(0f).putInt(0);
    assertNull(PlatformRendererContext.decodePath(infCmd.array()));

    // Commands without an open subpath must fail closed.
    ByteBuffer lineWithoutBegin = ByteBuffer.allocate(24).order(ByteOrder.nativeOrder());
    lineWithoutBegin.putInt(2).putInt(1).putInt(1).putFloat(1f).putFloat(2f).putInt(1);
    assertNull(PlatformRendererContext.decodePath(lineWithoutBegin.array()));
    ByteBuffer closeWithoutBegin = ByteBuffer.allocate(16).order(ByteOrder.nativeOrder());
    closeWithoutBegin.putInt(2).putInt(0).putInt(1).putInt(4);
    assertNull(PlatformRendererContext.decodePath(closeWithoutBegin.array()));
    ByteBuffer endAfterClose = ByteBuffer.allocate(32).order(ByteOrder.nativeOrder());
    endAfterClose.putInt(2)
        .putInt(1)
        .putInt(3)
        .putFloat(0f)
        .putFloat(0f)
        .putInt(0)
        .putInt(4)
        .putInt(5);
    assertNull(PlatformRendererContext.decodePath(endAfterClose.array()));
  }

  @Test
  @UiThreadTest
  public void nonAndroidSourceOnlyPathFailsClosedViaJniAndSkipsCache() {
    NativeDisplayListBuilder state = list();
    setField(mContext, "mNativePtr", state.createRendererContext(mContext, SIGN));
    doCallRealMethod().when(mContext).getPathKey(SIGN, 0);
    doCallRealMethod().when(mContext).loadPathBytes(SIGN, 0);
    list()
        .begin(SIGN, 0, 0, 0, 100, 100)
        .sourceOnlyRectPath(CLIP, 40, 40, 0, 0, 0)
        .end()
        .installIntoRenderer(state);
    assertEquals(0L, mContext.getPathKey(SIGN, 0));
    assertNull(mContext.loadPathBytes(SIGN, 0));
    assertNull(mContext.getPath(SIGN, 0, 0));
    assertNull(pathEntries());
  }

  @Test
  @UiThreadTest
  public void bindingsAndJavaPathsOutliveTheirSourceOwners() {
    NativeDisplayListBuilder source = list().rectPath(CLIP, 20, 20, 0, 0, 0);
    Path original = getPathObject(source, 0, 0);
    NativeDisplayListBuilder retained =
        list().begin(0, 0, 0, 0, 100, 100).reusePath(source, 0, CLIP, 0, 10, 10).end();
    Path reused = getPathObject(retained, 0, 0);
    assertSame(original, reused);
    source.close();
    assertEquals(1, pathEntries().size());
    retained.close();
    assertEquals(Color.RED, draw(reused).getPixel(10, 10));
  }

  @Test
  @UiThreadTest
  public void malformedConversionIsCachedForBothVariants() {
    NativeDisplayListBuilder source = list().svgPath(CLIP, "M0 0A", 1, 0, 0, 0);
    long key = source.getPathKey(0);
    assertTrue(key != 0);
    assertNull(getPathObject(source, 0, 0));
    Object entry = onlyPathEntry();
    assertNull(field(entry, "mWinding"));
    assertNull(field(entry, "mEvenOdd"));
    doAnswer(
        call -> { throw new AssertionError("A cached failure must not read source data again."); })
        .when(mContext)
        .loadPathBytes(eq(SIGN), anyInt());
    assertNull(mContext.getPath(SIGN, 0, 0));
    assertNull(mContext.getPath(SIGN, 0, 1));
    assertSame(entry, onlyPathEntry());
  }

  @Test
  @UiThreadTest
  public void coldPathsLoadOnceAndWarmVariantsDoNotReadAgain() {
    NativeDisplayListBuilder valid = list().svgPath(CLIP, "M0 0H20V20H0Z", 1, 0, 0, 0);
    NativeDisplayListBuilder invalid = list().svgPath(CLIP, "M0 0A", 1, 0, 0, 0);
    long validKey = valid.getPathKey(0);
    long invalidKey = invalid.getPathKey(0);
    assertNull(pathEntries());
    int[] reads = {0};
    doAnswer(call -> {
      int idx = call.getArgument(1);
      return idx == 0 ? validKey : invalidKey;
    })
        .when(mContext)
        .getPathKey(eq(SIGN), anyInt());
    doAnswer(call -> {
      reads[0]++;
      int idx = call.getArgument(1);
      return idx == 0 ? valid.getPathBytes(0) : invalid.getPathBytes(0);
    })
        .when(mContext)
        .loadPathBytes(eq(SIGN), anyInt());
    Path evenOdd = mContext.getPath(SIGN, 0, 1);
    assertEquals(1, reads[0]);
    assertNotNull(evenOdd);
    assertEquals(Path.FillType.EVEN_ODD, evenOdd.getFillType());
    assertNull(mContext.getPath(SIGN, 1, 0));
    assertEquals(2, reads[0]);
    doAnswer(call -> {
      throw new AssertionError("Warm paths and failures must not export source data.");
    })
        .when(mContext)
        .loadPathBytes(eq(SIGN), anyInt());
    assertSame(evenOdd, mContext.getPath(SIGN, 0, 1));
    Path winding = mContext.getPath(SIGN, 0, 0);
    assertNotSame(evenOdd, winding);
    assertEquals(Path.FillType.WINDING, winding.getFillType());
    assertEquals(Path.FillType.EVEN_ODD, evenOdd.getFillType());
    assertEquals(bounds(evenOdd), bounds(winding));
    assertNull(mContext.getPath(SIGN, 1, 1));
    assertEquals(2, reads[0]);
  }

  @Test
  @UiThreadTest
  public void builtPathsOutliveNativeOwners() {
    for (NativeDisplayListBuilder source :
        new NativeDisplayListBuilder[] {list().rectPath(CLIP, 20, 20, 0, 0, 0),
            list().commandPath(CLIP, 0, 0, 0), list().svgPath(CLIP, "M0 0H10V10H0Z", 2, 0, 0, 0)}) {
      byte[] encoded = source.getPathBytes(0);
      source.close();
      Path built = PlatformRendererContext.decodePath(encoded);
      assertNotNull(built);
      assertEquals(Color.RED, draw(built).getPixel(10, 10));
    }
    assertNull(pathEntries());
  }

  @Test
  @UiThreadTest
  public void destroyDuringLoadDoesNotCacheBuiltPaths() {
    NativeDisplayListBuilder source = list().rectPath(CLIP, 20, 20, 0, 0, 0);
    long key = source.getPathKey(0);
    prepareContextForDestroy();
    doAnswer(call -> key).when(mContext).getPathKey(eq(SIGN), anyInt());
    doAnswer(call -> {
      byte[] bytes = source.getPathBytes(0);
      mContext.destroy();
      return bytes;
    })
        .when(mContext)
        .loadPathBytes(eq(SIGN), anyInt());
    assertNull(mContext.getPath(SIGN, 0, 0));
    assertNull(pathEntries());
  }

  @Test
  @UiThreadTest
  public void contextDestroyClearsCacheWithoutInvalidatingJavaBindings() {
    prepareContextForDestroy();
    // Safe to destroy before lazy cache initialization.
    NativeDisplayListBuilder source = list().rectPath(CLIP, 20, 20, 0, 0, 0);
    Path retained = getPathObject(source, 0, 0);
    NativeDisplayListBuilder lazy = list().rectPath(CLIP, 30, 30, 0, 0, 0);
    assertEquals(1, pathEntries().size());
    mContext.destroy();
    assertEquals(0, pathEntries().size());
    assertNull(getPathObject(source, 0, 0));
    assertNull(getPathObject(lazy, 0, 0));
    assertEquals(0, pathEntries().size());
    assertEquals(Color.RED, draw(retained).getPixel(10, 10));
    source.close();
    lazy.close();
    mContext.destroy();
    assertEquals(0, pathEntries().size());
  }

  @Test
  @UiThreadTest
  public void contextDestroyBeforeFirstPathLookupIsSafe() {
    prepareContextForDestroy();
    assertNull(pathEntries());
    mContext.destroy();
    assertNull(pathEntries());
  }

  @Test
  @UiThreadTest
  public void lruCacheBoundsEntriesWithoutInvalidatingRetainedPaths() {
    Path firstPath = null;
    for (int i = 0; i < 300; i++) {
      NativeDisplayListBuilder source = list().rectPath(CLIP, 20, 20, 0, 0, 0);
      Path winding = getPathObject(source, 0, 0);
      Path evenOdd = getPathObject(source, 0, 1);
      assertNotSame(winding, evenOdd);
      assertSame(winding, getPathObject(source, 0, 0));
      if (i == 0) {
        firstPath = winding;
      }
      source.close();
    }
    assertEquals(256, pathEntries().size());
    assertNotNull(firstPath);
    assertEquals(Color.RED, draw(firstPath).getPixel(10, 10));
  }
}

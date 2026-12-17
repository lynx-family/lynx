// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import static org.junit.Assert.*;
import static org.mockito.ArgumentMatchers.*;
import static org.mockito.Mockito.*;

import android.app.Application;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.HardwareRenderer;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Picture;
import android.graphics.PixelFormat;
import android.graphics.RecordingCanvas;
import android.graphics.Rect;
import android.graphics.RenderNode;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.text.SpannableString;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.view.View;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.filters.SdkSuppress;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.shadow.text.TextMeasurer;
import com.lynx.tasm.behavior.shadow.text.TextUpdateBundle;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.tasm.behavior.ui.image.InlineImageSpan;
import com.lynx.tasm.behavior.ui.image.LynxImageManager;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.mockito.Mock;
import org.mockito.MockitoAnnotations;

@RunWith(AndroidJUnit4.class)
public class ContainerRendererTest {
  @Mock private PlatformRendererContext mockPlatformRendererContext;
  @Mock private Canvas mockCanvas;
  private Context realContext;
  private LynxContext realLynxContext;

  private ContainerRenderer parentContainer;
  private ContainerRenderer containerRenderer;
  private final ArrayList<NativeDisplayListBuilder> nativeDisplayLists = new ArrayList<>();
  private static final int TEST_SIGN = 123;
  private static final int TEST_LEFT = 10;
  private static final int TEST_TOP = 20;
  private static final int TEST_RIGHT = 100;
  private static final int TEST_BOTTOM = 200;

  @Before
  public void setUp() {
    MockitoAnnotations.openMocks(this);

    // Use real Android context from instrumentation test
    realContext = InstrumentationRegistry.getInstrumentation().getTargetContext();
    Context applicationContext = realContext.getApplicationContext();
    LynxEnv.inst().init((Application) applicationContext, null, null, null, null);
    NativeDisplayListBuilder.ensureRegistered();

    // Create a simple LynxContext for testing - we'll mock the specific methods we need
    realLynxContext = spy(new TestLynxContext(realContext));

    parentContainer = new ContainerRenderer(realLynxContext);

    containerRenderer = new ContainerRenderer(realLynxContext);
    Renderer renderer = containerRenderer.createRenderer(mockPlatformRendererContext, TEST_SIGN);
    renderer.setRenderHost(containerRenderer);
    containerRenderer.setRenderer(renderer);

    parentContainer.addView(containerRenderer);
  }

  @After
  public void tearDown() {
    for (NativeDisplayListBuilder displayList : nativeDisplayLists) {
      displayList.close();
    }
    nativeDisplayLists.clear();
  }

  private NativeDisplayListBuilder createDisplayList() {
    NativeDisplayListBuilder displayList = new NativeDisplayListBuilder();
    nativeDisplayLists.add(displayList);
    return displayList;
  }

  // Simple test implementation of LynxContext
  private static class TestLynxContext extends LynxContext {
    public TestLynxContext(Context base) {
      super(base, base.getResources().getDisplayMetrics()); // Use real DisplayMetrics from context
    }

    @Override
    public void handleException(Exception e) {
      // Simple implementation for testing
      throw new RuntimeException(e);
    }
  }

  private static class TestRendererHostView extends View implements IRendererHost {
    private Renderer renderer;

    TestRendererHostView(Context context) {
      super(context);
    }

    @Override
    public Renderer createRenderer(PlatformRendererContext platformRendererContext, int sign) {
      return new Renderer(platformRendererContext, sign);
    }

    @Override
    public void setRenderer(Renderer renderer) {
      this.renderer = renderer;
    }

    @Override
    public Renderer getRenderer() {
      return renderer;
    }

    @Override
    public View getView() {
      return this;
    }
  }

  @Test
  public void testConstructor() {
    assertNotNull("ContainerRenderer should be created", containerRenderer);
    assertFalse("WillNotDraw should be false", containerRenderer.willNotDraw());
  }

  @Test
  public void testDrawWithoutOpacityLayerSkipsCanvasStateCalls() {
    NativeDisplayListBuilder displayList = createDisplayList();
    displayList.begin(TEST_SIGN, 0, 0f, 0f, 100f, 50f)
        .recordBox(0f, 0f, 100f, 50f)
        .fill(Color.RED, 0)
        .end();
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(displayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(displayList.toDataBuffer());
    Renderer renderer = containerRenderer.getRenderer();
    renderer.setLynxFrame(false, 0, 0, 100, 50, 0, 0);

    for (float opacity : new float[] {1f, 0.5f, 1f}) {
      containerRenderer.applyRendererOpacity(opacity);
      renderer.onDraw(mockCanvas);
      renderer.afterDispatchDraw(mockCanvas);
    }

    verify(mockCanvas, never()).getSaveCount();
    verify(mockCanvas, never()).saveLayerAlpha(any(), anyInt(), anyInt());
    verify(mockCanvas, never()).restoreToCount(anyInt());
  }

  @Test
  public void testOpacityCompositesOutsetShadowAndOverlappingContents() {
    NativeDisplayListBuilder displayList = createDisplayList();
    displayList.begin(TEST_SIGN, 0, 0f, 0f, 100f, 50f)
        .recordBox(0f, 0f, 100f, 50f)
        .fill(Color.RED, 0)
        .recordBox(-20f, -10f, 100f, 50f)
        .boxShadow(1, 0, Color.BLUE, 0f, 0)
        .clipRect(0f, 0f, 100f, 50f)
        .begin(TEST_SIGN + 1, 0, 0f, 0f, 100f, 50f)
        .recordBox(50f, 0f, 100f, 80f)
        .fill(Color.GREEN, 2)
        .end()
        .end();
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(displayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(displayList.toDataBuffer());
    containerRenderer.getRenderer().setLynxFrame(false, 0, 0, 100, 50, 0, 0);
    containerRenderer.layout(0, 0, 100, 50);

    Bitmap bitmap = Bitmap.createBitmap(200, 120, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(bitmap);
    canvas.translate(40f, 30f);
    containerRenderer.applyRendererOpacity(0.5f);
    bitmap.eraseColor(Color.WHITE);
    containerRenderer.draw(canvas);

    assertColorNear("Outset shadow must survive opacity", 0xFF8080FF, bitmap.getPixel(25, 25));
    assertColorNear("Background receives group opacity", 0xFFFF8080, bitmap.getPixel(60, 50));
    assertColorNear(
        "Overlapping child receives opacity only once", 0xFF80FF80, bitmap.getPixel(100, 50));
    assertEquals("Overflowing content remains clipped", Color.WHITE, bitmap.getPixel(160, 50));

    containerRenderer.applyRendererOpacity(0f);
    bitmap.eraseColor(Color.WHITE);
    containerRenderer.draw(canvas);
    assertEquals(Color.WHITE, bitmap.getPixel(25, 25));
    assertEquals(Color.WHITE, bitmap.getPixel(100, 50));

    containerRenderer.applyRendererOpacity(1f);
    containerRenderer.draw(canvas);
    assertEquals(Color.BLUE, bitmap.getPixel(25, 25));
    assertEquals(Color.GREEN, bitmap.getPixel(100, 50));
    bitmap.recycle();
  }

  private static class NativeContentRendererHost extends TestRendererHostView {
    private final Paint paint = new Paint();
    boolean clipViewport;

    NativeContentRendererHost(Context context) {
      super(context);
    }

    @Override
    protected void onDraw(Canvas canvas) {
      getRenderer().onDraw(canvas);
      getRenderer().beforeDrawHost(canvas);
      paint.setColor(Color.GREEN);
      canvas.drawRect(50f, 0f, 150f, 80f, paint);
    }

    @Override
    protected void dispatchDraw(Canvas canvas) {
      if (clipViewport) {
        int count = canvas.save();
        canvas.clipRect(0f, 0f, 100f, 50f);
        super.dispatchDraw(canvas);
        getRenderer().afterDispatchDraw(canvas, count);
        return;
      }
      super.dispatchDraw(canvas);
      getRenderer().afterDispatchDraw(canvas);
    }
  }

  private void installDisplayList(Renderer renderer, NativeDisplayListBuilder list) {
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(renderer.getSign()))
        .thenReturn(list.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(renderer.getSign()))
        .thenReturn(list.toDataBuffer());
    renderer.invalidate(Renderer.INVALIDATE_DISPLAY_LIST);
  }

  private void installMaskDisplayList(Renderer renderer, NativeDisplayListBuilder maskList) {
    when(mockPlatformRendererContext.getMaskDisplayListItemsBuffer(renderer.getSign()))
        .thenReturn(maskList == null ? null : maskList.toItemsBuffer());
    when(mockPlatformRendererContext.getMaskDisplayListDataBuffer(renderer.getSign()))
        .thenReturn(maskList == null ? null : maskList.toDataBuffer());
    java.nio.ByteBuffer prop =
        java.nio.ByteBuffer.allocateDirect(68).order(java.nio.ByteOrder.nativeOrder());
    prop.putInt(0, DisplayListApplier.SUBTREE_OP_MASK);
    prop.putInt(DisplayListApplier.SUBTREE_MASK_HAS_MASK_OFFSET, maskList == null ? 0 : 1);
    renderer.applySubtreeProperties(prop, 1);
  }

  @Test
  @SdkSuppress(minSdkVersion = 29)
  public void testMaskCompositesNativeContentAndDecorationsOnce() {
    NativeContentRendererHost host = new NativeContentRendererHost(realLynxContext);
    Renderer renderer = host.createRenderer(mockPlatformRendererContext, TEST_SIGN);
    renderer.setRenderHost(host);
    host.setRenderer(renderer);
    host.clipViewport = true;
    renderer.setLynxFrame(false, 0, 0, 100, 50, 0, 0);
    host.layout(0, 0, 100, 50);
    NativeDisplayListBuilder list = createDisplayList();
    list.begin(TEST_SIGN, 0, 0, 0, 100, 50)
        .recordBox(0, 0, 100, 50)
        .fill(Color.RED, 0)
        .recordBox(-20, -10, 100, 50)
        .boxShadow(1, 0, Color.BLUE, 0, 0)
        .clipRect(0, 0, 100, 50)
        .drawView(TEST_SIGN, 0, 0)
        .recordBox(0, 0, 10, 50)
        .fill(Color.BLUE, 2)
        .end();
    NativeDisplayListBuilder mask = createDisplayList();
    mask.recordBox(0, 0, 100, 50)
        .recordBox(0, 0, 80, 50)
        .beginMaskLayer(DisplayListApplier.MASK_COMPOSITE_ADD)
        .linearGradient(new int[] {0x80000000, 0x80000000}, new float[] {0, 1}, 1, 0, 1, 1, 90)
        .endMaskLayer();
    installDisplayList(renderer, list);
    installMaskDisplayList(renderer, mask);
    host.applyRendererOpacity(0.5f);
    Bitmap frame = drawHardwareHost(host);
    assertColorNear("Background receives mask and opacity", 0xFFFFBFBF, frame.getPixel(60, 50));
    assertColorNear(
        "Native content receives each effect once", 0xFFBFFFBF, frame.getPixel(100, 50));
    assertColorNear("Foreground follows native content", 0xFFBFBFFF, frame.getPixel(45, 50));
    assertEquals("No-repeat gap", Color.WHITE, frame.getPixel(130, 50));
    assertEquals("Outset shadow is masked", Color.WHITE, frame.getPixel(25, 25));
    frame.recycle();
  }

  @Test
  public void testNestedMasksApplyOncePerHost() {
    Renderer parent = parentContainer.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
    parent.setRenderHost(parentContainer);
    parentContainer.setRenderer(parent);
    Renderer child = containerRenderer.getRenderer();
    parent.setLynxFrame(false, 0, 0, 64, 32, 0, 0);
    child.setLynxFrame(false, 0, 0, 64, 32, 0, 0);
    parentContainer.layout(0, 0, 64, 32);
    int[] colors = {0x80000000, 0x80000000};
    float[] stops = {0, 1};
    installDisplayList(parent,
        createDisplayList().begin(TEST_SIGN + 1, 0, 0, 0, 64, 32).drawView(TEST_SIGN, 0, 0).end());
    installMaskDisplayList(parent,
        createDisplayList()
            .recordBox(0, 0, 64, 32)
            .recordBox(0, 0, 40, 32)
            .beginMaskLayer(DisplayListApplier.MASK_COMPOSITE_ADD)
            .linearGradient(colors, stops, 1, 0, 1, 1, 90)
            .endMaskLayer());
    installDisplayList(child,
        createDisplayList()
            .begin(TEST_SIGN, 0, 0, 0, 64, 32)
            .recordBox(0, 0, 64, 32)
            .fill(Color.RED, 0)
            .end());
    installMaskDisplayList(child,
        createDisplayList()
            .recordBox(0, 0, 64, 32)
            .recordBox(24, 0, 40, 32)
            .beginMaskLayer(DisplayListApplier.MASK_COMPOSITE_ADD)
            .linearGradient(colors, stops, 1, 0, 1, 1, 90)
            .endMaskLayer());
    Bitmap frame = Bitmap.createBitmap(64, 32, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(frame);
    parentContainer.draw(canvas);
    assertEquals(0, Color.alpha(frame.getPixel(8, 16)));
    assertEquals(64, Color.alpha(frame.getPixel(32, 16)), 1);
    assertEquals(0, Color.alpha(frame.getPixel(56, 16)));
    assertEquals(1, canvas.getSaveCount());
    frame.recycle();
  }

  @Test
  public void testMaskCompositeIncludesTransparentGapsAndEmptyLayers() {
    Renderer renderer = containerRenderer.getRenderer();
    renderer.setLynxFrame(false, 0, 0, 64, 32, 0, 0);
    containerRenderer.layout(0, 0, 64, 32);
    Bitmap frame = Bitmap.createBitmap(64, 32, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(frame);
    int[] operators = {DisplayListApplier.MASK_COMPOSITE_ADD,
        DisplayListApplier.MASK_COMPOSITE_SUBTRACT, DisplayListApplier.MASK_COMPOSITE_INTERSECT,
        DisplayListApplier.MASK_COMPOSITE_EXCLUDE, DisplayListApplier.MASK_COMPOSITE_INTERSECT};
    // Sample the lower layer alone, the overlap, and the upper layer alone.
    int[][] expected = {{128, 192, 128}, {0, 64, 128}, {0, 64, 0}, {128, 127, 128}, {0, 0, 0}};
    int[] colors = {0x80000000, 0x80000000};
    float[] stops = {0, 1};
    installDisplayList(renderer,
        createDisplayList()
            .begin(TEST_SIGN, 0, 0, 0, 64, 32)
            .recordBox(0, 0, 64, 32)
            .fill(Color.RED, 0)
            .end());
    for (int i = 0; i < operators.length; i++) {
      NativeDisplayListBuilder mask = createDisplayList()
                                          .recordBox(0, 0, 64, 32)
                                          .recordBox(0, 0, 40, 32)
                                          .beginMaskLayer(DisplayListApplier.MASK_COMPOSITE_ADD)
                                          .linearGradient(colors, stops, 1, 0, 1, 1, 90)
                                          .endMaskLayer()
                                          .beginMaskLayer(operators[i]);
      if (i != operators.length - 1) {
        mask.recordBox(24, 0, 40, 32).linearGradient(colors, stops, 2, 0, 1, 1, 90);
      }
      installMaskDisplayList(renderer, mask.endMaskLayer());
      frame.eraseColor(Color.TRANSPARENT);
      containerRenderer.draw(canvas);
      for (int j = 0; j < 3; j++) {
        int alpha = Color.alpha(frame.getPixel(8 + j * 24, 16));
        assertEquals("operator " + i + " sample " + j, expected[i][j], alpha, 1);
      }
      assertEquals(1, canvas.getSaveCount());
    }
    frame.recycle();
  }

  @Test
  public void testMissingMaskImageIsTransparentUntilReplacedOrCleared() {
    Renderer renderer = containerRenderer.getRenderer();
    renderer.setLynxFrame(false, 0, 0, 100, 50, 0, 0);
    containerRenderer.layout(0, 0, 100, 50);
    Bitmap frame = Bitmap.createBitmap(100, 50, Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(frame);
    int saves = canvas.getSaveCount();
    NativeDisplayListBuilder list = createDisplayList()
                                        .begin(TEST_SIGN, 0, 0, 0, 100, 50)
                                        .recordBox(0, 0, 100, 50)
                                        .fill(Color.RED, 0)
                                        .end();
    installDisplayList(renderer, list);
    for (boolean masked : new boolean[] {true, false, true}) {
      NativeDisplayListBuilder mask = null;
      if (masked) {
        mask = createDisplayList()
                   .recordBox(0, 0, 100, 50)
                   .beginMaskLayer(DisplayListApplier.MASK_COMPOSITE_ADD)
                   .backgroundImage(777, 0, 0, 1, 1)
                   .endMaskLayer();
      }
      installMaskDisplayList(renderer, mask);
      frame.eraseColor(Color.BLUE);
      containerRenderer.draw(canvas);
      assertEquals(masked ? Color.BLUE : Color.RED, frame.getPixel(20, 20));
      assertEquals(saves, canvas.getSaveCount());
    }
    frame.recycle();
  }

  @Test
  public void testNativeOnlyHostKeepsViewOpacity() {
    TestRendererHostView host = new TestRendererHostView(realLynxContext);
    Renderer renderer = host.createRenderer(mockPlatformRendererContext, TEST_SIGN);
    renderer.setRenderHost(host);
    host.setRenderer(renderer);
    renderer.setLynxFrame(false, 0, 0, 100, 50, 0, 0);
    NativeDisplayListBuilder displayList = createDisplayList();
    displayList.begin(TEST_SIGN, 0, 0f, 0f, 100f, 50f)
        .recordBox(0f, 0f, 100f, 50f)
        .recordBox(-20f, -10f, 100f, 50f)
        .boxShadow(1, 0, Color.BLUE, 0f, 0)
        .end();
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(displayList.toItemsBuffer());
    host.applyRendererOpacity(0.5f);
    renderer.invalidate(Renderer.INVALIDATE_DISPLAY_LIST);
    assertEquals("A native-only host must retain its alpha", 0.5f, host.getAlpha(), 0f);
  }

  @Test
  @SdkSuppress(minSdkVersion = 29)
  public void testNativeHostOpacitySwitchesWhenShadowChanges() {
    NativeContentRendererHost host = new NativeContentRendererHost(realLynxContext);
    Renderer renderer = host.createRenderer(mockPlatformRendererContext, TEST_SIGN);
    renderer.setRenderHost(host);
    host.setRenderer(renderer);
    renderer.setLynxFrame(false, 0, 0, 100, 50, 0, 0);
    host.layout(0, 0, 100, 50);

    // Exercise ordinary alpha, outset shadow, inset-only shadow, and removal
    // without changing opacity or requiring draw/onSetAlpha overrides on the host.
    for (int shadowMode : new int[] {-1, 0, 1, -1, 0}) {
      NativeDisplayListBuilder displayList = createDisplayList();
      displayList.begin(TEST_SIGN, 0, 0f, 0f, 100f, 50f)
          .recordBox(0f, 0f, 100f, 50f)
          .fill(Color.RED, 0);
      if (shadowMode >= 0) {
        displayList.recordBox(-20f, -10f, 100f, 50f).boxShadow(1, 0, Color.BLUE, 0f, shadowMode);
      }
      displayList.clipRect(0f, 0f, 100f, 50f).drawView(TEST_SIGN, 0f, 0f).end();
      when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
          .thenReturn(displayList.toItemsBuffer());
      when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
          .thenReturn(displayList.toDataBuffer());
      renderer.invalidate(Renderer.INVALIDATE_DISPLAY_LIST);
      if (renderer.getOpacity() == 1f) {
        host.applyRendererOpacity(0.5f);
      }
      assertEquals(
          "CSS opacity survives switching composition paths", 0.5f, renderer.getOpacity(), 0f);
      assertEquals("Only outset shadows bypass RenderNode alpha", shadowMode == 0 ? 1f : 0.5f,
          host.getAlpha(), 0f);
      Bitmap bitmap = drawHardwareHost(host);
      assertColorNear(
          "Native content receives group opacity once", 0xFF80FF80, bitmap.getPixel(100, 50));
      assertEquals(
          "Native content still obeys overflow clipping", Color.WHITE, bitmap.getPixel(160, 50));
      if (shadowMode == 0) {
        assertColorNear(
            "Native host outset shadow survives opacity", 0xFF8080FF, bitmap.getPixel(25, 25));
      } else {
        assertEquals(Color.WHITE, bitmap.getPixel(25, 25));
      }
      bitmap.recycle();
    }

    for (float opacity : new float[] {0.25f, 0f, 1f, 0.5f}) {
      host.clipViewport = true;
      host.applyRendererOpacity(opacity);
      Bitmap bitmap = drawHardwareHost(host);
      int transparentChannel = 255 - (int) (opacity * 255);
      assertColorNear("Updated opacity applies to native content",
          Color.rgb(transparentChannel, 255, transparentChannel), bitmap.getPixel(100, 50));
      assertColorNear("Updated opacity applies to outset shadows",
          Color.rgb(transparentChannel, transparentChannel, 255), bitmap.getPixel(25, 25));
      bitmap.recycle();
    }
  }

  @Test
  @SdkSuppress(minSdkVersion = 29)
  public void testTranslatedTrackPreservesOverflowingTextInsideAncestorClip() {
    verifyTranslatedTrack(false, true);
  }

  @Test
  @SdkSuppress(minSdkVersion = 29)
  public void testTranslatedTrackWithOnlyVerticalOverflow() {
    verifyTranslatedTrack(false, false);
  }

  @Test
  @SdkSuppress(minSdkVersion = 29)
  public void testTranslatedTrackWithOnlyHorizontalOverflowAndClippedItems() {
    verifyTranslatedTrack(true, false);
  }

  @Test
  @SdkSuppress(minSdkVersion = 23)
  public void testVisibleSingleLineDrawsDirectly() {
    verifyDirectTextDraw(createTextBundle("6", false), new Rect(0, 0, 100, 20));
  }

  @Test
  @SdkSuppress(minSdkVersion = 23)
  public void testPartiallyVisibleMultilineDrawsDirectly() {
    TextUpdateBundle bundle = createTextBundle("6\n8\n2", false);
    int firstLineBottom = bundle.getTextLayout().getLineBottom(0);
    verifyDirectTextDraw(bundle, new Rect(0, 0, 100, firstLineBottom));
  }

  @Test
  @SdkSuppress(minSdkVersion = 23)
  public void testMaxLineUsesUnderlyingLayoutLineCount() {
    TextUpdateBundle bundle = createTextBundle("6\n8", false);
    bundle.setLayoutEventParams(StyleConstants.TEXTOVERFLOW_CLIP, 1, 2, 3, 100, true);
    verifyDirectTextDraw(bundle, new Rect());
  }

  @Test
  @SdkSuppress(minSdkVersion = 23)
  public void testInlineImageDrawsDirectlyAndKeepsCallback() {
    SpannableString text = new SpannableString("\uFFFC");
    InlineImageSpan image = new InlineImageSpan(12, 12, new int[4], mock(LynxImageManager.class));
    text.setSpan(image, 0, 1, SpannableString.SPAN_EXCLUSIVE_EXCLUSIVE);
    verifyDirectTextDraw(createTextBundle(text, true), new Rect());
    assertNotNull(image.getCallback());
  }

  private TextUpdateBundle createTextBundle(CharSequence text, boolean hasImages) {
    TextPaint paint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    paint.setTextSize(17);
    StaticLayout layout = StaticLayout.Builder.obtain(text, 0, text.length(), paint, 100).build();
    return new TextUpdateBundle(layout, hasImages, null, false);
  }

  private void verifyDirectTextDraw(TextUpdateBundle bundle, Rect clip) {
    TextMeasurer measurer = mock(TextMeasurer.class);
    when(mockPlatformRendererContext.getTextMeasurer()).thenReturn(measurer);
    when(measurer.takeTextLayout(TEST_SIGN)).thenReturn(bundle);
    when(mockCanvas.isHardwareAccelerated()).thenReturn(true);
    when(mockCanvas.getClipBounds(any(Rect.class))).thenAnswer(invocation -> {
      Rect bounds = invocation.getArgument(0);
      bounds.set(clip);
      return !clip.isEmpty();
    });
    NativeDisplayListBuilder list =
        createDisplayList().begin(TEST_SIGN, 0, 0, 0, 100, 20).text(TEST_SIGN, -1).end();
    setOverflowDisplayList(list, true, true);
    Renderer renderer = containerRenderer.getRenderer();
    renderer.onDraw(mockCanvas);
    renderer.afterDispatchDraw(mockCanvas);
    verify(mockCanvas, never()).drawPicture(any(Picture.class));
    verify(mockCanvas, atLeastOnce()).getClipBounds(any(Rect.class));
  }

  private void setOverflowDisplayList(
      NativeDisplayListBuilder list, boolean overflowX, boolean overflowY) {
    ByteBuffer source = list.toItemsBuffer();
    ByteBuffer items = ByteBuffer.allocateDirect(source.remaining()).order(ByteOrder.nativeOrder());
    items.put(source);
    items.putInt(DisplayListApplier.BEGIN_OVERFLOW_X_OFFSET, overflowX ? 1 : 0);
    items.putInt(DisplayListApplier.BEGIN_OVERFLOW_Y_OFFSET, overflowY ? 1 : 0);
    items.rewind();
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN)).thenReturn(items);
  }

  private void verifyTranslatedTrack(boolean horizontal, boolean bothAxesVisible) {
    TextMeasurer measurer = mock(TextMeasurer.class);
    when(mockPlatformRendererContext.getTextMeasurer()).thenReturn(measurer);
    int width = horizontal ? 21 : 20;
    int height = horizontal ? 20 : 21;
    NativeDisplayListBuilder list = createDisplayList().begin(TEST_SIGN, 0, 0, 0, width, height);
    if (!bothAxesVisible) {
      if (horizontal) {
        list.clipRect(-200, 0, width + 400, height);
      } else {
        list.clipRect(0, -200, width, height + 400);
      }
    }
    int[] offsets = {20, 60, 140};
    String[] digits = {"6", "8", "2"};
    StaticLayout[] layouts = new StaticLayout[digits.length];
    TextPaint paint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    paint.setTextSize(17);
    for (int index = 0; index < offsets.length; index++) {
      int sign = TEST_SIGN + 1 + index;
      layouts[index] =
          StaticLayout.Builder.obtain(digits[index], 0, 1, paint, 20).setIncludePad(false).build();
      when(measurer.takeTextLayout(sign))
          .thenReturn(new TextUpdateBundle(layouts[index], false, null, false));
      list.begin(sign, PlatformRendererContext.PlatformRendererType.kText,
          horizontal ? offsets[index] : 0, horizontal ? 0 : offsets[index], 20, 20);
      if (horizontal) {
        list.clipRect(0, 0, 20, 20);
      }
      list.text(sign, -1).end();
    }
    setOverflowDisplayList(
        list.end(), horizontal || bothAxesVisible, !horizontal || bothAxesVisible);
    containerRenderer.getRenderer().setLynxFrame(false, 0, 0, width, height, 0, 0);
    containerRenderer.layout(0, 0, width, height);

    Rect clip = new Rect(40, 30, 40 + width, 30 + height);
    RenderNode track = new RenderNode("text-track");
    track.setPosition(clip);
    track.setClipToBounds(false);
    containerRenderer.draw(track.beginRecording());
    track.endRecording();
    RenderNode root = new RenderNode("clip");
    root.setPosition(0, 0, 200, 120);
    RecordingCanvas canvas = root.beginRecording();
    canvas.drawColor(Color.WHITE);
    canvas.save();
    int referenceTop = 80;
    canvas.translate(clip.right, referenceTop);
    for (StaticLayout layout : layouts) {
      layout.draw(canvas);
      canvas.translate(clip.width(), 0);
    }
    canvas.restore();
    canvas.clipRect(clip);
    canvas.drawRenderNode(track);
    root.endRecording();

    HardwareRenderer hardwareRenderer = new HardwareRenderer();
    try (ImageReader reader = ImageReader.newInstance(200, 120, PixelFormat.RGBA_8888, 2)) {
      hardwareRenderer.setSurface(reader.getSurface());
      hardwareRenderer.setContentRoot(root);
      for (int index = 0; index < offsets.length; index++) {
        if (horizontal) {
          track.setTranslationX(-offsets[index]);
        } else {
          track.setTranslationY(-offsets[index]);
        }
        hardwareRenderer.createRenderRequest().setWaitForPresent(true).syncAndDraw();
        Bitmap frame = readHardwareFrame(reader);
        boolean found = false;
        for (int row = 0; row < (horizontal ? referenceTop : frame.getHeight()); row++) {
          for (int column = 0; column < (horizontal ? frame.getWidth() : clip.right); column++) {
            int pixel = frame.getPixel(column, row);
            if (!clip.contains(column, row)) {
              assertEquals("Text must respect the ancestor clip", Color.WHITE, pixel);
            } else {
              int reference = frame.getPixel(
                  column + (index + 1) * clip.width(), referenceTop + row - clip.top);
              assertEquals("Expected digit " + digits[index], reference, pixel);
              found |= pixel != Color.WHITE;
            }
          }
        }
        frame.recycle();
        assertTrue("Missing digit " + digits[index] + " at offset " + offsets[index], found);
      }
    } finally {
      hardwareRenderer.destroy();
      root.discardDisplayList();
      track.discardDisplayList();
    }
  }

  private Bitmap drawHardwareHost(View host) {
    // Use the hardware RenderNode alpha path that clips translucent Views on
    // Android, including the transition between native and Renderer opacity.
    RenderNode content = new RenderNode("opacity-host");
    content.setPosition(40, 30, 140, 80);
    content.setClipToBounds(false);
    content.setHasOverlappingRendering(true);
    RecordingCanvas canvas = content.beginRecording(100, 50);
    int saveCount = canvas.getSaveCount();
    host.draw(canvas);
    assertEquals("Renderer callbacks must balance the Canvas", saveCount, canvas.getSaveCount());
    content.endRecording();
    content.setAlpha(host.getAlpha());

    RenderNode root = new RenderNode("opacity-root");
    root.setPosition(0, 0, 200, 120);
    canvas = root.beginRecording(200, 120);
    canvas.drawColor(Color.WHITE);
    canvas.drawRenderNode(content);
    root.endRecording();

    HardwareRenderer hardwareRenderer = new HardwareRenderer();
    try (ImageReader reader = ImageReader.newInstance(200, 120, PixelFormat.RGBA_8888, 2)) {
      hardwareRenderer.setSurface(reader.getSurface());
      hardwareRenderer.setContentRoot(root);
      hardwareRenderer.createRenderRequest().setWaitForPresent(true).syncAndDraw();
      return readHardwareFrame(reader);
    } finally {
      hardwareRenderer.destroy();
      content.discardDisplayList();
      root.discardDisplayList();
    }
  }

  private Bitmap readHardwareFrame(ImageReader reader) {
    try (Image image = reader.acquireNextImage()) {
      assertNotNull("Hardware frame must be available", image);
      Image.Plane plane = image.getPlanes()[0];
      ByteBuffer pixels = plane.getBuffer();
      int[] colors = new int[200 * 120];
      for (int row = 0; row < 120; row++) {
        for (int column = 0; column < 200; column++) {
          int offset = row * plane.getRowStride() + column * plane.getPixelStride();
          colors[row * 200 + column] = Color.argb(pixels.get(offset + 3) & 255,
              pixels.get(offset) & 255, pixels.get(offset + 1) & 255, pixels.get(offset + 2) & 255);
        }
      }
      return Bitmap.createBitmap(colors, 200, 120, Bitmap.Config.ARGB_8888);
    }
  }

  private static void assertColorNear(String message, int expected, int actual) {
    message +=
        " expected=" + Integer.toHexString(expected) + " actual=" + Integer.toHexString(actual);
    assertEquals(message, Color.alpha(expected), Color.alpha(actual));
    // Canvas premultiplication may round a half-opacity channel by one level.
    assertTrue(message, Math.abs(Color.red(expected) - Color.red(actual)) <= 1);
    assertTrue(message, Math.abs(Color.green(expected) - Color.green(actual)) <= 1);
    assertTrue(message, Math.abs(Color.blue(expected) - Color.blue(actual)) <= 1);
  }

  IRendererHost getRenderHost(Renderer renderer) {
    IRendererHost host = null;
    try {
      Field field = Renderer.class.getDeclaredField("mRenderHost");
      field.setAccessible(true);
      host = (IRendererHost) field.get(renderer);
    } catch (NoSuchFieldException | IllegalAccessException e) {
      fail(e.toString());
    }
    return host;
  }

  @Test
  public void testSetLynxFrame() {
    containerRenderer.getRenderer().setLynxFrame(
        true, TEST_LEFT, TEST_TOP, TEST_RIGHT, TEST_BOTTOM, 0, 0);

    Rect frame = containerRenderer.getRenderer().getLynxFrame();
    assertNotNull("LynxFrame should not be null", frame);
    assertEquals("Left should be set correctly", TEST_LEFT, frame.left);
    assertEquals("Top should be set correctly", TEST_TOP, frame.top);
    assertEquals("Right should be set correctly", TEST_RIGHT, frame.right);
    assertEquals("Bottom should be set correctly", TEST_BOTTOM, frame.bottom);

    parentContainer.setClipChildren(true);

    IRendererHost host = getRenderHost(containerRenderer.getRenderer());
    assertEquals(new Rect(0, 0, 90, 180), host.getView().getClipBounds());
    assertTrue(parentContainer.getClipChildren());
    assertTrue(parentContainer.getClipToPadding());
  }

  @Test
  public void testSetLynxFrame1() {
    containerRenderer.getRenderer().setLynxFrame(
        false, TEST_LEFT, TEST_TOP, TEST_RIGHT, TEST_BOTTOM, 0, 0);

    Rect frame = containerRenderer.getRenderer().getLynxFrame();
    assertNotNull("LynxFrame should not be null", frame);
    assertEquals("Left should be set correctly", TEST_LEFT, frame.left);
    assertEquals("Top should be set correctly", TEST_TOP, frame.top);
    assertEquals("Right should be set correctly", TEST_RIGHT, frame.right);
    assertEquals("Bottom should be set correctly", TEST_BOTTOM, frame.bottom);

    IRendererHost host = getRenderHost(containerRenderer.getRenderer());
    assertNull(host.getView().getClipBounds());
    assertFalse(parentContainer.getClipChildren());
    assertFalse(parentContainer.getClipToPadding());
  }

  @Test
  public void testGetLynxFrame() {
    Rect initialFrame = containerRenderer.getRenderer().getLynxFrame();
    assertNotNull("Initial LynxFrame should not be null", initialFrame);
    assertEquals("Initial frame should be empty", 0, initialFrame.left);
    assertEquals("Initial frame should be empty", 0, initialFrame.top);
    assertEquals("Initial frame should be empty", 0, initialFrame.right);
    assertEquals("Initial frame should be empty", 0, initialFrame.bottom);
  }

  @Test
  public void testOnMeasure_UsesLynxFrameSize() {
    containerRenderer.getRenderer().setLynxFrame(
        false, TEST_LEFT, TEST_TOP, TEST_RIGHT, TEST_BOTTOM, 0, 0);

    containerRenderer.measure(View.MeasureSpec.makeMeasureSpec(1000, View.MeasureSpec.EXACTLY),
        View.MeasureSpec.makeMeasureSpec(1000, View.MeasureSpec.EXACTLY));

    assertEquals("Measured width should use LynxFrame width", TEST_RIGHT - TEST_LEFT,
        containerRenderer.getMeasuredWidth());
    assertEquals("Measured height should use LynxFrame height", TEST_BOTTOM - TEST_TOP,
        containerRenderer.getMeasuredHeight());
  }

  @Test
  public void testOnMeasure_MeasuresRendererChildrenWithExactLynxFrameSize() {
    ContainerRenderer child = new ContainerRenderer(realLynxContext);
    Renderer renderer = child.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
    renderer.setRenderHost(child);
    child.setRenderer(renderer);
    child.getRenderer().setLynxFrame(false, 5, 10, 50, 60, 0, 0);

    containerRenderer.addView(child);
    containerRenderer.getRenderer().setLynxFrame(false, 0, 0, 100, 100, 0, 0);

    containerRenderer.measure(View.MeasureSpec.makeMeasureSpec(1000, View.MeasureSpec.EXACTLY),
        View.MeasureSpec.makeMeasureSpec(1000, View.MeasureSpec.EXACTLY));

    assertEquals(
        "Child measured width should use child LynxFrame width", 45, child.getMeasuredWidth());
    assertEquals(
        "Child measured height should use child LynxFrame height", 50, child.getMeasuredHeight());
  }

  @Test
  public void testOnLayout_WithContainerRendererChildren() {
    // Create a real ContainerRenderer child instead of mocking it
    ContainerRenderer child = new ContainerRenderer(realLynxContext);
    Renderer renderer = child.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
    renderer.setRenderHost(child);
    child.setRenderer(renderer);
    Rect childFrame = new Rect(5, 10, 50, 60);
    child.getRenderer().setLynxFrame(true, 5, 10, 50, 60, 0, 0);

    // Add child to container
    containerRenderer.addView(child);

    // Call onLayout
    containerRenderer.onLayout(true, 0, 0, 100, 100);

    // Verify child was laid out with correct parameters
    assertEquals("Child left should be set correctly", 5, child.getLeft());
    assertEquals("Child top should be set correctly", 10, child.getTop());
    assertEquals("Child right should be set correctly", 50, child.getRight());
    assertEquals("Child bottom should be set correctly", 60, child.getBottom());
  }

  @Test
  public void testOnLayout_WithNonContainerRendererChildren() {
    // Create mock regular View child
    View mockChild = mock(View.class);

    // Add child to container
    containerRenderer.addView(mockChild);

    // Call onLayout
    containerRenderer.onLayout(true, 0, 0, 100, 100);

    // Verify layout was not called for non-ContainerRenderer child
    verify(mockChild, never()).layout(anyInt(), anyInt(), anyInt(), anyInt());
  }

  @Test
  public void testOnLayout_MultipleChildren() {
    // Create real ContainerRenderer children instead of mocking them
    ContainerRenderer child1 = new ContainerRenderer(realLynxContext);
    Renderer renderer1 = child1.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
    renderer1.setRenderHost(child1);
    child1.setRenderer(renderer1);
    ContainerRenderer child2 = new ContainerRenderer(realLynxContext);
    Renderer renderer2 = child2.createRenderer(mockPlatformRendererContext, TEST_SIGN + 2);
    renderer2.setRenderHost(child2);
    child2.setRenderer(renderer2);

    View regularChild = mock(View.class);

    // Set frames for ContainerRenderer children
    child1.getRenderer().setLynxFrame(true, 0, 0, 50, 50, 0, 0);
    child2.getRenderer().setLynxFrame(true, 50, 50, 100, 100, 0, 0);

    // Add children
    containerRenderer.addView(child1);
    containerRenderer.addView(regularChild);
    containerRenderer.addView(child2);

    // Call onLayout
    containerRenderer.onLayout(true, 0, 0, 100, 100);

    // Verify only ContainerRenderer children were laid out with correct coordinates
    assertEquals("Child1 left should be set correctly", 0, child1.getLeft());
    assertEquals("Child1 top should be set correctly", 0, child1.getTop());
    assertEquals("Child1 right should be set correctly", 50, child1.getRight());
    assertEquals("Child1 bottom should be set correctly", 50, child1.getBottom());

    assertEquals("Child2 left should be set correctly", 50, child2.getLeft());
    assertEquals("Child2 top should be set correctly", 50, child2.getTop());
    assertEquals("Child2 right should be set correctly", 100, child2.getRight());
    assertEquals("Child2 bottom should be set correctly", 100, child2.getBottom());

    // Verify regular child was not laid out
    verify(regularChild, never()).layout(anyInt(), anyInt(), anyInt(), anyInt());
  }

  @Test
  public void testOnDraw_InitializesDisplayListApplier() {
    NativeDisplayListBuilder displayList =
        createDisplayList().begin(0, 0, 0f, 0f, 100f, 100f).end();

    // Mock PlatformRendererContext to return the ByteBuffer
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(displayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(displayList.toDataBuffer());

    // Call onDraw
    containerRenderer.onDraw(mockCanvas);

    // Verify ByteBuffer display list was retrieved
    verify(mockPlatformRendererContext).getDisplayListItemsBuffer(TEST_SIGN);
    verify(mockPlatformRendererContext).getDisplayListDataBuffer(TEST_SIGN);
  }

  @Test
  public void testBeforeDrawChild_OffsetsNonContainerRendererHostChild() {
    NativeDisplayListBuilder emptyDisplayList = createDisplayList();

    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(emptyDisplayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(emptyDisplayList.toDataBuffer());

    containerRenderer.onDraw(mockCanvas);

    TestRendererHostView child = new TestRendererHostView(realContext);
    Renderer childRenderer = child.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
    childRenderer.setRenderHost(child);
    child.setRenderer(childRenderer);
    childRenderer.setLynxFrame(false, 5, 10, 50, 60, 7, 11);

    containerRenderer.getRenderer().beforeDrawChild(mockCanvas, child);

    verify(mockCanvas).save();
    verify(mockCanvas).translate(-7f, -11f);
  }

  @Test
  public void testOnDraw_UpdatesExistingDisplayListApplier() {
    NativeDisplayListBuilder initialDisplayList =
        createDisplayList().begin(0, 0, 0f, 0f, 100f, 100f).end();

    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(initialDisplayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(initialDisplayList.toDataBuffer());

    // First onDraw call
    containerRenderer.onDraw(mockCanvas);

    NativeDisplayListBuilder updatedDisplayList =
        createDisplayList().begin(0, 0, 0f, 0f, 200f, 200f).end();

    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(updatedDisplayList.toItemsBuffer());
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(updatedDisplayList.toDataBuffer());

    containerRenderer.getRenderer().invalidate(Renderer.INVALIDATE_DISPLAY_LIST);

    // Second onDraw call
    containerRenderer.onDraw(mockCanvas);

    // Verify ByteBuffer display list was retrieved twice
    verify(mockPlatformRendererContext, times(2)).getDisplayListItemsBuffer(TEST_SIGN);
    verify(mockPlatformRendererContext, times(2)).getDisplayListDataBuffer(TEST_SIGN);
  }

  @Test
  public void testOnDestroyReleasesDisplayListBuffers() throws Exception {
    when(mockPlatformRendererContext.getDisplayListItemsBuffer(TEST_SIGN))
        .thenReturn(ByteBuffer.allocateDirect(Integer.BYTES));
    when(mockPlatformRendererContext.getDisplayListDataBuffer(TEST_SIGN))
        .thenReturn(ByteBuffer.allocateDirect(Integer.BYTES));
    containerRenderer.onDraw(mockCanvas);

    Renderer renderer = containerRenderer.getRenderer();
    renderer.onDestroy();

    Field applierField = Renderer.class.getDeclaredField("mDisplayListApplier");
    applierField.setAccessible(true);
    Field itemsBufferField = Renderer.class.getDeclaredField("mDisplayListItemsBuffer");
    itemsBufferField.setAccessible(true);
    Field dataBufferField = Renderer.class.getDeclaredField("mDisplayListDataBuffer");
    dataBufferField.setAccessible(true);
    assertNull(applierField.get(renderer));
    assertNull(itemsBufferField.get(renderer));
    assertNull(dataBufferField.get(renderer));
  }

  @Test
  public void testLayoutWithEmptyContainer() {
    // Call onLayout with no children
    containerRenderer.onLayout(true, 0, 0, 100, 100);

    // Should complete without exceptions
    assertEquals("Should have no children", 0, containerRenderer.getChildCount());
  }

  @Test
  public void testInvalidateMarksDisplayListRepaint() throws Exception {
    Field repaintField = Renderer.class.getDeclaredField("mRepaintType");
    repaintField.setAccessible(true);
    containerRenderer.getRenderer().invalidate(Renderer.INVALIDATE_DISPLAY_LIST);
    assertEquals(Renderer.REPAINT_TYPE_GET_DISPLAY_LIST_AND_DRAW,
        repaintField.getInt(containerRenderer.getRenderer()));
  }

  @Test
  public void testApplySubtreePropertiesOpacity() {
    View hostView = containerRenderer;
    containerRenderer.getRenderer().setRenderHost(containerRenderer);

    ByteBuffer buffer = ByteBuffer.allocate(68).order(ByteOrder.nativeOrder());
    buffer.putInt(DisplayListApplier.SUBTREE_OP_OPACITY);
    buffer.putFloat(0.5f);
    buffer.position(0);

    containerRenderer.getRenderer().applySubtreeProperties(buffer, 1);

    assertEquals(0.5f, hostView.getAlpha(), 0.0001f);
  }

  @Test
  public void testApplySubtreePropertiesFilterOnRendererHost() {
    ByteBuffer buffer = ByteBuffer.allocate(68).order(ByteOrder.nativeOrder());
    buffer.putInt(DisplayListApplier.SUBTREE_OP_FILTER);
    buffer.putInt(StyleConstants.FILTER_TYPE_GRAYSCALE);
    buffer.putFloat(0.25f);
    buffer.position(0);

    containerRenderer.getRenderer().applySubtreeProperties(buffer, 1);

    assertEquals(View.LAYER_TYPE_HARDWARE, containerRenderer.getLayerType());

    buffer.clear();
    buffer.putInt(DisplayListApplier.SUBTREE_OP_FILTER);
    buffer.putInt(StyleConstants.FILTER_TYPE_NONE);
    buffer.putFloat(0.0f);
    buffer.position(0);

    containerRenderer.getRenderer().applySubtreeProperties(buffer, 1);

    assertEquals(View.LAYER_TYPE_NONE, containerRenderer.getLayerType());
  }

  @Test
  public void testApplyRendererHostColorFilters() {
    int[] filterTypes = {StyleConstants.FILTER_TYPE_GRAYSCALE,
        StyleConstants.FILTER_TYPE_BRIGHTNESS, StyleConstants.FILTER_TYPE_CONTRAST,
        StyleConstants.FILTER_TYPE_SATURATE};
    float[] filterAmounts = {2.0f, -1.0f, 4.0f, -1.0f};

    for (int i = 0; i < filterTypes.length; i++) {
      containerRenderer.applyRendererHostFilter(filterTypes[i], filterAmounts[i]);

      assertEquals(View.LAYER_TYPE_HARDWARE, containerRenderer.getLayerType());
    }
  }

  @Test
  public void testApplyRendererHostBlurTransitionsToColorFilter() {
    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_BLUR, -1.0f);
    assertEquals(View.LAYER_TYPE_NONE, containerRenderer.getLayerType());

    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_BLUR, 2.0f);
    assertEquals(View.LAYER_TYPE_NONE, containerRenderer.getLayerType());

    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_BRIGHTNESS, 1.0f);
    assertEquals(View.LAYER_TYPE_HARDWARE, containerRenderer.getLayerType());
  }

  @Test
  public void testApplyRendererHostUnsupportedFiltersClearColorFilter() {
    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_GRAYSCALE, 1.0f);
    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_HUE_ROTATE, 90.0f);
    assertEquals(View.LAYER_TYPE_NONE, containerRenderer.getLayerType());

    containerRenderer.applyRendererHostFilter(StyleConstants.FILTER_TYPE_GRAYSCALE, 1.0f);
    containerRenderer.applyRendererHostFilter(Integer.MAX_VALUE, 1.0f);
    assertEquals(View.LAYER_TYPE_NONE, containerRenderer.getLayerType());
  }

  @Test
  public void testDefaultRendererHostFilterIsNoOp() {
    TestRendererHostView host = new TestRendererHostView(realContext);
    host.setLayerType(View.LAYER_TYPE_HARDWARE, null);

    host.applyRendererHostFilter(StyleConstants.FILTER_TYPE_NONE, 0.0f);

    assertEquals(View.LAYER_TYPE_HARDWARE, host.getLayerType());
  }

  @Test
  public void testApplySubtreePropertiesTransform() {
    View hostView = containerRenderer;
    containerRenderer.getRenderer().setRenderHost(containerRenderer);

    ByteBuffer buffer = ByteBuffer.allocate(68).order(ByteOrder.nativeOrder());
    buffer.putInt(DisplayListApplier.SUBTREE_OP_TRANSFORM);
    float[] transform = new float[16];
    for (int i = 0; i < 16; i++) {
      transform[i] = 0f;
    }
    transform[0] = 2f;
    transform[5] = 3f;
    transform[10] = 1f;
    transform[15] = 1f;
    buffer.asFloatBuffer().put(transform);
    buffer.position(0);

    containerRenderer.getRenderer().applySubtreeProperties(buffer, 1);

    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
      // On Android Q+, transform is applied via setAnimationMatrix()
      Matrix animMatrix = hostView.getAnimationMatrix();
      assertNotNull("Animation matrix should be set", animMatrix);
      float[] values = new float[9];
      animMatrix.getValues(values);
      // scaleX should be 2.0 (values[0])
      // scaleY should be 3.0 (values[4])
      assertEquals(2f, values[0], 0.0001f);
      assertEquals(3f, values[4], 0.0001f);
    } else {
      // On pre-Android Q, transform is applied via individual scale properties
      assertEquals(2f, hostView.getScaleX(), 0.0001f);
      assertEquals(3f, hostView.getScaleY(), 0.0001f);
    }
  }

  @Test
  public void testUpdateAttributesAndExtraDataNoCrash() {
    containerRenderer.getRenderer().updateAttributes(mock(PropBundle.class));
    containerRenderer.getRenderer().updateExtraData(new Object());
  }

  @Test
  public void testFrameBoundsValidation() {
    // Test with negative coordinates
    containerRenderer.getRenderer().setLynxFrame(true, -10, -20, 50, 60, 0, 0);
    Rect frame = containerRenderer.getRenderer().getLynxFrame();
    assertEquals("Should handle negative left", -10, frame.left);
    assertEquals("Should handle negative top", -20, frame.top);

    // Test with zero dimensions
    containerRenderer.getRenderer().setLynxFrame(true, 0, 0, 0, 0, 0, 0);
    frame = containerRenderer.getRenderer().getLynxFrame();
    assertEquals("Should handle zero width", 0, frame.right);
    assertEquals("Should handle zero height", 0, frame.bottom);
  }

  @Test
  public void testChildLayoutWithDifferentFrameSizes() {
    // Test various frame sizes
    int[][] testFrames = {
        {0, 0, 1, 1}, // Minimal size
        {10, 20, 100, 200}, // Normal size
        {0, 0, 1000, 1000}, // Large size
        {-50, -50, 50, 50} // Negative origin
    };

    for (int[] frame : testFrames) {
      // Create a real ContainerRenderer child instead of mocking it
      ContainerRenderer child = new ContainerRenderer(realLynxContext);
      Renderer renderer = child.createRenderer(mockPlatformRendererContext, TEST_SIGN + 1);
      renderer.setRenderHost(child);
      child.setRenderer(renderer);
      child.getRenderer().setLynxFrame(true, frame[0], frame[1], frame[2], frame[3], 0, 0);

      containerRenderer.addView(child);
      containerRenderer.onLayout(true, 0, 0, 200, 200);

      // Verify the child was laid out with correct parameters
      assertEquals("Child left should be set correctly", frame[0], child.getLeft());
      assertEquals("Child top should be set correctly", frame[1], child.getTop());
      assertEquals("Child right should be set correctly", frame[2], child.getRight());
      assertEquals("Child bottom should be set correctly", frame[3], child.getBottom());

      containerRenderer.removeView(child);
    }
  }
}

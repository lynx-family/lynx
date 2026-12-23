// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.render;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import android.content.Context;
import android.content.res.Resources;
import android.graphics.PointF;
import android.graphics.Rect;
import android.util.DisplayMetrics;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.mapbuffer.ReadableMapBuffer;
import com.lynx.tasm.INativeLibraryLoader;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.behavior.Behavior;
import com.lynx.tasm.behavior.BehaviorRegistry;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.LynxUIOwner;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.image.LynxImageManager;
import com.lynx.tasm.behavior.ui.list.container.UIListContainer;
import com.lynx.tasm.behavior.ui.scroll.AndroidScrollView;
import com.lynx.tasm.behavior.ui.scroll.UIScrollView;
import com.lynx.tasm.behavior.ui.swiper.ModeCarryTransformer;
import com.lynx.tasm.behavior.ui.swiper.ModeCoverFlowTransformer;
import com.lynx.tasm.behavior.ui.swiper.ViewPager;
import com.lynx.tasm.behavior.ui.view.AndroidView;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.image.ScalingUtils;
import com.lynx.tasm.performance.PerformanceController;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.ReadOnlyBufferException;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.mockito.ArgumentCaptor;
import org.mockito.Mock;
import org.mockito.MockitoAnnotations;
import org.mockito.junit.MockitoJUnitRunner;

@RunWith(MockitoJUnitRunner.class)
public class PlatformRendererContextTest {
  private static final int IMAGE_MODE_ASPECT_FILL = 2;

  @Mock private LynxContext mockLynxContext;
  @Mock private Resources mockResources;
  @Mock private DisplayMetrics mockDisplayMetrics;
  @Mock private UIBody.UIBodyView mockBodyView;
  @Mock private BehaviorRegistry mockBehaviorRegistry;

  private boolean previousCreateViewAsync;
  private PlatformRendererContext rendererContext;
  private AtomicReference<Renderer> rootRendererRef;

  @Before
  public void setUp() {
    previousCreateViewAsync = LynxEnv.inst().getCreateViewAsync();
    MockitoAnnotations.initMocks(this);
    LynxEnv.inst().initNativeLibraries(new INativeLibraryLoader() {
      @Override
      public void loadLibrary(String libName) throws UnsatisfiedLinkError {
        System.loadLibrary(libName);
      }
    });
    when(mockLynxContext.getResources()).thenReturn(mockResources);
    when(mockResources.getDisplayMetrics()).thenReturn(mockDisplayMetrics);
    when(mockLynxContext.getScreenMetrics()).thenReturn(mockDisplayMetrics);
    mockDisplayMetrics.density = 2;
    rendererContext =
        new PlatformRendererContext(mockBodyView, mockLynxContext, mockBehaviorRegistry);

    rootRendererRef = new AtomicReference<>();
    when(mockBodyView.createRenderer(any(PlatformRendererContext.class), anyInt()))
        .thenAnswer(invocation -> {
          PlatformRendererContext context = invocation.getArgument(0);
          int sign = invocation.getArgument(1);
          return new Renderer(context, sign);
        });
    doAnswer(invocation -> {
      Renderer renderer = invocation.getArgument(0);
      rootRendererRef.set(renderer);
      return null;
    })
        .when(mockBodyView)
        .setRenderer(any(Renderer.class));
    when(mockBodyView.getRenderer()).thenAnswer(invocation -> rootRendererRef.get());
    when(mockBodyView.getView()).thenReturn(mockBodyView);
  }

  private static Object getField(Object target, String fieldName) throws Exception {
    Field field = target.getClass().getDeclaredField(fieldName);
    field.setAccessible(true);
    return field.get(target);
  }

  @Test
  public void testStickyPriorityClearsAtZeroTranslationAndSkipsRepeatedResets() {
    PlatformRendererContext context = mock(PlatformRendererContext.class);
    Renderer renderer = new Renderer(context, 99);
    clearInvocations(context);
    renderer.publishStickyOffset(0, 0, false);
    verifyNoInteractions(context);
    renderer.publishStickyOffset(0, 0, true);
    renderer.publishStickyOffset(0, 0, false);
    renderer.publishStickyOffset(0, 0, false);
    renderer.publishStickyOffset(0, 40, true);
    renderer.publishSiblingOrder(2);
    renderer.publishSiblingOrder(2);
    renderer.publishIsOnTree(false);
    renderer.publishSiblingOrder(2);
    renderer.publishStickyOffset(0, 0, false);
    verify(context).publishStickyOffset(99, 0, 0, true);
    verify(context).publishStickyOffset(99, 0, 0, false);
    verify(context).publishStickyOffset(99, 0, 40, true);
    verify(context).publishIsOnTree(99, false);
    verify(context, times(2)).publishSiblingOrder(99, 2);
    verifyNoMoreInteractions(context);
  }

  @Test
  public void testNativeWrapperPositionsExcludeHostTransformAndChildScrolling() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      Context androidContext = InstrumentationRegistry.getInstrumentation().getTargetContext();
      PlatformRendererContext context = mock(PlatformRendererContext.class);
      FrameLayout root = new FrameLayout(androidContext);
      FrameLayout wrapper = new FrameLayout(androidContext);
      AndroidView child = new AndroidView(androidContext);
      Renderer parentRenderer = new Renderer(context, 1);
      Renderer childRenderer = new Renderer(context, 2);
      parentRenderer.setRenderHost(new TestRendererHost(root, parentRenderer, 120, 0));
      LynxBaseUI uiHost = mock(LynxBaseUI.class);
      when(uiHost.isScrollable()).thenReturn(true);
      parentRenderer.setUIHost(uiHost);
      child.setRenderer(childRenderer);
      childRenderer.mParentSign = 1;
      root.addView(wrapper);
      wrapper.addView(child);
      wrapper.layout(12, 20, 400, 400);
      wrapper.scrollTo(120, 17);
      wrapper.setTranslationY(8);
      child.layout(240, 60, 340, 160);
      child.setTranslationY(30); // CSS is applied separately by hit testing.
      child.scrollTo(0, 40); // The child's own content scroll is not its origin.

      parentRenderer.publishChildPositions();
      verify(context).publishScrollOffset(1, 120, 0);
      verify(context).publishLayoutPosition(2, 252, 71);
      parentRenderer.publishChildPositions(child, 40);
      verify(context).publishLayoutPosition(2, 252, 111);
      parentRenderer.publishChildPositions(child, 0);
      verify(context, times(2)).publishLayoutPosition(2, 252, 71);

      // Circular paging can relocate a surviving host without a new display list.
      child.layout(-120, 60, -20, 160);
      parentRenderer.publishChildPositions();
      verify(context).publishLayoutPosition(2, -108, 71);
      // A moved native view must not overwrite geometry owned by another parent.
      childRenderer.mParentSign = -1;
      clearInvocations(context);
      parentRenderer.publishChildPositions();
      verify(context).publishScrollOffset(1, 120, 0);
      verifyNoMoreInteractions(context);

      // Reuse the host under plain, vertical-scroll and horizontal-scroll parents.
      AndroidScrollView vertical = new AndroidScrollView(androidContext, mock(UIScrollView.class));
      AndroidScrollView horizontal =
          new AndroidScrollView(androidContext, mock(UIScrollView.class));
      horizontal.setOrientation(AndroidScrollView.HORIZONTAL);
      int spec =
          android.view.View.MeasureSpec.makeMeasureSpec(400, android.view.View.MeasureSpec.EXACTLY);
      for (ViewGroup newRoot :
          new ViewGroup[] {new AndroidView(androidContext), vertical, horizontal}) {
        clearInvocations(context);
        childRenderer.publishSiblingOrder(3);
        childRenderer.onRemoveFromParent();
        verify(context).publishIsOnTree(2, false);
        ((ViewGroup) child.getParent()).removeView(child);
        Renderer newRenderer = new Renderer(context, 4);
        IRendererHost host = (IRendererHost) newRoot;
        host.setRenderer(newRenderer);
        newRenderer.setRenderHost(host);
        newRoot.measure(spec, spec);
        newRoot.layout(0, 0, 400, 400);
        newRoot.addView(child);
        newRoot.measure(spec, spec);
        newRoot.layout(0, 0, 400, 400);
        verify(context, never()).publishIsOnTree(2, true);
        childRenderer.mParentSign = 4;
        newRoot.requestLayout();
        newRoot.measure(spec, spec);
        newRoot.layout(0, 0, 400, 400);
        newRoot.requestLayout();
        newRoot.measure(spec, spec);
        newRoot.layout(0, 0, 400, 400);
        verify(context, times(1)).publishIsOnTree(2, true);
      }
    });
  }

  @Test
  public void testPageTransformsIncludeCSSAndClearOnReuse() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      PlatformRendererContext context = mock(PlatformRendererContext.class);
      AndroidView page =
          new AndroidView(InstrumentationRegistry.getInstrumentation().getTargetContext());
      Renderer renderer = new Renderer(context, 2);
      page.setRenderer(renderer);
      renderer.setRenderHost(page);
      page.layout(0, 0, 200, 100);
      ViewPager pager = mock(ViewPager.class);
      when(pager.getChildExpectSize()).thenReturn(200);
      ModeCarryTransformer carry = new ModeCarryTransformer();
      carry.setNormTranslationFactor(1);
      carry.transformPage(pager, page, false, 100);
      renderer.publishViewTransform(true);
      ArgumentCaptor<float[]> matrix = ArgumentCaptor.forClass(float[].class);
      verify(context).publishViewTransform(eq(2), matrix.capture());
      assertEquals(200.f, matrix.getValue()[9], 0.f);
      assertEquals(100.f, matrix.getValue()[10], 0.f);
      assertEquals(0.9f, matrix.getValue()[0], 0.001f);
      assertEquals(0.f, matrix.getValue()[2], 0.001f);

      // CSS updates must refresh the complete matrix without applying CSS twice.
      if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q) {
        clearInvocations(context);
        ByteBuffer transform = ByteBuffer.allocateDirect(68).order(ByteOrder.nativeOrder());
        transform.putInt(0);
        for (int i = 0; i < 16; i++) {
          transform.putFloat(i == 12 ? 30 : (i == 0 ? 2 : (i % 5 == 0 ? 1 : 0)));
        }
        renderer.applySubtreeProperties(transform, 1);
        verify(context).publishViewTransform(eq(2), matrix.capture());
        assertEquals(1.8f, matrix.getValue()[0], 0.001f);
        assertEquals(30.f, matrix.getValue()[2], 0.001f);
      }

      clearInvocations(context);
      carry.reset(page);
      new ModeCoverFlowTransformer().transformPage(pager, page, false, 100);
      renderer.publishViewTransform(true);
      verify(context).publishViewTransform(eq(2), matrix.capture());
      assertNotEquals(0.f, matrix.getValue()[6], 0.f);
      clearInvocations(context);
      renderer.publishViewTransform(false);
      verify(context).publishViewTransform(2, null);
      clearInvocations(context);
      renderer.publishViewTransform(true);
      renderer.onRemoveFromParent();
      verify(context).publishViewTransform(2, null);
      clearInvocations(context);
      renderer.publishIsOnTree(false);
      renderer.publishViewTransform(true);
      verify(context).publishViewTransform(eq(2), any(float[].class));
    });
  }

  @Test
  public void testNativeWrapperDrawingOrderTracksReorderingAndZ() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      Context androidContext = InstrumentationRegistry.getInstrumentation().getTargetContext();
      PlatformRendererContext context = mock(PlatformRendererContext.class);
      FrameLayout root = new FrameLayout(androidContext);
      FrameLayout appBar = new FrameLayout(androidContext);
      AndroidView header = new AndroidView(androidContext);
      AndroidView slot = new AndroidView(androidContext);
      Renderer parentRenderer = new Renderer(context, 1);
      Renderer headerRenderer = new Renderer(context, 2);
      Renderer slotRenderer = new Renderer(context, 3);
      parentRenderer.setRenderHost(new TestRendererHost(root, parentRenderer));
      header.setRenderer(headerRenderer);
      slot.setRenderer(slotRenderer);
      headerRenderer.mParentSign = slotRenderer.mParentSign = 1;
      appBar.addView(header);
      root.addView(appBar);
      root.addView(slot);
      parentRenderer.publishChildDrawingOrder();
      verify(context).publishSiblingOrder(2, 0);
      verify(context).publishSiblingOrder(3, 1);

      clearInvocations(context);
      root.bringChildToFront(appBar);
      parentRenderer.publishChildDrawingOrder();
      verify(context).publishSiblingOrder(3, 0);
      verify(context).publishSiblingOrder(2, 1);

      clearInvocations(context);
      root.bringChildToFront(slot);
      parentRenderer.publishChildDrawingOrder();
      verify(context).publishSiblingOrder(2, 0);
      verify(context).publishSiblingOrder(3, 1);

      clearInvocations(context);
      appBar.setElevation(10);
      parentRenderer.publishChildDrawingOrder();
      verify(context).publishSiblingOrder(3, 0);
      verify(context).publishSiblingOrder(2, 1);

      // A transform changing native Z must invalidate opted-in parent order.
      context.mViewHolder = new java.util.HashMap<>();
      context.mViewHolder.put(1, parentRenderer.getRendererHost());
      slotRenderer.setRenderHost(new TestRendererHost(slot, slotRenderer) {
        @Override
        public void applyRendererTransform(float[] transform) {
          slot.setTranslationZ(transform[14]);
        }
      });
      ByteBuffer transform = ByteBuffer.allocateDirect(68).order(ByteOrder.nativeOrder());
      transform.putInt(0);
      for (int i = 0; i < 16; i++) {
        transform.putFloat(i == 14 ? 20 : (i % 5 == 0 ? 1 : 0));
      }
      clearInvocations(context);
      slotRenderer.applySubtreeProperties(transform, 1);
      verify(context).publishSiblingOrder(2, 0);
      verify(context).publishSiblingOrder(3, 1);
    });
  }

  @Test
  public void testConstructorWithRootView() {
    assertNotNull(rendererContext);
    assertNotNull(rendererContext.getNativePtr());
    assertEquals(mockBodyView, rendererContext.mRootView.get());
  }

  @Test
  public void testDisplayListBufferIsReadOnly() {
    ByteBuffer storage = ByteBuffer.allocateDirect(Integer.BYTES);
    storage.order(ByteOrder.nativeOrder()).putInt(0, 42);
    ByteBuffer buffer = PlatformRendererContext.makeReadOnlyDisplayListBuffer(storage);

    assertTrue(buffer.isDirect());
    assertTrue(buffer.isReadOnly());
    assertEquals(42, buffer.order(ByteOrder.nativeOrder()).getInt(0));
    try {
      buffer.put(0, (byte) 0);
      fail("Display list buffers must be read-only");
    } catch (ReadOnlyBufferException expected) {
      // Expected: callers cannot mutate the native display list memory.
    }
  }

  @Test
  public void testSetRootView() {
    UIBody.UIBodyView newBodyView = mock(UIBody.UIBodyView.class);
    rendererContext.setRootView(newBodyView);
    assertEquals(newBodyView, rendererContext.mRootView.get());
  }

  @Test
  public void testSetNeedMarkPaintEndTiming() {
    PerformanceController performanceController = mock(PerformanceController.class);
    when(mockLynxContext.getPerfController()).thenReturn(performanceController);

    rendererContext.setNeedMarkPaintEndTiming("pipeline-id");

    verify(performanceController).setNeedMarkPaintEndTiming("pipeline-id");
  }

  @Test
  public void testUpdateImageReusesManagerForDrawingChanges() {
    LynxImageManager manager = mock(LynxImageManager.class);
    when(mockBodyView.peekImageAccordingToNodeIndex(11)).thenReturn(manager);
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getInt(1)).thenReturn(IMAGE_MODE_ASPECT_FILL);

    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 0, 100, 60, 0));

    verify(manager).setMode(IMAGE_MODE_ASPECT_FILL);
    verify(manager).setSrc("image.png");
    verify(manager).onLayoutUpdated(100, 60, 0, 0, 0, 0);
    verify(manager).onNodeReady();
    verify(manager, never()).markSrcDirty();
    verify(manager, never()).setAutoPlay(anyBoolean());
    verify(mockBodyView, never()).registerImageAccordingToNodeIndex(anyInt(), any());
  }

  @Test
  public void testUpdateImageReloadsForLoopCountWithoutChangingAutoplay() {
    LynxImageManager manager = mock(LynxImageManager.class);
    when(mockBodyView.peekImageAccordingToNodeIndex(11)).thenReturn(manager);
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getInt(10, 0)).thenReturn(3);

    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 13, 100, 60, 0));

    verify(manager).setLoopCount(3);
    verify(manager).markSrcDirty();
    verify(manager).onNodeReady();
    verify(manager, never()).setAutoPlay(anyBoolean());
  }

  @Test
  public void testImageFadeInDoesNotReloadSource() {
    LynxImageManager manager = mock(LynxImageManager.class);
    when(mockBodyView.peekImageAccordingToNodeIndex(11)).thenReturn(manager);
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getBoolean(19, false)).thenReturn(true, false);

    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 18, 100, 60, 0));
    verify(manager).setImageTransitionStyle("fadeIn");
    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 18, 100, 60, 0));
    verify(manager).setImageTransitionStyle("none");
    verify(manager, never()).markSrcDirty();
  }

  @Test
  public void testUpdateImageAppliesAndClearsLowMemoryDecode() {
    LynxImageManager manager = mock(LynxImageManager.class);
    when(mockBodyView.peekImageAccordingToNodeIndex(11)).thenReturn(manager);
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getBoolean(18, false)).thenReturn(true, false);

    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 17, 100, 60, 0));
    verify(manager).setEnableLowMemoryDecode(true);
    assertTrue(rendererContext.updateImage(11, 7, "image.png", paintInfo, 1 << 17, 100, 60, 0));
    verify(manager).setEnableLowMemoryDecode(false);
    verify(manager, times(2)).markSrcDirty();
  }

  @Test
  public void testDisableDefaultResizeKeepsImageTargetAndBackgroundPolicy() throws Exception {
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getBoolean(16, false)).thenReturn(true);
    rendererContext.createImage(7, null, paintInfo, null, 100, 60, 0, 11, false);
    LynxImageManager source = rendererContext.getImageUIMethodTarget(7);
    assertNotNull(source);
    assertEquals(true, getField(source, "mDisableDefaultResize"));

    when(paintInfo.getBoolean(16, false)).thenReturn(false);
    when(paintInfo.getBoolean(17, false)).thenReturn(true);
    rendererContext.createImage(7, null, paintInfo, null, 100, 60, 0, 12, true);
    ArgumentCaptor<LynxImageManager> background = ArgumentCaptor.forClass(LynxImageManager.class);
    verify(mockBodyView).registerImageAccordingToNodeIndex(eq(12), background.capture());
    assertEquals(true, getField(background.getValue(), "mDisableDefaultResize"));
    assertSame(source, rendererContext.getImageUIMethodTarget(7));
  }

  @Test
  public void testImageMethodRegistrationOnlyDependsOnBackgroundFlag() {
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    rendererContext.createImage(7, null, paintInfo, null, 100, 60, 0, 11, true);
    LynxImageManager source = rendererContext.getImageUIMethodTarget(7);
    assertNotNull(source);

    when(paintInfo.getBoolean(17, false)).thenReturn(true);
    rendererContext.createImage(7, null, paintInfo, null, 100, 60, 0, 12, false);
    assertSame(source, rendererContext.getImageUIMethodTarget(7));
  }

  @Test
  public void testUpdateMissingImageFallsBackToCreation() {
    assertFalse(rendererContext.updateImage(11, 7, "image.png", null, 0, 100, 60, 0));
  }

  @Test
  public void testCreateImageInitializesImageManagerWithMode() throws Exception {
    ReadableMapBuffer paintInfo = mock(ReadableMapBuffer.class);
    when(paintInfo.getInt(1)).thenReturn(IMAGE_MODE_ASPECT_FILL);
    when(paintInfo.getString(2, null)).thenReturn(null);
    when(paintInfo.getBoolean(3, false)).thenReturn(true);
    when(paintInfo.getString(5, null)).thenReturn("#ff0000");
    when(paintInfo.getString(6, null)).thenReturn("1px 2px 3px 4px");
    when(paintInfo.getDouble(7, 1.0)).thenReturn(2.0);
    when(paintInfo.getBoolean(8, false)).thenReturn(true);
    when(paintInfo.getBoolean(9, true)).thenReturn(false);
    when(paintInfo.getInt(10, 0)).thenReturn(3);
    when(paintInfo.getDouble(11, 0.0)).thenReturn(1.5);
    when(paintInfo.contains(12)).thenReturn(true);
    when(paintInfo.getInt(12)).thenReturn(2);
    when(paintInfo.getInt(13)).thenReturn(3);
    when(paintInfo.getInt(14)).thenReturn(20);
    when(paintInfo.getInt(15)).thenReturn(30);
    when(paintInfo.getBoolean(19, false)).thenReturn(true);

    JavaOnlyMap customInfo = new JavaOnlyMap();
    customInfo.putString("scene", "cover");
    rendererContext.createImage(7, null, paintInfo, customInfo, 100, 60, 0, 11, false);

    ArgumentCaptor<LynxImageManager> imageManagerCaptor =
        ArgumentCaptor.forClass(LynxImageManager.class);
    verify(mockBodyView).registerImageAccordingToNodeIndex(eq(11), imageManagerCaptor.capture());

    Field modeField = LynxImageManager.class.getDeclaredField("mMode");
    modeField.setAccessible(true);
    LynxImageManager imageManager = imageManagerCaptor.getValue();
    assertEquals(java.util.Collections.singletonMap("scene", "cover"),
        getField(imageManager, "mCustomParams"));
    assertSame(ScalingUtils.ScaleType.CENTER_CROP, modeField.get(imageManager));
    assertEquals(true, getField(imageManager, "mAutoSize"));
    assertEquals("#ff0000", getField(imageManager, "mTintColor"));
    assertEquals("1px 2px 3px 4px", getField(imageManager, "mCapInsets"));
    assertEquals("2.0", getField(imageManager, "mCapInsetsScale"));
    assertEquals(true, getField(imageManager, "mSkipRedirection"));
    assertEquals(false, getField(imageManager, "mAutoPlay"));
    assertEquals(3, getField(imageManager, "mLoopCount"));
    assertEquals(1.5f, getField(imageManager, "mImageSRScale"));
    assertEquals(new Rect(2, 3, 22, 33), getField(imageManager, "mRegionToDecode"));
    assertEquals(300, getField(imageManager, "mFadeDurationMs"));
  }

  @Test
  public void testCreatePlatformRenderer_PageType() {
    rendererContext.createPlatformRenderer(2, PlatformRendererContext.PlatformRendererType.kPage);
    assertNotNull(mockBodyView.getRenderer());
    assertEquals(2, mockBodyView.getRenderer().getSign());
    assertEquals(mockBodyView, rendererContext.mViewHolder.get(2));
  }

  @Test
  public void testCreatePlatformExtendedRendererUsesNonFlattenFallbackUI() {
    LynxUIOwner owner = mock(LynxUIOwner.class);
    UIView ui = new UIView(TestingUtils.getLynxContext());
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getNode(1)).thenReturn(ui);
    when(mockBehaviorRegistry.get("fallback")).thenReturn(new Behavior("fallback", true));
    PropBundle propBundle = mock(PropBundle.class);
    JavaOnlyMap props = new JavaOnlyMap();
    props.putDouble("opacity", 0.5);
    when(propBundle.getProps()).thenReturn(props);

    InstrumentationRegistry.getInstrumentation().runOnMainSync(
        () -> rendererContext.createPlatformExtendedRenderer(1, "fallback", propBundle));

    verify(owner).createView(1, "fallback", props, null, null, false, 1, null);
    assertSame(ui.getView(), rendererContext.mViewHolder.get(1));
    assertSame(ui, ui.getView().getRenderer().getUIHost());
  }

  private LynxUIOwner asyncOwner(String tag) {
    LynxUIOwner owner = mock(LynxUIOwner.class);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getEnableCreateViewAsync()).thenReturn(true);
    when(owner.behaviorSupportCreateAsync(tag)).thenReturn(true);
    when(mockBehaviorRegistry.get(tag)).thenReturn(new Behavior(tag));
    LynxEnv.inst().setCreateViewAsync(true);
    return owner;
  }

  @After
  public void restoreAsyncSwitch() {
    LynxEnv.inst().setCreateViewAsync(previousCreateViewAsync);
  }

  @Test
  public void testAsyncEligibilityUsesExistingSwitchesAndExcludesUnsafeHosts() {
    LynxUIOwner owner = asyncOwner("view");
    assertTrue(rendererContext.canPreparePlatformRenderer("view"));
    LynxEnv.inst().setCreateViewAsync(false);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    LynxEnv.inst().setCreateViewAsync(true);
    when(owner.getEnableCreateViewAsync()).thenReturn(false);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    when(owner.getEnableCreateViewAsync()).thenReturn(true);
    when(owner.behaviorSupportCreateAsync("view")).thenReturn(false);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    when(owner.behaviorSupportCreateAsync("view")).thenReturn(true);
    when(owner.isContextFree()).thenReturn(true);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    when(owner.isContextFree()).thenReturn(false);
    when(mockLynxContext.isFallbackProcess()).thenReturn(true);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    when(mockLynxContext.isFallbackProcess()).thenReturn(false);
    Behavior nativeBehavior = mock(Behavior.class);
    when(nativeBehavior.supportFragmentLayerRenderer()).thenReturn(true);
    when(mockBehaviorRegistry.get("view")).thenReturn(nativeBehavior);
    assertFalse(rendererContext.canPreparePlatformRenderer("view"));
    assertFalse(rendererContext.canPreparePlatformRenderer("page"));
    verify(owner, never()).prepareViewForRenderer(anyInt(), anyString(), any(), any(), any());
  }

  @Test
  public void testCompatibilityBuiltInsUseTheSameOptIn() {
    for (String tag : new String[] {"view", "text", "image", "scroll-view", "list", "list-item"}) {
      asyncOwner(tag);
      assertTrue(rendererContext.canPreparePlatformRenderer(tag));
    }
  }

  @Test
  public void testFallbackStartingAfterFlushDefersConstructionToMain() {
    LynxUIOwner owner = asyncOwner("view");
    when(owner.getNode(1)).thenReturn(new UIView(TestingUtils.getLynxContext()));
    when(mockLynxContext.isFallbackProcess()).thenReturn(true);
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    verify(owner, never()).prepareViewForRenderer(anyInt(), anyString(), any(), any(), any());
    InstrumentationRegistry.getInstrumentation().runOnMainSync(result);
    verify(owner).createView(1, "view", null, null, null, false, 1, null);
  }

  @Test
  public void testPreparationConstructsOffMainAndFinalizesBeforeBindingOnMain() {
    LynxUIOwner owner = asyncOwner("view");
    UIView ui = new UIView(TestingUtils.getLynxContext());
    when(owner.getNode(1)).thenReturn(ui);
    Runnable complete = mock(Runnable.class);
    doAnswer(invocation -> {
      assertTrue(com.lynx.tasm.utils.UIThreadUtils.isOnUiThread());
      assertNull(rendererContext.mViewHolder.get(1));
      return null;
    })
        .when(complete)
        .run();
    doAnswer(invocation -> {
      assertFalse(com.lynx.tasm.utils.UIThreadUtils.isOnUiThread());
      return complete;
    })
        .when(owner)
        .prepareViewForRenderer(1, "view", null, null, null);
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    assertNotNull(result);
    assertNull(rendererContext.mViewHolder.get(1));
    InstrumentationRegistry.getInstrumentation().runOnMainSync(result);
    verify(complete).run();
    verify(owner).prepareViewForRenderer(1, "view", null, null, null);
    verify(owner, never())
        .createView(anyInt(), anyString(), any(), any(), any(), anyBoolean(), anyInt(), any());
    assertSame(ui.getView(), rendererContext.mViewHolder.get(1));
  }

  @Test
  public void testReplacedOwnerCannotReceiveStalePreparation() {
    LynxUIOwner owner = asyncOwner("view");
    Runnable complete = mock(Runnable.class);
    when(owner.prepareViewForRenderer(1, "view", null, null, null)).thenReturn(complete);
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(mock(LynxUIOwner.class));
    InstrumentationRegistry.getInstrumentation().runOnMainSync(result);
    verify(complete, never()).run();
    assertTrue(rendererContext.mViewHolder.isEmpty());
  }

  @Test
  public void testConstructionErrorFallsBackOnMainWithoutDroppingRenderer() {
    LynxUIOwner owner = asyncOwner("view");
    UIView ui = new UIView(TestingUtils.getLynxContext());
    when(owner.getNode(1)).thenReturn(ui);
    when(owner.prepareViewForRenderer(1, "view", null, null, null))
        .thenThrow(new IllegalStateException("construction failure"));
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    assertNotNull(result);
    verify(owner, never())
        .createView(anyInt(), anyString(), any(), any(), any(), anyBoolean(), anyInt(), any());
    InstrumentationRegistry.getInstrumentation().runOnMainSync(result);
    verify(owner).prepareViewForRenderer(1, "view", null, null, null);
    verify(owner).createView(1, "view", null, null, null, false, 1, null);
    assertSame(ui.getView(), rendererContext.mViewHolder.get(1));
  }

  @Test
  public void testReentrantDestroyDuringCompletionDoesNotBindHost() {
    LynxUIOwner owner = asyncOwner("view");
    when(owner.getNode(1)).thenReturn(new UIView(TestingUtils.getLynxContext()));
    when(owner.prepareViewForRenderer(1, "view", null, null, null))
        .thenReturn(() -> rendererContext.destroy());
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(result);
    assertTrue(rendererContext.mViewHolder.isEmpty());
  }

  @Test
  public void testDestroyRejectsFinalizationAndFurtherConstruction() {
    LynxUIOwner owner = asyncOwner("view");
    Runnable complete = mock(Runnable.class);
    when(owner.prepareViewForRenderer(1, "view", null, null, null)).thenReturn(complete);
    Runnable result = rendererContext.preparePlatformRenderer(1, "view", null);
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      rendererContext.destroy();
      result.run();
    });
    assertNull(rendererContext.preparePlatformRenderer(1, "view", null));
    verify(owner).prepareViewForRenderer(1, "view", null, null, null);
    verify(complete, never()).run();
    assertTrue(rendererContext.mViewHolder.isEmpty());
  }

  @Test
  public void testSynchronousFallbackSkipsBackgroundPreparationAndCreatesOnMain() {
    LynxUIOwner owner = asyncOwner("view");
    UIView ui = new UIView(TestingUtils.getLynxContext());
    when(owner.getNode(1)).thenReturn(ui);
    Runnable fallback = rendererContext.preparePlatformRenderer(1, "view", null, false);
    assertNotNull(fallback);
    verify(owner, never()).prepareViewForRenderer(anyInt(), anyString(), any(), any(), any());
    InstrumentationRegistry.getInstrumentation().runOnMainSync(fallback);
    verify(owner).createView(1, "view", null, null, null, false, 1, null);
    assertSame(ui.getView(), rendererContext.mViewHolder.get(1));
  }

  @Test
  public void testInsertPlatformRenderer_AddAtEnd() {
    ViewGroup mockParentView = mock(ViewGroup.class);
    ViewGroup mockChildView = mock(ViewGroup.class);
    when(mockParentView.getChildCount()).thenReturn(2);
    Renderer childRenderer = new Renderer(rendererContext, 2);
    IRendererHost parentHost = createHost(mockParentView);
    IRendererHost childHost = createHost(mockChildView, childRenderer);
    rendererContext.mViewHolder.put(1, parentHost);
    rendererContext.mViewHolder.put(2, childHost);

    rendererContext.insertPlatformRenderer(1, 2, -1, false);
    verify(mockParentView).addView(mockChildView);
    assertEquals(1, childRenderer.mParentSign);
    rendererContext.removePlatformRendererFromParent(1, 2, false);
    assertEquals(-1, childRenderer.mParentSign);
  }

  @Test
  public void testInsertPlatformRenderer_AddAtIndex() {
    ViewGroup mockParentView = mock(ViewGroup.class);
    ViewGroup mockChildView = mock(ViewGroup.class);
    when(mockParentView.getChildCount()).thenReturn(5);
    IRendererHost parentHost = createHost(mockParentView);
    IRendererHost childHost = createHost(mockChildView);
    rendererContext.mViewHolder.put(1, parentHost);
    rendererContext.mViewHolder.put(2, childHost);

    rendererContext.insertPlatformRenderer(1, 2, 3, false);
    verify(mockParentView).addView(mockChildView, 3);
  }

  @Test
  public void testInsertPlatformRenderer_ReparentViewWithItsSubtree() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout oldParent = new FrameLayout(context);
    FrameLayout parent = new FrameLayout(context);
    FrameLayout child = new FrameLayout(context);
    FrameLayout grandchild = new FrameLayout(context);
    FrameLayout first = new FrameLayout(context);
    FrameLayout last = new FrameLayout(context);
    oldParent.addView(child);
    child.addView(grandchild);
    parent.addView(first);
    parent.addView(last);
    // The old renderer may be gone while its ViewGroup still owns the View.
    rendererContext.mViewHolder.put(1, createHost(parent));
    rendererContext.mViewHolder.put(2, createHost(child));

    rendererContext.insertPlatformRenderer(1, 2, 1, false);

    assertEquals(0, oldParent.getChildCount());
    assertSame(parent, child.getParent());
    assertEquals(3, parent.getChildCount());
    assertSame(first, parent.getChildAt(0));
    assertSame(child, parent.getChildAt(1));
    assertSame(last, parent.getChildAt(2));
    assertEquals(1, child.getChildCount());
    assertSame(grandchild, child.getChildAt(0));
    assertSame(child, grandchild.getParent());
  }

  @Test
  public void testInsertPlatformRenderer_ReordersWithinSameParent() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout parent = new FrameLayout(context);
    FrameLayout child = new FrameLayout(context);
    FrameLayout sibling = new FrameLayout(context);
    parent.addView(child);
    parent.addView(sibling);
    rendererContext.mViewHolder.put(1, createHost(parent));
    rendererContext.mViewHolder.put(2, createHost(child));

    // Reinserting an attached View must move it to the requested position.
    rendererContext.insertPlatformRenderer(1, 2, 1, false);

    assertEquals(2, parent.getChildCount());
    assertSame(sibling, parent.getChildAt(0));
    assertSame(child, parent.getChildAt(1));
    assertSame(parent, child.getParent());
  }

  @Test
  public void testInsertPlatformRenderer_UpdatesUIOwnerWhenRequested() {
    LynxUIOwner owner = mock(LynxUIOwner.class);
    LynxBaseUI parentUI = mock(LynxBaseUI.class);
    LynxBaseUI childUI = mock(LynxBaseUI.class);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getNode(1)).thenReturn(parentUI);
    when(owner.getNode(2)).thenReturn(childUI);
    rendererContext.insertPlatformRenderer(1, 2, -1, true);

    verify(owner).insert(1, 2, -1);
  }

  @Test
  public void testInvalidatePlatformRenderer() {
    ViewGroup mockView = mock(ViewGroup.class);
    IRendererHost host = createHost(mockView);
    rendererContext.mViewHolder.put(1, host);
    rendererContext.invalidatePlatformRenderer(1);
    verify(mockView).invalidate();
  }

  @Test
  public void testGetTargetWidthHeight() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout view = new FrameLayout(context);
    view.layout(0, 0, 50, 60);
    IRendererHost host = createHost(view);
    rendererContext.mViewHolder.put(1, host);

    assertEquals(50, rendererContext.getTargetWidth(1));
    assertEquals(60, rendererContext.getTargetHeight(1));

    assertEquals(0, rendererContext.getTargetWidth(99));
    assertEquals(0, rendererContext.getTargetHeight(99));
  }

  @Test
  public void testOnlyScrollHostsPublishOffsetsAndRestoreOnReattach() {
    PlatformRendererContext context = mock(PlatformRendererContext.class);
    Renderer renderer = new Renderer(context, 1);
    IRendererHost host = mock(IRendererHost.class);
    ViewGroup view = mock(ViewGroup.class);
    when(host.getView()).thenReturn(view);
    renderer.setRenderHost(host);
    clearInvocations(context);
    renderer.publishHostScrollOffset();
    renderer.publishChildPositions();
    verifyNoInteractions(context);

    LynxBaseUI uiHost = mock(LynxBaseUI.class);
    when(uiHost.isScrollable()).thenReturn(true);
    renderer.setUIHost(uiHost);
    when(host.getRenderer()).thenReturn(renderer);
    rendererContext.mViewHolder.put(1, host);
    rendererContext.mViewHolder.put(2, createHost(mock(ViewGroup.class)));
    rendererContext.insertPlatformRenderer(2, 1, -1, false);
    verify(context).publishScrollOffset(1, 0, 0);

    renderer.publishIsOnTree(false);
    when(host.getRendererHostScrollY()).thenReturn(70);
    rendererContext.insertPlatformRenderer(2, 1, -1, false);
    verify(context, never()).publishScrollOffset(1, 0, 70);
    renderer.publishIsOnTree(true);
    renderer.publishIsOnTree(true);
    verify(context).publishScrollOffset(1, 0, 70);

    renderer.setUIHost(mock(UIListContainer.class));
    renderer.publishHostScrollOffset();
    verify(context, times(2)).publishScrollOffset(1, 0, 70);
    renderer.setUIHost(null);
    when(host.isRendererHostScrollContainer()).thenReturn(true);
    when(host.getRendererHostScrollX()).thenReturn(15);
    renderer.publishHostScrollOffset();
    verify(context).publishScrollOffset(1, 15, 70);

    AndroidScrollView horizontal = mock(AndroidScrollView.class);
    when(horizontal.getRealScrollX()).thenReturn(120);
    renderer.setRenderHost(horizontal);
    renderer.publishHostScrollOffset();
    verify(context).publishScrollOffset(1, 120, 0);
  }

  @Test
  public void testConvertPointInViewToScreenDelegatesToRendererHost() {
    IRendererHost host = mock(IRendererHost.class);
    PointF point = new PointF(1, 2);
    PointF convertedPoint = new PointF(3, 4);
    when(host.convertPointInRendererHostToScreen(point)).thenReturn(convertedPoint);
    rendererContext.mViewHolder.put(1, host);

    assertSame(convertedPoint, rendererContext.convertPointInViewToScreen(1, point));
    verify(host).convertPointInRendererHostToScreen(point);
  }

  @Test
  public void testConvertPointInViewToScreenReturnsPointWhenHostMissing() {
    PointF point = new PointF(1, 2);

    assertSame(point, rendererContext.convertPointInViewToScreen(99, point));
  }

  @Test
  public void testDefaultRendererHostConvertPointReturnsPointWhenViewMissing() {
    IRendererHost host = new TestRendererHost(null);
    PointF point = new PointF(1, 2);

    assertSame(point, host.convertPointInRendererHostToScreen(point));
  }

  @Test
  public void testUpdatePlatformRendererFrame() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout view = spy(new FrameLayout(context));
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(view, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    rendererContext.updatePlatformRendererFrame(
        1, true, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    verify(renderer).setLynxFrame(true, 1, 2, 1 + 3, 2 + 4, 5, 6);
    verify(view).requestLayout();
    verify(renderer).invalidate(Renderer.INVALIDATE_PARENT | Renderer.INVALIDATE_DISPLAY_LIST);
  }

  @Test
  public void testUpdatePlatformRendererFrameUpdatesFallbackLayoutWithRenderOffset() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout view = spy(new FrameLayout(context));
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(view, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    LynxUIOwner owner = mock(LynxUIOwner.class);
    LynxBaseUI node = mock(LynxBaseUI.class);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getNode(1)).thenReturn(node);

    rendererContext.updatePlatformRendererFrame(
        1, true, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18);

    verify(owner).updateLayout(eq(1), eq(6), eq(8), eq(3), eq(4), eq(7), eq(8), eq(9), eq(10),
        eq(11), eq(12), eq(13), eq(14), eq(15), eq(16), eq(17), eq(18), isNull(), isNull(), eq(0f),
        eq(1));
  }

  @Test
  public void testUpdatePlatformRendererFrameSyncsPageRootLayoutWithoutUIOwner() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout view = spy(new FrameLayout(context));
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(view, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    LynxUIOwner owner = mock(LynxUIOwner.class);
    UIBody uiBody = TestingUtils.getUIBody(TestingUtils.getLynxContext());
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(mockLynxContext.getUIBody()).thenReturn(uiBody);
    when(owner.getRootSign()).thenReturn(1);
    when(owner.getNode(1)).thenReturn(uiBody);

    rendererContext.updatePlatformRendererFrame(
        1, true, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18);

    // The page root only syncs the minimal layout fields, without the UIOwner layout path.
    assertEquals(6, uiBody.getLeft());
    assertEquals(8, uiBody.getTop());
    assertEquals(3, uiBody.getWidth());
    assertEquals(4, uiBody.getHeight());
    assertEquals(3, uiBody.getLatestWidth());
    assertEquals(4, uiBody.getLatestHeight());
    verify(owner, never())
        .updateLayout(anyInt(), anyInt(), anyInt(), anyInt(), anyInt(), anyInt(), anyInt(),
            anyInt(), anyInt(), anyInt(), anyInt(), anyInt(), anyInt(), anyInt(), anyInt(),
            anyInt(), anyInt(), any(), any(), anyFloat(), anyInt());
  }

  @Test
  public void testUpdatePlatformRendererAttributes() {
    ViewGroup mockView = mock(ViewGroup.class);
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(mockView, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    PropBundle propBundle = mock(PropBundle.class);
    rendererContext.updatePlatformRendererAttributes(1, propBundle);

    verify(renderer).updateAttributes(propBundle);
  }

  @Test
  public void testUpdatePlatformRendererAttributesKeepsFallbackUINonFlattened() {
    ViewGroup mockView = mock(ViewGroup.class);
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(mockView, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    LynxUIOwner owner = mock(LynxUIOwner.class);
    LynxBaseUI ui = mock(LynxBaseUI.class);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getNode(1)).thenReturn(ui);

    PropBundle propBundle = mock(PropBundle.class);
    rendererContext.updatePlatformRendererAttributes(1, propBundle);

    verify(owner).updateProperties(eq(1), eq(false), isNull(), isNull(), isNull());
    verify(renderer).updateAttributes(propBundle);
  }

  @Test
  public void testUpdatePlatformRendererSubtreeProperties() {
    ViewGroup mockView = mock(ViewGroup.class);
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    doNothing().when(renderer).applySubtreeProperties(any(ByteBuffer.class), anyInt());
    IRendererHost host = createHost(mockView, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    ByteBuffer buffer = ByteBuffer.allocate(68).order(ByteOrder.nativeOrder());
    rendererContext.updatePlatformRendererSubtreeProperties(1, buffer, 1);

    verify(renderer).applySubtreeProperties(buffer, 1);
  }

  @Test
  public void testUpdatePlatformExtraData() {
    ViewGroup mockView = mock(ViewGroup.class);
    Renderer renderer = spy(new Renderer(rendererContext, 1));
    IRendererHost host = createHost(mockView, renderer);
    renderer.setRenderHost(host);
    rendererContext.mViewHolder.put(1, host);

    Object extraData = new Object();
    rendererContext.updatePlatformExtraData(1, extraData);

    verify(renderer).updateExtraData(extraData);
  }

  @Test
  public void testRemovePlatformRendererFromParent() {
    Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    FrameLayout parent = new FrameLayout(context);
    FrameLayout child = new FrameLayout(context);
    parent.addView(child);
    IRendererHost childHost = createHost(child);
    rendererContext.mViewHolder.put(1, childHost);

    rendererContext.removePlatformRendererFromParent(-1, 1, false);
    assertEquals(0, parent.getChildCount());
    assertNull(child.getParent());
  }

  @Test
  public void testRemovePlatformRendererFromParent_UpdatesUIOwnerWhenRequested() {
    LynxUIOwner owner = mock(LynxUIOwner.class);
    LynxBaseUI parentUI = mock(LynxBaseUI.class);
    LynxBaseUI childUI = mock(LynxBaseUI.class);
    when(mockLynxContext.getLynxUIOwner()).thenReturn(owner);
    when(owner.getNode(1)).thenReturn(parentUI);
    when(owner.getNode(2)).thenReturn(childUI);
    rendererContext.removePlatformRendererFromParent(1, 2, true);

    verify(owner).remove(1, 2);
  }

  private IRendererHost createHost(ViewGroup view) {
    return new TestRendererHost(view);
  }

  private IRendererHost createHost(ViewGroup view, Renderer renderer) {
    return new TestRendererHost(view, renderer);
  }

  private static class TestRendererHost implements IRendererHost {
    private final ViewGroup view;
    private final int scrollX;
    private final int scrollY;
    private Renderer renderer;

    TestRendererHost(ViewGroup view) {
      this(view, null);
    }

    TestRendererHost(ViewGroup view, Renderer renderer) {
      this(view, renderer, 0, 0);
    }

    TestRendererHost(ViewGroup view, Renderer renderer, int scrollX, int scrollY) {
      this.view = view;
      this.renderer = renderer;
      this.scrollX = scrollX;
      this.scrollY = scrollY;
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
    public ViewGroup getView() {
      return view;
    }

    @Override
    public int getRendererHostScrollX() {
      return scrollX;
    }

    @Override
    public int getRendererHostScrollY() {
      return scrollY;
    }

    @Override
    public Renderer createRenderer(PlatformRendererContext platformRendererContext, int sign) {
      return renderer != null ? renderer : new Renderer(platformRendererContext, sign);
    }
  }
}

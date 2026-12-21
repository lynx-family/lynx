// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.image;

import static org.junit.Assert.*;
import static org.mockito.Mockito.any;
import static org.mockito.Mockito.doAnswer;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.spy;
import static org.mockito.Mockito.times;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import android.graphics.Canvas;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.View;
import androidx.test.annotation.UiThreadTest;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.LynxError;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.render.IRendererHost;
import com.lynx.tasm.behavior.render.RoundedRectangle;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.utils.BackgroundDrawable;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.event.LynxCustomEvent;
import com.lynx.tasm.image.ImageContent;
import com.lynx.tasm.image.LynxImageConfig;
import com.lynx.tasm.image.LynxImageRequestDelegate;
import com.lynx.tasm.image.LynxScaleTypeDrawable;
import com.lynx.tasm.image.ScalingUtils;
import com.lynx.tasm.image.model.ImageRequestInfo;
import com.lynx.tasm.image.model.LynxImageFetcher;
import com.lynx.tasm.resourceprovider.media.LynxMediaResourceFetcher;
import com.lynx.tasm.resourceprovider.media.OptionalBool;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.mockito.ArgumentCaptor;

public class LynxImageManagerTest {
  private LynxContext mContext;

  @Before
  public void setUp() {
    mContext = TestingUtils.getLynxContext();
  }

  @After
  public void tearDown() {}

  @Test
  public void contentLengthOverrideDefaultsToFalseWhenRemoved() {
    LynxContext context = spy(mContext);
    LynxImageFetcher loader = mock(LynxImageFetcher.class);
    when(context.getImageFetcher()).thenReturn(loader);
    LynxImageManager manager = new LynxImageManager(context);
    String prop = PropsConstants.ANDROID_SKIP_CONTENT_LENGTH_CHECK;
    manager.setSrc("https://example.com/initial.png");
    manager.tryFetchImageFromService(100, 80);
    for (Boolean value : new Boolean[] {false, true, null}) {
      manager.updatePropertiesInterval(JavaOnlyMap.from(Collections.singletonMap(prop, value)));
      manager.setSrc("https://example.com/" + value + ".png");
      manager.tryFetchImageFromService(100, 80);
    }
    ArgumentCaptor<ImageRequestInfo> captor = ArgumentCaptor.forClass(ImageRequestInfo.class);
    verify(loader, times(4)).loadImage(captor.capture(), any(), any(), any());
    List<ImageRequestInfo> requests = captor.getAllValues();
    assertFalse(requests.get(0).hasSkipContentLengthCheck());
    assertTrue(requests.get(1).hasSkipContentLengthCheck());
    assertFalse(requests.get(1).isSkipContentLengthCheck());
    assertTrue(requests.get(2).hasSkipContentLengthCheck());
    assertTrue(requests.get(2).isSkipContentLengthCheck());
    assertTrue(requests.get(3).hasSkipContentLengthCheck());
    assertFalse(requests.get(3).isSkipContentLengthCheck());
  }

  @Test
  public void repeatedOriginalSrcKeepsRedirectedImage() {
    String src = "https://example.com/animation.webp";
    String redirected = "file:///animation.webp";
    LynxContext context = spy(mContext);
    LynxMediaResourceFetcher media = mock(LynxMediaResourceFetcher.class);
    when(context.getMediaResourceFetcher()).thenReturn(media);
    when(context.isEnableCheckLocalImage()).thenReturn(true);
    when(media.isLocalResource(src)).thenReturn(OptionalBool.TRUE);
    when(media.shouldRedirectUrl(any())).thenReturn(redirected);

    LynxImageManager manager = new LynxImageManager(context);
    manager.setSrc(src);
    manager.updateRedirectCheckResult();
    manager.updateNodeProps();
    assertEquals(redirected, manager.getSrc());

    manager.setSrc(src);
    manager.updateRedirectCheckResult();
    assertEquals(redirected, manager.getSrc());
    verify(media).shouldRedirectUrl(any());
  }

  @Test
  public void onlyRendererMainImageResolvesUrlAtRequestTime() {
    String src = "https://example.com/image.png";
    String redirected = "file:///image.png";
    LynxContext context = spy(mContext);
    LynxImageFetcher loader = mock(LynxImageFetcher.class);
    LynxMediaResourceFetcher media = mock(LynxMediaResourceFetcher.class);
    when(context.getImageFetcher()).thenReturn(loader);
    when(context.getMediaResourceFetcher()).thenReturn(media);
    when(context.isEnableCheckLocalImage()).thenReturn(true);
    when(media.isLocalResource(src)).thenReturn(OptionalBool.TRUE);
    when(media.shouldRedirectUrl(any())).thenReturn(redirected);

    LynxImageManager renderer = new LynxImageManager(context, true);
    renderer.setSrc(src);
    renderer.tryFetchImageFromService(100, 80);
    assertEquals(src, renderer.getSrc());
    renderer.setSkipRedirection(true);
    renderer.tryFetchImageFromService(100, 80);
    LynxImageManager ordinary = new LynxImageManager(context);
    ordinary.setSrc(src);
    ordinary.tryFetchImageFromService(100, 80);

    ArgumentCaptor<ImageRequestInfo> requests = ArgumentCaptor.forClass(ImageRequestInfo.class);
    verify(loader, times(3)).loadImage(requests.capture(), any(), any(), any());
    assertEquals(redirected, requests.getAllValues().get(0).getUrl());
    assertEquals(src, requests.getAllValues().get(1).getUrl());
    assertEquals(src, requests.getAllValues().get(2).getUrl());
    verify(media).isLocalResource(src);
    verify(media).shouldRedirectUrl(any());
  }

  @Test
  @UiThreadTest
  public void rendererLoadsRedirectedPlaceholderOnce() {
    String placeholder = "app-image://preview";
    String redirected = "file:///preview.png";
    LynxContext context = spy(mContext);
    LynxImageFetcher loader = mock(LynxImageFetcher.class);
    LynxMediaResourceFetcher media = mock(LynxMediaResourceFetcher.class);
    when(context.getImageFetcher()).thenReturn(loader);
    when(context.getMediaResourceFetcher()).thenReturn(media);
    when(context.isEnableCheckLocalImage()).thenReturn(true);
    when(media.isLocalResource(placeholder)).thenReturn(OptionalBool.TRUE);
    LynxImageManager renderer = new LynxImageManager(context, true);
    renderer.setSrc("");
    renderer.setPlaceholder(placeholder);

    when(media.shouldRedirectUrl(any())).thenReturn(redirected);
    renderer.tryFetchImageFromService(100, 80);
    renderer.tryFetchPlaceholderFromService(100, 80);

    verify(media).isLocalResource(placeholder);
    verify(media, never()).isLocalResource("");
    verify(media).shouldRedirectUrl(any());
    ArgumentCaptor<ImageRequestInfo> request = ArgumentCaptor.forClass(ImageRequestInfo.class);
    verify(loader).loadImage(request.capture(), any(), any(), any());
    assertEquals(redirected, request.getValue().getUrl());
  }

  @Test
  public void rendererDestroyedDuringRequestPreparationSkipsLoad() {
    LynxContext context = spy(mContext);
    LynxImageFetcher loader = mock(LynxImageFetcher.class);
    LynxImageRequestDelegate delegate = mock(LynxImageRequestDelegate.class);
    EventEmitter emitter = mock(EventEmitter.class);
    LynxImageConfig config = new LynxImageConfig();
    config.setImageRequestDelegate(delegate);
    when(context.getLynxImageConfig()).thenReturn(config);
    when(context.getImageFetcher()).thenReturn(loader);
    when(context.getEventEmitter()).thenReturn(emitter);

    LynxImageManager renderer = new LynxImageManager(context, true);
    renderer.setSrc("https://example.com/image.png");
    renderer.setSkipRedirection(true);
    renderer.setFallbackSign(42);
    renderer.setEventMask(1 << 5); // loadstart
    when(delegate.prepareImageRequest(any())).thenAnswer(invocation -> {
      InstrumentationRegistry.getInstrumentation().runOnMainSync(renderer::destroy);
      return null;
    });

    renderer.tryFetchImageFromService(100, 80);
    verify(delegate).prepareImageRequest(any());
    verify(emitter, never()).sendCustomEvent(any());
    verify(loader, never()).loadImage(any(), any(), any(), any());
  }

  @Test
  @UiThreadTest
  public void hiddenImageUpdatesBoundsAndSkipsDrawing() throws Exception {
    LynxImageManager manager = new LynxImageManager(mContext);
    LynxScaleTypeDrawable drawable = mock(LynxScaleTypeDrawable.class);
    Field image = LynxImageManager.class.getDeclaredField("mImageDrawable");
    image.setAccessible(true);
    image.set(manager, drawable);
    Field flags = LynxImageManager.class.getDeclaredField("dirtyFlags");
    flags.setAccessible(true);
    Field sampling = LynxImageManager.class.getDeclaredField("DOWN_SAMPLING_SCALE_CHANGED");
    sampling.setAccessible(true);

    manager.onLayoutUpdated(317, 259, 0, 0, 0, 0);
    manager.updateDrawingBoundsIfNeeded();
    flags.setLong(manager, 0);

    manager.onLayoutUpdated(0, 0, 0, 0, 0, 0);
    manager.updateDrawingBoundsIfNeeded();
    verify(drawable).setBounds(new Rect(0, 0, 0, 0));
    Canvas canvas = new Canvas();
    manager.onDraw(canvas);
    verify(drawable, never()).draw(any(Canvas.class));
    assertEquals(0L, flags.getLong(manager));

    manager.onLayoutUpdated(317, 259, 0, 0, 0, 0);
    manager.updateDrawingBoundsIfNeeded();
    assertNotEquals(0L, flags.getLong(manager) & sampling.getLong(null));
    manager.onDraw(canvas);
    verify(drawable).draw(canvas);

    manager.onLayoutUpdated(400, 300, 0, 0, 0, 0);
    assertNotEquals(0L, flags.getLong(manager) & sampling.getLong(null));
  }

  @Test
  @UiThreadTest
  public void imageInvalidationUsesRendererHostInsteadOfOrdinaryView() {
    IRendererHost host = mock(IRendererHost.class);
    View view = mock(View.class);
    LynxImageManager manager = new LynxImageManager(mContext);
    manager.setView(view);
    manager.setRendererHost(host);
    manager.invalidate();

    verify(host).invalidateForRenderer();
    verify(view, never()).invalidate();
  }

  @Test
  @UiThreadTest
  public void imageInvalidationStillSupportsOrdinaryViews() {
    View view = mock(View.class);
    LynxImageManager manager = new LynxImageManager(mContext);
    manager.setView(view);
    manager.invalidate();
    verify(view).invalidate();
  }

  @Test
  @UiThreadTest
  public void cuiLoadStartPrecedesLoad() throws Exception {
    assertLoadStartPrecedesLoad(true);
  }

  @Test
  @UiThreadTest
  public void ordinaryLoadStartPrecedesLoad() throws Exception {
    assertLoadStartPrecedesLoad(false);
  }

  private void assertLoadStartPrecedesLoad(boolean cui) throws Exception {
    LynxContext context = spy(mContext);
    EventEmitter emitter = mock(EventEmitter.class);
    when(context.getEventEmitter()).thenReturn(emitter);
    List<LynxCustomEvent> events = new ArrayList<>();
    doAnswer(invocation -> {
      events.add(invocation.getArgument(0));
      return null;
    })
        .when(emitter)
        .sendCustomEvent(any());
    LynxImageManager manager = new LynxImageManager(context);
    if (cui) {
      manager.setFallbackSign(42);
      manager.setEventMask((1 << 5) | LynxImageManager.kFlagImageLoadEvent);
    } else {
      LynxBaseUI ui = mock(LynxBaseUI.class);
      when(ui.getSign()).thenReturn(42);
      manager.setLynxBaseUI(ui);
      Map<String, EventsListener> listeners = new HashMap<>();
      listeners.put("loadstart", mock(EventsListener.class));
      listeners.put("load", mock(EventsListener.class));
      manager.setEvents(listeners);
    }
    manager.setSrc("https://example.com/source.png");
    LynxImageLoader loader = mock(LynxImageLoader.class);
    Field loaderField = LynxImageManager.class.getDeclaredField("mImageLoader");
    loaderField.setAccessible(true);
    loaderField.set(manager, loader);
    doAnswer(invocation -> {
      assertEquals(1, events.size());
      manager.onImageLoadSuccess(100, 80);
      return null;
    })
        .when(loader)
        .fetchImage(any(), any(), any(), any());

    manager.tryFetchImageFromService(100, 80);
    assertEquals(2, events.size());
    assertEquals("loadstart", events.get(0).getName());
    assertEquals(42, events.get(0).getTag());
    assertEquals("https://example.com/source.png", events.get(0).eventParams().get("url"));
    assertEquals("load", events.get(1).getName());
  }

  @Test
  public void clearingTintColorRemovesPreviousFilter() throws Exception {
    LynxImageManager manager = new LynxImageManager(mContext);
    Field field = LynxImageManager.class.getDeclaredField("mColorFilter");
    field.setAccessible(true);
    manager.setTintColor("#ff0000");
    assertNotNull(field.get(manager));
    manager.setTintColor(null);
    assertNull(field.get(manager));
  }

  @Test
  @UiThreadTest
  public void changingModePreservesCapInsets() throws Exception {
    LynxImageManager manager = new LynxImageManager(mContext);
    LynxScaleTypeDrawable drawable =
        new LynxScaleTypeDrawable(mock(ImageContent.class), ScalingUtils.ScaleType.FIT_XY);
    Field drawableField = LynxImageManager.class.getDeclaredField("mImageDrawable");
    drawableField.setAccessible(true);
    drawableField.set(manager, drawable);

    manager.setCapInsets("10px 20px 30px 40px");
    manager.setCapInsetsScale("2");
    manager.updateNodeProps();

    manager.setMode("aspectFit");
    manager.updateNodeProps();

    assertSame(drawable, drawableField.get(manager));
    assertSame(ScalingUtils.ScaleType.FIT_CENTER, drawable.getScaleType());
    Field capInsetsField = LynxScaleTypeDrawable.class.getDeclaredField("mCapInsets");
    capInsetsField.setAccessible(true);
    assertEquals("10px 20px 30px 40px", capInsetsField.get(drawable));
    Field capInsetsScaleField = LynxScaleTypeDrawable.class.getDeclaredField("mCapInsetsScale");
    capInsetsScaleField.setAccessible(true);
    assertEquals("2", capInsetsScaleField.get(drawable));
  }

  private BackgroundDrawable.RoundRectPath getRoundRectPath(LynxImageManager manager) {
    BackgroundDrawable.RoundRectPath path = null;
    try {
      Field field = LynxImageManager.class.getDeclaredField("mInnerClipPathForBorderRadius");
      field.setAccessible(true);
      path = (BackgroundDrawable.RoundRectPath) field.get(manager);
    } catch (NoSuchFieldException | IllegalAccessException e) {
      fail(e.toString());
    }
    return path;
  }

  private Path getPath(BackgroundDrawable.RoundRectPath roundRectPath) {
    Path path = null;
    try {
      Field field = BackgroundDrawable.RoundRectPath.class.getDeclaredField("path");
      field.setAccessible(true);
      path = (Path) field.get(roundRectPath);
    } catch (NoSuchFieldException | IllegalAccessException e) {
      fail(e.toString());
    }
    return path;
  }

  private RectF convertToRectF(Rect rect) {
    return new RectF(rect.left, rect.top, rect.right, rect.bottom);
  }

  private boolean isPathEqual(Path p1, Path p2) {
    if (p1 == p2)
      return true;

    Path result = new Path();
    // Perform XOR operation between p1 and p2, store the result in 'result'
    // If the two shapes are identical, the XOR result should be empty
    boolean success = result.op(p1, p2, Path.Op.XOR);

    if (success) {
      return result.isEmpty();
    }
    return false;
  }

  @Test
  public void getModeFromInt() {
    LynxImageManager manager = new LynxImageManager(mContext);

    assertSame(ScalingUtils.ScaleType.FIT_XY, manager.getMode(0));
    assertSame(ScalingUtils.ScaleType.FIT_CENTER, manager.getMode(1));
    assertSame(ScalingUtils.ScaleType.CENTER_CROP, manager.getMode(2));
    assertSame(ScalingUtils.ScaleType.CENTER, manager.getMode(3));
    assertSame(ScalingUtils.ScaleType.FIT_XY, manager.getMode(-1));
  }

  @Test
  public void fixedModesPreserveExplicitAutoSize() throws Exception {
    LynxImageManager manager = new LynxImageManager(mContext);
    java.lang.reflect.Method autoSize = LynxImageManager.class.getDeclaredMethod("usesAutoSize");
    autoSize.setAccessible(true);
    assertSame(ScalingUtils.ScaleType.FIT_CENTER, manager.getMode("widthFix"));
    assertSame(ScalingUtils.ScaleType.FIT_CENTER, manager.getMode("heightFix"));

    manager.setMode("widthFix");
    manager.setAutoSize(false);
    assertTrue((boolean) autoSize.invoke(manager));
    manager.setMode("heightFix");
    assertTrue((boolean) autoSize.invoke(manager));
    manager.setMode("aspectFit");
    assertFalse((boolean) autoSize.invoke(manager));

    manager.setAutoSize(true);
    manager.setMode("widthFix");
    manager.setMode("aspectFill");
    assertTrue((boolean) autoSize.invoke(manager));
    manager.setAutoSize(false);
    assertFalse((boolean) autoSize.invoke(manager));
  }

  @Test
  public void updateInnerClipPathForBorderRadius() {
    RectF rectF = new RectF(1.1f, 1.1f, 10.2f, 10.2f);
    float[] borders = new float[8];
    borders[0] = 1.0f;
    borders[1] = 1.0f;
    borders[2] = 1.0f;
    borders[3] = 1.0f;
    borders[4] = 1.0f;
    borders[5] = 1.0f;
    borders[6] = 1.0f;
    borders[7] = 1.0f;
    RoundedRectangle roundedRect = new RoundedRectangle(rectF, borders);

    LynxImageManager manager = new LynxImageManager(mContext);
    manager.updateInnerClipPathForBorderRadius(roundedRect);
    BackgroundDrawable.RoundRectPath roundRectPath = getRoundRectPath(manager);
    assertNotNull(roundRectPath);

    Path path = getPath(roundRectPath);
    Path expectPath = new Path();
    expectPath.addRoundRect(
        convertToRectF(roundedRect.getRect()), roundedRect.getBorderRadii(), Path.Direction.CW);
    assertTrue(isPathEqual(path, expectPath));

    manager.updateInnerClipPathForBorderRadius(null);
    roundRectPath = getRoundRectPath(manager);
    assertNull(roundRectPath);
  }

  private LynxImageManager reloadManager(EventEmitter emitter) {
    mContext.setEventEmitter(emitter);
    LynxImageManager manager = new LynxImageManager(mContext);
    manager.setFallbackSign(42);
    manager.setEventMask(
        LynxImageManager.kFlagImageLoadEvent | LynxImageManager.kFlagImageErrorEvent);
    manager.setSrc("https://example.com/image.png");
    // Zero size defers the request, but consumes the initial property changes.
    manager.onNodeReady();
    return manager;
  }

  @Test
  @UiThreadTest
  public void reloadReplaysLoadOnlyAfterReloadLifecycle() {
    EventEmitter emitter = mock(EventEmitter.class);
    LynxImageManager manager = reloadManager(emitter);
    manager.onImageLoadSuccess(80, 40);
    manager.onPatchFinish();
    verify(emitter).sendCustomEvent(any(LynxCustomEvent.class));

    manager.onNodeReload();
    manager.setSrc("https://example.com/image.png");
    manager.onPatchFinish();
    manager.onPatchFinish();
    ArgumentCaptor<LynxCustomEvent> events = ArgumentCaptor.forClass(LynxCustomEvent.class);
    verify(emitter, times(2)).sendCustomEvent(events.capture());
    assertEquals("load", events.getValue().getName());
    assertEquals(80, events.getValue().eventParams().get("width"));
    assertEquals(40, events.getValue().eventParams().get("height"));

    // A later size-dependent request retains its normal callback behavior.
    manager.onImageLoadSuccess(160, 80);
    verify(emitter, times(3)).sendCustomEvent(any(LynxCustomEvent.class));
  }

  @Test
  @UiThreadTest
  public void reloadReplaysErrorDetails() {
    EventEmitter emitter = mock(EventEmitter.class);
    LynxImageManager manager = reloadManager(emitter);
    LynxError error = new LynxError(1, "Image failed", "", LynxError.LEVEL_ERROR);
    error.setRootCause("missing image");
    manager.onImageLoadError(error, 2, 3);
    manager.onNodeReload();
    manager.onPatchFinish();
    ArgumentCaptor<LynxCustomEvent> events = ArgumentCaptor.forClass(LynxCustomEvent.class);
    verify(emitter, times(2)).sendCustomEvent(events.capture());
    assertEquals("error", events.getValue().getName());
    assertEquals(events.getAllValues().get(0).eventParams(), events.getValue().eventParams());
  }

  @Test
  @UiThreadTest
  public void reloadWithNewSourceWaitsForResult() {
    EventEmitter emitter = mock(EventEmitter.class);
    LynxImageManager manager = reloadManager(emitter);
    manager.onImageLoadSuccess(80, 40);
    manager.onNodeReload();
    manager.setSrc("https://example.com/new-image.png");
    manager.onPatchFinish();
    verify(emitter).sendCustomEvent(any(LynxCustomEvent.class));
    manager.onNodeReady();
    // A real result arriving during reload must not be replayed again.
    manager.onNodeReload();
    manager.onImageLoadSuccess(160, 80);
    manager.onPatchFinish();
    verify(emitter, times(2)).sendCustomEvent(any(LynxCustomEvent.class));
  }
}

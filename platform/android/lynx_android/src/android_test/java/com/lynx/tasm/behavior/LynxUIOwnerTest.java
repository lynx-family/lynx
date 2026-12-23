// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.spy;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import android.graphics.Rect;
import android.os.Build;
import android.util.SparseBooleanArray;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.EmbeddedMode;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.behavior.render.NativePaintingContext;
import com.lynx.tasm.behavior.shadow.ShadowNodeType;
import com.lynx.tasm.behavior.ui.ILynxUIMeaningfulContent.MeaningfulContentStatus;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.MeaningfulPaintingArea;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.UIShadowProxy;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.gesture.detector.GestureDetector;
import com.lynx.tasm.performance.fsp.MeaningfulContentSnapshot;
import com.lynx.tasm.utils.LynxConstants;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.WeakHashMap;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

public class LynxUIOwnerTest {
  private static final String MEMORY_UI_TAG = "memory-ui";
  private static final String EVENT_LOOKUP_UI_TAG = "event-lookup-ui";

  static final class MemoryUI extends UIView {
    MemoryUI(LynxContext context) {
      super(context);
    }

    @Override
    public long getMemoryUsageBytes() {
      return 10;
    }
  }

  private static final class MemoryUIBehavior extends Behavior {
    MemoryUIBehavior() {
      super(MEMORY_UI_TAG);
    }

    @Override
    public LynxUI createUI(LynxContext context) {
      return new MemoryUI(context);
    }
  }

  static final class EventLookupUI extends UIView {
    private int mGetEventsCallCount;

    EventLookupUI(LynxContext context) {
      super(context);
    }

    @Override
    public Map<String, EventsListener> getEvents() {
      mGetEventsCallCount++;
      return super.getEvents();
    }

    int getEventsCallCount() {
      return mGetEventsCallCount;
    }
  }

  private static final class EventLookupUIBehavior extends Behavior {
    private EventLookupUI mLastCreatedUI;

    EventLookupUIBehavior() {
      super(EVENT_LOOKUP_UI_TAG);
    }

    @Override
    public LynxUI createUI(LynxContext context) {
      mLastCreatedUI = new EventLookupUI(context);
      return mLastCreatedUI;
    }
  }

  private static int getExternalMemoryCandidateCount(LynxUIOwner uiOwner) {
    try {
      Field field = LynxUIOwner.class.getDeclaredField("mRemovedUICandidateIds");
      field.setAccessible(true);
      return ((SparseBooleanArray) field.get(uiOwner)).size();
    } catch (NoSuchFieldException | IllegalAccessException exception) {
      throw new AssertionError(exception);
    }
  }

  private static WeakHashMap<LynxBaseUI, double[]> getPositionChangeRectCache(LynxUIOwner uiOwner) {
    try {
      Field field = LynxUIOwner.class.getDeclaredField("mLastPositionChangeRects");
      field.setAccessible(true);
      return (WeakHashMap<LynxBaseUI, double[]>) field.get(uiOwner);
    } catch (NoSuchFieldException | IllegalAccessException exception) {
      throw new AssertionError(exception);
    }
  }

  private static void setPaintingContext(
      LynxUIRenderer renderer, IPaintingContext paintingContext) {
    try {
      Field field = LynxUIRenderer.class.getDeclaredField("mPaintingContext");
      field.setAccessible(true);
      field.set(renderer, paintingContext);
    } catch (NoSuchFieldException | IllegalAccessException exception) {
      throw new AssertionError(exception);
    }
  }

  private LynxUI mLynxUI = null;
  private LynxContext mContext;
  private LynxView mLynxView;
  private UIBody mUIBody;

  @Before
  public void setUp() throws Exception {
    mContext = TestingUtils.getLynxContext();
    mUIBody = new UIBody(mContext, new UIBody.UIBodyView(mContext));
    mLynxView = new LynxView(mContext, new LynxViewBuilder());
    mContext.setLynxView(mLynxView);
    mLynxUI = mock(LynxUI.class);
    mLynxUI.updateLayout(
        0, 0, 100, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, new Rect(0, 0, 100, 100));

    LynxUI child = mock(LynxUI.class);
    child.updateLayout(0, 0, 50, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, new Rect(0, 0, 50, 50));
    mLynxUI.insertChild(child, 0);
  }

  @After
  public void tearDown() throws Exception {
    mLynxUI = null;
  }

  @Test
  public void testMeaningfulPaintingAreasWithoutNativePaintingContext() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      mContext.setEmbeddedMode(EmbeddedMode.FRAGMENT_LAYER_RENDER);
      UIBody.UIBodyView bodyView = new UIBody.UIBodyView(mContext);
      LynxUIRenderer renderer = new LynxUIRenderer();
      bodyView.setLynxUIRendererInternal(renderer);
      renderer.onInitLynxTemplateRender(
          mContext, new BehaviorRegistry(new BuiltInBehavior().create()), bodyView, null);
      LynxUIOwner owner = renderer.lynxUIOwner();
      UIBody root = owner.getRootUI();
      root.setWidth(100);
      root.setHeight(100);
      UIView child = new UIView(mContext) {
        @Override
        public MeaningfulContentStatus getMeaningfulContentStatus() {
          return MeaningfulContentStatus.PRESENTED;
        }
      };
      child.setWidth(40);
      child.setHeight(30);
      root.insertChild(child, 0);

      assertNull(owner.getMeaningfulPaintingAreas());
      assertTrue(root.getMeaningfulPaintingAreas().isEmpty());
      assertTrue(renderer.getMeaningfulPaintingAreas().isEmpty());

      setPaintingContext(renderer, mock(IPaintingContext.class));
      assertNull(owner.getMeaningfulPaintingAreas());
      assertTrue(renderer.getMeaningfulPaintingAreas().isEmpty());

      NativePaintingContext nativePaintingContext = mock(NativePaintingContext.class);
      List<MeaningfulPaintingArea> nativeAreas =
          Collections.singletonList(new MeaningfulPaintingArea(1, 2, 20, 15, true));
      when(nativePaintingContext.getMeaningfulPaintingAreas()).thenReturn(nativeAreas);
      setPaintingContext(renderer, nativePaintingContext);
      MeaningfulContentSnapshot nativeSnapshot = owner.getMeaningfulPaintingAreas();
      assertNotNull(nativeSnapshot);
      assertEquals(nativeAreas, nativeSnapshot.getMeaningfulPaintingAreas());
      assertEquals(nativeAreas, renderer.getMeaningfulPaintingAreas());

      when(nativePaintingContext.getMeaningfulPaintingAreas()).thenReturn(Collections.emptyList());
      assertNull(owner.getMeaningfulPaintingAreas());
      assertTrue(renderer.getMeaningfulPaintingAreas().isEmpty());
    });
  }

  @Test
  public void testMeaningfulPaintingAreasInLayoutInElementMode() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      mContext.setEmbeddedMode(EmbeddedMode.LAYOUT_IN_ELEMENT);
      UIBody.UIBodyView bodyView = new UIBody.UIBodyView(mContext);
      LynxUIRenderer renderer = new LynxUIRenderer();
      bodyView.setLynxUIRendererInternal(renderer);
      renderer.onInitLynxTemplateRender(
          mContext, new BehaviorRegistry(new BuiltInBehavior().create()), bodyView, null);
      LynxUIOwner owner = renderer.lynxUIOwner();
      UIBody root = owner.getRootUI();
      root.setWidth(100);
      root.setHeight(100);
      UIView child = new UIView(mContext) {
        @Override
        public MeaningfulContentStatus getMeaningfulContentStatus() {
          return MeaningfulContentStatus.PRESENTED;
        }
      };
      child.setWidth(40);
      child.setHeight(30);
      root.insertChild(child, 0);

      MeaningfulContentSnapshot snapshot = owner.getMeaningfulPaintingAreas();
      assertNotNull(snapshot);
      List<MeaningfulPaintingArea> areas = snapshot.getMeaningfulPaintingAreas();
      assertEquals(1, areas.size());
      assertEquals(40, areas.get(0).getWidth());
      assertEquals(30, areas.get(0).getHeight());
      assertEquals(1, renderer.getMeaningfulPaintingAreas().size());
    });
  }

  @Test
  public void testTouchPseudoEnabledAfterDispatcherCreation() {
    LynxContext contextSpy = spy(mContext);
    LynxUIOwner uiOwner = new LynxUIOwner(
        contextSpy, new BehaviorRegistry(new BuiltInBehavior().create()), mUIBody.getBodyView());
    TouchEventDispatcher dispatcher = mock(TouchEventDispatcher.class);
    contextSpy.setTouchEventDispatcher(dispatcher);

    assertFalse(uiOwner.getHasTouchPseudo());
    uiOwner.setHasTouchPseudo(false);
    uiOwner.setHasTouchPseudo(true);
    uiOwner.setHasTouchPseudo(false);
    uiOwner.setHasTouchPseudo(true);

    assertTrue(uiOwner.getHasTouchPseudo());
    verify(dispatcher).setHasTouchPseudo(true);
    verify(dispatcher, never()).setHasTouchPseudo(false);
  }

  @Test
  public void testGestureBindingSurvivesFlattenConversion() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner = new LynxUIOwner(
          contextSpy, new BehaviorRegistry(new BuiltInBehavior().create()), mUIBody.getBodyView());
      contextSpy.setLynxUIOwner(uiOwner);
      uiOwner.initGestureArenaManager(contextSpy);
      uiOwner.createViewInternal(1, LynxConstants.ROOT_TAG_NAME,
          new StylesDiffMap(new JavaOnlyMap()), null, false, 0, null);
      uiOwner.createViewInternal(
          2, "view", new StylesDiffMap(new JavaOnlyMap()), null, true, 1, null);
      uiOwner.insert(1, 2, 0);
      assertTrue(uiOwner.getNode(2).isFlatten());

      Map<Integer, GestureDetector> detectors = new HashMap<>();
      detectors.put(1, new GestureDetector(1, GestureDetector.GESTURE_TYPE_PAN, null, null));
      uiOwner.updateProperties(2, false, new StylesDiffMap(new JavaOnlyMap()), null, detectors);

      LynxBaseUI ui = uiOwner.getNode(2);
      assertFalse(ui.isFlatten());
      assertNotNull(ui.getGestureHandlers());
      assertNotNull(ui.getGestureHandlers().get(GestureDetector.GESTURE_TYPE_PAN));
      assertSame(ui, uiOwner.getGestureArenaManager().getMemberById(2));
    });
  }

  @Test
  public void testCopyUI() {
    // Avoid reporting it in the lower version of Android.
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) {
      return;
    }
    try {
      Class lynxEnvCls = LynxEnv.inst().getClass();
      Method method = lynxEnvCls.getDeclaredMethod("getBehaviors");
      List<Behavior> behaviors = (List<Behavior>) method.invoke(LynxEnv.inst());

      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner =
          new LynxUIOwner(contextSpy, new BehaviorRegistry(behaviors), mUIBody.getBodyView());
      LynxBaseUI copiedUI = mLynxUI.clone();
      assertEquals(100, copiedUI.getWidth());
      assertEquals(100, copiedUI.getHeight());

      LynxBaseUI copiedChild = copiedUI.getChildAt(0);
      assertEquals(50, copiedChild.getWidth());
      assertEquals(50, copiedChild.getHeight());

    } catch (Throwable e) {
      e.printStackTrace();
    }
  }

  @Test
  public void testGetTagInfo() {
    try {
      List<Behavior> behaviors = new BuiltInBehavior().create();

      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner =
          new LynxUIOwner(contextSpy, new BehaviorRegistry(behaviors), mUIBody.getBodyView());

      assertEquals(uiOwner.getTagInfo("list"), ShadowNodeType.COMMON);
      assertEquals(uiOwner.getTagInfo("text"), ShadowNodeType.CUSTOM);
      assertEquals(uiOwner.getTagInfo("view"), ShadowNodeType.COMMON);
      assertEquals(uiOwner.getTagInfo("raw-text"), ShadowNodeType.CUSTOM | ShadowNodeType.VIRTUAL);
      assertEquals(
          uiOwner.getTagInfo("inline-text"), ShadowNodeType.CUSTOM | ShadowNodeType.VIRTUAL);
      assertEquals(uiOwner.getTagInfo("frame"), ShadowNodeType.CUSTOM);
      assertEquals(uiOwner.getTagInfo("xxxx"), 0);
    } catch (Throwable e) {
      e.printStackTrace();
      fail();
    }
  }

  @Test
  public void testExternalMemoryRemovedIdCandidatesFollowUILifetime() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      List<Behavior> behaviors = new BuiltInBehavior().create();
      behaviors.add(new MemoryUIBehavior());
      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner =
          new LynxUIOwner(contextSpy, new BehaviorRegistry(behaviors), mUIBody.getBodyView());
      contextSpy.setLynxUIOwner(uiOwner);

      uiOwner.createViewInternal(1, LynxConstants.ROOT_TAG_NAME, null, null, false, 0, null);
      uiOwner.createViewInternal(2, MEMORY_UI_TAG, null, null, false, 0, null);
      uiOwner.createViewInternal(3, MEMORY_UI_TAG, null, null, false, 0, null);
      uiOwner.insert(1, 2, 0);
      uiOwner.insert(2, 3, 0);
      uiOwner.cacheRemovedUIIds(new int[] {2, 2, 3});
      long[] snapshot = uiOwner.getExternalMemorySnapshot();
      assertEquals(20, snapshot[0]);
      assertEquals(0, snapshot[1]);

      uiOwner.remove(1, 2);
      uiOwner.cacheRemovedUIIds(new int[] {2, 2, 3});
      snapshot = uiOwner.getExternalMemorySnapshot();
      assertEquals(20, snapshot[0]);
      assertEquals(20, snapshot[1]);
      assertEquals(20, uiOwner.getExternalMemorySnapshot()[1]);
      assertEquals(2, getExternalMemoryCandidateCount(uiOwner));

      uiOwner.insert(1, 2, 0);
      assertEquals(0, uiOwner.getExternalMemorySnapshot()[1]);
      assertEquals(2, getExternalMemoryCandidateCount(uiOwner));
      uiOwner.remove(1, 2);
      assertEquals(20, uiOwner.getExternalMemorySnapshot()[1]);

      uiOwner.createViewInternal(4, MEMORY_UI_TAG, null, null, false, 0, null);
      uiOwner.insert(1, 4, 0);
      uiOwner.cacheRemovedUIIds(new int[] {2, 2, 3});
      uiOwner.remove(1, 4);
      uiOwner.cacheRemovedUIIds(new int[] {2, 4, 4});
      snapshot = uiOwner.getExternalMemorySnapshot();
      assertEquals(30, snapshot[0]);
      assertEquals(30, snapshot[1]);
      assertEquals(30, uiOwner.getExternalMemorySnapshot()[1]);

      uiOwner.destroy(-1, 4);
      assertEquals(2, getExternalMemoryCandidateCount(uiOwner));
      snapshot = uiOwner.getExternalMemorySnapshot();
      assertEquals(20, snapshot[0]);
      assertEquals(20, snapshot[1]);

      uiOwner.destroy(-1, 2);
      uiOwner.destroy(-1, 3);
      assertEquals(0, getExternalMemoryCandidateCount(uiOwner));
      assertEquals(0, uiOwner.getExternalMemorySnapshot()[1]);
    });
  }

  @Test
  public void testExternalMemorySnapshotPrunesMissingCandidates() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner = new LynxUIOwner(
          contextSpy, new BehaviorRegistry(new BuiltInBehavior().create()), mUIBody.getBodyView());

      uiOwner.cacheRemovedUIIds(new int[] {404, 405});
      assertEquals(2, getExternalMemoryCandidateCount(uiOwner));
      assertEquals(0, uiOwner.getExternalMemorySnapshot()[1]);
      assertEquals(0, getExternalMemoryCandidateCount(uiOwner));
    });
  }

  @Test
  public void testExternalMemoryShadowProxyDelegation() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner = new LynxUIOwner(
          contextSpy, new BehaviorRegistry(new BuiltInBehavior().create()), mUIBody.getBodyView());
      contextSpy.setLynxUIOwner(uiOwner);

      MemoryUI memoryUI = new MemoryUI(contextSpy);
      memoryUI.setSign(1, MEMORY_UI_TAG);
      MemoryUI descendant = new MemoryUI(contextSpy);
      descendant.setSign(2, MEMORY_UI_TAG);
      memoryUI.insertChild(descendant, 0);
      UIShadowProxy proxy = new UIShadowProxy(contextSpy, memoryUI);
      uiOwner.createViewInternal(100, LynxConstants.ROOT_TAG_NAME, null, null, false, 0, null);
      uiOwner.setNode(1, proxy);
      uiOwner.setNode(2, descendant);
      uiOwner.insert(100, 1, 0);

      assertEquals(20, uiOwner.getExternalMemorySnapshot()[0]);
      assertEquals(0, uiOwner.getExternalMemorySnapshot()[1]);

      uiOwner.remove(100, 1);
      uiOwner.cacheRemovedUIIds(new int[] {1});
      assertEquals(20, uiOwner.getExternalMemorySnapshot()[1]);
    });
  }

  @Test
  public void testPositionChangeListenerRegistration() {
    LynxUIOwner uiOwner = new LynxUIOwner(mContext, new BehaviorRegistry(), mUIBody.getBodyView());
    LynxBaseUI observedUI = mock(LynxBaseUI.class);
    Map<String, EventsListener> events = new HashMap<>();
    events.put("positionchange",
        new EventsListener("positionchange", "bindEvent", "onPositionChange", null, null));
    when(observedUI.getSign()).thenReturn(42);
    when(observedUI.getEvents()).thenReturn(events);

    uiOwner.setNode(42, observedUI);

    assertTrue(uiOwner.hasPositionChangeListenerForTesting(42));

    LynxBaseUI replacementUI = mock(LynxBaseUI.class);
    when(replacementUI.getSign()).thenReturn(42);
    when(replacementUI.getEvents()).thenReturn(new HashMap<>());
    uiOwner.setNode(42, replacementUI);

    assertFalse(uiOwner.hasPositionChangeListenerForTesting(42));

    LynxBaseUI globalBindUI = mock(LynxBaseUI.class);
    Map<String, EventsListener> globalEvents = new HashMap<>();
    globalEvents.put("positionchange",
        new EventsListener("positionchange", "global-bindEvent", "onPositionChange", null, null));
    when(globalBindUI.getSign()).thenReturn(42);
    when(globalBindUI.getEvents()).thenReturn(globalEvents);
    uiOwner.setNode(42, globalBindUI);

    assertFalse(uiOwner.hasPositionChangeListenerForTesting(42));

    UIShadowProxy proxy = mock(UIShadowProxy.class);
    LynxBaseUI proxyChild = mock(LynxBaseUI.class);
    when(proxy.getSign()).thenReturn(43);
    when(proxy.getEvents()).thenReturn(new HashMap<>());
    when(proxy.getChild()).thenReturn(proxyChild);
    when(proxyChild.getEvents()).thenReturn(events);
    uiOwner.setNode(43, proxy);

    assertTrue(uiOwner.hasPositionChangeListenerForTesting(43));
  }

  @Test
  public void testInitialPositionChangeListenerUsesEventMetadata() {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      List<Behavior> behaviors = new BuiltInBehavior().create();
      EventLookupUIBehavior behavior = new EventLookupUIBehavior();
      behaviors.add(behavior);
      LynxContext contextSpy = spy(mContext);
      LynxUIOwner uiOwner =
          new LynxUIOwner(contextSpy, new BehaviorRegistry(behaviors), mUIBody.getBodyView());
      contextSpy.setLynxUIOwner(uiOwner);

      Map<String, EventsListener> events = new HashMap<>();
      events.put("positionchange",
          new EventsListener("positionchange", "bindEvent", "onPositionChange", null, null));
      uiOwner.createViewInternal(41, EVENT_LOOKUP_UI_TAG, null, events, false, 0, null);

      assertTrue(uiOwner.hasPositionChangeListenerForTesting(41));
      assertEquals(0, behavior.mLastCreatedUI.getEventsCallCount());

      uiOwner.createViewInternal(42, EVENT_LOOKUP_UI_TAG, null, null, false, 0, null);

      assertFalse(uiOwner.hasPositionChangeListenerForTesting(42));
      assertEquals(0, behavior.mLastCreatedUI.getEventsCallCount());
    });
  }

  @Test
  public void testFreshPositionChangeListenerDoesNotClearRectCache() {
    LynxUIOwner uiOwner = new LynxUIOwner(mContext, new BehaviorRegistry(), mUIBody.getBodyView());
    WeakHashMap<LynxBaseUI, double[]> rectCache = getPositionChangeRectCache(uiOwner);

    LynxBaseUI ui = mock(LynxBaseUI.class);
    when(ui.getSign()).thenReturn(41);
    when(ui.getEvents()).thenReturn(new HashMap<>());
    rectCache.put(ui, new double[] {1, 2, 3, 4});
    uiOwner.setNode(41, ui);

    assertTrue(rectCache.containsKey(ui));
    assertFalse(uiOwner.hasPositionChangeListenerForTesting(41));

    UIShadowProxy proxy = mock(UIShadowProxy.class);
    LynxBaseUI child = mock(LynxBaseUI.class);
    when(proxy.getSign()).thenReturn(42);
    when(proxy.getEvents()).thenReturn(new HashMap<>());
    when(proxy.getChild()).thenReturn(child);
    when(child.getEvents()).thenReturn(new HashMap<>());
    rectCache.put(proxy, new double[] {5, 6, 7, 8});
    uiOwner.setNode(42, proxy);

    assertTrue(rectCache.containsKey(proxy));
    assertFalse(uiOwner.hasPositionChangeListenerForTesting(42));
  }

  @Test
  public void testHasResponseChainEvent() {
    Map<String, EventsListener> events = new HashMap<>();

    events.put("tap", new EventsListener("tap", "", "", null, null));
    assertTrue(LynxUIOwner.hasResponseChainEvent(events, "tap"));

    events.put("tap", new EventsListener("tap", null, null, "", ""));
    assertTrue(LynxUIOwner.hasResponseChainEvent(events, "tap"));

    events.put("tap", new EventsListener("tap", null, null, null, null));
    assertFalse(LynxUIOwner.hasResponseChainEvent(events, "tap"));

    events.put("tap", new EventsListener("tap", "global-bindEvent", "onTap", null, null));
    assertFalse(LynxUIOwner.hasResponseChainEvent(events, "tap"));

    assertFalse(LynxUIOwner.hasResponseChainEvent(events, "missing"));
    assertFalse(LynxUIOwner.hasResponseChainEvent(null, "tap"));
  }
}

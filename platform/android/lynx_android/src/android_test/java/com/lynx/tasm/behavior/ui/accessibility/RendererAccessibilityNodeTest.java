// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import static androidx.core.view.accessibility.AccessibilityNodeInfoCompat.AccessibilityActionCompat.ACTION_ACCESSIBILITY_FOCUS;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.any;
import static org.mockito.Mockito.doNothing;
import static org.mockito.Mockito.eq;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.spy;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import android.os.Build;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import androidx.core.view.AccessibilityDelegateCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;
import androidx.test.filters.SdkSuppress;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.PageConfig;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.testing.base.TestingUtils;
import java.util.Arrays;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.mockito.ArgumentCaptor;

@SdkSuppress(minSdkVersion = 21)
public class RendererAccessibilityNodeTest {
  private LynxContext mContext;
  private LynxAccessibilityWrapper mWrapper;
  private RecordingView mView;
  private RendererAccessibilityNode mNode;

  // 模拟挂载状态，只记录代理主动发送的内容变更事件，不依赖设备是否运行读屏服务。
  private static class RecordingView extends View {
    boolean attached;
    int contentChanges;

    RecordingView(LynxContext context) {
      super(context);
    }

    @Override
    public boolean isAttachedToWindow() {
      return attached;
    }

    @Override
    public void sendAccessibilityEvent(int eventType) {
      if (eventType == AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED) {
        contentChanges++;
      }
    }
  }

  @Before
  public void setUp() {
    mContext = spy(TestingUtils.getLynxContext());
    mContext.setUIBody(TestingUtils.getUIBody(mContext));
    mWrapper = mContext.getLynxAccessibilityWrapper();
    JavaOnlyMap config = new JavaOnlyMap();
    config.putBoolean("enableA11y", true);
    config.putBoolean("enableAccessibilityElement", true);
    mWrapper.onPageConfigDecoded(new PageConfig(config));
    mWrapper.onAccessibilityEnable(true);
    mWrapper.onTouchExplorationEnable(true);
    mView = new RecordingView(mContext);
    mNode = RendererAccessibilityNode.attach(mContext, mView, 42);
    assertNotNull(mNode);
  }

  @After
  public void tearDown() {
    if (mNode != null) {
      mNode.detach();
    }
    mWrapper.onDestroy();
  }

  private void update(JavaOnlyMap props, JavaOnlyArray events) {
    PropBundle bundle = mock(PropBundle.class);
    when(bundle.getProps()).thenReturn(props);
    when(bundle.getEventHandlers()).thenReturn(events);
    mNode.updateAttributes(bundle);
  }

  private static JavaOnlyArray handlers(String name) {
    JavaOnlyMap event = new JavaOnlyMap();
    event.putString("name", name);
    event.putString("type", "bindEvent");
    event.putString("function", "onPress");
    return JavaOnlyArray.of(event);
  }

  @Test
  public void attachRequiresHostViewAndTouchExploration() {
    // 确认代理安装在宿主 View 上。关闭触摸探索后，同一 View 不应重新安装代理。
    assertSame(mView, mNode.getView());
    assertSame(mContext, mNode.getLynxContext());
    assertEquals(42, mNode.getSign());
    assertTrue(
        ViewCompat.getAccessibilityDelegate(mView) instanceof CustomAccessibilityDelegateCompat);
    mNode.detach();
    assertFalse(ViewCompat.hasAccessibilityDelegate(mView));
    assertNull(RendererAccessibilityNode.attach(null, mView, 42));
    assertNull(RendererAccessibilityNode.attach(mContext, null, 42));
    mWrapper.onTouchExplorationEnable(false);
    assertNull(RendererAccessibilityNode.attach(mContext, mView, 42));
  }

  @Test
  public void attachAndDetachPreserveHostDelegate() {
    // 宿主替换代理后，重复挂载和旧节点销毁都不能覆盖宿主的代理。
    AccessibilityDelegateCompat replacement = new AccessibilityDelegateCompat();
    ViewCompat.setAccessibilityDelegate(mView, replacement);
    assertNull(RendererAccessibilityNode.attach(mContext, mView, 42));
    mNode.detach();
    assertSame(replacement, ViewCompat.getAccessibilityDelegate(mView));
  }

  @Test
  public void exposesPropertiesThroughViewAndDelegate() {
    // 同一组属性分别由 View 和代理维护，最终从 Android 查询到的节点信息应包含两者。
    JavaOnlyMap props = new JavaOnlyMap();
    props.putString(PropsConstants.ACCESSIBILITY_LABEL, "Play");
    props.putString(PropsConstants.ACCESSIBILITY_STATUS, "Paused");
    props.putString(PropsConstants.ACCESSIBILITY_TRAITS, "button");
    props.putString(PropsConstants.ACCESSIBILITY_ROLE_DESCRIPTION, "Player control");
    props.putBoolean(PropsConstants.ACCESSIBILITY_HEADING, true);
    props.putString(PropsConstants.ACCESSIBILITY_VALUE, "50%");
    update(props, handlers("tap"));

    assertEquals("Play", mView.getContentDescription());
    assertTrue(ViewCompat.isAccessibilityHeading(mView));
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      assertEquals("50%", mView.getStateDescription());
    }
    AccessibilityNodeInfoCompat info =
        AccessibilityNodeInfoCompat.wrap(mView.createAccessibilityNodeInfo());
    try {
      assertEquals("Paused, Play", info.getContentDescription());
      assertEquals("android.widget.Button", info.getClassName());
      assertEquals("Player control", info.getRoleDescription());
      assertTrue(info.isClickable());
    } finally {
      info.recycle();
    }
  }

  @Test
  public void hiddenSubtreeTakesPrecedenceUntilUnhidden() {
    // 隐藏子树期间修改当前节点，解除隐藏后才应用最新的 accessibility-element。
    JavaOnlyMap props = new JavaOnlyMap();
    props.putBoolean(PropsConstants.ACCESSIBILITY_ELEMENTS_HIDDEN, true);
    update(props, null);
    JavaOnlyMap element = new JavaOnlyMap();
    element.putBoolean(PropsConstants.ACCESSIBILITY_ELEMENT, true);
    update(element, null);
    assertFalse(mNode.isImportantForAccessibility());
    assertEquals(
        View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS, mView.getImportantForAccessibility());

    props.putBoolean(PropsConstants.ACCESSIBILITY_ELEMENTS_HIDDEN, false);
    update(props, null);
    assertEquals(View.IMPORTANT_FOR_ACCESSIBILITY_YES, mView.getImportantForAccessibility());
    element.putBoolean(PropsConstants.ACCESSIBILITY_ELEMENT, false);
    update(element, null);
    assertEquals(View.IMPORTANT_FOR_ACCESSIBILITY_NO, mView.getImportantForAccessibility());
    // 移除属性后回退到页面默认配置 enableAccessibilityElement=true。
    element.putNull(PropsConstants.ACCESSIBILITY_ELEMENT);
    update(element, null);
    assertTrue(mNode.isImportantForAccessibility());
    assertEquals(View.IMPORTANT_FOR_ACCESSIBILITY_YES, mView.getImportantForAccessibility());
  }

  @Test
  public void clearsActionsWithoutRemovingSystemFocus() {
    // 忽略非字符串项，保留有效操作的先后顺序。空数组和移除属性都应清空操作。
    mView.attached = true;
    JavaOnlyMap props = new JavaOnlyMap();
    props.putArray(PropsConstants.ACCESSIBILITY_ACTIONS, JavaOnlyArray.of("Save", 7, "Share"));
    update(props, null);
    assertEquals(Arrays.asList("Save", "Share"), mNode.getAccessibilityActions());
    props.putArray(PropsConstants.ACCESSIBILITY_ACTIONS, JavaOnlyArray.of());
    update(props, null);
    assertNull(mNode.getAccessibilityActions());
    assertEquals(2, mView.contentChanges);
    props.putArray(PropsConstants.ACCESSIBILITY_ACTIONS, JavaOnlyArray.of("Save"));
    update(props, null);
    props.putNull(PropsConstants.ACCESSIBILITY_ACTIONS);
    update(props, null);
    assertNull(mNode.getAccessibilityActions());
    assertEquals(4, mView.contentChanges);

    // 测试 View 未真正挂载到窗口，Android 不会填充系统操作。先模拟系统添加焦点操作，
    // 再通过 View 调用代理，验证代理初始化节点后仍保留该操作。
    AccessibilityNodeInfoCompat info = AccessibilityNodeInfoCompat.obtain(mView);
    try {
      info.addAction(ACTION_ACCESSIBILITY_FOCUS);
      mView.onInitializeAccessibilityNodeInfo(info.unwrap());
      assertTrue(info.isScreenReaderFocusable());
      // AndroidX 会重新包装操作对象，按 ID 判断系统焦点操作是否保留。
      boolean hasFocusAction = false;
      for (AccessibilityNodeInfoCompat.AccessibilityActionCompat action : info.getActionList()) {
        hasFocusAction |= action.getId() == ACTION_ACCESSIBILITY_FOCUS.getId();
      }
      assertTrue(hasFocusAction);
    } finally {
      info.recycle();
    }
  }

  @Test
  public void notifiesOncePerChangeAndPreservesOmittedBindings() {
    // 未挂载时只更新状态。挂载后同一批属性和可点击性变化只触发一次刷新。
    JavaOnlyMap props = new JavaOnlyMap();
    props.putString(PropsConstants.ACCESSIBILITY_STATUS, "Paused");
    update(props, null);
    assertEquals(0, mView.contentChanges);
    mView.attached = true;
    props.putString(PropsConstants.ACCESSIBILITY_STATUS, "Playing");
    props.putArray(PropsConstants.ACCESSIBILITY_ACTIONS, JavaOnlyArray.of("Save"));
    update(props, handlers("tap"));
    assertEquals(1, mView.contentChanges);

    // 省略事件数组保留绑定。tap 换成 click 仍可点击，只有显式清空绑定才再次刷新。
    update(new JavaOnlyMap(), null);
    assertTrue(mNode.getEvents().containsKey("tap"));
    update(props, handlers("click"));
    assertTrue(mNode.getEvents().containsKey("click"));
    assertEquals(1, mView.contentChanges);
    update(new JavaOnlyMap(), JavaOnlyArray.of());
    assertTrue(mNode.getEvents().isEmpty());
    assertEquals(2, mView.contentChanges);
  }

  @Test
  public void focusAndHoverUseLatestValuesWithoutRefreshingNode() {
    // 焦点事件上报当前 sign 和 a11y-id。仅更新回调属性无需刷新节点。
    doNothing().when(mContext).sendGlobalEvent(eq("activeElement"), any(JavaOnlyArray.class));
    mView.attached = true;
    JavaOnlyMap props = new JavaOnlyMap();
    props.putString(PropsConstants.ACCESSIBILITY_ID, "play-button");
    props.putBoolean(PropsConstants.CONSUME_HOVER_EVENT, true);
    update(props, null);
    assertTrue(mNode.consumesHoverEvent());
    JavaOnlyMap hover = new JavaOnlyMap();
    hover.putNull(PropsConstants.CONSUME_HOVER_EVENT);
    update(hover, null);
    assertFalse(mNode.consumesHoverEvent());
    assertEquals(0, mView.contentChanges);

    mNode.onAccessibilityFocused();
    ArgumentCaptor<JavaOnlyArray> params = ArgumentCaptor.forClass(JavaOnlyArray.class);
    verify(mContext).sendGlobalEvent(eq("activeElement"), params.capture());
    JavaOnlyMap data = params.getValue().getMap(0);
    assertEquals(42, data.getInt("element-id"));
    assertEquals("play-button", data.getString("a11y-id"));
  }
}

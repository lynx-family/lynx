// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.any;
import static org.mockito.Mockito.doNothing;
import static org.mockito.Mockito.doReturn;
import static org.mockito.Mockito.eq;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.spy;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.ui.accessibility.LynxAccessibilityHelper.LynxAccessibilityTraits;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.tasm.event.EventsListener;
import com.lynx.testing.base.TestingUtils;
import java.util.Arrays;
import java.util.Collections;
import org.junit.Before;
import org.junit.Test;
import org.mockito.ArgumentCaptor;

public class LynxUIAccessibilityNodeHostTest {
  private LynxContext mContext;
  private UIView mUI;
  private LynxUIAccessibilityNodeHost mHost;

  @Before
  public void setUp() {
    mContext = spy(TestingUtils.getLynxContext());
    mUI = new UIView(mContext);
    mHost = new LynxUIAccessibilityNodeHost(mUI);
  }

  @Test
  public void readsCurrentPropertiesAndEventsFromLynxUI() {
    // Set properties after creating the host to verify that it reads the current UI values.
    mUI.setSign(42, "view");
    mUI.setAccessibilityLabel(JavaOnlyArray.of("Play").getDynamic(0));
    mUI.setAccessibilityStatus(JavaOnlyArray.of("Paused").getDynamic(0));
    mUI.setAccessibilityTraits(JavaOnlyArray.of("button").getDynamic(0));
    mUI.setAccessibilityRoleDescription(JavaOnlyArray.of("Player control").getDynamic(0));
    mUI.setAccessibilityActions(JavaOnlyArray.of("Previous", "Next"));
    EventsListener tap = new EventsListener("tap", "bindEvent", "onTap", null, null);
    mUI.setEvents(Collections.singletonMap("tap", tap));

    assertSame(mUI, mHost.getLynxUI());
    assertSame(mUI.getView(), mHost.getView());
    assertSame(mContext, mHost.getLynxContext());
    assertEquals(42, mHost.getSign());
    assertEquals("Play", mHost.getAccessibilityLabel());
    assertEquals("Paused", mHost.getAccessibilityStatus());
    assertEquals(LynxAccessibilityTraits.BUTTON, mHost.getAccessibilityTraits());
    assertEquals("Player control", mHost.getAccessibilityRoleDescription());
    assertEquals(Arrays.asList("Previous", "Next"), mHost.getAccessibilityActions());
    assertSame(tap, mHost.getEvents().get("tap"));

    // The same host should see the updated label and cleared event bindings.
    mUI.setAccessibilityLabel(JavaOnlyArray.of("Pause").getDynamic(0));
    mUI.setEvents(null);
    assertEquals("Pause", mHost.getAccessibilityLabel());
    assertNull(mHost.getEvents());
  }

  @Test
  public void resolvesImportanceThroughTheCurrentHelper() {
    LynxAccessibilityWrapper wrapper = mock(LynxAccessibilityWrapper.class);
    doReturn(wrapper).when(mContext).getLynxAccessibilityWrapper();
    mUI.setAccessibilityElement(JavaOnlyArray.of(true).getDynamic(0));

    // Without a helper, the host returns false even when accessibility-element is true.
    assertFalse(mHost.isImportantForAccessibility());
    when(wrapper.getLynxAccessibilityHelper()).thenReturn(new LynxAccessibilityHelper(mUI));
    assertTrue(mHost.isImportantForAccessibility());

    mUI.setAccessibilityElement(JavaOnlyArray.of(false).getDynamic(0));
    assertFalse(mHost.isImportantForAccessibility());
  }

  @Test
  public void reportsFocusedNodeInActiveElementEvent() {
    // Verify that the real wrapper includes the UI's sign and accessibility ID in the focus event.
    mContext.setUIBody(TestingUtils.getUIBody(mContext));
    try {
      doNothing().when(mContext).sendGlobalEvent(eq("activeElement"), any(JavaOnlyArray.class));
      mUI.setSign(42, "view");
      mUI.setA11yId(JavaOnlyArray.of("play-button").getDynamic(0));
      mHost.onAccessibilityFocused();

      ArgumentCaptor<JavaOnlyArray> params = ArgumentCaptor.forClass(JavaOnlyArray.class);
      verify(mContext).sendGlobalEvent(eq("activeElement"), params.capture());
      JavaOnlyMap data = params.getValue().getMap(0);
      assertEquals(42, data.getInt("element-id"));
      assertEquals("play-button", data.getString("a11y-id"));
    } finally {
      mContext.getLynxAccessibilityWrapper().onDestroy();
    }
  }

  @Test
  public void skipsFocusNotificationWithoutWrapper() {
    // Without a wrapper, the node cannot receive accessibility focus or send a focus event.
    doReturn(null).when(mContext).getLynxAccessibilityWrapper();
    assertFalse(mHost.isImportantForAccessibility());
    mHost.onAccessibilityFocused();
    verify(mContext, never()).sendGlobalEvent(eq("activeElement"), any(JavaOnlyArray.class));
  }

  @Test
  public void returnsDefaultsWhenLynxUIIsUnavailable() {
    // Pass null to simulate a cleared weak reference without relying on garbage collection timing.
    LynxUIAccessibilityNodeHost host = new LynxUIAccessibilityNodeHost(null);
    assertNull(host.getLynxUI());
    assertNull(host.getView());
    assertNull(host.getLynxContext());
    assertEquals(-1, host.getSign());
    assertNull(host.getAccessibilityLabel());
    assertNull(host.getAccessibilityStatus());
    assertNull(host.getAccessibilityActions());
    assertEquals(LynxAccessibilityTraits.NONE, host.getAccessibilityTraits());
    assertNull(host.getAccessibilityRoleDescription());
    assertNull(host.getEvents());
    assertFalse(host.isImportantForAccessibility());
    host.onAccessibilityFocused();
  }
}

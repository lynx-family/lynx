// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;

import android.view.View;
import android.widget.FrameLayout;
import androidx.core.view.AccessibilityDelegateCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;
import androidx.test.filters.SdkSuppress;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.PageConfig;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.ui.LynxAccessibilityNodeProvider;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.text.FlattenUIText;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.testing.base.TestingUtils;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

@SdkSuppress(minSdkVersion = 19)
public class LynxAccessibilityDelegateTest {
  private LynxContext mContext;
  private UIBody mUIBody;
  private LynxAccessibilityDelegate mDelegate;

  @Before
  public void setUp() throws Exception {
    mContext = TestingUtils.getLynxContext();
    mUIBody = new UIBody(mContext, new UIBody.UIBodyView(mContext) {
      @Override
      public boolean isAttachedToWindow() {
        return true;
      }
    });
    mContext.setUIBody(mUIBody);
    mContext.setUIBodyView(mUIBody.getBodyView());
    mDelegate = new LynxAccessibilityDelegate(mUIBody);
  }

  @After
  public void tearDown() {
    mUIBody.getLynxAccessibilityWrapper().onDestroy();
  }

  private void updateId(LynxBaseUI ui, String id) {
    JavaOnlyMap props = new JavaOnlyMap();
    if (id == null) {
      props.putNull("accessibility-id");
    } else {
      props.putString("accessibility-id", id);
    }
    ui.updateProperties(new StylesDiffMap(props));
  }

  @Test
  public void initialPropsNotifyOnlyAfterBindingTheId() {
    UIView ui = new UIView(mContext);
    View host = mUIBody.getBodyView();
    List<String> notifiedIds = new ArrayList<>();
    FrameLayout parent = new FrameLayout(mContext) {
      @Override
      public void notifySubtreeAccessibilityStateChanged(View child, View source, int changeType) {
        if (source == host) {
          notifiedIds.add(ui.getView().createAccessibilityNodeInfo().getViewIdResourceName());
        }
      }
    };
    parent.addView(host);
    JavaOnlyMap values = new JavaOnlyMap();
    values.putString(PropsConstants.PLATFORM_ACCESSIBILITY_ID, "submit");
    StylesDiffMap props = new StylesDiffMap(values);
    ui.updatePropertiesInterval(props);
    assertEquals(Collections.emptyList(), notifiedIds);
    ui.afterPropsUpdated(props);
    assertEquals(Collections.singletonList("submit"), notifiedIds);
  }

  @Test
  public void explicitViewBasedPageDoesNotInstallVirtualProvider() {
    JavaOnlyMap config = new JavaOnlyMap();
    config.putBoolean("enableA11y", true);
    mUIBody.onPageConfigDecoded(new PageConfig(config));
    updateId(new FlattenUIText(mContext), "submit");
    assertNull(mUIBody.getBodyView().getAccessibilityNodeProvider());
  }

  @Test
  public void realViewOverridesOnlyResourceNameAndRestoresDelegate() {
    UIView ui = new UIView(mContext);
    View view = ui.getView();
    view.setId(123);
    AccessibilityDelegateCompat original = new AccessibilityDelegateCompat() {
      @Override
      public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfoCompat info) {
        super.onInitializeAccessibilityNodeInfo(host, info);
        info.setViewIdResourceName("native-id");
        info.setContentDescription("Log in");
      }
    };
    ViewCompat.setAccessibilityDelegate(view, original);
    updateId(ui, "log-in-button");
    assertEquals("log-in-button", view.createAccessibilityNodeInfo().getViewIdResourceName());
    assertEquals("Log in", view.createAccessibilityNodeInfo().getContentDescription());
    assertEquals(123, view.getId());
    updateId(ui, "replacement");
    assertEquals("replacement", view.createAccessibilityNodeInfo().getViewIdResourceName());
    updateId(ui, null);
    assertEquals("native-id", view.createAccessibilityNodeInfo().getViewIdResourceName());
    assertSame(original, ViewCompat.getAccessibilityDelegate(view));
  }

  @Test
  public void realViewWithoutDelegateClearsIdOnReuse() {
    UIView ui = new UIView(mContext);
    View view = ui.getView();
    view.setAccessibilityDelegate(null);
    updateId(ui, "log-in-button");
    assertEquals("log-in-button", view.createAccessibilityNodeInfo().getViewIdResourceName());
    updateId(ui, null);
    assertNull(view.createAccessibilityNodeInfo().getViewIdResourceName());
    assertNull(ViewCompat.getAccessibilityDelegate(view));
  }

  @Test
  public void bothProvidersExposeFlattenedIdIndependentlyOfLabelAndOrdering() {
    updateId(mUIBody, "host-id");
    FlattenUIText text = new FlattenUIText(mContext);
    mUIBody.insertChild(text, 0);
    JavaOnlyMap props = new JavaOnlyMap();
    props.putString(PropsConstants.ACCESSIBILITY_ID, "ordering-id");
    props.putString(PropsConstants.ACCESSIBILITY_LABEL, "Log in");
    text.updateProperties(new StylesDiffMap(props));
    LynxNodeProvider provider =
        (LynxNodeProvider) mDelegate.getAccessibilityNodeProvider(mUIBody.getView());
    LynxAccessibilityNodeProvider legacy = new LynxAccessibilityNodeProvider(mUIBody);
    assertEquals(
        "host-id", provider.createAccessibilityNodeInfo(View.NO_ID).getViewIdResourceName());
    assertEquals("host-id", legacy.createAccessibilityNodeInfo(View.NO_ID).getViewIdResourceName());
    assertNull(provider.createAccessibilityNodeInfo(0).getViewIdResourceName());
    assertNull(legacy.createAccessibilityNodeInfo(0).getViewIdResourceName());
    updateId(text, "log-in-button");
    AccessibilityNodeInfoCompat node = provider.createAccessibilityNodeInfo(0);
    assertEquals("log-in-button", node.getViewIdResourceName());
    assertEquals("log-in-button", legacy.createAccessibilityNodeInfo(0).getViewIdResourceName());
    assertEquals("Log in", node.getText());
    assertEquals("ordering-id", text.getAccessibilityId());
    updateId(text, "");
    assertNull(provider.createAccessibilityNodeInfo(0).getViewIdResourceName());
    assertNull(legacy.createAccessibilityNodeInfo(0).getViewIdResourceName());
  }
}

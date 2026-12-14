// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.accessibility;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertSame;

import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.os.SystemClock;
import android.text.TextUtils;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;
import androidx.test.core.app.ActivityScenario;
import androidx.test.filters.SdkSuppress;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxTransferredViewTestActivity;
import com.lynx.tasm.PageConfig;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.ui.LynxBaseUI;
import com.lynx.tasm.behavior.ui.UIBody;
import com.lynx.tasm.behavior.ui.text.FlattenUIText;
import com.lynx.tasm.behavior.ui.view.UIView;
import com.lynx.testing.base.TestingUtils;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

@SdkSuppress(minSdkVersion = 19)
public class PlatformAccessibilityIdTest {
  private static final String LABEL = "Log in";
  private FlattenUIText mText;
  private LynxAccessibilityWrapper mWrapper;
  private boolean mPreviousObservability;

  @Before
  public void setUp() {
    mPreviousObservability = LynxEnv.inst().isPlatformObservabilityEnabled();
  }

  @After
  public void tearDown() {
    LynxEnv.inst().enablePlatformObservability(mPreviousObservability);
    if (mWrapper != null) {
      mWrapper.onDestroy();
    }
  }

  private UIBody createBody(LynxContext context) {
    UIBody body = TestingUtils.getUIBody(context);
    mWrapper = body.getLynxAccessibilityWrapper();
    context.setUIBody(body);
    context.setUIBodyView(body.getBodyView());
    body.onPageConfigDecoded(new PageConfig(new JavaOnlyMap()));
    return body;
  }

  @Test
  public void settingFlattenedIdPreservesProviderWhenObservabilityIsOff() {
    LynxEnv.inst().enablePlatformObservability(false);
    LynxContext context = TestingUtils.getLynxContext();
    UIBody body = createBody(context);
    AccessibilityNodeProvider before = body.getBodyView().getAccessibilityNodeProvider();
    setProps(new FlattenUIText(context), "title");
    assertSame(before, body.getBodyView().getAccessibilityNodeProvider());
  }

  @Test
  public void platformObservabilityExposesAndUpdatesFlattenedIds() {
    UiAutomation automation = InstrumentationRegistry.getInstrumentation().getUiAutomation();
    AccessibilityServiceInfo info = automation.getServiceInfo();
    int flags = info.flags;
    info.flags |= AccessibilityServiceInfo.FLAG_REPORT_VIEW_IDS;
    automation.setServiceInfo(info);
    LynxEnv.inst().enablePlatformObservability(true);
    try (ActivityScenario<LynxTransferredViewTestActivity> scenario =
             ActivityScenario.launch(LynxTransferredViewTestActivity.class)) {
      scenario.onActivity(activity -> {
        LynxContext context = TestingUtils.getLynxContext();
        UIBody body = createBody(context);
        activity.setContentView(body.getBodyView());

        UIView button = new UIView(context);
        body.insertChild(button, 0);
        body.getBodyView().addView(button.getView(), 200, 100);
        button.syncLayoutFrame(0, 0, 200, 100);
        button.getView().layout(0, 0, 200, 100);
        setProps(button, "button");

        mText = new FlattenUIText(context);
        body.insertChild(mText, 1);
        mText.syncLayoutFrame(0, 120, 200, 100);
      });
      assertIds(automation, "button");
      scenario.onActivity(activity -> setProps(mText, "title"));
      assertIds(automation, "button", "title");
      scenario.onActivity(activity -> setProps(mText, "heading"));
      assertIds(automation, "button", "heading");
      scenario.onActivity(activity -> setProps(mText, null));
      assertIds(automation, "button");
    } finally {
      info.flags = flags;
      automation.setServiceInfo(info);
    }
  }

  private static void setProps(LynxBaseUI ui, String id) {
    JavaOnlyMap props = new JavaOnlyMap();
    if (ui.getPlatformAccessibilityId() == null) {
      props.putString(PropsConstants.ACCESSIBILITY_LABEL, LABEL);
    }
    if (id == null) {
      props.putNull(PropsConstants.PLATFORM_ACCESSIBILITY_ID);
    } else {
      props.putString(PropsConstants.PLATFORM_ACCESSIBILITY_ID, id);
    }
    ui.updateProperties(new StylesDiffMap(props));
  }

  private static void assertIds(UiAutomation automation, String... expected) {
    List<String> ids = new ArrayList<>();
    long deadline = SystemClock.uptimeMillis() + 5000;
    do {
      ids.clear();
      collectIds(automation.getRootInActiveWindow(), ids);
      Collections.sort(ids);
      if (ids.equals(Arrays.asList(expected))) {
        return;
      }
      SystemClock.sleep(50);
    } while (SystemClock.uptimeMillis() < deadline);
    assertEquals(Arrays.asList(expected), ids);
  }

  private static void collectIds(AccessibilityNodeInfo node, List<String> ids) {
    if (node == null) {
      return;
    }
    try {
      if (TextUtils.equals(LABEL, node.getContentDescription())
          && node.getViewIdResourceName() != null && node.isVisibleToUser()) {
        ids.add(node.getViewIdResourceName());
      }
      for (int i = 0; i < node.getChildCount(); ++i) {
        collectIds(node.getChild(i), ids);
      }
    } finally {
      node.recycle();
    }
  }
}

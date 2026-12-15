// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm;

import static org.mockito.Mockito.*;

import android.view.View;
import android.widget.FrameLayout;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.filters.SdkSuppress;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
@SdkSuppress(minSdkVersion = 24)
public class LynxViewVisibilityTest {
  @Test
  public void visibleViewKeepsVsyncWhenCoveredByTransparentSibling() {
    try (ActivityScenario<LynxTransferredViewTestActivity> scenario =
             ActivityScenario.launch(LynxTransferredViewTestActivity.class)) {
      scenario.onActivity(activity -> {
        FrameLayout host = new FrameLayout(activity);
        activity.setContentView(host);
        LynxView view = new LynxView(activity);
        LynxTemplateRender render = mock(LynxTemplateRender.class);
        view.mLynxTemplateRender = render;
        host.addView(view);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(true);

        host.addView(new View(activity));
        view.onEnterBackground();
        verify(render).onEnterBackground();
        verify(render, never()).setViewVisibilityForVsync(false);

        host.setVisibility(View.INVISIBLE);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(false);
        clearInvocations(render);
        host.setVisibility(View.VISIBLE);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(true);
        host.removeView(view);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(false);
      });
    }
  }

  @Test
  public void attachUnderHiddenParentStartsPaused() {
    try (ActivityScenario<LynxTransferredViewTestActivity> scenario =
             ActivityScenario.launch(LynxTransferredViewTestActivity.class)) {
      scenario.onActivity(activity -> {
        FrameLayout host = new FrameLayout(activity);
        host.setVisibility(View.GONE);
        activity.setContentView(host);
        LynxView view = new LynxView(activity);
        LynxTemplateRender render = mock(LynxTemplateRender.class);
        view.mLynxTemplateRender = render;
        host.addView(view);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(false);
        verify(render, never()).setViewVisibilityForVsync(true);
        host.setVisibility(View.VISIBLE);
        verify(render, atLeastOnce()).setViewVisibilityForVsync(true);
      });
    }
  }
}

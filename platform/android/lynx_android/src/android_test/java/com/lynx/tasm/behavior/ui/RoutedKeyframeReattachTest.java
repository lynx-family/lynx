// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore ANIMATIONFILLMODE ANIMATIONPLAYSTATE
package com.lynx.tasm.behavior.ui;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;

import android.content.Context;
import android.view.View;
import androidx.test.annotation.UiThreadTest;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.animation.AnimationConstant;
import com.lynx.tasm.animation.AnimationInfo;
import com.lynx.tasm.animation.keyframe.KeyframeManager;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class RoutedKeyframeReattachTest {
  private static final float BASE_ALPHA = 0.7f;
  private static final int LINEAR = AnimationConstant.INTERCEPTOR_LINEAR;
  // Each sample contains the offset, timing data and opacity.
  private static final float[] ALPHA = {0, LINEAR, 0, 0, 0, 0, 0, 1, LINEAR, 0, 0, 0, 0, 1};

  @Test
  @UiThreadTest
  public void pausedKeyframeRestoresAtExplicitCorePosition() {
    TestUI ui = createUI();
    Playback clock = new Playback(200);
    KeyframeManager manager = apply(ui, clock, StyleConstants.ANIMATIONFILLMODE_NONE);
    View oldView = ui.getView();

    ui.unbindView();
    assertEquals(BASE_ALPHA, oldView.getAlpha(), 0.001f);
    clock.time = 550;
    ui.bindNewView();

    assertEquals(0.55f, ui.getView().getAlpha(), 0.001f);
    assertFalse(manager.hasAnimationRunning());
    manager.stopRouted(1, 0, false);
    assertEquals(1, clock.releases);
  }

  @Test
  @UiThreadTest
  public void forwardsFillRestoresUntilNodeIdentityChanges() {
    TestUI ui = createUI();
    Playback clock = new Playback(1000);
    apply(ui, clock, StyleConstants.ANIMATIONFILLMODE_FORWARDS);
    int claimedEvents = clock.claims;

    ui.unbindView();
    ui.bindNewView();
    assertEquals(1f, ui.getView().getAlpha(), 0.001f);
    assertEquals(claimedEvents, clock.claims);
    assertEquals(1, clock.releases);

    ui.setSign(2, "view");
    assertEquals(BASE_ALPHA, ui.getView().getAlpha(), 0.001f);
  }

  private static KeyframeManager apply(TestUI ui, Playback clock, int fill) {
    AnimationInfo info = new AnimationInfo();
    info.setName("fade");
    info.setDuration(1000);
    info.setFillMode(fill);
    // Drive samples by seeking to fixed positions; no frame or wall-clock delay is needed.
    info.setPlayState(StyleConstants.ANIMATIONPLAYSTATE_PAUSED);
    KeyframeManager manager = ui.prepareRoutedKeyframeManager();
    manager.applyRouted(1, 0, info, ALPHA, null, false, clock);
    return manager;
  }

  private static TestUI createUI() {
    Context base = InstrumentationRegistry.getInstrumentation().getTargetContext();
    LynxContext context = new LynxContext(base, base.getResources().getDisplayMetrics()) {
      @Override
      public void handleException(Exception e) {
        throw new AssertionError(e);
      }
    };
    TestUI ui = new TestUI(context);
    ui.setSign(1, "view");
    ui.setAlpha(BASE_ALPHA);
    return ui;
  }

  static final class TestUI extends LynxUI<View> {
    TestUI(LynxContext context) {
      super(context);
    }

    @Override
    protected View createView(Context context) {
      return new View(context);
    }

    void unbindView() {
      markDetachWithViewRecursively(true);
      detachWithViewInfo(null);
      markDetachWithViewRecursively(false);
    }

    void bindNewView() {
      mView = createView(getLynxContext());
      didEnsureCreateView();
    }
  }

  private static final class Playback implements KeyframeManager.Playback {
    long time;
    int claims;
    int releases;

    Playback(long time) {
      this.time = time;
    }

    @Override
    public long currentTime() {
      return time;
    }

    @Override
    public boolean claim(String event) {
      ++claims;
      return true;
    }

    @Override
    public void release() {
      ++releases;
    }
  }
}

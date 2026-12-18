// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.animation.keyframe;

import static org.junit.Assert.assertEquals;
import static org.mockito.Mockito.*;

import com.lynx.tasm.EventEmitter;
import com.lynx.tasm.animation.AnimationInfo;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.event.LynxCustomEvent;
import java.util.Collections;
import org.junit.Test;
import org.mockito.ArgumentCaptor;

public class LynxKeyframeAnimatorTest {
  @Test
  public void reportsOnlyTheLatestActiveIteration() {
    LynxUI<?> ui = mock(LynxUI.class);
    LynxContext context = mock(LynxContext.class);
    EventEmitter emitter = mock(EventEmitter.class);
    when(ui.getLynxContext()).thenReturn(context);
    when(context.getEventEmitter()).thenReturn(emitter);
    when(ui.getEvents()).thenReturn(Collections.singletonMap("animationiteration", null));
    LynxKeyframeAnimator.Routed frame = new LynxKeyframeAnimator.Routed(1);
    frame.info = new AnimationInfo(
        "fade", 1000, -1500, 0, 0, 0, 0, 0, 0, 4, 0, 0, StyleConstants.ANIMATIONPLAYSTATE_RUNNING);
    frame.playback = (event, active) -> true;
    frame.sample(ui, 0); // Negative delay starts in the second iteration.
    frame.sample(ui, 1500);
    frame.sample(ui, 1501);
    frame.playback = (event, active) -> false;
    frame.sample(ui, 2500); // Superseded executor.
    frame.playback = (event, active) -> true;
    frame.sample(ui, 3500);
    ArgumentCaptor<LynxCustomEvent> event = ArgumentCaptor.forClass(LynxCustomEvent.class);
    verify(emitter).sendCustomEvent(event.capture());
    assertEquals(3.0, event.getValue().eventParams().get("elapsedTime"));
  }
}

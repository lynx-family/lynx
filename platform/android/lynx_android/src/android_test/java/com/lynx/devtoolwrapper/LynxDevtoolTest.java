// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtoolwrapper;

import static org.mockito.Mockito.CALLS_REAL_METHODS;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.never;
import static org.mockito.Mockito.verify;
import static org.mockito.Mockito.when;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import java.lang.reflect.Field;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class LynxDevtoolTest {
  private static final String URL = "https://example.com/template.js";

  public abstract static class LegacyInspector implements LynxBaseInspectorController {
    @Override
    public boolean isDebugBridgeReady() {
      return LynxBaseInspectorController.super.isDebugBridgeReady();
    }
  }

  @Test
  public void testRequestsAttachFromLegacyInspector() throws ReflectiveOperationException {
    LegacyInspector owner = mock(LegacyInspector.class, CALLS_REAL_METHODS);
    createDevtool(owner).attachToDebugBridgeIfNeeded(URL);
    verify(owner).attachToDebugBridge(URL);
  }

  @Test
  public void testRetriesOnlyWhenInspectorIsPending() throws ReflectiveOperationException {
    LynxBaseInspectorController owner = mock(LynxBaseInspectorController.class);
    LynxDevtool devtool = createDevtool(owner);
    when(owner.isDebugBridgeReady()).thenReturn(true, false);

    devtool.attachToDebugBridgeIfNeeded(URL);
    verify(owner, never()).attachToDebugBridge(URL);

    devtool.attachToDebugBridgeIfNeeded(URL);
    verify(owner).attachToDebugBridge(URL);
  }

  @Test
  public void testSkipsAttachWithoutAnInspector() throws ReflectiveOperationException {
    LynxDevtool devtool = createDevtool(null);
    devtool.attachToDebugBridgeIfNeeded(URL);
    verify(devtool, never()).attachToDebugBridge(URL);
  }

  private static LynxDevtool createDevtool(LynxBaseInspectorController owner)
      throws ReflectiveOperationException {
    LynxDevtool devtool = mock(LynxDevtool.class, CALLS_REAL_METHODS);
    Field field = LynxDevtool.class.getDeclaredField("mOwner");
    field.setAccessible(true);
    field.set(devtool, owner);
    return devtool;
  }
}

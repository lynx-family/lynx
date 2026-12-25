// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtool;

import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.hsr.LynxHostScriptRuntime;
import org.junit.runner.Description;
import org.junit.runner.notification.RunListener;

public class HostScriptDevToolTestListener extends RunListener {
  @Override
  public void testStarted(Description description) throws Exception {
    if (!GlobalDevToolPlatformAndroidDelegateTest.class.getName().equals(
            description.getClassName())) {
      return;
    }
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      if (!LynxHostScriptRuntime.install()) {
        throw new AssertionError("Failed to install Host Script runtime");
      }
    });
  }
}

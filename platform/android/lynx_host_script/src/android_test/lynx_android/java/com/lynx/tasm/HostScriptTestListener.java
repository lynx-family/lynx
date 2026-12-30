// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm;

import android.app.Application;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.hsr.LynxHostScriptRuntime;
import org.junit.runner.Description;
import org.junit.runner.notification.RunListener;

public class HostScriptTestListener extends RunListener {
  @Override
  public void testStarted(Description description) throws Exception {
    String name = description.getClassName();
    if (!LynxHostScriptViewHooksTest.class.getName().equals(name)
        && !LynxHostScriptViewCommandsTest.class.getName().equals(name)) {
      return;
    }
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      Application app = (Application) InstrumentationRegistry.getInstrumentation()
                            .getTargetContext()
                            .getApplicationContext();
      LynxEnv.inst().init(app, null, null, null, null);
      if (!LynxHostScriptRuntime.install()) {
        throw new AssertionError("Failed to install Host Script runtime");
      }
    });
  }
}

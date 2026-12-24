// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtool;

import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import android.app.Application;
import android.os.Looper;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.devtoolwrapper.DevToolLifecycle;
import com.lynx.hsr.LynxHostScriptRuntime;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxHostScriptViewHooks;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class HostScriptAutoBindingTest {
  @Test
  public void noArgumentInstallConnectsDevTool() throws Exception {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
      Application app = (Application) InstrumentationRegistry.getInstrumentation()
                            .getTargetContext()
                            .getApplicationContext();
      LynxEnv.inst().prepareDevToolForDevelopmentBeforeInit();
      LynxEnv.inst().init(app, System::loadLibrary, null, null, null);
      DevToolLifecycle.getInstance().onAttached();
      DevToolLifecycle.getInstance().onEnabled();
      LynxDevtoolEnv.inst().init(app);
      GlobalDevToolPlatformAndroidDelegate.setHostScriptTransport(0);
      assertTrue(LynxHostScriptRuntime.install());
      assertNotNull("View hooks must remain installed alongside transport discovery",
          LynxHostScriptViewHooks.getDelegate());
    });

    assertNotEquals(0, GlobalDevToolPlatformAndroidDelegate.getHostScriptTransport());
    CountDownLatch done = new CountDownLatch(1);
    AtomicReference<String> result = new AtomicReference<>();
    AtomicBoolean onUiThread = new AtomicBoolean();
    GlobalDevToolPlatformAndroidDelegate.loadHSRScriptFromSchema(
        "{\"target\":\"script\",\"script\":\"globalThis.autoBindingProbe = 42;\"}", error -> {
          result.set(error);
          onUiThread.set(Looper.myLooper() == Looper.getMainLooper());
          done.countDown();
        });
    assertTrue("HSR callback timed out", done.await(10, TimeUnit.SECONDS));
    assertTrue("HSR completion must return to UI", onUiThread.get());
    assertNull(result.get());
  }
}

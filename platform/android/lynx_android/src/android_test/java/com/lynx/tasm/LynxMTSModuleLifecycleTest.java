// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

import android.app.Application;
import android.app.Instrumentation;
import android.content.Context;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.jsbridge.LynxModule;
import com.lynx.tasm.group.ILynxViewGroup;
import com.lynx.tasm.group.LynxViewGroupBuilder;
import com.lynx.tasm.utils.UIThreadUtils;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.Test;

public class LynxMTSModuleLifecycleTest {
  private static class ModuleState {
    final AtomicInteger destroyed = new AtomicInteger();
    final CountDownLatch constructorEntered = new CountDownLatch(1);
    final CountDownLatch finishConstructor = new CountDownLatch(1);
    boolean destroyedOnUi;
    final CountDownLatch destroyedLatch = new CountDownLatch(1);
  }

  public static class RecordingModule extends LynxModule {
    private final ModuleState mState;

    public RecordingModule(Context context, Object param) throws InterruptedException {
      super(context);
      mState = (ModuleState) param;
      mState.constructorEntered.countDown();
      if (!mState.finishConstructor.await(10, TimeUnit.SECONDS)) {
        throw new IllegalStateException("Timed out waiting for View destruction");
      }
    }

    @Override
    public void destroy() {
      mState.destroyed.incrementAndGet();
      mState.destroyedOnUi = UIThreadUtils.isOnUiThread();
      mState.destroyedLatch.countDown();
    }
  }

  @Test
  public void destroyingViewNotifiesItsModulesWhenEngineIsReused() throws Exception {
    Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
    Application app = (Application) instrumentation.getTargetContext().getApplicationContext();
    LynxEnv.inst().init(app, System::loadLibrary, null, null, null);
    String url = "mts-module-handoff.lynxml";
    String source = "<!doctype lynx><lynx engine-version='4.2'><script thread='main'>"
        + "__CreatePage('0', 0);"
        + "lynx.getEngine().addEventListener('__RenderPage', function() { __FlushElementTree(); });"
        + "lynx.getEngine().addEventListener('__UpdatePage', function() {"
        + "  lynx.module('Probe'); __FlushElementTree();"
        + "});"
        + "</script></lynx>";
    TemplateBundle bundle = TemplateBundle.fromLynxML(source.getBytes(StandardCharsets.UTF_8),
        new TemplateBundleOption.Builder().setUrl(url).build());
    assertNotNull(bundle);
    assertTrue(bundle.getErrorMessage(), bundle.isValid());
    ILynxViewGroup group =
        new LynxViewGroupBuilder()
            .setContext(app)
            .setTemplateBundle(bundle)
            .setEnableCacheEngine(true)
            .setEnableMTSModule(true)
            .setEnableJSRuntime(false)
            .setThreadStrategyForRendering(ThreadStrategyForRendering.MOST_ON_TASM)
            .build();
    ModuleState first = new ModuleState();
    ModuleState second = new ModuleState();
    second.finishConstructor.countDown();
    ModuleState unused = new ModuleState();
    unused.finishConstructor.countDown();
    CountDownLatch rendered = new CountDownLatch(1);
    LynxView[] views = new LynxView[2];
    try {
      instrumentation.runOnMainSync(() -> {
        LynxViewBuilder builder = new LynxViewBuilder().setLynxViewGroup(group);
        builder.registerModule("Probe", RecordingModule.class, first);
        builder.registerModule("Unused", RecordingModule.class, unused);
        views[0] = builder.build(app);
        views[0].addLynxViewClient(new LynxViewClient() {
          @Override
          public void onTASMFinishedByNative() {
            rendered.countDown();
          }
        });
        views[0].renderTemplateBundle(bundle, null, url);
      });
      assertTrue(rendered.await(5, TimeUnit.SECONDS));
      long engineId = views[0].mLynxTemplateRender.getLogContextSnapshot().engineId;
      assertTrue(engineId != LynxLogContext.UNAVAILABLE_ID);
      instrumentation.runOnMainSync(() -> views[0].updateData(Collections.singletonMap("step", 1)));
      assertTrue(first.constructorEntered.await(5, TimeUnit.SECONDS));
      instrumentation.runOnMainSync(() -> {
        views[0].destroy();
        first.finishConstructor.countDown();
        LynxViewBuilder builder = new LynxViewBuilder().setLynxViewGroup(group);
        builder.registerModule("Probe", RecordingModule.class, second);
        views[1] = builder.build(app);
        views[1].renderTemplateBundle(
            bundle, TemplateData.fromMap(Collections.singletonMap("step", 2)), url);
      });
      assertTrue(first.destroyedLatch.await(5, TimeUnit.SECONDS));
      assertTrue(first.destroyedOnUi);
      assertEquals(1, first.destroyed.get());
      assertEquals(1, unused.constructorEntered.getCount());
      assertEquals(0, unused.destroyed.get());
      assertEquals(engineId, views[1].mLynxTemplateRender.getLogContextSnapshot().engineId);
      assertTrue(second.constructorEntered.await(5, TimeUnit.SECONDS));
      assertEquals(0, second.destroyed.get());
    } finally {
      first.finishConstructor.countDown();
      instrumentation.runOnMainSync(() -> {
        for (LynxView view : views) {
          if (view != null) {
            view.destroy();
          }
        }
        group.release();
      });
    }
  }
}

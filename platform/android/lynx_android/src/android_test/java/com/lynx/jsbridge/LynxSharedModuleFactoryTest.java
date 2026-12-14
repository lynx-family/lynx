// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.jsbridge;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import android.app.Application;
import android.app.Instrumentation;
import android.content.Context;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.react.bridge.Callback;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.group.ILynxViewGroup;
import com.lynx.tasm.group.LynxViewGroupBuilder;
import com.lynx.testing.base.TestingUtils;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.Before;
import org.junit.Test;

public class LynxSharedModuleFactoryTest {
  public LynxModuleFactory mSharedModuleFactory;
  public LynxContext mLynxContext;

  private static class TestSharedModule extends LynxModule {
    public TestSharedModule(Context context) {
      super(context);
    }
    @LynxMethod
    public void testMethod1(LynxContext context, boolean param1, int param2) {}

    @LynxMethod
    public JavaOnlyMap testMethod2(LynxContext context, JavaOnlyArray param1, JavaOnlyMap param2) {
      return new JavaOnlyMap();
    }

    @LynxMethod
    public void testMethod3(LynxContext context, JavaOnlyMap param2, Callback callback) {
      return;
    }

    @LynxMethod
    public void testMethod4(JavaOnlyMap param2, Callback callback) {
      return;
    }
  }

  @Before
  public void setUp() {
    mSharedModuleFactory = new LynxModuleFactory();
    mLynxContext = TestingUtils.getLynxContext();

    SharedContextFinder contextFinder = new SharedContextFinder();
    SharedModuleCreator sharedCreator = new SharedModuleCreator(contextFinder);
    mSharedModuleFactory.bind(sharedCreator);

    contextFinder.registerContext("", new WeakReference<>(mLynxContext));
    contextFinder.registerContext("1", new WeakReference<>(mLynxContext));
    contextFinder.registerContext("2", new WeakReference<>(mLynxContext));
    contextFinder.registerContext("3", new WeakReference<>(mLynxContext));
  }

  @Test
  public void testGetContext() {
    String moduleName = "TestSharedLynxModule";
    mSharedModuleFactory.registerModule(moduleName, TestSharedModule.class, null);

    LynxModuleWrapper moduleWrapper = mSharedModuleFactory.getModule(moduleName);
    assertNotNull(moduleWrapper);
    assertNotNull(moduleWrapper.getModule());

    assertNotNull(moduleWrapper.getLynxContext("1"));
    assertNotNull(moduleWrapper.getLynxContext("2"));
    assertNotNull(moduleWrapper.getLynxContext("3"));
  }

  @Test
  public void testRegisterModule() {
    String moduleName = "TestSharedLynxModule";
    mSharedModuleFactory.registerModule(moduleName, TestSharedModule.class, null);

    ConcurrentHashMap<String, ParamWrapper> wrappers =
        (ConcurrentHashMap<String, ParamWrapper>) mSharedModuleFactory.getWrappers();
    assertTrue(wrappers.containsKey(moduleName));
    assertEquals(TestSharedModule.class, wrappers.get(moduleName).getModuleClass());
  }

  @Test
  public void testAddModuleParamWrapper() {
    String moduleName = "TestSharedLynxModule";
    ParamWrapper wrapper = new ParamWrapper();
    wrapper.setName(moduleName);
    wrapper.setModuleClass(TestSharedModule.class);

    ArrayList<ParamWrapper> wrappersList = new ArrayList<>();
    wrappersList.add(wrapper);

    mSharedModuleFactory.addModuleParamWrapper(wrappersList);
    ConcurrentHashMap<String, ParamWrapper> wrappers =
        (ConcurrentHashMap<String, ParamWrapper>) mSharedModuleFactory.getWrappers();
    assertTrue(wrappers.containsKey(moduleName));
  }

  @Test
  public void testGetModuleAndMethodDescriptors() {
    String moduleName = "TestSharedLynxModule";
    mSharedModuleFactory.registerModule(moduleName, TestSharedModule.class, null);

    LynxModuleWrapper moduleWrapper = mSharedModuleFactory.getModule(moduleName);
    assertNotNull(moduleWrapper);
    assertNotNull(moduleWrapper.getModule());
    Collection<MethodDescriptor> methodDescriptors = moduleWrapper.getMethodDescriptors();
    assertEquals(4, methodDescriptors.size());

    // test method signature
    methodDescriptors.forEach(methodDescriptor -> {
      switch (methodDescriptor.getName()) {
        case "testMethod1":
          assertEquals("v.Kzi", methodDescriptor.getSignature());
          break;
        case "testMethod2":
          assertEquals("M.KAM", methodDescriptor.getSignature());
          break;
        case "testMethod3":
          assertEquals("v.KMX", methodDescriptor.getSignature());
          break;
        case "testMethod4":
          assertEquals("v.MX", methodDescriptor.getSignature());
          break;
        default:
          break;
      }
    });
  }

  @Test
  public void testPageFactoryPreservesSharedModuleConfiguration() {
    Object sharedExtraData = new Object();
    LynxModule.AuthValidator sharedAuth = (module, method, params) -> true;
    mSharedModuleFactory.setLynxModuleExtraData(sharedExtraData);
    mSharedModuleFactory.registerModuleAuthValidator(sharedAuth);
    mSharedModuleFactory.registerModule("shared", TestSharedModule.class, null);
    LynxModuleWrapper sharedModule = mSharedModuleFactory.getModule("shared");

    LynxModuleFactory pageFactory = new LynxModuleFactory();
    pageFactory.bind(new CommonModuleCreator(mSharedModuleFactory.currentContextFinder()));
    pageFactory.setSharedModuleFactory(mSharedModuleFactory, Collections.emptySet());
    pageFactory.setLynxModuleExtraData(new Object());
    pageFactory.registerModuleAuthValidator((module, method, params) -> false);
    assertSame(sharedModule, pageFactory.getModule("shared"));
    assertSame(sharedExtraData, sharedModule.getModule().mExtraData);
    assertTrue(sharedModule.verify("shared", "testMethod1", new JavaOnlyArray()));
    pageFactory.destroy();
    assertSame(sharedModule, mSharedModuleFactory.getModule("shared"));
  }

  @Test
  public void testPageRegistrationPrecedesCachedGlobalModule() {
    String moduleName = "TestPageRegistrationPrecedesGlobal";
    LynxModuleFactory globalFactory = LynxEnv.inst().getModuleFactory();
    LynxModuleFactory pageFactory = new LynxModuleFactory();
    Object pageExtraData = new Object();
    try {
      globalFactory.registerModule(moduleName, TestSharedModule.class, null);
      mSharedModuleFactory.registerModuleAuthValidator((module, method, params) -> false);
      LynxModuleWrapper cachedGlobalModule = mSharedModuleFactory.getModule(moduleName);
      assertNotNull(cachedGlobalModule);

      pageFactory.bind(new CommonModuleCreator(mSharedModuleFactory.currentContextFinder()));
      pageFactory.registerModule(moduleName, TestSharedModule.class, null);
      pageFactory.setSharedModuleFactory(
          mSharedModuleFactory, Collections.singleton(pageFactory.getWrappers().get(moduleName)));
      pageFactory.setLynxModuleExtraData(pageExtraData);
      pageFactory.registerModuleAuthValidator((module, method, params) -> true);

      LynxModuleWrapper pageModule = pageFactory.getModule(moduleName);
      assertNotNull(pageModule);
      assertSame(pageExtraData, pageModule.getModule().mExtraData);
      assertTrue(pageModule.verify(moduleName, "testMethod1", new JavaOnlyArray()));
      assertSame(cachedGlobalModule, mSharedModuleFactory.getModule(moduleName));
    } finally {
      pageFactory.destroy();
      globalFactory.getWrappers().remove(moduleName);
    }
  }

  @Test
  public void testSharedFactoryReleasedAfterConcurrentPageDestruction() throws Exception {
    Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
    Application application =
        (Application) instrumentation.getTargetContext().getApplicationContext();
    instrumentation.runOnMainSync(() -> LynxEnv.inst().init(application, null, null, null, null));
    ILynxViewGroup group =
        new LynxViewGroupBuilder().setContext(application).setEnableSharedModule(true).build();
    LynxModuleFactory groupFactory = group.getSharedModuleFactory();
    assertNotNull(groupFactory);
    CountDownLatch factoryDestroyed = new CountDownLatch(1);
    AtomicInteger destroyCount = new AtomicInteger();
    groupFactory.setLifecycleListener(new LynxModuleFactory.AbstractLifecycleListener() {
      @Override
      public void onDestroy() {
        destroyCount.incrementAndGet();
        factoryDestroyed.countDown();
      }
    });

    ArrayList<LynxView> pages = new ArrayList<>();
    ExecutorService executor = Executors.newFixedThreadPool(2);
    try {
      instrumentation.runOnMainSync(() -> {
        for (int index = 0; index < 2; index++) {
          pages.add(new LynxViewBuilder().setLynxViewGroup(group).setEnableJSRuntime(true).build(
              application));
        }
      });
      assertTrue(groupFactory.getNativePtr() != 0);
      Future<?> first = executor.submit(pages.get(0)::destroy);
      Future<?> second = executor.submit(pages.get(1)::destroy);
      first.get(10, TimeUnit.SECONDS);
      second.get(10, TimeUnit.SECONDS);
      assertTrue(factoryDestroyed.await(10, TimeUnit.SECONDS));
      assertEquals(1, destroyCount.get());
    } finally {
      executor.shutdown();
      executor.awaitTermination(10, TimeUnit.SECONDS);
      instrumentation.runOnMainSync(() -> {
        for (LynxView page : pages) {
          page.destroy();
        }
        group.release();
      });
    }
  }
}

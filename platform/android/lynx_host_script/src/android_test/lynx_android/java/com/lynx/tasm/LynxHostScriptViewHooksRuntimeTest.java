// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm;

import static com.lynx.tasm.core.resource.LynxResourceLoaderTest.assertBundleResponse;
import static com.lynx.tasm.core.resource.LynxResourceLoaderTest.loadFrameBundleThroughPlatformLoader;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import android.app.Application;
import android.content.Context;
import android.view.View.MeasureSpec;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.hsr.LynxHostScript;
import com.lynx.hsr.LynxHostScriptRuntime;
import com.lynx.jsbridge.LynxMethod;
import com.lynx.jsbridge.LynxModule;
import com.lynx.tasm.core.resource.LynxResourceLoader;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import com.lynx.tasm.resourceprovider.template.LynxTemplateResourceFetcher;
import com.lynx.tasm.resourceprovider.template.TemplateProviderResult;
import com.lynx.tasm.service.LynxServiceCenter;
import com.lynx.tasm.service.security.ILynxSecurityService;
import com.lynx.tasm.service.security.SecurityResult;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collections;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Exercises UI hooks through the installed runtime, including after earlier tests created Views.
 */
@RunWith(AndroidJUnit4.class)
public class LynxHostScriptViewHooksRuntimeTest {
  private static final long TIMEOUT_SECONDS = 10;

  private Context mContext;
  private LynxView mView;
  private Method mSetEnabled;
  private boolean mWasEnabled;
  private boolean mInstalled;

  @Before
  public void setUp() throws Exception {
    mContext =
        InstrumentationRegistry.getInstrumentation().getTargetContext().getApplicationContext();
    onMain(() -> {
      LynxEnv.inst().init((Application) mContext, null, null, null, null);
      assertTrue(LynxHostScriptRuntime.install());
      mInstalled = true;
      LynxHostScriptViewHooks.Delegate delegate = LynxHostScriptViewHooks.getDelegate();
      assertNotNull(delegate);
      try {
        mSetEnabled = delegate.getClass().getDeclaredMethod("setEnabled", boolean.class);
        mSetEnabled.setAccessible(true);
      } catch (ReflectiveOperationException error) {
        throw new AssertionError(error);
      }
      mWasEnabled = LynxHostScriptViewHooks.isEnabled();
      setEnabled(true);
      mView = new LynxViewBuilder().build(mContext);
    });
    // Initialize the real UI provider before registering any test handlers. A second native
    // provider would conflict with this slot when the whole test suite runs in one process.
    load("");
    assertEquals("\"function\"", evaluate("typeof interceptor.on"));
  }

  @After
  public void tearDown() throws Exception {
    try {
      if (mInstalled) {
        load("");
      }
    } finally {
      onMain(() -> {
        if (mView != null) {
          mView.destroy();
          mView = null;
        }
        if (mInstalled) {
          setEnabled(mWasEnabled);
        }
      });
    }
  }

  @Test
  public void createHookPreservesAndPatchesBuilderWithInitializedRuntime() throws Exception {
    LynxViewBuilder original =
        new LynxViewBuilder().setLynxViewConfig(Collections.singletonMap("host", "yes"));
    setInterceptor("view.create", null);
    onMain(() -> assertSame(original, LynxHostScriptViewHooks.beforeCreate(mContext, original)));

    int patchedWidth = MeasureSpec.makeMeasureSpec(720, MeasureSpec.EXACTLY);
    int patchedHeight = MeasureSpec.makeMeasureSpec(1280, MeasureSpec.AT_MOST);
    setInterceptor("view.create",
        "{\"threadStrategy\":" + ThreadStrategyForRendering.PART_ON_LAYOUT.id()
            + ",\"enableJSRuntime\":false,\"presetMeasuredSpec\":{\"width\":" + patchedWidth
            + ",\"height\":" + patchedHeight + "},\"density\":2.25,\"fontScale\":1.25,"
            + "\"lynxViewConfig\":{\"patched\":\"yes\"}}");
    onMain(() -> {
      LynxViewBuilder copy = LynxHostScriptViewHooks.beforeCreate(mContext, original);
      assertNotSame(original, copy);
      assertEquals(ThreadStrategyForRendering.PART_ON_LAYOUT, copy.getThreadStrategy());
      assertFalse(copy.isEnableJSRuntime());
      assertTrue(original.isEnableJSRuntime());
      assertEquals(patchedWidth, copy.getPresetWidthMeasureSpec());
      assertEquals(patchedHeight, copy.getPresetHeightMeasureSpec());
      assertEquals(2.25f, copy.getDensity(), 0.001f);
      assertEquals(1.25f, copy.getFontScale(), 0.001f);
      assertEquals("yes", copy.getLynxViewConfig().get("patched"));
      assertEquals(1, original.getLynxViewConfig().size());
    });
    JSONObject event = new JSONObject(evaluate("lastEvent"));
    assertEquals("yes", event.getJSONObject("request").getJSONObject("lynxViewConfig").get("host"));

    setInterceptor("view.create", "{\"presetMeasuredSpec\":1}");
    onMain(() -> assertSame(original, LynxHostScriptViewHooks.beforeCreate(mContext, original)));

    // Reloading the context removes the handler and restores the no-handler fast path.
    load("");
    onMain(() -> assertSame(original, LynxHostScriptViewHooks.beforeCreate(mContext, original)));
  }

  @Test
  public void globalPropsAndViewportHooksUseRuntimeHandlers() throws Exception {
    setInterceptor("view.updateMetaData", "{\"globalProps\":{\"theme\":\"dark\"}}");
    onMain(() -> {
      TemplateData props = LynxHostScriptViewHooks.beforeUpdateGlobalProps(
          mView.mLynxTemplateRender, TemplateData.fromString("{\"theme\":\"light\"}"));
      assertNotNull(props);
      assertEquals("dark", props.toMap().get("theme"));
    });

    int width = MeasureSpec.makeMeasureSpec(360, MeasureSpec.EXACTLY);
    int height = MeasureSpec.makeMeasureSpec(640, MeasureSpec.EXACTLY);
    int patchedWidth = MeasureSpec.makeMeasureSpec(720, MeasureSpec.EXACTLY);
    int patchedHeight = MeasureSpec.makeMeasureSpec(1280, MeasureSpec.AT_MOST);
    setInterceptor(
        "view.updateViewport", "{\"width\":" + patchedWidth + ",\"height\":" + patchedHeight + "}");
    onMain(() -> {
      long specs =
          LynxHostScriptViewHooks.beforeUpdateViewport(mView.mLynxTemplateRender, width, height);
      assertEquals(patchedWidth, (int) (specs >>> 32));
      assertEquals(patchedHeight, (int) specs);
    });
  }

  @Test
  public void loadTemplateHookUsesRuntimeHandler() throws Exception {
    setInterceptor("view.loadTemplate", "{\"url\":\"assets://patched.js\"}");
    onMain(() -> {
      LynxLoadMeta.Builder builder = new LynxLoadMeta.Builder();
      builder.setUrl("assets://original.js");
      builder.setBinaryData(new byte[] {1, 2, 3});
      builder.setLoadMode(LynxLoadMode.PRE_PAINTING);
      LynxLoadMeta load = builder.build();
      LynxLoadMeta patched =
          LynxHostScriptViewHooks.beforeLoadTemplate(mView.mLynxTemplateRender, load);
      assertEquals("assets://patched.js", patched.getUrl());
      assertEquals("assets://original.js", load.getUrl());
    });
  }

  @Test
  public void resourceMocksUseTemplateVerificationOnTheRequestedThreads() throws Exception {
    onMain(() -> setEnabled(false));
    load("globalThis.fetches = []; interceptor.on('resource.fetch', (event, chain, view) => {"
        + "fetches.push([event.request.url, event.viewId, view.viewId, event.resourceType]);"
        + "return chain.mock({bytes: new Uint8Array([0, 128, 255]).buffer}); });");
    LynxServiceCenter services = LynxServiceCenter.inst();
    ILynxSecurityService previous = services.getService(ILynxSecurityService.class);
    CompletableFuture<Boolean> engineVerified = new CompletableFuture<>();
    CompletableFuture<Boolean> runtimeVerified = new CompletableFuture<>();
    CompletableFuture<Boolean> uiVerified = new CompletableFuture<>();
    ILynxSecurityService verifier = (target, bytes, buffer, url, type) -> {
      boolean correctBytes = Arrays.equals(new byte[] {0, (byte) 128, (byte) 255}, bytes);
      boolean onUI = UIThreadUtils.isOnUiThread();
      if ("engine.js".equals(url) || "runtime.js".equals(url)) {
        CompletableFuture<Boolean> verified =
            "engine.js".equals(url) ? engineVerified : runtimeVerified;
        verified.complete(correctBytes && !onUI
            && type == ILynxSecurityService.LynxTasmType.TYPE_DYNAMIC_COMPONENT);
        return SecurityResult.onReject("test rejection");
      }
      if ("ui.js".equals(url)) {
        // A synchronous UI request resumes inline after the decision.
        uiVerified.complete(correctBytes && onUI
            && type == ILynxSecurityService.LynxTasmType.TYPE_DYNAMIC_COMPONENT);
        return SecurityResult.onSuccess();
      }
      return previous == null ? SecurityResult.onSuccess()
                              : previous.verifyTASM(target, bytes, buffer, url, type);
    };
    services.registerService(verifier);
    try {
      onMain(() -> mView.preloadDynamicComponents(new String[] {"engine.js"}));
      assertTrue(engineVerified.get(TIMEOUT_SECONDS, TimeUnit.SECONDS));
      Field host = LynxTemplateRender.class.getDeclaredField("mHostEnvironment");
      host.setAccessible(true);
      LynxHostEnvironment env = (LynxHostEnvironment) host.get(mView.mLynxTemplateRender);
      assertBundleResponse(
          env.getRuntimeResourceLoader(), "runtime.js", false, "tasm verify failed");
      assertTrue(runtimeVerified.get(TIMEOUT_SECONDS, TimeUnit.SECONDS));
      onMain(() -> assertBundleResponse(env.getEngineResourceLoader(), "ui.js", false, null));
      assertTrue(uiVerified.get(TIMEOUT_SECONDS, TimeUnit.SECONDS));

      String viewId = Long.toString(mView.mLynxTemplateRender.getLogContextSnapshot().viewId);
      JSONArray fetches = new JSONArray(evaluate("fetches"));
      assertEquals(3, fetches.length());
      String[] urls = {"engine.js", "runtime.js", "ui.js"};
      for (int i = 0; i < urls.length; i++) {
        assertEquals(urls[i], fetches.getJSONArray(i).getString(0));
        assertEquals(viewId, fetches.getJSONArray(i).getString(1));
        assertEquals(viewId, fetches.getJSONArray(i).getString(2));
        assertEquals("lazyBundle", fetches.getJSONArray(i).getString(3));
      }
    } finally {
      restoreSecurityService(services, previous);
    }
  }

  @Test
  public void externalJsMockAndRedirectExecuteInBusinessRuntime() throws Exception {
    String syncUrl = "https://example.com/hsr-sync-chunk.js";
    String asyncUrl = "https://example.com/hsr-async-chunk.js";
    String redirectedUrl = "https://example.com/hsr-replacement-chunk.js";
    byte[] mock = chunkBytes("mocked");
    byte[] redirected = chunkBytes("redirected");
    load("globalThis.fetches = []; interceptor.on('resource.fetch', (event, chain) => {"
        + "if (event.resourceType !== 'externalJs') return chain.proceed();"
        + "fetches.push(event.request.url);"
        + "if (event.request.url === " + JSONObject.quote(syncUrl) + ") "
        + "return chain.mock({bytes: " + scriptArrayBuffer(mock) + "});"
        + "return chain.proceed({...event.request, url: " + JSONObject.quote(redirectedUrl)
        + "}); });");

    ExternalScriptResult result = new ExternalScriptResult();
    AtomicInteger fetchCount = new AtomicInteger();
    CompletableFuture<LynxResourceRequest> fetched = new CompletableFuture<>();
    LynxBackgroundRuntimeOptions options = new LynxBackgroundRuntimeOptions();
    options.registerModule("ExternalScriptResult", ExternalScriptResultModule.class, result);
    options.setGenericResourceFetcher(new LynxGenericResourceFetcher() {
      @Override
      public void fetchResource(
          LynxResourceRequest request, LynxResourceCallback<byte[]> callback) {
        fetchCount.incrementAndGet();
        fetched.complete(request);
        if (redirectedUrl.equals(request.getUrl())) {
          callback.onResponse(LynxResourceResponse.onSuccess(redirected));
        } else {
          callback.onResponse(LynxResourceResponse.onFailed(
              new IllegalStateException("Unexpected external JS URL: " + request.getUrl())));
        }
      }

      @Override
      public void fetchResourcePath(
          LynxResourceRequest request, LynxResourceCallback<String> callback) {
        callback.onResponse(
            LynxResourceResponse.onFailed(new IllegalStateException("Unexpected path request")));
      }
    });

    LynxServiceCenter services = LynxServiceCenter.inst();
    ILynxSecurityService previous = services.getService(ILynxSecurityService.class);
    AtomicInteger verificationCalls = new AtomicInteger();
    services.registerService((ILynxSecurityService) (target, bytes, buffer, url, type) -> {
      verificationCalls.incrementAndGet();
      return SecurityResult.onReject("External JS must not use the template verifier");
    });
    LynxBackgroundRuntime runtime = new LynxBackgroundRuntime(mContext, options);
    LynxView[] attached = new LynxView[1];
    try {
      onMain(() -> {
        attached[0] = new LynxViewBuilder().setLynxBackgroundRuntime(runtime).build(mContext);
      });
      runtime.evaluateJavaScript("https://example.com/hsr-test-entry.js",
          "globalThis.initBundle = function(inject) {"
              + "const app = inject.tt;"
              + "app.define('entry', (require, module, exports, Card, setTimeout, setInterval, "
              + "clearTimeout, clearInterval, NativeModules) => {"
              + "const finish = value => NativeModules.ExternalScriptResult.complete(value);"
              + "try {"
              + "const sync = app.lynx.requireModule(" + JSONObject.quote(syncUrl) + ").value;"
              + "app.lynx.requireModuleAsync(" + JSONObject.quote(asyncUrl)
              + ", (error, chunk) => {"
              + "finish(error ? String(error) : sync + ':' + chunk.value); });"
              + "} catch (error) { finish(String(error)); }"
              + "}, 'standaloneScript');"
              + "return app.require('entry', {dynamicComponentEntry: 'standaloneScript'});"
              + "};");
      assertEquals("mocked:redirected", result.value.get(TIMEOUT_SECONDS, TimeUnit.SECONDS));
      assertEquals(1, fetchCount.get());
      LynxResourceRequest request = fetched.get(TIMEOUT_SECONDS, TimeUnit.SECONDS);
      assertEquals(redirectedUrl, request.getUrl());
      assertEquals(LynxResourceRequest.LynxResourceType.LynxResourceTypeExternalJSSource,
          request.getResourceType());
      assertEquals(0, verificationCalls.get());
      JSONArray fetches = new JSONArray(evaluate("fetches"));
      assertEquals(2, fetches.length());
      assertEquals(syncUrl, fetches.getString(0));
      assertEquals(asyncUrl, fetches.getString(1));
    } finally {
      onMain(() -> {
        if (attached[0] != null) {
          attached[0].destroy();
        } else {
          runtime.destroy();
        }
      });
      restoreSecurityService(services, previous);
    }
  }

  @Test
  public void frameRedirectAndMockKeepLynxMLResponsePath() throws Exception {
    String originalUrl = "https://example.com/hsr-frame.lynxml";
    String redirectedUrl = "https://example.com/hsr-redirected-frame.lynxml";
    String mockedUrl = "https://example.com/hsr-mocked-frame.lynxml";
    byte[] source = ("<!doctype lynx><lynx><script thread=\"main\">"
        + "globalThis.frameLoaded = true;</script></lynx>")
                        .getBytes(StandardCharsets.UTF_8);
    load("globalThis.fetches = []; interceptor.on('resource.fetch', (event, chain) => {"
        + "fetches.push(event.resourceType);"
        + "if (event.request.url === " + JSONObject.quote(mockedUrl) + ") "
        + "return chain.mock({bytes: " + scriptArrayBuffer(source) + "});"
        + "return chain.proceed({url: " + JSONObject.quote(redirectedUrl) + "}); });");

    AtomicInteger fetchCount = new AtomicInteger();
    CompletableFuture<String> fetched = new CompletableFuture<>();
    LynxTemplateResourceFetcher fetcher = new LynxTemplateResourceFetcher() {
      @Override
      public void fetchTemplate(
          LynxResourceRequest request, LynxResourceCallback<TemplateProviderResult> callback) {
        fetchCount.incrementAndGet();
        fetched.complete(request.getUrl());
        callback.onResponse(
            LynxResourceResponse.onSuccess(TemplateProviderResult.fromBinary(source)));
      }

      @Override
      public void fetchSSRData(LynxResourceRequest request, LynxResourceCallback<byte[]> callback) {
      }
    };
    LynxResourceLoader loader = new LynxResourceLoader(null, null, fetcher, null);
    loader.setViewId(mView.mLynxTemplateRender.getLogContextSnapshot().viewId);
    LynxServiceCenter services = LynxServiceCenter.inst();
    ILynxSecurityService previous = services.getService(ILynxSecurityService.class);
    AtomicInteger verificationCalls = new AtomicInteger();
    services.registerService((ILynxSecurityService) (target, bytes, buffer, url, type) -> {
      verificationCalls.incrementAndGet();
      return SecurityResult.onReject("Frame LynxML must not use the template verifier");
    });
    try {
      assertTrue(loadFrameBundleThroughPlatformLoader(loader, originalUrl));
      assertTrue(loadFrameBundleThroughPlatformLoader(loader, mockedUrl));
      assertEquals(1, fetchCount.get());
      assertEquals(redirectedUrl, fetched.get(TIMEOUT_SECONDS, TimeUnit.SECONDS));
      assertEquals(0, verificationCalls.get());
      assertEquals("[\"frame\",\"frame\"]", evaluate("fetches"));
    } finally {
      restoreSecurityService(services, previous);
    }
  }

  private static byte[] chunkBytes(String value) {
    return ("globalThis.initBundle = () => ({value: " + JSONObject.quote(value) + "});")
        .getBytes(StandardCharsets.UTF_8);
  }

  private static String scriptArrayBuffer(byte[] data) {
    JSONArray bytes = new JSONArray();
    for (byte value : data) {
      bytes.put(value & 0xff);
    }
    return "new Uint8Array(" + bytes + ").buffer";
  }

  private static void restoreSecurityService(
      LynxServiceCenter services, ILynxSecurityService previous) {
    if (previous == null) {
      services.unregisterService(ILynxSecurityService.class);
    } else {
      services.registerService(previous);
    }
  }

  private static final class ExternalScriptResult {
    final CompletableFuture<String> value = new CompletableFuture<>();
  }

  public static final class ExternalScriptResultModule extends LynxModule {
    private final ExternalScriptResult mResult;

    public ExternalScriptResultModule(Context context, Object param) {
      super(context);
      mResult = (ExternalScriptResult) param;
    }

    @LynxMethod
    public void complete(String value) {
      mResult.value.complete(value);
    }
  }

  @Test
  public void standaloneRuntimeRedirectsOnlyWhileItsViewIsAttached() throws Exception {
    String redirect = "assets://\uD83D\uDE80.js";
    load("globalThis.fetches = []; interceptor.on('resource.fetch', (event, chain) => {"
        + "fetches.push(event.viewId); return chain.proceed({url:" + JSONObject.quote(redirect)
        + "}); });");
    LynxBackgroundRuntimeOptions options = new LynxBackgroundRuntimeOptions();
    options.setTemplateResourceFetcher(new LynxTemplateResourceFetcher() {
      @Override
      public void fetchTemplate(
          LynxResourceRequest request, LynxResourceCallback<TemplateProviderResult> callback) {
        callback.onResponse(LynxResourceResponse.onFailed(new Exception(request.getUrl())));
      }

      @Override
      public void fetchSSRData(LynxResourceRequest request, LynxResourceCallback<byte[]> callback) {
      }
    });
    LynxBackgroundRuntime runtime = new LynxBackgroundRuntime(mContext, options);
    Field original = LynxBackgroundRuntime.class.getDeclaredField("mResourceLoader");
    original.setAccessible(true);
    LynxResourceLoader loader = (LynxResourceLoader) original.get(runtime);
    LynxView[] attached = new LynxView[1];
    try {
      assertBundleResponse(loader, "before.js", false, "before.js");
      onMain(() -> {
        attached[0] = new LynxViewBuilder().setLynxBackgroundRuntime(runtime).build(mContext);
      });
      assertBundleResponse(loader, "attached.js", false, redirect);
      String viewId = Long.toString(attached[0].mLynxTemplateRender.getLogContextSnapshot().viewId);
      assertEquals(new JSONArray().put(viewId).toString(), evaluate("fetches"));
    } finally {
      onMain(() -> {
        if (attached[0] != null) {
          attached[0].destroy();
        } else {
          runtime.destroy();
        }
      });
    }
    assertBundleResponse(loader, "after.js", false, "after.js");
    assertEquals("1", evaluate("fetches.length"));
  }

  private static void setInterceptor(String kind, String patch) throws InterruptedException {
    load("globalThis.lastEvent = null; interceptor.on(" + JSONObject.quote(kind)
        + ", (event, chain) => { lastEvent = event; return chain.proceed("
        + (patch == null ? "" : patch) + "); });");
  }

  private static void load(String source) throws InterruptedException {
    CountDownLatch done = new CountDownLatch(1);
    String[] error = new String[1];
    LynxHostScript.loadScript(
        source, "host-script://view-hooks-test.js", LynxHostScript.THREAD_UI, failure -> {
          error[0] = failure;
          done.countDown();
        });
    assertTrue("UI script load did not complete", done.await(TIMEOUT_SECONDS, TimeUnit.SECONDS));
    assertNull(error[0], error[0]);
  }

  private static String evaluate(String source) throws InterruptedException {
    CountDownLatch done = new CountDownLatch(1);
    String[] result = new String[2];
    LynxHostScript.evaluate(
        source, "host-script://view-hooks-evaluate.js", LynxHostScript.THREAD_UI, (json, error) -> {
          result[0] = json;
          result[1] = error;
          done.countDown();
        });
    assertTrue("UI evaluation did not complete", done.await(TIMEOUT_SECONDS, TimeUnit.SECONDS));
    assertNull(result[1], result[1]);
    return result[0];
  }

  private void setEnabled(boolean enabled) {
    if (mSetEnabled == null) {
      return;
    }
    try {
      mSetEnabled.invoke(null, enabled);
    } catch (ReflectiveOperationException error) {
      throw new AssertionError(error);
    }
  }

  private static void onMain(Runnable action) {
    InstrumentationRegistry.getInstrumentation().runOnMainSync(action);
  }
}

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.fluency;

import static org.mockito.Mockito.*;

import android.app.Application;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.LynxBooleanOption;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.testing.base.TestingUtils;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import junit.framework.TestCase;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class FluencyTraceHelperTest extends TestCase {
  private FluencyTraceHelper mFluencyTraceHelper;
  private FluencyTracerImpl mMockTracer;
  private LynxContext mLynxContext;
  private static long sPolicyVersion;

  @Before
  public void setUp() throws Exception {
    super.setUp();
    mLynxContext = TestingUtils.getLynxContext();
    mMockTracer = mock(FluencyTracerImpl.class);
    mFluencyTraceHelper = new FluencyTraceHelper(mLynxContext);
    Field tracerField = mFluencyTraceHelper.getClass().getDeclaredField("mTracer");
    tracerField.setAccessible(true);
    tracerField.set(mFluencyTraceHelper, mMockTracer);
  }

  @After
  public void tearDown() throws Exception {
    FluencySample.setPageSamplingEnabled(false);
    Field forceEnableField = FluencySample.class.getDeclaredField("sForceEnable");
    forceEnableField.setAccessible(true);
    forceEnableField.setBoolean(FluencySample.class, false);
    super.tearDown();
  }

  private void installPageRate(double rate) {
    LynxEnv.inst().init((Application) InstrumentationRegistry.getInstrumentation()
                            .getTargetContext()
                            .getApplicationContext(),
        null, null, null, null);
    // Use an increasing version even when the test runner retries in the same process.
    sPolicyVersion = Math.max(sPolicyVersion + 1, System.currentTimeMillis());
    String json = "{\"config_version\":" + sPolicyVersion
        + ",\"rules\":[{\"event\":\"lynxsdk_fluency_event\",\"page_id\":\"test/template.js\""
        + ",\"sample_rate\":" + rate + "}]}";
    assertTrue(FluencySample.installPageSamplingConfig(json.getBytes(StandardCharsets.UTF_8)));
    FluencySample.setPageSamplingEnabled(true);
  }

  private void beginPage(String pageId, double templateRate) {
    mLynxContext.beginFluencySamplingLoad(pageId);
    mLynxContext.getFluencyPageSampling().onPageConfigDecoded(templateRate);
  }

  @Test
  public void testPageRuleBypassesLegacyGateAndIsCachedUntilNextLoad() {
    installPageRate(1.0);
    beginPage("test/template.js", FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY);
    assertFalse(mFluencyTraceHelper.shouldSendAllScrollEvent());
    mFluencyTraceHelper.start(1, "scroll", "test");
    verify(mMockTracer).start(eq(1), any());

    installPageRate(0.0);
    mFluencyTraceHelper.start(2, "scroll", "test");
    verify(mMockTracer).start(eq(2), any());

    beginPage("test/template.js", FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY);
    mFluencyTraceHelper.start(3, "scroll", "test");
    verify(mMockTracer, never()).start(eq(3), any());
  }

  @Test
  public void testLegacyFallbackForMissingAndExplicitRules() {
    installPageRate(1.0);
    beginPage("unknown/template.js", FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY);
    mFluencyTraceHelper.start(1, "scroll", "test");
    beginPage("test/template.js", 0.0);
    mFluencyTraceHelper.start(2, "scroll", "test");
    beginPage("test/template.js", FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY);
    mFluencyTraceHelper.setEnabledBySampling(LynxBooleanOption.FALSE);
    mFluencyTraceHelper.start(3, "scroll", "test");
    verify(mMockTracer, never()).start(anyInt(), any());
  }

  @Test
  public void testScrollBeforeConfigDoesNotResampleAfterConfigArrives() {
    installPageRate(1.0);
    mLynxContext.beginFluencySamplingLoad("test/template.js");
    mFluencyTraceHelper.start(1, "scroll", "test");
    mLynxContext.getFluencyPageSampling().onPageConfigDecoded(
        FluencyTraceHelper.UNKNOWN_FLUENCY_PAGECONFIG_PROBABILITY);
    mFluencyTraceHelper.start(2, "scroll", "test");
    verify(mMockTracer, never()).start(anyInt(), any());
  }

  @Test
  public void testStart() {
    int sign = 123;
    String scene = "testScene";
    String tag = "testTag";
    mFluencyTraceHelper.setPageConfigProbability(1.0);
    mFluencyTraceHelper.start(sign, scene, tag);

    verify(mMockTracer)
        .start(eq(sign),
            argThat(config
                -> config.getScene().equals(scene) && config.getTag().equals(tag)
                    && config.getPageConfigProbability() == 1.0));
  }

  @Test
  public void testStop() {
    int sign = 123;
    mFluencyTraceHelper.setPageConfigProbability(1.0);
    mFluencyTraceHelper.stop(sign);

    verify(mMockTracer).stop(sign);
  }

  @Test
  public void testShouldSendAllScrollEvent() throws Exception {
    // Default behavior
    assertFalse(mFluencyTraceHelper.shouldSendAllScrollEvent());

    // Settings ON
    Field forceEnableField = FluencySample.class.getDeclaredField("sForceEnable");
    forceEnableField.setAccessible(true);
    forceEnableField.setBoolean(FluencySample.class, true);
    assertTrue(mFluencyTraceHelper.shouldSendAllScrollEvent());

    // Force OFF
    mFluencyTraceHelper.setPageConfigProbability(0.0);
    assertFalse(mFluencyTraceHelper.shouldSendAllScrollEvent());

    // Force ON
    mFluencyTraceHelper.setPageConfigProbability(1.0);
    assertTrue(mFluencyTraceHelper.shouldSendAllScrollEvent());
  }
}

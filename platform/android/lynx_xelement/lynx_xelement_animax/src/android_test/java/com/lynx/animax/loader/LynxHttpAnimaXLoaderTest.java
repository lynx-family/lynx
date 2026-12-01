// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.loader;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.animax.ability.BaseAbility;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.provider.LynxResResponse;
import com.lynx.tasm.provider.ResProvider;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import java.io.ByteArrayInputStream;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.mockito.ArgumentCaptor;
import org.mockito.Mock;
import org.mockito.MockitoAnnotations;

@RunWith(AndroidJUnit4.class)
public class LynxHttpAnimaXLoaderTest {
  private LynxHttpAnimaXLoader loader;

  @Mock private BaseAbility mockAbility;
  @Mock private LynxContext mockContext;
  @Mock private LynxGenericResourceFetcher mockFetcher;
  @Mock private IAnimaXLoaderCompletionHandler mockCompletionHandler;
  @Mock private IAnimaXLoaderRequest mockRequest;

  @Before
  public void setUp() {
    MockitoAnnotations.openMocks(this);
    when(mockContext.getGenericResourceFetcher()).thenReturn(mockFetcher);
    loader = new LynxHttpAnimaXLoader(mockAbility, mockContext);
  }

  @Test
  public void testGetScheme() {
    assertEquals(AnimaXLoaderScheme.HTTP, loader.getScheme());
  }

  @Test
  public void testLoadWithGenericFetcher_Success() {
    // Arrange
    String testUrl = "https://example.com/test.json";
    byte[] testData = "test data".getBytes();
    when(mockRequest.getUri()).thenReturn(testUrl);
    when(mockRequest.getImageInfo()).thenReturn(null);

    // Act
    loader.load(mockRequest, mockCompletionHandler);

    // Capture the callback
    ArgumentCaptor<LynxResourceCallback<byte[]>> callbackCaptor =
        ArgumentCaptor.forClass(LynxResourceCallback.class);
    verify(mockFetcher).fetchResource(any(), callbackCaptor.capture());

    // Create actual response instead of mocking
    LynxResourceResponse<byte[]> response = LynxResourceResponse.onSuccess(testData);
    callbackCaptor.getValue().onResponse(response);

    // Assert
    ArgumentCaptor<AnimaXLoaderResponse<?>> responseCaptor =
        ArgumentCaptor.forClass(AnimaXLoaderResponse.class);
    verify(mockCompletionHandler).onComplete(responseCaptor.capture());

    AnimaXLoaderResponse<?> capturedResponse = responseCaptor.getValue();
    assertArrayEquals(testData, (byte[]) capturedResponse.getData());
  }

  @Test
  public void testLoadWithGenericFetcher_Error() {
    // Arrange
    String testUrl = "https://example.com/test.json";
    when(mockRequest.getUri()).thenReturn(testUrl);
    when(mockRequest.getImageInfo()).thenReturn(null);

    // Act
    loader.load(mockRequest, mockCompletionHandler);

    // Capture the callback
    ArgumentCaptor<LynxResourceCallback<byte[]>> callbackCaptor =
        ArgumentCaptor.forClass(LynxResourceCallback.class);
    verify(mockFetcher).fetchResource(any(), callbackCaptor.capture());

    // Create actual error response instead of mocking
    Exception testError = new Exception("Test error");
    LynxResourceResponse response = LynxResourceResponse.onFailed(testError);
    callbackCaptor.getValue().onResponse(response);

    // Assert
    ArgumentCaptor<AnimaXLoaderResponse<?>> responseCaptor =
        ArgumentCaptor.forClass(AnimaXLoaderResponse.class);
    verify(mockCompletionHandler).onComplete(responseCaptor.capture());

    AnimaXLoaderResponse<?> capturedResponse = responseCaptor.getValue();
    assertSame(capturedResponse.getType(), AnimaXLoaderResponse.Type.ERROR);
    assertNotNull(capturedResponse.getData());
  }

  @Test
  public void testLoadImageRequest() {
    // Arrange
    String testUrl = "https://example.com/test.jpg";
    when(mockRequest.getUri()).thenReturn(testUrl);
    when(mockRequest.getImageInfo()).thenReturn(mock(IAnimaXLoaderRequest.IImageInfo.class));
    when(mockAbility.redirectUrl(testUrl)).thenReturn("https://example.com/redirected.jpg");

    // Act
    loader.load(mockRequest, mockCompletionHandler);

    // Assert
    verify(mockFetcher, never()).fetchResource(any(), any());
    // Note: Further assertions would depend on image service implementation
  }

  @Test
  public void testLoadWithNullFetcher() {
    // Arrange
    when(mockContext.getGenericResourceFetcher()).thenReturn(null);
    when(mockRequest.getUri()).thenReturn("https://example.com/test.json");
    when(mockRequest.getImageInfo()).thenReturn(null);

    // Act
    loader.load(mockRequest, mockCompletionHandler);

    // Assert
    verify(mockFetcher, never()).fetchResource(any(), any());
  }

  // The results map is how the adapter hands the host result to the SDK. Entries only exist
  // while the completion handler runs.
  private List<Map<String, Object>> loadAndCollectResults(
      Map<AnimaXLoaderResponse<?>, Map<String, Object>> results, CountDownLatch done) {
    List<Map<String, Object>> seen = new CopyOnWriteArrayList<>();
    loader.loadWithResponseInfo(mockRequest, response -> {
      Map<String, Object> result = results.get(response);
      if (result != null) {
        seen.add(result);
      }
      done.countDown();
    }, results);
    return seen;
  }

  private static Map<String, Object> extra(Object cacheSource, Object requestReused) {
    Map<String, Object> extra = new HashMap<>();
    extra.put("cache_source", cacheSource);
    extra.put("request_reused", requestReused);
    return extra;
  }

  // Delivers a successful generic fetch whose response carries the given extra.
  private List<Map<String, Object>> loadWithGenericExtra(
      Map<AnimaXLoaderResponse<?>, Map<String, Object>> results, Map<String, Object> extra) {
    when(mockRequest.getUri()).thenReturn("https://example.com/test.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    List<Map<String, Object>> seen = loadAndCollectResults(results, new CountDownLatch(1));

    ArgumentCaptor<LynxResourceCallback<byte[]>> callbackCaptor =
        ArgumentCaptor.forClass(LynxResourceCallback.class);
    verify(mockFetcher).fetchResource(any(), callbackCaptor.capture());
    LynxResourceResponse<byte[]> response = LynxResourceResponse.onSuccess(new byte[] {1});
    response.setExtra(extra);
    callbackCaptor.getValue().onResponse(response);
    return seen;
  }

  @Test
  public void genericFetcherPassesTheHostResultWithTheResponse() {
    Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
    Map<String, Object> extra = extra("offline", true);
    extra.put("from_memory", true);
    List<Map<String, Object>> seen = loadWithGenericExtra(results, extra);

    assertEquals(1, seen.size());
    assertEquals("offline", seen.get(0).get("cache_source"));
    assertEquals(true, seen.get(0).get("from_memory"));
    assertEquals(true, seen.get(0).get("request_reused"));
    assertTrue(results.isEmpty());
  }

  @Test
  public void reusedRequestWithoutSourceIsPassedAsUnknown() {
    Map<String, Object> extra = new HashMap<>();
    extra.put("request_reused", true);
    List<Map<String, Object>> seen = loadWithGenericExtra(new ConcurrentHashMap<>(), extra);

    assertEquals(1, seen.size());
    assertEquals("unknown", seen.get(0).get("cache_source"));
    assertEquals(true, seen.get(0).get("request_reused"));
  }

  @Test
  public void memoryHitWithoutSourceIsPassedAsUnknown() {
    Map<String, Object> extra = new HashMap<>();
    extra.put("from_memory", true);
    List<Map<String, Object>> seen = loadWithGenericExtra(new ConcurrentHashMap<>(), extra);

    assertEquals(1, seen.size());
    assertEquals("unknown", seen.get(0).get("cache_source"));
    assertEquals(true, seen.get(0).get("from_memory"));
  }

  @Test
  public void extraWithoutTheReportedKeysPassesNothing() {
    Map<String, Object> extra = new HashMap<>();
    extra.put("other", "value");
    assertTrue(loadWithGenericExtra(new ConcurrentHashMap<>(), extra).isEmpty());
  }

  @Test
  public void genericFetcherWithoutHostResultPassesNothing() {
    when(mockRequest.getUri()).thenReturn("https://example.com/test.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
    CountDownLatch done = new CountDownLatch(1);
    List<Map<String, Object>> seen = loadAndCollectResults(results, done);

    ArgumentCaptor<LynxResourceCallback<byte[]>> callbackCaptor =
        ArgumentCaptor.forClass(LynxResourceCallback.class);
    verify(mockFetcher).fetchResource(any(), callbackCaptor.capture());
    callbackCaptor.getValue().onResponse(LynxResourceResponse.onSuccess(new byte[] {1}));

    assertEquals(0, done.getCount());
    assertTrue(seen.isEmpty());
  }

  @Test
  public void legacyProviderPassesTheHostResultWithTheResponse() throws InterruptedException {
    when(mockContext.getGenericResourceFetcher()).thenReturn(null);
    when(mockRequest.getUri()).thenReturn("https://example.com/legacy.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    ResProvider previous = LynxEnv.inst().getResProvider();
    LynxEnv.inst().setResProvider((request, callback) -> {
      LynxResResponse response = new LynxResResponse();
      response.setInputStream(new ByteArrayInputStream(new byte[] {1}));
      response.setExtra(extra("disk_cache", false));
      callback.onSuccess(response);
    });
    try {
      Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
      CountDownLatch done = new CountDownLatch(1);
      List<Map<String, Object>> seen = loadAndCollectResults(results, done);

      assertTrue(done.await(5, TimeUnit.SECONDS));
      assertEquals(1, seen.size());
      assertEquals("disk_cache", seen.get(0).get("cache_source"));
      assertEquals(false, seen.get(0).get("request_reused"));
    } finally {
      LynxEnv.inst().setResProvider(previous);
    }
  }

  // With Lynx versions without getExtra(), a reported load still completes with its data, and
  // the source is reported as unknown.
  @Test
  public void lynxWithoutExtraCompletesTheLoadWithoutHostResult() throws InterruptedException {
    when(mockContext.getGenericResourceFetcher()).thenReturn(null);
    when(mockRequest.getUri()).thenReturn("https://example.com/legacy.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    LynxResResponse response = spy(new LynxResResponse());
    response.setInputStream(new ByteArrayInputStream(new byte[] {1}));
    doThrow(new NoSuchMethodError()).when(response).getExtra();
    ResProvider previous = LynxEnv.inst().getResProvider();
    LynxEnv.inst().setResProvider((request, callback) -> callback.onSuccess(response));
    try {
      Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
      List<Object> data = new CopyOnWriteArrayList<>();
      List<Map<String, Object>> seen = new CopyOnWriteArrayList<>();
      CountDownLatch done = new CountDownLatch(1);
      loader.loadWithResponseInfo(mockRequest, result -> {
        data.add(result.getData());
        Map<String, Object> hostResult = results.get(result);
        if (hostResult != null) {
          seen.add(hostResult);
        }
        done.countDown();
      }, results);

      assertTrue(done.await(5, TimeUnit.SECONDS));
      verify(response).getExtra();
      assertEquals(1, data.size());
      assertArrayEquals(new byte[] {1}, (byte[]) data.get(0));
      assertTrue(seen.isEmpty());
    } finally {
      LynxEnv.inst().setResProvider(previous);
    }
  }

  // Lynx versions without getExtra() must still complete loads that are not reported.
  @Test
  public void loadWithoutReportingDoesNotReadTheHostResult() throws InterruptedException {
    when(mockContext.getGenericResourceFetcher()).thenReturn(null);
    when(mockRequest.getUri()).thenReturn("https://example.com/legacy.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    LynxResResponse response = spy(new LynxResResponse());
    response.setInputStream(new ByteArrayInputStream(new byte[] {1}));
    ResProvider previous = LynxEnv.inst().getResProvider();
    LynxEnv.inst().setResProvider((request, callback) -> callback.onSuccess(response));
    try {
      CountDownLatch done = new CountDownLatch(1);
      loader.load(mockRequest, result -> done.countDown());

      assertTrue(done.await(5, TimeUnit.SECONDS));
      verify(response, never()).getExtra();
    } finally {
      LynxEnv.inst().setResProvider(previous);
    }
  }
}

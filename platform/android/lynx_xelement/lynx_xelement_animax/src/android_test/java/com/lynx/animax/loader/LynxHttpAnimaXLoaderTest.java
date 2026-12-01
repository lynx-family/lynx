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
import com.lynx.tasm.resourceprovider.LynxResourceResponseInfo;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import java.io.ByteArrayInputStream;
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

  @Test
  public void genericFetcherPassesTheHostResultWithTheResponse() {
    when(mockRequest.getUri()).thenReturn("https://example.com/test.json");
    when(mockRequest.getImageInfo()).thenReturn(null);
    Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
    List<Map<String, Object>> seen = loadAndCollectResults(results, new CountDownLatch(1));

    ArgumentCaptor<LynxResourceCallback<byte[]>> callbackCaptor =
        ArgumentCaptor.forClass(LynxResourceCallback.class);
    verify(mockFetcher).fetchResource(any(), callbackCaptor.capture());
    LynxResourceResponse<byte[]> response = LynxResourceResponse.onSuccess(new byte[] {1});
    response.setResponseInfo(
        new LynxResourceResponseInfo(LynxResourceResponseInfo.Source.MEMORY, true));
    callbackCaptor.getValue().onResponse(response);

    assertEquals(1, seen.size());
    assertEquals("memory", seen.get(0).get("cache_source"));
    assertEquals(true, seen.get(0).get("request_reused"));
    assertTrue(results.isEmpty());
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
      response.setResponseInfo(
          new LynxResourceResponseInfo(LynxResourceResponseInfo.Source.DISK_CACHE, false));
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

  // Lynx versions without getResponseInfo() must still complete loads that are not reported.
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
      verify(response, never()).getResponseInfo();
    } finally {
      LynxEnv.inst().setResProvider(previous);
    }
  }
}

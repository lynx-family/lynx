// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.jsbridge;

import static org.junit.Assert.*;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.Mockito.*;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.generic.LynxGenericResourceFetcher;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class LynxResourceModuleReadBytesTest {
  private static final String URI = "local:///files/animated%20icon.json?v=1#frame";
  private final LynxContext mContext = mock(LynxContext.class);
  private final LynxGenericResourceFetcher mFetcher = mock(LynxGenericResourceFetcher.class);
  private final LynxResourceModule mModule = new LynxResourceModule(mContext);
  private final BlockingQueue<LynxResourceRequest> mRequests = new LinkedBlockingQueue<>();
  private final BlockingQueue<LynxResourceCallback<byte[]>> mPending = new LinkedBlockingQueue<>();
  private final BlockingQueue<Object[]> mResults = new LinkedBlockingQueue<>();

  @Before
  public void setUp() {
    when(mContext.getGenericResourceFetcher()).thenReturn(mFetcher);
    doAnswer(call -> {
      mRequests.add(call.getArgument(0));
      mPending.add(call.getArgument(1));
      return null;
    })
        .when(mFetcher)
        .fetchResource(any(), any());
  }

  private LynxResourceCallback<byte[]> startRead() throws Exception {
    mModule.readBytes(URI, null, mResults::add);
    LynxResourceCallback<byte[]> pending = mPending.poll(5, TimeUnit.SECONDS);
    assertNotNull(pending);
    return pending;
  }

  private byte[] nextResult() throws Exception {
    Object[] args = mResults.poll(5, TimeUnit.SECONDS);
    assertNotNull(args);
    assertEquals(1, args.length);
    return (byte[]) args[0];
  }

  private void assertPayload(byte[] data) throws Exception {
    startRead().onResponse(LynxResourceResponse.onSuccess(data));
    assertArrayEquals(data, nextResult());
  }

  @Test
  public void readsTextThroughThePageFetcher() throws Exception {
    String text = "{\"text\":\"\u96ea\uD83D\uDC31\"}";
    assertPayload(text.getBytes(StandardCharsets.UTF_8));
    LynxResourceRequest request = mRequests.remove();
    assertEquals(URI, request.getUrl());
    assertSame(mContext, request.getLynxContext());
    assertEquals(
        LynxResourceRequest.LynxResourceType.LynxResourceTypeGeneric, request.getResourceType());
    assertEquals(LynxResourceRequest.AsyncMode.EXACTLY_ASYNC, request.getAsyncMode());
  }

  @Test
  public void preservesBinaryAndEmptyFiles() throws Exception {
    assertPayload(new byte[] {(byte) 0xff});
    assertPayload(new byte[] {'a', 0, 'b'});
    assertPayload(new byte[0]);
  }

  @Test
  public void forwardsResourceUrisToTheFetcherUnchanged() throws Exception {
    for (String uri : new String[] {
             "https://example.org/a%20b?q=1", "bundle://example/path.json", "custom://key"}) {
      mModule.readBytes(uri, new JavaOnlyMap(), mResults::add);
      LynxResourceRequest request = mRequests.poll(5, TimeUnit.SECONDS);
      assertNotNull(request);
      assertEquals(uri, request.getUrl());
      assertEquals(LynxResourceRequest.AsyncMode.EXACTLY_ASYNC, request.getAsyncMode());
      LynxResourceCallback<byte[]> pending = mPending.poll(5, TimeUnit.SECONDS);
      assertNotNull(pending);
      pending.onResponse(LynxResourceResponse.onSuccess(new byte[] {'x'}));
      assertArrayEquals(new byte[] {'x'}, nextResult());
    }
  }

  @Test
  public void requestsSyncOnTheCallingThread() throws Exception {
    Thread caller = Thread.currentThread();
    doAnswer(call -> {
      LynxResourceRequest request = call.getArgument(0);
      LynxResourceCallback<byte[]> callback = call.getArgument(1);
      assertSame(caller, Thread.currentThread());
      assertEquals(LynxResourceRequest.AsyncMode.EXACTLY_SYNC, request.getAsyncMode());
      callback.onResponse(LynxResourceResponse.onSuccess(new byte[] {'x'}));
      return null;
    })
        .when(mFetcher)
        .fetchResource(any(), any());
    JavaOnlyMap options = new JavaOnlyMap();
    options.putBoolean("sync", true);
    mModule.readBytes(URI, options, mResults::add);
    assertEquals(1, mResults.size());
    assertArrayEquals(new byte[] {'x'}, nextResult());
  }

  @Test
  public void returnsNullForEmptyUri() throws Exception {
    mModule.readBytes("", null, mResults::add);
    assertNull(nextResult());
    mModule.readBytes(null, null, mResults::add);
    assertNull(nextResult());
    verify(mFetcher, never()).fetchResource(any(), any());
  }

  @Test
  public void returnsNullForMissingFetcherAndFailedReads() throws Exception {
    LynxResourceCallback<byte[]> pending = startRead();
    pending.onResponse(LynxResourceResponse.onFailed(new Exception()));
    pending.onResponse(LynxResourceResponse.onSuccess(new byte[0]));
    assertNull(nextResult());
    assertTrue(mResults.isEmpty());
    startRead().onResponse(LynxResourceResponse.onSuccess(null));
    assertNull(nextResult());
    doThrow(new IllegalStateException()).when(mFetcher).fetchResource(any(), any());
    mModule.readBytes(URI, null, mResults::add);
    assertNull(nextResult());
    when(mContext.getGenericResourceFetcher()).thenReturn(null);
    mModule.readBytes(URI, null, mResults::add);
    assertNull(nextResult());
  }

  @Test
  public void ignoresResultsAfterDestruction() throws Exception {
    LynxResourceCallback<byte[]> pending = startRead();
    mModule.destroy();
    pending.onResponse(LynxResourceResponse.onSuccess(new byte[] {'x'}));
    mModule.readBytes(URI, null, mResults::add);
    assertTrue(mResults.isEmpty());
    verify(mFetcher).fetchResource(any(), any());
  }
}

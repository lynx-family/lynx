// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.resourceprovider;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class LynxResourceResponseTest {
  @Test
  public void responseInfoIsAbsentUntilTheFetcherSetsIt() {
    LynxResourceResponse<byte[]> response = LynxResourceResponse.onSuccess(new byte[] {1});
    assertNull(response.getResponseInfo());

    LynxResourceResponseInfo info =
        new LynxResourceResponseInfo(LynxResourceResponseInfo.Source.DISK_CACHE, true);
    response.setResponseInfo(info);
    assertSame(info, response.getResponseInfo());
    assertEquals(LynxResourceResponseInfo.Source.DISK_CACHE, info.getSource());
    assertTrue(info.isRequestReused());
  }

  @Test
  public void nullSourceIsUnknown() {
    LynxResourceResponseInfo info = new LynxResourceResponseInfo(null, true);
    assertEquals(LynxResourceResponseInfo.Source.UNKNOWN, info.getSource());
    assertTrue(info.isRequestReused());
  }

  @Test
  public void failedResponseKeepsTheReportedInfo() {
    LynxResourceResponse<?> response = LynxResourceResponse.onFailed(new Exception("failed"));
    LynxResourceResponseInfo info =
        new LynxResourceResponseInfo(LynxResourceResponseInfo.Source.NETWORK, false);
    response.setResponseInfo(info);
    assertEquals(LynxResourceResponse.ResponseState.FAILED, response.getState());
    assertSame(info, response.getResponseInfo());
    assertFalse(info.isRequestReused());
  }
}

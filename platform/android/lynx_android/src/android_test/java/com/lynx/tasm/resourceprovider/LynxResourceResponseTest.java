// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.resourceprovider;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;

import java.util.HashMap;
import java.util.Map;
import org.junit.Test;

public class LynxResourceResponseTest {
  @Test
  public void extraIsAbsentUntilTheFetcherSetsIt() {
    LynxResourceResponse<byte[]> response = LynxResourceResponse.onSuccess(new byte[] {1});
    assertNull(response.getExtra());

    Map<String, Object> extra = new HashMap<>();
    extra.put("cache_source", "disk_cache");
    response.setExtra(extra);
    assertSame(extra, response.getExtra());
  }

  @Test
  public void failedResponseKeepsTheExtra() {
    LynxResourceResponse<?> response = LynxResourceResponse.onFailed(new Exception("failed"));
    Map<String, Object> extra = new HashMap<>();
    extra.put("request_reused", true);
    response.setExtra(extra);
    assertEquals(LynxResourceResponse.ResponseState.FAILED, response.getState());
    assertSame(extra, response.getExtra());
  }
}

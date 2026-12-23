// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.when;

import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.mapbuffer.MapBuffer;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

public class StylesDiffMapTest {
  @Before
  public void setUp() throws Exception {}

  @After
  public void tearDown() throws Exception {}

  @Test
  public void testOnlyTransformAndOpacity() {
    JavaOnlyMap props = new JavaOnlyMap();
    MapBuffer styles = mock(MapBuffer.class);
    StylesDiffMap diff = new StylesDiffMap(props, styles);
    assertFalse(diff.hasOnlyTransformAndOpacity());
    props.putDouble(PropsConstants.OPACITY, 0.5);
    assertTrue(diff.hasOnlyTransformAndOpacity());
    when(styles.count()).thenReturn(1);
    assertFalse(diff.hasOnlyTransformAndOpacity());
    when(styles.contains(PropertyIDConstants.Transform)).thenReturn(true);
    assertTrue(diff.hasOnlyTransformAndOpacity());
    props.putString(PropsConstants.SRC, "image.png");
    assertFalse(diff.hasOnlyTransformAndOpacity());
  }

  @Test
  public void testIsEmpty() {
    StylesDiffMap map0 = new StylesDiffMap(null);
    assertTrue(map0.isEmpty());

    StylesDiffMap map1 = new StylesDiffMap(new JavaOnlyMap());
    assertTrue(map1.isEmpty());

    JavaOnlyMap onlyMap = new JavaOnlyMap();
    onlyMap.put("test", 1);
    StylesDiffMap map2 = new StylesDiffMap(onlyMap);
    assertFalse(map2.isEmpty());
  }
}

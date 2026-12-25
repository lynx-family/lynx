// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.when;

import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.mapbuffer.MapBuffer;
import com.lynx.tasm.behavior.StylesDiffMap.ViewUpdate;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

public class StylesDiffMapTest {
  @Before
  public void setUp() throws Exception {}

  @After
  public void tearDown() throws Exception {}

  @Test
  public void viewPropertiesMustAccountForBothMaps() {
    JavaOnlyMap props = new JavaOnlyMap();
    MapBuffer styles = mock(MapBuffer.class);
    StylesDiffMap diff = new StylesDiffMap(props, styles);
    assertEquals(ViewUpdate.REDRAW, diff.getViewUpdate());
    when(styles.count()).thenReturn(1);
    when(styles.contains(PropertyIDConstants.Opacity)).thenReturn(true);
    assertEquals(ViewUpdate.OPACITY_ONLY, diff.getViewUpdate());
    props.putNull(PropsConstants.TRANSFORM);
    assertEquals(ViewUpdate.TRANSFORM, diff.getViewUpdate());
    when(styles.count()).thenReturn(2);
    assertEquals(ViewUpdate.REDRAW, diff.getViewUpdate());
    when(styles.contains(PropertyIDConstants.TransformOrigin)).thenReturn(true);
    assertEquals(ViewUpdate.TRANSFORM, diff.getViewUpdate());
    props.putString(PropsConstants.SRC, "a.png");
    assertEquals(ViewUpdate.REDRAW, diff.getViewUpdate());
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

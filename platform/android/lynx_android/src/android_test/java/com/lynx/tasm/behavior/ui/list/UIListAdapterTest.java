// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.list;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.fail;
import static org.mockito.Mockito.mock;

import androidx.recyclerview.widget.RecyclerView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class UIListAdapterTest {
  private JavaOnlyMap moves(JavaOnlyArray from, JavaOnlyArray to) {
    JavaOnlyMap diff = new JavaOnlyMap();
    diff.put("moveFrom", from);
    diff.put("moveTo", to);
    return diff;
  }

  private void checkDispatch(String before, String after, JavaOnlyMap diff) {
    UIListAdapter adapter = new UIListAdapter(mock(UIList.class), mock(AppearEventCourier.class));
    StringBuilder visible = new StringBuilder(before);
    adapter.registerAdapterDataObserver(new RecyclerView.AdapterDataObserver() {
      @Override
      public void onChanged() {
        fail("A diff must preserve incremental notifications");
      }

      @Override
      public void onItemRangeChanged(int position, int count, Object payload) {
        assertEquals(1, count);
        assertEquals(after.charAt((Integer) payload), visible.charAt(position));
      }

      @Override
      public void onItemRangeMoved(int from, int to, int count) {
        assertEquals(1, count);
        char key = visible.charAt(from);
        visible.deleteCharAt(from).insert(to, key);
      }

      @Override
      public void onItemRangeRemoved(int position, int count) {
        visible.delete(position, position + count);
      }

      @Override
      public void onItemRangeInserted(int position, int count) {
        visible.insert(position, after, position, position + count);
      }
    });
    JavaOnlyArray keys = new JavaOnlyArray();
    JavaOnlyArray types = new JavaOnlyArray();
    for (int index = 0; index < after.length(); ++index) {
      keys.pushString(String.valueOf(after.charAt(index)));
      types.pushString("cell");
    }
    JavaOnlyMap info = new JavaOnlyMap();
    info.put("itemkeys", keys);
    info.put("viewTypes", types);
    info.put("newarch", true);
    info.put("diffable", true);
    info.put("diffResult", diff);
    adapter.mDiffResultConsumed = true;
    adapter.updateChildrenInfo(info);
    assertEquals(after, visible.toString());
  }

  @Test
  public void swapFirstAndLastKeepsMiddleItem() {
    checkDispatch("123", "321", moves(JavaOnlyArray.of(1, 2), JavaOnlyArray.of(1, 0)));
  }

  @Test
  public void moveFirstItemToEndAfterSwap() {
    checkDispatch("321", "213", moves(JavaOnlyArray.of(0), JavaOnlyArray.of(2)));
  }

  @Test
  public void moveConsecutiveItemsToEnd() {
    checkDispatch("12345", "34512", moves(JavaOnlyArray.of(0, 1), JavaOnlyArray.of(3, 4)));
  }

  @Test
  public void moveAcrossRemovalInsertionAndUpdate() {
    JavaOnlyMap diff = moves(JavaOnlyArray.of(2, 5), JavaOnlyArray.of(4, 0));
    diff.put("removals", JavaOnlyArray.of(1));
    diff.put("insertions", JavaOnlyArray.of(1));
    diff.put("updateFrom", JavaOnlyArray.of(0));
    diff.put("updateTo", JavaOnlyArray.of(2));
    checkDispatch("123456", "671435", diff);
  }

  @Test
  public void moveOneItemAcrossInsertion() {
    JavaOnlyMap diff = moves(JavaOnlyArray.of(0), JavaOnlyArray.of(3));
    diff.put("insertions", JavaOnlyArray.of(0));
    checkDispatch("123", "4231", diff);
  }
}

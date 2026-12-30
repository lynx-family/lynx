// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui.list;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.verifyNoInteractions;

import android.view.View;
import android.view.ViewGroup;
import androidx.recyclerview.widget.RecyclerView;
import androidx.recyclerview.widget.StaggeredGridLayoutManager;
import androidx.test.annotation.UiThreadTest;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class ListLayoutManagerTest {
  private static class WaterfallAdapter extends RecyclerView.Adapter<RecyclerView.ViewHolder> {
    private static final int[] HEIGHTS = {80, 140, 200, 80, 140};
    int firstBoundPosition = Integer.MAX_VALUE;

    @Override
    public RecyclerView.ViewHolder onCreateViewHolder(ViewGroup parent, int viewType) {
      return new RecyclerView.ViewHolder(new View(parent.getContext())) {};
    }

    @Override
    public void onBindViewHolder(RecyclerView.ViewHolder holder, int position) {
      firstBoundPosition = Math.min(firstBoundPosition, position);
      boolean header = position < 2;
      int height = header ? 60 : HEIGHTS[(position - 2) % HEIGHTS.length];
      StaggeredGridLayoutManager.LayoutParams params =
          new StaggeredGridLayoutManager.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, height);
      params.setFullSpan(header);
      holder.itemView.setLayoutParams(params);
    }

    @Override
    public int getItemCount() {
      return 100;
    }
  }

  private void layout(RecyclerView view) {
    layout(view, 720);
  }

  private void layout(RecyclerView view, int viewport) {
    int size = View.MeasureSpec.makeMeasureSpec(viewport, View.MeasureSpec.EXACTLY);
    view.measure(size, size);
    view.layout(0, 0, viewport, viewport);
  }

  private void checkCell(RecyclerView.LayoutManager manager, int position, int left, int top) {
    View cell = manager.findViewByPosition(position);
    assertNotNull(cell);
    assertEquals(left, cell.getLeft());
    assertEquals(top, cell.getTop());
  }

  private RecyclerView createRecyclerView() {
    return new RecyclerView(InstrumentationRegistry.getInstrumentation().getTargetContext());
  }

  private StaggeredGridLayoutManager setUpWaterfall(RecyclerView view, UIList list) {
    list.mEnableScroll = true;
    list.mListEventManager = mock(ListEventManager.class);
    StaggeredGridLayoutManager manager =
        new ListLayoutManager.ListStaggeredGridLayoutManager(2, 0, RecyclerView.VERTICAL, list);
    view.setLayoutManager(manager);
    return manager;
  }

  @Test
  @UiThreadTest
  public void waterfallJumpPreservesColumnOffsets() {
    RecyclerView view = createRecyclerView();
    UIList list = mock(UIList.class);
    StaggeredGridLayoutManager manager = setUpWaterfall(view, list);
    WaterfallAdapter adapter = new WaterfallAdapter();
    view.setAdapter(adapter);
    layout(view);
    assertNull(manager.findViewByPosition(15));

    manager.scrollToPositionWithOffset(15, 24);
    layout(view);
    checkCell(manager, 14, 360, -76);
    checkCell(manager, 15, 0, 24);
    checkCell(manager, 16, 0, 104);
    checkCell(manager, 17, 360, 124);

    manager.scrollToPositionWithOffset(15, 0);
    layout(view);
    checkCell(manager, 15, 0, 0);
    checkCell(manager, 17, 360, 100);

    assertNull(manager.findViewByPosition(10));
    manager.scrollToPositionWithOffset(10, 0);
    layout(view);
    checkCell(manager, 10, 0, 0);
    checkCell(manager, 11, 360, 60);

    adapter.firstBoundPosition = Integer.MAX_VALUE;
    manager.scrollToPositionWithOffset(80, 0);
    layout(view);
    assertEquals(80, adapter.firstBoundPosition);
    assertEquals(0, manager.findViewByPosition(80).getTop());
    verifyNoInteractions(list.mListEventManager);
  }

  private StaggeredGridLayoutManager layoutUniformWaterfall(RecyclerView view) {
    StaggeredGridLayoutManager manager = setUpWaterfall(view, mock(UIList.class));
    view.setAdapter(new WaterfallAdapter() {
      @Override
      public void onBindViewHolder(RecyclerView.ViewHolder holder, int position) {
        holder.itemView.setLayoutParams(
            new StaggeredGridLayoutManager.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 100));
      }
    });
    layout(view, 300);
    assertEquals(6, manager.getChildCount());
    return manager;
  }

  @Test
  @UiThreadTest
  public void waterfallJumpAfterReattach() {
    RecyclerView view = createRecyclerView();
    StaggeredGridLayoutManager manager = layoutUniformWaterfall(view);
    manager.onDetachedFromWindow(view, view.new Recycler());
    manager.onAttachedToWindow(view);
    manager.scrollToPositionWithOffset(6, 0);
    layout(view, 300);
    checkCell(manager, 6, 0, 0);
  }

  @Test
  @UiThreadTest
  public void waterfallJumpAfterSpanCountChange() {
    RecyclerView view = createRecyclerView();
    StaggeredGridLayoutManager manager = layoutUniformWaterfall(view);
    manager.setSpanCount(3);
    manager.scrollToPositionWithOffset(6, 0);
    layout(view, 300);
    checkCell(manager, 6, 0, 0);
  }
}

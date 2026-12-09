// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.shadow.text;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.when;

import android.graphics.PointF;
import android.text.Layout;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextPaint;
import com.lynx.tasm.behavior.LayoutNodeManager;
import com.lynx.tasm.behavior.shadow.AlignContext;
import com.lynx.tasm.behavior.shadow.AlignParam;
import com.lynx.tasm.behavior.shadow.NativeLayoutNodeRef;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.junit.Test;

public class TextShadowNodeInlineViewTest {
  private static final String TEXT = "a" + TextAttributes.INLINE_BLOCK_PLACEHOLDER + "123456789"
      + TextAttributes.INLINE_BLOCK_PLACEHOLDER + "z";

  private static class InlineView extends NativeLayoutNodeRef {
    private final int start;
    private AlignParam alignment;
    private int alignCount;

    InlineView(int signature, int start) {
      setSignature(signature);
      this.start = start;
    }

    @Override
    public int getSpanStart() {
      return start;
    }

    @Override
    public int getSpanEnd() {
      return start + 1;
    }

    @Override
    public void alignNativeNode(AlignContext context, AlignParam param) {
      alignment = param;
      alignCount++;
    }
  }

  // Reject hidden offsets instead of hanging in the platform's text measurement.
  private static class ClippedLayout extends Layout {
    private final int[] starts;
    private final boolean rtl;
    private final List<Integer> measuredOffsets = new ArrayList<>();

    ClippedLayout(CharSequence text, boolean rtl, int... starts) {
      super(text, new TextPaint(), 100, Alignment.ALIGN_NORMAL, 1, 0);
      this.starts = starts;
      this.rtl = rtl;
    }

    @Override
    public float getPrimaryHorizontal(int offset) {
      assertTrue("Cannot measure an inline view after the visible text",
          offset < starts[starts.length - 1]);
      measuredOffsets.add(offset);
      return offset * 10;
    }

    @Override
    public boolean isRtlCharAt(int offset) {
      return rtl;
    }

    @Override
    public int getLineCount() {
      return starts.length - 1;
    }

    @Override
    public int getLineTop(int line) {
      return line * 20;
    }

    @Override
    public int getLineDescent(int line) {
      return 5;
    }

    @Override
    public int getLineStart(int line) {
      return starts[line];
    }

    @Override
    public int getParagraphDirection(int line) {
      return rtl ? -1 : 1;
    }

    @Override
    public boolean getLineContainsTab(int line) {
      return false;
    }

    @Override
    public Directions getLineDirections(int line) {
      return null;
    }

    @Override
    public int getTopPadding() {
      return 0;
    }

    @Override
    public int getBottomPadding() {
      return 0;
    }

    @Override
    public int getEllipsisStart(int line) {
      return 0;
    }

    @Override
    public int getEllipsisCount(int line) {
      return 0;
    }
  }

  private SpannableStringBuilder textWithView(int start) {
    SpannableStringBuilder text = new SpannableStringBuilder(TEXT);
    NativeLayoutNodeSpan span = new NativeLayoutNodeSpan();
    span.updateLayoutNodeSize(12, 8, 0);
    text.setSpan(span, start, start + 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    return text;
  }

  private TextShadowNode textNode() {
    TextShadowNode node = new TextShadowNode();
    node.setLayoutNodeManager(mock(LayoutNodeManager.class));
    return node;
  }

  private void setField(TextShadowNode node, String name, Object value) throws Exception {
    Field field = TextShadowNode.class.getDeclaredField(name);
    field.setAccessible(true);
    field.set(node, value);
  }

  private TextUpdateBundle bundle(TextShadowNode node, ClippedLayout layout,
      SpannableStringBuilder text, int ellipsisCount) throws Exception {
    TextRenderer renderer = mock(TextRenderer.class);
    when(renderer.getTextLayout()).thenReturn(layout);
    setField(node, "mRenderer", renderer);
    setField(node, "mSpannableString", text);
    setField(node, "mEllipsisCount", ellipsisCount);
    node.getTextAttributes().setHasInlineViewSpan(true);
    return node.createNewUpdateBundle();
  }

  @Test
  public void clippedViewSkipsMeasurementAndKeepsAlignmentCallback() {
    TextShadowNode node = textNode();
    InlineView visible = new InlineView(1, 1);
    InlineView clipped = new InlineView(2, 11);
    node.addChildAt(visible, 0);
    node.addChildAt(clipped, 1);
    SpannableStringBuilder text = textWithView(1);
    ClippedLayout layout = new ClippedLayout(text, false, 0, 2);

    node.alignNativeNode(layout, text, new AlignParam(), null, new PointF(3, 4));

    assertEquals(Collections.singletonList(1), layout.measuredOffsets);
    assertEquals(1, visible.alignCount);
    assertEquals(13, visible.alignment.getLeftOffset(), 0);
    assertEquals(11, visible.alignment.getTopOffset(), 0);
    assertEquals(1, clipped.alignCount);
    assertEquals(0, clipped.alignment.getLeftOffset(), 0);
    assertEquals(0, clipped.alignment.getTopOffset(), 0);
  }

  @Test
  public void viewAtVisibleEndSkipsMeasurement() {
    TextShadowNode node = textNode();
    InlineView clipped = new InlineView(1, 2);
    node.addChildAt(clipped, 0);
    SpannableStringBuilder text =
        new SpannableStringBuilder("ab" + TextAttributes.INLINE_BLOCK_PLACEHOLDER + "rest");
    ClippedLayout layout = new ClippedLayout(text, false, 0, 2);

    node.alignNativeNode(layout, text, new AlignParam(), null, new PointF());

    assertTrue(layout.measuredOffsets.isEmpty());
    assertEquals(1, clipped.alignCount);
  }

  @Test
  public void visibleViewOnSecondRtlLineKeepsItsPosition() {
    TextShadowNode node = textNode();
    InlineView visible = new InlineView(1, 4);
    node.addChildAt(visible, 0);
    SpannableStringBuilder text = textWithView(4);
    ClippedLayout layout = new ClippedLayout(text, true, 0, 3, 7);

    node.alignNativeNode(layout, text, new AlignParam(), null, new PointF(3, 4));

    assertEquals(Collections.singletonList(4), layout.measuredOffsets);
    assertEquals(31, visible.alignment.getLeftOffset(), 0);
    assertEquals(31, visible.alignment.getTopOffset(), 0);
  }

  @Test
  public void nestedClippedViewStillReceivesAlignmentCallback() {
    TextShadowNode node = textNode();
    InlineTextShadowNode inlineText = new InlineTextShadowNode();
    inlineText.setLayoutNodeManager(mock(LayoutNodeManager.class));
    InlineView clipped = new InlineView(1, 11);
    inlineText.addChildAt(clipped, 0);
    node.addChildAt(inlineText, 0);
    SpannableStringBuilder text = new SpannableStringBuilder(TEXT);
    ClippedLayout layout = new ClippedLayout(text, false, 0, 2);

    node.alignNativeNode(layout, text, new AlignParam(), null, new PointF());

    assertTrue(layout.measuredOffsets.isEmpty());
    assertEquals(1, clipped.alignCount);
  }

  @Test
  public void updateBundleHidesClippedViews() throws Exception {
    TextShadowNode node = textNode();
    node.addChildAt(new InlineView(1, 1), 0);
    node.addChildAt(new InlineView(2, 11), 1);
    SpannableStringBuilder text = textWithView(1);

    TextUpdateBundle result = bundle(node, new ClippedLayout(text, false, 0, 2), text, 0);

    assertFalse(result.getViewTruncatedSet().contains(1));
    assertTrue(result.getViewTruncatedSet().contains(2));
  }

  @Test
  public void updateBundlePreservesExistingEllipsisBoundary() throws Exception {
    TextShadowNode node = textNode();
    node.addChildAt(new InlineView(1, 1), 0);
    node.addChildAt(new InlineView(2, 11), 1);
    SpannableStringBuilder text = textWithView(1);

    TextUpdateBundle result =
        bundle(node, new ClippedLayout(text, false, 0, text.length()), text, 5);

    assertFalse(result.getViewTruncatedSet().contains(1));
    assertTrue(result.getViewTruncatedSet().contains(2));
  }

  @Test
  public void clippedViewBecomesVisibleAfterLayoutExpands() throws Exception {
    TextShadowNode node = textNode();
    InlineView view = new InlineView(1, 11);
    node.addChildAt(view, 0);
    SpannableStringBuilder text = textWithView(11);
    ClippedLayout clipped = new ClippedLayout(text, false, 0, 2);
    ClippedLayout expanded = new ClippedLayout(text, false, 0, text.length());

    node.alignNativeNode(clipped, text, new AlignParam(), null, new PointF());
    assertTrue(bundle(node, clipped, text, 0).getViewTruncatedSet().contains(1));

    node.alignNativeNode(expanded, text, new AlignParam(), null, new PointF());

    assertEquals(2, view.alignCount);
    assertEquals(Collections.singletonList(11), expanded.measuredOffsets);
    assertEquals(110, view.alignment.getLeftOffset(), 0);
    assertFalse(bundle(node, expanded, text, 0).getViewTruncatedSet().contains(1));
  }
}

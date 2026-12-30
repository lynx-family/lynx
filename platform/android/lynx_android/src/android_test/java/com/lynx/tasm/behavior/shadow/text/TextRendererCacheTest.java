// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.shadow.text;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.mockito.Mockito.mock;
import static org.mockito.Mockito.when;

import android.text.Layout;
import android.text.NoCopySpan;
import android.text.Selection;
import android.text.Spannable;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.util.LruCache;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.shadow.MeasureMode;
import java.lang.reflect.Field;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

public class TextRendererCacheTest {
  private final TextRendererCache cache = TextRendererCache.cache();
  private final TextAttributes attributes = new TextAttributes();
  private LynxContext context;

  @Before
  public void setUp() {
    cache.clearCache();
    context = mock(LynxContext.class);
    when(context.isTextLayoutCacheEnabled()).thenReturn(true);
    attributes.mFontSize = 20;
  }

  @After
  public void tearDown() {
    cache.clearCache();
  }

  private TextRenderer render(SpannableStringBuilder text, TextAttributes style, int width) {
    return cache.getRenderer(context,
        new TextRendererKey(text, style, MeasureMode.EXACTLY, MeasureMode.UNDEFINED, width, 0, 0,
            false, true, false));
  }

  @Test
  public void distinctTextWithTheSameHashDoesNotShareARenderer() {
    SpannableStringBuilder first = new SpannableStringBuilder("Aa");
    SpannableStringBuilder other = new SpannableStringBuilder("BB");
    TextRenderer a = render(first, attributes, 240);
    TextRenderer b = render(other, attributes, 240);
    assertEquals(a.mKey.hashCode(), b.mKey.hashCode());
    assertNotSame(a, b);
    assertSame(a, render(new SpannableStringBuilder("Aa"), attributes, 240));
  }

  @Test
  public void selectionAndSourceEditsPreserveCacheHits() {
    SpannableStringBuilder input = new SpannableStringBuilder("first");
    TextRenderer first = render(input, attributes, 240);
    Spannable displayed = (Spannable) first.getTextLayout().getText();
    Selection.setSelection(displayed, 0, 2);
    assertEquals(-1, Selection.getSelectionStart(input));
    assertSame(first, render(input, attributes, 240));
    Selection.removeSelection(displayed);
    input.append(" changed");
    assertSame(first, render(new SpannableStringBuilder("first"), attributes, 240));
    assertNotSame(first, render(input, attributes, 240));
  }

  @Test
  public void spansInsertedInReverseOrderStillHit() {
    SpannableStringBuilder text = new SpannableStringBuilder("two sizes");
    text.setSpan(new AbsoluteSizeSpan(24), 4, text.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    text.setSpan(new AbsoluteSizeSpan(18), 0, 3, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    TextRenderer first = render(text, attributes, 240);
    assertSame(first, render(text, attributes, 240));
  }

  private static final class MutableSpan {
    int value;

    @Override
    public int hashCode() {
      return value;
    }
  }

  @Test
  public void evictsOldestAndClearsActualEntriesAfterSourceEdit() throws Exception {
    SpannableStringBuilder input = new SpannableStringBuilder("eldest");
    MutableSpan span = new MutableSpan();
    input.setSpan(span, 0, input.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    TextRenderer first = render(input, attributes, 240);
    input.append(" changed");
    ++span.value;
    Field cacheField = TextRendererCache.class.getDeclaredField("mCache");
    cacheField.setAccessible(true);
    LruCache<?, ?> lru = (LruCache<?, ?>) cacheField.get(cache);
    for (int i = 0; i < lru.maxSize(); ++i) {
      render(new SpannableStringBuilder("entry " + i), attributes, 240);
    }
    // size() is LruCache's accounting; snapshot() enumerates the actual, distinct entries.
    assertEquals(500, lru.snapshot().size());
    assertFalse(lru.snapshot().containsValue(first));
    render(input, attributes, 240);
    ++span.value;
    cache.onLowMemory();
    assertTrue(lru.snapshot().isEmpty());
    render(input, attributes, 240);
    ++span.value;
    cache.clearCache();
    assertTrue(lru.snapshot().isEmpty());
  }

  @Test
  public void legacyTailColorRelayoutKeepsTheInputKey() {
    attributes.mFontSize = 20;
    attributes.mMaxLineCount = 1;
    attributes.mTextOverflow = StyleConstants.TEXTOVERFLOW_ELLIPSIS;
    SpannableStringBuilder text = new SpannableStringBuilder("a long colored inline text");
    ForegroundColorSpan base = new ForegroundColorSpan(0xff0000ff);
    ForegroundColorSpan tail = new ForegroundColorSpan(0xffff0000);
    text.setSpan(base, 0, 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    text.setSpan(tail, 1, text.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    TextRendererKey key = new TextRendererKey(
        text, attributes, MeasureMode.EXACTLY, MeasureMode.UNDEFINED, 70, 0, 0, true, false, false);
    TextRenderer first = cache.getRenderer(context, key);
    Layout layout = first.getTextLayout();
    int ellipsis = layout.getEllipsisStart(0);
    assertTrue(layout.getEllipsisCount(0) > 0);
    Spanned displayed = (Spanned) layout.getText();
    ForegroundColorSpan[] colors =
        displayed.getSpans(ellipsis, ellipsis + 1, ForegroundColorSpan.class);
    assertEquals(1, colors.length);
    assertEquals(base.getForegroundColor(), colors[0].getForegroundColor());
    assertEquals(text.length(), text.getSpanEnd(tail));
    assertSame(first, cache.getRenderer(context, key));
  }

  @Test
  public void uncachedAutoSizeEditsOnlyTheLayoutText() {
    when(context.isTextLayoutCacheEnabled()).thenReturn(false);
    attributes.mMaxLineCount = 1;
    attributes.mTextOverflow = StyleConstants.TEXTOVERFLOW_ELLIPSIS;
    attributes.setAutoFontSize(true, 12, 20, 4);
    SpannableStringBuilder input = new SpannableStringBuilder("long text for auto size");
    AbsoluteSizeSpan size = new AbsoluteSizeSpan(20);
    input.setSpan(size, 0, input.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    Layout layout = render(input, attributes, 30).getTextLayout();
    assertEquals(12f, layout.getPaint().getTextSize(), 0f);
    assertEquals(1, layout.getLineCount());
    assertTrue(layout.getEllipsisCount(0) > 0);
    assertEquals(-1, ((Spanned) layout.getText()).getSpanStart(size));
    assertEquals(0, input.getSpanStart(size));
  }

  private static final class NonCopyingSizeSpan extends AbsoluteSizeSpan implements NoCopySpan {
    NonCopyingSizeSpan(int size) {
      super(size);
    }
  }

  @Test
  public void preservesNoCopySpanWhenRendering() {
    SpannableStringBuilder input = new SpannableStringBuilder("non-copying span");
    AbsoluteSizeSpan size = new NonCopyingSizeSpan(24);
    input.setSpan(size, 0, input.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    TextRenderer first = render(input, attributes, 240);
    assertEquals(0, ((Spanned) first.getTextLayout().getText()).getSpanStart(size));
    assertNotSame(first, render(input, attributes, 240));
  }
}

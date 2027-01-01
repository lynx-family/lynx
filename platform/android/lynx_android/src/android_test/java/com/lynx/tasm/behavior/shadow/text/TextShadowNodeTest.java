// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.shadow.text;

import static org.mockito.Mockito.mock;

import android.graphics.Color;
import android.graphics.Typeface;
import android.text.Layout;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import com.lynx.react.bridge.DynamicFromMap;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.behavior.LayoutNodeManager;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.shadow.LayoutNode;
import com.lynx.tasm.behavior.shadow.MeasureMode;
import com.lynx.tasm.behavior.shadow.MeasureUtils;
import com.lynx.tasm.behavior.ui.text.AbsInlineImageSpan;
import com.lynx.tasm.behavior.utils.PropsUpdater;
import com.lynx.tasm.behavior.utils.UnicodeFontUtils;
import com.lynx.testing.base.TestingUtils;
import java.util.ArrayList;
import java.util.List;
import org.junit.After;
import org.junit.Assert;
import org.junit.Before;
import org.junit.Test;

public class TextShadowNodeTest {
  private TextShadowNode textShadowNode = null;

  @Before
  public void setUp() {
    textShadowNode = new TextShadowNode();
    LayoutNodeManager layoutNodeManager = mock(LayoutNodeManager.class);
    textShadowNode.setLayoutNodeManager(layoutNodeManager);
    textShadowNode.setContext(TestingUtils.getLynxContext());
  }

  @After
  public void tearDown() {
    textShadowNode = null;
  }

  private void setWhiteSpace(BaseTextShadowNode node, Integer whiteSpace) {
    JavaOnlyMap props = new JavaOnlyMap();
    props.put("white-space", whiteSpace);
    PropsUpdater.updateProps(node, new StylesDiffMap(props));
  }

  private RawTextShadowNode rawText(String text) {
    RawTextShadowNode node = new RawTextShadowNode();
    JavaOnlyMap map = new JavaOnlyMap();
    map.put("text", text);
    node.setText(new DynamicFromMap(map, "text"));
    return node;
  }

  private CharSequence layoutText() {
    textShadowNode.onLayoutBefore();
    textShadowNode.measure(mock(LayoutNode.class), 1000.f, MeasureMode.EXACTLY,
        MeasureUtils.UNDEFINED, MeasureMode.UNDEFINED);
    return textShadowNode.getTextRenderer().getTextLayout().getText();
  }

  @Test
  public void testRepeatedMeasureKeepsWideLayoutAfterAutoSize() {
    TextAttributes style = textShadowNode.getTextAttributes();
    style.mFontSize = 24;
    style.mMaxLineCount = 1;
    style.mTextOverflow = StyleConstants.TEXTOVERFLOW_ELLIPSIS;
    style.setAutoFontSize(true, 12, 24, 4);
    InlineTextShadowNode inline = new InlineTextShadowNode();
    inline.setContext(textShadowNode.getContext());
    inline.getTextAttributes().mFontSize = 24;
    inline.addChildAt(rawText("some inline text to shrink"), 0);
    textShadowNode.addChildAt(inline, 0);
    textShadowNode.onLayoutBefore();

    LayoutNode node = mock(LayoutNode.class);
    textShadowNode.measure(node, 1000, MeasureMode.EXACTLY, 0, MeasureMode.UNDEFINED);
    TextRenderer wide = textShadowNode.getTextRenderer();
    Spanned original = (Spanned) wide.getTextLayout().getText();
    Assert.assertEquals(1, original.getSpans(0, original.length(), AbsoluteSizeSpan.class).length);
    textShadowNode.measure(node, 35, MeasureMode.EXACTLY, 0, MeasureMode.UNDEFINED);
    Layout narrow = textShadowNode.getTextRenderer().getTextLayout();
    Assert.assertEquals(12f, narrow.getPaint().getTextSize(), 0f);
    Assert.assertEquals(1, narrow.getLineCount());
    Assert.assertTrue(narrow.getEllipsisCount(0) > 0);
    Assert.assertEquals(1, original.getSpans(0, original.length(), AbsoluteSizeSpan.class).length);
    textShadowNode.measure(node, 1000, MeasureMode.EXACTLY, 0, MeasureMode.UNDEFINED);
    Assert.assertSame(wide, textShadowNode.getTextRenderer());
    Assert.assertEquals(0, wide.getTextLayout().getEllipsisCount(0));
  }

  @Test
  public void testSpaceCollapseDefaultsToDisabled() {
    String original = "one  \t\r\ntwo";
    textShadowNode.addChildAt(rawText(original), 0);
    Assert.assertEquals(original, layoutText().toString());
  }

  @Test
  public void testSpaceCollapseInSimpleTextAndAfterUpdate() {
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    RawTextShadowNode raw = rawText("  one\t \r\n two\f  😀 &nbsp;&nbsp;\u2003\u2003  ");
    textShadowNode.addChildAt(raw, 0);
    Assert.assertEquals(" one two 😀 \u00a0\u00a0\u2003\u2003 ", layoutText().toString());

    JavaOnlyMap update = new JavaOnlyMap();
    update.put("text", "new   text");
    raw.setText(new DynamicFromMap(update, "text"));
    Assert.assertEquals("new text", layoutText().toString());
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_NORMAL);
    Assert.assertEquals("new   text", layoutText().toString());
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    setWhiteSpace(textShadowNode, null);
    Assert.assertEquals("new   text", layoutText().toString());
  }

  @Test
  public void testSpaceCollapseIsScopedToTextNode() {
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    TextShadowNode sibling = new TextShadowNode();
    sibling.setContext(textShadowNode.getContext());
    sibling.addChildAt(rawText("one  two"), 0);
    SpannableStringBuilder text = new SpannableStringBuilder();
    sibling.generateStyleSpan(text, new ArrayList<>());
    Assert.assertEquals("one  two", text.toString());
  }

  @Test
  public void testOnlyParagraphControlsSpaceCollapse() {
    LynxContext context = textShadowNode.getContext();
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    textShadowNode.addChildAt(rawText("one "), 0);
    InlineTextShadowNode inline = new InlineTextShadowNode();
    inline.setContext(context);
    inline.addChildAt(rawText("  raw"), 0);
    textShadowNode.addChildAt(inline, 1);
    textShadowNode.addChildAt(rawText(" \t two"), 2);

    setWhiteSpace(inline, StyleConstants.WHITESPACE_NORMAL);
    Assert.assertEquals("one raw two", layoutText().toString());
    setWhiteSpace(inline, StyleConstants.WHITESPACE_NOWRAP);
    Assert.assertEquals("one raw two", layoutText().toString());
    setWhiteSpace(inline, null);
    Assert.assertEquals("one raw two", layoutText().toString());
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_NORMAL);
    Assert.assertEquals("one   raw \t two", layoutText().toString());
    setWhiteSpace(inline, StyleConstants.WHITESPACE_COLLAPSE);
    Assert.assertEquals("one   raw \t two", layoutText().toString());
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    Assert.assertEquals("one raw two", layoutText().toString());
    setWhiteSpace(textShadowNode, null);
    Assert.assertEquals("one   raw \t two", layoutText().toString());
  }

  @Test
  public void testSpaceCollapseAcrossNestedInlineTextPreservesSpans() {
    LynxContext context = textShadowNode.getContext();
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    textShadowNode.addChildAt(rawText("one \t"), 0);
    InlineTextShadowNode whitespace = new InlineTextShadowNode();
    whitespace.setContext(context);
    whitespace.addChildAt(rawText("\r\n  "), 0);
    textShadowNode.addChildAt(whitespace, 1);

    InlineTextShadowNode inline = new InlineTextShadowNode();
    inline.setContext(context);
    inline.getTextAttributes().mFontColor = Color.RED;
    inline.addChildAt(rawText(" \t two"), 0);
    textShadowNode.addChildAt(inline, 2);
    Spanned text = (Spanned) layoutText();
    Assert.assertEquals("one two", text.toString());
    boolean hasInlineColor = false;
    for (ForegroundColorSpan span : text.getSpans(0, text.length(), ForegroundColorSpan.class)) {
      if (span.getForegroundColor() == Color.RED) {
        hasInlineColor = true;
        Assert.assertEquals(4, text.getSpanStart(span));
        Assert.assertEquals(7, text.getSpanEnd(span));
      }
    }
    Assert.assertTrue(hasInlineColor);
  }

  @Test
  public void testSpaceCollapseDecodesEntitiesOnceAndPreservesWordBreak() {
    Assert.assertEquals("a b\u00a0\u00a0&ensp;",
        UnicodeFontUtils.decodeWithSpaceCollapse(
            "a&#32; &#9;\nb&nbsp;&nbsp;&amp;ensp;", UnicodeFontUtils.DECODE_DEFAULT, false));
    Assert.assertEquals("b",
        UnicodeFontUtils.decodeWithSpaceCollapse(" \t\nb", UnicodeFontUtils.DECODE_DEFAULT, true));
    Assert.assertEquals("a b",
        UnicodeFontUtils
            .decodeWithSpaceCollapse(
                "a  \t\nb", UnicodeFontUtils.DECODE_INSERT_ZERO_WIDTH_CHAR, false)
            .replace("\u200b", ""));
    Assert.assertEquals("a b",
        UnicodeFontUtils.decodeCSSContentWithSpaceCollapse(
            "a\\0020 \\0009 b", UnicodeFontUtils.DECODE_DEFAULT, false));
  }

  @Test
  public void testSpaceCollapsePreservesInlineImageOffsetsAndSeparateTruncation() {
    LynxContext context = textShadowNode.getContext();
    setWhiteSpace(textShadowNode, StyleConstants.WHITESPACE_COLLAPSE);
    textShadowNode.addChildAt(rawText("one  "), 0);
    AbsInlineImageSpan imageSpan = mock(AbsInlineImageSpan.class);
    AbsInlineImageShadowNode image = new AbsInlineImageShadowNode() {
      @Override
      public void setSource(String source) {}

      @Override
      public void setMode(String mode) {}

      @Override
      public AbsInlineImageSpan generateInlineImageSpan() {
        return imageSpan;
      }
    };
    image.setContext(context);
    textShadowNode.addChildAt(image, 1);
    textShadowNode.addChildAt(rawText(" \t two  "), 2);
    InlineTruncationShadowNode truncation = new InlineTruncationShadowNode();
    truncation.setContext(context);
    truncation.addChildAt(rawText(" \t more"), 0);
    textShadowNode.addChildAt(truncation, 3);

    SpannableStringBuilder text = new SpannableStringBuilder();
    List<BaseTextShadowNode.SetSpanOperation> ops = new ArrayList<>();
    textShadowNode.generateStyleSpan(text, ops);
    Assert.assertEquals(
        "one " + TextAttributes.INLINE_IMAGE_PLACEHOLDER + " two ", text.toString());
    boolean hasImageSpan = false;
    for (BaseTextShadowNode.SetSpanOperation op : ops) {
      if (op.what == imageSpan) {
        hasImageSpan = true;
        Assert.assertEquals(4, op.start);
        Assert.assertEquals(5, op.end);
      }
    }
    Assert.assertTrue(hasImageSpan);
    SpannableStringBuilder tail = new SpannableStringBuilder();
    truncation.generateStyleSpan(tail, new ArrayList<>());
    Assert.assertEquals(" more", tail.toString());
  }

  @Test
  public void testMeasure() {
    RawTextShadowNode rawTextShadowNode = new RawTextShadowNode();
    JavaOnlyMap map = new JavaOnlyMap();
    map.put("text", "This is a test text.This is a test text.This is a test text.");
    rawTextShadowNode.setText(new DynamicFromMap(map, "text"));
    textShadowNode.addChildAt(rawTextShadowNode, 0);

    RawTextShadowNode rawTextShadowNodeInTruncation = new RawTextShadowNode();
    JavaOnlyMap mapInTruncation = new JavaOnlyMap();
    mapInTruncation.put("text", "truncation");
    rawTextShadowNodeInTruncation.setText(new DynamicFromMap(mapInTruncation, "text"));
    InlineTruncationShadowNode inlineTruncationShadowNode = new InlineTruncationShadowNode();
    inlineTruncationShadowNode.setContext(TestingUtils.getLynxContext());
    inlineTruncationShadowNode.addChildAt(rawTextShadowNodeInTruncation, 0);
    textShadowNode.addChildAt(inlineTruncationShadowNode, 1);

    textShadowNode.setTextMaxLine("1");
    textShadowNode.onLayoutBefore();
    LayoutNode layoutNode = mock(LayoutNode.class);

    textShadowNode.measure(
        layoutNode, 300.f, MeasureMode.EXACTLY, MeasureUtils.UNDEFINED, MeasureMode.UNDEFINED);
    Layout layout = textShadowNode.getTextRenderer().getTextLayout();
    Assert.assertTrue("Text layout string should be end with 'truncation'",
        layout.getLineCount() == 1 && String.valueOf(layout.getText()).endsWith("truncation"));

    textShadowNode.measure(
        layoutNode, 300.f, MeasureMode.EXACTLY, MeasureUtils.UNDEFINED, MeasureMode.UNDEFINED);
    Assert.assertEquals("Layout result of truncated text should not be same",
        textShadowNode.getTextRenderer().getTextLayout(), layout);

    textShadowNode.setTextMaxLine("2");
    textShadowNode.onLayoutBefore();
    textShadowNode.measure(
        layoutNode, 300.f, MeasureMode.EXACTLY, MeasureUtils.UNDEFINED, MeasureMode.UNDEFINED);
    Assert.assertTrue("Text layout string should be end width 'truncation'",
        textShadowNode.getTextRenderer().getTextLayout().getLineCount() == 2
            && String.valueOf(textShadowNode.getTextRenderer().getTextLayout().getText())
                   .endsWith("truncation"));
  }

  @Test
  public void testUpdateFontWeight() {
    textShadowNode.setFontStyle(StyleConstants.FONTSTYLE_ITALIC);
    Assert.assertEquals(Typeface.ITALIC, textShadowNode.getTextAttributes().getFontStyle());

    textShadowNode.setFontWeight(StyleConstants.FONTWEIGHT_700);
    Assert.assertEquals(Typeface.ITALIC, textShadowNode.getTextAttributes().getFontStyle());
    Assert.assertEquals(
        StyleConstants.FONTWEIGHT_700, textShadowNode.getTextAttributes().getFontWeight());
    Assert.assertEquals(
        Typeface.BOLD_ITALIC, textShadowNode.getTextAttributes().getTypefaceStyle());
  }

  @Test
  public void testFontVariationSettingsHasNoTrailingComma() {
    textShadowNode.setFontVariationSettings(JavaOnlyArray.of("wdth", 700));

    Assert.assertEquals(
        "'wdth' 700.0", textShadowNode.getTextAttributes().getFontVariationSettings());
  }

  @Test
  public void testIntegralFontWeightVariationHasNoDecimalSuffix() {
    textShadowNode.setFontVariationSettings(JavaOnlyArray.of("wght", 400));

    Assert.assertEquals(
        "'wght' 400", textShadowNode.getTextAttributes().getFontVariationSettings());
  }

  @Test
  public void testFontVariationSettingsWithOpticalSizingUsesCommaSeparator() {
    textShadowNode.setFontVariationSettings(JavaOnlyArray.of("wdth", 700));
    textShadowNode.getTextAttributes().setFontSize(14.0f);
    textShadowNode.setFontFeatureSettings(StyleConstants.FONTOPTICALSIZING_AUTO);

    Assert.assertEquals(
        "'wdth' 700.0,'opsz' 14.0", textShadowNode.getTextAttributes().getFontVariationSettings());
  }

  @Test
  public void testFontFeatureSettingsHasNoTrailingComma() {
    textShadowNode.setFontFeatureSettings(JavaOnlyArray.of("hlig", 1, "kern", 0));

    Assert.assertEquals(
        "'hlig' 1,'kern' 0", textShadowNode.getTextAttributes().getFontFeatureSettings());
  }

  @Test
  public void testHandleHeightOverflowByLineCount() {
    RawTextShadowNode rawTextShadowNode = new RawTextShadowNode();
    JavaOnlyMap map = new JavaOnlyMap();
    map.put("text", "This is a test text.This is a test text.This is a test text.");
    rawTextShadowNode.setText(new DynamicFromMap(map, "text"));
    textShadowNode.addChildAt(rawTextShadowNode, 0);

    textShadowNode.setLineHeight(30.1f);
    textShadowNode.setTextMaxLine("2");
    textShadowNode.setTextOverflow(StyleConstants.TEXTOVERFLOW_ELLIPSIS);
    textShadowNode.onLayoutBefore();
    LayoutNode layoutNode = mock(LayoutNode.class);
    textShadowNode.measure(layoutNode, 300.f, MeasureMode.EXACTLY, 60.2f, MeasureMode.EXACTLY);
    Layout layout = textShadowNode.getTextRenderer().getTextLayout();
    Assert.assertEquals(layout.getLineCount(), 2);
  }

  @Test
  public void testTailColorConvertUsesParagraphColorWithoutParagraphColorSpan() {
    SpannableStringBuilder span =
        new SpannableStringBuilder("prefix text red inline text red inline text red inline text");
    int inlineStart = "prefix text ".length();
    span.setSpan(new ForegroundColorSpan(Color.RED), inlineStart, span.length(),
        Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);

    TextAttributes attributes = new TextAttributes();
    attributes.mFontColor = Color.BLUE;
    attributes.mFontSize = 20;
    attributes.mMaxLineCount = 1;
    attributes.mTextOverflow = StyleConstants.TEXTOVERFLOW_ELLIPSIS;

    TextRenderer renderer = new TextRenderer(TestingUtils.getLynxContext(),
        new TextRendererKey(span, attributes, MeasureMode.EXACTLY, MeasureMode.UNDEFINED, 120, 0, 0,
            true, true, true));

    Assert.assertTrue("test text should be truncated", renderer.getEllipsisCount() > 0);
    Spanned renderedText = (Spanned) renderer.getTextLayout().getText();
    boolean hasBlueTailSpan = false;
    for (ForegroundColorSpan colorSpan :
        renderedText.getSpans(0, renderedText.length(), ForegroundColorSpan.class)) {
      if (colorSpan.getForegroundColor() == Color.BLUE
          && renderedText.getSpanStart(colorSpan) > 0) {
        hasBlueTailSpan = true;
        break;
      }
    }

    Assert.assertTrue("truncation tail should use the paragraph color", hasBlueTailSpan);
  }
}

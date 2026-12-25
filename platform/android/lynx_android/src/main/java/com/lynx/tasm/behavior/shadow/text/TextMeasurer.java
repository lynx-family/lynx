// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.shadow.text;

import static com.lynx.tasm.behavior.AutoGenStyleConstants.FONTSTYLE_ITALIC;
import static com.lynx.tasm.behavior.AutoGenStyleConstants.FONTSTYLE_OBLIQUE;
import static com.lynx.tasm.behavior.AutoGenStyleConstants.WHITESPACE_NOWRAP;
import static com.lynx.tasm.behavior.StyleConstants.TEXTALIGN_CENTER;
import static com.lynx.tasm.behavior.StyleConstants.TEXTALIGN_RIGHT;
import static com.lynx.tasm.behavior.StyleConstants.TEXT_DECORATION_LINETHROUGH;
import static com.lynx.tasm.behavior.StyleConstants.TEXT_DECORATION_UNDERLINE;
import static java.util.Arrays.asList;

import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.text.BoringLayout;
import android.text.Layout;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.AlignmentSpan;
import android.text.style.MetricAffectingSpan;
import android.text.style.StyleSpan;
import android.util.Log;
import android.util.SparseArray;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.react.bridge.mapbuffer.CompactArrayBuffer;
import com.lynx.react.bridge.mapbuffer.ReadableCompactArrayBuffer;
import com.lynx.tasm.LynxError;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.event.EventTarget;
import com.lynx.tasm.behavior.shadow.MeasureMode;
import com.lynx.tasm.behavior.shadow.MeasureUtils;
import com.lynx.tasm.behavior.shadow.ShadowStyle;
import com.lynx.tasm.behavior.ui.ShadowData;
import com.lynx.tasm.behavior.ui.background.BackgroundLinearGradientLayer;
import com.lynx.tasm.behavior.ui.background.BackgroundRadialGradientLayer;
import com.lynx.tasm.behavior.ui.image.InlineImageSpan;
import com.lynx.tasm.behavior.ui.image.LynxImageManager;
import com.lynx.tasm.behavior.ui.text.AbsInlineImageSpan;
import com.lynx.tasm.behavior.ui.utils.LynxBackground;
import com.lynx.tasm.event.EventsListener;
import com.lynx.tasm.fontface.FontFaceManager;
import com.lynx.tasm.utils.DeviceUtils;
import com.lynx.tasm.utils.FontFaceParser;
import com.lynx.tasm.utils.PixelUtils;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Set;

public class TextMeasurer {
  private final static int kPropInlineStart = 0; // value:inline str begin pos
  private final static int kPropInlineEnd = 1; // value: inline str end pos
  private final static int kPropTextString = 2; // text

  // styles
  private final static int kTextPropFontSize = 3;
  private final static int kTextPropColor = 4;
  private final static int kTextPropWhiteSpace = 5;
  private final static int kTextPropTextOverflow = 6;
  private final static int kTextPropFontWeight = 7;
  private final static int kTextPropFontStyle = 8;
  private final static int kTextPropFontFamily = 9;
  private final static int kTextPropFontVariationSettings = 25;
  private final static int kTextPropFontFeatureSettings = 29;
  private final static int kTextPropTextStroke = 30;
  private final static int kTextPropLineHeight = 10;
  private final static int kTextPropLetterSpacing = 11;
  private final static int kTextPropLineSpacing = 12;
  private final static int kTextPropTextShadow = 13;
  private final static int kTextPropTextDecoration = 14;
  private final static int kTextPropTextAlign = 15;
  private final static int kTextPropVerticalAlign = 16;
  private final static int kTextPropAutoFontSize = 17;
  private final static int kTextPropAutoFontSizePresetSizes = 18;
  private final static int kTextPropAutoFontSizeLineRanges = 19;

  // attributes
  private final static int kTextPropTextMaxLine = 99;
  private final static int kTextPropBackGroundColor = 100;
  private final static int kPropImageSrc = 101; // image
  private final static int kPropInlineViewSign = 102;
  private final static int kPropRectSize = 103;
  private final static int kPropMargin = 104;

  private final static int kPropBorderRadius = 105;

  private final static int kPropColorLinearGradient = 106;
  private final static int kPropColorRadialGradient = 107;
  private final static int kPropColorConicGradient = 108;
  private final static int kPropImageLoopCount = 110;
  private final static int kPropImageMode = 111;
  private final static int kPropInlineEventTarget = 112;
  private final static int kPropInlineTruncation = 113; // UTF-16 body length
  private final static int kPropInlineEndWithFont = 114;

  private final static int kTextPropEnd = 0xFF;

  private LynxContext mContext;
  private SparseArray<Object> mExtraDatas;
  private SparseArray<Object> mAttributedTextBundles;
  private final SparseArray<TypefaceListener> mTypefaceListeners = new SparseArray<>();
  private long mNativePtr;
  public TextMeasurer(LynxContext context) {
    mContext = context;
    mExtraDatas = new SparseArray<>();
    mAttributedTextBundles = new SparseArray<>();
    mNativePtr = 0;
  }

  public void dispatchLayoutBefore(int sign, ReadableCompactArrayBuffer valueArray) {
    boolean mHasImageSpan = false;
    boolean hasFontVariations = false;
    boolean needDrawStroke = false;
    boolean hasStrokeOverride = false;
    List<BaseTextShadowNode.SetSpanOperation> ops = new ArrayList<>();
    SpannableStringBuilder spannableString = new SpannableStringBuilder();

    Iterator<CompactArrayBuffer.Entry> iterator = valueArray.iterator();
    String text;
    ShadowStyle shadowStyle = null;

    /**
     *  [inline-range-start,...k,v,k,v...,inline-range-end,
     * inline-range-start,..k,v,k,v..inline-range-end, 'para-start'...,k,v,...,textString]
     */
    boolean isParagraph = true;
    int start = 0, end = 0;
    int inlineViewSign = -1;
    int inlineEventTargetSign = -1;
    int truncationStart = -1;
    HashMap<Integer, NativeLayoutNodeSpan> inlineViewMap = new HashMap<>();

    int[] margins = null;

    InlineImageProps inlineImageProps = null;
    boolean isSetVerticalAlign = false;
    ArrayList<AbsBaselineShiftCalculatorSpan> baselineShiftCalculatorSpans = new ArrayList<>();
    float maxFontSize = Math.round(PixelUtils.dipToPx(14, mContext.getScreenMetrics().density));

    TextAttributes textAttributes = null;
    while (iterator.hasNext()) {
      int operation = iterator.next().getInt();
      switch (operation) {
        case kPropInlineTruncation:
          truncationStart = iterator.next().getInt();
          break;
        case kPropInlineStart: // only inline node has the kPropRangeStart&kPropRangeEnd!
          start = iterator.next().getInt();
          isParagraph = false;
          shadowStyle = null;
          hasStrokeOverride = false;
          break;
        case kPropInlineEndWithFont:
        case kPropInlineEnd:
          end = iterator.next().getInt();
          if (inlineViewSign != -1) {
            buildNativeNodeSpan(start, end, ops, shadowStyle, baselineShiftCalculatorSpans,
                inlineViewMap, inlineViewSign);
          } else if (inlineImageProps != null) {
            // inline image
            buildImageStyledSpan(start, end, ops, inlineImageProps, textAttributes, shadowStyle,
                baselineShiftCalculatorSpans);
          } else {
            buildStyledSpanIfNeeded(start, end, ops, textAttributes, getTypefaceListener(sign),
                operation, hasStrokeOverride);
          }
          if (inlineEventTargetSign >= 0) {
            Map<String, EventsListener> events = new HashMap<>();
            events.put("tap", null);
            ops.add(new BaseTextShadowNode.SetSpanOperation(start, end,
                new EventTargetSpan(inlineEventTargetSign, events,
                    EventTarget.EnableStatus.Undefined, true, EventTarget.EnableStatus.Undefined,
                    EventTarget.PointerEventsValue.Unset, new JavaOnlyMap())));
          }

          // reset current span for inline node
          textAttributes = null;
          start = 0;
          isParagraph = true;
          inlineImageProps = null;
          inlineViewSign = -1;
          inlineEventTargetSign = -1;
          break;
        case kPropTextString:
          text = iterator.next().getString();
          textAttributes =
              ensureTextAttributes(textAttributes); // by default, we need a para textAttributes...

          String decodedText = text;
          spannableString.append(decodedText);

          buildStyledSpanIfNeeded(0, decodedText.length(), ops, textAttributes,
              getTypefaceListener(sign), operation, needDrawStroke);
          break;
        case kTextPropFontSize:
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setFontSize((float) iterator.next().getDouble());
          maxFontSize = Math.max(maxFontSize, textAttributes.mFontSize);
          break;
        case kTextPropFontVariationSettings: {
          hasFontVariations = true;
          int axisCount = iterator.next().getInt();
          JavaOnlyArray axes = new JavaOnlyArray();
          for (int i = 0; i < axisCount; ++i) {
            axes.pushString(iterator.next().getString());
            axes.pushDouble(iterator.next().getDouble());
          }
          textAttributes = ensureTextAttributes(textAttributes);
          String settings = TextHelper.fontVariationSettingsToString(axes);
          // Empty means an explicit reset; null means no inline override.
          textAttributes.setFontVariationSettings(settings == null ? "" : settings);
          break;
        }
        case kTextPropFontFeatureSettings: {
          int featureCount = iterator.next().getInt();
          StringBuilder settings = new StringBuilder();
          for (int i = 0; i < featureCount; ++i) {
            if (i > 0) {
              settings.append(",");
            }
            settings.append("'").append(iterator.next().getString()).append("' ");
            settings.append(iterator.next().getInt());
          }
          textAttributes = ensureTextAttributes(textAttributes);
          // Empty means an explicit reset; null means no inline override.
          textAttributes.setFontFeatureSettings(settings.toString());
          break;
        }
        case kTextPropFontFamily:
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setFontFamily(iterator.next().getString());
          break;
        case kTextPropColor:
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setFontColor(iterator.next().getInt());

          break;
        case kPropColorLinearGradient: {
          textAttributes = ensureTextAttributes(textAttributes);
          JavaOnlyArray array = new JavaOnlyArray();
          // [angle_float, colors_int_array, positions_float_array,side_or_corner_int]
          array.pushDouble(iterator.next().getDouble()); // angle
          int colorsCount = iterator.next().getInt(); // colors
          JavaOnlyArray colorsArray = new JavaOnlyArray();
          if (colorsCount > 0) {
            for (int i = 0; i < colorsCount; i++) {
              colorsArray.pushInt(iterator.next().getInt());
            }
          }
          array.pushArray(colorsArray);

          int positionsCount = iterator.next().getInt(); // positions
          JavaOnlyArray positionsArray = new JavaOnlyArray();
          if (positionsCount > 0) {
            for (int i = 0; i < positionsCount; i++) {
              positionsArray.pushDouble(iterator.next().getDouble());
            }
          }
          array.pushArray(positionsArray);

          array.pushInt(iterator.next().getInt()); // side_or_corner_int
          textAttributes.mTextGradient = new BackgroundLinearGradientLayer(array);
          break;
        }

        case kPropColorRadialGradient: {
          textAttributes = ensureTextAttributes(textAttributes);
          JavaOnlyArray array = new JavaOnlyArray();
          // radialGradientData:[shape_array, color_int_array, position_int_array]
          // shape_array:[shape_int, shape_size_int, pos_x_pattern_int, pos_x_value_double,
          // pos_y_pattern_int, pos_y_value_double, {size_x_value_double,size_x_pattern_int,
          // size_y_value_double,size_y_pattern_int}]

          // shape array(flat)
          JavaOnlyArray shapeArray = new JavaOnlyArray();
          {
            shapeArray.pushInt(iterator.next().getInt()); // shape: index0
            int shapeSize = iterator.next().getInt();
            shapeArray.pushInt(shapeSize); // shapeSize: index1
            shapeArray.pushInt(iterator.next().getInt()); // pos_x_pattern: index2
            shapeArray.pushDouble(iterator.next().getDouble()); // pos_x_value: index3
            shapeArray.pushInt(iterator.next().getInt()); // pos_y_pattern: index4
            shapeArray.pushDouble(iterator.next().getDouble()); // pos_y_value: index5

            // Take care: we need to put 4 useless data for array index:6,7,8,9
            for (int i = 0; i < 4; ++i) {
              shapeArray.pushInt(0);
            }

            if (shapeSize == 4) { // RADIAL_SIZE_LENGTH is 4
              shapeArray.pushDouble(iterator.next().getDouble()); // size_x_value: index10
              shapeArray.pushInt(iterator.next().getInt()); // size_x_pattern: index11
              shapeArray.pushDouble(iterator.next().getDouble()); // size_y_value: index12
              shapeArray.pushInt(iterator.next().getInt()); // size_y_pattern: index13
            }
          }

          array.pushArray(shapeArray);

          int colorsCount = iterator.next().getInt(); // colors
          JavaOnlyArray colorsArray = new JavaOnlyArray();
          if (colorsCount > 0) {
            for (int i = 0; i < colorsCount; i++) {
              colorsArray.pushInt(iterator.next().getInt());
            }
          }
          array.pushArray(colorsArray);

          int positionsCount = iterator.next().getInt(); // positions
          JavaOnlyArray positionsArray = new JavaOnlyArray();
          if (positionsCount > 0) {
            for (int i = 0; i < positionsCount; i++) {
              positionsArray.pushDouble(iterator.next().getDouble());
            }
          }
          array.pushArray(positionsArray);
          textAttributes.mTextGradient = new BackgroundRadialGradientLayer(array);
          break;
        }
        case kPropColorConicGradient:
          // TODO(linxs): tbd
          break;

        case kTextPropLineHeight:
          float lineHeight = (float) (iterator.next().getDouble());
          if (!isParagraph) {
            Log.w("TextMeasurer", "line-height should be set to paragraph");
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          if (Float.isNaN(lineHeight) || lineHeight < 0) {
            lineHeight = MeasureUtils.UNDEFINED;
          }
          textAttributes.setLineHeight(lineHeight);

          break;
        case kTextPropFontStyle:
          int fontStyle = iterator.next().getInt();
          if (fontStyle == FONTSTYLE_ITALIC || fontStyle == FONTSTYLE_OBLIQUE) {
            fontStyle = Typeface.ITALIC;
          } else {
            fontStyle = Typeface.NORMAL;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setFontStyle(fontStyle);
          break;

        case kTextPropFontWeight:
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setFontWeight(iterator.next().getInt());
          break;

        case kTextPropTextMaxLine:
          int maxLine = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "text-maxline should be set to paragraph");
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mMaxLineCount = maxLine;
          break;

        case kTextPropWhiteSpace:
          int whitespace = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "white-space should be set to paragraph");
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mWhiteSpace = whitespace;
          break;

        case kTextPropTextOverflow:
          int textOverflow = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "text-overflow should be set to paragraph");
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mTextOverflow = textOverflow;
          break;

        case kTextPropLetterSpacing:
          double letterSpacing = iterator.next().getDouble();
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mLetterSpacing = (float) letterSpacing;
          break;

        // inline -image
        case kPropImageSrc:
          inlineImageProps = new InlineImageProps();
          inlineImageProps.mSrc = iterator.next().getString();
          mHasImageSpan = true;
          break;

        case kPropImageLoopCount:
          int loopCount = iterator.next().getInt();
          if (inlineImageProps != null) {
            inlineImageProps.mLoopCount = loopCount;
          }
          break;

        case kPropImageMode:
          int imageMode = iterator.next().getInt();
          if (inlineImageProps != null) {
            inlineImageProps.mMode = imageMode;
          }
          break;

        case kTextPropVerticalAlign:
          shadowStyle = new ShadowStyle();
          shadowStyle.verticalAlign = iterator.next().getInt();
          shadowStyle.verticalAlignLength = (float) iterator.next().getDouble();
          isSetVerticalAlign = true;
          break;

        case kTextPropTextAlign:
          int textAlign = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "text-align should be set to paragraph");
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mTextAlign = textAlign;
          break;

        case kTextPropAutoFontSize:
          if (!isParagraph) {
            Log.w("TextMeasurer", "auto-font-size should be set to paragraph");
            iterator.next().getInt();
            iterator.next().getDouble();
            iterator.next().getDouble();
            iterator.next().getDouble();
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.setAutoFontSize(iterator.next().getInt() != 0,
              (float) iterator.next().getDouble(), (float) iterator.next().getDouble(),
              (float) iterator.next().getDouble());
          break;

        case kTextPropAutoFontSizePresetSizes:
          int presetSizeCount = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "auto-font-size-preset-sizes should be set to paragraph");
            for (int i = 0; i < presetSizeCount; i++) {
              iterator.next().getDouble();
            }
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          if (presetSizeCount <= 0) {
            textAttributes.setAutoFontSizePresetSizes((float[]) null);
            break;
          }
          float[] presetSizes = new float[presetSizeCount];
          for (int i = 0; i < presetSizeCount; i++) {
            presetSizes[i] = (float) iterator.next().getDouble();
          }
          textAttributes.setAutoFontSizePresetSizes(presetSizes);
          break;

        case kTextPropAutoFontSizeLineRanges:
          int lineRangeCount = iterator.next().getInt();
          if (!isParagraph) {
            Log.w("TextMeasurer", "auto-font-size-line-ranges should be set to paragraph");
            for (int i = 0; i < lineRangeCount; i++) {
              iterator.next().getInt();
              iterator.next().getInt();
              iterator.next().getDouble();
              iterator.next().getDouble();
            }
            continue;
          }
          textAttributes = ensureTextAttributes(textAttributes);
          if (lineRangeCount <= 0) {
            textAttributes.setAutoFontSizeLineRanges(
                (List<TextAttributes.AutoFontSizeLineRange>) null);
            break;
          }
          List<TextAttributes.AutoFontSizeLineRange> lineRanges = new ArrayList<>(lineRangeCount);
          for (int i = 0; i < lineRangeCount; i++) {
            int startLine = iterator.next().getInt();
            int endLine = iterator.next().getInt();
            float minSize = (float) iterator.next().getDouble();
            float maxSize = (float) iterator.next().getDouble();
            lineRanges.add(
                new TextAttributes.AutoFontSizeLineRange(startLine, endLine, minSize, maxSize));
          }
          textAttributes.setAutoFontSizeLineRanges(lineRanges);
          break;

        case kPropRectSize:
          int width = iterator.next().getInt();
          int height = iterator.next().getInt();
          if (inlineImageProps != null) {
            inlineImageProps.mWidth = width;
            inlineImageProps.mHeight = height;
          }
          break;
        case kPropMargin:
          margins = new int[4];
          margins[0] = iterator.next().getInt();
          margins[1] = iterator.next().getInt();
          margins[2] = iterator.next().getInt();
          margins[3] = iterator.next().getInt();
          if (inlineImageProps != null) {
            inlineImageProps.mMargins = margins;
          }
          break;

        case kPropBorderRadius:
          double top_left = iterator.next().getDouble();
          int top_left_unit = iterator.next().getInt();

          double top_right = iterator.next().getDouble();
          int top_right_unit = iterator.next().getInt();

          double bottom_left = iterator.next().getDouble();
          int bottom_left_unit = iterator.next().getInt();

          double bottom_right = iterator.next().getDouble();
          int bottom_right_unit = iterator.next().getInt();

          if (inlineImageProps == null) {
            Log.w("TextMeasurer", "border-radius should be processed for inline image");
            continue;
          }

          LynxBackground background = new LynxBackground(mContext);
          // top_left_x
          JavaOnlyArray array = new JavaOnlyArray();
          array.pushDouble(top_left);
          array.pushInt(top_left_unit);
          // top_left_y
          array.pushDouble(top_left);
          array.pushInt(top_left_unit);

          // top_right_x
          array.pushDouble(top_right);
          array.pushInt(top_right_unit);
          // top_right_y
          array.pushDouble(top_right);
          array.pushInt(top_right_unit);

          // bottom_left_x
          array.pushDouble(bottom_left);
          array.pushInt(bottom_left_unit);
          // bottom_left_y
          array.pushDouble(bottom_left);
          array.pushInt(bottom_left_unit);

          // bottom_right_x
          array.pushDouble(bottom_right);
          array.pushInt(bottom_right_unit);
          // bottom_right_y
          array.pushDouble(bottom_right);
          array.pushInt(bottom_right_unit);

          background.setBorderRadius(0, array);
          inlineImageProps.mComplexBackground = background;
          break;
        case kPropInlineViewSign:
          inlineViewSign = iterator.next().getInt();
          break;
        case kPropInlineEventTarget:
          inlineEventTargetSign = iterator.next().getInt();
          break;

        case kTextPropTextShadow: {
          textAttributes = ensureTextAttributes(textAttributes);
          ShadowData shadow = textAttributes.getTextShadow();
          shadow.offsetX = (float) iterator.next().getDouble();
          shadow.offsetY = (float) iterator.next().getDouble();
          shadow.blurRadius = (float) iterator.next().getDouble();
          shadow.color = iterator.next().getInt();
          break;
        }
        case kTextPropTextStroke:
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mTextStrokeWidth = (float) iterator.next().getDouble();
          textAttributes.mTextStrokeColor = iterator.next().getInt();
          hasStrokeOverride = true;
          needDrawStroke |= textAttributes.mTextStrokeWidth > 0
              && Color.alpha(textAttributes.mTextStrokeColor) != 0;
          break;
        case kTextPropTextDecoration:
          // type, style,color
          int textDecorationLine = iterator.next().getInt();
          int textDecorationStyle = iterator.next().getInt();
          int textDecorationColor = iterator.next().getInt();
          textAttributes = ensureTextAttributes(textAttributes);
          textAttributes.mTextDecoration = textDecorationLine;
          textAttributes.mTextDecorationStyle = textDecorationStyle;
          textAttributes.mTextDecorationColor = textDecorationColor;
          break;

        default:
          break;
      }
    }

    if (spannableString.length() == 0 && end > 0) {
      Log.e("TextMeasurer", "decode buffer error:" + valueArray.getString(valueArray.count() - 1));
    }

    // generate spannableString
    List<BaseTextShadowNode.SetSpanOperation> variationAncestors = null;
    for (int i = ops.size() - 1; i >= 0; i--) {
      BaseTextShadowNode.SetSpanOperation op = ops.get(i);
      if (hasFontVariations && op.what instanceof FontVariationSpan) {
        if (variationAncestors == null) {
          variationAncestors = new ArrayList<>();
        }
        int parent = variationAncestors.size() - 1;
        while (parent >= 0
            && (op.start < variationAncestors.get(parent).start
                || op.end > variationAncestors.get(parent).end)) {
          variationAncestors.remove(parent--);
        }
        String inherited = parent >= 0
            ? ((FontVariationSpan) variationAncestors.get(parent).what)
                  .getFontVariationSettingsForReset()
            : (textAttributes != null ? textAttributes.getFontVariationSettings() : null);
        ((FontVariationSpan) op.what).setInheritedFontVariationSettings(inherited);
        variationAncestors.add(op);
      }
      op.execute(spannableString);
    }

    if (textAttributes == null) {
      return;
    }

    if (isSetVerticalAlign) {
      float minAscender = -maxFontSize * 1.2f * 0.78f;
      float maxDescender = maxFontSize * 1.2f * 0.22f;
      float maxXHeight = maxFontSize * 1.2f * 0.5f;
      float lineHeight =
          textAttributes.mLineHeight == MeasureUtils.UNDEFINED ? 0.f : textAttributes.mLineHeight;
      BaselineShiftCalculator baselineShiftCalculator =
          new BaselineShiftCalculator(asList(minAscender, maxDescender, maxXHeight, lineHeight));
      for (int i = 0; i < baselineShiftCalculatorSpans.size(); i++) {
        AbsBaselineShiftCalculatorSpan baselineShiftCalculatorSpan =
            baselineShiftCalculatorSpans.get(i);
        baselineShiftCalculatorSpan.setBaselineShiftCalculator(baselineShiftCalculator);
      }
    }

    textAttributes.setHasImageSpan(mHasImageSpan);
    textAttributes.setHasInlineViewSpan(!inlineViewMap.isEmpty());
    AttributedTextBundle attributedTextBundle =
        new AttributedTextBundle(spannableString, textAttributes, truncationStart, needDrawStroke);
    if (!inlineViewMap.isEmpty()) {
      attributedTextBundle.setInlineViewMap(inlineViewMap);
    }
    mAttributedTextBundles.put(sign, attributedTextBundle);
  }

  public float[] measureText(int sign, float width, int widthMode, float height, int heightMode,
      float[] inlineViewLayoutResult) {
    AttributedTextBundle bundle = (AttributedTextBundle) mAttributedTextBundles.get(sign);
    if (bundle != null) {
      for (int i = 0; i < inlineViewLayoutResult.length / 4; i++) {
        int inlineViewSign = (int) inlineViewLayoutResult[i * 4];
        NativeLayoutNodeSpan span = bundle.getNativeLayoutNodeSpan(inlineViewSign);
        if (span != null) {
          span.updateLayoutNodeSize((int) Math.ceil(inlineViewLayoutResult[i * 4 + 1]),
              (int) Math.ceil(inlineViewLayoutResult[i * 4 + 2]),
              (int) Math.ceil(inlineViewLayoutResult[i * 4 + 3]));
        }
      }
    }

    float[] result = measureTextInternal(sign, width, MeasureMode.fromInt(widthMode), height,
        MeasureMode.fromInt(heightMode), getTypefaceListener(sign));

    return result;
  }

  private TypefaceListener getTypefaceListener(int sign) {
    TypefaceListener listener = mTypefaceListeners.get(sign);
    if (listener == null) {
      listener = new TypefaceListener(sign, this);
      mTypefaceListeners.put(sign, listener);
    }
    return listener;
  }

  TextAttributes ensureTextAttributes(TextAttributes attributes) {
    if (attributes == null) {
      attributes = buildTextAttributes();
    }
    return attributes;
  }

  private float[] measureTextInternal(int sign, float width, MeasureMode widthMode, float height,
      MeasureMode heightMode, TextMeasurer.TypefaceListener typefaceListener) {
    AttributedTextBundle text = (AttributedTextBundle) mAttributedTextBundles.get(sign);
    if (text == null) {
      return new float[3];
    }

    CharSequence body = text.getSpan();
    CharSequence token = text.getTruncationSpan();
    TextAttributes attributes = text.getTextAttributes();
    TextAttributes layoutAttributes = attributes;
    if (token != null) {
      layoutAttributes = attributes.copy();
      layoutAttributes.setTextOverflow(StyleConstants.TEXTOVERFLOW_CLIP);
    }
    TextRenderer renderer =
        buildRenderer(body, layoutAttributes, width, widthMode, height, heightMode);
    // Paragraph fonts are resolved separately from inline spans.
    if (!renderer.hasTypeface() && !TextUtils.isEmpty(layoutAttributes.mFontFamily)
        && FontFaceManager.getInstance().getTypeface(mContext,
               FontFaceParser.trim(layoutAttributes.mFontFamily),
               layoutAttributes.getTypefaceStyle(), typefaceListener)
            != null) {
      // The font entered the cache during measurement, so no callback will follow.
      renderer = buildRenderer(body, layoutAttributes, width, widthMode, height, heightMode);
    }
    int truncationStart = -1;
    if (token != null && widthMode != MeasureMode.UNDEFINED && renderer.isTextContentOverflow()) {
      Layout layout = renderer.getTextLayout();
      int lastLine = TextShadowNode.getTruncatedLastLineIndex(renderer, height, heightMode);
      boolean onlyHeightOverflows = heightMode != MeasureMode.UNDEFINED
          && layout.getHeight() > height && layout.getLineEnd(lastLine) == body.length()
          && layout.getLineMax(lastLine) <= width;
      if (!onlyHeightOverflows) {
        TextRenderer truncated = fitInlineTruncation(text, renderer, lastLine);
        if (truncated != null) {
          renderer = truncated;
          // The fitted source consists of the retained body prefix followed by the whole token.
          truncationStart = truncated.mKey.getSpan().length() - token.length();
        } else {
          renderer = buildRenderer(body, attributes, width, widthMode, height, heightMode);
        }
      }
    }
    int omitted =
        truncationStart >= 0 ? body.length() - truncationStart : renderer.getEllipsisCount();
    Layout textLayout = renderer.getTextLayout();
    int baseline = textLayout.getLineBaseline(0);

    // Build result with line information for layout event
    // Format: [width, height, baseline, lineCount, line1_start, line1_end, line1_ellipsisCount,
    // ..., eventWidth, eventHeight, optionalTruncationStart]. Event dimensions use DIP, while the
    // layout result retains its existing units and constraint-dependent dimensions.
    int lineCount = renderer.getLineCount();
    int eventSizeOffset = 4 + lineCount * 3;
    float[] result = new float[eventSizeOffset + (token == null ? 2 : 3)];
    if (token != null) {
      result[eventSizeOffset + 2] = truncationStart;
    }
    result[0] = renderer.getLayoutWidth();
    result[1] = renderer.getTextLayoutHeight();
    result[2] = baseline;
    result[3] = lineCount;

    for (int i = 0; i < lineCount; i++) {
      int end = textLayout.getLineEnd(i);
      int ellipsisCount = textLayout.getEllipsisCount(i);
      if (i == lineCount - 1) {
        if (omitted > 0) {
          ellipsisCount = omitted;
        } else if (lineCount < textLayout.getLineCount()
            || attributes.getTextOverflow() == StyleConstants.TEXTOVERFLOW_CLIP) {
          ellipsisCount = body.length() - end;
        }
        end = body.length();
      }
      result[4 + i * 3] = textLayout.getLineStart(i);
      result[4 + i * 3 + 1] = end;
      result[4 + i * 3 + 2] = ellipsisCount;
    }

    float textLayoutWidth = renderer.calculateMaxWidth();
    if (lineCount > 0) {
      result[eventSizeOffset] = PixelUtils.pxToDip(textLayoutWidth);
      result[eventSizeOffset + 1] = PixelUtils.pxToDip(textLayout.getLineBottom(lineCount - 1));
    }

    TextUpdateBundle bundle =
        new TextUpdateBundle(textLayout, attributes.hasImageSpan(), null, false);
    bundle.setTextTranslateOffset(renderer.getTextTranslateOffset());
    bundle.setNeedDrawStroke(text.mNeedDrawStroke);
    bundle.setOriginText(body);
    bundle.setLayoutEventParams(
        attributes.getTextOverflow(), lineCount, omitted, body.length(), textLayoutWidth, true);
    mExtraDatas.put(sign, bundle);

    return result;
  }

  private TextRenderer fitInlineTruncation(
      AttributedTextBundle text, TextRenderer bodyRenderer, int lastLine) {
    TextRendererKey key = bodyRenderer.mKey;
    CharSequence token = text.getTruncationSpan();
    TextRenderer tokenRenderer = buildRenderer(token, key.getAttributes(), key.width,
        MeasureMode.AT_MOST, key.height, MeasureMode.UNDEFINED);
    Layout tokenLayout = tokenRenderer.getTextLayout();
    float tokenWidth = tokenRenderer.calculateMaxWidth();
    if (tokenLayout.getLineCount() != 1 || tokenLayout.getLineEnd(0) != token.length()
        || tokenWidth > key.width) {
      return null;
    }

    Layout bodyLayout = bodyRenderer.getTextLayout();
    CharSequence body = text.getSpan();
    int lineStart = bodyLayout.getLineStart(lastLine);
    int cut = Math.min(body.length(),
        findInlineTruncationCut(bodyLayout, lastLine, lineStart, key.width, tokenWidth));
    while (cut >= lineStart) {
      while (cut > lineStart
          && (Character.isWhitespace(body.charAt(cut - 1))
              || Character.isHighSurrogate(body.charAt(cut - 1)))) {
        --cut;
      }
      CharSequence displayed = text.buildTruncatedSpan(cut);
      TextRenderer candidate = buildRenderer(
          displayed, key.getAttributes(), key.width, key.widthMode, key.height, key.heightMode);
      Layout layout = candidate.getTextLayout();
      if (lastLine < candidate.getLineCount() && layout.getLineEnd(lastLine) == displayed.length()
          && layout.getLineMax(lastLine) <= key.width) {
        return candidate;
      }
      if (cut == lineStart)
        break;
      cut = TextUtils.getOffsetBefore(body, cut);
    }
    return null;
  }

  private static int findInlineTruncationCut(
      Layout layout, int lastLine, int lineStart, float width, float tokenWidth) {
    if (layout instanceof BoringLayout && layout.getAlignment() == Layout.Alignment.ALIGN_NORMAL
        && layout.getEllipsisCount(0) == 0) {
      float limit = width - tokenWidth;
      int cut = layout.getOffsetForHorizontal(0, limit);
      // The nearest caret may already be past the space available for the body.
      if (layout.getPrimaryHorizontal(cut) > limit) {
        cut = layout.getOffsetToLeftOf(cut);
      }
      if (isPlainAsciiPrefix(layout.getText(), cut)) {
        return cut;
      }
    }
    return TextShadowNode.findTruncationPositionIndex(
        layout, lastLine, lineStart, width, tokenWidth);
  }

  // Complex clusters can share a caret. Check only the visible prefix and the next character.
  private static boolean isPlainAsciiPrefix(CharSequence text, int cut) {
    int end = Math.min(cut + 1, text.length());
    if (text instanceof Spanned
        && ((Spanned) text).nextSpanTransition(-1, end, MetricAffectingSpan.class) < end) {
      return false;
    }
    for (int i = 0; i < end; i++) {
      char ch = text.charAt(i);
      if (ch < ' ' || ch > '~') {
        return false;
      }
    }
    return true;
  }

  private TextRenderer buildRenderer(CharSequence text, TextAttributes attributes, float width,
      MeasureMode widthMode, float height, MeasureMode heightMode) {
    return new TextRenderer(mContext,
        new TextRendererKey(
            text, attributes, widthMode, heightMode, width, height, 0, false, true, true));
  }

  private boolean needSetLineHeightSpan(TextAttributes attributes) {
    return !MeasureUtils.isUndefined(attributes.mLineHeight)
        && !(attributes.getWhiteSpace() == WHITESPACE_NOWRAP && !attributes.hasImageSpan()
            && !attributes.hasInlineViewSpan());
  }

  private void buildStyledSpanIfNeeded(int start, int end,
      List<BaseTextShadowNode.SetSpanOperation> ops, TextAttributes attributes,
      TextMeasurer.TypefaceListener typefaceListener, int operation, boolean hasStroke) {
    if (attributes == null) {
      return;
    }

    // para attributes which need span
    //  Set text line-height
    if (operation == kPropTextString && needSetLineHeightSpan(attributes)) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new CustomLineHeightSpan(attributes.mLineHeight, true, 0, false)));
    }

    // Set letter spacing
    if (attributes.mLetterSpacing != MeasureUtils.UNDEFINED
        && Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new CustomLetterSpacingSpan(attributes.mLetterSpacing)));
    }

    // text decoration
    if (attributes.mTextDecorationStyle != 4 || attributes.mTextDecorationColor != 0) {
      boolean underline = ((attributes.mTextDecoration & TEXT_DECORATION_UNDERLINE) != 0);
      boolean through = ((attributes.mTextDecoration & TEXT_DECORATION_LINETHROUGH) != 0);
      if (underline || through) {
        ops.add(new BaseTextShadowNode.SetSpanOperation(start, end,
            new TextDecorationSpan(underline, through, attributes.mTextDecorationStyle,
                attributes.mTextDecorationColor)));
      }
    } else { // if not set the color and style, we will use default span.
      if ((attributes.mTextDecoration & TEXT_DECORATION_LINETHROUGH) != 0) {
        ops.add(new BaseTextShadowNode.SetSpanOperation(start, end, new LynxStrikethroughSpan()));
      }
      if ((attributes.mTextDecoration & TEXT_DECORATION_UNDERLINE) != 0) {
        ops.add(new BaseTextShadowNode.SetSpanOperation(start, end, new LynxUnderlineSpan()));
      }
    }

    if (attributes.mTextGradient != null) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new LynxTextGradientSpan(attributes.mTextGradient)));
    }

    // Operations are applied in reverse order. Apply the shadow after the
    // foreground span so it can skip the second (stroke) pass.
    if (attributes.mTextShadow != null) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new ShadowStyleSpan(attributes.mTextShadow, true)));
    }
    // The stroke pass redraws the whole layout. A transparent paragraph
    // stroke keeps siblings of a stroked inline run from being painted twice.
    if (hasStroke || (operation != kPropTextString && attributes.mFontColor != null)) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new ForegroundColorSpan(attributes, hasStroke)));
    }
    if (operation == kPropTextString) {
      return;
    }

    // paragraph attributes do not need to handle below attributes

    ops.add(new BaseTextShadowNode.SetSpanOperation(
        start, end, new AbsoluteSizeSpan(Math.round(attributes.mFontSize))));

    // Ops are installed in reverse order; apply axes after the typeface spans.
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
        && attributes.getFontVariationSettings() != null) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new FontVariationSpan(attributes.getFontVariationSettings())));
    }

    // Set font family
    if (!TextUtils.isEmpty(attributes.mFontFamily)) {
      int style = 0;
      Typeface typeface = TypefaceCache.getTypeface(mContext, attributes.mFontFamily, style);
      if (typeface == null) {
        typeface = FontFaceManager.getInstance().getTypeface(
            mContext, FontFaceParser.trim(attributes.mFontFamily), style, typefaceListener);
      }
      if (typeface == null) {
        // If typeface is null, avoid setting typeface, see TextHelper.newTextPaint
        typeface = DeviceUtils.getDefaultTypeface();
      }
      ops.add(new BaseTextShadowNode.SetSpanOperation(start, end, new FontFamilySpan(typeface)));
    }

    // Set text font weight and font style
    // FIXME(zhouzhuangzhuang): need to fix the inline node default attributes not working issue
    // later
    if (attributes.isFontWeightBOLD() || attributes.mFontStyle > Typeface.NORMAL
        || attributes.getFontFeatureSettings() != null
        || (operation == kPropInlineEndWithFont
            && Build.VERSION.SDK_INT >= Build.VERSION_CODES.P)) {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
        ops.add(new BaseTextShadowNode.SetSpanOperation(start, end,
            new CustomStyleSpan(attributes.mFontStyle, attributes.mFontWeight,
                attributes.mFontFamily, null, attributes.getFontFeatureSettings(),
                attributes.mHasValidTypeface)));
      } else {
        ops.add(new BaseTextShadowNode.SetSpanOperation(
            start, end, new StyleSpan(attributes.getTypefaceStyle())));
      }
    }

    // Set text alignment
    if (attributes.mTextAlign == TEXTALIGN_RIGHT) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new AlignmentSpan.Standard(Layout.Alignment.ALIGN_OPPOSITE)));
    } else if (attributes.mTextAlign == TEXTALIGN_CENTER) {
      ops.add(new BaseTextShadowNode.SetSpanOperation(
          start, end, new AlignmentSpan.Standard(Layout.Alignment.ALIGN_CENTER)));
    }
  }

  private void buildNativeNodeSpan(int start, int end,
      List<BaseTextShadowNode.SetSpanOperation> ops, ShadowStyle shadowStyle,
      ArrayList<AbsBaselineShiftCalculatorSpan> baselineShiftCalculatorSpans,
      HashMap<Integer, NativeLayoutNodeSpan> inlineViewMap, int inlineViewSign) {
    NativeLayoutNodeSpan nativeLayoutNodeSpan = new NativeLayoutNodeSpan();
    nativeLayoutNodeSpan.setEnableTextRefactor(true);
    if (shadowStyle != null) {
      nativeLayoutNodeSpan.setVerticalAlign(
          shadowStyle.verticalAlign, shadowStyle.verticalAlignLength);
    }

    baselineShiftCalculatorSpans.add(nativeLayoutNodeSpan);
    nativeLayoutNodeSpan.setSpanIndex(start);
    ops.add(new BaseTextShadowNode.SetSpanOperation(start, end, nativeLayoutNodeSpan));
    inlineViewMap.put(inlineViewSign, nativeLayoutNodeSpan);
  }

  private void buildImageStyledSpan(int start, int end,
      List<BaseTextShadowNode.SetSpanOperation> ops, InlineImageProps imageProps,
      TextAttributes attributes, ShadowStyle shadowStyle,
      ArrayList<AbsBaselineShiftCalculatorSpan> baselineShiftCalculatorSpans) {
    if (imageProps.mSrc == null) {
      return;
    }

    AbsInlineImageSpan imageSpan =
        new InlineImageSpan(imageProps.mWidth, imageProps.mHeight, imageProps.mMargins);
    imageSpan.setEnableTextRefactor(true);
    if (baselineShiftCalculatorSpans != null) {
      baselineShiftCalculatorSpans.add(imageSpan);
    }

    LynxImageManager lynxImageManager = new LynxImageManager(mContext) {
      @Override
      public void invalidate() {
        if (imageSpan.getCallback() != null) {
          imageSpan.getCallback().invalidateDrawable(getSrcImageDrawable());
        }
      }

      @Override
      protected void onImageLoadSuccess(int width, int height) {}

      @Override
      protected void onImageLoadError(LynxError error, int categorizedCode, int imageErrorCode) {}
    };
    ((InlineImageSpan) imageSpan).setImageManager(lynxImageManager);

    lynxImageManager.setSrc(imageProps.mSrc);
    lynxImageManager.setMode(imageProps.mMode);
    lynxImageManager.setLoopCount(imageProps.mLoopCount);

    if (shadowStyle != null) {
      imageSpan.setVerticalAlign(shadowStyle.verticalAlign, shadowStyle.verticalAlignLength);
    }

    if (imageProps.mComplexBackground != null
        && imageProps.mComplexBackground.getDrawable() != null) {
      imageProps.mComplexBackground.getDrawable().setBounds(
          0, 0, imageProps.mWidth, imageProps.mHeight);
      imageSpan.setComplexBackground(imageProps.mComplexBackground);
    }

    // trigger image request
    lynxImageManager.updateNodeProps();

    // TODO: background color support later if needed

    if (attributes != null) {
      // TBD
      imageSpan.setVerticalShift(attributes.mBaselineShift);
    }

    ops.add(new BaseTextShadowNode.SetSpanOperation(start, end, imageSpan));
  }

  private TextAttributes buildTextAttributes() {
    TextAttributes attr = new TextAttributes();
    attr.setFontSize(Math.round(PixelUtils.dipToPx(14, mContext.getScreenMetrics().density)));
    return attr;
  }

  public Object takeTextLayout(int sign) {
    return mExtraDatas.get(sign);
  }

  public void releaseLayoutObject(int sign) {
    mExtraDatas.remove(sign);
    mAttributedTextBundles.remove(sign);
    TypefaceListener listener = mTypefaceListeners.get(sign);
    if (listener != null) {
      listener.cancel();
      mTypefaceListeners.remove(sign);
    }
  }

  public void removeLayoutObjects() {
    mExtraDatas.clear();
    mAttributedTextBundles.clear();
    for (int i = 0; i < mTypefaceListeners.size(); i++) {
      mTypefaceListeners.valueAt(i).cancel();
    }
    mTypefaceListeners.clear();
  }

  public float[] align(int sign) {
    AttributedTextBundle attributedBundle = (AttributedTextBundle) mAttributedTextBundles.get(sign);
    TextUpdateBundle extraData = (TextUpdateBundle) mExtraDatas.get(sign);
    if (attributedBundle == null || extraData == null) {
      return new float[0];
    }

    ArrayList<Float> alignResult = new ArrayList<>();
    Set<Map.Entry<Integer, NativeLayoutNodeSpan>> nativeLayoutNodeSpans =
        attributedBundle.getNativeLayoutNodeSpans();
    if (nativeLayoutNodeSpans == null) {
      return new float[0];
    }
    Layout layout = extraData.getTextLayout();
    Spanned displayed = (Spanned) layout.getText();
    HashSet<Integer> viewTruncatedSet = new HashSet<>();
    for (Map.Entry<Integer, NativeLayoutNodeSpan> entry : nativeLayoutNodeSpans) {
      NativeLayoutNodeSpan span = entry.getValue();
      int index = displayed.getSpanStart(span);
      if (index < 0 || index >= displayed.length()
          || displayed.charAt(index) != TextAttributes.INLINE_IMAGE_PLACEHOLDER.charAt(0)) {
        viewTruncatedSet.add(entry.getKey());
        continue;
      }
      int line = layout.getLineForOffset(index);
      if (line >= extraData.getLayoutEventLineCount()
          || (layout.getEllipsisCount(line) > 0
              && index >= layout.getLineStart(line) + layout.getEllipsisStart(line))) {
        viewTruncatedSet.add(entry.getKey());
        continue;
      }
      float leftOffset = layout.getPrimaryHorizontal(index) + extraData.getTextTranslateOffset().x;
      if (layout.isRtlCharAt(index)) {
        leftOffset -= span.getWidth();
      }
      float topOffset = span.getYOffset(layout.getLineTop(line), layout.getLineBottom(line),
                            layout.getLineAscent(line), layout.getLineDescent(line))
          + extraData.getTextTranslateOffset().y;
      alignResult.add(Float.valueOf(entry.getKey()));
      alignResult.add(topOffset);
      alignResult.add(leftOffset);
    }
    extraData.setViewTruncatedSet(viewTruncatedSet);
    float[] res = new float[alignResult.size()];
    for (int i = 0; i < alignResult.size(); i++) {
      res[i] = alignResult.get(i);
    }

    return res;
  }

  // Static so queued font tasks do not retain the entire measurer through an
  // implicit outer-instance reference after this listener has been cancelled.
  public static class TypefaceListener implements TypefaceCache.TypefaceListener {
    private int mSign;
    private WeakReference<TextMeasurer> mReference;
    private volatile boolean mCancelled;

    TypefaceListener(int sign, TextMeasurer manager) {
      this.mSign = sign;
      this.mReference = new WeakReference<>(manager);
    }

    void cancel() {
      mCancelled = true;
      mReference.clear();
      FontFaceManager.getInstance().removeTypefaceListener(this);
    }

    @Override
    public boolean isCancelled() {
      return mCancelled;
    }

    @Override
    public void onTypefaceUpdate(Typeface typeface, int style) {
      if (mCancelled) {
        return;
      }
      TextMeasurer textMeasurer = mReference.get();
      if (textMeasurer != null && typeface != null) {
        textMeasurer.mContext.markTextLayoutDirty(mSign);
      }
    }
  }

  private class InlineImageProps {
    public int mWidth;
    public int mHeight;
    public int[] mMargins = new int[4];
    public String mSrc;
    public int mMode;
    public int mLoopCount;
    public LynxBackground mComplexBackground;
  }
}

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/computed_css_style_css_text_helper.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>

#include "base/include/value/base_string.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/css_decoder.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/parser/css_parser_configs.h"
#include "core/renderer/css/transforms/transform_operations_helper.h"
#include "core/renderer/starlight/style/default_layout_style.h"
#include "core/renderer/starlight/types/nlength.h"

namespace lynx {
namespace tasm {

namespace {
constexpr const char kDefaultZIndex[] = "0";
constexpr const char kDefaultFilter[] = "none";
constexpr const char kDefaultBackgroundImage[] = "none";
constexpr const char kDirectionLtr[] = "ltr";
constexpr const char kDirectionRtl[] = "rtl";
constexpr const char kDefaultBackgroundPosition[] = "0% 0%";
constexpr const char kDefaultBackgroundPositionDimensionValue[] = "50%";
constexpr const char* kPxMark = "px";
constexpr const char* kPercentageMark = "%";
constexpr const char kDefaultBorderRadius[] = "0px 0px";
constexpr CSSPropertyID kMarginIDs[] = {
    kPropertyIDMarginTop, kPropertyIDMarginRight, kPropertyIDMarginBottom,
    kPropertyIDMarginLeft};
constexpr CSSPropertyID kPaddingsIDs[] = {
    kPropertyIDPaddingTop, kPropertyIDPaddingRight, kPropertyIDPaddingBottom,
    kPropertyIDPaddingLeft};
constexpr CSSPropertyID kBorderWidthIDs[] = {
    kPropertyIDBorderTopWidth, kPropertyIDBorderRightWidth,
    kPropertyIDBorderBottomWidth, kPropertyIDBorderLeftWidth};
constexpr CSSPropertyID kBorderColorIDs[] = {
    kPropertyIDBorderTopColor, kPropertyIDBorderRightColor,
    kPropertyIDBorderBottomColor, kPropertyIDBorderLeftColor};

std::string NumericLengthToString(const starlight::NLength::BaseLength& length,
                                  float layouts_unit_per_px) {
  if (!length.HasValue()) {
    return std::string("0px");
  } else if (length.ContainsFixedValue() && !length.ContainsPercentage()) {
    return CSSDecoder::NumberToString(length.GetFixedPart() /
                                      layouts_unit_per_px) +
           kPxMark;
  } else if (!length.ContainsFixedValue() && length.ContainsPercentage()) {
    return CSSDecoder::NumberToString(length.GetPercentagePart()) +
           kPercentageMark;
  } else {
    // Ignore scenario when both fixed part and percentage part exists.
  }

  return "0px";
}

void AppendNumber(double number, const char* suffix, std::string* out) {
  if (std::fabs(number) < 1e-6) {
    number = 0;
  }
  out->append(CSSDecoder::NumberToString(number));
  if (suffix[0] != '\0') {
    out->append(suffix);
  }
}

void AppendGradientColor(uint32_t color, std::string* out) {
  uint32_t alpha = (color >> 24) & 0xFF;
  char buf[32];
  int len = std::snprintf(
      buf, sizeof(buf), alpha == 0xFF ? "rgb(%u, %u, %u)" : "rgba(%u, %u, %u, ",
      (color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF);
  if (len > 0) {
    out->append(buf, static_cast<size_t>(len));
  }
  if (alpha != 0xFF) {
    // CSS Color 4 legacy alpha serialization for an 8-bit alpha channel.
    uint32_t pct = (alpha * 100 + 127) / 255;
    double rounded = (pct * 255 + 50) / 100 == alpha
                         ? pct / 100.0
                         : ((alpha * 1000 + 127) / 255) / 1000.0;
    AppendNumber(rounded, ")", out);
  }
}

void AppendBackgroundUrl(const lepus::Value& value, std::string* out) {
  out->append("url(\"");
  for (unsigned char c : value.StdString()) {
    if (c == 0) {
      // CSSOM serialize a string replaces NULL with U+FFFD.
      out->append("\xEF\xBF\xBD");
    } else if (c < 0x20 || c == 0x7f) {
      static constexpr char kHex[] = "0123456789abcdef";
      char esc[4] = {'\\', kHex[c >> 4], kHex[c & 0xf], ' '};
      out->append(esc, 4);
    } else {
      if (c == '\\' || c == '"') {
        out->push_back('\\');
      }
      out->push_back(static_cast<char>(c));
    }
  }
  out->append("\")");
}

bool AppendGradientStopsAndClose(const lepus::Value& colors_value,
                                 const lepus::Value& positions_value,
                                 bool has_prefix, std::string* out) {
  if (!colors_value.IsArray() || !positions_value.IsArray()) {
    return false;
  }
  auto* colors = colors_value.Array().get();
  auto* positions = positions_value.Array().get();
  if (!colors || !positions || colors->size() == 0) {
    return false;
  }
  if (positions->size() != 0 && positions->size() != colors->size()) {
    return false;
  }
  if (has_prefix) {
    out->append(", ");
  }
  const size_t count = colors->size();
  for (size_t i = 0; i < count; ++i) {
    const auto& color_item = colors->get(i);
    if (!color_item.IsNumber()) {
      return false;
    }
    if (i > 0) {
      out->append(", ");
    }
    AppendGradientColor(static_cast<uint32_t>(color_item.Number()), out);
    if (positions->size() != 0) {
      const auto& pos_item = positions->get(i);
      if (!pos_item.IsNumber()) {
        return false;
      }
      out->push_back(' ');
      AppendNumber(pos_item.Number(), "%", out);
    }
  }
  out->push_back(')');
  return true;
}

bool AppendBackgroundLength(const lepus::Value& raw_value, uint32_t raw_pattern,
                            starlight::ComputedCSSStyle* style,
                            std::string* out) {
  constexpr uint32_t kPosBase =
      static_cast<uint32_t>(starlight::BackgroundPositionType::kTop);
  constexpr uint32_t kPosEnd =
      static_cast<uint32_t>(starlight::BackgroundPositionType::kCenter);
  if (raw_pattern >= kPosBase && raw_pattern <= kPosEnd) {
    static constexpr char kPosPercents[5][5] = {"0%", "100%", "100%", "0%",
                                                "50%"};
    out->append(kPosPercents[raw_pattern - kPosBase]);
    return true;
  }
  if (raw_pattern >= static_cast<uint32_t>(CSSValuePattern::COUNT) ||
      (!raw_value.IsNumber() && !raw_value.IsString())) {
    return false;
  }

  auto pattern = static_cast<CSSValuePattern>(raw_pattern);
  const auto& context = style->GetMeasureContext();
  CSSParserConfigs configs;
  auto resolved = starlight::CSSStyleUtils::ToLength(
      CSSValue(raw_value, pattern), context, configs);
  if (!resolved.second) {
    if ((pattern == CSSValuePattern::CALC || pattern == CSSValuePattern::ENV) &&
        raw_value.IsString()) {
      out->append(raw_value.StdString());
      return true;
    }
    return false;
  }

  const auto& numeric_length = resolved.first.NumericLength();
  if (!numeric_length.HasValue()) {
    return false;
  }
  bool has_fixed = numeric_length.ContainsFixedValue();
  bool has_percentage = numeric_length.ContainsPercentage();
  float unit_per_px =
      context.layouts_unit_per_px_ != 0 ? context.layouts_unit_per_px_ : 1.f;
  if (has_fixed && has_percentage) {
    if (pattern == CSSValuePattern::CALC && raw_value.IsString()) {
      out->append(raw_value.StdString());
      return true;
    }
    out->append("calc(");
  }
  if (has_fixed) {
    AppendNumber(numeric_length.GetFixedPart() / unit_per_px,
                 has_percentage ? "px + " : "px", out);
  }
  if (has_percentage) {
    AppendNumber(numeric_length.GetPercentagePart(), has_fixed ? "%)" : "%",
                 out);
  }
  return has_fixed || has_percentage;
}

bool AppendGradientPosition(const lepus::Value& x_value, uint32_t x_pattern,
                            const lepus::Value& y_value, uint32_t y_pattern,
                            starlight::ComputedCSSStyle* style,
                            bool need_leading_space, std::string* out) {
  const size_t orig_size = out->size();
  out->append(need_leading_space ? " at " : "at ");
  const size_t coords_start = out->size();
  if (!AppendBackgroundLength(x_value, x_pattern, style, out)) {
    return false;
  }
  out->push_back(' ');
  if (!AppendBackgroundLength(y_value, y_pattern, style, out)) {
    return false;
  }
  if (out->compare(coords_start, std::string::npos, "50% 50%") == 0) {
    out->resize(orig_size);
  }
  return true;
}

bool AppendLinearGradient(const lepus::Value& value, std::string* out) {
  if (!value.IsArray()) {
    return false;
  }
  auto* arr = value.Array().get();
  if (!arr || arr->size() < 3 || !arr->get(0).IsNumber()) {
    return false;
  }
  out->append("linear-gradient(");
  const size_t prefix_start = out->size();
  uint32_t dir =
      static_cast<uint32_t>(starlight::LinearGradientDirection::kAngle);
  if (arr->size() > 3 && arr->get(3).IsNumber()) {
    dir = static_cast<uint32_t>(arr->get(3).Number());
  }
  if (dir ==
      static_cast<uint32_t>(starlight::LinearGradientDirection::kAngle)) {
    double angle = arr->get(0).Number();
    if (std::fabs(angle - 180.0) >= 1e-6) {
      AppendNumber(angle, "deg", out);
    }
  } else if (dir < 9) {
    // <side-or-corner> grammar writes the horizontal part before the vertical
    // part, so canonical serialization uses "to right top" order.
    static constexpr char kLinearDirs[9][16] = {"",
                                                "to top",
                                                "",
                                                "to left",
                                                "to right",
                                                "to right top",
                                                "to left top",
                                                "to right bottom",
                                                "to left bottom"};
    out->append(kLinearDirs[dir]);
  }
  return AppendGradientStopsAndClose(arr->get(1), arr->get(2),
                                     out->size() > prefix_start, out);
}

bool AppendRadialGradient(const lepus::Value& value,
                          starlight::ComputedCSSStyle* style,
                          std::string* out) {
  if (!value.IsArray()) {
    return false;
  }
  auto* arr = value.Array().get();
  if (!arr || arr->size() != 3 || !arr->get(0).IsArray()) {
    return false;
  }
  auto* shape_arr = arr->get(0).Array().get();
  if (!shape_arr || shape_arr->size() < 6 || !shape_arr->get(0).IsNumber() ||
      !shape_arr->get(1).IsNumber() || !shape_arr->get(2).IsNumber() ||
      !shape_arr->get(4).IsNumber()) {
    return false;
  }
  auto shape_type = static_cast<starlight::RadialGradientShapeType>(
      shape_arr->get(0).Number());
  if (shape_type != starlight::RadialGradientShapeType::kEllipse &&
      shape_type != starlight::RadialGradientShapeType::kCircle) {
    return false;
  }
  uint32_t size_type = static_cast<uint32_t>(shape_arr->get(1).Number());

  out->append("radial-gradient(");
  const size_t prefix_start = out->size();
  if (size_type ==
      static_cast<uint32_t>(starlight::RadialGradientSizeType::kLength)) {
    if (shape_arr->size() < 10 || !shape_arr->get(6).IsNumber() ||
        !shape_arr->get(8).IsNumber() ||
        !AppendBackgroundLength(
            shape_arr->get(7),
            static_cast<uint32_t>(shape_arr->get(6).Number()), style, out)) {
      return false;
    }
    if (shape_type != starlight::RadialGradientShapeType::kCircle) {
      out->push_back(' ');
      if (!AppendBackgroundLength(
              shape_arr->get(9),
              static_cast<uint32_t>(shape_arr->get(8).Number()), style, out)) {
        return false;
      }
    }
  } else {
    static constexpr char kRadialSizeKeywords[4][15] = {
        "", "farthest-side", "closest-corner", "closest-side"};
    const char* size_kw = size_type < 4 ? kRadialSizeKeywords[size_type] : "";
    if (shape_type == starlight::RadialGradientShapeType::kCircle) {
      out->append("circle");
      if (size_kw[0] != '\0') {
        out->push_back(' ');
        out->append(size_kw);
      }
    } else if (size_type !=
               static_cast<uint32_t>(
                   starlight::RadialGradientSizeType::kFarthestCorner)) {
      if (size_kw[0] == '\0') {
        return false;
      }
      out->append(size_kw);
    }
  }

  if (!AppendGradientPosition(
          shape_arr->get(3), static_cast<uint32_t>(shape_arr->get(2).Number()),
          shape_arr->get(5), static_cast<uint32_t>(shape_arr->get(4).Number()),
          style, out->size() > prefix_start, out)) {
    return false;
  }
  return AppendGradientStopsAndClose(arr->get(1), arr->get(2),
                                     out->size() > prefix_start, out);
}

bool AppendConicGradient(const lepus::Value& value,
                         starlight::ComputedCSSStyle* style, std::string* out) {
  if (!value.IsArray()) {
    return false;
  }
  auto* arr = value.Array().get();
  if (!arr || arr->size() != 4 || !arr->get(0).IsNumber() ||
      !arr->get(1).IsArray()) {
    return false;
  }
  auto* center = arr->get(1).Array().get();
  if (!center || center->size() < 4 || !center->get(1).IsNumber() ||
      !center->get(3).IsNumber()) {
    return false;
  }

  out->append("conic-gradient(");
  const size_t prefix_start = out->size();
  double angle = arr->get(0).Number();
  if (std::fabs(angle) >= 1e-6) {
    out->append("from ");
    AppendNumber(angle, "deg", out);
  }
  if (!AppendGradientPosition(
          center->get(0), static_cast<uint32_t>(center->get(1).Number()),
          center->get(2), static_cast<uint32_t>(center->get(3).Number()), style,
          out->size() > prefix_start, out)) {
    return false;
  }
  return AppendGradientStopsAndClose(arr->get(2), arr->get(3),
                                     out->size() > prefix_start, out);
}

bool BackgroundImageToString(const lepus::Value& image,
                             starlight::ComputedCSSStyle* style,
                             std::string* out) {
  if (!image.IsArray()) {
    return false;
  }
  auto* layers = image.Array().get();
  if (!layers || layers->size() == 0) {
    return false;
  }

  for (size_t i = 0; i < layers->size();) {
    if (!layers->get(i).IsNumber()) {
      return false;
    }
    auto image_type =
        static_cast<starlight::BackgroundImageType>(layers->get(i).Number());
    ++i;
    if (!out->empty()) {
      out->append(", ");
    }
    if (image_type == starlight::BackgroundImageType::kNone) {
      out->append("none");
      continue;
    }
    if (i >= layers->size()) {
      return false;
    }
    const auto& payload = layers->get(i++);
    bool ok = false;
    switch (image_type) {
      case starlight::BackgroundImageType::kUrl:
        if (!payload.IsString()) {
          return false;
        }
        AppendBackgroundUrl(payload, out);
        ok = true;
        break;
      case starlight::BackgroundImageType::kLinearGradient:
        ok = AppendLinearGradient(payload, out);
        break;
      case starlight::BackgroundImageType::kRadialGradient:
        ok = AppendRadialGradient(payload, style, out);
        break;
      case starlight::BackgroundImageType::kConicGradient:
        ok = AppendConicGradient(payload, style, out);
        break;
      default:
        return false;
    }
    if (!ok) {
      return false;
    }
  }
  return !out->empty();
}
}  // namespace

const ComputedCSSStyleCssTextHelper::StyleStringValueGetter*
ComputedCSSStyleCssTextHelper::GetterFuncMap() {
  static const StyleStringValueGetter* getter_func_map = []() {
    static StyleStringValueGetter map[tasm::CSSPropertyID::kPropertyEnd] = {
        nullptr};
#define DECLARE_GET_COMPUTED_VALUE_SUPPORTED_GETTER(name) \
  map[tasm::CSSPropertyID::kPropertyID##name] =           \
      &ComputedCSSStyleCssTextHelper::name##CSSText;
    FOREACH_GET_COMPUTED_VALUE_SUPPORTED_PROPERTY(
        DECLARE_GET_COMPUTED_VALUE_SUPPORTED_GETTER)
#undef DECLARE_GET_COMPUTED_VALUE_SUPPORTED_GETTER
#undef FOREACH_GET_COMPUTED_VALUE_SUPPORTED_PROPERTY
    return map;
  }();

  return getter_func_map;
}

base::String ComputedCSSStyleCssTextHelper::ColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->text_attributes_) {
    if (computed_css_style->text_attributes_->text_gradient.has_value() &&
        computed_css_style->text_attributes_->text_gradient->IsArray()) {
      return base::String();
    } else {
      return Uint32ToRGBString(
          computed_css_style->text_attributes_->color.has_value()
              ? *computed_css_style->text_attributes_->color
              : starlight::DefaultColor::DEFAULT_TEXT_COLOR);
    }
  }

  return base::String();
}

base::String ComputedCSSStyleCssTextHelper::BackgroundImageCSSText(
    starlight::ComputedCSSStyle* style, starlight::LayoutResultForRendering) {
  const auto& background = style->background_data_;
  if (!background || !background->image_data) {
    return BASE_STATIC_STRING(kDefaultBackgroundImage);
  }
  const auto& image = !background->image_data->raw_image.IsEmpty()
                          ? background->image_data->raw_image
                          : background->image_data->image;
  if (!image.IsArray() || image.Array()->size() == 0) {
    return BASE_STATIC_STRING(kDefaultBackgroundImage);
  }
  std::string result;
  if (!BackgroundImageToString(image, style, &result) || result.empty()) {
    return BASE_STATIC_STRING(kDefaultBackgroundImage);
  }
  return base::String(result);
}
base::String ComputedCSSStyleCssTextHelper::BackgroundColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->background_data_) {
    return Uint32ToRGBString(computed_css_style->background_data_->color);
  } else {
    return base::String();
  }
}

base::String ComputedCSSStyleCssTextHelper::BorderColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  base::Vector<base::String> border_colors;
  border_colors.reserve(4);
  for (auto border_color_id : kBorderColorIDs) {
    border_colors.emplace_back(
        ComputedCSSStyleCssTextHelper::GetComputedStyleByPropertyID(
            border_color_id, computed_css_style, ref_layout_result));
  }

  return ConcatStringsWithWhitespace(border_colors);
}

base::String ComputedCSSStyleCssTextHelper::BorderTopColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return Uint32ToRGBString(computed_css_style->layout_computed_style_
                                 .surround_data_.border_data_->color_top);
  }
  return Uint32ToRGBString(starlight::DefaultColor::DEFAULT_BORDER_COLOR);
}

base::String ComputedCSSStyleCssTextHelper::BorderRightColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return Uint32ToRGBString(computed_css_style->layout_computed_style_
                                 .surround_data_.border_data_->color_right);
  }
  return Uint32ToRGBString(starlight::DefaultColor::DEFAULT_BORDER_COLOR);
}

base::String ComputedCSSStyleCssTextHelper::BorderBottomColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return Uint32ToRGBString(computed_css_style->layout_computed_style_
                                 .surround_data_.border_data_->color_bottom);
  }
  return Uint32ToRGBString(starlight::DefaultColor::DEFAULT_BORDER_COLOR);
}

base::String ComputedCSSStyleCssTextHelper::BorderLeftColorCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return Uint32ToRGBString(computed_css_style->layout_computed_style_
                                 .surround_data_.border_data_->color_left);
  }
  return Uint32ToRGBString(starlight::DefaultColor::DEFAULT_BORDER_COLOR);
}

base::String ComputedCSSStyleCssTextHelper::LeftCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.offset_.X());
}

base::String ComputedCSSStyleCssTextHelper::TopCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.offset_.Y());
}

base::String ComputedCSSStyleCssTextHelper::BottomCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.offset_.Y() +
                            ref_layout_result.size_.height_);
}

base::String ComputedCSSStyleCssTextHelper::RightCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.offset_.X() +
                            ref_layout_result.size_.width_);
}

base::String ComputedCSSStyleCssTextHelper::WidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.size_.width_);
}

base::String ComputedCSSStyleCssTextHelper::HeightCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(ref_layout_result.size_.height_);
}

base::String ComputedCSSStyleCssTextHelper::TransformCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->transform_raw_) {
    auto transform_operations = transforms::ConvertToGfxTransformOperations(
        *(computed_css_style->transform_raw_), ref_layout_result.size_.width_,
        ref_layout_result.size_.height_);
    return transforms::ConvertToCSSText(
        transform_operations, ref_layout_result.size_.width_,
        ref_layout_result.size_.height_, layouts_unit_per_px_);
  } else {
    return base::String();
  }
}

base::String ComputedCSSStyleCssTextHelper::TransformOriginCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  const auto& origin =
      computed_css_style->transform_origin_
          ? *computed_css_style->transform_origin_
          : starlight::DefaultComputedStyle::DEFAULT_TRANSFORM_ORIGIN();
  base::Vector<base::String> tokens;
  tokens.reserve(2);
  tokens.emplace_back(FloatToPixelString(
      starlight::NLengthToLayoutUnit(
          origin.x, starlight::LayoutUnit(ref_layout_result.size_.width_))
          .ToFloat()));
  tokens.emplace_back(FloatToPixelString(
      starlight::NLengthToLayoutUnit(
          origin.y, starlight::LayoutUnit(ref_layout_result.size_.height_))
          .ToFloat()));
  return ConcatStringsWithWhitespace(tokens);
}

base::String ComputedCSSStyleCssTextHelper::OpacityCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return base::String(CSSDecoder::NumberToString(computed_css_style->opacity_));
}

base::String ComputedCSSStyleCssTextHelper::ZIndexCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->HasZIndex()) {
    return base::String(
        CSSDecoder::NumberToString(computed_css_style->GetZIndex()));
  }
  return BASE_STATIC_STRING(kDefaultZIndex);
}

base::String ComputedCSSStyleCssTextHelper::FilterCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (!computed_css_style->filter_.has_value()) {
    return BASE_STATIC_STRING(kDefaultFilter);
  }

  std::ostringstream filter_sstream;
  if (computed_css_style->filter_->type == starlight::FilterType::kBlur) {
    filter_sstream << "blur(";
    filter_sstream << FloatToPixelString(
                          starlight::NLengthToLayoutUnit(
                              computed_css_style->filter_->amount,
                              starlight::LayoutUnit::Indefinite())
                              .ToFloat())
                          .str();
    filter_sstream << ")";
  } else if (computed_css_style->filter_->type ==
             starlight::FilterType::kGrayscale) {
    filter_sstream << "grayscale(";
    filter_sstream << computed_css_style->filter_->amount.NumericLength()
                              .GetPercentagePart() /
                          100;
    filter_sstream << ")";
  } else {
    filter_sstream << "none";
  }

  return base::String(filter_sstream.str());
}

base::String ComputedCSSStyleCssTextHelper::DirectionCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return computed_css_style->GetDirection() == starlight::DirectionType::kRtl ||
                 computed_css_style->GetDirection() ==
                     starlight::DirectionType::kLynxRtl
             ? BASE_STATIC_STRING(kDirectionRtl)
             : BASE_STATIC_STRING(kDirectionLtr);
}

base::Vector<base::String>
ComputedCSSStyleCssTextHelper::ParseBackgroundPositionArray(
    starlight::ComputedCSSStyle* computed_css_style) {
  base::Vector<base::String> position_tokens;
  const auto& position =
      computed_css_style->background_data_->image_data->position;
  uint32_t token_count = static_cast<uint32_t>(position.size()) / 2;
  position_tokens.reserve(token_count);

  for (uint32_t idx = 0; idx < token_count; idx++) {
    base::Vector<base::String> tokens;
    const auto& x_length = position[idx * 2];
    const auto& y_length = position[idx * 2 + 1];

    if (x_length.IsUnit() || x_length.IsPercent()) {
      tokens.emplace_back(base::String(NumericLengthToString(
          x_length.NumericLength(), layouts_unit_per_px_)));
    } else {
      tokens.emplace_back(
          BASE_STATIC_STRING(kDefaultBackgroundPositionDimensionValue));
    }

    if (y_length.IsUnit() || y_length.IsPercent()) {
      tokens.emplace_back(base::String(NumericLengthToString(
          y_length.NumericLength(), layouts_unit_per_px_)));
    } else {
      tokens.emplace_back(
          BASE_STATIC_STRING(kDefaultBackgroundPositionDimensionValue));
    }

    position_tokens.emplace_back(ConcatStringsWithWhitespace(tokens));
  }

  return position_tokens;
}

base::String ComputedCSSStyleCssTextHelper::BackgroundPositionCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (!computed_css_style->background_data_.has_value() ||
      !computed_css_style->background_data_->image_data.has_value() ||
      computed_css_style->background_data_->image_data->image_count == 0) {
    return BASE_STATIC_STRING(kDefaultBackgroundPosition);
  }

  const auto& image_data = *computed_css_style->background_data_->image_data;
  auto image_count = image_data.image_count;

  if (image_data.position.empty()) {
    std::ostringstream position_stream;
    for (uint32_t idx = 0; idx < image_count; idx++) {
      position_stream << kDefaultBackgroundPosition;
      if (idx < image_count - 1) {
        position_stream << ", ";
      }
    }
    return base::String(position_stream.str());
  }

  auto position_tokens = ParseBackgroundPositionArray(computed_css_style);
  std::ostringstream position_stream;
  const size_t token_count = position_tokens.size();

  if (token_count == 0) {
    for (uint32_t idx = 0; idx < image_count; idx++) {
      position_stream << kDefaultBackgroundPosition;
      if (idx < image_count - 1) {
        position_stream << ", ";
      }
    }
  } else {
    for (uint32_t idx = 0; idx < image_count; idx++) {
      position_stream << position_tokens[idx % token_count].str();
      if (idx < image_count - 1) {
        position_stream << ", ";
      }
    }
  }

  return base::String(position_stream.str());
}

base::String ComputedCSSStyleCssTextHelper::PaddingCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  base::Vector<base::String> padding_tokens;
  padding_tokens.reserve(4);
  for (auto id : kPaddingsIDs) {
    padding_tokens.emplace_back(GetComputedStyleByPropertyID(
        id, computed_css_style, ref_layout_result));
  }
  return ConcatStringsWithWhitespace(padding_tokens);
}

base::String ComputedCSSStyleCssTextHelper::PaddingLeftCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.padding_[starlight::Direction::kLeft]);
}

base::String ComputedCSSStyleCssTextHelper::PaddingRightCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.padding_[starlight::Direction::kRight]);
}

base::String ComputedCSSStyleCssTextHelper::PaddingTopCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.padding_[starlight::Direction::kTop]);
}

base::String ComputedCSSStyleCssTextHelper::PaddingBottomCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.padding_[starlight::Direction::kBottom]);
}

base::String ComputedCSSStyleCssTextHelper::MarginCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  base::Vector<base::String> margin_tokens;
  margin_tokens.reserve(4);
  for (auto id : kMarginIDs) {
    margin_tokens.emplace_back(GetComputedStyleByPropertyID(
        id, computed_css_style, ref_layout_result));
  }
  return ConcatStringsWithWhitespace(margin_tokens);
}

base::String ComputedCSSStyleCssTextHelper::MarginTopCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.margin_[starlight::Direction::kTop]);
}

base::String ComputedCSSStyleCssTextHelper::MarginBottomCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.margin_[starlight::Direction::kBottom]);
}

base::String ComputedCSSStyleCssTextHelper::MarginLeftCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.margin_[starlight::Direction::kLeft]);
}

base::String ComputedCSSStyleCssTextHelper::MarginRightCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  return FloatToPixelString(
      ref_layout_result.margin_[starlight::Direction::kRight]);
}

base::String ComputedCSSStyleCssTextHelper::BorderWidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  base::Vector<base::String> border_width_tokens;
  border_width_tokens.reserve(4);
  for (auto id : kBorderWidthIDs) {
    border_width_tokens.emplace_back(GetComputedStyleByPropertyID(
        id, computed_css_style, ref_layout_result));
  }
  return ConcatStringsWithWhitespace(border_width_tokens);
}

base::String ComputedCSSStyleCssTextHelper::BorderLeftWidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return FloatToPixelString(computed_css_style->layout_computed_style_
                                  .surround_data_.border_data_->width_left);
  }
  return FloatToPixelString(GetDefaultBorderWidth(computed_css_style));
}

base::String ComputedCSSStyleCssTextHelper::BorderRightWidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return FloatToPixelString(computed_css_style->layout_computed_style_
                                  .surround_data_.border_data_->width_right);
  }
  return FloatToPixelString(GetDefaultBorderWidth(computed_css_style));
}

base::String ComputedCSSStyleCssTextHelper::BorderTopWidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return FloatToPixelString(computed_css_style->layout_computed_style_
                                  .surround_data_.border_data_->width_top);
  }
  return FloatToPixelString(GetDefaultBorderWidth(computed_css_style));
}

base::String ComputedCSSStyleCssTextHelper::BorderBottomWidthCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return FloatToPixelString(computed_css_style->layout_computed_style_
                                  .surround_data_.border_data_->width_bottom);
  }
  return FloatToPixelString(GetDefaultBorderWidth(computed_css_style));
}

base::String ComputedCSSStyleCssTextHelper::BorderRadiusCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  std::ostringstream border_radius_stream;
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    auto [top_left_rx, top_left_ry] = BorderRadiusPairCSSTextComponents(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_top_left,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_top_left,
        ref_layout_result);
    auto [top_right_rx, top_right_ry] = BorderRadiusPairCSSTextComponents(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_top_right,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_top_right,
        ref_layout_result);
    auto [bottom_right_rx, bottom_right_ry] = BorderRadiusPairCSSTextComponents(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_bottom_right,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_bottom_right,
        ref_layout_result);
    auto [bottom_left_rx, bottom_left_ry] = BorderRadiusPairCSSTextComponents(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_bottom_left,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_bottom_left,
        ref_layout_result);
    border_radius_stream << top_left_rx.str() << " " << top_right_rx.str()
                         << " " << bottom_right_rx.str() << " "
                         << bottom_left_rx.str() << " / " << top_left_ry.str()
                         << " " << top_right_ry.str() << " "
                         << bottom_right_ry.str() << " "
                         << bottom_left_ry.str();
  } else {
    border_radius_stream << "0px 0px 0px 0px / 0px 0px 0px 0px";
  }

  return border_radius_stream.str();
}

base::String ComputedCSSStyleCssTextHelper::BorderTopRightRadiusCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return BorderRadiusPairCSSText(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_top_right,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_top_right,
        ref_layout_result);
  }

  return BASE_STATIC_STRING(kDefaultBorderRadius);
}

base::String ComputedCSSStyleCssTextHelper::BorderTopLeftRadiusCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return BorderRadiusPairCSSText(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_top_left,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_top_left,
        ref_layout_result);
  }

  return BASE_STATIC_STRING(kDefaultBorderRadius);
}

base::String ComputedCSSStyleCssTextHelper::BorderBottomLeftRadiusCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return BorderRadiusPairCSSText(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_bottom_left,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_bottom_left,
        ref_layout_result);
  }

  return BASE_STATIC_STRING(kDefaultBorderRadius);
}

base::String ComputedCSSStyleCssTextHelper::BorderBottomRightRadiusCSSText(
    starlight::ComputedCSSStyle* computed_css_style,
    starlight::LayoutResultForRendering ref_layout_result) {
  if (computed_css_style->layout_computed_style_.surround_data_.border_data_
          .has_value()) {
    return BorderRadiusPairCSSText(
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_x_bottom_right,
        computed_css_style->layout_computed_style_.surround_data_.border_data_
            ->radius_y_bottom_right,
        ref_layout_result);
  }

  return BASE_STATIC_STRING(kDefaultBorderRadius);
}

base::String ComputedCSSStyleCssTextHelper::BorderRadiusPairCSSText(
    const starlight::NLength& rx, const starlight::NLength& ry,
    const starlight::LayoutResultForRendering& ref_layout_result) {
  base::Vector<base::String> tokens;
  tokens.reserve(2);
  auto [rx_str, ry_str] =
      BorderRadiusPairCSSTextComponents(rx, ry, ref_layout_result);
  tokens.emplace_back(rx_str);
  tokens.emplace_back(ry_str);
  return ConcatStringsWithWhitespace(tokens);
}

std::tuple<base::String, base::String>
ComputedCSSStyleCssTextHelper::BorderRadiusPairCSSTextComponents(
    const starlight::NLength& rx, const starlight::NLength& ry,
    const starlight::LayoutResultForRendering& ref_layout_result) {
  return std::make_tuple(
      FloatToPixelString(
          starlight::NLengthToLayoutUnit(
              rx, starlight::LayoutUnit(ref_layout_result.size_.width_))
              .ToFloat()),
      FloatToPixelString(
          starlight::NLengthToLayoutUnit(
              ry, starlight::LayoutUnit(ref_layout_result.size_.height_))
              .ToFloat()));
}

base::String ComputedCSSStyleCssTextHelper::FloatToPixelString(float value) {
  std::string num_value =
      CSSDecoder::NumberToString(value / layouts_unit_per_px_);

  return base::String(num_value + "px");
}

base::String ComputedCSSStyleCssTextHelper::Uint32ToRGBString(
    uint32_t color_value) {
  std::string result;
  result.reserve(24);
  uint32_t alpha = (color_value >> 24) & 0xFF;
  uint32_t red = (color_value >> 16) & 0xFF;
  uint32_t green = (color_value >> 8) & 0xFF;
  uint32_t blue = color_value & 0xFF;

  if (alpha != 255) {
    result += "argb(";
  } else {
    result += "rgb(";
  }
  result += std::to_string(red);
  result += ", ";
  result += std::to_string(green);
  result += ", ";
  result += std::to_string(blue);
  if (alpha != 255) {
    result += ", ";
    result += std::to_string(alpha / 255);
  }
  result += ')';
  return base::String(result);
}

base::String ComputedCSSStyleCssTextHelper::ConcatStringsWithWhitespace(
    const base::Vector<base::String>& strings) {
  if (strings.empty()) {
    return base::String();
  }
  if (strings.size() == 1) {
    return strings[0];
  }
  size_t total_length = 0;
  for (const auto& str : strings) {
    total_length += str.length();
  }
  total_length += strings.size() - 1;
  std::string result;
  result.reserve(total_length);
  for (size_t i = 0; i < strings.size(); ++i) {
    if (i > 0) {
      result += ' ';
    }
    result += strings[i].str();
  }
  return base::String(result);
}

float ComputedCSSStyleCssTextHelper::GetDefaultBorderWidth(
    starlight::ComputedCSSStyle* computed_css_style) {
  const float default_width =
      computed_css_style->css_align_with_legacy_w3c_
          ? starlight::DefaultLayoutStyle::W3C_DEFAULT_BORDER
          : starlight::DefaultLayoutStyle::SL_DEFAULT_BORDER;
  return default_width * layouts_unit_per_px_;
}

}  // namespace tasm
}  // namespace lynx

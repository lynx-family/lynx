// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/painter/gradient.h"

#include <cmath>
#include <optional>
#include <string>

#include "clay/fml/logging.h"
#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/painter/gradient_factory.h"

namespace clay {

namespace utils = attribute_utils;

namespace {
bool ReadStops(const Value::Array& colors, const Value::Array& positions,
               bool conic, Gradient::ColorAndStops& stops) {
  FML_DCHECK(positions.empty() || positions.size() == colors.size());
  const bool doubled = conic && !positions.empty();
  const size_t count = colors.size() * (doubled ? 2 : 1);
  if (count < 2) {
    return false;
  }
  // Flat conic positions historically leave the second half transparent.
  stops.assign(count, {{0.f, GradientPositionType::kPercent}, Color(0u)});
  const bool pairs = doubled && positions.front().IsArray();
  if (pairs) {
    for (size_t i = 0; i < colors.size(); ++i) {
      const auto color = utils::GetUint(colors[i]);
      stops[2 * i].second = stops[2 * i + 1].second = Color(color);
    }
  } else {
    for (size_t i = 0; i < colors.size(); ++i) {
      stops[i].second = Color(utils::GetUint(colors[i]));
    }
  }
  if (positions.size() != colors.size()) {
    const float step = 1.f / (count - 1);
    float at = 0.f;
    for (auto& stop : stops) {
      stop.first = {at, GradientPositionType::kPercent};
      at += step;
    }
    stops.back().first.value = 1.f;
  } else if (pairs) {
    for (size_t i = 0; i < positions.size(); ++i) {
      const auto& angles = utils::GetArray(positions[i]);
      FML_DCHECK(angles.size() == 2);
      for (size_t j = 0; j < 2; ++j) {
        stops[2 * i + j].first = {
            static_cast<float>(utils::GetDouble(angles[j])),
            GradientPositionType::kNumber};
      }
    }
  } else {
    for (size_t i = 0; i < positions.size(); ++i) {
      stops[i].first = {static_cast<float>(utils::GetNum(positions[i]) / 100),
                        GradientPositionType::kPercent};
    }
  }
  return true;
}

}  // namespace

Gradient::Gradient() : type_(GradientType::kNotSet) {}

// static
std::optional<Gradient> Gradient::CreateLinear(
    const clay::Value::Array& linear_array) {
  FML_DCHECK(linear_array.size() > 0);
  std::optional<Gradient> result(std::in_place);
  if (!ReadStops(utils::GetArray(linear_array[1]),
                 utils::GetArray(linear_array[2]), false,
                 result->position_colors_)) {
    return std::nullopt;
  }
  result->type_ = GradientType::kLinear;
  result->angle_ = utils::GetDouble(linear_array[0]) / 180.0 * M_PI;
  result->direction_ =
      linear_array.size() > 3
          ? static_cast<LinearGradientDirection>(utils::GetInt(linear_array[3]))
          : LinearGradientDirection::kAngle;
  return result;
}

// static
std::optional<Gradient> Gradient::CreateRadial(
    const clay::Value::Array& radial_array) {
  FML_DCHECK(radial_array.size() > 0);
  std::optional<Gradient> result(std::in_place);
  if (!ReadStops(utils::GetArray(radial_array[1]),
                 utils::GetArray(radial_array[2]), false,
                 result->position_colors_)) {
    return std::nullopt;
  }
  result->type_ = GradientType::kRadial;
  auto& shape_size_position = utils::GetArray(radial_array[0]);
  // shape type and size:
  result->radial_shape_ =
      static_cast<RadialShapeType>(utils::GetInt(shape_size_position[0]));
  result->extent_ =
      static_cast<RadialGradientExtent>(utils::GetInt(shape_size_position[1]));
  // [x-position-type, x-position, y-position-type y-position]:
  result->center_.center_x =
      static_cast<RadialCenterType>(utils::GetInt(shape_size_position[2]));
  result->center_.center_x_value =
      static_cast<float>(utils::GetDouble(shape_size_position[3]));
  result->center_.center_y =
      static_cast<RadialCenterType>(utils::GetInt(shape_size_position[4]));
  result->center_.center_y_value =
      static_cast<float>(utils::GetDouble(shape_size_position[5]));
  // For length value: [x_pattern, x_value, y_pattern, y_value]
  if (result->extent_ == RadialGradientExtent::kLength) {
    result->length_x_.value =
        static_cast<float>(utils::GetDouble(shape_size_position[10]));
    result->length_x_.type =
        static_cast<GradientLengthType>(utils::GetInt(shape_size_position[11]));
    result->length_y_.value =
        static_cast<float>(utils::GetDouble(shape_size_position[12]));
    result->length_y_.type =
        static_cast<GradientLengthType>(utils::GetInt(shape_size_position[13]));
  }
  return result;
}

/**
 parameter convention is as following
 [
   start_angle,
   [x, x_is_percent, y, y_is_percent],
   [color, color, ...],
   [[start_angle, end_angle], [start_angle, end_angle], ...] // default
   [pos, pos, ...] // lynx
 ]
 */
// static
std::optional<Gradient> Gradient::CreateConic(
    const clay::Value::Array& conic_array) {
  FML_DCHECK(conic_array.size() > 0);
  std::optional<Gradient> result(std::in_place);
  if (!ReadStops(utils::GetArray(conic_array[2]),
                 utils::GetArray(conic_array[3]), true,
                 result->position_colors_)) {
    return std::nullopt;
  }
  result->type_ = GradientType::kConic;
  result->start_angle_ = utils::GetDouble(conic_array[0]);
  result->end_angle_ = 360.f;
  auto& center_array = utils::GetArray(conic_array[1]);
  auto center = [&](size_t i) {
    return GradientPosition{
        static_cast<float>(utils::GetDouble(center_array[i])),
        utils::GetInt(center_array[i + 1]) ? GradientPositionType::kPercent
                                           : GradientPositionType::kNumber};
  };
  result->conic_center_x_ = center(0);
  result->conic_center_y_ = center(2);
  return result;
}

// static
std::optional<Gradient> Gradient::Create(std::string raw_data) {
  return GradientFactory::Create(std::move(raw_data));
}

// static
std::optional<Gradient> Gradient::CreateLinear(
    const ClayLinearGradient& gradient_data) {
  return GradientFactory::CreateLinear(gradient_data);
}

// static
std::optional<Gradient> Gradient::CreateRadial(
    const ClayRadialGradient& gradient_data) {
  return GradientFactory::CreateRadial(gradient_data);
}

// static
std::optional<Gradient> Gradient::CreateConic(
    const ClayConicGradient& gradient_data) {
  return GradientFactory::CreateConic(gradient_data);
}

bool Gradient::operator==(const Gradient& oth) const {
  return raw_data_ == oth.raw_data_;
}

bool Gradient::operator!=(const Gradient& oth) const {
  return raw_data_ != oth.raw_data_;
}

}  // namespace clay

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/renderer/css/css_utils.h"

#include <algorithm>
#include <cmath>

#include "base/include/string/string_utils.h"
#include "base/include/vector.h"

namespace lynx {
namespace tasm {
namespace {

using vec2 = std::pair<float, float>;

// Compute the radius to the closest/farthest side (depending on the compare
// functor).
vec2 RadiusToSide(float px, float py, float sx, float sy,
                  RadialGradientShapeType shape,
                  bool (*compare)(float, float)) {
  float dx1 = fabs(px);
  float dy1 = fabs(py);
  float dx2 = fabs(px - sx);
  float dy2 = fabs(py - sy);

  float dx = compare(dx1, dx2) ? dx1 : dx2;
  float dy = compare(dy1, dy2) ? dy1 : dy2;

  if (shape == RadialGradientShapeType::kCircle)
    return compare(dx, dy) ? vec2(dx, dx) : vec2(dy, dy);

  return vec2(dx, dy);
}

// Compute the radius of an ellipse
inline vec2 EllipseRadius(float offset_x, float offset_y, float aspect_ratio) {
  // If the aspect_ratio is 0 or infinite, the ellipse is completely flat.
  if (aspect_ratio == 0 || std::isinf(aspect_ratio) ||
      std::isnan(aspect_ratio)) {
    return vec2(0, 0);
  }

  float a = sqrtf(offset_x * offset_x +
                  offset_y * offset_y * aspect_ratio * aspect_ratio);
  return vec2(a, a / aspect_ratio);
}

// Compute the radius to the closest/farthest corner (depending on the compare
// functor).
vec2 RadiusToCorner(float px, float py, float sx, float sy,
                    RadialGradientShapeType shape,
                    bool (*compare)(float, float)) {
  vec2 corners[] = {{0.f, 0.f}, {sx, 0}, {sx, sy}, {0, sy}};

  unsigned corner_index = 0;
  float distance = hypotf(px - corners[corner_index].first,
                          py - corners[corner_index].second);
  for (unsigned i = 1; i < std::size(corners); ++i) {
    float new_distance = hypotf(px - corners[i].first, py - corners[i].second);
    if (compare(new_distance, distance)) {
      corner_index = i;
      distance = new_distance;
    }
  }

  if (shape == RadialGradientShapeType::kCircle) {
    return vec2(distance, distance);
  }

  // If the end shape is an ellipse, the gradient-shape has the same ratio of
  // width to height that it would if closest-side or farthest-side were
  // specified, as appropriate.
  const vec2 side_radius =
      RadiusToSide(px, py, sx, sy, RadialGradientShapeType::kEllipse, compare);

  return EllipseRadius(corners[corner_index].first - px,
                       corners[corner_index].second - py,
                       side_radius.first / side_radius.second);
}
}  // namespace

vec2 GetRadialGradientRadius(RadialGradientShapeType shape,
                             RadialGradientSizeType shape_size, float cx,
                             float cy, float sx, float sy) {
  vec2 radius = {0, 0};
  switch (shape_size) {
    case RadialGradientSizeType::kClosestSide:
      radius = RadiusToSide(cx, cy, sx, sy, shape,
                            [](float a, float b) { return a < b; });
      break;
    case RadialGradientSizeType::kClosestCorner:
      radius = RadiusToCorner(cx, cy, sx, sy, shape,
                              [](float a, float b) { return a < b; });
      break;
    case RadialGradientSizeType::kFarthestSide:
      radius = RadiusToSide(cx, cy, sx, sy, shape,
                            [](float a, float b) { return a > b; });
      break;
    case RadialGradientSizeType::kFarthestCorner:
      radius = RadiusToCorner(cx, cy, sx, sy, shape,
                              [](float a, float b) { return a > b; });
      break;
    default:
      break;
  }
  return radius;
}

bool NormalizeGradientTransparentStops(const uint32_t* colors,
                                       const float* positions, size_t count,
                                       base::Vector<uint32_t>& out_colors,
                                       base::Vector<float>& out_positions) {
  if (colors == nullptr || count < 2) {
    return false;
  }

  bool has_transparent = false;
  for (size_t i = 0; i < count; ++i) {
    if ((colors[i] & 0xFF000000u) == 0u) {
      has_transparent = true;
      break;
    }
  }
  if (!has_transparent) {
    return false;
  }

  out_colors.resize<false>(count * 2);
  out_positions.resize<false>(count * 2);
  bool has_positions = false;
  const size_t out_count = LynxNormalizeGradientTransparentStops(
      colors, positions, count, out_colors.data(), out_positions.data(),
      &has_positions);
  if (out_count == 0) {
    out_colors.clear();
    out_positions.clear();
    return false;
  }
  out_colors.resize<false>(out_count);
  out_positions.resize<false>(has_positions ? out_count : 0);
  return true;
}

bool ParseStyleDeclarationList(const char* content, uint32_t content_length,
                               DeclarationListConsumeFunction consume_func) {
  uint32_t current{0};
  const char kLeftBracket = '(';
  const char kRightBracket = ')';
  const char kSemiColon = ';';
  const char kColon = ':';
  const char kWhiteSpace = ' ';

  while (current < content_length) {
    // key
    while (current < content_length) {
      char c = content[current];
      if (c != kSemiColon && c != kWhiteSpace) {
        break;
      }
      current++;
    }

    auto key_start = current;
    auto key_end = key_start;

    //':', advance to colon or whitespace or semicolon(bad case)
    while (current < content_length) {
      char c = content[current];
      if ((c == kColon || c == kWhiteSpace || c == kSemiColon)) {
        if (key_end == key_start) {
          key_end = current;
        }
        if (c != kWhiteSpace) {
          break;
        }
      }
      current++;
    }

    //
    if (content[current] != kColon) {
      // a bad case like: "background;red;width:1px"
      continue;
    }

    // Advance ':'
    current++;

    // value
    // skip whitespace after ':', for example: "background: red"
    auto value_start = 0;

    while (current < content_length) {
      char c = content[current];
      if (value_start == 0 && c != kWhiteSpace) {
        value_start = current;
      }

      // handle '('
      if (c == kLeftBracket) {
        base::InlineStack<char, 16> brackets;
        brackets.push(kLeftBracket);
        current++;
        while (current < content_length && !brackets.empty()) {
          if (content[current] == kLeftBracket) {
            brackets.push(kLeftBracket);
          }
          if (content[current] == kRightBracket) {
            brackets.pop();
          }
          if (brackets.empty()) {
            break;
          }
          current++;
        }
        if (!brackets.empty()) {
          return false;
        }

        continue;
      }

      // handle '\'', '\"'
      if (c == '\'' || c == '\"') {
        char boundary = c;
        current++;
        while (current < content_length && content[current] != boundary) {
          current++;
        }

        if (current >= content_length) {
          // Unterminated string without `'` at end , like 'xxxxx
          return false;
        } else if (content[current] == boundary) {
          // content[current] == boundary,just skip the end boundary,like `'`
          current++;
        }
        continue;
      }

      // end of semicolon
      if (c == kSemiColon) {
        break;
      }
      current++;
    }

    auto value_end = current;

    if (key_end < content_length && value_end <= content_length) {
      const char* stripped_value_start;
      uint32_t stripped_value_length;
      bool important =
          StripImportant(content + value_start, value_end - value_start,
                         &stripped_value_start, &stripped_value_length);
      consume_func(content + key_start, key_end - key_start,
                   stripped_value_start, stripped_value_length, important);
    }
  }
  return true;
}

ClassList SplitClasses(const char* content, size_t length) {
  size_t i = 0, len = length, start = i;
  ClassList output;
  while (i < len) {
    char current_char = content[i];
    if (base::IsHTMLSpace(current_char) && start == i) {
      i++;
      start = i;
      // skip whitespace
      continue;
    }

    size_t end = 0;
    if (base::IsHTMLSpace(current_char)) {
      end = i;
    } else if (i == len - 1) {
      // end of the string
      end = len;
    }

    if (end > start) {
      output.emplace_back(content + start, end - start);
      start = i + 1;
    }
    i++;
  }
  return output;
}

bool StripImportant(const char* value, uint32_t value_length,
                    const char** out_value_start, uint32_t* out_value_length) {
  constexpr char kImportant[] = "important";
  constexpr uint32_t kImportantLen = sizeof(kImportant) - 1;

  *out_value_start = value;
  *out_value_length = value_length;

  if (value_length == 0) {
    return false;
  }

  // Trim trailing whitespace
  uint32_t end = value_length;
  while (end > 0 && base::IsHTMLSpace(value[end - 1])) {
    --end;
  }

  if (end < kImportantLen + 1) {  // need at least "!important" (1 + 9)
    if (end == 0) {
      *out_value_length = 0;
    }
    return false;
  }

  // Fast path: check last kImportantLen chars case-insensitively for
  // "important" Using |0x20 trick for ASCII caseless compare (CSS identifiers
  // are ASCII).
  for (uint32_t i = 0; i < kImportantLen; ++i) {
    if (static_cast<char>(value[end - kImportantLen + i] | 0x20) !=
        kImportant[i]) {
      return false;
    }
  }

  uint32_t bang_pos = end - kImportantLen;
  // Skip whitespace before "important"
  while (bang_pos > 0 && base::IsHTMLSpace(value[bang_pos - 1])) {
    --bang_pos;
  }

  if (bang_pos == 0 || value[bang_pos - 1] != '!') {
    return false;
  }

  // Trim whitespace before '!'
  uint32_t value_end = bang_pos - 1;
  while (value_end > 0 && base::IsHTMLSpace(value[value_end - 1])) {
    --value_end;
  }

  if (value_end == 0) {
    return false;
  }

  *out_value_length = value_end;
  return true;
}

}  // namespace tasm
}  // namespace lynx

extern "C" size_t LynxNormalizeGradientTransparentStops(
    const uint32_t* colors, const float* positions, size_t count,
    uint32_t* out_colors, float* out_positions, bool* out_has_positions) {
  if (colors == nullptr || out_colors == nullptr || count < 2) {
    return 0;
  }

  constexpr uint32_t kAlphaMask = 0xFF000000u;
  constexpr uint32_t kRgbMask = 0x00FFFFFFu;

  bool has_transparent = false;
  for (size_t i = 0; i < count; ++i) {
    if ((colors[i] & kAlphaMask) == 0u) {
      has_transparent = true;
      break;
    }
  }
  if (!has_transparent) {
    return 0;
  }

  auto raw_pos = [positions, count](size_t idx) -> float {
    if (positions != nullptr) {
      return positions[idx];
    }
    return idx == count - 1
               ? 1.0f
               : static_cast<float>(idx) / static_cast<float>(count - 1);
  };

  size_t out_count = 0;
  bool modified = false;
  bool did_split = false;
  float prev_pos = 0.0f;

  for (size_t i = 0; i < count; ++i) {
    const uint32_t color = colors[i];
    float pos = raw_pos(i);
    if (i > 0 && pos < prev_pos) {
      pos = prev_pos;
    }

    uint32_t out_color = color;
    if ((color & kAlphaMask) == 0u) {
      const bool has_left = i > 0 && (colors[i - 1] & kAlphaMask) != 0u;
      const bool has_right =
          i + 1 < count && (colors[i + 1] & kAlphaMask) != 0u;
      const uint32_t left_rgb = has_left ? (colors[i - 1] & kRgbMask) : 0u;
      const uint32_t right_rgb = has_right ? (colors[i + 1] & kRgbMask) : 0u;

      if (has_left && has_right) {
        const bool left_active = pos > prev_pos;
        const bool right_active = raw_pos(i + 1) > pos;
        if (left_active && right_active && left_rgb != right_rgb) {
          out_colors[out_count] = left_rgb;
          if (out_positions != nullptr) {
            out_positions[out_count] = pos;
          }
          ++out_count;
          out_color = right_rgb;
          modified = true;
          did_split = true;
        } else if (left_active) {
          out_color = left_rgb;
        } else if (right_active) {
          out_color = right_rgb;
        }
      } else if (has_left) {
        out_color = left_rgb;
      } else if (has_right) {
        out_color = right_rgb;
      }
      if (out_color != color) {
        modified = true;
      }
    }

    out_colors[out_count] = out_color;
    if (out_positions != nullptr) {
      out_positions[out_count] = pos;
    }
    ++out_count;
    prev_pos = pos;
  }

  if (!modified) {
    return 0;
  }
  if (out_has_positions != nullptr) {
    *out_has_positions = (positions != nullptr) || did_split;
  }
  return out_count;
}

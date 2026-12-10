// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_TEXT_AUTO_FONT_SIZE_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_TEXT_AUTO_FONT_SIZE_H_

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include "base/include/float_comparison.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/paragraph_harmony.h"

namespace lynx {
namespace tasm {
namespace harmony {

struct AutoFontSize {
  float min_size;
  float max_size;
  float step;
};

inline bool FitsAutoFontSize(ParagraphHarmony& paragraph, float max_width,
                             float max_height) {
  float width = paragraph.GetLongestLine();
  if (paragraph.GetLineCount() > 0) {
    width = std::max(width, paragraph.GetLineWidth(0) + paragraph.GetIndent());
  }
  return !paragraph.DidExceedMaxLines() &&
         !base::FloatsLarger(width, max_width) &&
         !base::FloatsLarger(paragraph.GetHeight(), max_height);
}

template <typename Layout>
std::optional<float> ResolveAutoFontSize(AutoFontSize options,
                                         float original_size,
                                         ParagraphHarmony& original,
                                         float max_width, float max_height,
                                         float line_height, Layout layout) {
  if (!std::isfinite(original_size) || original_size <= 0.f ||
      !std::isfinite(max_width)) {
    return std::nullopt;
  }
  if (base::FloatsLarger(line_height, max_height) &&
      !original.DidExceedMaxLines()) {
    return std::nullopt;
  }

  float min_size =
      std::isfinite(options.min_size) ? std::max(0.f, options.min_size) : 0.f;
  float max_size =
      std::isfinite(options.max_size) ? std::max(0.f, options.max_size) : 0.f;
  if (max_size > 0.f && min_size > max_size) {
    std::swap(min_size, max_size);
  }
  const bool grow = FitsAutoFontSize(original, max_width, max_height);
  const float bound = grow ? max_size : min_size;
  const double room = grow ? static_cast<double>(bound) - original_size
                           : static_cast<double>(original_size) - bound;
  double step =
      std::isfinite(options.step) && options.step > 0.f ? options.step : 1.f;
  // Steps below float precision cannot produce distinct native font sizes.
  step = std::max(step, static_cast<double>(std::max(original_size, bound)) *
                            std::numeric_limits<float>::epsilon());
  if (room <= 0.0) {
    return std::nullopt;
  }

  const auto candidate_at = [&](int32_t index) {
    const double delta = index * step;
    return grow ? original_size + delta : original_size - delta;
  };
  int32_t low = 1;
  int32_t high = static_cast<int32_t>(room / step);
  // The native font size is rounded to float. Include the next step if it
  // rounds to a size within the configured bound.
  const double next_size = candidate_at(high + 1);
  if (next_size <= std::numeric_limits<float>::max()) {
    const float next_candidate = static_cast<float>(next_size);
    if (grow ? next_candidate <= bound : next_candidate >= bound) {
      ++high;
    }
  }
  if (!grow && candidate_at(high) <= 0.f) {
    --high;
  }
  // Binary search assumes that fitting sizes occupy the smaller end of the
  // step grid. Keep the smallest candidate when every size overflows.
  float result = grow || high == 0 ? original_size
                                   : static_cast<float>(candidate_at(high));
  while (low <= high) {
    const int32_t middle = low + (high - low) / 2;
    const float candidate = static_cast<float>(candidate_at(middle));
    auto paragraph = layout(candidate);
    if (!paragraph || !paragraph->GetRawStruct()) {
      return std::nullopt;
    }
    const bool fits = FitsAutoFontSize(*paragraph, max_width, max_height);
    if (fits) {
      result = candidate;
    }
    if (fits == grow) {
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return result == original_size ? std::nullopt : std::optional<float>(result);
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_TEXT_AUTO_FONT_SIZE_H_

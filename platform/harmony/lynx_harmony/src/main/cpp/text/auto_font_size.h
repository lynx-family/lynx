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
#include <vector>

#include "base/include/float_comparison.h"
#include "base/include/vector.h"
#include "core/renderer/css/text_attributes.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/paragraph_harmony.h"

namespace lynx {
namespace tasm {
namespace harmony {

struct AutoFontSize {
  float min_size;
  float max_size;
  float step;
};

using AutoFontSizePresets = base::InlineVector<float, 6>;

struct AutoFontSizeRules {
  const AutoFontSizePresets* presets;
  const std::vector<starlight::AutoFontSizeLineRange>* line_ranges;
  float density;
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
                                         AutoFontSizeRules rules,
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

  const auto fits = [&](ParagraphHarmony& paragraph) {
    return FitsAutoFontSize(paragraph, max_width, max_height);
  };

  if ((rules.line_ranges && !rules.line_ranges->empty()) ||
      (rules.presets && !rules.presets->empty())) {
    const auto find_largest =
        [&](int32_t first, int32_t last, const auto& size_at, float fallback,
            uint32_t min_lines, uint32_t max_lines) -> std::optional<float> {
      float result = fallback;
      while (first <= last) {
        const int32_t middle = first + (last - first) / 2;
        const float size = size_at(middle);
        auto trial = size == original_size ? nullptr : layout(size);
        if (size != original_size && (!trial || !trial->GetRawStruct())) {
          return std::nullopt;
        }
        auto& paragraph = trial ? *trial : original;
        const uint32_t lines = paragraph.GetLineCount();
        if (lines <= max_lines && fits(paragraph)) {
          // Too few lines can become valid at a larger size.
          if (lines >= min_lines) {
            result = size;
          }
          first = middle + 1;
        } else {
          last = middle - 1;
        }
      }
      return result == original_size ? std::nullopt
                                     : std::optional<float>(result);
    };

    if (rules.line_ranges && !rules.line_ranges->empty()) {
      const auto lines = original.GetLineCount();
      const auto& ranges = *rules.line_ranges;
      const auto range = std::find_if(
          ranges.begin(), ranges.end(), [lines](const auto& entry) {
            return lines >= static_cast<uint32_t>(entry.start_line) &&
                   lines <= static_cast<uint32_t>(entry.end_line);
          });
      if (range == ranges.end()) {
        return std::nullopt;
      }
      const float min = std::max(0.f, range->min_size * rules.density);
      const float max = range->max_size * rules.density;
      if (!std::isfinite(min) || !std::isfinite(max) || max <= 0.f) {
        return std::nullopt;
      }
      // A single-size rule specifies an exact size even when it falls between
      // two steps from the original size.
      if (min == max) {
        return find_largest(
            0, 0, [min](int32_t) { return min; }, original_size,
            range->start_line, range->end_line);
      }
      const double step = std::max(
          std::isfinite(options.step) && options.step > 0.f ? options.step
                                                            : 1.f,
          std::max(original_size, max) * std::numeric_limits<float>::epsilon());
      const auto size_at = [&](int32_t index) {
        return static_cast<float>(original_size + index * step);
      };
      int32_t first = static_cast<int32_t>(
          std::ceil((static_cast<double>(min) - original_size) / step));
      int32_t last = static_cast<int32_t>(
          std::floor((static_cast<double>(max) - original_size) / step));
      // Native font sizes are rounded to float before measurement.
      if (size_at(first - 1) >= min) {
        --first;
      }
      if (size_at(first) <= 0.f) {
        ++first;
      }
      if (size_at(last + 1) <= max) {
        ++last;
      }
      return find_largest(first, last, size_at, original_size,
                          range->start_line, range->end_line);
    }

    const bool original_fits = fits(original);
    AutoFontSizePresets candidates;
    for (const float preset : *rules.presets) {
      const float size = preset * rules.density;
      if (std::isfinite(size) && size > 0.f &&
          (!original_fits || size > original_size)) {
        candidates.push_back(size);
      }
    }
    if (candidates.empty()) {
      return std::nullopt;
    }
    std::sort(candidates.begin(), candidates.end());
    // Preserve best-effort shrinking if none of the presets can fit.
    const float fallback = original_fits
                               ? original_size
                               : std::min(original_size, candidates.front());
    return find_largest(
        0, static_cast<int32_t>(candidates.size()) - 1,
        [&](int32_t index) { return candidates[index]; }, fallback, 0,
        std::numeric_limits<uint32_t>::max());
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

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_CSS_CSS_UTILS_H_
#define CORE_RENDERER_CSS_CSS_UTILS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <string>
#include <utility>

#include "base/include/closure.h"
#include "base/include/vector.h"
#include "core/base/lynx_export.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/utils/base/base_def.h"

extern "C" {
#endif

// Normalizes zero-alpha gradient stops (such as `transparent` = rgba(0,0,0,0))
// so straight-alpha gradient renderers match W3C premultiplied sRGBA
// interpolation. `out_colors` and `out_positions` (when non-null) must each
// have capacity for at least `count * 2` elements. Returns the number of
// normalized stops written (> 0) if normalization was applied, or 0 if no
// changes are needed.
size_t LynxNormalizeGradientTransparentStops(const uint32_t* colors,
                                             const float* positions,
                                             size_t count, uint32_t* out_colors,
                                             float* out_positions,
                                             bool* out_has_positions);

#ifdef __cplusplus
}  // extern "C"

namespace lynx {
namespace tasm {

using RadialGradientSizeType = starlight::RadialGradientSizeType;
using RadialGradientShapeType = starlight::RadialGradientShapeType;
using DeclarationListConsumeFunction =
    base::MoveOnlyClosure<void, const char* /*key_start*/,
                          uint32_t /* key_length*/, const char* /*value_start*/,
                          uint32_t /*value_length*/, bool /*important*/>;

// Strips trailing "!important" (CSS case-insensitive, optional whitespace).
// Returns true if "!important" was found and removed.
// out_value_start/out_value_length point to the trimmed value without
// !important.
LYNX_EXPORT_FOR_DEVTOOL bool StripImportant(const char* value,
                                            uint32_t value_length,
                                            const char** out_value_start,
                                            uint32_t* out_value_length);

inline std::string MaybeStripImportant(const std::string& value) {
  const char* start;
  uint32_t len;
  if (StripImportant(value.c_str(), static_cast<uint32_t>(value.length()),
                     &start, &len)) {
    return std::string(start, len);
  }
  return value;
}

inline std::string_view MaybeStripImportantAsView(const std::string& value) {
  const char* start;
  uint32_t len;
  if (StripImportant(value.c_str(), static_cast<uint32_t>(value.length()),
                     &start, &len)) {
    return std::string_view(start, len);
  }
  return std::string_view(value);
}

std::pair<float, float> GetRadialGradientRadius(
    RadialGradientShapeType shape, RadialGradientSizeType shape_size, float cx,
    float cy, float sx, float sy);

// Normalizes zero-alpha gradient stops (such as `transparent` = rgba(0,0,0,0))
// so straight-alpha gradient renderers match W3C premultiplied sRGBA
// interpolation. Returns true if `out_colors` (and optionally `out_positions`)
// should be used instead of the original arrays; returns false if no changes
// are needed.
bool NormalizeGradientTransparentStops(const uint32_t* colors,
                                       const float* positions, size_t count,
                                       base::Vector<uint32_t>& out_colors,
                                       base::Vector<float>& out_positions);

LYNX_EXPORT_FOR_DEVTOOL bool ParseStyleDeclarationList(
    const char* content, uint32_t content_length,
    DeclarationListConsumeFunction consume_func);

ClassList SplitClasses(const char* content, size_t length);

}  // namespace tasm
}  // namespace lynx
#endif  // __cplusplus

#endif  // CORE_RENDERER_CSS_CSS_UTILS_H_

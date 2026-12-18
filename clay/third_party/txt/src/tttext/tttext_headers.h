// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_

#include <cmath>
#include <memory>
#include <optional>
#include <string>

#include <textra/textra.h>
#include <textra/textra_font_descriptor.h>
#include "build/build_config.h"
#include "clay/fml/logging.h"

namespace txt {

inline bool CheckTTText(textra_status_t status) {
  if (status == TEXTRA_STATUS_OK)
    return true;
  FML_LOG(ERROR) << "Text C API failed, status=" << status;
  return false;
}

template <typename FindMetrics>
std::optional<textra_font_metrics_t> FindTTTextFontMetrics(
    const textra_style_t* style,
    bool allow_implicit_family,
    FindMetrics find_metrics) {
  float size = 0;
  if (!CheckTTText(textra_style_get_text_size(style, &size)) ||
      !std::isfinite(size) || size <= 0) {
    return std::nullopt;
  }

  textra_font_descriptor_t* raw_descriptor = nullptr;
  if (!CheckTTText(textra_style_get_font_descriptor(style, &raw_descriptor)))
    return std::nullopt;
  std::unique_ptr<textra_font_descriptor_t,
                  decltype(&textra_font_descriptor_destroy)>
      descriptor(raw_descriptor, textra_font_descriptor_destroy);

  textra_typeface_t* raw_typeface = nullptr;
  if (!CheckTTText(
          textra_font_descriptor_get_typeface(descriptor.get(), &raw_typeface)))
    return std::nullopt;
  if (raw_typeface) {
    std::unique_ptr<textra_typeface_t, decltype(&textra_typeface_unref)>
        typeface(raw_typeface, textra_typeface_unref);
    std::unique_ptr<textra_font_t, decltype(&textra_font_unref)> font(
        textra_font_create(typeface.get(), size), textra_font_unref);
    if (const auto* metrics = textra_font_get_metrics(font.get()))
      return *metrics;
    return std::nullopt;
  }

  textra_font_style_t style_descriptor{};
  uint32_t count = 0;
  if (!CheckTTText(textra_font_descriptor_get_font_style(descriptor.get(),
                                                         &style_descriptor)) ||
      !CheckTTText(
          textra_font_descriptor_get_family_count(descriptor.get(), &count))) {
    return std::nullopt;
  }

  // Placeholders can use a default font without an explicit family. A run
  // needs a typeface or a family before we can report its metrics.
  if (!count && !allow_implicit_family)
    return std::nullopt;

  for (uint32_t index = 0; index < count; ++index) {
    uint32_t length = 0;
    textra_bool_t literal = TEXTRA_FALSE;
    if (!CheckTTText(textra_font_descriptor_copy_family(
            descriptor.get(), index, nullptr, 0, &length, &literal)))
      return std::nullopt;
    std::string family(length, '\0');
    if (!CheckTTText(textra_font_descriptor_copy_family(
            descriptor.get(), index, family.data(), length, &length, &literal)))
      return std::nullopt;
    if (auto metrics = find_metrics(family.c_str(), size, style_descriptor))
      return metrics;
  }
  return find_metrics("sans-serif", size, style_descriptor);
}

}  // namespace txt

#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_

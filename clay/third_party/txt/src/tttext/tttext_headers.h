// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_

#include <textra/capi/host/capi_handle.h>
#include "build/build_config.h"
#include "clay/fml/logging.h"

#include <string>
#include <vector>

namespace txt {

inline bool CheckTTText(textra_status_t status) {
  if (status == TEXTRA_STATUS_OK)
    return true;
  FML_LOG(ERROR) << "Text C API failed, status=" << status;
  return false;
}

struct TTFontProperties {
  std::vector<std::string> families;
  textra_font_style_t style{};
  float size = 0;
};

inline bool GetTTFontProperties(const textra_style_t* style,
                                TTFontProperties& properties) {
  textra_host::FontDescriptor descriptor;
  uint32_t count = 0;
  if (!CheckTTText(textra_host::CreateHandle(
          descriptor, textra_style_get_font_descriptor, style)) ||
      !CheckTTText(textra_style_get_text_size(style, &properties.size)) ||
      !CheckTTText(textra_font_descriptor_get_font_style(descriptor.get(),
                                                         &properties.style)) ||
      !CheckTTText(
          textra_font_descriptor_get_family_count(descriptor.get(), &count)))
    return false;
  properties.families.clear();
  for (uint32_t index = 0; index < count; ++index) {
    uint32_t length = 0;
    textra_bool_t literal = false;
    if (!CheckTTText(textra_font_descriptor_copy_family(
            descriptor.get(), index, nullptr, 0, &length, &literal)))
      return false;
    std::string name(length, '\0');
    if (!CheckTTText(textra_font_descriptor_copy_family(
            descriptor.get(), index, name.data(), length, &length, &literal))) {
      return false;
    }
    properties.families.push_back(std::move(name));
  }
  return true;
}

}  // namespace txt

#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TTTEXT_HEADERS_H_

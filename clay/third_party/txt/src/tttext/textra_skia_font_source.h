// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TEXTRA_SKIA_FONT_SOURCE_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TEXTRA_SKIA_FONT_SOURCE_H_

#include <textra/platform/textra_capi_skia.h>

namespace txt {

class SkiaFontSource {
 public:
  explicit SkiaFontSource(SkFontMgr* manager) {
    if (manager) {
      options_.struct_size = sizeof(options_);
      options_.font_manager = manager;
      textra_skia_font_manager_callbacks_initialize(&options_);
    }
  }

  ~SkiaFontSource() {
    if (options_.manager_callbacks) {
      options_.manager_callbacks->destroy(options_.userdata,
                                          options_.font_manager);
    }
  }

  SkiaFontSource(const SkiaFontSource&) = delete;
  SkiaFontSource& operator=(const SkiaFontSource&) = delete;

  const textra_font_manager_options_t* Get() const {
    return options_.manager_callbacks ? &options_ : nullptr;
  }

  void Adopt() { options_ = {}; }

 private:
  textra_font_manager_options_t options_{};
};

}  // namespace txt

#endif  // CLAY_THIRD_PARTY_TXT_SRC_TTTEXT_TEXTRA_SKIA_FONT_SOURCE_H_

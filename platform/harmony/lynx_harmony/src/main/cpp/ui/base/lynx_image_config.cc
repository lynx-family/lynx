// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_config.h"

namespace lynx {
namespace tasm {
namespace harmony {
void LynxImageConfig::SetEnableImageLoadCallback(bool enable) {
  enable_image_load_callback_ = enable;
}

bool LynxImageConfig::GetEnableImageLoadCallback() {
  return enable_image_load_callback_;
}

void LynxImageConfig::SetEnableRedirectUrl(bool enable) {
  enable_redirect_url_ = enable;
}

bool LynxImageConfig::GetEnableRedirectUrl() { return enable_redirect_url_; }

void LynxImageConfig::SetEnableDownsampling(bool enable) {
  enable_downsampling_ = enable;
}

bool LynxImageConfig::GetEnableDownsampling() const {
  return enable_downsampling_;
}
}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

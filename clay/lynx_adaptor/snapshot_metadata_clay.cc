// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/snapshot_metadata_clay.h"

#include <cmath>

namespace lynx {
namespace tasm {

ClaySnapshotMetadata NormalizeClaySnapshotMetadata(float physical_width,
                                                   float physical_height,
                                                   float screen_scale_factor,
                                                   bool uses_logical_pixels) {
  if (!uses_logical_pixels) {
    return {physical_width, physical_height, screen_scale_factor};
  }
  const float dpr =
      (std::isfinite(screen_scale_factor) && screen_scale_factor > 0.f)
          ? screen_scale_factor
          : 1.f;
  return {physical_width / dpr, physical_height / dpr, 1.f};
}

}  // namespace tasm
}  // namespace lynx

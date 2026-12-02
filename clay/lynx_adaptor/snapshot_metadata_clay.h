// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_SNAPSHOT_METADATA_CLAY_H_
#define CLAY_LYNX_ADAPTOR_SNAPSHOT_METADATA_CLAY_H_

namespace lynx {
namespace tasm {

struct ClaySnapshotMetadata {
  float device_width = 0.f;
  float device_height = 0.f;
  float page_scale_factor = 1.f;
};

ClaySnapshotMetadata NormalizeClaySnapshotMetadata(float physical_width,
                                                   float physical_height,
                                                   float screen_scale_factor,
                                                   bool uses_logical_pixels);

}  // namespace tasm
}  // namespace lynx

#endif  // CLAY_LYNX_ADAPTOR_SNAPSHOT_METADATA_CLAY_H_

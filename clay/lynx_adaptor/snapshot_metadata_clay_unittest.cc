// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/snapshot_metadata_clay.h"

#include <limits>

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace {

TEST(ClaySnapshotMetadataTest, ConvertsPhysicalPageDimensionsToLogicalPixels) {
  const auto retina = NormalizeClaySnapshotMetadata(1600.f, 1200.f, 2.f, true);
  EXPECT_FLOAT_EQ(retina.device_width, 800.f);
  EXPECT_FLOAT_EQ(retina.device_height, 600.f);
  EXPECT_FLOAT_EQ(retina.page_scale_factor, 1.f);

  const auto fractional_dpi =
      NormalizeClaySnapshotMetadata(1200.f, 900.f, 1.5f, true);
  EXPECT_FLOAT_EQ(fractional_dpi.device_width, 800.f);
  EXPECT_FLOAT_EQ(fractional_dpi.device_height, 600.f);
  EXPECT_FLOAT_EQ(fractional_dpi.page_scale_factor, 1.f);
}

TEST(ClaySnapshotMetadataTest, FallsBackToUnitScaleForNonPositiveOrNaNScale) {
  const auto zero_scale =
      NormalizeClaySnapshotMetadata(800.f, 600.f, 0.f, true);
  EXPECT_FLOAT_EQ(zero_scale.device_width, 800.f);
  EXPECT_FLOAT_EQ(zero_scale.device_height, 600.f);
  EXPECT_FLOAT_EQ(zero_scale.page_scale_factor, 1.f);

  const auto nan_scale = NormalizeClaySnapshotMetadata(
      800.f, 600.f, std::numeric_limits<float>::quiet_NaN(), true);
  EXPECT_FLOAT_EQ(nan_scale.device_width, 800.f);
  EXPECT_FLOAT_EQ(nan_scale.device_height, 600.f);
  EXPECT_FLOAT_EQ(nan_scale.page_scale_factor, 1.f);
}

TEST(ClaySnapshotMetadataTest, PreservesPhysicalMetadataWhenNotUsingLogical) {
  const auto physical =
      NormalizeClaySnapshotMetadata(1080.f, 1920.f, 3.f, false);
  EXPECT_FLOAT_EQ(physical.device_width, 1080.f);
  EXPECT_FLOAT_EQ(physical.device_height, 1920.f);
  EXPECT_FLOAT_EQ(physical.page_scale_factor, 3.f);
}

}  // namespace
}  // namespace tasm
}  // namespace lynx

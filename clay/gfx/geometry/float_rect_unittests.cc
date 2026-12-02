// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/geometry/float_rect.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {

TEST(FloatRectTest, ExpandPreservesFractionalInsets) {
  FloatRect rect(0.f, 0.f, 10.f, 10.f);
  rect.Expand(-0.75f, -0.75f, -0.75f, -0.75f);
  EXPECT_EQ(FloatRect(0.75f, 0.75f, 8.5f, 8.5f), rect);
}

}  // namespace clay

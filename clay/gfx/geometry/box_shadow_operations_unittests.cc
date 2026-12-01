// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <vector>

#include "clay/gfx/geometry/box_shadow_operations.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

TEST(BoxShadowOperationsTest, BlendsCorrespondingInsetAndOuterShadowsInOrder) {
  const BoxShadowOperations from(
      {{4, -8, 12, 0, 0x20406080, 1}, {-8, 4, 0, -4, 0xff000000, 0}});
  const BoxShadowOperations to(
      {{-4, 8, 4, -8, 0x6080a0c0, 1}, {8, -4, 12, 4, 0xff804020, 0}});
  EXPECT_EQ(to.Blend(from, 0.f).apply(), from.apply());
  EXPECT_EQ(to.Blend(from, 1.f).apply(), to.apply());
  const std::vector<Shadow> expected = {{true, 2, -4, 10, -2, 0x30507090},
                                        {false, -4, 2, 3, -2, 0xff201008}};
  EXPECT_EQ(to.Blend(from, .25f).apply(), expected);
}

TEST(BoxShadowOperationsTest, PadsMissingOuterShadowsAtEitherEndpoint) {
  const BoxShadowValue prefix{1, 2, 3, 4, 0xff123456, 1};
  const BoxShadowOperations shorter({prefix});
  const BoxShadowOperations longer(
      {prefix, {8, -4, 16, -8, 0x7f804020, 0}, {-4, 8, 0, 4, 0xff204080, 0}});
  // At the missing endpoint the outer shadow has zero geometry and opaque
  // black color. Swapping endpoints and reversing time gives the same values.
  const std::vector<Shadow> expected = {{true, 1, 2, 3, 4, 0xff123456},
                                        {false, 2, -1, 4, -2, 0xdf201008},
                                        {false, -1, 2, 0, 1, 0xff081020}};
  EXPECT_EQ(longer.Blend(shorter, .25f).apply(), expected);
  EXPECT_EQ(shorter.Blend(longer, .75f).apply(), expected);
}

TEST(BoxShadowOperationsTest, AppendsToExistingResultAndEmptyBlendIsNoOp) {
  const BoxShadowOperations empty;
  const BoxShadowOperations from({{4, 8, 12, 16, 0xff204060, 0}});
  const BoxShadowOperations to({{0, 4, 8, 12, 0xff6080a0, 0}});
  BoxShadowOperations result({{-1, -2, 3, 4, 0x11223344, 1}});
  ASSERT_TRUE(to.BlendInternal(from, .5f, &result));
  const std::vector<Shadow> expected = {{true, -1, -2, 3, 4, 0x11223344},
                                        {false, 2, 6, 10, 14, 0xff406080}};
  EXPECT_EQ(result.apply(), expected);
  ASSERT_TRUE(empty.BlendInternal(empty, .5f, &result));
  EXPECT_EQ(result.apply(), expected);
}

}  // namespace
}  // namespace clay

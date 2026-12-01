// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>

#include "clay/gfx/geometry/filter_operations.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

TEST(FilterOperationsTest, ComposePreservesChannelsAndAffineOffsets) {
  FilterOperation mix{};
  mix.type = FilterOperation::kTypeMatrix;
  mix.color_matrix = {1, 2, 3,  4, 5, -2, 1, 0, 3,  -1,
                      3, 0, -1, 2, 4, 0,  2, 1, -1, 3};
  FilterOperation rotate{};
  rotate.type = FilterOperation::kTypeMatrix;
  // Maps (r, g, b, a) to (g + 1, b - 2, a + 3, r + 4).
  rotate.color_matrix = {0, 1, 0, 0, 1, 0, 0, 1, 0, -2,
                         0, 0, 0, 1, 3, 1, 0, 0, 0, 4};
  FilterOperations chain;
  chain.Append(mix);
  chain.Append(rotate);
  // Apply rotate first, then mix. Reversing them changes the result.
  const std::array<float, 20> expected = {4, 1, 2, 3,  27, 3,  -2, 1, 0, 7,
                                          2, 3, 0, -1, 12, -1, 0,  2, 1, -2};
  EXPECT_EQ(chain.Apply(), expected);
}

TEST(FilterOperationsTest, MissingScalarEndpointsUseFilterSpecificIdentity) {
  struct Case {
    FilterOperation::Type type;
    float value;
    float fade_in;
    float fade_out;
  };
  // Expected values at 25% progress, with either the start or the end absent.
  const Case cases[] = {
      {FilterOperation::kTypeBrightness, 2, 1.25f, 1.75f},
      {FilterOperation::kTypeContrast, 0, .75f, .25f},
      {FilterOperation::kTypeSaturate, 3, 1.5f, 2.5f},
      {FilterOperation::kTypeGrayscale, 1, .25f, .75f},
      {FilterOperation::kTypeHueRotate, -80, -20, -60},
      {FilterOperation::kTypeBlur, 8, 2, 6},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.type);
    const FilterOperation endpoint(test.type, test.value);
    for (bool absent_start : {true, false}) {
      SCOPED_TRACE(absent_start);
      FilterOperation actual;
      ASSERT_TRUE(FilterOperation::BlendOperations(
          absent_start ? nullptr : &endpoint,
          absent_start ? &endpoint : nullptr, .25f, &actual));
      FilterOperation expected(test.type,
                               absent_start ? test.fade_in : test.fade_out);
      expected.Bake();
      EXPECT_EQ(actual.type, expected.type);
      EXPECT_FLOAT_EQ(actual.value, expected.value);
      EXPECT_EQ(actual.color_matrix, expected.color_matrix);
    }
  }
}

TEST(FilterOperationsTest, UnequalChainsBlendSharedPrefixAndMissingTail) {
  FilterOperations shorter, longer;
  shorter.Brightness(2);
  longer.Brightness(4);
  longer.Contrast(0);
  longer.Append(FilterOperation(FilterOperation::kTypeBlur, 8));

  const auto growing = longer.Blend(shorter, .25f);
  const auto shrinking = shorter.Blend(longer, .75f);
  FilterOperations expected;
  expected.Brightness(2.5f);
  expected.Contrast(.75f);
  EXPECT_EQ(growing.Apply(), expected.Apply());
  EXPECT_FLOAT_EQ(growing.GetBlurRadius(), 2.f);
  EXPECT_EQ(shrinking.Apply(), expected.Apply());
  EXPECT_FLOAT_EQ(shrinking.GetBlurRadius(), 2.f);
}

}  // namespace
}  // namespace clay

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_xelement/input/keyboard_spacing.h"

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm::harmony {
namespace {

TEST(KeyboardSpacingTest, RemovingPropClearsPreviousSpacing) {
  float spacing = 0.f;
  auto apply = [&](const lepus::Value& value) {
    spacing = ResolveKeyboardSpacing(value, spacing, 375.f, 2.f);
  };

  apply(lepus::Value(14));
  ASSERT_FLOAT_EQ(14.f, spacing);
  // Removing an attribute delivers a null value to the input.
  apply(lepus::Value());
  EXPECT_FLOAT_EQ(0.f, spacing);

  apply(lepus::Value("14px"));
  ASSERT_FLOAT_EQ(14.f, spacing);
  apply(lepus::Value());
  EXPECT_FLOAT_EQ(0.f, spacing);
}

}  // namespace
}  // namespace lynx::tasm::harmony

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <limits>

#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_priv.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

TEST(LynxViewHostWindowIdTest, DefaultsAndNullViewHaveNoIdentity) {
  lynx_view_builder_t builder;
  lynx_view_t view;
  EXPECT_EQ(builder.host_window_id, 0);
  EXPECT_EQ(lynx_view_get_host_window_id(&view), 0);
  EXPECT_EQ(lynx_view_get_host_window_id(nullptr), 0);
}

TEST(LynxViewHostWindowIdTest, BuilderPreservesOpaqueIdsIndependently) {
  lynx_view_builder_t first;
  lynx_view_builder_t second;
  const int64_t ids[] = {1, int64_t{1} << 40,
                         std::numeric_limits<int64_t>::max(),
                         std::numeric_limits<int64_t>::min(), 0};
  for (int64_t id : ids) {
    lynx_view_builder_set_host_window_id(&first, id);
    EXPECT_EQ(first.host_window_id, id);
    EXPECT_EQ(second.host_window_id, 0);
  }
}

TEST(LynxViewHostWindowIdTest, GetterReadsEachViewWithoutGlobalState) {
  lynx_view_t first;
  lynx_view_t second;
  first.host_window_id = int64_t{1} << 40;
  second.host_window_id = std::numeric_limits<int64_t>::max();
  EXPECT_EQ(lynx_view_get_host_window_id(&first), first.host_window_id);
  EXPECT_EQ(lynx_view_get_host_window_id(&second), second.host_window_id);
  first.host_window_id = 0;
  EXPECT_EQ(lynx_view_get_host_window_id(&first), 0);
  EXPECT_EQ(lynx_view_get_host_window_id(&second), second.host_window_id);
}


// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "core/renderer/tasm/react/android/mapbuffer/map_buffer.h"

#include <gtest/gtest.h>

#include <future>
#include <memory>
#include <vector>

#include "core/renderer/tasm/react/android/mapbuffer/map_buffer_builder.h"

namespace lynx {
namespace tasm {

TEST(MapBufferTest, BuildPreservingInputDoesNotMutateBuilder) {
  struct InspectableBuilder : base::android::MapBufferBuilder {
    using MapBufferBuilder::buckets_;
    using MapBufferBuilder::header_;
  };
  auto builder = InspectableBuilder();
  builder.putString(3, "original");
  builder.putInt(1, 42);
  auto first = builder.buildPreservingInput();
  EXPECT_EQ(builder.header_.bufferSize, 0u);
  EXPECT_EQ(builder.buckets_[0].key, 3);
  builder.putBool(2, true);
  auto second = builder.buildPreservingInput();

  EXPECT_EQ(first.count(), 2);
  EXPECT_EQ(first.getInt(1), 42);
  EXPECT_EQ(first.getString(3), "original");
  EXPECT_EQ(second.count(), 3);
  EXPECT_TRUE(second.getBool(2));
  EXPECT_EQ(second.getInt(1), 42);
  EXPECT_EQ(second.getString(3), "original");
  EXPECT_NE(first.data(), second.data());
  EXPECT_EQ(builder.header_.bufferSize, 0u);
  EXPECT_EQ(builder.buckets_[0].key, 3);
  auto original_mode = builder.build();
  EXPECT_EQ(builder.header_.bufferSize, original_mode.size());
  EXPECT_EQ(builder.buckets_[0].key, 1);
}

TEST(MapBufferTest, ConcurrentBuildPreservingInputReadsFinalizedUnsortedInput) {
  auto builder = base::android::MapBufferBuilder();
  builder.putString(3, "shared input");
  builder.putInt(1, 42);
  const auto& input = builder;
  std::promise<void> start;
  auto ready = start.get_future().share();
  auto build = [&] {
    ready.wait();
    for (int i = 0; i < 64; ++i) {
      auto copy = input.buildPreservingInput();
      EXPECT_EQ(copy.count(), 2);
      EXPECT_EQ(copy.getInt(1), 42);
      EXPECT_EQ(copy.getString(3), "shared input");
    }
    return input.buildPreservingInput();
  };
  auto worker = std::async(std::launch::async, build);
  auto fallback = std::async(std::launch::async, build);
  start.set_value();
  auto worker_result = worker.get();
  auto fallback_result = fallback.get();
  EXPECT_NE(worker_result.data(), fallback_result.data());
  EXPECT_EQ(builder.build().getString(3), "shared input");
}

TEST(MapBufferTest, BuildPreservingInputMatchesBuildBytes) {
  std::vector<uint8_t> expected_bytes;
  for (bool sorted : {true, false}) {
    auto nested = base::android::MapBufferBuilder();
    nested.putString(0, "nested styles");
    std::vector<base::android::MapBuffer> list;
    list.push_back(nested.build());
    auto builder = base::android::MapBufferBuilder();
    builder.putString(1, "style value");
    builder.putMapBuffer(2, nested.build());
    builder.putMapBufferList(3, list);
    if (sorted) {
      builder.putLong(4, 1234567890123LL);
      builder.putDouble(5, 3.25);
      builder.putBool(6, true);
    } else {
      builder.putBool(6, true);
      builder.putDouble(5, 3.25);
      builder.putLong(4, 1234567890123LL);
    }
    auto result = builder.buildPreservingInput();
    auto original_mode = builder.build();
    EXPECT_EQ(
        std::vector<uint8_t>(result.data(), result.data() + result.size()),
        std::vector<uint8_t>(original_mode.data(),
                             original_mode.data() + original_mode.size()));
    EXPECT_EQ(result.getString(1), "style value");
    EXPECT_EQ(result.getMapBuffer(2).getString(0), "nested styles");
    EXPECT_DOUBLE_EQ(result.getDouble(5), 3.25);
    EXPECT_TRUE(result.getBool(6));
    std::vector<uint8_t> bytes(result.data(), result.data() + result.size());
    if (sorted) {
      expected_bytes = std::move(bytes);
    } else {
      EXPECT_EQ(bytes, expected_bytes);
    }
  }
}

TEST(MapBufferTest, TestSimpleIntMap) {
  auto builder = base::android::MapBufferBuilder();

  builder.putInt(0, 1234);
  builder.putInt(1, 4321);

  auto map = builder.build();

  EXPECT_EQ(map.count(), 2);
  EXPECT_EQ(map.getInt(0), 1234);
  EXPECT_EQ(map.getInt(1), 4321);
}

TEST(MapBufferTest, TestBoolEntries) {
  auto buffer = base::android::MapBufferBuilder();

  buffer.putBool(0, true);
  buffer.putBool(1, false);

  auto map = buffer.build();

  EXPECT_EQ(map.count(), 2);
  EXPECT_EQ(map.getBool(0), true);
  EXPECT_EQ(map.getBool(1), false);
}

TEST(MapBufferTest, TestDoubleEntries) {
  auto buffer = base::android::MapBufferBuilder();

  buffer.putDouble(0, 123.4);
  buffer.putDouble(1, 432.1);

  auto map = buffer.build();

  EXPECT_EQ(map.count(), 2);

  EXPECT_EQ(map.getDouble(0), 123.4);
  EXPECT_EQ(map.getDouble(1), 432.1);
}

TEST(MapBufferTest, TestStringEntries) {
  auto buffer = base::android::MapBufferBuilder();

  buffer.putString(0, "This is a test");
  auto map = buffer.build();

  EXPECT_EQ(map.getString(0), "This is a test");
}

TEST(MapBufferTest, TestEmojiStringEntry) {
  auto builder = base::android::MapBufferBuilder();

  builder.putString(
      0, "Let's count: 1️⃣, 2️⃣, 3️⃣, 🤦🏿‍♀️");
  auto map = builder.build();

  EXPECT_EQ(map.getString(0),
            "Let's count: 1️⃣, 2️⃣, 3️⃣, 🤦🏿‍♀️");
}

TEST(MapBufferTest, TestUTFStringEntries) {
  auto builder = base::android::MapBufferBuilder();

  builder.putString(0, "Let's count: こんにちは");
  builder.putString(1, "This is a test");
  auto map = builder.build();

  EXPECT_EQ(map.getString(0), "Let's count: こんにちは");
  EXPECT_EQ(map.getString(1), "This is a test");
}

TEST(MapBufferTest, TestEmptyMap) {
  auto builder = base::android::MapBufferBuilder();
  auto map = builder.build();
  EXPECT_EQ(map.count(), 0);
}

TEST(MapBufferTest, TestEmptyMapConstant) {
  auto map = base::android::MapBufferBuilder::EMPTY();
  EXPECT_EQ(map.count(), 0);
}

TEST(MapBufferTest, TestMapEntries) {
  auto builder = base::android::MapBufferBuilder();
  builder.putString(0, "This is a test");
  builder.putInt(1, 1234);
  auto map = builder.build();

  EXPECT_EQ(map.count(), 2);
  EXPECT_EQ(map.getString(0), "This is a test");
  EXPECT_EQ(map.getInt(1), 1234);

  auto builder_2 = base::android::MapBufferBuilder();
  builder_2.putInt(0, 4321);
  builder_2.putMapBuffer(1, map);
  auto map_2 = builder_2.build();

  EXPECT_EQ(map_2.count(), 2);
  EXPECT_EQ(map_2.getInt(0), 4321);

  base::android::MapBuffer read_map_2 = map_2.getMapBuffer(1);

  EXPECT_EQ(read_map_2.count(), 2);
  EXPECT_EQ(read_map_2.getString(0), "This is a test");
  EXPECT_EQ(read_map_2.getInt(1), 1234);
}

TEST(MapBufferTest, TestMapRandomAccess) {
  auto builder = base::android::MapBufferBuilder();
  builder.putInt(1234, 4321);
  builder.putString(0, "This is a test");
  builder.putDouble(8, 908.1);
  auto map = builder.build();

  EXPECT_EQ(map.count(), 3);
  EXPECT_EQ(map.getString(0), "This is a test");
  EXPECT_EQ(map.getDouble(8), 908.1);
  EXPECT_EQ(map.getInt(1234), 4321);
}

}  // namespace tasm
}  // namespace lynx

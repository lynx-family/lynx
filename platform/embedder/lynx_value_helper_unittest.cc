// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <string>
#include <utility>

#include "base/include/value/base_value.h"
#include "platform/embedder/public/capi/lynx_value_helper_capi.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace embedder {
namespace {

TEST(LynxValueHelperTest, ParsesStructuredValuesWithNativeNumberTypes) {
  const uint8_t json[] =
      R"({"data":[9007199254740993,-0,null,true,"\u4e2d",1.25],"key":2})";
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(json, sizeof(json) - 1, &result));

  const lepus::Value value(nullptr, std::move(result));
  const auto data = value.GetProperty("data");
  const auto number = data.GetProperty(0u);
  ASSERT_TRUE(number.IsInt64());
  EXPECT_EQ(INT64_C(9007199254740993), number.Int64());
  const auto zero = data.GetProperty(1u);
  ASSERT_TRUE(zero.IsInt64());
  EXPECT_EQ(0, zero.Int64());
  EXPECT_TRUE(data.GetProperty(2u).IsNil());
  EXPECT_TRUE(data.GetProperty(3u).Bool());
  EXPECT_EQ("\xe4\xb8\xad", data.GetProperty(4u).StdString());
  const auto fraction = data.GetProperty(5u);
  ASSERT_TRUE(fraction.IsDouble());
  EXPECT_EQ(1.25, fraction.Double());
  EXPECT_EQ(2, value.GetProperty("key").Int64());
}

TEST(LynxValueHelperTest, ParsesDeeplyNestedArraysAndMaps) {
  constexpr size_t kDepth = 257;
  std::string json;
  for (size_t depth = 0; depth < kDepth; ++depth) {
    json += R"([{"key":)";
  }
  json += "42";
  for (size_t depth = 0; depth < kDepth; ++depth) {
    json += "}]";
  }
  const auto* bytes = reinterpret_cast<const uint8_t*>(json.data());
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(bytes, json.size(), &result));
  lepus::Value value(nullptr, std::move(result));
  for (size_t depth = 0; depth < kDepth; ++depth) {
    ASSERT_TRUE(value.IsArray());
    value = value.GetProperty(0u).GetProperty("key");
  }
  ASSERT_TRUE(value.IsInt64());
  EXPECT_EQ(42, value.Int64());
}

TEST(LynxValueHelperTest, DistinguishesInvalidInputFromNull) {
  const uint8_t null_json[] = {'n', 'u', 'l', 'l'};
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(null_json, sizeof(null_json), &result));
  EXPECT_EQ(lynx_value_null, result.type);

  const uint8_t invalid_utf8[] = {'"', 0xff, '"'};
  const uint8_t trailing_bytes[] = {'n', 'u', 'l', 'l', 0, 'x'};
  result.type = lynx_value_undefined;
  EXPECT_EQ(
      lynx_api_invalid_arg,
      lynx_value_parse_json_utf8(invalid_utf8, sizeof(invalid_utf8), &result));
  EXPECT_EQ(lynx_api_invalid_arg,
            lynx_value_parse_json_utf8(trailing_bytes, sizeof(trailing_bytes),
                                       &result));
  EXPECT_EQ(lynx_value_undefined, result.type);
}

TEST(LynxValueHelperTest, ParsesEscapedKeysAndValues) {
  const uint8_t json[] = R"({"\u0000\"":"a\u0000b"})";
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(json, sizeof(json) - 1, &result));
  const lepus::Value value(nullptr, std::move(result));

  const auto parsed = value.GetProperty(base::String("\0\"", 2));
  ASSERT_TRUE(parsed.IsString());
  EXPECT_EQ(std::string("a\0b", 3), parsed.StdString());
}

}  // namespace
}  // namespace embedder
}  // namespace lynx

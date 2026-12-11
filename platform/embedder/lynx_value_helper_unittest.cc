// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "platform/embedder/public/capi/lynx_memory_capi.h"
#include "platform/embedder/public/capi/lynx_value_helper_capi.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace embedder {
namespace {

TEST(LynxValueHelperTest, ParsesStructuredValuesAndKeepsNumbersAsDoubles) {
  const uint8_t json[] =
      R"({"data":[9007199254740993,-0,null,true,"\u4e2d"],"key":1,"key":2})";
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(json, sizeof(json) - 1, &result));

  const lepus::Value value(nullptr, std::move(result));
  const auto data = value.GetProperty("data");
  const auto number = data.GetProperty(0u);
  EXPECT_EQ(lepus::ValueType::Value_Double, number.Type());
  EXPECT_EQ(9007199254740992.0, number.Number());
  EXPECT_TRUE(std::signbit(data.GetProperty(1u).Number()));
  EXPECT_TRUE(data.GetProperty(2u).IsNil());
  EXPECT_TRUE(data.GetProperty(3u).Bool());
  EXPECT_EQ("\xe4\xb8\xad", data.GetProperty(4u).StdString());
  EXPECT_EQ(2.0, value.GetProperty("key").Number());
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

TEST(LynxValueHelperTest, StringifiesEscapedKeysAndValues) {
  const uint8_t json[] = R"({"\u0000\"":[null,true,"a\u0000b","\u4e2d"]})";
  lynx_value result;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_parse_json_utf8(json, sizeof(json) - 1, &result));
  const lepus::Value value(nullptr, std::move(result));

  char* text = nullptr;
  size_t size = 0;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_stringify_json_utf8(value.value(), &text, &size));
  const std::unique_ptr<char, decltype(&lynx_free)> owned(text, lynx_free);
  EXPECT_EQ("{\"\\u0000\\\"\":[null,true,\"a\\u0000b\",\"\xe4\xb8\xad\"]}",
            std::string_view(text, size));
  EXPECT_EQ('\0', text[size]);
}

TEST(LynxValueHelperTest, StringifiesNativeIntegersWithoutRounding) {
  auto array = lepus::CArray::Create();
  array->emplace_back(std::numeric_limits<int64_t>::min());
  array->emplace_back(std::numeric_limits<uint64_t>::max());
  const lepus::Value value(std::move(array));

  char* text = nullptr;
  size_t size = 0;
  ASSERT_EQ(lynx_api_ok,
            lynx_value_stringify_json_utf8(value.value(), &text, &size));
  const std::unique_ptr<char, decltype(&lynx_free)> owned(text, lynx_free);
  EXPECT_EQ("[-9223372036854775808,18446744073709551615]",
            std::string_view(text, size));
}

TEST(LynxValueHelperTest, RejectsUnsupportedNestedValuesWithoutWritingOutput) {
  auto array = lepus::CArray::Create();
  const lepus::Value value(array);
  char* text = nullptr;
  size_t size = 42;
  for (const auto& unsupported :
       {lepus::Value(lepus::Value::kCreateAsUndefinedTag),
        lepus::Value(std::numeric_limits<double>::infinity()),
        lepus::Value(base::String("\xff", 1))}) {
    array->emplace_back(unsupported);
    EXPECT_EQ(lynx_api_invalid_arg,
              lynx_value_stringify_json_utf8(value.value(), &text, &size));
    EXPECT_EQ(nullptr, text);
    EXPECT_EQ(42u, size);
    array->pop_back();
  }
}

}  // namespace
}  // namespace embedder
}  // namespace lynx

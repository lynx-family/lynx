// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "base/include/string/unicode_decode_utils.h"

#include <string>

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace base {

TEST(UnicodeDecodeUtilsTest, SpaceCollapseDecodesEntitiesAndPreservesUnicode) {
  bool previous_space = false;
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse(
                "  one\t \r\n two\f  😀 &nbsp;&nbsp;\u2003\u2003  ",
                UnicodeDecodeProperty::kDefault, previous_space),
            " one two 😀 \u00a0\u00a0\u2003\u2003 ");
  EXPECT_TRUE(previous_space);
  previous_space = false;
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse(
                "one&#32;&#x9;&#10;&#13;&#12;two &amp;#32;",
                UnicodeDecodeProperty::kDefault, previous_space),
            "one two &#32;");
  EXPECT_FALSE(previous_space);
}

TEST(UnicodeDecodeUtilsTest, SpaceCollapseContinuesAcrossEmptyAndInlineRuns) {
  bool previous_space = false;
  const auto property = UnicodeDecodeProperty::kDefault;
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse("one \t", property,
                                                        previous_space),
            "one ");
  EXPECT_EQ(
      UnicodeDecodeUtils::DecodeWithSpaceCollapse("", property, previous_space),
      "");
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse("\r\n ", property,
                                                        previous_space),
            "");
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse(" \t two", property,
                                                        previous_space),
            "two");
}

TEST(UnicodeDecodeUtilsTest, SpaceCollapsePrecedesWordBreakInsertion) {
  bool previous_space = false;
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse(
                "a \t\nb ", UnicodeDecodeProperty::kInsertZeroWidthChar,
                previous_space),
            "a\u200b \u200bb\u200b ");
  EXPECT_TRUE(previous_space);
  EXPECT_EQ(UnicodeDecodeUtils::DecodeWithSpaceCollapse(
                " \r\nc", UnicodeDecodeProperty::kInsertZeroWidthChar,
                previous_space),
            "c");
  previous_space = false;
  EXPECT_EQ(
      UnicodeDecodeUtils::DecodeWithSpaceCollapse(
          "\u4e2d\u6587 \t \u4e2d\u6587A",
          UnicodeDecodeProperty::kCjkInsertWordJoiner, previous_space),
      UnicodeDecodeUtils::Decode("\u4e2d\u6587 \u4e2d\u6587A",
                                 UnicodeDecodeProperty::kCjkInsertWordJoiner));
}

TEST(UnicodeDecodeUtilsTest, CjkWordJoinerHandlesMalformedUtf8Span) {
  std::string input;
  input.push_back('x');
  const char cjk[] = {static_cast<char>(0xE4), static_cast<char>(0xB8),
                      static_cast<char>(0x80)};
  const char malformed[] = {static_cast<char>(0xE4), static_cast<char>(0xB8),
                            static_cast<char>(0x80), static_cast<char>(0x80),
                            static_cast<char>(0x80)};
  input.append(cjk, sizeof(cjk));
  input.append(malformed, sizeof(malformed));
  input.push_back('a');

  const auto output = UnicodeDecodeUtils::Decode(
      input, UnicodeDecodeProperty::kCjkInsertWordJoiner);

  std::string expected;
  expected.push_back('x');
  expected.append(cjk, sizeof(cjk));
  expected.append("\u2060");
  expected.append(malformed, sizeof(malformed));
  expected.push_back('a');
  EXPECT_EQ(output, expected);
}

}  // namespace base
}  // namespace lynx

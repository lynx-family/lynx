// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/css_utils.h"

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

struct RadialGradientRadiusTestCase {
  RadialGradientShapeType shape;
  RadialGradientSizeType shape_size;
  float cx;
  float cy;
  float sx;
  float sy;

  std::pair<float, float> expected;
};

class RadialGradientRadiusTest
    : public ::testing::TestWithParam<RadialGradientRadiusTestCase> {};

TEST_P(RadialGradientRadiusTest, Radius) {
  auto param = GetParam();
  auto radius = GetRadialGradientRadius(param.shape, param.shape_size, param.cx,
                                        param.cy, param.sx, param.sy);
  EXPECT_EQ(static_cast<int>(radius.first), param.expected.first);
  EXPECT_EQ(static_cast<int>(radius.second), param.expected.second);
}

static const RadialGradientRadiusTestCase data[] = {
    {RadialGradientShapeType::kEllipse,
     RadialGradientSizeType::kClosestSide,
     10,
     0,
     200,
     100,
     {10, 0}},

    {RadialGradientShapeType::kEllipse,
     RadialGradientSizeType::kClosestCorner,
     0,
     0,
     200,
     100,
     {0, 0}},

    {RadialGradientShapeType::kEllipse,
     RadialGradientSizeType::kFarthestCorner,
     100,
     50,
     200,
     100,
     {141, 70}},

    {RadialGradientShapeType::kEllipse,
     RadialGradientSizeType::kFarthestCorner,
     0,
     0,
     200,
     100,
     {282, 141}},

    {RadialGradientShapeType::kEllipse,
     RadialGradientSizeType::kFarthestSide,
     0,
     0,
     200,
     100,
     {200, 100}},

    {RadialGradientShapeType::kCircle,
     RadialGradientSizeType::kFarthestCorner,
     100,
     50,
     200,
     100,
     {111, 111}},

    {RadialGradientShapeType::kCircle,
     RadialGradientSizeType::kFarthestSide,
     0,
     0,
     200,
     100,
     {200, 200}},

    {RadialGradientShapeType::kCircle,
     RadialGradientSizeType::kClosestSide,
     0,
     0,
     200,
     100,
     {0, 0}},

    {RadialGradientShapeType::kCircle,
     RadialGradientSizeType::kFarthestCorner,
     0,
     0,
     200,
     100,
     {223, 223}},

    {RadialGradientShapeType::kCircle,
     RadialGradientSizeType::kClosestCorner,
     0,
     0,
     200,
     100,
     {0, 0}},
};

INSTANTIATE_TEST_SUITE_P(Radius, RadialGradientRadiusTest,
                         ::testing::ValuesIn(data));

TEST(CSSUtils, ParseStyleDeclarationList) {
  const char* input = "background : url('xxx;);;;border:1px solid red ";
  std::unordered_map<std::string, std::string> values;
  auto ret = ParseStyleDeclarationList(
      input, static_cast<uint32_t>(strlen(input)),
      [&values](const char* key_start, uint32_t key_len,
                const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(ret);

  EXPECT_TRUE(values["background"] == "url('xxx;)");
  EXPECT_TRUE(values["border"] == "1px solid red ");

  const char* input2 = "background ; url('xxx;');;;border:1px solid red ";

  std::unordered_map<std::string, std::string> values2;
  ret = ParseStyleDeclarationList(
      input2, static_cast<uint32_t>(strlen(input2)),
      [&values2](const char* key_start, uint32_t key_len,
                 const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values2.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(ret);
  EXPECT_TRUE(values2["border"] == "1px solid red ");

  const char* input3 = "height : 3px ; width:2px;border:1px solid red";

  std::unordered_map<std::string, std::string> values3;
  ret = ParseStyleDeclarationList(
      input3, static_cast<uint32_t>(strlen(input3)),
      [&values3](const char* key_start, uint32_t key_len,
                 const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values3.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(ret);
  EXPECT_TRUE(values3["border"] == "1px solid red");
  EXPECT_TRUE(values3["width"] == "2px");
  EXPECT_TRUE(values3["height"] == "3px ");

  const char* input4 = "background;url('xxx;');width:1px";
  std::unordered_map<std::string, std::string> values4;
  ret = ParseStyleDeclarationList(
      input4, static_cast<uint32_t>(strlen(input4)),
      [&values4](const char* key_start, uint32_t key_len,
                 const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values4.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(ret);
  EXPECT_TRUE(values4["width"] == "1px");

  const char* input5 = "background : url('xxx;';;;border:1px solid red ";

  std::unordered_map<std::string, std::string> values5;
  ret = ParseStyleDeclarationList(
      input5, static_cast<uint32_t>(strlen(input5)),
      [&values5](const char* key_start, uint32_t key_len,
                 const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values5.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(!ret);

  const char* input6 = "background : 'xxxxx;;;border:1px solid red ";

  std::unordered_map<std::string, std::string> values6;
  ret = ParseStyleDeclarationList(
      input6, static_cast<uint32_t>(strlen(input6)),
      [&values6](const char* key_start, uint32_t key_len,
                 const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values6.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(!ret);

  // Test with !important
  std::vector<std::tuple<std::string, std::string, bool>> important_results;
  ret = ParseStyleDeclarationList(
      "width: 100px !important; height: 200px;", 39,
      [&important_results](const char* key_start, uint32_t key_length,
                           const char* value_start, uint32_t value_length,
                           bool important) {
        important_results.emplace_back(std::string(key_start, key_length),
                                       std::string(value_start, value_length),
                                       important);
      });
  EXPECT_TRUE(ret);
  ASSERT_EQ(important_results.size(), 2u);
  EXPECT_EQ(std::get<0>(important_results[0]), "width");
  EXPECT_EQ(std::get<1>(important_results[0]), "100px");
  EXPECT_TRUE(std::get<2>(important_results[0]));
  EXPECT_EQ(std::get<0>(important_results[1]), "height");
  EXPECT_EQ(std::get<1>(important_results[1]), "200px");
  EXPECT_FALSE(std::get<2>(important_results[1]));
}

TEST(CSSUtils, ParseStyleDeclarationListCase2) {
  const char* input = "color:red;font-family: 'TIKTOK LATIN'";
  std::unordered_map<std::string, std::string> values;
  auto ret = ParseStyleDeclarationList(
      input, static_cast<uint32_t>(strlen(input)),
      [&values](const char* key_start, uint32_t key_len,
                const char* value_start, uint32_t value_len, bool important) {
        (void)important;
        auto key = std::string(key_start, key_start + key_len);
        auto value = std::string(value_start, value_start + value_len);
        values.insert(std::make_pair(key, value));
      });

  EXPECT_TRUE(ret);

  EXPECT_TRUE(values["color"] == "red");
  EXPECT_TRUE(values["font-family"] == "'TIKTOK LATIN'");
}

TEST(CSSUtils, SplitClasses) {
  const char* input0 = "dark blue";

  ClassList out0 = SplitClasses(input0, strlen(input0));

  EXPECT_TRUE(out0.size() == 2);
  EXPECT_TRUE(out0[0] == "dark");
  EXPECT_TRUE(out0[1] == "blue");

  const char* input1 = "   dark  blue  black   ";

  ClassList out1 = SplitClasses(input1, strlen(input1));

  EXPECT_TRUE(out1.size() == 3);
  EXPECT_TRUE(out1[0] == "dark");
  EXPECT_TRUE(out1[1] == "blue");
  EXPECT_TRUE(out1[2] == "black");

  const char* input2 = "   dark  ";
  ClassList out2 = SplitClasses(input2, strlen(input2));

  EXPECT_TRUE(out2.size() == 1);
  EXPECT_TRUE(out2[0] == "dark");

  const char* input3 = "dark ";
  ClassList out3 = SplitClasses(input3, strlen(input3));

  EXPECT_TRUE(out3.size() == 1);
  EXPECT_TRUE(out3[0] == "dark");

  const char* input4 = "\t\r\n\f dark\t\rblue\n\fblack \t\r\n\f";
  ClassList out4 = SplitClasses(input4, strlen(input4));

  ASSERT_EQ(out4.size(), 3u);
  EXPECT_EQ(out4[0], "dark");
  EXPECT_EQ(out4[1], "blue");
  EXPECT_EQ(out4[2], "black");

  const char* input5 = "dark\vblue";
  ClassList out5 = SplitClasses(input5, strlen(input5));

  ASSERT_EQ(out5.size(), 1u);
  EXPECT_EQ(out5[0], "dark\vblue");

  const char input6[] = "dark\0blue";
  ClassList out6 = SplitClasses(input6, sizeof(input6) - 1);

  ASSERT_EQ(out6.size(), 1u);
  EXPECT_EQ(out6[0], base::String("dark\0blue", 9));
}

TEST(CSSUtils, StripImportant) {
  const char* start;
  uint32_t len;

  EXPECT_TRUE(StripImportant("100px !important", 16, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px");

  EXPECT_TRUE(StripImportant("100px!important", 15, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px");

  EXPECT_TRUE(StripImportant("red ! important", 15, &start, &len));
  EXPECT_EQ(std::string(start, len), "red");

  EXPECT_TRUE(StripImportant("blue !IMPORTANT", 15, &start, &len));
  EXPECT_EQ(std::string(start, len), "blue");

  EXPECT_TRUE(StripImportant("50%   !  important  ", 20, &start, &len));
  EXPECT_EQ(std::string(start, len), "50%");

  EXPECT_FALSE(StripImportant("100px", 5, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px");

  EXPECT_FALSE(StripImportant("important", 9, &start, &len));
  EXPECT_EQ(std::string(start, len), "important");

  EXPECT_FALSE(StripImportant("!important", 10, &start, &len));
  EXPECT_EQ(std::string(start, len), "!important");

  EXPECT_FALSE(StripImportant("", 0, &start, &len));
  EXPECT_EQ(len, 0u);

  // Whitespace-only input
  EXPECT_FALSE(StripImportant("   ", 3, &start, &len));
  EXPECT_EQ(len, 0u);

  // '!' without "important"
  EXPECT_FALSE(StripImportant("100px !", 7, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px !");

  // "important" without '!'
  EXPECT_FALSE(StripImportant("100px important", 15, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px important");

  // Embedded !important (not at end)
  EXPECT_FALSE(StripImportant("!important 100px", 16, &start, &len));
  EXPECT_EQ(std::string(start, len), "!important 100px");
  EXPECT_FALSE(StripImportant("100px !important extra", 22, &start, &len));
  EXPECT_EQ(std::string(start, len), "100px !important extra");

  // Mixed case variations
  EXPECT_TRUE(StripImportant("green !ImPoRtAnT", 16, &start, &len));
  EXPECT_EQ(std::string(start, len), "green");

  EXPECT_TRUE(StripImportant("green !important", 16, &start, &len));
  EXPECT_EQ(std::string(start, len), "green");

  // Trailing whitespace after important
  EXPECT_TRUE(StripImportant("12px !important   ", 18, &start, &len));
  EXPECT_EQ(std::string(start, len), "12px");
}

TEST(CSSUtils, MaybeStripImportantAsView) {
  EXPECT_EQ(MaybeStripImportantAsView(std::string("100px !important")),
            "100px");
  EXPECT_EQ(MaybeStripImportantAsView(std::string("red")), "red");
  // Should be a view into the same string, not a copy
  std::string original = "blue";
  auto view = MaybeStripImportantAsView(original);
  EXPECT_EQ(view.data(), original.data());
}

TEST(CSSUtils, NormalizeGradientTransparentStops) {
  base::Vector<uint32_t> out_colors;
  base::Vector<float> out_positions;

  // Invalid / trivial inputs return false.
  EXPECT_FALSE(NormalizeGradientTransparentStops(nullptr, nullptr, 0,
                                                 out_colors, out_positions));
  const uint32_t single[] = {0xFFFF0000u};
  EXPECT_FALSE(NormalizeGradientTransparentStops(single, nullptr, 1, out_colors,
                                                 out_positions));

  // Opaque / non-zero alpha stops need no normalization.
  const uint32_t opaque[] = {0xFFFF0000u, 0x800000FFu};
  EXPECT_FALSE(NormalizeGradientTransparentStops(opaque, nullptr, 2, out_colors,
                                                 out_positions));

  // All transparent stops need no normalization.
  const uint32_t all_transparent[] = {0x00000000u, 0x00000000u};
  EXPECT_FALSE(NormalizeGradientTransparentStops(all_transparent, nullptr, 2,
                                                 out_colors, out_positions));

  // Already matching adjacent RGB needs no normalization.
  const uint32_t already_matched[] = {0xFFFF0000u, 0x00FF0000u};
  EXPECT_FALSE(NormalizeGradientTransparentStops(already_matched, nullptr, 2,
                                                 out_colors, out_positions));

  // End transparent: linear-gradient(red, transparent)
  const uint32_t red_to_transparent[] = {0xFFFF0000u, 0x00000000u};
  EXPECT_TRUE(NormalizeGradientTransparentStops(red_to_transparent, nullptr, 2,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u}));
  EXPECT_TRUE(out_positions.empty());

  // Start transparent: linear-gradient(transparent, blue)
  const uint32_t transparent_to_blue[] = {0x00000000u, 0xFF0000FFu};
  EXPECT_TRUE(NormalizeGradientTransparentStops(transparent_to_blue, nullptr, 2,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0x000000FFu, 0xFF0000FFu}));
  EXPECT_TRUE(out_positions.empty());

  // Semi-transparent to transparent: linear-gradient(rgba(255,0,0,0.5),
  // transparent)
  const uint32_t semi_to_transparent[] = {0x80FF0000u, 0x00000000u};
  EXPECT_TRUE(NormalizeGradientTransparentStops(semi_to_transparent, nullptr, 2,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0x80FF0000u, 0x00FF0000u}));
  EXPECT_TRUE(out_positions.empty());

  // Non-black zero-alpha stop: linear-gradient(red, rgba(0, 255, 0, 0))
  const uint32_t red_to_transparent_green[] = {0xFFFF0000u, 0x0000FF00u};
  EXPECT_TRUE(NormalizeGradientTransparentStops(
      red_to_transparent_green, nullptr, 2, out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u}));
  EXPECT_TRUE(out_positions.empty());

  // Middle transparent between different colors splits into two co-located
  // stops and synthesizes explicit positions.
  const uint32_t red_transparent_blue[] = {0xFFFF0000u, 0x00000000u,
                                           0xFF0000FFu};
  EXPECT_TRUE(NormalizeGradientTransparentStops(red_transparent_blue, nullptr,
                                                3, out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u,
                                                0x000000FFu, 0xFF0000FFu}));
  ASSERT_EQ(out_positions.size(), 4u);
  EXPECT_FLOAT_EQ(out_positions[0], 0.0f);
  EXPECT_FLOAT_EQ(out_positions[1], 0.5f);
  EXPECT_FLOAT_EQ(out_positions[2], 0.5f);
  EXPECT_FLOAT_EQ(out_positions[3], 1.0f);

  // Middle transparent between identical RGB neighbors does not split.
  const uint32_t red_transparent_red[] = {0xFFFF0000u, 0x00000000u,
                                          0x80FF0000u};
  EXPECT_TRUE(NormalizeGradientTransparentStops(red_transparent_red, nullptr, 3,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors,
            (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u, 0x80FF0000u}));
  EXPECT_TRUE(out_positions.empty());

  // Consecutive transparent stops inherit from their respective visible
  // neighbors without splitting.
  const uint32_t consecutive_transparent[] = {0xFFFF0000u, 0x00000000u,
                                              0x00000000u, 0xFF0000FFu};
  const float consecutive_pos[] = {0.0f, 0.3f, 0.7f, 1.0f};
  EXPECT_TRUE(NormalizeGradientTransparentStops(
      consecutive_transparent, consecutive_pos, 4, out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u,
                                                0x000000FFu, 0xFF0000FFu}));
  ASSERT_EQ(out_positions.size(), 4u);
  EXPECT_FLOAT_EQ(out_positions[0], 0.0f);
  EXPECT_FLOAT_EQ(out_positions[1], 0.3f);
  EXPECT_FLOAT_EQ(out_positions[2], 0.7f);
  EXPECT_FLOAT_EQ(out_positions[3], 1.0f);

  // Hard stop before transparent: red 0%, red 50%, transparent 50%, blue 100%
  const uint32_t hard_left[] = {0xFFFF0000u, 0xFFFF0000u, 0x00000000u,
                                0xFF0000FFu};
  const float hard_left_pos[] = {0.0f, 0.5f, 0.5f, 1.0f};
  EXPECT_TRUE(NormalizeGradientTransparentStops(hard_left, hard_left_pos, 4,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0xFFFF0000u,
                                                0x000000FFu, 0xFF0000FFu}));
  ASSERT_EQ(out_positions.size(), 4u);
  EXPECT_FLOAT_EQ(out_positions[2], 0.5f);

  // Hard stop after transparent: red 0%, transparent 50%, blue 50%, blue 100%
  const uint32_t hard_right[] = {0xFFFF0000u, 0x00000000u, 0xFF0000FFu,
                                 0xFF0000FFu};
  const float hard_right_pos[] = {0.0f, 0.5f, 0.5f, 1.0f};
  EXPECT_TRUE(NormalizeGradientTransparentStops(hard_right, hard_right_pos, 4,
                                                out_colors, out_positions));
  EXPECT_EQ(out_colors, (base::Vector<uint32_t>{0xFFFF0000u, 0x00FF0000u,
                                                0xFF0000FFu, 0xFF0000FFu}));
  ASSERT_EQ(out_positions.size(), 4u);
  EXPECT_FLOAT_EQ(out_positions[1], 0.5f);

  // Idempotency: re-normalizing already normalized output (e.g. FLR ->
  // platform) is a no-op.
  base::InlineVector<uint32_t, 16> split_colors;
  base::InlineVector<float, 16> split_positions;
  ASSERT_TRUE(NormalizeGradientTransparentStops(
      red_transparent_blue, nullptr, 3, split_colors, split_positions));
  EXPECT_FALSE(NormalizeGradientTransparentStops(
      split_colors.data(), split_positions.data(), split_colors.size(),
      out_colors, out_positions));
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx

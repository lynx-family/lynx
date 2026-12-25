// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "core/renderer/dom/fragment/display_list_builder.h"

#include <string>
#include <utility>
#include <vector>

#include "core/renderer/starlight/style/borders_data.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "core/style/filter_data.h"
#include "gfx/geometry/matrix44.h"
#include "gfx/public/display_list_reader.h"
#include "gfx/testing/path_stream_impl.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {

class DestructionTrackedPaintImage : public PaintImage {
 public:
  DestructionTrackedPaintImage(int32_t image_key, bool& destroyed)
      : PaintImage(image_key), destroyed_(destroyed) {}
  ~DestructionTrackedPaintImage() override { destroyed_ = true; }

 private:
  bool& destroyed_;
};

class DisplayListBuilderTest : public ::testing::Test {
 protected:
  void SetUp() override { builder_ = std::make_unique<DisplayListBuilder>(); }

  void TearDown() override { builder_.reset(); }

  std::unique_ptr<DisplayListBuilder> builder_;
};

TEST(DisplayListPathTest, ClipPathAbiAndSourceSurviveBuildMoveAndClear) {
  auto path = gfx::Path::MakeSvgPathData("M0 0A1 2 30 01 4 5z", 2,
                                         gfx::GetTestPathImplFactory());
  ASSERT_TRUE(path);
  auto key = path->GetKey();
  DisplayListBuilder builder;
  builder.Begin(1, PlatformRendererType::kView, 0, 0, 100, 100)
      .ClipPath(path, gfx::PathFillRule::kEvenOdd, 10, 20)
      .ClipPath(path)
      .End();
  auto list = builder.Build();
  builder.Clear();
  ASSERT_EQ(list.GetPathCount(), 1u);
  EXPECT_EQ(list.GetContentDataSize(), 0u);
  auto ptr = list.GetPath(0);
  path = nullptr;
  ASSERT_NE(ptr, nullptr);
  EXPECT_EQ(ptr->GetKey(), key);
  EXPECT_EQ(std::get<gfx::SvgPathView>(ptr->GetSourceView()).data,
            "M0 0A1 2 30 01 4 5z");
  DisplayListReader reader(list);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kBegin);
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kClipPath);
  EXPECT_EQ(static_cast<int32_t>(item.type), 17);
  EXPECT_EQ(item.payload.clip_path.path_index, 0u);
  EXPECT_EQ(item.payload.clip_path.fill_rule, gfx::PathFillRule::kEvenOdd);
  EXPECT_EQ(item.payload.clip_path.x, 10);
  EXPECT_EQ(item.payload.clip_path.y, 20);
  EXPECT_EQ(sizeof(item), 56u);
  const auto* bytes = reinterpret_cast<const unsigned char*>(&item);
  for (size_t i = 20; i < sizeof(item); ++i) EXPECT_EQ(bytes[i], 0);
  EXPECT_EQ(reader.Next().payload.clip_path.path_index, 0u);
  DisplayList moved(std::move(list));
  EXPECT_EQ(moved.GetPath(0), ptr);
  EXPECT_EQ(list.GetPathCount(), 0u);
}

TEST(DisplayListPathTest, EmplacedClipsPreserveAbiAcrossGrowth) {
  auto path = gfx::Path::MakeRect(10, 20, gfx::GetTestPathImplFactory());
  DisplayListBuilder builder;
  builder.Begin(1, PlatformRendererType::kView, 0, 0, 100, 100);
  for (int i = 0; i < 32; ++i)
    builder.ClipPath(path, gfx::PathFillRule::kEvenOdd, i, -i);
  builder.End();
  auto list = builder.Build();
  ASSERT_EQ(list.GetPathCount(), 1u);
  ASSERT_EQ(list.GetContentItemsSize(), 34u);
  DisplayListReader reader(list);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kBegin);
  for (int i = 0; i < 32; ++i) {
    const auto& item = reader.Next();
    EXPECT_EQ(item.type, DisplayListOpType::kClipPath);
    EXPECT_EQ(item.payload.clip_path.path_index, 0u);
    EXPECT_EQ(item.payload.clip_path.fill_rule, gfx::PathFillRule::kEvenOdd);
    EXPECT_EQ(item.payload.clip_path.x, i);
    EXPECT_EQ(item.payload.clip_path.y, -i);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&item);
    for (size_t j = 20; j < sizeof(item); ++j) EXPECT_EQ(bytes[j], 0);
  }
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEnd);
  EXPECT_FALSE(reader.HasNext());
  EXPECT_EQ(list.GetPath(0), path.get());
}

TEST(DisplayListPathTest, ClipPathPropertyRetainsSourceAndExplicitlyResets) {
  auto path = gfx::Path::MakeRect(10, 20, gfx::GetTestPathImplFactory());
  DisplayListBuilder builder;
  builder.ClipPathProperty(path, gfx::PathFillRule::kEvenOdd, 3, 4);
  auto list = builder.Build();
  EXPECT_EQ(list.GetContentItemsSize(), 0u);
  ASSERT_EQ(list.GetSubtreePropertiesSize(), 1u);
  ASSERT_EQ(list.GetPathCount(), 1u);
  const auto& prop = list.GetSubtreePropertiesData()[0];
  EXPECT_EQ(prop.type, DisplayListSubtreePropertyOpType::kClipPath);
  EXPECT_EQ(prop.data.clip_path.path_index, 0u);
  EXPECT_EQ(prop.data.clip_path.fill_rule, gfx::PathFillRule::kEvenOdd);
  EXPECT_EQ(prop.data.clip_path.x, 3);
  EXPECT_EQ(prop.data.clip_path.y, 4);
  const auto* bytes = reinterpret_cast<const unsigned char*>(&prop);
  for (size_t i = 20; i < sizeof(prop); ++i) EXPECT_EQ(bytes[i], 0);
  auto moved = std::move(list);
  EXPECT_EQ(moved.GetPath(0), path.get());
  builder.Clear();
  builder.ClipPathProperty(nullptr);
  auto reset = builder.Build();
  EXPECT_EQ(reset.GetContentItemsSize(), 0u);
  EXPECT_EQ(reset.GetPathCount(), 0u);
  EXPECT_EQ(reset.GetPath(
                reset.GetSubtreePropertiesData()[0].data.clip_path.path_index),
            nullptr);
}

TEST_F(DisplayListBuilderTest, EmptyBuilder) {}

TEST_F(DisplayListBuilderTest, BeginOperation) {
  auto& result = builder_->Begin(0, PlatformRendererType::kView, 10.0f, 20.0f,
                                 100.0f, 200.0f);

  EXPECT_EQ(&result, builder_.get());  // Method chaining

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kBegin);
  EXPECT_EQ(item.payload.begin.id, 0);
  EXPECT_EQ(item.payload.begin.type,
            static_cast<int32_t>(PlatformRendererType::kView));
  EXPECT_FLOAT_EQ(item.payload.begin.x, 10.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.y, 20.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.w, 100.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.h, 200.0f);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, BeginOperationWithHitTestState) {
  builder_->Begin(0, PlatformRendererType::kView, 10.0f, 20.0f, 100.0f, 200.0f,
                  true, false, true);

  DisplayList display_list = builder_->Build();
  DisplayListReader reader(display_list);
  ASSERT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kBegin);
  EXPECT_EQ(item.payload.begin.id, 0);
  EXPECT_EQ(item.payload.begin.type,
            static_cast<int32_t>(PlatformRendererType::kView));
  EXPECT_FLOAT_EQ(item.payload.begin.x, 10.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.y, 20.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.w, 100.0f);
  EXPECT_FLOAT_EQ(item.payload.begin.h, 200.0f);
  EXPECT_EQ(item.payload.begin.overflow_x, 1);
  EXPECT_EQ(item.payload.begin.overflow_y, 0);
  EXPECT_EQ(item.payload.begin.is_layout_only, 1);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, EndOperation) {
  builder_->End();

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kEnd);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, FillOperation) {
  uint32_t color = 0xFF00FF00;
  builder_->Fill(color);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kFill);
  EXPECT_EQ(item.payload.fill.color, color);
  EXPECT_EQ(item.payload.fill.clip_index, -1);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, FillOperationWithClipIndex) {
  uint32_t color = 0xFF00FF00;
  int32_t clip_index = 5;
  builder_->Fill(color, clip_index);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kFill);
  EXPECT_EQ(item.payload.fill.color, color);
  EXPECT_EQ(item.payload.fill.clip_index, clip_index);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, DrawViewOperation) {
  int view_id = 42;
  builder_->DrawView(view_id, 10.0f, 20.0f);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& view_item = reader.Next();
  EXPECT_EQ(view_item.type, DisplayListOpType::kDrawView);
  EXPECT_EQ(view_item.payload.draw_view.view_id, view_id);
  EXPECT_FLOAT_EQ(view_item.payload.draw_view.offset_x, 10.0f);
  EXPECT_FLOAT_EQ(view_item.payload.draw_view.offset_y, 20.0f);
  EXPECT_FALSE(reader.HasNext());

  // Verify sub_layers_ tracking
  EXPECT_EQ(display_list.SubLayers().size(), 1u);
  EXPECT_EQ(display_list.SubLayers()[0], view_id);
}

TEST_F(DisplayListBuilderTest, DrawImageOperation) {
  int image_id = 123;
  int32_t box_index = 5;
  auto image = fml::MakeRefCounted<PaintImage>(image_id);
  builder_->DrawImage(image, box_index);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kImage);
  EXPECT_EQ(item.payload.image.image_id, image_id);
  EXPECT_EQ(item.payload.image.box_index, box_index);
  EXPECT_FALSE(reader.HasNext());
  EXPECT_EQ(display_list.Images().size(), 1u);
  EXPECT_EQ(display_list.Images()[0].get(), image.get());
}

TEST_F(DisplayListBuilderTest, ImageOperationsConsumeMovedReferences) {
  const bool background_cases[] = {false, true};
  for (bool background : background_cases) {
    SCOPED_TRACE(background);
    bool destroyed = false;
    {
      DisplayListBuilder builder;
      auto image =
          fml::MakeRefCounted<DestructionTrackedPaintImage>(42, destroyed);
      const auto* image_ptr = image.get();
      if (background) {
        builder.BackgroundImage(std::move(image), 1, 2, 0, 1);
      } else {
        builder.DrawImage(std::move(image), 1);
      }
      EXPECT_FALSE(image);

      auto list = builder.Build();
      ASSERT_EQ(list.Images().size(), 1u);
      ASSERT_FALSE(destroyed);
      EXPECT_EQ(list.Images()[0].get(), image_ptr);
      EXPECT_EQ(list.Images()[0]->image_key_, 42);
      EXPECT_TRUE(list.Images()[0]->HasOneRef());
    }
    EXPECT_TRUE(destroyed);
  }
}

TEST_F(DisplayListBuilderTest, ImageOperationsRetainLvalueReferences) {
  const bool background_cases[] = {false, true};
  for (bool background : background_cases) {
    SCOPED_TRACE(background);
    bool destroyed = false;
    auto image =
        fml::MakeRefCounted<DestructionTrackedPaintImage>(42, destroyed);
    const auto* image_ptr = image.get();
    {
      DisplayListBuilder builder;
      if (background) {
        builder.BackgroundImage(image, 1, 2, 0, 1);
      } else {
        builder.DrawImage(image, 1);
      }
      ASSERT_TRUE(image);
      EXPECT_EQ(image.get(), image_ptr);

      auto list = builder.Build();
      ASSERT_EQ(list.Images().size(), 1u);
      EXPECT_EQ(list.Images()[0].get(), image_ptr);
      EXPECT_FALSE(image->HasOneRef());
      EXPECT_FALSE(destroyed);
    }
    EXPECT_FALSE(destroyed);
    EXPECT_TRUE(image->HasOneRef());
    image = nullptr;
    EXPECT_TRUE(destroyed);
  }
}

TEST_F(DisplayListBuilderTest, DrawTextOperation) {
  int text_id = 456;
  int32_t box_index = 3;
  builder_->DrawText(text_id, box_index);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kText);
  EXPECT_EQ(item.payload.text.text_id, text_id);
  EXPECT_EQ(item.payload.text.box_index, box_index);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, TransformOperation) {
  gfx::Matrix44 matrix;
  matrix.preTranslate(50.0f, 100.0f, 0.0f);
  builder_->Transform(matrix);

  DisplayList display_list = builder_->Build();

  const SubtreeProperty* subtree_properties_data =
      display_list.GetSubtreePropertiesData();

  EXPECT_NE(subtree_properties_data, nullptr);
  EXPECT_EQ(display_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(subtree_properties_data[0].type,
            DisplayListSubtreePropertyOpType::kTransform);

  // Check transform matrix values (column-major order)
  const float* matrix_data = matrix.Data();
  for (int i = 0; i < 16; ++i) {
    EXPECT_FLOAT_EQ(subtree_properties_data[0].data.transform[i],
                    matrix_data[i]);
  }
}

TEST_F(DisplayListBuilderTest, MethodChaining) {
  builder_->Begin(0, PlatformRendererType::kView, 0.0f, 0.0f, 100.0f, 100.0f)
      .Fill(0xFF0000FF)
      .DrawView(123, 10.0f, 20.0f)
      .DrawImage(fml::MakeRefCounted<PaintImage>(456), -1)
      .DrawText(789, -1)
      .Transform(gfx::Matrix44())
      .End();

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kBegin);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kFill);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kDrawView);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kImage);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kText);
  EXPECT_TRUE(reader.HasNext());
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEnd);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, BorderOperation) {
  starlight::BordersData border;
  border.color_top = 0xFFFF0000;
  border.color_right = 0xFF00FF00;
  border.color_bottom = 0xFF0000FF;
  border.color_left = 0xFFFFFF00;
  border.style_top = static_cast<starlight::BorderStyleType>(1);
  border.style_right = static_cast<starlight::BorderStyleType>(2);
  border.style_bottom = static_cast<starlight::BorderStyleType>(3);
  border.style_left = static_cast<starlight::BorderStyleType>(4);

  builder_->Border(0, 1, border);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kBorder);
  EXPECT_EQ(item.payload.border.out_index, 0);
  EXPECT_EQ(item.payload.border.inner_index, 1);
  EXPECT_EQ(item.payload.border.colors[0], 0xFFFF0000);
  EXPECT_EQ(item.payload.border.colors[1], 0xFF00FF00);
  EXPECT_EQ(item.payload.border.colors[2], 0xFF0000FF);
  EXPECT_EQ(item.payload.border.colors[3], 0xFFFFFF00);
  EXPECT_EQ(item.payload.border.styles[0], 1);
  EXPECT_EQ(item.payload.border.styles[1], 2);
  EXPECT_EQ(item.payload.border.styles[2], 3);
  EXPECT_EQ(item.payload.border.styles[3], 4);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, ClipRectOperationWithoutRadius) {
  RoundedRectangle rect;
  rect.SetX(0.0f);
  rect.SetY(0.0f);
  rect.SetWidth(100.0f);
  rect.SetHeight(100.0f);

  builder_->ClipRect(rect);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kClipRect);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.x, 0.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.y, 0.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.w, 100.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.h, 100.0f);
  EXPECT_EQ(item.payload.clip_rect.has_radii, 0u);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, ClipRectOperationWithRadius) {
  RoundedRectangle rect;
  rect.SetX(0.0f);
  rect.SetY(0.0f);
  rect.SetWidth(100.0f);
  rect.SetHeight(100.0f);
  rect.SetRadiusXTopLeft(5.0f);
  rect.SetRadiusYTopLeft(6.0f);
  rect.SetRadiusXTopRight(7.0f);
  rect.SetRadiusYTopRight(8.0f);
  rect.SetRadiusXBottomRight(9.0f);
  rect.SetRadiusYBottomRight(10.0f);
  rect.SetRadiusXBottomLeft(11.0f);
  rect.SetRadiusYBottomLeft(12.0f);

  builder_->ClipRect(rect);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kClipRect);
  EXPECT_EQ(item.payload.clip_rect.has_radii, 1u);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[0], 5.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[1], 6.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[2], 7.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[3], 8.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[4], 9.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[5], 10.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[6], 11.0f);
  EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[7], 12.0f);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, RecordBoxModelOperation) {
  RoundedRectangle rect;
  rect.SetX(10.0f);
  rect.SetY(20.0f);
  rect.SetWidth(100.0f);
  rect.SetHeight(200.0f);

  int32_t index = -1;
  builder_->RecordBoxModel(rect, index);

  EXPECT_EQ(index, 0);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kRecordBox);
  EXPECT_FLOAT_EQ(item.payload.record_box.x, 10.0f);
  EXPECT_FLOAT_EQ(item.payload.record_box.y, 20.0f);
  EXPECT_FLOAT_EQ(item.payload.record_box.w, 100.0f);
  EXPECT_FLOAT_EQ(item.payload.record_box.h, 200.0f);
  EXPECT_EQ(item.payload.record_box.has_radii, 0u);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, RecordBoxModelWithRadius) {
  RoundedRectangle rect;
  rect.SetX(0.0f);
  rect.SetY(0.0f);
  rect.SetWidth(100.0f);
  rect.SetHeight(100.0f);
  rect.SetRadiusXTopLeft(5.0f);
  rect.SetRadiusYTopLeft(5.0f);
  rect.SetRadiusXTopRight(5.0f);
  rect.SetRadiusYTopRight(5.0f);
  rect.SetRadiusXBottomRight(5.0f);
  rect.SetRadiusYBottomRight(5.0f);
  rect.SetRadiusXBottomLeft(5.0f);
  rect.SetRadiusYBottomLeft(5.0f);

  int32_t index = -1;
  builder_->RecordBoxModel(rect, index);

  EXPECT_EQ(index, 0);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(item.payload.record_box.has_radii, 1u);
  EXPECT_FLOAT_EQ(item.payload.record_box.radii[0], 5.0f);
  EXPECT_FLOAT_EQ(item.payload.record_box.radii[7], 5.0f);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, BackgroundImageEncodesSizeModes) {
  struct TestCase {
    BackgroundSizeMode mode;
    int32_t encoded_mode;
  };
  const TestCase cases[] = {
      {BackgroundSizeMode::kResolved, 0},   {BackgroundSizeMode::kAutoWidth, 1},
      {BackgroundSizeMode::kAutoHeight, 2}, {BackgroundSizeMode::kAutoBoth, 3},
      {BackgroundSizeMode::kCover, 4},      {BackgroundSizeMode::kContain, 5}};
  for (const auto& test : cases) {
    SCOPED_TRACE(test.encoded_mode);
    DisplayListBuilder builder;
    auto image = fml::MakeRefCounted<PaintImage>(42);
    builder.BackgroundImage(image, 1, 2, 0, 1, test.mode);
    auto list = builder.Build();
    DisplayListReader reader(list);
    ASSERT_TRUE(reader.HasNext());
    const auto& item = reader.Next();
    ASSERT_EQ(item.type, DisplayListOpType::kBackgroundImage);
    EXPECT_EQ(item.payload.background_image.size_mode, test.mode);
    EXPECT_EQ(static_cast<int32_t>(item.payload.background_image.size_mode),
              test.encoded_mode);
    EXPECT_EQ(item.payload.background_image.image_id, 42);
    EXPECT_EQ(item.payload.background_image.tiling_index, 1);
    EXPECT_EQ(item.payload.background_image.clip_index, 2);
    EXPECT_EQ(item.payload.background_image.repeat_x, 0);
    EXPECT_EQ(item.payload.background_image.repeat_y, 1);
    EXPECT_FLOAT_EQ(item.payload.background_image.position_x, 0.f);
    EXPECT_FLOAT_EQ(item.payload.background_image.position_y, 0.f);
    EXPECT_FALSE(reader.HasNext());
  }
}

TEST_F(DisplayListBuilderTest, BackgroundImageDefaultsToExplicitSize) {
  builder_->BackgroundImage(fml::MakeRefCounted<PaintImage>(42), 1, 2, 0, 1);
  auto list = builder_->Build();
  DisplayListReader reader(list);
  ASSERT_TRUE(reader.HasNext());
  const auto& image = reader.Next().payload.background_image;
  EXPECT_EQ(image.size_mode, BackgroundSizeMode::kResolved);
  EXPECT_FLOAT_EQ(image.position_x, 0.f);
  EXPECT_FLOAT_EQ(image.position_y, 0.f);
}

TEST_F(DisplayListBuilderTest, BackgroundImagePreservesSizeModeAndPosition) {
  for (auto size_mode :
       {BackgroundSizeMode::kCover, BackgroundSizeMode::kContain}) {
    SCOPED_TRACE(static_cast<int32_t>(size_mode));
    DisplayListBuilder builder;
    builder.BackgroundImage(fml::MakeRefCounted<PaintImage>(42), 1, 2, 0, 1,
                            size_mode, 0.5f, 0.25f);
    auto list = builder.Build();
    DisplayListReader reader(list);
    ASSERT_TRUE(reader.HasNext());
    const auto& image = reader.Next().payload.background_image;
    EXPECT_EQ(image.size_mode, size_mode);
    EXPECT_FLOAT_EQ(image.position_x, 0.5f);
    EXPECT_FLOAT_EQ(image.position_y, 0.25f);
    EXPECT_FALSE(reader.HasNext());
  }
}

TEST_F(DisplayListBuilderTest, MaskPropertyUsesAppendOnlyScopesAndImages) {
  base::Vector<uint32_t> colors{0x00000000, 0xFF101010};
  base::Vector<float> stops{0.f, 1.f};
  RoundedRectangle rect;
  rect.SetWidth(100);
  rect.SetHeight(80);

  DisplayListBuilder mask_builder;
  int32_t index = -1;
  mask_builder.RecordBoxModel(rect, index)
      .BeginMaskLayer(MaskComposite::kAdd)
      .BackgroundImage(fml::MakeRefCounted<PaintImage>(42), 0, 0, 1, 0,
                       BackgroundSizeMode::kCover, .25f, .75f)
      .EndMaskLayer()
      .BeginMaskLayer(MaskComposite::kExclude)
      .LinearGradient(45, colors, stops, 0, 0, 1, 1)
      .EndMaskLayer()
      .BeginMaskLayer(MaskComposite::kSubtract)
      .RadialGradient(10, 20, 30, 40, colors, stops, 0, 0, 0, 0)
      .EndMaskLayer()
      .BeginMaskLayer(MaskComposite::kIntersect)
      .ConicGradient(25, 30, 90, colors, stops, 0, 0, 1, 1)
      .EndMaskLayer()
      .BeginMaskLayer(MaskComposite::kIntersect)
      .EndMaskLayer();

  builder_->MaskProperty(mask_builder.Build())
      .Begin(1, PlatformRendererType::kView, 0, 0, 100, 80)
      .Fill(0xFF00FF00, -1)
      .DrawView(2, 0, 0)
      .End();

  auto list = builder_->Build();
  ASSERT_EQ(list.GetSubtreePropertiesSize(), 1u);
  const auto& prop = list.GetSubtreePropertiesData()[0];
  EXPECT_EQ(prop.type, DisplayListSubtreePropertyOpType::kMask);
  EXPECT_EQ(prop.data.mask.has_mask, 1u);
  EXPECT_TRUE(list.Images().empty());

  const DisplayList* mask = list.GetMaskDisplayList();
  ASSERT_NE(mask, nullptr);
  EXPECT_EQ(mask->Images().size(), 1u);

  DisplayListReader reader(*mask);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kRecordBox);

  const auto& begin_image = reader.Next();
  ASSERT_EQ(begin_image.type, DisplayListOpType::kBeginMaskLayer);
  EXPECT_EQ(begin_image.payload.begin_mask_layer.composite,
            MaskComposite::kAdd);
  const auto& image = reader.Next();
  ASSERT_EQ(image.type, DisplayListOpType::kBackgroundImage);
  EXPECT_EQ(image.payload.background_image.image_id, 42);
  EXPECT_EQ(image.payload.background_image.size_mode,
            BackgroundSizeMode::kCover);
  EXPECT_FLOAT_EQ(image.payload.background_image.position_y, .75f);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEndMaskLayer);

  const auto& begin_linear = reader.Next();
  ASSERT_EQ(begin_linear.type, DisplayListOpType::kBeginMaskLayer);
  EXPECT_EQ(begin_linear.payload.begin_mask_layer.composite,
            MaskComposite::kExclude);
  const auto& linear = reader.Next();
  ASSERT_EQ(linear.type, DisplayListOpType::kLinearGradient);
  EXPECT_FLOAT_EQ(linear.payload.linear_gradient.angle, 45);
  ASSERT_NE(reader.Colors(linear), nullptr);
  EXPECT_EQ(reader.Colors(linear)[1], colors[1]);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEndMaskLayer);

  const auto& begin_radial = reader.Next();
  ASSERT_EQ(begin_radial.type, DisplayListOpType::kBeginMaskLayer);
  EXPECT_EQ(begin_radial.payload.begin_mask_layer.composite,
            MaskComposite::kSubtract);
  const auto& radial = reader.Next();
  ASSERT_EQ(radial.type, DisplayListOpType::kRadialGradient);
  EXPECT_FLOAT_EQ(radial.payload.radial_gradient.radius_y, 40);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEndMaskLayer);

  const auto& begin_conic = reader.Next();
  ASSERT_EQ(begin_conic.type, DisplayListOpType::kBeginMaskLayer);
  EXPECT_EQ(begin_conic.payload.begin_mask_layer.composite,
            MaskComposite::kIntersect);
  const auto& conic = reader.Next();
  ASSERT_EQ(conic.type, DisplayListOpType::kConicGradient);
  EXPECT_FLOAT_EQ(conic.payload.conic_gradient.angle, 90);
  ASSERT_NE(reader.Stops(conic), nullptr);
  EXPECT_FLOAT_EQ(reader.Stops(conic)[1], 1);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEndMaskLayer);

  const auto& begin_transparent = reader.Next();
  ASSERT_EQ(begin_transparent.type, DisplayListOpType::kBeginMaskLayer);
  EXPECT_EQ(begin_transparent.payload.begin_mask_layer.composite,
            MaskComposite::kIntersect);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kEndMaskLayer);
  EXPECT_FALSE(reader.HasNext());

  // Content list stays free of mask ops.
  DisplayListReader content_reader(list);
  EXPECT_EQ(content_reader.Next().type, DisplayListOpType::kBegin);
  EXPECT_EQ(content_reader.Next().type, DisplayListOpType::kFill);
  EXPECT_EQ(content_reader.Next().type, DisplayListOpType::kDrawView);
  EXPECT_EQ(content_reader.Next().type, DisplayListOpType::kEnd);
  EXPECT_FALSE(content_reader.HasNext());

  list.ClearSubtreeProperties();
  EXPECT_EQ(list.GetMaskDisplayList(), nullptr);

  DisplayListBuilder reset_builder;
  reset_builder.MaskProperty(nullptr);
  auto reset_list = reset_builder.Build();
  ASSERT_EQ(reset_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(reset_list.GetSubtreePropertiesData()[0].type,
            DisplayListSubtreePropertyOpType::kMask);
  EXPECT_EQ(reset_list.GetSubtreePropertiesData()[0].data.mask.has_mask, 0u);
  EXPECT_EQ(reset_list.GetMaskDisplayList(), nullptr);

  DisplayListBuilder empty_builder;
  empty_builder.MaskProperty(DisplayList());
  auto empty_list = empty_builder.Build();
  ASSERT_EQ(empty_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(empty_list.GetSubtreePropertiesData()[0].type,
            DisplayListSubtreePropertyOpType::kMask);
  EXPECT_EQ(empty_list.GetSubtreePropertiesData()[0].data.mask.has_mask, 0u);
  EXPECT_EQ(empty_list.GetMaskDisplayList(), nullptr);

  DisplayListBuilder clear_builder;
  DisplayListBuilder mask_for_clear;
  mask_for_clear.BeginMaskLayer(MaskComposite::kAdd).EndMaskLayer();
  clear_builder.MaskProperty(mask_for_clear.Build());
  auto clear_list = clear_builder.Build();
  EXPECT_NE(clear_list.GetMaskDisplayList(), nullptr);
  clear_list.Clear();
  EXPECT_EQ(clear_list.GetMaskDisplayList(), nullptr);
}

TEST_F(DisplayListBuilderTest, LinearGradientOperation) {
  base::Vector<uint32_t> colors;
  colors.push_back(0xFFFF0000);
  colors.push_back(0xFF00FF00);
  colors.push_back(0xFF0000FF);

  base::Vector<float> stops;
  stops.push_back(0.0f);
  stops.push_back(0.5f);
  stops.push_back(1.0f);

  builder_->LinearGradient(45.0f, colors, stops, 0, 1, 1, 1);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kLinearGradient);
  EXPECT_EQ(item.payload.linear_gradient.color_count, 3u);
  EXPECT_EQ(item.payload.linear_gradient.stop_count, 3u);
  EXPECT_FLOAT_EQ(item.payload.linear_gradient.angle, 45.0f);
  EXPECT_EQ(item.payload.linear_gradient.tiling_index, 0);
  EXPECT_EQ(item.payload.linear_gradient.clip_index, 1);
  EXPECT_EQ(item.payload.linear_gradient.repeat_x, 1);
  EXPECT_EQ(item.payload.linear_gradient.repeat_y, 1);

  const uint32_t* read_colors = reader.Colors(item);
  ASSERT_NE(read_colors, nullptr);
  EXPECT_EQ(read_colors[0], 0xFFFF0000);
  EXPECT_EQ(read_colors[1], 0xFF00FF00);
  EXPECT_EQ(read_colors[2], 0xFF0000FF);

  const float* read_stops = reader.Stops(item);
  ASSERT_NE(read_stops, nullptr);
  EXPECT_FLOAT_EQ(read_stops[0], 0.0f);
  EXPECT_FLOAT_EQ(read_stops[1], 0.5f);
  EXPECT_FLOAT_EQ(read_stops[2], 1.0f);

  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, LinearGradientOperationEmpty) {
  base::Vector<uint32_t> colors;
  base::Vector<float> stops;

  builder_->LinearGradient(0.0f, colors, stops, -1, -1, 0, 0);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kLinearGradient);
  EXPECT_EQ(item.payload.linear_gradient.color_count, 0u);
  EXPECT_EQ(item.payload.linear_gradient.stop_count, 0u);
  EXPECT_EQ(reader.Colors(item), nullptr);
  EXPECT_EQ(reader.Stops(item), nullptr);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, LinearGradientRecordsOptionalInnerBox) {
  RoundedRectangle box;
  box.SetWidth(20);
  box.SetHeight(10);
  int32_t index;
  builder_->RecordBoxModel(box, index);
  ASSERT_EQ(index, 0);
  builder_->LinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, index, index,
                           1, 1, index);
  builder_->LinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, index, index,
                           1, 1);
  builder_->Fill(0xff00ff00, index);
  auto list = builder_->Build();
  DisplayListReader reader(list);
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(reader.Next().payload.linear_gradient.inner_clip_index_plus_one, 1);
  EXPECT_EQ(reader.Next().payload.linear_gradient.inner_clip_index_plus_one, 0);
  EXPECT_EQ(reader.Next().payload.fill.color, 0xff00ff00);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, RadialGradientOperation) {
  base::Vector<uint32_t> colors{0xFFFF0000, 0xFF0000FF};
  base::Vector<float> stops{0.0f, 1.0f};
  builder_->RadialGradient(40.0f, 30.0f, 50.0f, 35.0f, colors, stops, 0, 1, 1,
                           0);

  DisplayList display_list = builder_->Build();
  DisplayListReader reader(display_list);
  ASSERT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kRadialGradient);
  EXPECT_FLOAT_EQ(item.payload.radial_gradient.center_x, 40.0f);
  EXPECT_FLOAT_EQ(item.payload.radial_gradient.radius_y, 35.0f);
  EXPECT_EQ(item.payload.radial_gradient.repeat_x, 1);
  EXPECT_EQ(item.payload.radial_gradient.repeat_y, 0);
  ASSERT_NE(reader.Colors(item), nullptr);
  ASSERT_NE(reader.Stops(item), nullptr);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, BoxShadowOperation) {
  builder_->BoxShadow(0, 1, 0x80000000, 10.0f,
                      DisplayListBuilder::BoxShadowClipMode::kOutset);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kBoxShadow);
  EXPECT_EQ(item.payload.box_shadow.shadow_box_index, 0);
  EXPECT_EQ(item.payload.box_shadow.clip_box_index, 1);
  EXPECT_EQ(item.payload.box_shadow.color, 0x80000000);
  EXPECT_FLOAT_EQ(item.payload.box_shadow.blur_radius, 10.0f);
  EXPECT_EQ(item.payload.box_shadow.clip_mode, 0);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, BoxShadowInsetOperation) {
  builder_->BoxShadow(0, 1, 0x80000000, 10.0f,
                      DisplayListBuilder::BoxShadowClipMode::kInset);

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& item = reader.Next();
  EXPECT_EQ(item.type, DisplayListOpType::kBoxShadow);
  EXPECT_EQ(item.payload.box_shadow.clip_mode, 1);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, OpacityOperation) {
  builder_->Opacity(0.5f);

  DisplayList display_list = builder_->Build();

  const SubtreeProperty* subtree_properties_data =
      display_list.GetSubtreePropertiesData();

  EXPECT_NE(subtree_properties_data, nullptr);
  EXPECT_EQ(display_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(subtree_properties_data[0].type,
            DisplayListSubtreePropertyOpType::kOpacity);
  EXPECT_FLOAT_EQ(subtree_properties_data[0].data.opacity, 0.5f);
}

TEST_F(DisplayListBuilderTest, FilterOperation) {
  starlight::FilterData filter;
  filter.type = starlight::FilterType::kGrayscale;
  filter.amount = starlight::NLength::MakePercentageNLength(25.f);
  builder_->Filter(filter);

  DisplayList display_list = builder_->Build();
  const SubtreeProperty* subtree_properties_data =
      display_list.GetSubtreePropertiesData();

  ASSERT_NE(subtree_properties_data, nullptr);
  ASSERT_EQ(display_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(subtree_properties_data[0].type,
            DisplayListSubtreePropertyOpType::kFilter);
  EXPECT_EQ(subtree_properties_data[0].data.filter.type,
            static_cast<int32_t>(starlight::FilterType::kGrayscale));
  EXPECT_FLOAT_EQ(subtree_properties_data[0].data.filter.amount, 0.25f);
}

TEST_F(DisplayListBuilderTest, MarkRootNeedClipBounds) {
  builder_->MarkRootNeedClipBounds();

  DisplayList display_list = builder_->Build();

  EXPECT_TRUE(display_list.RootNeedClipBounds());
}

TEST_F(DisplayListBuilderTest, ClearBuilder) {
  builder_->Begin(0, PlatformRendererType::kView, 0.0f, 0.0f, 100.0f, 100.0f)
      .Fill(0xFF0000FF)
      .End();

  DisplayList display_list = builder_->Build();
  EXPECT_EQ(display_list.GetContentItemsSize(), 3u);

  builder_->Clear();

  DisplayList cleared_list = builder_->Build();
  EXPECT_EQ(cleared_list.GetContentItemsSize(), 0u);
}

TEST_F(DisplayListBuilderTest, ReserveBuilder) {
  builder_->Reserve(100);

  DisplayList display_list = builder_->Build();
  EXPECT_EQ(display_list.GetContentItemsSize(), 0u);
}

TEST_F(DisplayListBuilderTest, ComplexScene) {
  builder_->Begin(0, PlatformRendererType::kView, 0.0f, 0.0f, 100.0f, 100.0f)
      .Fill(0xFF0000FF)
      .End();

  DisplayList display_list = builder_->Build();

  DisplayListReader reader(display_list);
  EXPECT_TRUE(reader.HasNext());
  const auto& begin = reader.Next();
  EXPECT_EQ(begin.type, DisplayListOpType::kBegin);
  EXPECT_EQ(begin.payload.begin.id, 0);
  EXPECT_EQ(begin.payload.begin.type,
            static_cast<int32_t>(PlatformRendererType::kView));

  EXPECT_TRUE(reader.HasNext());
  const auto& fill = reader.Next();
  EXPECT_EQ(fill.type, DisplayListOpType::kFill);
  EXPECT_EQ(fill.payload.fill.color, 0xFF0000FF);

  EXPECT_TRUE(reader.HasNext());
  const auto& end = reader.Next();
  EXPECT_EQ(end.type, DisplayListOpType::kEnd);

  EXPECT_FALSE(reader.HasNext());
}

TEST_F(DisplayListBuilderTest, RenderOffset) {
  DisplayListBuilder offset_builder(5.0f, 10.0f);
  DisplayList display_list = offset_builder.Build();

  const float* offset = display_list.GetRenderOffset();
  EXPECT_FLOAT_EQ(offset[0], 5.0f);
  EXPECT_FLOAT_EQ(offset[1], 10.0f);
}

TEST_F(DisplayListBuilderTest, MoveSemantics) {
  auto builder1 = std::make_unique<DisplayListBuilder>();
  builder1->Fill(0xFF0000FF);

  DisplayListBuilder builder2 = std::move(*builder1);

  DisplayList display_list = builder2.Build();
  EXPECT_EQ(display_list.GetContentItemsSize(), 1u);
}

TEST_F(DisplayListBuilderTest, ContentItemsExposeContiguousPodBuffer) {
  builder_
      ->Begin(101, PlatformRendererType::kView, 1.25f, 2.5f, 300.75f, 400.5f)
      .Fill(0xFFA1B2C3, 7)
      .DrawView(202, 3.25f, -4.5f)
      .End();

  DisplayList display_list = builder_->Build();
  ASSERT_EQ(display_list.GetContentItemsSize(), 4u);
  ASSERT_EQ(display_list.GetContentItemsByteSize(),
            4u * sizeof(DisplayListItem));

  const auto* items = reinterpret_cast<const DisplayListItem*>(
      display_list.GetContentItemsData());
  ASSERT_NE(items, nullptr);
  EXPECT_EQ(items[0].type, DisplayListOpType::kBegin);
  EXPECT_EQ(items[0].payload.begin.id, 101);
  EXPECT_FLOAT_EQ(items[0].payload.begin.w, 300.75f);
  EXPECT_EQ(items[1].type, DisplayListOpType::kFill);
  EXPECT_EQ(items[1].payload.fill.color, 0xFFA1B2C3u);
  EXPECT_EQ(items[1].payload.fill.clip_index, 7);
  EXPECT_EQ(items[2].type, DisplayListOpType::kDrawView);
  EXPECT_EQ(items[2].payload.draw_view.view_id, 202);
  EXPECT_FLOAT_EQ(items[2].payload.draw_view.offset_x, 3.25f);
  EXPECT_FLOAT_EQ(items[2].payload.draw_view.offset_y, -4.5f);
  EXPECT_EQ(items[3].type, DisplayListOpType::kEnd);
}

TEST_F(DisplayListBuilderTest, SubtreePropertyABI) {
  static_assert(sizeof(SubtreeProperty) == 68,
                "SubtreeProperty size must remain stable");
  static_assert(offsetof(SubtreeProperty, data.filter.type) == 4,
                "filter.type must be at offset 4");
  static_assert(offsetof(SubtreeProperty, data.filter.amount) == 8,
                "filter.amount must be at offset 8");
  static_assert(std::is_trivially_copyable<SubtreeProperty>::value,
                "SubtreeProperty must be trivially copyable");

  SUCCEED();
}

static std::string BuilderDrawingState(const DisplayListBuilder& builder) {
  const auto& list = builder.CurrentDisplayList();
  const auto hex = [](const uint8_t* bytes, size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (size_t i = 0; i < size; ++i) {
      result += digits[bytes[i] >> 4];
      result += digits[bytes[i] & 15];
    }
    return result;
  };
  return "{\"boxes\":" + std::to_string(builder.BoxModelCount()) +
         ",\"items\":\"" +
         hex(list.GetContentItemsData(), list.GetContentItemsByteSize()) +
         "\",\"data\":\"" +
         hex(list.GetContentData(), list.GetContentDataSize()) +
         "\",\"properties\":\"" +
         hex(reinterpret_cast<const uint8_t*>(list.GetSubtreePropertiesData()),
             list.GetSubtreePropertiesSize() * sizeof(SubtreeProperty)) +
         "\",\"root_clip\":" + (list.RootNeedClipBounds() ? "true" : "false") +
         ",\"dx\":" + std::to_string(list.GetRenderOffset()[0]) +
         ",\"dy\":" + std::to_string(list.GetRenderOffset()[1]) + "}";
}

#if defined(ENABLE_CLAY_FRAGMENT)
TEST_F(DisplayListBuilderTest, RecorderReceivesRebasedCachedFills) {
  struct Recorder final : DisplayListRecorder {
    void Record(const DisplayListItem& item) override {
      if (item.type == DisplayListOpType::kFill) {
        fills.push_back(item.payload.fill.clip_index);
      }
    }
    void Finish(bool clip) override { clip_bounds = clip; }
    std::vector<int32_t> fills;
    bool clip_bounds = false;
  };

  RoundedRectangle box;
  int32_t index;
  DisplayListBuilder cached;
  cached.RecordBoxModel(box, index).Fill(0xff0000ff, index);

  builder_->SetRecorder(std::make_unique<Recorder>());
  builder_->Begin(1, PlatformRendererType::kView, 0, 0, 32, 32)
      .RecordBoxModel(box, index)
      .Fill(0xffff0000, index);
  ASSERT_TRUE(builder_->AppendDrawingContent(cached.Build()));
  auto list = builder_->End().MarkRootNeedClipBounds().Build();
  const auto* recorder = static_cast<const Recorder*>(list.GetRecorder());
  ASSERT_NE(recorder, nullptr);
  EXPECT_EQ(recorder->fills, (std::vector<int32_t>{0, 1}));
  EXPECT_TRUE(recorder->clip_bounds);
}
#endif

TEST(DisplayListBuilderDrawingAppendTest, TwoAppendsThenNextBox) {
  RoundedRectangle box;
  box.SetX(5);
  box.SetWidth(30);
  box.SetHeight(20);
  int32_t index;
  DisplayListBuilder source_builder;
  source_builder.RecordBoxModel(box, index);
  source_builder.LinearGradient(90, {0xff112233, 0xff445566}, {0, 1}, 0, 0, 1,
                                1, 0);
  auto source = source_builder.Build();
  const std::vector<uint8_t> source_items(
      source.GetContentItemsData(),
      source.GetContentItemsData() + source.GetContentItemsByteSize());
  const std::vector<uint8_t> source_data(
      source.GetContentData(),
      source.GetContentData() + source.GetContentDataSize());
  DisplayListBuilder builder(3, 4);
  builder.RecordBoxModel(box, index);
  builder.LinearGradient(180, {0xffaabbcc, 0xffddeeff}, {0, 1}, 0, 0, 1, 1);
  ASSERT_TRUE(builder.AppendDrawingContent(source));
  ASSERT_TRUE(builder.AppendDrawingContent(source));
  EXPECT_EQ(builder.BoxModelCount(), 3u);
  ::testing::Test::RecordProperty("appended", BuilderDrawingState(builder));
  builder.RecordBoxModel(box, index);
  EXPECT_EQ(index, 3);
  auto list = builder.Build();
  ASSERT_EQ(list.GetContentItemsSize(), 7u);
  EXPECT_EQ(list.GetContentDataSize(), 48u);
  DisplayListReader reader(list);
  for (int32_t base = 0; base < 3; ++base) {
    EXPECT_EQ(reader.Next().type, DisplayListOpType::kRecordBox);
    const auto& gradient = reader.Next();
    EXPECT_EQ(gradient.payload.linear_gradient.tiling_index, base);
    EXPECT_EQ(gradient.payload.linear_gradient.clip_index, base);
    EXPECT_EQ(gradient.payload.linear_gradient.inner_clip_index_plus_one,
              base == 0 ? 0 : base + 1);
    EXPECT_EQ(gradient.payload.linear_gradient.color_count_offset,
              static_cast<uint32_t>(base * 16));
    EXPECT_EQ(gradient.payload.linear_gradient.stop_count_offset,
              static_cast<uint32_t>(base * 16 + 8));
    ASSERT_NE(reader.Colors(gradient), nullptr);
    EXPECT_EQ(reader.Colors(gradient)[0],
              base == 0 ? 4289379276u : 0xff112233u);
    EXPECT_EQ(reader.Stops(gradient)[1], 1);
  }
  EXPECT_EQ(reader.Next().type, DisplayListOpType::kRecordBox);
  EXPECT_FALSE(reader.HasNext());
  EXPECT_EQ(source_items,
            std::vector<uint8_t>(source.GetContentItemsData(),
                                 source.GetContentItemsData() +
                                     source.GetContentItemsByteSize()));
  EXPECT_EQ(source_data, std::vector<uint8_t>(source.GetContentData(),
                                              source.GetContentData() +
                                                  source.GetContentDataSize()));
}

TEST(DisplayListBuilderDrawingAppendTest, EmptyDoesNotAdvanceBoxCount) {
  DisplayListBuilder builder;
  DisplayList source;
  EXPECT_TRUE(builder.AppendDrawingContent(source));
  EXPECT_EQ(builder.BoxModelCount(), 0u);
  EXPECT_EQ(builder.CurrentDisplayList().GetContentItemsData(), nullptr);
  RoundedRectangle box;
  int32_t index;
  builder.RecordBoxModel(box, index);
  EXPECT_EQ(index, 0);
  EXPECT_TRUE(builder.AppendDrawingContent(source));
  EXPECT_EQ(builder.BoxModelCount(), 1u);
}

}  // namespace tasm
}  // namespace lynx

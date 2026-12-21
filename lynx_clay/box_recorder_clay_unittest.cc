// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/box_recorder_clay.h"

#include <cstdint>
#include <memory>

#include "base/include/fml/message_loop.h"
#include "clay/gfx/rendering_backend.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm {
namespace {

constexpr auto kView = PlatformRendererType::kView;
constexpr uint32_t kRed = 0xffff0000;
constexpr uint32_t kBlue = 0xff0000ff;

class BoxRecorderClayTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    queue = fml::MakeRefCounted<clay::GPUUnrefQueue>(
        fml::MessageLoop::GetCurrent().GetTaskRunner());
  }
  void TearDown() override { queue->Drain(); }

  fml::RefPtr<clay::GPUUnrefQueue> queue;
};

TEST_F(BoxRecorderClayTest, RestoresNestedClipsAcrossChildLayers) {
  RoundedRectangle clip;
  clip.SetRect({{2, 2}, {20, 20}});
  clip.SetRadiusXTopLeft(10);
  clip.SetRadiusYTopLeft(10);
  DisplayListBuilder list;
  list.Begin(1, kView, 30, 30, 32, 32).MarkRootNeedClipBounds();
  list.Begin(2, kView, 3, 3, 30, 30).ClipRect(clip).Fill(kRed);
  list.DrawView(7, 11, 12).Fill(kBlue).End();
  list.Begin(3, kView, 28, 28, 10, 10).Fill(kRed).End().End();

  auto content = RecordBoxContent(list.Build(), queue);
  ASSERT_TRUE(content);
  ASSERT_EQ(content->items.size(), 3u);
  const auto& child = std::get<RecordedContentClay::Child>(content->items[1]);
  ASSERT_EQ(child.clips.size(), 2u);
  EXPECT_EQ(child.clips.back().GetRect().Left(), 5);

  clay::GrSoftwareSurface surface(40, 40);
  surface.Clear(0);
  const auto& picture =
      std::get<std::unique_ptr<clay::Picture>>(content->items.back());
  surface.DrawPicture(picture->picture()->raw());
  surface.Flush();
  EXPECT_EQ(surface.GetPixelColor(15, 15), kBlue);
  EXPECT_EQ(surface.GetPixelColor(5, 5), 0u);
  EXPECT_EQ(surface.GetPixelColor(29, 29), kRed);
  EXPECT_EQ(surface.GetPixelColor(34, 34), 0u);
}

TEST_F(BoxRecorderClayTest, SkipsEmptyPicturesBetweenChildren) {
  DisplayListBuilder list;
  list.Begin(1, kView, 0, 0, 10, 10).Fill(0);
  list.DrawView(2, 0, 0).DrawView(3, 0, 0).End();
  auto content = RecordBoxContent(list.Build(), queue);
  ASSERT_TRUE(content);
  ASSERT_EQ(content->items.size(), 2u);
  EXPECT_EQ(std::get<RecordedContentClay::Child>(content->items[0]).id, 2);
  EXPECT_EQ(std::get<RecordedContentClay::Child>(content->items[1]).id, 3);
}

TEST_F(BoxRecorderClayTest, RejectsIncompleteOrUnsupportedContent) {
  DisplayListBuilder list;
  list.Begin(1, kView, 0, 0, 10, 10).Fill(kRed).DrawView(2, 0, 0);
  EXPECT_FALSE(RecordBoxContent(list.CurrentDisplayList(), queue));
  EXPECT_FALSE(RecordBoxContent(list.Fill(kBlue, 5).End().Build(), queue));
  EXPECT_FALSE(
      RecordBoxContent(DisplayListBuilder().DrawText(2, 0).Build(), queue));
}

}  // namespace
}  // namespace lynx::tasm

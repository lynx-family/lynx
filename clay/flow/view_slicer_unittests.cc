// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <unordered_map>

#include "clay/flow/embedded_views.h"
#include "clay/flow/view_slicer.h"
#include "clay/gfx/skity_to_skia_utils.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace testing {

namespace {
void AddSliceOfSize(
    std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>>& slices,
    int64_t id, skity::Rect rect) {
  slices[id] = std::make_unique<SkPictureEmbedderViewSlice>(rect);
  SkPaint paint;
  paint.setColor(SkColors::kBlack);
  slices[id]->canvas()->drawRect(clay::ConvertSkityRectToSkRect(rect), paint);
}

std::unique_ptr<EmbeddedViewParams> MakeParams(
    skity::Rect rect, EmbeddedViewPresentationKind presentation_kind =
                          EmbeddedViewPresentationKind::kPlatformView) {
  return std::make_unique<EmbeddedViewParams>(
      skity::Matrix::Translate(rect.X(), rect.Y()),
      skity::Vec2(rect.Width(), rect.Height()), MutatorsStack(),
      presentation_kind);
}

const OverlayData* FindOverlay(const std::vector<OverlayData>& overlays,
                               int64_t view_id) {
  for (const OverlayData& overlay : overlays) {
    if (overlay.view_id == view_id) {
      return &overlay;
    }
  }
  return nullptr;
}
}  // namespace

TEST(ViewSlicerTest, CanSlicerNonOverlappingViews) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(99, 99, 100, 100));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(50, 50, 60, 60));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_TRUE(computed_overlays.empty());
}

TEST(ViewSlicerTest, IgnoresFractionalOverlaps) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 50.49, 50.49));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(50.5, 50.5, 100, 100));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_TRUE(computed_overlays.empty());
}

TEST(ViewSlicerTest, MixedHitsKeepOuterEdgeOnlyForInteriorOverlap) {
  const auto bounds = skity::Rect::MakeWH(64, 64);
  SkPictureRecorder recorder;
  auto* canvas =
      recorder.beginRecording(clay::ConvertSkityRectToSkRect(bounds));
  auto slice = std::make_unique<SkPictureEmbedderViewSlice>(bounds);
  SkPaint paint;
  // The first draw touches only the fractional left edge of the view.
  slice->canvas()->drawRect(SkRect::MakeLTRB(5, 15, 11, 20), paint);
  // The second draw crosses the right edge and must retain that edge pixel.
  slice->canvas()->drawRect(SkRect::MakeLTRB(40, 30, 55, 35), paint);
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  slices[1] = std::move(slice);
  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> params;
  params[1] = MakeParams(skity::Rect::MakeLTRB(10.5, 10, 50.5, 50));

  const auto overlays = SliceViews(canvas, {1}, slices, params);
  ASSERT_EQ(overlays.size(), 1u);
  EXPECT_EQ(overlays.front().rect, skity::Rect::MakeLTRB(40, 30, 51, 35));
}

TEST(ViewSlicerTest, ComputesOverlapWith1PV) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 50, 50));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(0, 0, 100, 100));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_EQ(computed_overlays.size(), 1u);
  auto overlay = FindOverlay(computed_overlays, 1);
  ASSERT_NE(overlay, nullptr);

  EXPECT_EQ(overlay->rect, skity::Rect::MakeLTRB(0, 0, 50, 50));
}

TEST(ViewSlicerTest, OverlayLayerUsesOwnBounds) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 10, 10));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(20, 30, 80, 90),
                              EmbeddedViewPresentationKind::kOverlayLayer);

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_EQ(computed_overlays.size(), 1u);
  auto overlay = FindOverlay(computed_overlays, 1);
  ASSERT_NE(overlay, nullptr);
  EXPECT_EQ(overlay->rect, skity::Rect::MakeLTRB(20, 30, 80, 90));
}

TEST(ViewSlicerTest, OverlayLayerDoesNotParticipateInPlatformIntersections) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1, 2};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 10, 10));
  AddSliceOfSize(slices, 2, skity::Rect::MakeLTRB(0, 0, 40, 40));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(0, 0, 40, 40),
                              EmbeddedViewPresentationKind::kOverlayLayer);
  view_params[2] = MakeParams(skity::Rect::MakeLTRB(80, 80, 90, 90));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_EQ(computed_overlays.size(), 1u);
  EXPECT_NE(FindOverlay(computed_overlays, 1), nullptr);
  EXPECT_EQ(FindOverlay(computed_overlays, 2), nullptr);
}

TEST(ViewSlicerTest, ComputesOverlapWith2PV) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1, 2};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 50, 50));
  AddSliceOfSize(slices, 2, skity::Rect::MakeLTRB(50, 50, 100, 100));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(0, 0, 50, 50));
  view_params[2] = MakeParams(skity::Rect::MakeLTRB(50, 50, 100, 100));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_EQ(computed_overlays.size(), 2u);

  auto overlay = FindOverlay(computed_overlays, 1);
  ASSERT_NE(overlay, nullptr);

  EXPECT_EQ(overlay->rect, skity::Rect::MakeLTRB(0, 0, 50, 50));

  overlay = FindOverlay(computed_overlays, 2);
  ASSERT_NE(overlay, nullptr);
  EXPECT_EQ(overlay->rect, skity::Rect::MakeLTRB(50, 50, 100, 100));
}

TEST(ViewSlicerTest, OverlappingTwoPVs) {
  SkPictureRecorder recorder;
  SkCanvas* canvas = recorder.beginRecording(SkRect::MakeLTRB(0, 0, 100, 100));
  std::vector<int64_t> composition_order = {1, 2};
  std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>> slices;
  // This embeded view overlaps both platform views:
  //
  //   [  A  [   ]]
  //   [_____[ C ]]
  //   [  B  [   ]]
  //   [          ]
  AddSliceOfSize(slices, 1, skity::Rect::MakeLTRB(0, 0, 0, 0));
  AddSliceOfSize(slices, 2, skity::Rect::MakeLTRB(0, 0, 100, 100));

  std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>> view_params;
  view_params[1] = MakeParams(skity::Rect::MakeLTRB(0, 0, 50, 50));
  view_params[2] = MakeParams(skity::Rect::MakeLTRB(50, 50, 100, 100));

  auto computed_overlays =
      SliceViews(canvas, composition_order, slices, view_params);

  EXPECT_EQ(computed_overlays.size(), 1u);

  auto overlay = FindOverlay(computed_overlays, 2);
  ASSERT_NE(overlay, nullptr);

  // We create a single overlay for both overlapping sections.
  EXPECT_EQ(overlay->rect, skity::Rect::MakeLTRB(0, 0, 100, 100));
}

}  // namespace testing
}  // namespace clay

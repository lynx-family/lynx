// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <memory>

#include "clay/common/graphics/drawable_image.h"
#include "clay/flow/compositor_context.h"
#include "clay/gfx/pixel_helper.h"
#include "clay/ui/common/isolate.h"
#include "clay/ui/compositing/frame_builder.h"
#include "clay/ui/compositing/pending_container_layer.h"
#include "clay/ui/compositing/pending_transform_layer.h"
#include "clay/ui/painter/painting_context.h"
#include "clay/ui/rendering/render_container.h"
#include "clay/ui/rendering/render_external_content.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "third_party/skia/include/core/SkImage.h"

namespace clay {

namespace {

fml::RefPtr<fml::TaskRunner> GetCurrentTaskRunner() {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  return fml::MessageLoop::GetCurrent().GetTaskRunner();
}

class BitmapDrawableImage final : public DrawableImage {
 public:
  explicit BitmapDrawableImage(const SkBitmap& bitmap)
      : width_(bitmap.width()),
        height_(bitmap.height()),
        image_(bitmap.asImage()) {}

  ImageType GetType() const override { return ImageType::kMock; }
  void SetFrameAvailableCallback(const fml::closure&) override {}
  void OnGrContextCreated() override {}
  void OnGrContextDestroyed() override {}
  void MarkNewFrameAvailable() override {}
  void OnDrawableImageUnregistered() override {}

  void Paint(PaintContext& context, const skity::Rect& bounds, bool freeze,
             const GrSamplingOptions& sampling, FitMode fit_mode) override {
    if (!image_ || !context.canvas) {
      return;
    }
    SkAutoCanvasRestore auto_restore(context.canvas, true);
    context.canvas->translate(bounds.X(), bounds.Y());
    SkRect dst_rect;
    switch (fit_mode) {
      case FitMode::kClipToBounds:
        dst_rect = SkRect::MakeWH(
            std::min(static_cast<int>(bounds.Width()), width_),
            std::min(static_cast<int>(bounds.Height()), height_));
        break;
      case FitMode::kScaleToFill:
        dst_rect = SkRect::MakeWH(bounds.Width(), bounds.Height());
        break;
    }
    SkRect src_rect = fit_mode == FitMode::kClipToBounds
                          ? dst_rect
                          : SkRect::MakeWH(width_, height_);
    context.canvas->drawImageRect(
        image_, src_rect, dst_rect, sampling, context.sk_paint,
        SkCanvas::SrcRectConstraint::kStrict_SrcRectConstraint);
  }

 private:
  int width_;
  int height_;
  sk_sp<SkImage> image_;
};

}  // namespace

namespace testing {

TEST(PaintingContextTest, Simple) {
  auto unref_queue = fml::MakeRefCounted<GPUUnrefQueue>(GetCurrentTaskRunner());
  auto render_object = std::make_unique<RenderContainer>();
  render_object->SetLeft(0);
  render_object->SetTop(0);
  render_object->SetWidth(100);
  render_object->SetHeight(100);
  auto root_layer = std::make_unique<PendingContainerLayer>();
  EXPECT_FALSE(root_layer->HasChildren());

  PaintingContext painting_context(root_layer.get(), render_object.get(),
                                   unref_queue);

  EXPECT_FALSE(painting_context.IsRecording());

  // Start recording.
  painting_context.GetGraphicsContext();
  EXPECT_TRUE(painting_context.IsRecording());
  EXPECT_TRUE(root_layer->HasChildren());

  painting_context.StopRecordingIfNeeded();
  EXPECT_FALSE(painting_context.IsRecording());
  root_layer = nullptr;
  unref_queue->Drain();
}

TEST(PaintingContextTest,
     PreservesOddPhysicalPixelRightmostColumnForDrawableImage) {
  constexpr int kTextureWidth = 201;
  constexpr int kTextureHeight = 16;
  constexpr float kDpr = 2.0f;
  const float clay_to_physical =
      (kPixelTypeClay == kPixelTypeLogical) ? kDpr : 1.0f;
  const float clay_width =
      (kPixelTypeClay == kPixelTypeLogical) ? 100.5f : 201.0f;
  const float clay_height =
      (kPixelTypeClay == kPixelTypeLogical) ? 8.0f : 16.0f;

  // Build an odd-pixel-wide texture whose rightmost column (x = 200) is red
  // and all remaining columns (x = 0..199) are blue.
  SkBitmap src_bitmap;
  src_bitmap.allocN32Pixels(kTextureWidth, kTextureHeight);
  src_bitmap.eraseColor(SK_ColorBLUE);
  SkCanvas src_canvas(src_bitmap);
  SkPaint red_paint;
  red_paint.setColor(SK_ColorRED);
  src_canvas.drawRect(SkRect::MakeXYWH(kTextureWidth - 1, 0, 1, kTextureHeight),
                      red_paint);

  auto drawable = std::make_shared<BitmapDrawableImage>(src_bitmap);
  auto unref_queue = fml::MakeRefCounted<GPUUnrefQueue>(GetCurrentTaskRunner());

  auto render_object = std::make_unique<RenderExternalContent>();
  render_object->SetLeft(0.0f);
  render_object->SetTop(0.0f);
  render_object->SetWidth(clay_width);
  render_object->SetHeight(clay_height);
  render_object->SetDrawableImageId(drawable->Id());
  render_object->SetFitMode(DrawableImage::FitMode::kClipToBounds);

  // Case 1: origin (0, 0), width 100.5 pt at 2x -> 201 px wide.
  {
    auto root_layer = std::make_unique<PendingTransformLayer>(
        skity::Matrix::Scale(clay_to_physical, clay_to_physical));
    PaintingContext painting_context(root_layer.get(), render_object.get(),
                                     unref_queue);
    render_object->Paint(painting_context, FloatPoint(0.0f, 0.0f));
    painting_context.StopRecordingIfNeeded();

    FrameBuilder frame_builder(skity::Vec2(kTextureWidth, kTextureHeight), kDpr,
                               unref_queue);
    frame_builder.BuildFrame(root_layer.get());
    auto layer_tree = frame_builder.TakeLayerTree();
    ASSERT_NE(layer_tree, nullptr);

    SkBitmap dst_bitmap;
    dst_bitmap.allocN32Pixels(kTextureWidth, kTextureHeight);
    dst_bitmap.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas dst_canvas(dst_bitmap);

    CompositorContext compositor_context;
    compositor_context.drawable_image_registry()->RegisterDrawableImage(
        drawable);
    auto frame = compositor_context.AcquireFrame(nullptr, &dst_canvas, nullptr,
                                                 skity::Matrix(), false, true);
    ASSERT_EQ(frame->Raster(*layer_tree, true, nullptr),
              RasterStatus::kSuccess);

    EXPECT_EQ(dst_bitmap.getColor(0, kTextureHeight / 2), SK_ColorBLUE);
    EXPECT_EQ(dst_bitmap.getColor(kTextureWidth - 2, kTextureHeight / 2),
              SK_ColorBLUE);
    EXPECT_EQ(dst_bitmap.getColor(kTextureWidth - 1, kTextureHeight / 2),
              SK_ColorRED);
  }

  // Case 2: sub-point offset 0.5 pt at 2x -> 1 px left margin, rightmost
  // colored column lands at x = 201.
  {
    const float offset_x = (kPixelTypeClay == kPixelTypeLogical) ? 0.5f : 1.0f;
    auto root_layer = std::make_unique<PendingTransformLayer>(
        skity::Matrix::Scale(clay_to_physical, clay_to_physical));
    PaintingContext painting_context(root_layer.get(), render_object.get(),
                                     unref_queue);
    render_object->Paint(painting_context, FloatPoint(offset_x, 0.0f));
    painting_context.StopRecordingIfNeeded();

    FrameBuilder frame_builder(skity::Vec2(kTextureWidth + 1, kTextureHeight),
                               kDpr, unref_queue);
    frame_builder.BuildFrame(root_layer.get());
    auto layer_tree = frame_builder.TakeLayerTree();
    ASSERT_NE(layer_tree, nullptr);

    SkBitmap dst_bitmap;
    dst_bitmap.allocN32Pixels(kTextureWidth + 1, kTextureHeight);
    dst_bitmap.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas dst_canvas(dst_bitmap);

    CompositorContext compositor_context;
    compositor_context.drawable_image_registry()->RegisterDrawableImage(
        drawable);
    auto frame = compositor_context.AcquireFrame(nullptr, &dst_canvas, nullptr,
                                                 skity::Matrix(), false, true);
    ASSERT_EQ(frame->Raster(*layer_tree, true, nullptr),
              RasterStatus::kSuccess);

    EXPECT_EQ(dst_bitmap.getColor(0, kTextureHeight / 2), SK_ColorTRANSPARENT);
    EXPECT_EQ(dst_bitmap.getColor(1, kTextureHeight / 2), SK_ColorBLUE);
    EXPECT_EQ(dst_bitmap.getColor(kTextureWidth, kTextureHeight / 2),
              SK_ColorRED);
  }

  unref_queue->Drain();
}

}  // namespace testing
}  // namespace clay

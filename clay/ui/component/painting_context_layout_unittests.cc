// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>
#include <memory>

#include "clay/gfx/pixel_helper.h"
#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/testing/ui_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {

class PaintingContextLayoutTest : public UITest {};

TEST_F_UI(PaintingContextLayoutTest,
          PreservesSubPointPhysicalPixelAlignedMetricsAt2x) {
  ViewportMetrics metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 2.0f;
  page_->SetViewportMetrics(metrics);

  auto owned_context = page_->GetViewContext() ? nullptr
                                               : std::make_unique<ViewContext>(
                                                     page_.get(), nullptr);
  ViewContext* view_context = page_->GetViewContext();
  ASSERT_NE(view_context, nullptr);

  constexpr int kPageId = 1;
  constexpr int kChildId = 2;
  ASSERT_TRUE(view_context->CreateView(kPageId, "page"));
  ASSERT_TRUE(view_context->CreateView(kChildId, "view"));
  view_context->AddView(kChildId, kPageId, 0);

  lynx::tasm::PaintingContextClay painting_context(view_context);
  const std::array<float, 4> paddings = {1.5f, 2.5f, 3.5f, 4.5f};
  const std::array<float, 4> margins = {0.5f, 1.5f, 2.5f, 3.5f};
  painting_context.UpdateLayout(kChildId, 8.5f, 5.5f, 9.0f, 16.0f,
                                paddings.data(), margins.data(), nullptr,
                                nullptr, nullptr, 0.0f, 0, false);

  BaseView* view = view_context->FindViewByViewId(kChildId);
  ASSERT_NE(view, nullptr);
  if constexpr (kPixelTypeClay == kPixelTypeLogical) {
    EXPECT_FLOAT_EQ(view->Left(), 8.5f);
    EXPECT_FLOAT_EQ(view->Top(), 5.5f);
    EXPECT_FLOAT_EQ(view->Width(), 9.0f);
    EXPECT_FLOAT_EQ(view->Height(), 16.0f);
    EXPECT_FLOAT_EQ(view->PaddingLeft(), 1.5f);
    EXPECT_FLOAT_EQ(view->PaddingTop(), 2.5f);
    EXPECT_FLOAT_EQ(view->PaddingRight(), 3.5f);
    EXPECT_FLOAT_EQ(view->PaddingBottom(), 4.5f);
    EXPECT_FLOAT_EQ(view->MarginLeft(), 0.5f);

    // An off-grid coordinate still snaps via ViewContext ->
    // PageView::RoundPixels to the nearest 1 / DPR physical pixel
    // (8.3 * 2 = 16.6 -> 17 / 2 = 8.5).
    painting_context.UpdateLayout(kChildId, 8.3f, 5.2f, 9.0f, 16.0f,
                                  paddings.data(), margins.data(), nullptr,
                                  nullptr, nullptr, 0.0f, 0, false);
    EXPECT_FLOAT_EQ(view->Left(), 8.5f);
    EXPECT_FLOAT_EQ(view->Top(), 5.0f);
  } else {
    // On physical-pixel platforms (non-headless Android), UpdateLayout inputs
    // are already in physical pixels and RoundPixels rounds to whole integers.
    EXPECT_FLOAT_EQ(view->Left(), 9.0f);
    EXPECT_FLOAT_EQ(view->Top(), 6.0f);
    EXPECT_FLOAT_EQ(view->Width(), 9.0f);
    EXPECT_FLOAT_EQ(view->Height(), 16.0f);
    EXPECT_FLOAT_EQ(view->PaddingLeft(), 2.0f);
    EXPECT_FLOAT_EQ(view->PaddingTop(), 3.0f);
    EXPECT_FLOAT_EQ(view->PaddingRight(), 4.0f);
    EXPECT_FLOAT_EQ(view->PaddingBottom(), 5.0f);
    EXPECT_FLOAT_EQ(view->MarginLeft(), 1.0f);

    painting_context.UpdateLayout(kChildId, 8.3f, 5.2f, 9.0f, 16.0f,
                                  paddings.data(), margins.data(), nullptr,
                                  nullptr, nullptr, 0.0f, 0, false);
    EXPECT_FLOAT_EQ(view->Left(), 8.0f);
    EXPECT_FLOAT_EQ(view->Top(), 5.0f);
  }

  view_context->RemoveView(kChildId, kPageId);
  view_context->DestroyView(kChildId);
}

TEST_F_UI(PaintingContextLayoutTest,
          SnapsToFractionalScaleFactorPhysicalGridAt150Percent) {
  ViewportMetrics metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 1.5f;
  page_->SetViewportMetrics(metrics);

  auto owned_context = page_->GetViewContext() ? nullptr
                                               : std::make_unique<ViewContext>(
                                                     page_.get(), nullptr);
  ViewContext* view_context = page_->GetViewContext();
  ASSERT_NE(view_context, nullptr);

  constexpr int kPageId = 10;
  constexpr int kChildId = 11;
  ASSERT_TRUE(view_context->CreateView(kPageId, "page"));
  ASSERT_TRUE(view_context->CreateView(kChildId, "view"));
  view_context->AddView(kChildId, kPageId, 0);

  lynx::tasm::PaintingContextClay painting_context(view_context);

  // At 150% DPI (1.5x), 1 physical pixel = 2/3 DIP and 2 physical pixels = 4/3
  // DIP. Whole-integer rounding would distort 2/3 DIP into 1.0 DIP (1.5 px).
  const float one_physical_px = 2.0f / 3.0f;
  const float two_physical_px = 4.0f / 3.0f;
  const std::array<float, 4> paddings = {one_physical_px, two_physical_px,
                                         one_physical_px, two_physical_px};
  const std::array<float, 4> margins = {0.0f, 0.0f, 0.0f, 0.0f};
  painting_context.UpdateLayout(kChildId, one_physical_px, two_physical_px,
                                two_physical_px, 16.0f, paddings.data(),
                                margins.data(), nullptr, nullptr, nullptr, 0.0f,
                                0, false);

  BaseView* view = view_context->FindViewByViewId(kChildId);
  ASSERT_NE(view, nullptr);
  if constexpr (kPixelTypeClay == kPixelTypeLogical) {
    EXPECT_NEAR(view->Left(), one_physical_px, 1e-5f);
    EXPECT_NEAR(view->Top(), two_physical_px, 1e-5f);
    EXPECT_NEAR(view->Width(), two_physical_px, 1e-5f);
    EXPECT_NEAR(view->PaddingLeft(), one_physical_px, 1e-5f);
    EXPECT_NEAR(view->PaddingTop(), two_physical_px, 1e-5f);
  } else {
    EXPECT_FLOAT_EQ(view->Left(), 1.0f);
    EXPECT_FLOAT_EQ(view->Top(), 1.0f);
    EXPECT_FLOAT_EQ(view->Width(), 1.0f);
    EXPECT_FLOAT_EQ(view->PaddingLeft(), 1.0f);
    EXPECT_FLOAT_EQ(view->PaddingTop(), 1.0f);
  }

  view_context->RemoveView(kChildId, kPageId);
  view_context->DestroyView(kChildId);
}

}  // namespace clay

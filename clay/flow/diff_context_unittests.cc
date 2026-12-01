// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/flow/testing/diff_context_test.h"

namespace clay {
namespace testing {

TEST_F(DiffContextTest, ClipAlignment) {
  MockLayerTree t1;
  t1.root()->Add(CreatePictureLayer(
      CreatePicture(skity::Rect::MakeLTRB(30, 30, 50, 50), 1)));
  auto damage =
      DiffLayerTree(t1, MockLayerTree(), skity::Rect::MakeEmpty(), 0, 0);
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(30, 30, 50, 50));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(30, 30, 50, 50));

  damage = DiffLayerTree(t1, MockLayerTree(), skity::Rect::MakeEmpty(), 1, 1);
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(30, 30, 50, 50));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(30, 30, 50, 50));

  damage = DiffLayerTree(t1, MockLayerTree(), skity::Rect::MakeEmpty(), 8, 1);
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(24, 30, 56, 50));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(24, 30, 56, 50));

  damage = DiffLayerTree(t1, MockLayerTree(), skity::Rect::MakeEmpty(), 1, 8);
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(30, 24, 50, 56));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(30, 24, 50, 56));

  damage = DiffLayerTree(t1, MockLayerTree(), skity::Rect::MakeEmpty(), 16, 16);
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(16, 16, 64, 64));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(16, 16, 64, 64));
}

TEST_F(DiffContextTest, RemovingChildAfterRetainingParentDamagesOnlyChild) {
  const auto left = skity::Rect::MakeLTRB(10, 10, 30, 30);
  const auto right = skity::Rect::MakeLTRB(70, 10, 90, 30);
  auto keep = CreatePictureLayer(CreatePicture(left, SK_ColorRED));
  auto remove = CreatePictureLayer(CreatePicture(right, SK_ColorBLUE));
  auto group = CreateContainerLayer({keep, remove});

  MockLayerTree first;
  first.root()->Add(group);
  EXPECT_EQ(DiffLayerTree(first, MockLayerTree()).frame_damage,
            skity::Rect::MakeLTRB(10, 10, 90, 30));

  MockLayerTree retained;
  retained.root()->Add(group);
  EXPECT_TRUE(DiffLayerTree(retained, first).frame_damage.IsEmpty());

  MockLayerTree last;
  auto replacement = CreateContainerLayer(keep);
  replacement->AssignOldLayer(group.get());
  last.root()->Add(replacement);
  const auto damage = DiffLayerTree(last, retained);
  EXPECT_EQ(damage.frame_damage, right);
  EXPECT_EQ(damage.buffer_damage, right);
}

TEST(DiffContextDamageTest, ChainedReadbacksExpandOnlyIntersectingDamage) {
  PaintRegionMap current, previous;
  DiffContext context({100, 100}, 1, current, previous, false);
  context.MarkSubtreeDirty(skity::Rect::MakeLTRB(10, 10, 20, 20));
  context.AddReadbackRegion(skity::Rect::MakeLTRB(15, 10, 30, 20));
  // Reached only through the first readback.
  context.AddReadbackRegion(skity::Rect::MakeLTRB(25, 10, 40, 20));
  // Reached only by the accumulated buffer damage, not by the frame.
  context.AddReadbackRegion(skity::Rect::MakeLTRB(70, 10, 85, 20));
  context.AddReadbackRegion(skity::Rect::MakeLTRB(90, 90, 99, 99));
  const auto damage =
      context.ComputeDamage(skity::Rect::MakeLTRB(65, 10, 75, 20));
  EXPECT_EQ(damage.frame_damage, skity::Rect::MakeLTRB(10, 10, 40, 20));
  EXPECT_EQ(damage.buffer_damage, skity::Rect::MakeLTRB(10, 10, 85, 20));
}

TEST(DiffContextDamageTest, DynamicFlagsPropagateToAncestorsButNotSiblings) {
  PaintRegionMap current, previous;
  DiffContext context({100, 100}, 1, current, previous, false);
  {
    DiffContext::AutoSubtreeRestore parent(&context);
    {
      DiffContext::AutoSubtreeRestore child(&context);
      context.MarkSubtreeHasDeferredImage();
      context.AddReadbackRegion(skity::Rect::MakeWH(10, 10));
    }
    {
      DiffContext::AutoSubtreeRestore sibling(&context);
      context.MarkSubtreeHasRasterAnimation();
      context.MarkSubtreeHasDrawableImageLayer();
      const auto region = context.CurrentSubtreeRegion();
      EXPECT_FALSE(region.has_deferred_image());
      EXPECT_FALSE(region.has_readback());
      EXPECT_TRUE(region.has_animation());
      EXPECT_TRUE(region.has_drawable_image());
    }
  }
  const auto root = context.CurrentSubtreeRegion();
  EXPECT_TRUE(root.has_readback());
  EXPECT_TRUE(root.has_deferred_image());
  EXPECT_TRUE(root.has_animation());
  EXPECT_TRUE(root.has_drawable_image());
}

}  // namespace testing
}  // namespace clay

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

#include "core/renderer/dom/fragment/display_list_builder.h"
#include "gfx/testing/path_stream_impl.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm {
namespace {

class TestPlatformRenderer : public PlatformRendererImpl {
 public:
  explicit TestPlatformRenderer(int id)
      : PlatformRendererImpl(id, PlatformRendererType::kView, base::String()) {}

  using PlatformRendererImpl::FlattenScrollClip;

  bool HasParent() const { return GetParent() != nullptr; }
  int projection_updates() const { return projection_updates_; }

  int remove_from_parent_count() const { return remove_from_parent_count_; }

 protected:
  void OnUpdateDisplayList(DisplayList) override {}
  void OnUpdateAttributes(const fml::RefPtr<PropBundle>&) override {}
  void OnAddChild(PlatformRenderer*, int, bool) override {}
  void OnRemoveFromParent(bool) override { ++remove_from_parent_count_; }
  void OnUpdateSubtreeProperties(const DisplayList&) override {}
  void OnApplyScrollProjection(const ScrollProjection&) override {
    ++projection_updates_;
  }

 private:
  int remove_from_parent_count_ = 0;
  int projection_updates_ = 0;
};

}  // namespace

#if LYNX_ENABLE_WEB_POSITIONING
TEST(PlatformRendererImplTest, NestedScrollClipsMoveInLocalCoordinates) {
  auto inner = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto outer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(3);
  using Mode = ScrollParent::Mode;
  layer->AddScrollParent({1, Mode::kFollow, -10, -20, 80, 60}, *inner);
  layer->AddScrollParent({2, Mode::kFollow, -25, -55, 75, 80}, *outer);
  EXPECT_EQ(layer->GetProjectedScrollParent(), inner.get());
  inner->UpdateScrollOffset(10, 20);
  outer->UpdateScrollOffset(30, 40);
  auto* state = layer->GetPlatformState();
  auto* projection = state->scroll_projection;
  ASSERT_NE(projection, nullptr);
  EXPECT_EQ(projection->offset, (std::array<float, 2>{-40, -60}));
  ASSERT_TRUE(projection->clip);
  EXPECT_EQ(*projection->clip, (std::array<float, 4>{15, 5, 80, 60}));
  outer->UpdateScrollOffset(30, 40);
  EXPECT_EQ(layer->projection_updates(), 2);
  outer->UpdateScrollOffset(20, 30);
  EXPECT_EQ(*projection->clip, (std::array<float, 4>{5, 0, 80, 60}));

  // After a paint reparent, only the inner offset is applied manually.
  layer->ClearScrollParents();
  layer->AddScrollParent({1, Mode::kFollow, -10, -20, 80, 60}, *inner);
  layer->AddScrollParent({2, Mode::kClipOnly, -25, -55, 75, 80}, *outer);
  layer->ApplyScrollProjection();
  EXPECT_EQ(projection->offset, (std::array<float, 2>{-10, -20}));
  EXPECT_EQ(*projection->clip, (std::array<float, 4>{5, 0, 80, 60}));
  layer->ClearScrollParents();
  layer->ApplyScrollProjection();
  EXPECT_EQ(state->scroll_projection, nullptr);
  EXPECT_EQ(layer->GetProjectedScrollParent(), nullptr);
  EXPECT_EQ(layer->projection_updates(), 5);
  inner->UpdateScrollOffset(40, 0);
  outer->UpdateScrollOffset(10, 60);
  EXPECT_EQ(layer->projection_updates(), 5);
}

TEST(PlatformRendererImplTest, IntersectRoundedViewportsAndResetClip) {
  auto source = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(3);
  using Mode = ScrollParent::Mode;
  ScrollParent parents[] = {
      {1, Mode::kFollow, 0, 0, 100, 80},
      ScrollParent::Radii(1, Mode::kRadiiX, {20, 20, 20, 20}),
      ScrollParent::Radii(1, Mode::kRadiiY, {20, 20, 20, 20}),
      {2, Mode::kOverflowClip, -20, -10, 100, 80},
      ScrollParent::Radii(2, Mode::kRadiiX, {0, 0, 30, 0}),
      ScrollParent::Radii(2, Mode::kRadiiY, {0, 0, 10, 0})};
  PlatformRendererImpl* sources[] = {source.get(), nullptr, nullptr,
                                     nullptr,      nullptr, nullptr};
  layer->SetScrollParents(parents, sources, 6, false);
  source->UpdateScrollOffset(0, 10);
  auto* projection = layer->GetPlatformState()->scroll_projection;
  ASSERT_TRUE(projection);
  ASSERT_TRUE(projection->rounded);
  EXPECT_FALSE(projection->Contains(2, 12));
  EXPECT_TRUE(projection->Contains(10, 20));
  EXPECT_FALSE(projection->Contains(78, 78));
  EXPECT_TRUE(projection->Contains(76, 72));
  EXPECT_FALSE(projection->Contains(85, 40));
  source->UpdateScrollOffset(0, 20);
  EXPECT_FALSE(projection->Contains(2, 22));
  EXPECT_TRUE(projection->Contains(10, 30));
  EXPECT_TRUE(projection->Contains(78, 78));

  // A square viewport restores the allocation-free rectangular fast path.
  layer->SetScrollParents(parents, sources, 1, false);
  layer->ApplyScrollProjection();
  EXPECT_FALSE(projection->rounded);
  EXPECT_TRUE(projection->Contains(2, 22));

  // An expired scroll link cannot leave its rounded corners on a sibling
  // viewport which remains attached.
  layer->SetScrollParents(parents, sources, 6, false);
  source = nullptr;
  layer->ApplyScrollProjection();
  ASSERT_TRUE(projection->clip);
  EXPECT_EQ(*projection->clip, (std::array<float, 4>{-20, -10, 80, 70}));
  EXPECT_TRUE(projection->Contains(1, 1));
  EXPECT_FALSE(projection->Contains(79, 69));
}

TEST(PlatformRendererImplTest, RetainRoundedShapesAndMoveTheirOrigins) {
  auto inner = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto outer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(3);
  using Mode = ScrollParent::Mode;
  ScrollParent parents[] = {
      {1, Mode::kFollow, 0, 0, 100, 100},
      ScrollParent::Radii(1, Mode::kRadiiX, {75, 0, 0, 0}),
      ScrollParent::Radii(1, Mode::kRadiiY, {32, 0, 0, 0}),
      {2, Mode::kClipOnly, 0, -5, 100, 100},
      ScrollParent::Radii(2, Mode::kRadiiX, {0, 0, 20, 0}),
      ScrollParent::Radii(2, Mode::kRadiiY, {0, 0, 40, 0})};
  PlatformRendererImpl* sources[] = {inner.get(), nullptr, nullptr,
                                     outer.get(), nullptr, nullptr};
  layer->SetScrollParents(parents, sources, 6, true);
  layer->ApplyScrollProjection();
  const auto* projection = layer->GetPlatformState()->scroll_projection;
  ASSERT_TRUE(projection);
  const auto* chain = projection->rounded;
  ASSERT_TRUE(chain);
  ASSERT_EQ(chain->shapes.size(), 2u);
  ASSERT_TRUE(projection->shapes_changed);
  EXPECT_TRUE(projection->clip_self_only);
  EXPECT_FALSE(projection->Contains(52, 0));
  EXPECT_TRUE(projection->Contains(75, 0));
  EXPECT_FALSE(projection->Contains(99, 94));
  EXPECT_FALSE(projection->Contains(100, 60));
  auto* shapes = chain->shapes.data();
  auto* origins = chain->origins.data();
  outer->UpdateScrollOffset(0, 20);
  inner->UpdateScrollOffset(3, 14);
  EXPECT_EQ(projection->rounded, chain);
  EXPECT_EQ(chain->shapes.data(), shapes);
  EXPECT_EQ(chain->origins.data(), origins);
  EXPECT_FALSE(projection->shapes_changed);
  EXPECT_EQ(chain->origins[0], (ScrollProjection::Point{3, 14}));
  EXPECT_EQ(chain->origins[1], (ScrollProjection::Point{3, 29}));
  EXPECT_EQ(projection->offset, (ScrollProjection::Point{-3, -14}));
  EXPECT_FALSE(projection->Contains(55, 28));
  EXPECT_TRUE(projection->Contains(55, 30));
  EXPECT_TRUE(projection->Contains(96, 98));

  // A repaint that repeats the same geometry does not resend the shapes.
  layer->SetScrollParents(parents, sources, 6, false);
  layer->ApplyScrollProjection();
  EXPECT_FALSE(projection->shapes_changed);
  EXPECT_FALSE(projection->clip_self_only);
  EXPECT_FALSE(chain->shapes[0].Contains(-1, 50));
  EXPECT_FALSE(chain->shapes[0].Contains(50, 100));

  parents[0].viewport.x = 8;
  layer->SetScrollParents(parents, sources, 6, false);
  layer->ApplyScrollProjection();
  EXPECT_FALSE(projection->shapes_changed);
  EXPECT_EQ(chain->origins[0][0], 11.f);
  parents[0].viewport.x = 0;
  // A radius-only update changes the clip without changing its source.
  parents[1] = ScrollParent::Radii(1, Mode::kRadiiX, {0, 0, 0, 0});
  layer->SetScrollParents(parents, sources, 6, false);
  layer->ApplyScrollProjection();
  EXPECT_TRUE(projection->shapes_changed);
  EXPECT_FALSE(projection->clip_self_only);
  EXPECT_TRUE(projection->Contains(3, 29));
  inner = nullptr;
  outer->UpdateScrollOffset(0, 15);
  ASSERT_TRUE(projection->rounded);
  ASSERT_EQ(projection->rounded->shapes.size(), 1u);
  EXPECT_TRUE(projection->shapes_changed);
  EXPECT_EQ(projection->rounded->origins[0], (ScrollProjection::Point{0, 10}));
  EXPECT_FALSE(projection->Contains(99, 108));
}

TEST(PlatformRendererImplTest, SingleMaskIsMaterializedOnlyOnRequest) {
  auto scroll = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  using Mode = ScrollParent::Mode;
  ScrollParent parents[] = {
      {1, Mode::kFollow, 0, 0, 100, 100},
      ScrollParent::Radii(1, Mode::kRadiiX, {40, 0, 0, 0}),
      ScrollParent::Radii(1, Mode::kRadiiY, {40, 0, 0, 0}),
      {2, Mode::kOverflowClip, -10, -10, 100, 100},
      ScrollParent::Radii(2, Mode::kRadiiX, {0, 0, 25, 0}),
      ScrollParent::Radii(2, Mode::kRadiiY, {0, 0, 25, 0})};
  PlatformRendererImpl* sources[] = {scroll.get(), nullptr, nullptr,
                                     nullptr,      nullptr, nullptr};
  layer->SetScrollParents(parents, sources, 6, false);
  scroll->UpdateScrollOffset(0, 5);
  const auto* projection = layer->GetPlatformState()->scroll_projection;
  ASSERT_TRUE(projection);
  EXPECT_FALSE(projection->GetOutline());
  const auto check = [&]() {
    EXPECT_FALSE(projection->Contains(1, 6));
    EXPECT_TRUE(projection->Contains(25, 25));
    EXPECT_FALSE(projection->Contains(89, 94));
    EXPECT_TRUE(projection->Contains(80, 80));
  };
  check();
  layer->FlattenScrollClip();
  ASSERT_TRUE(projection->GetOutline());
  check();
  auto contour = *projection->GetOutline();
  for (float offset : {10.f, 50.5f, 5.f, 10.f}) {
    scroll->UpdateScrollOffset(0, offset);
    EXPECT_FALSE(projection->GetOutline());
    layer->FlattenScrollClip();
    ASSERT_TRUE(projection->GetOutline());
    ASSERT_EQ(projection->GetOutline()->size(), contour.size());
    for (size_t i = 0; i < contour.size(); ++i) {
      EXPECT_FLOAT_EQ((*projection->GetOutline())[i][0], contour[i][0]);
      EXPECT_FLOAT_EQ((*projection->GetOutline())[i][1],
                      contour[i][1] + (offset - 5));
    }
  }
  EXPECT_FALSE(projection->Contains(25, 9));
  parents[1] = ScrollParent::Radii(1, Mode::kRadiiX, {0, 0, 0, 0});
  layer->SetScrollParents(parents, sources, 6, false);
  layer->ApplyScrollProjection();
  layer->FlattenScrollClip();
  EXPECT_TRUE(projection->Contains(1, 11));
  parents[1] = ScrollParent::Radii(1, Mode::kRadiiX, {40, 0, 0, 0});
  // Overlapping bounding boxes with no common point inside the arc.
  parents[3] = ScrollParent{2, Mode::kOverflowClip, 0, 0, 3, 3};
  layer->SetScrollParents(parents, sources, 4, false);
  layer->ApplyScrollProjection();
  EXPECT_FALSE(projection->Contains(2, 12));
  layer->FlattenScrollClip();
  EXPECT_FALSE(projection->GetOutline());
  ASSERT_TRUE(projection->clip);
  EXPECT_FALSE(projection->Contains(2, 12));
}

TEST(PlatformRendererImplTest, WideBorderKeepsTheOriginalHitRegion) {
  auto scroll = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  using Mode = ScrollParent::Mode;
  ScrollParent parents[] = {
      {1, Mode::kFollow, 0, 0, 80, 460},
      ScrollParent::Radii(1, Mode::kRadiiX, {0, 240, 0, 0}),
      ScrollParent::Radii(1, Mode::kRadiiY, {0, 240, 0, 0})};
  PlatformRendererImpl* sources[] = {scroll.get(), nullptr, nullptr};
  layer->SetScrollParents(parents, sources, 3, false);
  for (float y : {0.f, 45.f}) {
    scroll->UpdateScrollOffset(0, y);
    const auto* projection = layer->GetPlatformState()->scroll_projection;
    ASSERT_TRUE(projection);
    ASSERT_TRUE(projection->rounded);
    EXPECT_FLOAT_EQ(projection->rounded->shapes.front().RadiusScale(),
                    1.f / 3.f);
    EXPECT_FALSE(projection->Contains(40, y + 27));
    EXPECT_TRUE(projection->Contains(40, y + 148));
    layer->FlattenScrollClip();
    ASSERT_TRUE(projection->GetOutline());
    for (const auto& pt : *projection->GetOutline()) {
      EXPECT_GE(pt[0], 0.f);
      EXPECT_LE(pt[0], 80.f);
    }
    EXPECT_FALSE(projection->Contains(40, y + 27));
    EXPECT_TRUE(projection->Contains(40, y + 148));
  }
}

TEST(PlatformRendererImplTest, MovingOnlyOneClipInvalidatesTheMask) {
  auto inner = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto outer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(3);
  using Mode = ScrollParent::Mode;
  ScrollParent parents[] = {
      {1, Mode::kFollow, 0, 0, 80, 80},
      ScrollParent::Radii(1, Mode::kRadiiX, {0, 0, 10, 0}),
      ScrollParent::Radii(1, Mode::kRadiiY, {0, 0, 10, 0}),
      {2, Mode::kFollow, -10, -20, 100, 120},
      ScrollParent::Radii(2, Mode::kRadiiX, {40, 0, 0, 0}),
      ScrollParent::Radii(2, Mode::kRadiiY, {40, 0, 0, 0})};
  PlatformRendererImpl* sources[] = {inner.get(), nullptr, nullptr,
                                     outer.get(), nullptr, nullptr};
  layer->SetScrollParents(parents, sources, 6, false);
  layer->ApplyScrollProjection();
  layer->FlattenScrollClip();
  const auto* projection = layer->GetPlatformState()->scroll_projection;
  ASSERT_TRUE(projection);
  ASSERT_TRUE(projection->GetOutline());
  auto bounds = projection->clip;
  auto mask = *projection->GetOutline();
  EXPECT_TRUE(projection->Contains(2, 2));
  outer->UpdateScrollOffset(0, 20);
  layer->FlattenScrollClip();
  ASSERT_TRUE(projection->GetOutline());
  EXPECT_EQ(projection->clip, bounds);
  EXPECT_NE(*projection->GetOutline(), mask);
  EXPECT_FALSE(projection->Contains(2, 2));
  outer->UpdateScrollOffset(0, 0);
  layer->FlattenScrollClip();
  ASSERT_TRUE(projection->GetOutline());
  EXPECT_EQ(*projection->GetOutline(), mask);
  EXPECT_TRUE(projection->Contains(2, 2));
}

TEST(PlatformRendererImplTest, RefreshScrollGeometryAndRecycledSources) {
  auto source = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  ScrollParent parent{1, ScrollParent::Mode::kFollow, 0, 0, 20, 50};
  PlatformRendererImpl* sources[] = {source.get()};
  layer->SetScrollParents(&parent, sources, 1, false);
  source->UpdateScrollOffset(0, 8);
  const auto* projection = layer->GetPlatformState()->scroll_projection;
  ASSERT_TRUE(projection);
  EXPECT_EQ(projection->offset[1], -8);
  EXPECT_FALSE(projection->clip_self_only);
  parent.mode = ScrollParent::Mode::kClipOnly;
  parent.viewport.height = 25;
  layer->SetScrollParents(&parent, sources, 1, true);
  layer->ApplyScrollProjection();
  EXPECT_EQ(projection->offset[1], 0);
  EXPECT_TRUE(projection->clip_self_only);
  ASSERT_TRUE(projection->clip);
  EXPECT_EQ((*projection->clip)[3], 33);
  auto replacement = fml::MakeRefCounted<TestPlatformRenderer>(1);
  EXPECT_EQ(layer->GetProjectedScrollParent(), nullptr);
  parent.mode = ScrollParent::Mode::kFollow;
  sources[0] = replacement.get();
  layer->SetScrollParents(&parent, sources, 1, false);
  EXPECT_EQ(layer->GetProjectedScrollParent(), replacement.get());
  source->UpdateScrollOffset(0, 57);
  EXPECT_EQ(layer->projection_updates(), 2);
  replacement->UpdateScrollOffset(0, 3);
  EXPECT_EQ(layer->projection_updates(), 3);
  EXPECT_EQ((*projection->clip)[3], 28);
  EXPECT_EQ(projection->offset[1], -3);
  EXPECT_FALSE(projection->clip_self_only);
  layer->SetScrollParents(nullptr, nullptr, 0, false);
  layer->ApplyScrollProjection();
  EXPECT_EQ(layer->GetPlatformState()->scroll_projection, nullptr);
}

TEST(PlatformRendererImplTest, ScrollBindingsDoNotRetainDetachedLayers) {
  auto source = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto layer = fml::MakeRefCounted<TestPlatformRenderer>(2);
  const ScrollParent cancel{1, ScrollParent::Mode::kCompensate, 0, 0, 0, 0};
  layer->AddScrollParent(cancel, *source);
  EXPECT_EQ(layer->GetProjectedScrollParent(), nullptr);
  source->UpdateScrollOffset(15, 50);
  auto* state = layer->GetPlatformState();
  ASSERT_TRUE(state->scroll_projection);
  EXPECT_EQ(state->scroll_projection->offset, (std::array<float, 2>{15, 50}));
  EXPECT_FALSE(state->scroll_projection->clip);
  EXPECT_TRUE(source->HasOneRef());
  EXPECT_TRUE(layer->HasOneRef());
  source = nullptr;
  layer->ApplyScrollProjection();
  EXPECT_EQ(state->scroll_projection->offset, (std::array<float, 2>{0, 0}));
  layer->ClearScrollParents();
  source = fml::MakeRefCounted<TestPlatformRenderer>(1);
  layer->AddScrollParent(cancel, *source);
  layer = nullptr;
  source->UpdateScrollOffset(0, 30);
}

#endif  // LYNX_ENABLE_WEB_POSITIONING

TEST(PlatformRendererImplTest, ClearsChildParentWhenParentIsReleased) {
  auto parent = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto child = fml::MakeRefCounted<TestPlatformRenderer>(2);

  parent->AddChild(child);
  ASSERT_TRUE(child->HasParent());

  parent = nullptr;

  ASSERT_FALSE(child->HasParent());
  child->RemoveFromParent();
  EXPECT_EQ(child->remove_from_parent_count(), 0);
}

TEST(PlatformRendererImplTest, ClipPathPropertyOwnsOnlyTheCurrentResource) {
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(1);
  auto first = gfx::Path::MakeRect(10, 20, gfx::GetTestPathImplFactory());
  auto second = gfx::Path::MakeRect(30, 40, gfx::GetTestPathImplFactory());
  auto update = [&](fml::RefPtr<gfx::Path> path) {
    DisplayListBuilder builder;
    builder.ClipPathProperty(std::move(path), gfx::PathFillRule::kEvenOdd, 3,
                             4);
    renderer->UpdateDisplayList(builder.Build());
  };
  update(first);
  EXPECT_EQ(renderer->GetClipPath(), first.get());
  EXPECT_FALSE(first->HasOneRef());
  EXPECT_EQ(renderer->GetClipPathFillRule(), gfx::PathFillRule::kEvenOdd);
  EXPECT_EQ(renderer->GetClipPathOffset()[0], 3);
  EXPECT_EQ(renderer->GetClipPathOffset()[1], 4);
  update(second);
  EXPECT_TRUE(first->HasOneRef());
  EXPECT_FALSE(second->HasOneRef());
  EXPECT_EQ(renderer->GetClipPath(), second.get());
  renderer->UpdateDisplayList(DisplayList());
  EXPECT_EQ(renderer->GetClipPath(), second.get());
  update(nullptr);
  EXPECT_EQ(renderer->GetClipPath(), nullptr);
  EXPECT_TRUE(second->HasOneRef());
  update(first);
  renderer = nullptr;
  EXPECT_TRUE(first->HasOneRef());
}

}  // namespace lynx::tasm

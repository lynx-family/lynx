// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/json_parser.h"

#define private public
#define protected public

#include "core/list/decoupled_circular_linear_layout_manager.h"
#include "core/list/decoupled_list_container_impl.h"
#include "core/public/pipeline_option.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "testing/fiber_data_source.h"
#include "testing/mock_list_element.h"
#include "testing/utils.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace list {

class CircularLinearLayoutManagerTest : public ::testing::Test {
 protected:
  static constexpr float kInitialOffset = 524288.f;

  void SetUp() override {
    value_factory_ = std::make_shared<pub::PubValueFactoryDefault>();
    mock_list_element_ = std::make_unique<MockListElement>();
    mock_list_element_->layouts_unit_per_px_ = 1.f;
    list_container_impl_ = std::make_unique<ListContainerImpl>(
        mock_list_element_.get(), value_factory_);
    list_container_impl_->list_layout_manager_ =
        std::make_unique<CircularLinearLayoutManager>(
            list_container_impl_.get());
    list_container_impl_->list_layout_manager()->InitLayoutManager(
        list_container_impl_->list_children_helper(), Orientation::kVertical);
    list_adapter_ = list_container_impl_->list_adapter();
  }

  void ApplyFiberDataSource(const testing::FiberDataSource& data_source) {
    LIST_CONTAINER_DEFINE_PROP_LEPUS_VALUE(FiberUpdateListInfo,
                                           lepus::Value(data_source.Resolve()));
    EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, value));
    list_container_impl_->PropsUpdateFinish();
  }

  void Layout() {
    list_container_impl_->OnLayoutChildren(
        std::make_shared<tasm::PipelineOptions>());
  }

  void BindSynchronouslyWithHeight(uint32_t target_index, float height) {
    ON_CALL(*mock_list_element_,
            ComponentAtIndex(target_index, ::testing::_, ::testing::_))
        .WillByDefault(
            [this, height](uint32_t index, int64_t operation_id, bool) {
              const auto& key =
                  list_adapter_->GetItemHolderForIndex(index)->item_key();
              auto item = std::make_unique<MockListItemElement>(100 + index);
              item->height_ = height;
              mock_list_element_->AddListItemElement(key, std::move(item));
              auto options = std::make_shared<tasm::PipelineOptions>();
              options->operation_id = operation_id;
              options->has_layout = true;
              list_container_impl_->FinishBindItemHolder(
                  mock_list_element_->GetListItemElement(key), options);
              return true;
            });
  }

  CircularLinearLayoutManager* GetCircularLayoutManager() const {
    return static_cast<CircularLinearLayoutManager*>(
        list_container_impl_->list_layout_manager());
  }

  void InitAnchorTestLayout() {
    mock_list_element_->height_ = 150.f;
    ApplyFiberDataSource({
        .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                           {1, "B", 120},
                                           {2, "C", 80}}},
    });
    Layout();
  }

  void ExpectFrame(size_t frame_index, int item_index, float start, float end) {
    auto* manager = GetCircularLayoutManager();
    ASSERT_LT(frame_index, manager->frames_.size());
    const auto& frame = manager->frames_[frame_index];
    EXPECT_EQ(manager->GetItemHolderFromFrame(frame),
              list_adapter_->GetItemHolderForIndex(item_index));
    EXPECT_FLOAT_EQ(frame.start, start);
    EXPECT_FLOAT_EQ(frame.end, end);
  }

  std::unique_ptr<MockListElement> mock_list_element_;
  std::unique_ptr<ListContainerImpl> list_container_impl_;
  std::shared_ptr<pub::PubValueFactoryDefault> value_factory_;
  ListAdapter* list_adapter_{nullptr};
};

/**
 * Jump past the initial viewport. Even if synchronous measurement puts the
 * anchor entirely before the new viewport, this pass should fill it without
 * reporting a duplicate binding. All coordinates are relative to
 * kInitialOffset.
 *
 * 1. The initial layout binds only A through D.
 * The viewport is 200 units tall. Each of the five items measures 50 units.
 * With no gaps or preloading, A through D fill the viewport exactly. E has
 * no measurement or explicit estimate, so its estimated height defaults to
 * the viewport height of 200.
 *
 *          Item      Height
 *    0  ┌──────────┐          ← Initial viewport start
 *       │    A     │ 50
 *   50  ├──────────┤
 *       │    B     │ 50
 *  100  ├──────────┤
 *       │    C     │ 50
 *  150  ├──────────┤
 *       │    D     │ 50
 *  200  ├──────────┤          ← Initial viewport end
 *       │          │
 *       │    E     │ 200 (estimated)
 *       │          │
 *  390  │··········│          ← New viewport start
 *  400  └──────────┘
 *
 * 2. Jump directly to [390, 590).
 * All four previous frames are offscreen. The new viewport starts at 390,
 * inside E's estimated range [200, 400), so E becomes the anchor.
 * Synchronous binding reveals that E is only 50 units tall.
 *
 * If filling still starts at 200, E covers only [200, 250). E, A and B
 * all precede the viewport but reserve their holders for this pass. After
 * D ends at 450, filling wraps back to E. The duplicate binding check
 * stops the fill, leaving a gap of 140 units at the bottom [450, 590).
 *
 *       Estimated start   Move E to the viewport start
 *  200  ┌──────────┐
 *       │    E     │
 *  250  ├──────────┤
 *       │    A     │
 *  300  ├──────────┤
 *       │    B     │
 *  350  ├──────────┤
 *       │    C     │
 *  390  │··········│      ┌──────────┐ ← Viewport start
 *  400  ├──────────┤      │    E     │
 *  440  │    D     │      ├──────────┤
 *  450  └──────────┘      │    A     │
 *  490                    ├──────────┤
 *         Gap of 140      │    B     │
 *  540                    ├──────────┤
 *                         │    C     │
 *  590  ············      └──────────┘ ← Viewport end
 *
 * 3. Keep E as the anchor and move its start to 390.
 * The scroll offset stays at 390, and E, A, B and C fill the viewport
 * exactly. Anchor selection already bound E synchronously, so the fill
 * should reuse it without requesting another render.
 */
TEST_F(CircularLinearLayoutManagerTest,
       FillsViewportWhenJumpAnchorShrinksOutOfView) {
  mock_list_element_->height_ = 200.f;
  ApplyFiberDataSource({
      .insert_action_ =
          {.insert_ops_ = {{0, "A"}, {1, "B"}, {2, "C"}, {3, "D"}, {4, "E"}}},
  });
  // Register synchronous measurement callbacks for A through E. Binding
  // starts only when ComponentAtIndex is called.
  for (uint32_t index = 0; index < 5; ++index) {
    BindSynchronouslyWithHeight(index, 50.f);
  }
  // Only A through D fit in the initial viewport. E still uses the viewport
  // height as its estimate.
  Layout();
  auto* manager = GetCircularLayoutManager();
  ASSERT_EQ(manager->frames_.size(), 4u);
  auto* item_e = list_adapter_->GetItemHolderForIndex(4);
  ASSERT_NE(item_e, nullptr);
  ASSERT_FLOAT_EQ(item_e->height(), 200.f);

  // Anchor selection and filling both call BindItemHolder for E, but only
  // one call to ComponentAtIndex should reach the delegate.
  constexpr float kTarget = kInitialOffset + 390.f;
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(4, ::testing::_, ::testing::_))
      .Times(1);
  EXPECT_CALL(*mock_list_element_, OnErrorOccurred(::testing::_)).Times(0);
  list_container_impl_->ScrollByPlatformContainer(0.f, kTarget, 0.f, kTarget);

  // The offset stays fixed. E starts at the top of the viewport and C ends
  // exactly at the bottom.
  EXPECT_FLOAT_EQ(item_e->height(), 50.f);
  EXPECT_FLOAT_EQ(manager->content_offset(), kTarget);
  ASSERT_EQ(manager->frames_.size(), 4u);
  ExpectFrame(0, 4, kTarget, kTarget + 50.f);
  ExpectFrame(1, 0, kTarget + 50.f, kTarget + 100.f);
  ExpectFrame(2, 1, kTarget + 100.f, kTarget + 150.f);
  ExpectFrame(3, 2, kTarget + 150.f, kTarget + 200.f);
}

/**
 * Keep the estimated start if the anchor shrinks but remains partially
 * visible. All coordinates are relative to kInitialOffset.
 * A through D fill the initial viewport. E's estimated range is [200, 400).
 * After a jump to [390, 590), E measures 195 units, leaving [390, 395)
 * visible. Keep E at 200 and fill the remaining space from 395 with
 * A through D from the next cycle.
 *
 *  200  ┌──────────┐
 *       │    E     │ 195
 *  390  │··········│ ← Viewport start
 *  395  ├──────────┤
 *       │    A     │ 50
 *  445  ├──────────┤
 *       │    B     │ 50
 *  495  ├──────────┤
 *       │    C     │ 50
 *  545  ├──────────┤
 *       │    D     │ 50
 *  590  │··········│ ← Viewport end
 *  595  └──────────┘
 */
TEST_F(CircularLinearLayoutManagerTest,
       KeepsJumpAnchorPositionWhenPartiallyVisible) {
  mock_list_element_->height_ = 200.f;
  ApplyFiberDataSource({
      .insert_action_ =
          {.insert_ops_ = {{0, "A"}, {1, "B"}, {2, "C"}, {3, "D"}, {4, "E"}}},
  });
  for (uint32_t index = 0; index < 4; ++index) {
    BindSynchronouslyWithHeight(index, 50.f);
  }
  BindSynchronouslyWithHeight(4, 195.f);
  Layout();

  constexpr float kTarget = kInitialOffset + 390.f;
  list_container_impl_->ScrollByPlatformContainer(0.f, kTarget, 0.f, kTarget);

  auto* manager = GetCircularLayoutManager();
  EXPECT_FLOAT_EQ(manager->content_offset(), kTarget);
  ASSERT_EQ(manager->frames_.size(), 5u);
  // Only the last five units of E are visible. A in the next cycle should
  // start immediately after them.
  ExpectFrame(0, 4, kInitialOffset + 200.f, kTarget + 5.f);
  ExpectFrame(1, 0, kTarget + 5.f, kTarget + 55.f);
  ExpectFrame(4, 3, kTarget + 155.f, kTarget + 205.f);
}

/**
 * Adjust the anchor even when it ends exactly at the viewport start.
 * All coordinates are relative to kInitialOffset. The initial viewport is
 * 100 units tall and only A is bound. A jump to [200, 300) places the
 * viewport start inside B's estimated range [100, 300).
 *
 * B measures 100 units, so its range [100, 200) does not overlap the
 * viewport. Moving B to 200 fills the viewport. Neither anchor selection
 * nor filling should request C.
 *
 *  100  ┌────────────┐
 *       │ B measured │
 *  200  └────────────┘     ┌────────────┐ ← Viewport start
 *                          │ B adjusted │
 *  300                     └────────────┘ ← Viewport end
 */
TEST_F(CircularLinearLayoutManagerTest,
       SkipsBindingNextItemWhenJumpAnchorEndsAtViewportStart) {
  mock_list_element_->height_ = 100.f;
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A"}, {1, "B", 200}, {2, "C"}}},
  });
  BindSynchronouslyWithHeight(0, 100.f);
  BindSynchronouslyWithHeight(1, 100.f);
  Layout();

  constexpr float kTarget = kInitialOffset + 200.f;
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(1, ::testing::_, ::testing::_))
      .Times(1);
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(2, ::testing::_, ::testing::_))
      .Times(0);
  list_container_impl_->ScrollByPlatformContainer(0.f, kTarget, 0.f, kTarget);

  auto* manager = GetCircularLayoutManager();
  EXPECT_FLOAT_EQ(manager->content_offset(), kTarget);
  ASSERT_EQ(manager->frames_.size(), 1u);
  ExpectFrame(0, 1, kTarget, kTarget + 100.f);
}

/**
 * A scroll after removing A but before the next layout must ignore A's
 * previous frame when choosing an anchor. All coordinates are relative to
 * kInitialOffset. The initial viewport is 150 units tall and shows A and B.
 * Removing A changes B's index from 1 to 0. Keeping A's frame would pair
 * its start at 0 with B, the item now at index 0.
 *
 * After scrolling to [-60, 90), only A's old frame intersects the viewport.
 * Use B's original start at 100 as the reference. The new cycle spans
 * 120 + 80 = 200 units, so in the preceding cycle B starts at
 * 100 - 200 = -100 and C starts at -100 + 120 = 20.
 *
 * Old frames             0         100         220
 *                        |---- A ---|----- B ----|
 * New frames   -100        20      100
 *              |---- B ----|--- C --|
 * Viewport         [-60 --------- 90)
 */
TEST_F(CircularLinearLayoutManagerTest,
       DropsRemovedFramesBeforeScrollingWithoutRelayout) {
  InitAnchorTestLayout();
  auto* manager = GetCircularLayoutManager();
  ASSERT_EQ(manager->frames_.size(), 2u);

  // Only B's frame should survive the update, with its new index and
  // original physical position.
  ApplyFiberDataSource({.remove_action_ = {.remove_ops_ = {0}}});
  ASSERT_EQ(manager->frames_.size(), 1u);
  ExpectFrame(0, 0, kInitialOffset + 100.f, kInitialOffset + 220.f);

  // Scroll to the preceding cycle without calling Layout and check B and C.
  constexpr float kTarget = kInitialOffset - 60.f;
  list_container_impl_->ScrollByPlatformContainer(0.f, kTarget, 0.f, kTarget);
  ASSERT_EQ(manager->frames_.size(), 2u);
  ExpectFrame(0, 0, kInitialOffset - 100.f, kInitialOffset + 20.f);
  ExpectFrame(1, 1, kInitialOffset + 20.f, kInitialOffset + 100.f);
}

/**
 * In one update, remove the first item A and reinsert it at the end with
 * the same key. The adapter reuses A's holder, so both A and B should keep
 * their previous frames until the next layout. Frames are shown in physical
 * order with coordinates relative to kInitialOffset.
 *
 *                 Data order     A [0, 100)      B [100, 220)
 * Before update   [A, B, C]        Index 0          Index 1
 * After update    [B, C, A]        Index 2          Index 0
 */
TEST_F(CircularLinearLayoutManagerTest, KeepsFrameOrderWhenItemIsReinserted) {
  InitAnchorTestLayout();
  auto* item_a = list_adapter_->GetItemHolderForIndex(0);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{2, "A", 100}}},
      .remove_action_ = {.remove_ops_ = {0}},
  });

  // A keeps its holder and still precedes B in physical order, even though
  // A now has the higher index.
  ASSERT_EQ(list_adapter_->GetItemHolderForIndex(2), item_a);
  ASSERT_EQ(GetCircularLayoutManager()->frames_.size(), 2u);
  ExpectFrame(0, 2, kInitialOffset, kInitialOffset + 100.f);
  ExpectFrame(1, 0, kInitialOffset + 100.f, kInitialOffset + 220.f);
}

}  // namespace list
}  // namespace lynx

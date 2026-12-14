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
  static constexpr float kContentSize = 1048576.f;
  static constexpr float kInitialOffset = 524288.f;

  void SetUp() override {
    value_factory_ = std::make_shared<pub::PubValueFactoryDefault>();
    mock_list_element_ = std::make_unique<MockListElement>();
    mock_list_element_->layouts_unit_per_px_ = 1.f;
    list_container_impl_ = std::make_unique<ListContainerImpl>(
        mock_list_element_.get(), value_factory_);
    list_adapter_ = list_container_impl_->list_adapter();
  }

  void SetCircularLayoutEnabled(bool enabled) {
    auto key = value_factory_->CreateString("enable-circular-layout");
    auto value = value_factory_->CreateBool(enabled);
    EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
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
    SetCircularLayoutEnabled(true);
    ApplyFiberDataSource({
        .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                           {1, "B", 120},
                                           {2, "C", 80}}},
    });
    Layout();
  }

  bool FindScrollAnchorAt(float offset, ListAnchorManager::AnchorInfo& anchor) {
    auto* manager = GetCircularLayoutManager();
    manager->SetContentOffset(offset);
    manager->OnScrollBefore();
    return manager->InitScrollAnchor(anchor);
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

// Only finite layout checks for scroll boundary events.
// Finite   -- parse true  --> finite   -- PropsUpdateFinish --> circular
// Circular -- parse false --> circular -- PropsUpdateFinish --> finite
TEST_F(CircularLinearLayoutManagerTest,
       SwitchesCircularLayoutAfterPropsUpdate) {
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  EXPECT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_TRUE(list_container_impl_->list_layout_manager()
                  ->ShouldSendScrollBoundaryEvents());

  SetCircularLayoutEnabled(true);
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  list_container_impl_->PropsUpdateFinish();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  EXPECT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_FALSE(list_container_impl_->list_layout_manager()
                   ->ShouldSendScrollBoundaryEvents());

  SetCircularLayoutEnabled(false);
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  EXPECT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_TRUE(list_container_impl_->list_layout_manager()
                  ->ShouldSendScrollBoundaryEvents());
}

// Keep enable-circular-layout set while changing list-type and sticky.
// flow               -> finite     single + sticky -> finite
// single, no sticky  -> circular   waterfall       -> finite
TEST_F(CircularLinearLayoutManagerTest,
       CircularLayoutRequiresSingleWithoutSticky) {
  SetCircularLayoutEnabled(true);
  auto list_type = value_factory_->CreateString(kPropListType);
  auto sticky = value_factory_->CreateString(kPropSticky);
  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeFlow));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeSingle));
  list_container_impl_->ResolveAttribute(*sticky,
                                         *value_factory_->CreateBool(true));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(*sticky,
                                         *value_factory_->CreateBool(false));
  list_container_impl_->PropsUpdateFinish();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeWaterFall));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
}

// Inserting a non-recyclable item forces a fallback even with the flag on.
// [A recyclable]                     -> circular
// [A recyclable][B non-recyclable]   -> finite
TEST_F(CircularLinearLayoutManagerTest,
       LeavesCircularLayoutWhenAddingUnrecyclableItem) {
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({.insert_action_ = {.insert_ops_ = {{0, "A"}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{.position_ = 1,
                                          .item_key_ = "B",
                                          .recyclable_ = false}}},
  });
  ASSERT_EQ(list_container_impl_->GetDataCount(), 2);
  EXPECT_FALSE(list_adapter_->IsRecyclableAtIndex(1));
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
}

// When switching back to finite layout, clear the gap before A on its
// reused holder and keep the gap between A and B.
//
// Circular  ... [ B ]--10--[ A ]--10--[ B ] ...
// Finite                   [ A ]--10--[ B ]
// y                        0   100    110 210
TEST_F(CircularLinearLayoutManagerTest,
       ClearsFirstItemGapWhenLeavingCircularLayout) {
  mock_list_element_->height_ = 150.f;
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A", 100}, {1, "B", 100}}}});
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* first = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(first, nullptr);
  ASSERT_FLOAT_EQ(first->main_axis_gap(), 10.f);

  // Keep the data and list-main-axis-gap unchanged.
  SetCircularLayoutEnabled(false);
  list_container_impl_->PropsUpdateFinish();
  Layout();
  ASSERT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  ASSERT_EQ(list_adapter_->GetItemHolderForIndex(0), first);
  EXPECT_FLOAT_EQ(first->main_axis_gap(), 0.f);
  EXPECT_FLOAT_EQ(first->top(), 0.f);
  auto* second = list_adapter_->GetItemHolderForIndex(1);
  ASSERT_NE(second, nullptr);
  EXPECT_FLOAT_EQ(second->main_axis_gap(), 10.f);
  EXPECT_FLOAT_EQ(second->top(), 110.f);
}

// Start at the midpoint with initial-scroll-index set to 2, then wrap to 0.
//
// Offset      Frames relative to the midpoint
//       0     +-------+     Viewport and item 2 start here
//             |   2   |     Height 80 plus a trailing gap of 10
//      90     +-------+     Wrap to item 0
//             |   0   |
//     150     |.......|.... Viewport end
//     200     +-------+
TEST_F(CircularLinearLayoutManagerTest,
       InitializesCircularRangeAndWrapsFromInitialIndex) {
  // Including gaps, one cycle spans 110 + 130 + 90 = 330.
  mock_list_element_->height_ = 150.f;
  mock_list_element_->layouts_unit_per_px_ = 1.f;
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);
  LIST_CONTAINER_DEFINE_PROP_VALUE(InitialScrollIndex, Number, 2);
  EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 120},
                                         {2, "C", 80}}},
  });
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  // Item 2 leaves 60 units of the viewport for item 0.
  ::testing::InSequence sequence;
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(2, ::testing::_, ::testing::_));
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(0, ::testing::_, ::testing::_));
  list_container_impl_->OnLayoutChildren(
      std::make_shared<tasm::PipelineOptions>());

  auto* layout_manager = list_container_impl_->list_layout_manager();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
  auto* anchor = list_adapter_->GetItemHolderForIndex(2);
  auto* wrapped_item = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(anchor, nullptr);
  ASSERT_NE(wrapped_item, nullptr);
  EXPECT_FLOAT_EQ(anchor->top(), kInitialOffset);
  EXPECT_FLOAT_EQ(wrapped_item->top(), kInitialOffset + 90.f);
}

// Changing estimates preserves the physical range. Clearing the list resets
// the offset to zero. Adding items again restores the midpoint.
// Estimates   [80][120] -> [160][120] -> [60][120] -> [] -> [50][70]
// Offset        524288       524288        524288      0     524288
TEST_F(CircularLinearLayoutManagerTest, KeepsCircularRangeUntilDataIsCleared) {
  mock_list_element_->height_ = 80.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A", 80}, {1, "B", 120}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* layout_manager = list_container_impl_->list_layout_manager();
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  auto* item_holder = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(item_holder, nullptr);
  item_holder->SetEstimatedSize(160.f);
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  // Shrinking the estimate should also preserve the range.
  item_holder->SetEstimatedSize(60.f);
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  // Clearing the data should drop all previous frames before the next layout.
  ApplyFiberDataSource({.remove_action_ = {.remove_ops_ = {0, 1}}});
  ASSERT_EQ(list_container_impl_->GetDataCount(), 0);
  EXPECT_TRUE(GetCircularLayoutManager()->frames_.empty());
  // With no padding, the empty list has zero content size and offset after
  // layout.
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), 0.f);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), 0.f);

  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "C", 50}, {1, "D", 70}}}});
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
}

// Skipping four cycles and items A, B and C puts D's estimated start at
// 4 * 500 + 300 = 2300 units past the midpoint. D measures 100 instead of
// 200. After scrolling back to C, scrolling forward should return to D.
//
// From midpoint   2200      2300      2400      2500
// After measuring D          |--- D ---|--- A ---|
// Back to C        |--- C ---|--- D ---|
// Forward to D               |--- D ---|--- A ---|
TEST_F(CircularLinearLayoutManagerTest, CanScrollBackToEndAfterItemShrinks) {
  mock_list_element_->height_ = 200.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100},
                                         {3, "D", 200}}},
  });
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);

  // A from the next cycle fills the remaining 100 units.
  constexpr float kItemDStart = kInitialOffset + 2300.f;
  constexpr float kItemCStart = kItemDStart - 100.f;
  BindSynchronouslyWithHeight(3, 100.f);
  list_container_impl_->ScrollByPlatformContainer(0.f, kItemDStart, 0.f,
                                                  kItemDStart);
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kItemDStart);
  ExpectFrame(0, 3, kItemDStart, kItemDStart + 100.f);
  ExpectFrame(1, 0, kItemDStart + 100.f, kItemDStart + 200.f);

  list_container_impl_->ScrollByPlatformContainer(0.f, kItemCStart, 0.f,
                                                  kItemCStart);
  ASSERT_FLOAT_EQ(manager->content_offset(), kItemCStart);
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);
  ExpectFrame(0, 2, kItemCStart, kItemDStart);

  list_container_impl_->ScrollByPlatformContainer(0.f, kItemDStart, 0.f,
                                                  kItemDStart);
  EXPECT_FLOAT_EQ(manager->content_offset(), kItemDStart);
  ExpectFrame(0, 3, kItemDStart, kItemDStart + 100.f);
  ExpectFrame(1, 0, kItemDStart + 100.f, kItemDStart + 200.f);
}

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
  SetCircularLayoutEnabled(true);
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
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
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
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ =
          {.insert_ops_ = {{0, "A"}, {1, "B"}, {2, "C"}, {3, "D"}, {4, "E"}}},
  });
  for (uint32_t index = 0; index < 4; ++index) {
    BindSynchronouslyWithHeight(index, 50.f);
  }
  BindSynchronouslyWithHeight(4, 195.f);
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());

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
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A"}, {1, "B", 200}, {2, "C"}}},
  });
  BindSynchronouslyWithHeight(0, 100.f);
  BindSynchronouslyWithHeight(1, 100.f);
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());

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

// Scroll vertically to B, then switch to horizontal layout and start again
// at the midpoint. B has no measured width, so its holder must use the new
// orientation to return the estimated width of 200.
//
// From midpoint    A           B
// y          0 |--- 100 ---|--- 120 ---| 220    Viewport starts at 100
// x          0 |--- 150 ---|--- 200 ---| 350    Viewport starts at 0
TEST_F(CircularLinearLayoutManagerTest,
       ResetsOffsetToMidpointAfterOrientationChange) {
  mock_list_element_->height_ = 100.f;
  mock_list_element_->width_ = 180.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A"}, {1, "B", 200}}}});
  auto* first = list_adapter_->GetItemHolderForIndex(0);
  auto* second = list_adapter_->GetItemHolderForIndex(1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  first->height_ = 100.f;
  first->width_ = 150.f;
  second->height_ = 120.f;
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  ASSERT_FLOAT_EQ(GetCircularLayoutManager()->content_size(), kContentSize);
  ExpectFrame(0, 0, kInitialOffset, kInitialOffset + 100.f);
  constexpr float kItemBStart = kInitialOffset + 100.f;
  list_container_impl_->ScrollByPlatformContainer(0.f, kItemBStart, 0.f,
                                                  kItemBStart);
  ASSERT_FLOAT_EQ(GetCircularLayoutManager()->content_offset(), kItemBStart);

  LIST_CONTAINER_DEFINE_PROP_VALUE(ScrollOrientation, String,
                                   kPropValueScrollOrientationHorizontal);
  list_container_impl_->ResolveAttribute(*key, *value);
  list_container_impl_->PropsUpdateFinish();
  Layout();

  // A covers only 150 of the 180 units, so B must also be laid out.
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kInitialOffset);
  ASSERT_EQ(manager->frames_.size(), 2u);
  ExpectFrame(0, 0, kInitialOffset, kInitialOffset + 150.f);
  ExpectFrame(1, 1, kInitialOffset + 150.f, kInitialOffset + 350.f);
}

// A list with one zero-height item still starts at the midpoint.
// Physical range   0 --------- 524288 (initial offset) --------- 1048576
TEST_F(CircularLinearLayoutManagerTest, UsesFixedRangeForZeroHeightItem) {
  mock_list_element_->height_ = 300.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({.insert_action_ = {.insert_ops_ = {{0, "A"}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* item_holder = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(item_holder, nullptr);
  item_holder->height_ = 0.f;

  auto* layout_manager = list_container_impl_->list_layout_manager();
  list_container_impl_->OnLayoutChildren(
      std::make_shared<tasm::PipelineOptions>());
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
}

// Both previous frames intersect the new viewport. Neither item has finished
// binding, so prefer item 1, whose start is still visible.
//
// Offset      Previous frames relative to the midpoint
//       0     +--------+     Item 0 starts outside the new viewport
//             |   0    |
//      50     |........|.... New viewport start
//     100     +--------+     Item 1 starts 50 units into the viewport
//             |   1    |
//     200     |........|.... New viewport end
//     220     +--------+
TEST_F(CircularLinearLayoutManagerTest, ReusesFrameStartingInsideNewViewport) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 50.f, anchor));
  EXPECT_EQ(anchor.item_holder_, list_adapter_->GetItemHolderForIndex(1));
  EXPECT_EQ(anchor.index_, 1);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 100.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, 50.f);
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
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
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
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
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

// Jump 450 units past the midpoint, beyond both previous frames. The offset
// within the next cycle is 450 - 300 = 150, inside item 1's span [100, 220).
// Its start is 300 + 100 = 400 units past the midpoint.
//
// Offset      Frames relative to the midpoint
//       0     +--- 0 --+     Start of the reference cycle
//     100     +--- 1 --+     Previous frame for item 1
//     220     +--------+     End of the previous frames
//       ...
//     400     +--- 1 --+     Anchor start in the next cycle
//     450     |........|.... New viewport start
//     520     +--------+
TEST_F(CircularLinearLayoutManagerTest, FindsAnchorAfterForwardJump) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  ASSERT_EQ(GetCircularLayoutManager()->frames_.size(), 2u);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 450.f, anchor));
  EXPECT_EQ(anchor.index_, 1);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 400.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -50.f);
}

// Change the gap from 0 to 10 and jump 420 units before the next layout.
// Using item 0's previous start as the reference, the next cycle starts at
// 300 + 3 * 10 = 330. The viewport now starts in item 0's span [330, 440).
//
// Offset     gap = 0      gap = 10
//    300     +--- 0 ---+
//    330     |         |  +--- 0 ---+
//    400     +--- 1 ---+  |         |
//    420     |.........|..|.........|  New viewport start
//    440     |         |  +--- 1 ---+
TEST_F(CircularLinearLayoutManagerTest,
       RebuildsScrollAnchorWithUpdatedMainAxisGap) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);

  // With the old gap, 420 would fall in item 1's span [400, 520).
  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 420.f, anchor));
  EXPECT_EQ(anchor.index_, 0);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 330.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -90.f);
}

// The new viewport [-350, -200) precedes both previous frames. Since
// fmod(-350, 300) is -50, adding one cycle gives 250, inside item 2's
// span [220, 300).
//
// Offset      Frames relative to the midpoint
//    -380     +--- 2 --+     Anchor start in the target cycle
//    -350     |........|.... New viewport start
//    -300     +--- 0 --+     Start of the next cycle
//    -200     +--- 1 --+.... New viewport end
//       ...
//       0     +--- 0 --+     Start of the reference cycle
TEST_F(CircularLinearLayoutManagerTest, FindsAnchorAfterBackwardJump) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset - 350.f, anchor));
  EXPECT_EQ(anchor.index_, 2);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset - 380.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -30.f);
}

// Only A is visible. Preloading B measures its height as 200 instead of
// the estimated 100. B's frame should grow while the physical range and
// viewport offset stay fixed.
//
// From midpoint  -100        0        100                 300
//                  |--- C ---|--- A ---|-------- B --------|
//                   Preloaded  Visible       Preloaded
TEST_F(CircularLinearLayoutManagerTest,
       KeepsCircularRangeWhenPreloadMeasuresItem) {
  mock_list_element_->height_ = 100.f;
  LIST_CONTAINER_DEFINE_PROP_VALUE(PreloadBufferCount, Number, 1);
  list_container_impl_->ResolveAttribute(*key, *value);
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100}}},
  });
  BindSynchronouslyWithHeight(1, 200.f);
  Layout();

  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  ExpectFrame(2, 1, kInitialOffset + 100.f, kInitialOffset + 300.f);
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kInitialOffset);
}

// With five items of height 100, a viewport of height 180 shows items 4
// and 0. Preload one item on each side, store the frames in physical order
// and keep the preloaded holders from being recycled.
//
// Offset      Frames relative to the midpoint
//    -100     +--- 3 --+     Preloaded before the viewport
//       0     +--- 4 --+.... Viewport start
//     100     +--- 0 --+     Wrap to item 0
//     180     |........|.... Viewport end
//     200     +--- 1 --+     Preloaded after the viewport
//     300     +--------+
TEST_F(CircularLinearLayoutManagerTest, PreloadsBothSidesOfWrappedViewport) {
  mock_list_element_->height_ = 180.f;
  LIST_CONTAINER_DEFINE_PROP_VALUE(InitialScrollIndex, Number, 4);
  EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
  auto preload = value_factory_->CreateString(kPropPreloadBufferCount);
  list_container_impl_->ResolveAttribute(*preload,
                                         *value_factory_->CreateNumber(1));
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100},
                                         {3, "D", 100},
                                         {4, "E", 100}}},
  });
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  Layout();

  auto* manager = GetCircularLayoutManager();
  ASSERT_EQ(manager->frames_.size(), 4u);
  ExpectFrame(0, 3, kInitialOffset - 100.f, kInitialOffset);
  ExpectFrame(1, 4, kInitialOffset, kInitialOffset + 100.f);
  ExpectFrame(2, 0, kInitialOffset + 100.f, kInitialOffset + 200.f);
  ExpectFrame(3, 1, kInitialOffset + 200.f, kInitialOffset + 300.f);
  const auto& preload_children =
      list_container_impl_->list_children_helper()->in_preload_children();
  EXPECT_EQ(preload_children.count(list_adapter_->GetItemHolderForIndex(3)),
            1u);
  EXPECT_EQ(preload_children.count(list_adapter_->GetItemHolderForIndex(1)),
            1u);
  EXPECT_FALSE(manager->ShouldRecycleItemHolder(
      list_adapter_->GetItemHolderForIndex(3)));
  EXPECT_TRUE(manager->ShouldRecycleItemHolder(
      list_adapter_->GetItemHolderForIndex(2)));
}

// Both indices are valid after wrapping. At either physical edge of
// [0, 1048576), filling must stop without creating a frame.
//
// Item 2 <--- | 0 ------------------------- 1048576 | ---> Item 0
//          Frame end                            Frame start
TEST_F(CircularLinearLayoutManagerTest, StopsFillingAtBothPhysicalEdges) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* manager = GetCircularLayoutManager();
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);
  manager->OnScrollBefore();

  CircularLinearLayoutManager::LayoutState state;
  CircularLinearLayoutManager::LayoutChunkResult result;
  state.next_bind_index_ = 0;
  state.next_layout_offset_ = manager->content_size();
  state.layout_direction_ = LayoutDirection::kLayoutToEnd;
  manager->LayoutChunk(result, state);
  EXPECT_TRUE(result.finished_);

  result.Reset();
  state.next_bind_index_ = 2;
  state.next_layout_offset_ = 0.f;
  state.layout_direction_ = LayoutDirection::kLayoutToStart;
  manager->LayoutChunk(result, state);
  EXPECT_TRUE(result.finished_);
  EXPECT_TRUE(manager->next_frames_.empty());
}

}  // namespace list
}  // namespace lynx

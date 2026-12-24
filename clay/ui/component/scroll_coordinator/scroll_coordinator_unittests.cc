// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "clay/ui/component/component_constants.h"
#include "clay/ui/component/css_property.h"
#include "clay/ui/component/image_view.h"
#include "clay/ui/component/nested_scroll/nested_scroll_manager.h"
#include "clay/ui/component/scroll_coordinator/scroll_coordinator.h"
#include "clay/ui/component/scroll_coordinator/scroll_coordinator_slot_drag.h"
#include "clay/ui/component/scroll_view.h"
#include "clay/ui/component/view_registry.h"
#include "clay/ui/component/xelement_tag_mapping.h"
#include "clay/ui/gesture/gesture_manager.h"
#include "clay/ui/testing/ui_test.h"

namespace clay {

TEST(ScrollCoordinatorRegistryTest, RegistersCanonicalAndMapsLegacyTags) {
  auto* registry = ViewRegistry::GetInstance();
  for (const char* tag :
       {"scroll-coordinator", "scroll-coordinator-header",
        "scroll-coordinator-toolbar", "scroll-coordinator-slot",
        "scroll-coordinator-slot-drag"}) {
    EXPECT_TRUE(registry->HasView(tag)) << tag;
  }
  const std::pair<const char*, const char*> legacy_mappings[] = {
      {"x-foldview-ng", "scroll-coordinator"},
      {"x-foldview-header-ng", "scroll-coordinator-header"},
      {"x-foldview-toolbar-ng", "scroll-coordinator-toolbar"},
      {"x-foldview-slot-ng", "scroll-coordinator-slot"},
      {"x-foldview-slot-drag-ng", "scroll-coordinator-slot-drag"},
  };
  for (const auto& [legacy_tag, canonical_tag] : legacy_mappings) {
    EXPECT_FALSE(registry->HasView(legacy_tag)) << legacy_tag;
    EXPECT_EQ(ResolveXElementTag(legacy_tag), canonical_tag);
  }
}

class ScrollCoordinatorTest : public UITest {
 protected:
  void UISetUp() override {
    header_ = std::make_unique<ScrollCoordinatorHeader>(-1, page_.get());
    tool_bar_ = std::make_unique<ScrollCoordinatorToolbar>(-1, page_.get());
    scroll_coordinator_ = std::make_unique<ScrollCoordinator>(-1, page_.get());
    scroll_view_ = std::make_unique<ScrollView>(-1, ScrollDirection::kVertical,
                                                page_.get());
    content_view_ = std::make_unique<ImageView>(-1, page_.get());

    auto slot = new ScrollCoordinatorSlot(-1, page_.get());
    page_->AddChild(scroll_coordinator_.get());
    scroll_coordinator_->GetScrollView()->BaseView::AddChild(header_.get());
    slot->BaseView::AddChild(scroll_view_.get());
    scroll_coordinator_->GetScrollView()->BaseView::AddChild(slot);
    scroll_coordinator_->BaseView::AddChild(tool_bar_.get());
    scroll_view_->BaseView::AddChild(content_view_.get());

    /*
        +------------------------------+  --- --- ---
        |           toolbar            |  50   |   |
        +- - - - - - - - - - - - - - - +  ---  |   |
        |            header            |      200  |
        |                              |       |  500
        +------------------------------+      ---  |
        |                              |       |   |
        |                              |       |   |
        |          scroll_view         |      450  |
        +------------------------------+       |  ---
        |                              |       |
                                               |
        |                              |       |
        +- - - - - - - - - - - - - - - +      ---
    */
    // Set non-zero top for these views to verify the layout
    header_->SetBound(0, 50, 300, 200);
    tool_bar_->SetBound(0, 50, 300, 50);
    scroll_view_->SetBound(0, 0, 300, 450);
    slot->SetBound(0, 0, 300, 450);
    content_view_->SetBound(0, 0, 300, 1000);
    scroll_coordinator_->SetBound(0, 0, 300, 500);

    scroll_view_->SetEnableNestedScroll(true);

    Layout();
  }

  void UITearDown() override {
    header_.reset();
    tool_bar_.reset();
    scroll_coordinator_.reset();
    scroll_view_.reset();
    content_view_.reset();
  }

  std::unique_ptr<ScrollCoordinatorHeader> header_;
  std::unique_ptr<ScrollCoordinatorToolbar> tool_bar_;
  std::unique_ptr<ScrollCoordinator> scroll_coordinator_;
  std::unique_ptr<ScrollView> scroll_view_;
  std::unique_ptr<ImageView> content_view_;
};

TEST_F_UI(ScrollCoordinatorTest, RegistryCreatesCanonicalTypes) {
  auto* registry = ViewRegistry::GetInstance();
  std::unique_ptr<BaseView> coordinator(
      registry->CreateView(-1, "scroll-coordinator", page_.get()));
  std::unique_ptr<BaseView> header(
      registry->CreateView(-1, "scroll-coordinator-header", page_.get()));
  std::unique_ptr<BaseView> toolbar(
      registry->CreateView(-1, "scroll-coordinator-toolbar", page_.get()));
  std::unique_ptr<BaseView> slot(
      registry->CreateView(-1, "scroll-coordinator-slot", page_.get()));
  std::unique_ptr<BaseView> slot_drag(
      registry->CreateView(-1, "scroll-coordinator-slot-drag", page_.get()));

  ASSERT_NE(coordinator, nullptr);
  ASSERT_NE(header, nullptr);
  ASSERT_NE(toolbar, nullptr);
  ASSERT_NE(slot, nullptr);
  ASSERT_NE(slot_drag, nullptr);
  EXPECT_TRUE(coordinator->Is<ScrollCoordinator>());
  EXPECT_TRUE(header->Is<ScrollCoordinatorHeader>());
  EXPECT_TRUE(toolbar->Is<ScrollCoordinatorToolbar>());
  EXPECT_TRUE(slot->Is<ScrollCoordinatorSlot>());
  EXPECT_TRUE(slot_drag->Is<ScrollCoordinatorSlotDrag>());
}

TEST_F_UI(ScrollCoordinatorTest, Layout) {
  EXPECT_EQ(header_->Top(), 0);
  EXPECT_EQ(tool_bar_->Top(), 0);
  EXPECT_EQ(scroll_view_->AbsoluteLocationWithScroll().y(), 200);
}

TEST_F_UI(ScrollCoordinatorTest, HeaderShrinkRestoresSlotBottom) {
  auto* coordinator_scroll = scroll_coordinator_->GetScrollView();
  scroll_view_->SetOverflow(CSSProperty::OVERFLOW_HIDDEN);
  coordinator_scroll->SetFoldExpanded(150.f, false);
  ASSERT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 150.f);
  scroll_view_->OnScrollUpdate(60.f);
  ASSERT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 60.f);

  scroll_coordinator_->AddEventCallback(event_attr::kEventOffset);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventOffset, ::testing::_))
      .WillOnce([](const std::string&, const Value::Map& params) {
        const auto offset = params.find("offset");
        const auto height = params.find("height");
        ASSERT_NE(offset, params.end());
        ASSERT_NE(height, params.end());
        ASSERT_TRUE(offset->second.IsNumber());
        ASSERT_TRUE(height->second.IsNumber());
        EXPECT_FLOAT_EQ(offset->second.GetFloat(), 50.f);
        EXPECT_FLOAT_EQ(height->second.GetFloat(), 50.f);
      });
  header_->SetHeight(100.f);
  scroll_view_->Parent()->SetBound(0, 0, 300, 450);
  Layout();

  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 50.f);
  EXPECT_FLOAT_EQ(coordinator_scroll->GetRenderScroll()->ScrollTop(), 50.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 60.f);
  EXPECT_FLOAT_EQ(
      scroll_view_->AbsoluteLocationWithScroll().y() + scroll_view_->Height(),
      500.f);
  HitTestResult result;
  page_->HitTest(
      CreatePointer(0, PointerEvent::EventType::kDownEvent, {150, 475}),
      result);
  EXPECT_TRUE(std::any_of(
      result.begin(), result.end(),
      [this](const auto& hit) { return hit.get() == content_view_.get(); }));
}

TEST_F_UI(ScrollCoordinatorTest, HeaderOnlyResizePreservesInRangeOffset) {
  scroll_coordinator_->GetScrollView()->SetFoldExpanded(50.f, false);
  ASSERT_FALSE(scroll_coordinator_->IsAtBorder(false));

  header_->SetHeight(100.f);
  Layout();
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 50.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));

  header_->SetHeight(200.f);
  Layout();
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 50.f);
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(false));
}

TEST_F_UI(ScrollCoordinatorTest, ToolbarGrowthUpdatesFoldRange) {
  scroll_coordinator_->GetScrollView()->SetFoldExpanded(150.f, false);
  ASSERT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 150.f);

  tool_bar_->SetHeight(200.f);
  Layout();
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 0.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(true));
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));
}

TEST_F_UI(ScrollCoordinatorTest, NestedDragHandsOffAtReducedFoldLimit) {
  auto* outer = scroll_coordinator_->GetScrollView();
  outer->SetFoldExpanded(150.f, false);
  tool_bar_->SetHeight(100.f);
  Layout();
  ASSERT_FLOAT_EQ(outer->GetScrollOffset().y(), 100.f);
  ASSERT_FLOAT_EQ(outer->GetRenderScroll()->MaxScrollHeight(), 150.f);

  auto* manager = page_->nested_scroll_manager();
  manager->DragStart(scroll_view_.get());
  manager->DragUpdate(scroll_view_.get(), {0.f, 20.f});
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 100.f);
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 20.f);

  manager->DragUpdate(scroll_view_.get(), {0.f, -40.f});
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 80.f);
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 0.f);
  manager->DragUpdate(scroll_view_.get(), {0.f, 50.f});
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 100.f);
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 30.f);
  auto* slot = scroll_view_->Parent();
  slot->SetBound(0, slot->Top(), 280, slot->Height());
  Layout();
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 100.f);
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollOffset().y(), 30.f);
  manager->DragEnd(scroll_view_.get(), {0.f, 0.f});
}

TEST_F_UI(ScrollCoordinatorTest, PhysicalEndReportsFoldedToNativeGestures) {
  auto* outer = scroll_coordinator_->GetScrollView();
  auto* slot = scroll_view_->Parent();
  slot->SetBound(0, slot->Top(), 300, 400);
  scroll_view_->SetHeight(400.f);
  tool_bar_->SetHeight(100.f);
  Layout();
  outer->SetFoldExpanded(100.f, false);
  ASSERT_TRUE(scroll_coordinator_->IsAtBorder(false));
  tool_bar_->SetHeight(50.f);
  Layout();
  ASSERT_FLOAT_EQ(outer->GetRenderScroll()->MaxScrollHeight(), 100.f);
  ASSERT_FLOAT_EQ(outer->GetScrollOffset().y(), 100.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {150, 300})});
  const auto& result = page_->gesture_manager()->GetHitTestResponsiveResult();
  EXPECT_TRUE(result.has_cxx_fold_view);
  EXPECT_TRUE(result.cxx_foldview_is_fold);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {150, 300})});
}

TEST_F_UI(ScrollCoordinatorTest, RemovingToolbarExtendsSmoothFoldRange) {
  auto* outer = scroll_coordinator_->GetScrollView();
  auto* slot = scroll_view_->Parent();
  slot->SetBound(0, slot->Top(), 300, 500);
  Layout();
  outer->SetFoldExpanded(150.f, false);
  ASSERT_TRUE(scroll_coordinator_->IsAtBorder(false));
  scroll_coordinator_->RemoveChild(tool_bar_.get());
  Layout();
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(false));
  scroll_coordinator_->setFoldExpanded(
      CreateLynxModuleValues({"offset", "smooth"}, {Value(200), Value(true)}),
      [](auto, auto) {});
  DoAnimation(1000);
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 200.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));
}

TEST_F_UI(ScrollCoordinatorTest, SmallLayoutClampNotifiesOffsetOnce) {
  std::vector<std::pair<float, float>> events;
  scroll_coordinator_->AddEventCallback(event_attr::kEventOffset);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventOffset, ::testing::_))
      .WillRepeatedly([&events](const std::string&, const Value::Map& params) {
        events.emplace_back(params.at("offset").GetFloat(),
                            params.at("height").GetFloat());
      });
  auto* outer = scroll_coordinator_->GetScrollView();
  outer->SetFoldExpanded(150.f, false);
  ASSERT_THAT(events, ::testing::ElementsAre(std::make_pair(150.f, 150.f)));
  header_->SetHeight(199.f);
  Layout();
  ASSERT_FLOAT_EQ(outer->GetScrollOffset().y(), 149.f);
  ASSERT_THAT(events, ::testing::ElementsAre(std::make_pair(150.f, 150.f),
                                             std::make_pair(149.f, 149.f)));
  Layout();
  outer->OnScrollUpdate(148.f);
  EXPECT_FLOAT_EQ(outer->GetScrollOffset().y(), 148.f);
  EXPECT_EQ(events.size(), 2u);
}

TEST_F_UI(ScrollCoordinatorTest, SmoothFoldRespectsRangeAfterHeaderShrink) {
  auto* coordinator_scroll = scroll_coordinator_->GetScrollView();
  coordinator_scroll->SetFoldExpanded(150.f, true);
  header_->SetHeight(100.f);
  scroll_view_->Parent()->SetBound(0, 0, 300, 550);
  Layout();

  ASSERT_GT(coordinator_scroll->GetRenderScroll()->MaxScrollHeight(), 50.f);
  DoAnimation();
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 50.f);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));
}

TEST_F_UI(ScrollCoordinatorTest,
          GestureStateTracksHeaderScrollAndReturnToStart) {
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 0);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(true));
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(false));

  scroll_coordinator_->GetScrollView()->OnScrollUpdate(75);
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 75);
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(true));
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(false));

  scroll_coordinator_->GetScrollView()->OnScrollUpdate(150);
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 150);
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(true));
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(false));

  scroll_coordinator_->GetScrollView()->OnScrollUpdate(0);
  EXPECT_FLOAT_EQ(scroll_coordinator_->ScrollY(), 0);
  EXPECT_TRUE(scroll_coordinator_->IsAtBorder(true));
  EXPECT_FALSE(scroll_coordinator_->IsAtBorder(false));
}

TEST_F_UI(ScrollCoordinatorTest, NativeConsumptionResumesNestedContentDrag) {
  scroll_coordinator_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {150, 300})});
  for (float y = 280; y >= 160; y -= 20) {
    page_->DispatchPointerEvent({CreatePointer(
        0, PointerEvent::EventType::kMoveEvent, {150, y}, {0, -20})});
  }
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 0);
  EXPECT_EQ(scroll_view_->GetScrollOffset().y(), 0);

  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  for (float y = 140; y >= -220; y -= 20) {
    page_->DispatchPointerEvent({CreatePointer(
        0, PointerEvent::EventType::kMoveEvent, {150, y}, {0, -20})});
  }
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 150);
  EXPECT_GT(scroll_view_->GetScrollOffset().y(), 100);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {150, -220})});
}

TEST_F_UI(ScrollCoordinatorTest, NativeConsumptionBlocksHeaderDrag) {
  scroll_coordinator_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  EXPECT_FALSE(scroll_coordinator_->ShouldConsumeGesture());

  DispatchDragEvent({150, 100}, {150, 50}, false);

  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(ScrollCoordinatorTest, NativeConsumptionCanResumeDuringDrag) {
  scroll_coordinator_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {150, 150})});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {150, 130}, {0, -20})});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {150, 110}, {0, -20})});
  const float offset =
      scroll_coordinator_->GetScrollView()->GetScrollOffset().y();
  EXPECT_GT(offset, 0);

  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {150, 80}, {0, -30})});
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(),
            offset);

  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {150, 50}, {0, -30})});
  EXPECT_GT(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(),
            offset);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {150, 50})});
}

TEST_F_UI(ScrollCoordinatorTest,
          ExternalInterceptionPreservesInnerConsumption) {
  scroll_coordinator_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  scroll_coordinator_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  scroll_coordinator_->ConsumeGesture(
      17, Value{{"inner", Value(false)}, {"consume", Value(false)}});

  EXPECT_FALSE(scroll_coordinator_->ShouldConsumeGesture());
  EXPECT_FALSE(scroll_coordinator_->GetScrollView()->ShouldConsumeGesture());
}

TEST_F_UI(ScrollCoordinatorTest, DragOnHeader) {
  DispatchDragEvent({150, 100}, {150, -100});
  // For now, we cannot pass the drag to the scroll view when dragging on the
  // header.
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 150);
}

TEST_F_UI(ScrollCoordinatorTest, DragOnContent) {
  DispatchDragEvent({150, 300}, {150, 160});
  // First the scroll coordinator handles the drag event until it is fully
  // collapsed.
  EXPECT_GT(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 100);
  EXPECT_LT(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 150);
  EXPECT_EQ(scroll_view_->GetScrollOffset().y(), 0);

  // The drag event is passed to the scroll view.
  DispatchDragEvent({150, 300}, {150, 0});
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 150);
  EXPECT_GT(scroll_view_->GetScrollOffset().y(), 200);

  // The fling animation can pass to the scroll coordinator continuously.
  DispatchDragEvent({150, 300}, {150, 450}, true, 10, 1);
  DoAnimation();
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 0);
  EXPECT_EQ(scroll_view_->GetScrollOffset().y(), 0);
}

TEST_F_UI(ScrollCoordinatorTest, Method_setFoldExpanded) {
  scroll_coordinator_->setFoldExpanded(
      CreateLynxModuleValues({"offset", "smooth"}, {Value(50), Value(false)}),
      [](auto, auto) {});
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 50);

  scroll_coordinator_->setFoldExpanded(
      CreateLynxModuleValues({"offset", "smooth"}, {Value(100), Value(true)}),
      [](auto, auto) {});
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 50);
  for (int i = 0; i < 20; i++) {
    DoAnimation(20);
  }
  EXPECT_EQ(scroll_coordinator_->GetScrollView()->GetScrollOffset().y(), 100);
}

}  // namespace clay

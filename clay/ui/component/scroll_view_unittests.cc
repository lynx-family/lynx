// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define CLAY_UNIT_TESTS 1

#include <algorithm>
#include <memory>

#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/ui/component/scroll_view.h"
#include "clay/ui/component/scroll_wrapper.h"
#include "clay/ui/component/view.h"
#include "clay/ui/event/gesture_event.h"
#include "clay/ui/gesture_handler/gesture_detector.h"
#include "clay/ui/rendering/render_scroll.h"
#include "clay/ui/shadow/shadow_node_owner.h"
#include "clay/ui/testing/ui_test.h"

namespace clay {

using ::testing::_;
using ::testing::AtLeast;
using ::testing::Pair;
using ::testing::UnorderedElementsAre;

class ScrollViewTest : public UITest {
 protected:
  void UISetUp() override {
    outer_view_ = std::make_unique<ScrollView>(-1, ScrollDirection::kVertical,
                                               page_.get());
    page_->AddChild(outer_view_.get());
    inner_view_ = std::make_unique<ScrollView>(-1, ScrollDirection::kHorizontal,
                                               page_.get());
    outer_view_->AddChild(inner_view_.get(), 0);
    inner_view_->SetBound(0, 0, 300, 300);
    inner_view_->SetEnableNestedScroll(true);
    outer_view_->SetBound(0, 0, 100, 100);
    outer_view_->SetEnableNestedScroll(true);
    box_view_ =
        std::make_unique<ScrollView>(-1, ScrollDirection::kNone, page_.get());
    box_view_->SetScrollEnabled(false);
    box_view_->SetBound(0, 0, 600, 600);
    inner_view_->AddChild(box_view_.get(), 0);
  }

  void UITearDown() override {
    // The wheel end callback can walk the parent chain.
    page_->gesture_manager()->EndMouseWheelTransactionByForce();
    outer_view_.reset();
    inner_view_.reset();
    box_view_.reset();
  }

  std::unique_ptr<ScrollView> outer_view_;
  std::unique_ptr<ScrollView> inner_view_;
  std::unique_ptr<ScrollView> box_view_;
};

class PaintingContextScrollTest : public UITest {
 protected:
  void UISetUp() override {
    owner_ = std::make_unique<ShadowNodeOwner>(ui_task_runner());
    view_context_ = std::make_unique<ViewContext>(page_.get(), owner_.get());
    owner_->SetViewContext(view_context_.get());
    view_context_->CreateView(0, "page");
    view_context_->CreateView(1, "scroll-view");
    view_context_->AddView(1, 0, 0);
    scroll_view_ =
        static_cast<ScrollWrapper*>(view_context_->FindViewByViewId(1));
    scroll_view_->SetBound(0, 0, 100, 100);
    view_context_->CreateView(2, "view");
    view_context_->FindViewByViewId(2)->SetBound(0, 0, 300, 300);
    view_context_->AddView(2, 1, 0);
    Layout();
    scroll_view_->GetScrollView()->OnLayoutUpdated();
  }

  void UITearDown() override {
    owner_->SetViewContext(nullptr);
    view_context_.reset();
    owner_.reset();
  }

  std::unique_ptr<ShadowNodeOwner> owner_;
  std::unique_ptr<ViewContext> view_context_;
  ScrollWrapper* scroll_view_ = nullptr;
};

TEST_F_UI(PaintingContextScrollTest, PanHandlerBlocksWrappedNativeTouchScroll) {
  scroll_view_->SetGestureDetectorMap({{1, {1, lynx::tasm::GestureType::PAN}}});

  DispatchDragEvent({50, 80}, {50, 30}, false);

  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest, NativeHandlerAllowsWrappedTouchScroll) {
  scroll_view_->SetGestureDetectorMap(
      {{1, {1, lynx::tasm::GestureType::NATIVE}}});

  DispatchDragEvent({50, 80}, {50, 30}, false);

  EXPECT_GT(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest, UnifiedFlingStopDoesNotTriggerTap) {
  scroll_view_->SetGestureDetectorMap(
      {{1, {1, lynx::tasm::GestureType::DEFAULT}}});
  int tap_count = 0;
  touch_event_callback_ = [&tap_count](const std::string& name, int) {
    if (name == "tap") {
      ++tap_count;
    }
  };

  DispatchDragEvent({50, 80}, {50, 30}, true);
  EXPECT_EQ(tap_count, 0);

  DispatchTapEvent({50, 50});
  EXPECT_EQ(tap_count, 0);

  DispatchTapEvent({50, 50});
  EXPECT_EQ(tap_count, 1);
}

TEST_F_UI(PaintingContextScrollTest, PanHandlerPreservesWheelScroll) {
  scroll_view_->SetGestureDetectorMap({{1, {1, lynx::tasm::GestureType::PAN}}});

  PointerEvent event(PointerEvent::EventType::kSignalEvent);
  event.device = PointerEvent::kMouse;
  event.signal_kind = PointerEvent::SignalKind::kStartScroll;
  event.position = {50, 50};
  event.scroll_delta_y = 50;
  event.is_precise_scroll = true;
  page_->DispatchPointerEvent({event});

  EXPECT_GT(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest, PanHandlerPreservesTrackpadPanZoomScroll) {
  scroll_view_->SetGestureDetectorMap({{1, {1, lynx::tasm::GestureType::PAN}}});

  PointerEvent event(PointerEvent::EventType::kPanZoomStartEvent);
  event.device = PointerEvent::kTrackpad;
  event.position = {50, 50};
  page_->DispatchPointerEvent({event});
  event.type = PointerEvent::EventType::kPanZoomUpdateEvent;
  event.pan = {0, -25};
  event.pan_delta = {0, -25};
  page_->DispatchPointerEvent({event});
  event.pan = {0, -50};
  page_->DispatchPointerEvent({event});
  event.type = PointerEvent::EventType::kPanZoomEndEvent;
  page_->DispatchPointerEvent({event});

  EXPECT_GT(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest,
          RemovingHandlersRestoresWrappedTouchScroll) {
  scroll_view_->SetGestureDetectorMap({{1, {1, lynx::tasm::GestureType::PAN}}});
  scroll_view_->ConsumeGesture(1, Value{{"consume", Value(false)}});
  scroll_view_->SetGestureDetectorMap({});

  DispatchDragEvent({50, 80}, {50, 30}, false);

  EXPECT_GT(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest,
          RemovingHandlersPreservesExplicitScrollDisable) {
  scroll_view_->SetAttribute("enable-scroll", Value(false));
  scroll_view_->SetGestureDetectorMap({{1, {1, lynx::tasm::GestureType::PAN}}});
  scroll_view_->SetGestureDetectorMap({});

  DispatchDragEvent({50, 80}, {50, 30}, false);

  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest, VerticalScrollReportsBoundaryRemainder) {
  lynx::tasm::PaintingContextClay painting_context(view_context_.get());
  EXPECT_EQ(painting_context.ScrollBy(1, 12.25f, 50.5f),
            (std::vector<float>{0, 50.5f, 12.25f, 0}));
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().y(), 50.5f);
  EXPECT_EQ(painting_context.ScrollBy(1, 0, 250),
            (std::vector<float>{0, 149.5f, 0, 100.5f}));
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().y(), 200);
  EXPECT_EQ(painting_context.ScrollBy(1, 0, -300),
            (std::vector<float>{0, -200, 0, -100}));
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().y(), 0);
}

TEST_F_UI(PaintingContextScrollTest, HorizontalScrollPreservesLayoutUnits) {
  auto metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 2.5;
  page_->SetViewportMetrics(metrics);
  scroll_view_->SetAttribute("scroll-x", Value(true));
  scroll_view_->GetScrollView()->OnLayoutUpdated();
  lynx::tasm::PaintingContextClay painting_context(view_context_.get());
  EXPECT_EQ(painting_context.ScrollBy(1, 50.5f, 12.25f),
            (std::vector<float>{50.5f, 0, 0, 12.25f}));
  EXPECT_FLOAT_EQ(scroll_view_->GetScrollView()->GetScrollOffset().x(), 50.5f);
}

TEST_F_UI(PaintingContextScrollTest, NonScrollableViewReturnsUnconsumedDelta) {
  lynx::tasm::PaintingContextClay painting_context(view_context_.get());
  EXPECT_EQ(painting_context.ScrollBy(2, 12.25f, -50.5f),
            (std::vector<float>{0, 0, 12.25f, -50.5f}));
}

TEST_F_UI(PaintingContextScrollTest, RemovedViewReturnsUnconsumedDelta) {
  lynx::tasm::PaintingContextClay painting_context(view_context_.get());
  view_context_->RemoveView(1, 0);
  ASSERT_TRUE(view_context_->DestroyView(1));
  EXPECT_EQ(painting_context.ScrollBy(1, 12.25f, -50.5f),
            (std::vector<float>{0, 0, 12.25f, -50.5f}));
}

TEST_F_UI(ScrollViewTest, ScrollToId) {
  std::unique_ptr<View> view_a = std::make_unique<View>(-1, page_.get());
  view_a->SetBound(0, 0, 100, 100);
  std::unique_ptr<View> view_b = std::make_unique<View>(-1, page_.get());
  view_b->SetBound(0, 100, 100, 100);
  view_b->SetComponentName("view_b");
  std::unique_ptr<View> view_c = std::make_unique<View>(-1, page_.get());
  view_c->SetBound(0, 200, 100, 100);
  view_c->SetComponentName("view_c");
  outer_view_->AddChild(view_a.get(), 1);
  outer_view_->AddChild(view_b.get(), 2);
  outer_view_->AddChild(view_c.get(), 3);
  outer_view_->OnLayoutUpdated();
  outer_view_->SetScrollToId("view_c", false);
  EXPECT_EQ(200, outer_view_->GetScrollOffset().y());
  view_a.reset();
  view_b.reset();
  view_c.reset();
}

TEST_F_UI(ScrollViewTest, NestedScrollGestureOnPC) {
  outer_view_->need_scroll_animation_ = false;
  inner_view_->need_scroll_animation_ = false;
  outer_view_->OnLayoutUpdated();
  inner_view_->OnLayoutUpdated();
  auto inner_offset = inner_view_->GetScrollOffset();
  auto outer_offset = outer_view_->GetScrollOffset();
  // the main movement on y axis, so outer will moved
  EXPECT_EQ(0.0, inner_offset.x());
  EXPECT_EQ(0.0, outer_offset.y());
  inner_view_->HandleEvent(PointerEvent(PointerEvent::EventType::kSignalEvent));
  outer_view_->HandleEvent(PointerEvent(PointerEvent::EventType::kSignalEvent));
  DispatchTouchPadEvent({0, 0}, {50, 100}, 5);

  inner_offset = inner_view_->GetScrollOffset();
  outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(0.0, inner_offset.x());
  EXPECT_EQ(100.0, outer_offset.y());

  // move within 500ms continue with prev move
  DispatchTouchPadEvent({0, 0}, {50, 10}, 5);
  inner_offset = inner_view_->GetScrollOffset();
  outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(0.0, inner_offset.x());
  EXPECT_EQ(110.0, outer_offset.y());

  // simulate 500ms passed and start a new scroll.
  page_->gesture_manager()->EndMouseWheelTransactionByForce();
  DispatchTouchPadEvent({0, 0}, {50, 10}, 5);
  inner_offset = inner_view_->GetScrollOffset();
  outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(50.0, inner_offset.x());
  EXPECT_EQ(110.0, outer_offset.y());
}

TEST_F_UI(ScrollViewTest, NestedScrollGestureInterceptionOnPC) {
  inner_view_->SetGestureDetectorMap(
      {{0, {0, lynx::tasm::GestureType::NATIVE}}});
  outer_view_->need_scroll_animation_ = false;
  inner_view_->need_scroll_animation_ = false;
  outer_view_->OnLayoutUpdated();
  inner_view_->OnLayoutUpdated();
  inner_view_->HandleEvent(PointerEvent(PointerEvent::EventType::kSignalEvent));
  outer_view_->HandleEvent(PointerEvent(PointerEvent::EventType::kSignalEvent));

  DispatchTouchPadEvent({0, 0}, {50, 100}, 5);
  auto inner_offset = inner_view_->GetScrollOffset();
  auto outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(0.0, inner_offset.x());
  EXPECT_EQ(100.0, outer_offset.y());

  inner_view_->ConsumeGesture(
      0, Value{{"inner", Value(false)}, {"consume", Value(true)}});
  DispatchTouchPadEvent({0, 0}, {50, 10}, 5);
  inner_offset = inner_view_->GetScrollOffset();
  outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(0.0, inner_offset.x());
  EXPECT_EQ(100.0, outer_offset.y());

  inner_view_->ConsumeGesture(
      0, Value{{"inner", Value(false)}, {"consume", Value(false)}});
  DispatchTouchPadEvent({0, 0}, {50, 10}, 5);
  inner_offset = inner_view_->GetScrollOffset();
  outer_offset = outer_view_->GetScrollOffset();
  EXPECT_EQ(50.0, inner_offset.x());
  EXPECT_EQ(100.0, outer_offset.y());
}

TEST_F_UI(ScrollViewTest, ConsumeGestureBlocksTouchScroll) {
  outer_view_->SetBound(0, 0, 100, 100);
  box_view_->SetBound(0, 0, 100, 500);
  outer_view_->OnLayoutUpdated();

  GestureMap gesture_detector_map;
  gesture_detector_map.emplace(1, lynx::tasm::gesture::GestureDefinition{
                                      1, lynx::tasm::GestureType::NATIVE});
  outer_view_->SetGestureDetectorMap(gesture_detector_map);

  outer_view_->ConsumeGesture(
      1, Value{{"inner", Value(true)}, {"consume", Value(false)}});
  DispatchDragEvent({50, 50}, {50, -100}, false);
  EXPECT_EQ(0.0, outer_view_->GetScrollOffset().y());

  outer_view_->ConsumeGesture(
      1, Value{{"inner", Value(true)}, {"consume", Value(true)}});
  DispatchDragEvent({50, 50}, {50, -100}, false);
  EXPECT_GT(outer_view_->GetScrollOffset().y(), 0.0);
}

TEST_F_UI(ScrollViewTest, ConsumeGestureBlocksGestureScrollBy) {
  outer_view_->SetGestureDetectorMap(
      {{0, {0, lynx::tasm::GestureType::NATIVE}}});
  outer_view_->SetBound(0, 0, 100, 100);
  box_view_->SetBound(0, 0, 100, 500);
  outer_view_->OnLayoutUpdated();

  outer_view_->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(false)}});
  auto result = outer_view_->GestureScrollBy(0, 100);
  EXPECT_EQ(0.0, outer_view_->GetScrollOffset().y());
  EXPECT_EQ(0.0, result[0]);
  EXPECT_EQ(0.0, result[1]);
  EXPECT_EQ(0.0, result[2]);
  EXPECT_EQ(100.0, result[3]);

  outer_view_->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(true)}});
  result = outer_view_->GestureScrollBy(0, 100);
  EXPECT_GT(outer_view_->GetScrollOffset().y(), 0.0);
  EXPECT_EQ(0.0, result[3]);
}

TEST_F_UI(ScrollViewTest, ConsumeGestureBlocksMouseWheelScroll) {
  outer_view_->SetGestureDetectorMap(
      {{0, {0, lynx::tasm::GestureType::NATIVE}}});
  outer_view_->SetBound(0, 0, 100, 100);
  box_view_->SetBound(0, 0, 100, 500);
  outer_view_->OnLayoutUpdated();
  outer_view_->HandleEvent(PointerEvent(PointerEvent::EventType::kSignalEvent));

  outer_view_->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(false)}});
  DispatchTouchPadEvent({50, 50}, {0, 100}, 5);
  DoAnimation(1000);
  EXPECT_EQ(0.0, outer_view_->GetScrollOffset().y());

  outer_view_->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(true)}});
  DispatchTouchPadEvent({50, 50}, {0, 100}, 5);
  DoAnimation(1000);
  EXPECT_GT(outer_view_->GetScrollOffset().y(), 0.0);
}

TEST_F_UI(ScrollViewTest, WrapperConsumeGestureBlocksTrackpadDrag) {
  auto scroll_wrapper = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_wrapper->SetGestureDetectorMap(
      {{0, {0, lynx::tasm::GestureType::NATIVE}}});
  ScrollView* scroll_view = scroll_wrapper->GetScrollView();
  scroll_wrapper->SetBound(0, 0, 100, 100);
  scroll_view->SetTouchSlop(-1);
  page_->AddChild(scroll_wrapper.get());

  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_wrapper->AddChild(content_view.get());
  scroll_view->OnLayoutUpdated();

  scroll_wrapper->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(false)}});

  auto down = CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 50});
  down.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({down});

  auto move =
      CreatePointer(0, PointerEvent::EventType::kMoveEvent, {50, 0}, {0, -50});
  move.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({move});

  auto up = CreatePointer(0, PointerEvent::EventType::kUpEvent, {50, 0});
  up.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({up});

  EXPECT_EQ(0.0, scroll_view->GetScrollOffset().y());

  scroll_wrapper->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(true)}});

  down = CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 50});
  down.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({down});

  move =
      CreatePointer(0, PointerEvent::EventType::kMoveEvent, {50, 0}, {0, -50});
  move.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({move});

  up = CreatePointer(0, PointerEvent::EventType::kUpEvent, {50, 0});
  up.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({up});

  EXPECT_GT(scroll_view->GetScrollOffset().y(), 0.0);
}

TEST_F_UI(ScrollViewTest, WrapperConsumeGestureResumeTrackpadDrag) {
  auto scroll_wrapper = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_wrapper->SetGestureDetectorMap(
      {{0, {0, lynx::tasm::GestureType::NATIVE}}});
  ScrollView* scroll_view = scroll_wrapper->GetScrollView();
  scroll_wrapper->SetBound(0, 0, 100, 100);
  scroll_view->SetTouchSlop(-1);
  page_->AddChild(scroll_wrapper.get());

  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_wrapper->AddChild(content_view.get());
  scroll_view->OnLayoutUpdated();

  scroll_wrapper->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(false)}});

  auto down = CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 80});
  down.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({down});

  auto move =
      CreatePointer(0, PointerEvent::EventType::kMoveEvent, {50, 40}, {0, -40});
  move.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({move});
  EXPECT_EQ(0.0, scroll_view->GetScrollOffset().y());

  scroll_wrapper->ConsumeGesture(
      0, Value{{"inner", Value(true)}, {"consume", Value(true)}});

  move =
      CreatePointer(0, PointerEvent::EventType::kMoveEvent, {50, 0}, {0, -40});
  move.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({move});
  EXPECT_GT(scroll_view->GetScrollOffset().y(), 0.0);

  auto up = CreatePointer(0, PointerEvent::EventType::kUpEvent, {50, 0});
  up.device = PointerEvent::DeviceType::kTrackpad;
  page_->DispatchPointerEvent({up});
}

TEST_F_UI(ScrollViewTest, AncestorNativeConsumptionBlocksChildTouchScroll) {
  outer_view_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  outer_view_->ConsumeGesture(17, Value{{"consume", Value(false)}});

  DispatchDragEvent({50, 50}, {-100, 50}, false);
  EXPECT_EQ(inner_view_->GetScrollOffset().x(), 0);

  outer_view_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  DispatchDragEvent({50, 50}, {-100, 50}, false);
  EXPECT_GT(inner_view_->GetScrollOffset().x(), 0);
}

TEST_F_UI(ScrollViewTest, WrapperConsumeGestureCanResumeDuringTouchDrag) {
  auto scroll_wrapper = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_wrapper->SetBound(0, 0, 100, 100);
  page_->AddChild(scroll_wrapper.get());
  scroll_wrapper->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  auto* scroll_view = scroll_wrapper->GetScrollView();
  scroll_view->SetTouchSlop(-1);
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_wrapper->AddChild(content_view.get());
  scroll_view->OnLayoutUpdated();
  scroll_wrapper->ConsumeGesture(17, Value{{"consume", Value(false)}});

  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 80})});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {50, 40}, {0, -40})});
  EXPECT_EQ(scroll_view->GetScrollOffset().y(), 0);

  scroll_wrapper->ConsumeGesture(17, Value{{"consume", Value(true)}});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {50, 0}, {0, -40})});
  EXPECT_GT(scroll_view->GetScrollOffset().y(), 0);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {50, 0})});
}

TEST_F_UI(ScrollViewTest, ScrollIntoView) {
  auto scroll_view =
      std::make_unique<ScrollView>(-1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 300, 100);
  scroll_view->SetScrollDirection(ScrollDirection::kHorizontal);
  scroll_view->SetPaddings(50, 0, 50, 0);

  auto view1 = std::make_unique<View>(-1, page_.get());
  view1->SetBound(50, 0, 500, 100);
  scroll_view->AddChild(view1.get(), 0);

  auto view2 = std::make_unique<View>(-1, page_.get());
  view2->SetBound(450, 0, 100, 100);
  scroll_view->AddChild(view2.get(), 0);

  scroll_view->OnLayoutUpdated();

  auto* render_scroll =
      static_cast<RenderScroll*>(scroll_view->render_object());
  EXPECT_EQ(render_scroll->MaxScrollWidth(), 300);
  EXPECT_EQ(view1->BoundsRelativeTo(scroll_view.get()).location().x(), 50);
  scroll_view->StartScrollInto(view1.get(), "", "start", "");
  EXPECT_EQ(view1->BoundsRelativeTo(scroll_view.get()).location().x(), 0);
  scroll_view->StartScrollInto(view1.get(), "", "end", "");
  EXPECT_EQ(view1->BoundsRelativeTo(scroll_view.get()).location().x(), -200);
  scroll_view->StartScrollInto(view1.get(), "", "center", "");
  EXPECT_EQ(view1->BoundsRelativeTo(scroll_view.get()).location().x(), -100);

  scroll_view->StartScrollInto(view2.get(), "", "end", "");
  EXPECT_EQ(view2->BoundsRelativeTo(scroll_view.get()).location().x(), 200);
  scroll_view->StartScrollInto(view2.get(), "", "center", "");
  // This view is not centered because of reaching the max scroll width.
  EXPECT_EQ(view2->BoundsRelativeTo(scroll_view.get()).location().x(), 150);
}

TEST_F_UI(ScrollViewTest, AppendChild) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());

  auto view0 = std::make_unique<View>(-1, page_.get());
  scroll_view->AddChild(view0.get());

  auto view1 = std::make_unique<View>(-1, page_.get());
  scroll_view->AddChild(view1.get());

  auto view2 = std::make_unique<View>(-1, page_.get());
  scroll_view->AddChild(view2.get());

  auto inner = scroll_view->GetChildren()[0];
  EXPECT_EQ(inner->GetChildren()[0], view0.get());
  EXPECT_EQ(inner->GetChildren()[1], view1.get());
  EXPECT_EQ(inner->GetChildren()[2], view2.get());
}

TEST_F_UI(ScrollViewTest, SkipCorrectScrollOffsetWhenDetached) {
  auto scroll_view =
      std::make_unique<ScrollView>(-1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  auto existing_child = std::make_unique<View>(-1, page_.get());
  existing_child->SetBound(0, 0, 100, 200);
  scroll_view->AddChild(existing_child.get(), 0);
  scroll_view->OnLayoutUpdated();
  scroll_view->GetRenderScroll()->ScrollTo(0, 50);

  auto child = std::make_unique<View>(-1, page_.get());
  child->SetBound(0, 200, 100, 100);

  scroll_view->GetRenderScroll()->SetRenderer(nullptr);
  ASSERT_EQ(scroll_view->GetRenderScroll()->GetRenderer(), nullptr);
  scroll_view->AddChild(child.get(), 1);

  EXPECT_EQ(scroll_view->GetRenderScroll()->ScrollTop(), 50);
}

TEST_F_UI(ScrollViewTest, ChildSizeCorrectionUsesPaintOffset) {
  outer_view_->OnLayoutUpdated();
  auto* render_scroll = outer_view_->GetRenderScroll();
  ASSERT_NE(render_scroll->GetRenderer(), nullptr);
  render_scroll->ScrollTo(0, 50);

  outer_view_->OnChildSizeChanged(inner_view_.get());

  EXPECT_FLOAT_EQ(50, render_scroll->ScrollTop());
  EXPECT_FLOAT_EQ(50, outer_view_->GetScrollOffset().y());
}

TEST_F_UI(ScrollViewTest, DirectionChangeClearsPreviousAxisEventDelta) {
  auto wrapper = std::make_unique<ScrollWrapper>(-1, ScrollDirection::kVertical,
                                                 page_.get());
  wrapper->SetBound(0, 0, 100, 100);
  wrapper->AddEventCallback(event_attr::kEventScroll);
  page_->AddChild(wrapper.get());
  auto content = std::make_unique<View>(-1, page_.get());
  content->SetBound(0, 0, 500, 500);
  wrapper->AddChild(content.get());
  auto* scroll = wrapper->GetScrollView();
  scroll->OnLayoutUpdated();
  scroll->SetClampedOverscrollOffset({0, -40});

  ::testing::Mock::VerifyAndClearExpectations(this);
  scroll->SetScrollDirection(ScrollDirection::kHorizontal);
  EXPECT_CALL(*this, OnCustomEvent(
                         event_attr::kEventScroll,
                         UnorderedElementsAre(
                             Pair("deltaX", Value(10.f)),
                             Pair("deltaY", Value(0.f)), Pair("scrollLeft", _),
                             Pair("scrollTop", _), Pair("scrollWidth", _),
                             Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  scroll->OnScrollUpdate(10);

  ::testing::Mock::VerifyAndClearExpectations(this);
  scroll->OnScrollUpdate(0);
  scroll->SetClampedOverscrollOffset({-40, 0});
  scroll->SetScrollDirection(ScrollDirection::kVertical);
  EXPECT_CALL(*this, OnCustomEvent(
                         event_attr::kEventScroll,
                         UnorderedElementsAre(
                             Pair("deltaX", Value(0.f)),
                             Pair("deltaY", Value(10.f)), Pair("scrollLeft", _),
                             Pair("scrollTop", _), Pair("scrollWidth", _),
                             Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  scroll->OnScrollUpdate(10);
}

TEST_F_UI(ScrollViewTest, SkipChildAddedDelegateCorrectionWhenDetached) {
  auto scroll_wrapper = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  ScrollView* scroll_view = scroll_wrapper->GetScrollView();
  scroll_view->SetBound(0, 0, 100, 100);
  auto existing_child = std::make_unique<View>(-1, page_.get());
  existing_child->SetBound(0, 0, 100, 200);
  scroll_wrapper->AddChild(existing_child.get(), 0);
  scroll_view->OnLayoutUpdated();
  scroll_view->GetRenderScroll()->ScrollTo(0, 50);

  auto child = std::make_unique<View>(-1, page_.get());
  child->SetBound(0, 200, 100, 100);
  scroll_wrapper->AddChild(child.get(), 1);

  EXPECT_EQ(scroll_view->GetRenderScroll()->ScrollTop(), 50);
}

TEST_F_UI(ScrollViewTest, ScrollTop) {
  auto scroll_view = std::make_unique<ScrollView>(
      -1, ScrollDirection::kHorizontal, page_.get());
  scroll_view->SetBound(0, 0, 300, 100);
  page_->AddChild(scroll_view.get());

  auto view0 = std::make_unique<View>(-1, page_.get());
  view0->SetBound(0, 0, 500, 100);
  scroll_view->AddChild(view0.get(), 0);

  auto view1 = std::make_unique<View>(-1, page_.get());
  view1->SetBound(0, 100, 500, 100);
  scroll_view->AddChild(view1.get(), 1);

  auto view2 = std::make_unique<View>(-1, page_.get());
  view2->SetBound(0, 200, 500, 100);
  scroll_view->AddChild(view2.get(), 2);

  scroll_view->SetAttribute("scroll-top", clay::Value(100));
  scroll_view->SetAttribute("scroll-x", clay::Value(false));
  scroll_view->SetAttribute("scroll-y", clay::Value(true));

  scroll_view->OnLayoutUpdated();
  Layout();

  EXPECT_EQ(100, scroll_view->GetScrollOffset().y());
}

TEST_F_UI(ScrollViewTest, ScrollToIndex) {
  auto scroll_view = std::make_unique<ScrollView>(
      -1, ScrollDirection::kHorizontal, page_.get());
  scroll_view->SetBound(0, 0, 300, 100);
  page_->AddChild(scroll_view.get());

  auto view0 = std::make_unique<View>(-1, page_.get());
  view0->SetBound(0, 0, 500, 100);
  scroll_view->AddChild(view0.get(), 0);

  auto view1 = std::make_unique<View>(-1, page_.get());
  view1->SetBound(0, 100, 500, 100);
  scroll_view->AddChild(view1.get(), 1);

  auto view2 = std::make_unique<View>(-1, page_.get());
  view2->SetBound(0, 200, 500, 100);
  scroll_view->AddChild(view2.get(), 2);

  scroll_view->SetAttribute("scroll-to-index", clay::Value(2));
  scroll_view->SetAttribute("scroll-x", clay::Value(false));
  scroll_view->SetAttribute("scroll-y", clay::Value(true));

  scroll_view->OnLayoutUpdated();
  Layout();

  EXPECT_EQ(200, scroll_view->GetScrollOffset().y());
}

TEST_F_UI(ScrollViewTest, InitialScrollIndexWaitsForScrollableLayout) {
  auto scroll_view =
      std::make_unique<ScrollView>(-1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  page_->AddChild(scroll_view.get());
  scroll_view->SetAttribute("initial-scroll-to-index", clay::Value(2));

  auto view0 = std::make_unique<View>(-1, page_.get());
  auto view1 = std::make_unique<View>(-1, page_.get());
  auto view2 = std::make_unique<View>(-1, page_.get());
  scroll_view->AddChild(view0.get(), 0);
  scroll_view->AddChild(view1.get(), 1);
  scroll_view->AddChild(view2.get(), 2);

  Layout();
  EXPECT_EQ(0, scroll_view->GetScrollOffset().y());

  view0->SetBound(0, 0, 100, 100);
  view1->SetBound(0, 100, 100, 100);
  view2->SetBound(0, 200, 100, 100);
  scroll_view->OnLayoutUpdated();
  Layout();

  EXPECT_EQ(200, scroll_view->GetScrollOffset().y());
}

TEST_F_UI(ScrollViewTest, InitialScrollOffsetUsesLogicalPixels) {
  auto metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 2;
  page_->SetViewportMetrics(metrics);

  auto scroll_view =
      std::make_unique<ScrollView>(-1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  page_->AddChild(scroll_view.get());

  auto content = std::make_unique<View>(-1, page_.get());
  content->SetBound(0, 0, 100, 500);
  scroll_view->AddChild(content.get(), 0);
  scroll_view->OnLayoutUpdated();
  scroll_view->SetAttribute("initial-scroll-offset", clay::Value(50));
  Layout();

  EXPECT_EQ(page_->ConvertFrom<kPixelTypeLogical>(50),
            scroll_view->GetScrollOffset().y());
}

// TODO(liuguoliang): Fix scrollWidth/scrollHeight and add test case
TEST_F_UI(ScrollViewTest, ScrollEvent) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->GetScrollView()->need_scroll_animation_ = false;
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetAttribute("scroll-y", Value(true));
  scroll_view->GetScrollView()->SetOverscrollEnabled(true);
  scroll_view->AddEventCallback(event_attr::kEventScroll);
  scroll_view->AddEventCallback(event_attr::kEventScrollEnd);
  page_->AddChild(scroll_view.get());
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_view->AddChild(content_view.get());

  // By attribute
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(
      *this,
      OnCustomEvent(
          event_attr::kEventScroll,
          UnorderedElementsAre(
              Pair("deltaX", Value(0.f)), Pair("deltaY", Value(200.f)),
              Pair("scrollLeft", Value(0.f)), Pair("scrollTop", Value(200.f)),
              Pair("scrollWidth", Value(100.f)), Pair("scrollHeight", _),
              Pair("isDragging", _))))
      .Times(1);

  scroll_view->SetAttribute("scroll-top", Value(200));

  // By dragging
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(::testing::AtLeast(5));
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollEnd, _)).Times(1);
  DispatchDragEvent({50, 50}, {50, 100}, false);

  // By fling
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(::testing::AtLeast(5));
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollEnd, _)).Times(0);
  DispatchDragEvent({50, 50}, {50, 100}, true);
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(AtLeast(2));
  EXPECT_CALL(
      *this,
      OnCustomEvent(event_attr::kEventScrollEnd,
                    UnorderedElementsAre(
                        Pair("deltaX", _), Pair("deltaY", _),
                        Pair("scrollLeft", Value(0.f)), Pair("scrollTop", _),
                        Pair("scrollWidth", Value(100.f)),
                        Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  DoAnimation(10);
  DoAnimation(1000);
  EXPECT_GT(scroll_view->GetScrollView()->GetScrollOffset().y(), 0);

  // By bounce
  ::testing::Mock::VerifyAndClearExpectations(this);
  scroll_view->SetAttribute("scroll-top", Value(0));
  EXPECT_EQ(scroll_view->GetScrollView()->GetScrollOffset().y(), 0);
  DispatchDragEvent({50, 50}, {50, 100});
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(AtLeast(2));
  EXPECT_CALL(
      *this, OnCustomEvent(event_attr::kEventScrollEnd,
                           UnorderedElementsAre(
                               Pair("deltaX", _), Pair("deltaY", _),
                               Pair("scrollLeft", Value(0.f)),
                               Pair("scrollTop", Value(0.f)),
                               Pair("scrollWidth", Value(100.f)),
                               Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  ResetAnimationTime();
  DoAnimation(10);
  DoAnimation(1000);
  EXPECT_EQ(scroll_view->GetScrollView()->GetScrollOffset().y(), 0);

  // By fling and bounce
  ::testing::Mock::VerifyAndClearExpectations(this);
  DispatchDragEvent({50, 50}, {50, -200}, true, 10, 1);
  EXPECT_GT(scroll_view->GetScrollView()->GetScrollOffset().y(), 200);
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(AtLeast(2));
  EXPECT_CALL(
      *this, OnCustomEvent(event_attr::kEventScrollEnd,
                           UnorderedElementsAre(
                               Pair("deltaX", _), Pair("deltaY", _),
                               Pair("scrollLeft", Value(0.f)),
                               Pair("scrollTop", Value(400.f)),
                               Pair("scrollWidth", Value(100.f)),
                               Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  ResetAnimationTime();
  DoAnimation(10);
  DoAnimation(1000);
  DoAnimation(1000);
  EXPECT_EQ(scroll_view->GetScrollView()->GetScrollOffset().y(), 400);

  // By signal
  ::testing::Mock::VerifyAndClearExpectations(this);
  scroll_view->SetAttribute("scroll-top", Value(0));
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _)).Times(5);
  EXPECT_CALL(
      *this, OnCustomEvent(event_attr::kEventScrollEnd,
                           UnorderedElementsAre(
                               Pair("deltaX", _), Pair("deltaY", _),
                               Pair("scrollLeft", Value(0.f)),
                               Pair("scrollTop", Value(50.f)),
                               Pair("scrollWidth", Value(100.f)),
                               Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  DispatchTouchPadEvent({50, 50}, {50, 100}, 5);
  // Ensure to immediately fire the end signal event for `scrollend`.
  page_->gesture_manager()->EndMouseWheelTransactionByForce();

  // By scrollTo (smooth: false)
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(
      *this,
      OnCustomEvent(
          event_attr::kEventScroll,
          UnorderedElementsAre(
              Pair("deltaX", Value(0.f)), Pair("deltaY", Value(-50.f)),
              Pair("scrollLeft", Value(0.f)), Pair("scrollTop", Value(0.f)),
              Pair("scrollWidth", Value(100.f)), Pair("scrollHeight", _),
              Pair("isDragging", _))))
      .Times(1);
  scroll_view->scrollTo(CreateLynxModuleValues({"offset"}, {Value(0)}));

  // By scrollTo (smooth: true)
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScroll, _))
      .Times(AtLeast(2));
  EXPECT_CALL(
      *this, OnCustomEvent(event_attr::kEventScrollEnd,
                           UnorderedElementsAre(
                               Pair("deltaX", _), Pair("deltaY", _),
                               Pair("scrollLeft", Value(0.f)),
                               Pair("scrollTop", Value(100.f)),
                               Pair("scrollWidth", Value(100.f)),
                               Pair("scrollHeight", _), Pair("isDragging", _))))
      .Times(1);
  scroll_view->scrollTo(
      CreateLynxModuleValues({"offset", "smooth"}, {Value(100), Value(true)}));
  ResetAnimationTime();
  DoAnimation(10);
  DoAnimation(1000);
}

TEST_F_UI(ScrollViewTest, GetScrollInfoReturnsCurrentSchema) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetAttribute("scroll-y", Value(true));
  page_->AddChild(scroll_view.get());
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_view->AddChild(content_view.get());
  scroll_view->GetScrollView()->OnLayoutUpdated();
  scroll_view->GetScrollView()->ScrollTo(false, 40, -1);

  bool callback_invoked = false;
  InvokeUIMethod(
      scroll_view.get(), "getScrollInfo", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        const auto& result = data.GetMap();
        for (const char* key :
             {"scrollX", "scrollY", "scrollRange", "scrollLeft", "scrollTop",
              "scrollWidth", "scrollHeight", "isDragging"}) {
          EXPECT_NE(result.find(key), result.end()) << key;
        }
        EXPECT_FLOAT_EQ(result.at("scrollX").GetFloat(), 0);
        EXPECT_FLOAT_EQ(result.at("scrollY").GetFloat(), 40);
        EXPECT_FLOAT_EQ(result.at("scrollRange").GetFloat(), 400);
        EXPECT_FLOAT_EQ(result.at("scrollLeft").GetFloat(), 0);
        EXPECT_FLOAT_EQ(result.at("scrollTop").GetFloat(), 40);
        EXPECT_FLOAT_EQ(result.at("scrollWidth").GetFloat(), 100);
        EXPECT_FLOAT_EQ(result.at("scrollHeight").GetFloat(), 500);
        EXPECT_FALSE(result.at("isDragging").GetBool());
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ScrollViewTest, GetScrollInfoUsesClientSizeForScrollRange) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetBorderWidth({Side::kTop, Side::kBottom}, {10, 10});
  scroll_view->SetAttribute("scroll-y", Value(true));
  page_->AddChild(scroll_view.get());
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 100);
  scroll_view->AddChild(content_view.get());
  scroll_view->GetScrollView()->OnLayoutUpdated();

  bool callback_invoked = false;
  InvokeUIMethod(
      scroll_view.get(), "getScrollInfo", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        EXPECT_FLOAT_EQ(data.GetMap().at("scrollRange").GetFloat(), 20);
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ScrollViewTest, VoidUIMethodsReturnEmptySuccessData) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetAttribute("scroll-y", Value(true));
  page_->AddChild(scroll_view.get());
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_view->AddChild(content_view.get());
  scroll_view->GetScrollView()->OnLayoutUpdated();

  bool scroll_to_callback_invoked = false;
  InvokeUIMethod(scroll_view.get(), "scrollTo",
                 {{"offset", Value(40)}, {"smooth", Value(false)}},
                 [&scroll_to_callback_invoked](LynxUIMethodResult code,
                                               const clay::Value& data) {
                   scroll_to_callback_invoked = true;
                   EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   EXPECT_TRUE(data.IsNone());
                 });
  EXPECT_TRUE(scroll_to_callback_invoked);
  EXPECT_FLOAT_EQ(scroll_view->GetScrollView()->GetScrollOffset().y(), 40);

  bool auto_scroll_callback_invoked = false;
  InvokeUIMethod(scroll_view.get(), "autoScroll",
                 {{"start", Value(false)}, {"rate", Value(60)}},
                 [&auto_scroll_callback_invoked](LynxUIMethodResult code,
                                                 const clay::Value& data) {
                   auto_scroll_callback_invoked = true;
                   EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   EXPECT_TRUE(data.IsNone());
                 });
  EXPECT_TRUE(auto_scroll_callback_invoked);
}

TEST_F_UI(ScrollViewTest, ScrollToUpperLowerEvent) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetAttribute("scroll-y", Value(true));
  scroll_view->SetAttribute("lower-threshold", Value(50));
  scroll_view->SetAttribute("upper-threshold", Value(50));
  scroll_view->AddEventCallback(event_attr::kEventScrollToUpper);
  scroll_view->AddEventCallback(event_attr::kEventScrollToLower);
  page_->AddChild(scroll_view.get());
  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 500);
  scroll_view->AddChild(content_view.get());

  // To lower
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToLower, _))
      .Times(1);
  scroll_view->SetAttribute("scroll-top", Value(360));
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToLower, _))
      .Times(0);
  scroll_view->SetAttribute("scroll-top", Value(380));
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToLower, _))
      .Times(1);
  scroll_view->SetAttribute("scroll-top", Value(340));
  scroll_view->SetAttribute("scroll-top", Value(380));

  // To upper
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToUpper, _))
      .Times(1);
  scroll_view->SetAttribute("scroll-top", Value(40));
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToUpper, _))
      .Times(0);
  scroll_view->SetAttribute("scroll-top", Value(20));
  ::testing::Mock::VerifyAndClearExpectations(this);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToUpper, _))
      .Times(1);
  scroll_view->SetAttribute("scroll-top", Value(60));
  scroll_view->SetAttribute("scroll-top", Value(20));
}

TEST_F_UI(ScrollViewTest, BounceView) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kHorizontal, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);
  scroll_view->SetAttribute("bounce", Value(true));
  scroll_view->AddEventCallback(event_attr::kEventScrollToBounce);

  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 200, 100);
  scroll_view->AddChild(content_view.get());

  auto bounce_view = std::make_unique<BounceView>(-1, page_.get());
  bounce_view->SetBound(0, 0, 20, 20);
  bounce_view->SetAttribute("direction", Value("right"));
  scroll_view->AddChild(bounce_view.get());

  page_->AddChild(scroll_view.get());

  Layout();

  EXPECT_EQ(bounce_view->BoundsRelativeTo(nullptr).x(), 200);
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToBounce, _))
      .Times(0);

  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 50})});
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kMoveEvent, {50, 50})});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {-150, 50}, {-200, 0})});
  EXPECT_LT(bounce_view->BoundsRelativeTo(nullptr).x(), 80);
  EXPECT_GT(bounce_view->BoundsRelativeTo(nullptr).x(), 20);
  ::testing::Mock::VerifyAndClearExpectations(this);

  // scrolltobounce should be called after touch up
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToBounce, _))
      .Times(1);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {-150, 50})});
  ::testing::Mock::VerifyAndClearExpectations(this);

  DoAnimation();
  DispatchDragEvent({50, 50}, {200, 50}, false);
  // Fling should not trigger scrolltobounce event
  EXPECT_CALL(*this, OnCustomEvent(event_attr::kEventScrollToBounce, _))
      .Times(0);

  DoAnimation();

  DispatchDragEvent({50, 50}, {-40, 50}, true, 5, 5);
  float max_scroll_offset = 0;
  ResetAnimationTime();
  for (int i = 0; i < 50; i++) {
    DoAnimation(16);
    max_scroll_offset =
        std::max(max_scroll_offset,
                 scroll_view->GetScrollView()->TotalScrollOffset().x());
  }
  EXPECT_GT(max_scroll_offset, 120);
  EXPECT_EQ(scroll_view->GetScrollView()->TotalScrollOffset().x(), 100);
}

TEST_F_UI(ScrollViewTest, DoubleSidedBounceView) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kHorizontal, page_.get());
  scroll_view->SetBound(50, 50, 100, 100);

  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 200, 100);
  scroll_view->AddChild(content_view.get());

  auto start_bounce_view = std::make_unique<BounceView>(-1, page_.get());
  start_bounce_view->SetBound(0, 0, 20, 20);
  scroll_view->AddChild(start_bounce_view.get());
  EXPECT_EQ(start_bounce_view->Parent(), scroll_view->GetScrollView());
  start_bounce_view->SetAttribute("direction", Value("left"));

  auto end_bounce_view = std::make_unique<BounceView>(-1, page_.get());
  end_bounce_view->SetBound(0, 0, 20, 20);
  scroll_view->AddChild(end_bounce_view.get());
  EXPECT_EQ(end_bounce_view->Parent(), scroll_view->GetScrollView());
  end_bounce_view->SetAttribute("direction", Value("right"));

  page_->AddChild(scroll_view.get());
  Layout();

  EXPECT_EQ(start_bounce_view->BoundsRelativeTo(scroll_view.get()).x(), -20);
  EXPECT_EQ(start_bounce_view->BoundsRelativeTo(nullptr).x(), 30);
  EXPECT_EQ(end_bounce_view->BoundsRelativeTo(scroll_view.get()).x(), 200);
  EXPECT_EQ(end_bounce_view->BoundsRelativeTo(nullptr).x(), 250);
}

TEST_F_UI(ScrollViewTest, EndBounceViewStartsOutsideShortContentViewport) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  scroll_view->SetBound(0, 0, 100, 100);

  auto content_view = std::make_unique<View>(-1, page_.get());
  content_view->SetBound(0, 0, 100, 40);
  scroll_view->AddChild(content_view.get());

  auto bounce_view = std::make_unique<BounceView>(-1, page_.get());
  bounce_view->SetBound(0, 0, 100, 20);
  bounce_view->SetAttribute("direction", Value("bottom"));
  scroll_view->AddChild(bounce_view.get());

  page_->AddChild(scroll_view.get());
  Layout();

  EXPECT_EQ(bounce_view->BoundsRelativeTo(scroll_view.get()).y(), 100);
}

TEST_F_UI(ScrollViewTest, BounceChildrenPreserveBouncesAttribute) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());
  auto start_bounce_view = std::make_unique<BounceView>(-1, page_.get());
  auto end_bounce_view = std::make_unique<BounceView>(-1, page_.get());
  auto* inner_scroll_view = scroll_view->GetScrollView();

#if defined(OS_ANDROID)
  constexpr bool kBounceSupported = false;
#else
  constexpr bool kBounceSupported = true;
#endif

  scroll_view->SetAttribute("bounces", Value(false));
  scroll_view->AddChild(start_bounce_view.get());
  scroll_view->AddChild(end_bounce_view.get());
  EXPECT_FALSE(inner_scroll_view->IsOverscrollEnabled(false));
  EXPECT_FALSE(inner_scroll_view->IsOverscrollEnabled(true));

  scroll_view->SetAttribute("bounces", Value(true));
  inner_scroll_view->RemoveChild(start_bounce_view.get());
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(false));
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(true));
  EXPECT_EQ(end_bounce_view->Parent(), inner_scroll_view);
  inner_scroll_view->RemoveChild(end_bounce_view.get());
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(false));
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(true));

  scroll_view->SetAttribute("bounces", Value(false));
  EXPECT_FALSE(inner_scroll_view->IsOverscrollEnabled(false));
  EXPECT_FALSE(inner_scroll_view->IsOverscrollEnabled(true));
  scroll_view->SetAttribute("bounce", Value(true));
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(false));
  EXPECT_EQ(kBounceSupported, inner_scroll_view->IsOverscrollEnabled(true));
}

TEST_F_UI(ScrollViewTest, FadingEdgeLength) {
  auto scroll_view = std::make_unique<ScrollWrapper>(
      -1, ScrollDirection::kVertical, page_.get());

  scroll_view->SetAttribute("fading-edge-length", Value("20px"));
  EXPECT_EQ(scroll_view->GetScrollView()->GetRenderScroll()->FadingEdgeLength(),
            20);

  scroll_view->SetAttribute("fading-edge-length", Value("-1px"));
  EXPECT_EQ(scroll_view->GetScrollView()->GetRenderScroll()->FadingEdgeLength(),
            0);
}

}  // namespace clay

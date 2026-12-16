// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>
#include <vector>

#include "base/include/fml/thread.h"
#include "clay/ui/common/overlay_manager.h"
#include "clay/ui/component/component_constants.h"
#include "clay/ui/component/overlay_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/scroll_view.h"
#include "clay/ui/component/view.h"
#include "clay/ui/event/key_event.h"
#include "clay/ui/gesture_handler/handler/gesture_handler_test_utils.h"
#include "clay/ui/rendering/render_object.h"
#include "clay/ui/testing/ui_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

PointerEvent CreateDownPointer(float x, float y) {
  PointerEvent event(PointerEvent::EventType::kDownEvent);
  event.position = {x, y};
  return event;
}

class OffsetOverlayView : public OverlayView {
 public:
  OffsetOverlayView(uint32_t id, PageView* page_view, Point touch_offset,
                    bool is_system_overlay)
      : OverlayView(id, page_view),
        touch_offset_(touch_offset),
        is_system_overlay_(is_system_overlay) {}

  bool ShouldChangeOffset() const override { return true; }
  bool IsSystemOverlay() const override { return is_system_overlay_; }
  Point GetTouchOffset() const override { return touch_offset_; }

 private:
  Point touch_offset_;
  bool is_system_overlay_;
};

class OverlayEventDelegate : public testing::MockEventDelegate {
 public:
  MOCK_METHOD(void, OnOverlayEvent,
              (int, const char*, int, const char**, const char*), (override));
};

void ExpectHitTestResult(const HitTestResult& result,
                         std::initializer_list<BaseView*> expected) {
  ASSERT_EQ(result.size(), expected.size());
  auto result_it = result.begin();
  for (auto* expected_target : expected) {
    EXPECT_EQ(result_it->get(), expected_target);
    ++result_it;
  }
}

}  // namespace

TEST(OverlayViewTest, ShowAndHide) {
  auto thread = std::make_unique<fml::Thread>("ui");
  std::unique_ptr<PageView> page_view =
      std::make_unique<PageView>(0, nullptr, thread->GetTaskRunner());
  page_view->SetBound(0, 0, 1000, 1000);
  std::unique_ptr<OverlayView> overlay1 =
      std::make_unique<OverlayView>(1, page_view.get());
  std::unique_ptr<OverlayView> overlay2 =
      std::make_unique<OverlayView>(2, page_view.get());
  overlay1->SetBound(0, 0, 1000, 1000);
  overlay2->SetBound(0, 0, 1000, 1000);

  auto child1 = std::make_unique<View>(3, page_view.get());
  child1->SetBound(0, 0, 100, 100);
  overlay1->AddChild(child1.get());

  auto child2 = std::make_unique<View>(4, page_view.get());
  child2->SetBound(100, 100, 200, 200);
  overlay2->AddChild(child2.get());

  FloatPoint unused;
  EXPECT_EQ(page_view->GetTopViewToAcceptEvent(FloatPoint(10, 10), &unused),
            page_view.get());

  EXPECT_EQ(page_view->overlay_manager()->overlays_.size(), (size_t)0);

  page_view->AddChild(overlay1.get());
  page_view->AddChild(overlay2.get());

  page_view->Layout();

  EXPECT_EQ(page_view->overlay_manager()->overlays_.size(), (size_t)2);

  overlay2->Hide();

  EXPECT_EQ(page_view->overlay_manager()->overlays_.size(), (size_t)1);

  EXPECT_EQ(page_view->GetTopViewToAcceptEvent(FloatPoint(10, 10), &unused),
            child1.get());
  EXPECT_EQ(page_view->GetTopViewToAcceptEvent(FloatPoint(110, 10), &unused),
            page_view.get());

  overlay2->SetPassEventsThrough(false);
  overlay2->Show();

  EXPECT_EQ(page_view->overlay_manager()->overlays_.size(), (size_t)2);
  EXPECT_EQ(page_view->GetTopViewToAcceptEvent(FloatPoint(110, 10), &unused),
            overlay2.get());
  EXPECT_EQ(page_view->GetTopViewToAcceptEvent(FloatPoint(110, 110), &unused),
            child2.get());
}

TEST(OverlayViewTest, Level) {
  auto thread = std::make_unique<fml::Thread>("ui");
  std::unique_ptr<PageView> page_view =
      std::make_unique<PageView>(-1, nullptr, thread->GetTaskRunner());
  page_view->SetBound(0, 0, 1000, 1000);
  std::unique_ptr<OverlayView> overlay1 =
      std::make_unique<OverlayView>(-1, page_view.get());
  std::unique_ptr<OverlayView> overlay2 =
      std::make_unique<OverlayView>(-1, page_view.get());

  page_view->AddChild(overlay1.get());
  page_view->AddChild(overlay2.get());

  page_view->Layout();

  // The larger the level, the lower it will be displayed
  overlay1->Hide();
  overlay2->Hide();
  overlay1->SetLevel(1);
  overlay2->SetLevel(2);
  overlay1->Show();
  overlay2->Show();
  EXPECT_EQ(page_view->overlay_manager()->overlays_.back(), overlay1.get());
  overlay1->Hide();
  overlay2->Hide();
  overlay1->SetLevel(2);
  overlay2->SetLevel(1);
  overlay1->Show();
  overlay2->Show();
  EXPECT_EQ(page_view->overlay_manager()->overlays_.back(), overlay2.get());

  // For overlays with the same level, the newly added ones are at the front (to
  // user).
  overlay1->Hide();
  overlay2->Hide();
  overlay1->SetLevel(1);
  overlay2->SetLevel(1);
  overlay1->Show();
  overlay2->Show();
  EXPECT_EQ(page_view->overlay_manager()->overlays_.back(), overlay2.get());
  overlay1->Hide();
  overlay2->Hide();
  overlay1->SetLevel(1);
  overlay2->SetLevel(1);
  overlay2->Show();
  overlay1->Show();
  EXPECT_EQ(page_view->overlay_manager()->overlays_.back(), overlay1.get());
}

TEST(OverlayViewTest, RequestCloseSendsBothEventNamesForInPageOverlays) {
  auto thread = std::make_unique<fml::Thread>("ui");
  ::testing::StrictMock<OverlayEventDelegate> delegate;
  PageView page_view(0, nullptr, thread->GetTaskRunner());
  OverlayView legacy_overlay(1, &page_view);
  OverlayView page_overlay(2, &page_view);
  OffsetOverlayView system_overlay(3, &page_view, Point(), true);
  legacy_overlay.AddEventCallback("onRequestClose");
  page_overlay.AddEventCallback("onRequestClose");
  page_overlay.AddEventCallback(event_attr::kEventRequestClose);
  system_overlay.AddEventCallback(event_attr::kEventRequestClose);
  // Lower levels sit above higher levels in the overlay stack.
  legacy_overlay.SetLevel(3);
  system_overlay.SetLevel(2);
  page_view.AddChild(&legacy_overlay);
  page_view.AddChild(&page_overlay);
  page_view.AddChild(&system_overlay);
  page_view.Layout();
  page_view.SetEventDelegate(&delegate);

  using ::testing::_;
  using ::testing::StrEq;
  ::testing::InSequence sequence;
  EXPECT_CALL(delegate, OnOverlayEvent(2, _, _, _, StrEq("onRequestClose")));
  EXPECT_CALL(delegate, OnOverlayEvent(2, _, _, _, StrEq("requestclose")));

  auto* manager = page_view.overlay_manager();
  const KeyEvent down(0, KeyEventType::kDown, PhysicalKeyboardKey::kEscape,
                      LogicalKeyboardKey::kEscape, false, "");
  const KeyEvent up(0, KeyEventType::kUp, PhysicalKeyboardKey::kEscape,
                    LogicalKeyboardKey::kEscape, false, "");
  EXPECT_TRUE(manager->DispatchKeyEvent(&down));
  EXPECT_TRUE(manager->DispatchKeyEvent(&up));
  EXPECT_TRUE(page_overlay.Visible());
  EXPECT_CALL(delegate, OnOverlayEvent(2, _, _, _, StrEq("onDismissOverlay")));
  page_overlay.SetAttribute("visible", Value(false));
  EXPECT_CALL(delegate, OnOverlayEvent(3, _, _, _, StrEq("onRequestClose")));
  EXPECT_TRUE(manager->DispatchKeyEvent(&down));
  EXPECT_TRUE(manager->DispatchKeyEvent(&up));

  system_overlay.SetAttribute("visible", Value(false));
  EXPECT_CALL(delegate, OnOverlayEvent(1, _, _, _, StrEq("onRequestClose")));
  EXPECT_CALL(delegate, OnOverlayEvent(1, _, _, _, StrEq("requestclose")));
  EXPECT_TRUE(manager->DispatchKeyEvent(&down));
  EXPECT_TRUE(manager->DispatchKeyEvent(&up));
  page_view.SetEventDelegate(nullptr);
}

TEST(OverlayViewTest, RequestCloseStopsWhenLegacyCallbackDestroysOverlay) {
  auto thread = std::make_unique<fml::Thread>("ui");
  ::testing::StrictMock<OverlayEventDelegate> delegate;
  PageView page_view(0, nullptr, thread->GetTaskRunner());
  auto overlay =
      std::make_unique<OffsetOverlayView>(1, &page_view, Point(), false);
  overlay->AddEventCallback("onRequestClose");
  overlay->AddEventCallback(event_attr::kEventRequestClose);
  page_view.AddChild(overlay.get());
  page_view.Layout();
  page_view.SetEventDelegate(&delegate);

  using ::testing::_;
  EXPECT_CALL(delegate,
              OnOverlayEvent(1, _, _, _, ::testing::StrEq("onRequestClose")))
      .WillOnce(::testing::InvokeWithoutArgs([&] {
        page_view.RemoveChild(overlay.get());
        overlay.reset();
      }));
  const KeyEvent down(0, KeyEventType::kDown, PhysicalKeyboardKey::kEscape,
                      LogicalKeyboardKey::kEscape, false, "");
  EXPECT_TRUE(page_view.overlay_manager()->DispatchKeyEvent(&down));
  EXPECT_FALSE(overlay);
  page_view.SetEventDelegate(nullptr);
}

class OverlayViewEventThroughTest : public UITest {};

TEST_F_UI(OverlayViewEventThroughTest,
          PassThroughChildContinuesHitTestingUnderlyingPage) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  overlay_child->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(
      result, {overlay_child.get(), nullptr, underlying.get(), page_.get()});
  EXPECT_TRUE(result.front()->ShouldPassEventToNative());

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      underlying.get());
  EXPECT_EQ(relative_position, FloatPoint(50, 50));
}

TEST_F_UI(OverlayViewEventThroughTest,
          RegularOverlayChildStopsHitTestingUnderlyingPage) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {overlay_child.get(), nullptr});
  EXPECT_FALSE(result.front()->ShouldPassEventToNative());

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      overlay_child.get());
}

TEST_F_UI(OverlayViewEventThroughTest, OverlayEventThroughIsInheritedByChild) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  overlay->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(
      result, {overlay_child.get(), nullptr, underlying.get(), page_.get()});
  EXPECT_TRUE(result.front()->ShouldPassEventToNative());

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      underlying.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          ExplicitFalseChildStopsInheritedOverlayEventThrough) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  overlay->SetEventThrough(true);
  overlay_child->SetEventThrough(false);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {overlay_child.get(), nullptr});
  EXPECT_FALSE(result.front()->ShouldPassEventToNative());

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      overlay_child.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          BlockingOverlayStopsEventThroughChildAtOverlayBoundary) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  overlay->SetPassEventsThrough(false);
  overlay_child->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {overlay_child.get(), overlay.get(), nullptr});
  EXPECT_TRUE(result.front()->ShouldPassEventToNative());
  EXPECT_EQ(result.back().get(), nullptr);

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      overlay.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          PassThroughOverlaySurfaceFallsThroughWithoutBoundary) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {underlying.get(), page_.get()});

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      underlying.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          LowerBlockingOverlayStopsTopEventThroughOverlay) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto blocking_overlay = std::make_unique<OverlayView>(2, page_.get());
  auto pass_through_overlay = std::make_unique<OverlayView>(3, page_.get());
  auto pass_through_child = std::make_unique<View>(4, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(blocking_overlay.get());
  page_->AddChild(pass_through_overlay.get());
  pass_through_overlay->AddChild(pass_through_child.get());
  underlying->SetBound(0, 0, 100, 100);
  blocking_overlay->SetBound(0, 0, 100, 100);
  pass_through_overlay->SetBound(0, 0, 100, 100);
  pass_through_child->SetBound(0, 0, 100, 100);
  blocking_overlay->SetPassEventsThrough(false);
  pass_through_child->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {pass_through_child.get(), nullptr,
                               blocking_overlay.get(), nullptr});

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      blocking_overlay.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          MultipleEventThroughOverlayChildrenReachUnderlyingPage) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto lower_overlay = std::make_unique<OverlayView>(2, page_.get());
  auto lower_child = std::make_unique<View>(3, page_.get());
  auto upper_overlay = std::make_unique<OverlayView>(4, page_.get());
  auto upper_child = std::make_unique<View>(5, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(lower_overlay.get());
  page_->AddChild(upper_overlay.get());
  lower_overlay->AddChild(lower_child.get());
  upper_overlay->AddChild(upper_child.get());
  underlying->SetBound(0, 0, 100, 100);
  lower_overlay->SetBound(0, 0, 100, 100);
  lower_child->SetBound(0, 0, 100, 100);
  upper_overlay->SetBound(0, 0, 100, 100);
  upper_child->SetBound(0, 0, 100, 100);
  lower_child->SetEventThrough(true);
  upper_child->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {upper_child.get(), nullptr, lower_child.get(),
                               nullptr, underlying.get(), page_.get()});

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      underlying.get());
}

TEST_F_UI(OverlayViewEventThroughTest,
          PageEventThroughIsInheritedAcrossOverlayBoundary) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<OverlayView>(2, page_.get());
  auto overlay_child = std::make_unique<View>(3, page_.get());
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(overlay_child.get());
  underlying->SetBound(0, 0, 100, 100);
  overlay->SetBound(0, 0, 100, 100);
  overlay_child->SetBound(0, 0, 100, 100);
  page_->SetEventThrough(true);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(
      result, {overlay_child.get(), nullptr, underlying.get(), page_.get()});
  for (const auto& target : result) {
    if (target) {
      EXPECT_TRUE(target->ShouldPassEventToNative());
    }
  }

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      nullptr);
}

TEST_F_UI(OverlayViewEventThroughTest,
          OverlayPassThroughUsesOffsetOnlyForInPageOverlay) {
  auto underlying = std::make_unique<View>(1, page_.get());
  auto overlay =
      std::make_unique<OffsetOverlayView>(2, page_.get(), Point(20, 30), false);
  page_->AddChild(underlying.get());
  page_->AddChild(overlay.get());
  underlying->SetBound(60, 70, 20, 20);
  overlay->SetBound(0, 0, 100, 100);
  Layout();

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {underlying.get(), page_.get()});

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      underlying.get());
  EXPECT_EQ(relative_position, FloatPoint(10, 10));

  page_->RemoveChild(overlay.get());
  auto system_overlay =
      std::make_unique<OffsetOverlayView>(3, page_.get(), Point(20, 30), true);
  page_->AddChild(system_overlay.get());
  system_overlay->SetBound(0, 0, 100, 100);
  Layout();

  result.clear();
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ExpectHitTestResult(result, {page_.get()});
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      page_.get());
  EXPECT_EQ(relative_position, FloatPoint(50, 50));
}

TEST_F_UI(OverlayViewEventThroughTest,
          BlockNativeEventAreasUseOverlayCoordinatesPerPointer) {
  auto overlay =
      std::make_unique<OffsetOverlayView>(1, page_.get(), Point(20, 30), false);
  auto child = std::make_unique<View>(2, page_.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(child.get());
  overlay->SetBound(0, 0, 200, 160);
  child->SetBound(25, 15, 100, 120);
  Value::Array region;
  for (const char* size : {"10px", "20px", "30%", "25%"}) {
    region.emplace_back(size);
  }
  Value::Array areas;
  areas.emplace_back(std::move(region));
  overlay->SetAttribute("block-native-event-areas", Value(std::move(areas)));
  Layout();

  using EventType = PointerEvent::EventType;
  auto* manager = page_->gesture_manager();
  const auto& flags = manager->GetHitTestResponsiveResult();
  auto dispatch = [&](int pointer_id, EventType type, FloatPoint position) {
    std::vector<PointerEvent> events{CreatePointer(pointer_id, type, position)};
    manager->HandlePointerEvents(page_.get(), events);
  };
  const FloatPoint inside(70, 60);
  const FloatPoint on_right_edge(90, 60);
  // By default, only the child stays on the hit path.
  dispatch(0, EventType::kDownEvent, inside);
  EXPECT_FALSE(flags.should_block_native_event);
  dispatch(0, EventType::kUpEvent, inside);

  overlay->SetPassEventsThrough(false);
  dispatch(1, EventType::kDownEvent, inside);
  EXPECT_TRUE(flags.should_block_native_event);
  dispatch(1, EventType::kMoveEvent, on_right_edge);
  dispatch(2, EventType::kDownEvent, on_right_edge);
  EXPECT_TRUE(flags.should_block_native_event);
  manager->RefreshHitTestTargetResponsive();
  EXPECT_TRUE(flags.should_block_native_event);
  dispatch(1, EventType::kCancel, on_right_edge);
  EXPECT_FALSE(flags.should_block_native_event);
  dispatch(2, EventType::kUpEvent, on_right_edge);

  overlay->SetAttribute("block-native-event", Value(true));
  dispatch(3, EventType::kDownEvent, on_right_edge);
  EXPECT_TRUE(flags.should_block_native_event);
  dispatch(3, EventType::kUpEvent, on_right_edge);
  overlay->SetAttribute("block-native-event", Value(false));

  dispatch(0, EventType::kSignalEvent, inside);
  manager->RefreshHitTestTargetResponsive();
  EXPECT_FALSE(flags.should_block_native_event);

  overlay->SetAttribute("block-native-event-areas", Value{});
  dispatch(4, EventType::kDownEvent, inside);
  EXPECT_FALSE(flags.should_block_native_event);
  dispatch(4, EventType::kUpEvent, inside);
}

}  // namespace clay

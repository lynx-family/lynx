// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "base/include/auto_reset.h"
#include "clay/fml/logging.h"
#include "clay/gfx/rendering_backend.h"
#include "clay/lynx_adaptor/layout_context_clay.h"
#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/native_view.h"
#include "clay/ui/component/overlay_view.h"
#include "clay/ui/component/scroll_view.h"
#include "clay/ui/component/text/text_view.h"
#include "clay/ui/component/view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/component/view_tree_observer.h"
#include "clay/ui/gesture/mouse_region_manager.h"
#include "clay/ui/gesture_handler/handler/gesture_handler_test_utils.h"
#include "clay/ui/rendering/render_container.h"
#include "clay/ui/shadow/inline_view_shadow_node.h"
#include "clay/ui/shadow/shadow_node_owner.h"
#include "clay/ui/testing/ui_test.h"
#include "core/public/ui_operation_queue_interface.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {

namespace {

constexpr uint32_t kPointerEventsAuto = 0;
constexpr uint32_t kPointerEventsNone = 1;

Value BasicShape(ClayBasicShapeType type,
                 std::initializer_list<ClayPlatformLength> lengths) {
  Value::Array shape;
  shape.emplace_back(static_cast<int32_t>(type));
  for (const auto& length : lengths) {
    shape.emplace_back(length.value);
    shape.emplace_back(static_cast<int32_t>(length.unit));
  }
  return Value(std::move(shape));
}

}  // namespace

PointerEvent CreateDownPointer(float x, float y) {
  PointerEvent event(PointerEvent::EventType::kDownEvent);
  event.position = {x, y};
  return event;
}

Value CreateEventThroughActiveRegions(
    std::initializer_list<const char*> region_values) {
  Value::Array region;
  for (const char* region_value : region_values) {
    region.emplace_back(std::string(region_value));
  }
  Value::Array regions;
  regions.emplace_back(std::move(region));
  return Value(std::move(regions));
}

class BaseViewTest : public UITest {};

clay::Value::Array BackgroundImage(const std::string& url) {
  clay::Value::Array background_image;
  background_image.emplace_back(
      static_cast<uint32_t>(ClayBackgroundImageType::kUrl));
  background_image.emplace_back(url);
  return background_image;
}

double GetNumber(const clay::Value& value) {
  if (value.IsFloat()) {
    return value.GetFloat();
  }
  if (value.IsDouble()) {
    return value.GetDouble();
  }
  if (value.IsInt()) {
    return value.GetInt();
  }
  if (value.IsUint()) {
    return value.GetUint();
  }
  if (value.IsLong()) {
    return static_cast<double>(value.GetLong());
  }
  return 0;
}

class CountingInvalidationView final : public BaseView {
 public:
  explicit CountingInvalidationView(PageView* page)
      : BaseView(-1, "counting_view", std::make_unique<RenderContainer>(),
                 page) {}

  void Invalidate() override { ++invalidation_count_; }

  int invalidation_count() const { return invalidation_count_; }

 private:
  int invalidation_count_ = 0;
};

class ImageLoaderTokenView final : public View {
 public:
  explicit ImageLoaderTokenView(PageView* page) : View(1, page) {}

  bool IsCurrent(bool background, int token) const {
    return IsImageLoaderTokenCurrent(background, token);
  }

  int Current(bool background) const {
    return background ? GetCurrentImageLoaderToken()
                      : GetCurrentMaskImageLoaderToken();
  }
};

class BackgroundEventView final : public BaseView {
 public:
  BackgroundEventView(int32_t callback_id, PageView* page)
      : BaseView(-1, "background_event_view",
                 std::make_unique<RenderContainer>(), page),
        callback_id_(callback_id) {}

  void NotifyBackgroundEvent(bool success, Value::Map detail = {}) {
    NotifyBgImageLoadStatus(success, std::move(detail));
  }

  int GetCallbackId() override { return callback_id_; }

 private:
  int32_t callback_id_;
};

TEST_F_UI(BaseViewTest, ConsumeSlideMatchesTheOriginalPointersHitPath) {
  auto parent = std::make_unique<View>(1, page_.get());
  auto child = std::make_unique<View>(2, page_.get());
  page_->AddChild(parent.get());
  parent->AddChild(child.get());
  parent->SetBound(0, 0, 100, 100);
  child->SetBound(0, 0, 50, 50);
  Value::Array parent_ranges;
  parent_ranges.emplace_back(Value{Value(20), Value(40)});
  parent->SetAttribute("consume-slide-event", Value(std::move(parent_ranges)));
  Value::Array child_ranges;
  child_ranges.emplace_back(Value{Value(-10), Value(10)});
  child->SetAttribute("consume-slide-event", Value(std::move(child_ranges)));
  Layout();

  using EventType = PointerEvent::EventType;
  auto* manager = page_->gesture_manager();
  auto dispatch = [&](int id, EventType type, FloatPoint point) {
    std::vector<PointerEvent> events{CreatePointer(id, type, point)};
    manager->HandlePointerEvents(page_.get(), events);
  };
  dispatch(7, EventType::kDownEvent, {10, 10});
  ASSERT_TRUE(manager->GetHitTestResponsiveResult().has_consume_slide_event);
  const int first = manager->LastDownPointerId();
  EXPECT_TRUE(manager->ShouldConsumeSlideEvent(first, -10));
  EXPECT_TRUE(manager->ShouldConsumeSlideEvent(first, 40));
  EXPECT_FALSE(manager->ShouldConsumeSlideEvent(first, 15));
  EXPECT_FALSE(manager->ShouldConsumeSlideEvent(first, 180));

  dispatch(8, EventType::kDownEvent, {75, 75});
  const int second = manager->LastDownPointerId();
  ASSERT_NE(first, second);
  EXPECT_FALSE(manager->ShouldConsumeSlideEvent(second, 0));
  EXPECT_TRUE(manager->ShouldConsumeSlideEvent(first, 0));
  dispatch(7, EventType::kUpEvent, {10, 10});
  EXPECT_FALSE(manager->ShouldConsumeSlideEvent(first, 0));
  EXPECT_TRUE(manager->ShouldConsumeSlideEvent(second, 30));
  dispatch(8, EventType::kCancel, {75, 75});
  EXPECT_FALSE(manager->ShouldConsumeSlideEvent(second, 30));
}

TEST_F_UI(BaseViewTest, ImageLoaderTokensInvalidateOnlyTheirResourceType) {
  ImageLoaderTokenView view(page_.get());

  const int background_token = view.Current(true);
  const int mask_token = view.Current(false);

  view.SetBackground(BackgroundData{});
  EXPECT_FALSE(view.IsCurrent(true, background_token));
  EXPECT_TRUE(view.IsCurrent(false, mask_token));

  view.ClearMask();
  EXPECT_FALSE(view.IsCurrent(false, mask_token));
}

TEST_F_UI(BaseViewTest, BackgroundErrorRequiresListenerAndPreservesDetail) {
  constexpr int kCallbackId = 42;
  BackgroundEventView view(kCallbackId, page_.get());

  int event_count = 0;
  lynx::base::AutoReset<decltype(custom_event_callback_)> callback(
      &custom_event_callback_,
      [&](int id, const char* event_name, Value::Map detail) {
        ++event_count;
        EXPECT_EQ(id, kCallbackId);
        EXPECT_STREQ(event_name, "bgerror");
        const auto url = detail.find("url");
        ASSERT_NE(url, detail.end());
        ASSERT_TRUE(url->second.IsString());
        EXPECT_EQ(url->second.GetString(), "missing.png");
        const auto error = detail.find("errMsg");
        ASSERT_NE(error, detail.end());
        ASSERT_TRUE(error->second.IsString());
        EXPECT_EQ(error->second.GetString(), "resource load fail");
      });

  // A completion only dispatches the event for its own registered outcome.
  view.NotifyBackgroundEvent(false);
  view.AddEventCallback(event_attr::kEventBgError);
  view.NotifyBackgroundEvent(true);
  EXPECT_EQ(event_count, 0);

  Value::Map detail;
  detail.emplace("url", Value("missing.png"));
  detail.emplace("errMsg", Value("resource load fail"));
  view.NotifyBackgroundEvent(false, std::move(detail));
  EXPECT_EQ(event_count, 1);
}

TEST_F_UI(BaseViewTest, BackgroundLoadRequiresListenerAndPreservesDetail) {
  constexpr int kCallbackId = 42;
  BackgroundEventView view(kCallbackId, page_.get());

  int event_count = 0;
  lynx::base::AutoReset<decltype(custom_event_callback_)> callback(
      &custom_event_callback_,
      [&](int id, const char* event_name, Value::Map detail) {
        ++event_count;
        EXPECT_EQ(id, kCallbackId);
        EXPECT_STREQ(event_name, "bgload");
        const auto url = detail.find("url");
        ASSERT_NE(url, detail.end());
        ASSERT_TRUE(url->second.IsString());
        EXPECT_EQ(url->second.GetString(), "background.png");
        const auto width = detail.find("width");
        const auto height = detail.find("height");
        ASSERT_NE(width, detail.end());
        ASSERT_NE(height, detail.end());
        ASSERT_TRUE(width->second.IsInt());
        ASSERT_TRUE(height->second.IsInt());
        EXPECT_EQ(width->second.GetInt(), 32);
        EXPECT_EQ(height->second.GetInt(), 48);
      });

  view.NotifyBackgroundEvent(true);
  view.AddEventCallback(event_attr::kEventBgLoad);
  view.NotifyBackgroundEvent(false);
  EXPECT_EQ(event_count, 0);

  Value::Map detail;
  detail.emplace("url", Value("background.png"));
  detail.emplace("width", Value(32));
  detail.emplace("height", Value(48));
  view.NotifyBackgroundEvent(true, std::move(detail));
  EXPECT_EQ(event_count, 1);
}

TEST_F_UI(BaseViewTest, InsetPercentagesFollowEachAxisAndResize) {
  constexpr auto kPercent = ClayPlatformLengthUnit::kPercentage;
  View view(42, page_.get());
  view.SetBound(0, 0, 200, 100);
  view.SetAttribute("clip-path",
                    BasicShape(ClayBasicShapeType::kInset, {{0.1, kPercent},
                                                            {0.2, kPercent},
                                                            {0.1, kPercent},
                                                            {0.2, kPercent}}));

  auto& clip = view.render_object()->ClipPath();
  ASSERT_TRUE(std::holds_alternative<GrPath>(clip));
  GrPath expected;
  PATH_ADD_RECT(expected, skity::Rect::MakeLTRB(40, 10, 160, 90));
  EXPECT_EQ(std::get<GrPath>(clip), expected);

  view.SetBound(0, 0, 200, 150);
  ASSERT_TRUE(std::holds_alternative<GrPath>(clip));
  GrPath resized;
  PATH_ADD_RECT(resized, skity::Rect::MakeLTRB(40, 15, 160, 135));
  EXPECT_EQ(std::get<GrPath>(clip), resized);
}

TEST_F_UI(BaseViewTest, InsetShapeChangesWithoutResizing) {
  constexpr auto kNumber = ClayPlatformLengthUnit::kNumber;
  View view(42, page_.get());
  view.SetBound(0, 0, 200, 100);
  const auto inset =
      BasicShape(ClayBasicShapeType::kInset,
                 {{10, kNumber}, {20, kNumber}, {10, kNumber}, {20, kNumber}});
  view.SetAttribute("clip-path", inset);
  auto& clip = view.render_object()->ClipPath();
  ASSERT_TRUE(std::holds_alternative<GrPath>(clip));

  view.SetAttribute("clip-path",
                    BasicShape(ClayBasicShapeType::kCircle,
                               {{25, kNumber}, {70, kNumber}, {50, kNumber}}));
  ASSERT_TRUE(std::holds_alternative<FloatRoundedRect>(clip));
  FloatRoundedRect circle;
  circle.SetOval({45, 25, 50, 50});
  EXPECT_EQ(std::get<FloatRoundedRect>(clip), circle);

  view.SetAttribute(
      "clip-path",
      BasicShape(ClayBasicShapeType::kEllipse,
                 {{30, kNumber}, {20, kNumber}, {70, kNumber}, {50, kNumber}}));
  ASSERT_TRUE(std::holds_alternative<FloatRoundedRect>(clip));
  FloatRoundedRect ellipse;
  ellipse.SetOval({40, 30, 60, 40});
  EXPECT_EQ(std::get<FloatRoundedRect>(clip), ellipse);

  view.SetAttribute("clip-path", inset);
  ASSERT_TRUE(std::holds_alternative<GrPath>(clip));
  GrPath expected;
  PATH_ADD_RECT(expected, skity::Rect::MakeLTRB(20, 10, 180, 90));
  EXPECT_EQ(std::get<GrPath>(clip), expected);
}

TEST_F_UI(BaseViewTest, RoundedInsetPreservesCornerRadii) {
  constexpr auto kNumber = ClayPlatformLengthUnit::kNumber;
  View view(42, page_.get());
  view.SetBound(0, 0, 200, 100);
  view.SetAttribute("clip-path",
                    BasicShape(ClayBasicShapeType::kInset, {{10, kNumber},
                                                            {0, kNumber},
                                                            {0, kNumber},
                                                            {10, kNumber},
                                                            {24, kNumber},
                                                            {8, kNumber},
                                                            {6, kNumber},
                                                            {16, kNumber},
                                                            {12, kNumber},
                                                            {4, kNumber},
                                                            {16, kNumber},
                                                            {24, kNumber}}));

  const auto& clip = view.render_object()->ClipPath();
  ASSERT_TRUE(std::holds_alternative<GrPath>(clip));
  skity::Vec2 radii[4] = {{24, 8}, {6, 16}, {12, 4}, {16, 24}};
  skity::RRect rrect;
  rrect.SetRectRadii(skity::Rect::MakeLTRB(10, 10, 200, 100), radii);
  GrPath expected;
  PATH_ADD_RRECT(expected, rrect);
  EXPECT_EQ(std::get<GrPath>(clip), expected);
}

TEST_F_UI(BaseViewTest, LayoutChangeReportsLogicalBoundsOnlyWithListener) {
  auto metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 2;
  page_->SetViewportMetrics(metrics);

  View view(42, page_.get());
  view.SetIdSelector("layout-target");
  int event_count = 0;
  int event_id = -1;
  Value::Map detail;
  lynx::base::AutoReset<decltype(layout_change_callback_)> callback(
      &layout_change_callback_, [&](int id, Value::Map bounds) {
        ++event_count;
        event_id = id;
        detail = std::move(bounds);
      });

  view.SetBound(0, 0, 5, 5);
  EXPECT_EQ(event_count, 0);

  // Clay stores physical bounds on Android but reports logical coordinates.
  constexpr float scale = kPixelTypeClay == kPixelTypePhysical ? 2.f : 1.f;
  view.AddEventCallback("layoutchange");
  view.SetBound(12 * scale, 8 * scale, 40 * scale, 25 * scale);

  ASSERT_EQ(event_count, 1);
  EXPECT_EQ(event_id, 42);
  const auto selector = detail.find("id");
  ASSERT_NE(selector, detail.end());
  ASSERT_TRUE(selector->second.IsString());
  EXPECT_EQ(selector->second.GetString(), "layout-target");
  const std::initializer_list<std::pair<const char*, float>> expected_bounds = {
      {"left", 12},   {"top", 8},    {"right", 52},
      {"bottom", 33}, {"width", 40}, {"height", 25}};
  for (const auto& [key, expected] : expected_bounds) {
    const auto value = detail.find(key);
    ASSERT_NE(value, detail.end()) << key;
    ASSERT_TRUE(value->second.IsFloat()) << key;
    EXPECT_FLOAT_EQ(value->second.GetFloat(), expected) << key;
  }
}

TEST_F_UI(BaseViewTest, StableRasterAnimationStateDoesNotInvalidate) {
  page_->SetRasterAnimationEnabled(true);
  CountingInvalidationView view(page_.get());

  ASSERT_FALSE(
      view.render_object()->HasAnimation(ClayAnimationPropertyType::kOpacity));
  view.UpdateKeyframesRasterAnimation();

  EXPECT_EQ(view.invalidation_count(), 0);
}

TEST_F_UI(BaseViewTest, RegistersDetectorsUpdatedDuringGestureCallback) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  View existing_view(1, page_.get());
  View new_view(2, page_.get());
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  using lynx::tasm::GestureType;
  using lynx::tasm::gesture::GestureCallbackType;
  existing_view.SetGestureDetectorMap(
      {{1, MakeDetector(1, GestureType::PAN, {GestureCallbackType::kBegin})}});
  const int original_id = existing_view.GestureArenaMemberId();

  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onBegin", 1, 1, ::testing::_))
      .WillOnce([&](const std::string&, int, uint32_t, Value) {
        existing_view.SetGestureDetectorMap(
            {{2, MakeDetector(2, GestureType::PAN,
                              {GestureCallbackType::kBegin})}});
        new_view.SetGestureDetectorMap(
            {{3, MakeDetector(3, GestureType::PAN,
                              {GestureCallbackType::kBegin})}});
      });
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onBegin", 1, 2, ::testing::_))
      .Times(1);
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onBegin", 2, 3, ::testing::_))
      .Times(1);

  HitTestResult existing_hits{existing_view.GetHitTestTargetWeakPtr()};
  HitTestResult new_hits{new_view.GetHitTestTargetWeakPtr()};
  auto down = CreateDownPointer(0, 0);
  PointerEvent cancel(PointerEvent::EventType::kCancel);
  dispatcher->HandlePointerDown(down, existing_hits);

  EXPECT_GT(original_id, 0);
  EXPECT_EQ(existing_view.GestureArenaMemberId(), original_id);
  EXPECT_FALSE(dispatcher->CanControlGesture(original_id, 1));
  EXPECT_TRUE(dispatcher->CanControlGesture(original_id, 2));
  EXPECT_GT(new_view.GestureArenaMemberId(), 0);
  EXPECT_TRUE(
      dispatcher->CanControlGesture(new_view.GestureArenaMemberId(), 3));

  dispatcher->HandlePointerCancel(cancel, existing_hits);
  dispatcher->HandlePointerDown(down, existing_hits);
  dispatcher->HandlePointerCancel(cancel, existing_hits);
  dispatcher->HandlePointerDown(down, new_hits);
  dispatcher->HandlePointerCancel(cancel, new_hits);

  existing_view.Destroy();
  new_view.Destroy();
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, GestureUpdateReportsLocalAndPageCoordinates) {
  auto metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 2;
  page_->SetViewportMetrics(metrics);
  constexpr float scale = kPixelTypeClay == kPixelTypePhysical ? 2.f : 1.f;

  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  View view(1, page_.get());
  view.SetBound(10 * scale, 10 * scale, 50 * scale, 50 * scale);
  view.SetGestureDetectorMap(
      {{1, MakeDetector(1, lynx::tasm::GestureType::PAN,
                        {lynx::tasm::gesture::GestureCallbackType::kUpdate})}});
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onUpdate", 1, 1, ::testing::_))
      .WillOnce([](const std::string&, int, uint32_t, Value params) {
        ASSERT_TRUE(params.IsMap());
        const auto& map = params.GetMap();
        const std::initializer_list<std::pair<const char*, double>>
            expected_coordinates = {{"x", 5},        {"y", 10},
                                    {"pageX", 15},   {"pageY", 20},
                                    {"clientX", 15}, {"clientY", 20}};
        for (const auto& [key, expected] : expected_coordinates) {
          const auto value = map.find(key);
          ASSERT_NE(value, map.end()) << key;
          EXPECT_DOUBLE_EQ(GetNumber(value->second), expected) << key;
        }
      });

  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  HitTestResult hits{view.GetHitTestTargetWeakPtr()};
  auto down = testing::MakePointerEvent(PointerEvent::EventType::kDownEvent,
                                        {10 * scale, 10 * scale}, 1000000);
  auto move = testing::MakePointerEvent(PointerEvent::EventType::kMoveEvent,
                                        {15 * scale, 20 * scale}, 1010000);
  dispatcher->HandlePointerDown(down, hits);
  dispatcher->HandlePointerMove(move, hits);

  view.Destroy();
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, DestroyUnregistersGestureArenaMember) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto view = std::make_unique<View>(1, page_.get());
  view->SetGestureDetectorMap(
      {{1, MakeDetector(1, lynx::tasm::GestureType::PAN,
                        {lynx::tasm::gesture::GestureCallbackType::kEnd})}});
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  const int member_id = view->GestureArenaMemberId();
  ASSERT_TRUE(dispatcher->CanControlGesture(member_id, 1));

  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onEnd", 1, 1, ::testing::_))
      .Times(0);
  HitTestResult hits{view->GetHitTestTargetWeakPtr()};
  dispatcher->HandlePointerDown(CreateDownPointer(0, 0), hits);
  view->Destroy();

  EXPECT_FALSE(dispatcher->CanControlGesture(member_id, 1));
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, DetectorChangesAllowViewTeardownInEndCallback) {
  using lynx::tasm::GestureType;
  using lynx::tasm::gesture::GestureCallbackType;
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  for (bool replace : {false, true}) {
    SCOPED_TRACE(replace);
    auto view = std::make_unique<View>(1, page_.get());
    view->SetGestureDetectorMap(
        {{1, MakeDetector(1, GestureType::PAN, {GestureCallbackType::kEnd})}});
    const int member_id = view->GestureArenaMemberId();
    const auto self = view->GetWeakPtr();
    HitTestResult hits{view->GetHitTestTargetWeakPtr()};
    auto down = CreateDownPointer(0, 0);
    dispatcher->HandlePointerDown(down, hits);
    EXPECT_CALL(delegate,
                OnUnifiedGestureHandlerEvent("onEnd", 1, 1, ::testing::_))
        .WillOnce([&](const std::string&, int, uint32_t, Value) {
          view->Destroy();
          view.reset();
        });
    GestureMap next;
    if (replace) {
      next.emplace(2, MakeDetector(2, GestureType::PAN));
    }
    view->SetGestureDetectorMap(next);
    EXPECT_FALSE(self);
    EXPECT_FALSE(dispatcher->CanControlGesture(member_id, 1));
    EXPECT_FALSE(dispatcher->CanControlGesture(member_id, 2));
    down.type = PointerEvent::EventType::kCancel;
    dispatcher->HandlePointerCancel(down, hits);
  }
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, DownEventPrunesDestroyedGestureArenaMember) {
  auto destroyed_view = std::make_unique<View>(1, page_.get());
  destroyed_view->SetGestureDetectorMap(
      {{1, MakeDetector(1, lynx::tasm::GestureType::NATIVE)}});
  const int member_id = destroyed_view->GestureArenaMemberId();
  destroyed_view.reset();

  auto target_view = std::make_unique<View>(2, page_.get());
  HitTestResult hits{target_view->GetHitTestTargetWeakPtr()};
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  dispatcher->HandlePointerDown(CreateDownPointer(0, 0), hits);

  EXPECT_FALSE(dispatcher->CanControlGesture(member_id, 1));
  target_view->Destroy();
}

TEST_F_UI(BaseViewTest, DestroyDuringActiveGestureRemovesExpiredCandidate) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto winner_view = std::make_unique<View>(1, page_.get());
  auto destroyed_view = std::make_unique<View>(2, page_.get());
  GestureMap detectors{
      {1, MakeDetector(1, lynx::tasm::GestureType::PAN,
                       {lynx::tasm::gesture::GestureCallbackType::kStart})}};
  winner_view->SetGestureDetectorMap(detectors);
  destroyed_view->SetGestureDetectorMap(detectors);
  const int removed_id = destroyed_view->GestureArenaMemberId();
  HitTestResult hits{winner_view->GetHitTestTargetWeakPtr(),
                     destroyed_view->GetHitTestTargetWeakPtr()};
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onStart", 1, 1, ::testing::_))
      .Times(1);
  dispatcher->HandlePointerDown(CreateDownPointer(0, 0), hits);
  PointerEvent move(PointerEvent::EventType::kMoveEvent);
  move.position = {100, 0};
  dispatcher->HandlePointerMove(move, hits);

  destroyed_view->Destroy();
  destroyed_view.reset();
  move.position = {110, 0};
  dispatcher->HandlePointerMove(move, hits);

  EXPECT_TRUE(
      dispatcher->CanControlGesture(winner_view->GestureArenaMemberId(), 1));
  EXPECT_FALSE(dispatcher->CanControlGesture(removed_id, 1));
  winner_view->Destroy();
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, DestroyDuringGestureCallbackSkipsExpiredCandidate) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto winner_view = std::make_unique<View>(1, page_.get());
  auto destroyed_view = std::make_unique<View>(2, page_.get());
  GestureMap detectors{
      {1,
       MakeDetector(1, lynx::tasm::GestureType::DEFAULT,
                    {lynx::tasm::gesture::GestureCallbackType::kTouchesDown})}};
  winner_view->SetGestureDetectorMap(detectors);
  destroyed_view->SetGestureDetectorMap(detectors);
  const int removed_id = destroyed_view->GestureArenaMemberId();

  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onTouchesDown", 2, 1, ::testing::_))
      .Times(0);
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onTouchesDown", 1, 1, ::testing::_))
      .WillOnce([&](const std::string&, int, uint32_t, Value) {
        destroyed_view->Destroy();
      });
  HitTestResult hits{winner_view->GetHitTestTargetWeakPtr(),
                     destroyed_view->GetHitTestTargetWeakPtr()};
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  dispatcher->HandlePointerDown(CreateDownPointer(0, 0), hits);

  EXPECT_TRUE(
      dispatcher->CanControlGesture(winner_view->GestureArenaMemberId(), 1));
  EXPECT_FALSE(dispatcher->CanControlGesture(removed_id, 1));
  destroyed_view.reset();
  winner_view->Destroy();
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest,
          DestroyCurrentMemberDuringGestureCallbackStopsRemainingHandlers) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto winner_view = std::make_unique<View>(1, page_.get());
  GestureMap detectors{
      {1, MakeDetector(1, lynx::tasm::GestureType::DEFAULT,
                       {lynx::tasm::gesture::GestureCallbackType::kBegin})},
      {2, MakeDetector(2, lynx::tasm::GestureType::PAN,
                       {lynx::tasm::gesture::GestureCallbackType::kBegin})}};
  winner_view->SetGestureDetectorMap(detectors);
  const int member_id = winner_view->GestureArenaMemberId();
  EXPECT_CALL(delegate, OnUnifiedGestureHandlerEvent("onBegin", 1, ::testing::_,
                                                     ::testing::_))
      .Times(1)
      .WillOnce([&](const std::string&, int, uint32_t, Value) {
        winner_view->Destroy();
        winner_view.reset();
      });
  HitTestResult hits{winner_view->GetHitTestTargetWeakPtr()};
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  dispatcher->HandlePointerDown(CreateDownPointer(0, 0), hits);

  EXPECT_FALSE(dispatcher->CanControlGesture(member_id, 1));
  page_->SetEventDelegate(nullptr);
}

TEST_F_UI(BaseViewTest, DestroyDuringFlingRemovesExpiredCandidate) {
  testing::MockEventDelegate delegate;
  page_->SetEventDelegate(&delegate);
  auto winner_view = std::make_unique<View>(1, page_.get());
  auto destroyed_view = std::make_unique<View>(2, page_.get());
  GestureMap detectors{
      {1, MakeDetector(1, lynx::tasm::GestureType::FLING,
                       {lynx::tasm::gesture::GestureCallbackType::kStart})}};
  winner_view->SetGestureDetectorMap(detectors);
  destroyed_view->SetGestureDetectorMap(detectors);
  const int removed_id = destroyed_view->GestureArenaMemberId();
  EXPECT_CALL(delegate,
              OnUnifiedGestureHandlerEvent("onStart", 1, 1, ::testing::_))
      .Times(1);
  HitTestResult hits{winner_view->GetHitTestTargetWeakPtr(),
                     destroyed_view->GetHitTestTargetWeakPtr()};
  auto* dispatcher = page_->GetGestureHandlerDispatcher();
  auto down = testing::MakePointerEvent(PointerEvent::EventType::kDownEvent,
                                        {0, 0}, 1000000);
  auto move = testing::MakePointerEvent(PointerEvent::EventType::kMoveEvent,
                                        {100, 0}, 1010000);
  auto up = testing::MakePointerEvent(PointerEvent::EventType::kUpEvent,
                                      {200, 0}, 1020000);
  dispatcher->HandlePointerDown(down, hits);
  dispatcher->HandlePointerMove(move, hits);
  dispatcher->HandlePointerUp(up, hits);
  auto* animation_handler = page_->GetAnimationHandler();
  animation_handler->DoAnimationFrame(0);
  animation_handler->DoAnimationFrame(16);

  destroyed_view->Destroy();
  destroyed_view.reset();
  winner_view->SetShouldConsumeGesture(false);
  animation_handler->DoAnimationFrame(32);
  animation_handler->DoAnimationFrame(48);

  EXPECT_TRUE(
      dispatcher->CanControlGesture(winner_view->GestureArenaMemberId(), 1));
  EXPECT_FALSE(dispatcher->CanControlGesture(removed_id, 1));
  winner_view->Destroy();
  page_->SetEventDelegate(nullptr);
}

class ViewContextMemoryTest : public UITest {
 protected:
  class TestViewContext final : public ViewContext {
   public:
    using ViewContext::ViewContext;

    void CreateViewForTesting(int id) {
      auto* view = new View(id, page_view_);
      view->SetDestructListener([this](BaseView* view) {
        external_memory_report_candidate_ids_.erase(view->id());
        view_map_.erase(view->id());
      });
      view_map_[id] = view;
      ConsumeInitialAttributes(view);
    }

    size_t ExternalMemoryCandidateCountForTesting() const {
      return external_memory_report_candidate_ids_.size();
    }
  };

  void UISetUp() override {
    view_context_ = std::make_shared<TestViewContext>(page_.get(), nullptr);
  }

  void UITearDown() override {
    if (view_context_) {
      view_context_->ResetPageView();
    }
    view_context_.reset();
  }

  std::shared_ptr<TestViewContext> view_context_;
};

class ExternalMemoryEventDelegate final : public testing::MockEventDelegate {
 public:
  MOCK_METHOD(void, OnExternalMemoryReport, (int64_t, int64_t), (override));
};

class SnapshotUIOperationQueue final
    : public lynx::shell::UIOperationQueueInterface {
 public:
  void Enqueue(lynx::base::closure operation) override {
    operations_.emplace_back(std::move(operation));
  }

  void Flush() override {
    auto operations = std::move(operations_);
    operations_.clear();
    for (auto& operation : operations) {
      operation();
    }
  }

  size_t PendingOperationCount() const { return operations_.size(); }

 private:
  std::vector<lynx::base::closure> operations_;
};

TEST_F_UI(BaseViewTest, TreeManipulation) {
  int view_id = 0;
  std::unique_ptr<BaseView> root =
      std::make_unique<View>(view_id++, page_.get());
  View* childView1 = new View(view_id++, page_.get());
  root->AddChild(childView1);
  View* childView2 = new View(view_id++, page_.get());
  View* childView3 = new View(view_id++, page_.get());
  root->AddChild(childView3);
  root->AddChild(childView2, 1);
  EXPECT_EQ(root->child_count(), 3u);
  EXPECT_EQ(root->Parent(), nullptr);
  EXPECT_EQ(childView1->Parent(), root.get());
  EXPECT_EQ(childView2->Parent(), root.get());
  EXPECT_EQ(childView3->Parent(), root.get());

  root->RemoveChild(childView3);
  EXPECT_EQ(childView3->Parent(), nullptr);
  delete childView3;

  EXPECT_EQ(root->child_count(), 2u);
  root->DestroyAllChildren();
  root->Destroy();
  EXPECT_EQ(root->child_count(), 0u);
}

TEST_F_UI(ViewContextMemoryTest, ExternalMemoryTracksRemovedNodeCandidates) {
  ASSERT_TRUE(view_context_->CreateView(1, "page"));
  view_context_->CreateViewForTesting(2);
  view_context_->CreateViewForTesting(3);
  const int64_t unit_size = sizeof(BaseView);

  view_context_->AddView(2, 1, 0);
  view_context_->AddView(3, 2, 0);
  view_context_->UpdateNodeReadyPatching({}, {2}, true);
  auto snapshot = view_context_->GetExternalMemorySnapshot();
  EXPECT_EQ(snapshot.total_size, 3 * unit_size);
  EXPECT_EQ(snapshot.garbage_size, 0);

  view_context_->RemoveView(2, 1, false);
  view_context_->UpdateNodeReadyPatching({}, {2, 2, 3}, true);
  snapshot = view_context_->GetExternalMemorySnapshot();
  EXPECT_EQ(snapshot.total_size, 3 * unit_size);
  EXPECT_EQ(snapshot.garbage_size, 2 * unit_size);
  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 2u);
  EXPECT_EQ(view_context_->GetExternalMemorySnapshot().garbage_size,
            2 * unit_size);

  view_context_->AddView(2, 1, 0);
  view_context_->RemoveView(2, 1, false);
  view_context_->UpdateNodeReadyPatching({}, {2}, true);
  view_context_->AddView(2, 1, 0);
  EXPECT_EQ(view_context_->GetExternalMemorySnapshot().garbage_size, 0);

  view_context_->RemoveView(2, 1, false);
  view_context_->UpdateNodeReadyPatching({}, {2}, true);
  ASSERT_TRUE(view_context_->DestroyView(2));
  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 0u);
  snapshot = view_context_->GetExternalMemorySnapshot();
  EXPECT_EQ(snapshot.total_size, unit_size);
  EXPECT_EQ(snapshot.garbage_size, 0);
}

TEST_F_UI(ViewContextMemoryTest, ExternalMemoryPrunesMissingNodeCandidates) {
  view_context_->UpdateNodeReadyPatching({}, {404, 405}, true);
  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 2u);

  auto snapshot = view_context_->GetExternalMemorySnapshot();
  EXPECT_EQ(snapshot.total_size, 0);
  EXPECT_EQ(snapshot.garbage_size, 0);
  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 0u);
}

TEST_F_UI(ViewContextMemoryTest,
          FeatureOffDoesNotTrackExternalMemoryCandidates) {
  view_context_->UpdateNodeReadyPatching({}, {404, 405}, false);
  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 0u);
}

TEST_F_UI(ViewContextMemoryTest, OrdinaryPaintingContextCreatesPageOnFlush) {
  auto queue = std::make_shared<SnapshotUIOperationQueue>();
  lynx::tasm::PaintingContextClay context(view_context_.get());
  context.SetUIOperationQueue(queue);
  ASSERT_NE(context.GetPlatformRef(), nullptr);
  EXPECT_FALSE(context.GetPlatformRef()->IsNativePaintingCtxPlatformRef());
  EXPECT_EQ(context.CastToNativeCtx(), nullptr);
  context.CreatePaintingNode(1, "page", nullptr, false, false, 0);
  EXPECT_EQ(view_context_->GetViewById(1), nullptr);
  context.Flush();
  EXPECT_EQ(view_context_->GetViewById(1), page_.get());
}

TEST_F_UI(ViewContextMemoryTest,
          ClayNodeReadyPatchingCompletesInOneUIOperationFlush) {
  auto queue = std::make_shared<SnapshotUIOperationQueue>();
  lynx::tasm::PaintingContextClay painting_context(view_context_.get());
  painting_context.SetUIOperationQueue(queue);
  auto platform_ref = painting_context.GetPlatformRef();

  queue->Enqueue([platform_ref]() {
    platform_ref->UpdateNodeReadyPatching({}, {404, 405}, true);
  });
  queue->Flush();

  EXPECT_EQ(view_context_->ExternalMemoryCandidateCountForTesting(), 2u);
  EXPECT_EQ(queue->PendingOperationCount(), 0u);
}

TEST_F_UI(ViewContextMemoryTest,
          DestroyPreviousPaintingContextPreservesReusedPage) {
  auto previous =
      std::make_unique<lynx::tasm::PaintingContextClay>(view_context_.get());
  view_context_->ResetPageView();
  auto current =
      std::make_unique<lynx::tasm::PaintingContextClay>(view_context_.get());
  ASSERT_TRUE(view_context_->CreateView(1, "page"));
  view_context_->CreateViewForTesting(2);
  view_context_->AddView(2, 1, 0);
  auto* child = view_context_->GetViewById(2);

  previous.reset();

  EXPECT_EQ(page_->GetUIComponentDelegate(), current.get());
  EXPECT_EQ(view_context_->GetViewById(2), child);
  EXPECT_EQ(page_->child_count(), 1u);

  current.reset();

  EXPECT_EQ(page_->GetUIComponentDelegate(), nullptr);
  EXPECT_EQ(view_context_->GetViewById(2), nullptr);
  EXPECT_EQ(page_->child_count(), 0u);
}

class LayoutContextReuseTest : public UITest {
 protected:
  void UISetUp() override {
    owner_ = std::make_unique<ShadowNodeOwner>(ui_task_runner());
    context_ = std::make_unique<ViewContext>(page_.get(), owner_.get());
    owner_->SetViewContext(context_.get());
  }

  void UITearDown() override {
    context_->DestroyAllShadowNode();
    context_.reset();
    owner_.reset();
  }

  ShadowNode* AddNode() {
    auto* node = new InlineViewShadowNode(owner_.get(), "view", 2);
    owner_->AddNode(2, node);
    return node;
  }

  std::unique_ptr<ShadowNodeOwner> owner_;
  std::unique_ptr<ViewContext> context_;
};

TEST_F_UI(LayoutContextReuseTest,
          PreviousNodeRemovalPreservesCurrentShadowNodes) {
  lynx::tasm::LayoutContextClay previous(context_.get());
  lynx::tasm::LayoutContextClay current(context_.get());
  auto* node = AddNode();

  previous.DestroyLayoutNodes({2});

  ASSERT_EQ(context_->FindShadowNodeByNodeId(2), node);
  EXPECT_EQ(context_->GetLayoutDelegate(), &current);
  current.DestroyLayoutNodes({2});
  EXPECT_EQ(context_->FindShadowNodeByNodeId(2), nullptr);
}

TEST_F_UI(LayoutContextReuseTest, PreviousDestroyPreservesCurrentShadowNodes) {
  lynx::tasm::LayoutContextClay previous(context_.get());
  lynx::tasm::LayoutContextClay current(context_.get());
  auto* node = AddNode();

  previous.Destroy();

  ASSERT_EQ(context_->FindShadowNodeByNodeId(2), node);
  EXPECT_EQ(context_->GetLayoutDelegate(), &current);
  current.Destroy();
  EXPECT_EQ(context_->FindShadowNodeByNodeId(2), nullptr);
}

TEST_F_UI(LayoutContextReuseTest,
          PreviousDestructionPreservesDelegateAndNativeMeasurement) {
  class MeasuringLayoutContext final : public lynx::tasm::LayoutContextClay {
   public:
    using LayoutContextClay::LayoutContextClay;
    int measurement_count = 0;
    int layout_count = 0;

   private:
    ClayMeasureOutput OnMeasureNativeNode(int32_t, float width, int,
                                          float height, int) override {
      ++measurement_count;
      return {width, height, 7.f};
    }
    void OnTriggerLayout() override { ++layout_count; }
  };
  auto previous =
      std::make_unique<lynx::tasm::LayoutContextClay>(context_.get());
  auto current = std::make_unique<MeasuringLayoutContext>(context_.get());
  auto* node = AddNode();

  previous.reset();

  ASSERT_EQ(context_->GetLayoutDelegate(), current.get());
  ASSERT_EQ(context_->FindShadowNodeByNodeId(2), node);
  auto result = owner_->MeasureNativeNode(
      node, {30.f, MeasureMode::kDefinite, 40.f, MeasureMode::kDefinite});
  EXPECT_FLOAT_EQ(result.width, 30.f);
  EXPECT_FLOAT_EQ(result.height, 40.f);
  EXPECT_FLOAT_EQ(result.baseline, 7.f);
  EXPECT_EQ(current->measurement_count, 1);
  owner_->TriggerLayout();
  EXPECT_EQ(current->layout_count, 1);

  current->Destroy();
  current.reset();
  EXPECT_EQ(context_->GetLayoutDelegate(), nullptr);
  EXPECT_EQ(context_->FindShadowNodeByNodeId(2), nullptr);
}

TEST_F_UI(ViewContextMemoryTest, PendingReportSurvivesPageReset) {
  auto task_runner = testing::TestTaskRunner::Create();
  auto page = std::make_unique<PageView>(0, nullptr, task_runner);
  auto view_context = std::make_shared<TestViewContext>(page.get(), nullptr);
  ExternalMemoryEventDelegate delegate;
  page->SetEventDelegate(&delegate);

  EXPECT_CALL(delegate, OnExternalMemoryReport(0, 0)).Times(1);
  view_context->RequestExternalMemoryReport(1000);
  view_context->ResetPageView();
  task_runner->AdvanceBy(fml::TimeDelta::FromMilliseconds(999));
  task_runner->AdvanceBy(fml::TimeDelta::FromMilliseconds(1));

  view_context.reset();
  page.reset();
}

TEST_F_UI(ViewContextMemoryTest, PendingReportSkipsDestroyedPage) {
  auto task_runner = testing::TestTaskRunner::Create();
  auto page = std::make_unique<PageView>(0, nullptr, task_runner);
  auto view_context = std::make_shared<TestViewContext>(page.get(), nullptr);
  ExternalMemoryEventDelegate delegate;
  page->SetEventDelegate(&delegate);

  EXPECT_CALL(delegate, OnExternalMemoryReport(::testing::_, ::testing::_))
      .Times(0);
  view_context->RequestExternalMemoryReport(1000);
  page.reset();
  task_runner->AdvanceBy(fml::TimeDelta::FromMilliseconds(1000));

  view_context.reset();
}

TEST_F_UI(BaseViewTest, HitTest) {
  //     0     100     200 250    450 600   800
  //     |---------------|
  //     |     View1     |
  // 200 |       |-------------------|------|
  // 300 |-------|    View3          |      |
  // 350         |         |--------||      |
  //             |         |  View4 ||      |
  //             |         |--------||      |
  //             |                   |      |
  // 700         |-------------------|      |
  //             |                          |
  //             |           View2          |
  //             |                          |
  // 1000        |--------------------------|
  //

  std::unique_ptr<BaseView> root = std::make_unique<View>(0, page_.get());
  // View type doesn't matter. All views in the region will be added in.
  BaseView* View1 = new View(1, page_.get());
  BaseView* View2 = new View(2, page_.get());
  BaseView* View3 = new View(3, page_.get());
  BaseView* View4 = new View(4, page_.get());
  root->AddChild(View1);
  root->AddChild(View2);
  View2->AddChild(View3);
  View3->AddChild(View4);
  EXPECT_EQ(root->child_count(), 2u);

  root->SetX(0.f);
  root->SetY(0.f);
  root->SetWidth(1000.f);
  root->SetHeight(1000.f);

  View1->SetX(0.f);
  View1->SetY(0.f);
  View1->SetWidth(200.f);
  View1->SetHeight(300.f);

  View2->SetX(100.f);
  View2->SetY(200.f);
  View2->SetWidth(800.f);
  View2->SetHeight(800.f);

  View3->SetX(0.f);
  View3->SetY(0.f);
  View3->SetWidth(500.f);
  View3->SetHeight(500.f);

  View4->SetX(150.f);
  View4->SetY(100.f);
  View4->SetWidth(200.f);
  View4->SetHeight(200.f);

  View3->OnLayoutUpdated();
  View4->OnLayoutUpdated();

  {
    HitTestResult hit_test_result;
    root->HitTest(CreateDownPointer(300, 100), hit_test_result);
    // root
    EXPECT_EQ(static_cast<int>(hit_test_result.size()), 1);
  }

  {
    HitTestResult hit_test_result;
    root->HitTest(CreateDownPointer(150, 350), hit_test_result);
    // root / view2 / view3
    EXPECT_EQ(static_cast<int>(hit_test_result.size()), 3);
  }

  {
    HitTestResult hit_test_result;
    root->HitTest(CreateDownPointer(650, 750), hit_test_result);
    EXPECT_EQ(static_cast<int>(hit_test_result.size()), 2);
    int list[] = {2, 0};
    int index = 0;
    for (auto it = hit_test_result.begin(); it != hit_test_result.end(); ++it) {
      EXPECT_EQ(static_cast<BaseView*>(it->get())->id(), list[index]);
      index++;
    }
  }

  root->DestroyAllChildren();
  root->Destroy();
}

TEST_F_UI(BaseViewTest, EventThroughUsesNearestExplicitAncestorValue) {
  struct TestCase {
    bool page_event_through;
    std::optional<bool> parent_event_through;
    std::optional<bool> child_event_through;
    bool expected_page;
    bool expected_parent;
    bool expected_child;
  };
  const TestCase test_cases[] = {
      {false, std::nullopt, std::nullopt, false, false, false},
      {true, std::nullopt, std::nullopt, true, true, true},
      {true, false, std::nullopt, true, false, false},
      {false, true, std::nullopt, false, true, true},
      {true, false, true, true, false, true},
  };

  for (const auto& test_case : test_cases) {
    page_->SetEventThrough(test_case.page_event_through);
    auto current_parent = std::make_unique<View>(1, page_.get());
    auto current_child = std::make_unique<View>(2, page_.get());
    page_->AddChild(current_parent.get());
    current_parent->AddChild(current_child.get());
    current_parent->SetBound(0, 0, 100, 100);
    current_child->SetBound(0, 0, 100, 100);
    if (test_case.parent_event_through.has_value()) {
      current_parent->SetEventThrough(*test_case.parent_event_through);
    }
    if (test_case.child_event_through.has_value()) {
      current_child->SetEventThrough(*test_case.child_event_through);
    }

    HitTestResult result;
    ASSERT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
    ASSERT_EQ(result.size(), 3u);

    auto it = result.begin();
    EXPECT_EQ(it->get(), current_child.get());
    EXPECT_EQ((*it)->ShouldPassEventToNative(), test_case.expected_child);
    ++it;
    EXPECT_EQ(it->get(), current_parent.get());
    EXPECT_EQ((*it)->ShouldPassEventToNative(), test_case.expected_parent);
    ++it;
    EXPECT_EQ(it->get(), page_.get());
    EXPECT_EQ((*it)->ShouldPassEventToNative(), test_case.expected_page);

    current_parent->RemoveChild(current_child.get());
    page_->RemoveChild(current_parent.get());
  }
}

TEST_F_UI(BaseViewTest, EventThroughControlsNativeEventTargetByInheritance) {
  auto parent = std::make_unique<View>(1, page_.get());
  auto child = std::make_unique<View>(2, page_.get());
  page_->AddChild(parent.get());
  parent->AddChild(child.get());
  parent->SetBound(0, 0, 100, 100);
  child->SetBound(0, 0, 100, 100);

  FloatPoint relative_position;
  page_->SetEventThrough(true);
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      nullptr);

  parent->SetEventThrough(false);
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      child.get());

  child->SetEventThrough(true);
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(50, 50), &relative_position),
      parent.get());

  parent->RemoveChild(child.get());
  page_->RemoveChild(parent.get());
}

TEST_F_UI(BaseViewTest, EventThroughActiveRegionsApplyToBothHitTestPaths) {
  auto view = std::make_unique<View>(1, page_.get());
  page_->AddChild(view.get());
  view->SetBound(20, 30, 200, 100);
  view->SetEventThrough(true);
  view->SetAttribute(
      "event-through-active-regions",
      CreateEventThroughActiveRegions({"25%", "10px", "50%", "40px"}));

  struct TestCase {
    FloatPoint position;
    bool expected_event_through;
  };
  const TestCase test_cases[] = {
      {{70, 40}, true},
      {{169, 79}, true},
      {{170, 40}, false},
      {{70, 80}, false},
  };

  for (const auto& test_case : test_cases) {
    HitTestResult result;
    ASSERT_TRUE(page_->HitTest(
        CreateDownPointer(test_case.position.x(), test_case.position.y()),
        result));
    ASSERT_EQ(result.size(), 2u);
    EXPECT_EQ(result.front()->ShouldPassEventToNative(),
              test_case.expected_event_through);

    FloatPoint relative_position;
    BaseView* target =
        page_->GetTopViewToAcceptEvent(test_case.position, &relative_position);
    BaseView* expected_target = test_case.expected_event_through
                                    ? static_cast<BaseView*>(page_.get())
                                    : static_cast<BaseView*>(view.get());
    EXPECT_EQ(target, expected_target);
  }

  page_->RemoveChild(view.get());
}

TEST_F_UI(BaseViewTest,
          EventThroughActiveRegionsUseEachAncestorLocalCoordinateSpace) {
  auto parent = std::make_unique<View>(1, page_.get());
  auto child = std::make_unique<View>(2, page_.get());
  page_->AddChild(parent.get());
  parent->AddChild(child.get());
  parent->SetBound(100, 100, 200, 200);
  child->SetBound(25, 25, 100, 100);
  parent->SetEventThrough(true);
  parent->SetAttribute(
      "event-through-active-regions",
      CreateEventThroughActiveRegions({"0px", "0px", "50%", "100%"}));
  child->SetAttribute(
      "event-through-active-regions",
      CreateEventThroughActiveRegions({"50%", "0px", "50%", "100%"}));

  HitTestResult overlapping_result;
  ASSERT_TRUE(page_->HitTest(CreateDownPointer(180, 150), overlapping_result));
  ASSERT_EQ(overlapping_result.size(), 3u);
  EXPECT_TRUE(overlapping_result.front()->ShouldPassEventToNative());

  HitTestResult child_outside_result;
  ASSERT_TRUE(
      page_->HitTest(CreateDownPointer(140, 150), child_outside_result));
  ASSERT_EQ(child_outside_result.size(), 3u);
  EXPECT_FALSE(child_outside_result.front()->ShouldPassEventToNative());

  HitTestResult parent_outside_result;
  ASSERT_TRUE(
      page_->HitTest(CreateDownPointer(200, 150), parent_outside_result));
  ASSERT_EQ(parent_outside_result.size(), 3u);
  EXPECT_FALSE(parent_outside_result.front()->ShouldPassEventToNative());

  parent->RemoveChild(child.get());
  page_->RemoveChild(parent.get());
}

TEST_F_UI(BaseViewTest, InvalidEventThroughActiveRegionsClearPreviousValue) {
  auto view = std::make_unique<View>(1, page_.get());
  page_->AddChild(view.get());
  view->SetBound(0, 0, 100, 100);
  view->SetEventThrough(true);
  view->SetAttribute(
      "event-through-active-regions",
      CreateEventThroughActiveRegions({"0px", "0px", "50%", "100%"}));

  HitTestResult outside_result;
  ASSERT_TRUE(page_->HitTest(CreateDownPointer(75, 50), outside_result));
  EXPECT_FALSE(outside_result.front()->ShouldPassEventToNative());

  view->SetAttribute("event-through-active-regions", Value{});
  HitTestResult cleared_result;
  ASSERT_TRUE(page_->HitTest(CreateDownPointer(75, 50), cleared_result));
  EXPECT_TRUE(cleared_result.front()->ShouldPassEventToNative());

  page_->RemoveChild(view.get());
}

TEST_F_UI(BaseViewTest, EventThroughRegionsControlPointerConsumptionAndTap) {
  auto underlay = std::make_unique<View>(1, page_.get());
  auto overlay = std::make_unique<View>(2, page_.get());
  auto label = std::make_unique<TextView>(3, page_.get());
  page_->AddChild(underlay.get());
  page_->AddChild(overlay.get());
  overlay->AddChild(label.get());
  underlay->SetBound(20, 30, 200, 100);
  overlay->SetBound(20, 30, 200, 100);
  label->SetBound(0, 0, 200, 100);
  underlay->AddEventCallback("tap");
  overlay->AddEventCallback("tap");
  overlay->SetEventThrough(true);
  overlay->SetAttribute(
      "event-through-active-regions",
      CreateEventThroughActiveRegions({"0px", "0px", "50%", "100%"}));
  find_view_by_id_callback_ = [&](int id) -> BaseView* {
    return id == overlay->id() ? overlay.get() : nullptr;
  };
  std::vector<std::pair<std::string, int>> events;
  touch_event_callback_ = [&events](const std::string& name, int id) {
    events.emplace_back(name, id);
  };

  // Native ownership is decided on down; no Lynx callbacks should follow.
  EXPECT_FALSE(page_->DispatchPointerEvent(
      {CreatePointer(1, PointerEvent::EventType::kDownEvent, {70, 80})}));
  page_->DispatchPointerEvent(
      {CreatePointer(1, PointerEvent::EventType::kUpEvent, {70, 80})});
  EXPECT_TRUE(events.empty());

  EXPECT_TRUE(page_->DispatchPointerEvent(
      {CreatePointer(2, PointerEvent::EventType::kDownEvent, {170, 80})}));
  EXPECT_TRUE(page_->DispatchPointerEvent(
      {CreatePointer(2, PointerEvent::EventType::kUpEvent, {170, 80})}));
  const std::vector<std::pair<std::string, int>> expected = {
      {"touchstart", 2}, {"touchend", 2}, {"tap", 2}};
  EXPECT_EQ(events, expected);

  overlay->RemoveChild(label.get());
  page_->RemoveChild(overlay.get());
  page_->RemoveChild(underlay.get());
}

TEST_F_UI(BaseViewTest, TextViewHitSlopExpandsTopEventTarget) {
  auto text = std::make_unique<TextView>(1, page_.get());
  page_->AddChild(text.get());
  text->SetBound(0, 0, 100, 100);
  text->SetAttribute("hit-slop", Value("30px"));

  FloatPoint relative_position;
  EXPECT_EQ(
      page_->GetTopViewToAcceptEvent(FloatPoint(115, 50), &relative_position),
      text.get());
  EXPECT_FLOAT_EQ(relative_position.x(), 115);
  EXPECT_FLOAT_EQ(relative_position.y(), 50);
  EXPECT_NE(
      page_->GetTopViewToAcceptEvent(FloatPoint(131, 50), &relative_position),
      text.get());

  page_->RemoveChild(text.get());
}

TEST_F_UI(BaseViewTest, PointerEventsSelectEligibleHitTarget) {
  auto* fallback = new View(1, page_.get());
  auto* top = new View(2, page_.get());
  page_->AddChild(fallback);
  page_->AddChild(top);

  fallback->SetBound(0, 0, 200, 200);
  top->SetBound(0, 0, 200, 200);
  fallback->OnLayoutUpdated();
  top->OnLayoutUpdated();

  auto expect_target = [&](int expected_id) {
    for (auto device : {PointerEvent::kTouch, PointerEvent::kMouse}) {
      SCOPED_TRACE(device);
      auto event = CreateDownPointer(50, 50);
      event.device = device;
      HitTestResult result;
      EXPECT_TRUE(page_->HitTest(event, result));
      ASSERT_FALSE(result.empty());
      EXPECT_EQ(static_cast<BaseView*>(result.front().get())->id(),
                expected_id);
    }

    FloatPoint relative_position;
    auto* target = page_->GetTopViewToAcceptEvent({50, 50}, &relative_position);
    ASSERT_NE(target, nullptr);
    EXPECT_EQ(target->id(), expected_id);
  };

  expect_target(2);

  top->SetAttribute("pointer-events", clay::Value(kPointerEventsNone));
  expect_target(1);

  auto* child = new View(3, page_.get());
  top->AddChild(child);
  child->SetBound(0, 0, 200, 200);
  child->OnLayoutUpdated();
  expect_target(1);

  child->SetAttribute("pointer-events", clay::Value(kPointerEventsAuto));
  expect_target(3);

  child->SetAttribute("pointer-events", clay::Value::Null());
  expect_target(1);
}

TEST_F_UI(BaseViewTest, PointerEventsAutoPreservesDisabledInteraction) {
  auto* fallback = new View(1, page_.get());
  auto* parent = new View(2, page_.get());
  auto* child = new View(3, page_.get());
  page_->AddChild(fallback);
  page_->AddChild(parent);
  parent->AddChild(child);
  for (auto* view : {fallback, parent, child}) {
    view->SetBound(0, 0, 200, 200);
    view->OnLayoutUpdated();
  }
  parent->SetAttribute("pointer-events", Value(kPointerEventsNone));
  child->SetAttribute("pointer-events", Value(kPointerEventsAuto));

  for (bool enabled : {true, false, true}) {
    SCOPED_TRACE(enabled);
    parent->SetAttribute("user-interaction-enabled", Value(enabled));
    BaseView* expected = enabled ? child : fallback;
    for (auto device : {PointerEvent::kTouch, PointerEvent::kMouse}) {
      SCOPED_TRACE(device);
      auto event = CreateDownPointer(50, 50);
      event.device = device;
      HitTestResult result;
      EXPECT_TRUE(page_->HitTest(event, result));
      ASSERT_FALSE(result.empty());
      EXPECT_EQ(result.front().get(), expected);
    }
    FloatPoint relative_position;
    EXPECT_EQ(page_->GetTopViewToAcceptEvent({50, 50}, &relative_position),
              expected);
  }
}

TEST_F_UI(BaseViewTest, PointerEventsInheritanceStopsAtOverlay) {
  auto* overlay = new OverlayView(1, page_.get());
  auto* child = new View(2, page_.get());
  overlay->AddChild(child);
  page_->AddChild(overlay);

  overlay->SetBound(0, 0, 200, 200);
  child->SetBound(0, 0, 200, 200);
  overlay->OnLayoutUpdated();
  child->OnLayoutUpdated();
  page_->SetAttribute("pointer-events", clay::Value(kPointerEventsNone));

  HitTestResult result;
  EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
  ASSERT_FALSE(result.empty());
  EXPECT_EQ(result.front().get(), child);

  FloatPoint relative_position;
  EXPECT_EQ(page_->GetTopViewToAcceptEvent({50, 50}, &relative_position),
            child);

  overlay->SetAttribute("pointer-events", clay::Value(kPointerEventsNone));
  result.clear();
  EXPECT_FALSE(page_->HitTest(CreateDownPointer(50, 50), result));
  EXPECT_TRUE(result.empty());
  EXPECT_EQ(page_->GetTopViewToAcceptEvent({50, 50}, &relative_position),
            nullptr);
}

TEST_F_UI(BaseViewTest, TextPointerEventsAffectHitTargets) {
  auto* fallback = new View(1, page_.get());
  auto* text = new TextView(2, page_.get());
  page_->AddChild(fallback);
  page_->AddChild(text);

  fallback->SetBound(0, 0, 300, 300);
  text->SetBound(0, 0, 200, 200);
  text->SetAttribute("hit-slop", Value("20px"));
  fallback->OnLayoutUpdated();
  text->OnLayoutUpdated();

  auto expect_target = [&](BaseView* expected) {
    for (auto position : {FloatPoint(50, 50), FloatPoint(210, 50)}) {
      HitTestResult result;
      EXPECT_TRUE(page_->HitTest(CreateDownPointer(position.x(), position.y()),
                                 result));
      ASSERT_FALSE(result.empty());
      EXPECT_EQ(result.front().get(), expected);
      FloatPoint relative_position;
      EXPECT_EQ(page_->GetTopViewToAcceptEvent(position, &relative_position),
                expected);
    }
  };

  expect_target(text);
  text->SetAttribute("pointer-events", clay::Value(kPointerEventsNone));
  expect_target(fallback);
  text->SetAttribute("pointer-events", clay::Value::Null());
  expect_target(text);
}

TEST_F_UI(BaseViewTest, PointerEventsPreserveTouchLifecycle) {
  auto* fallback = new View(1, page_.get());
  auto* parent = new View(2, page_.get());
  auto* child = new View(3, page_.get());
  page_->AddChild(fallback);
  page_->AddChild(parent);
  parent->AddChild(child);
  for (auto* view : {fallback, parent, child}) {
    view->SetBound(0, 0, 200, 200);
    view->OnLayoutUpdated();
  }
  find_view_by_id_callback_ = [fallback, parent, child](int id) -> BaseView* {
    for (auto* view : {fallback, parent, child}) {
      if (view->id() == id) {
        return view;
      }
    }
    return nullptr;
  };
  std::vector<std::string> records;
  touch_event_callback_ = [&records](const std::string& name, int id) {
    records.push_back(name + ":" + std::to_string(id));
  };
  auto expect_tap = [&](int id) {
    records.clear();
    DispatchTapEvent({50, 50});
    auto suffix = ":" + std::to_string(id);
    EXPECT_EQ(records,
              (std::vector<std::string>{"touchstart" + suffix,
                                        "touchend" + suffix, "tap" + suffix}));
  };
  expect_tap(3);
  parent->SetAttribute("pointer-events", Value(kPointerEventsNone));
  expect_tap(1);
  child->SetAttribute("pointer-events", Value(kPointerEventsAuto));
  expect_tap(3);

  for (auto ending :
       {PointerEvent::EventType::kUpEvent, PointerEvent::EventType::kCancel}) {
    SCOPED_TRACE(static_cast<int>(ending));
    records.clear();
    auto event =
        CreatePointer(7, PointerEvent::EventType::kDownEvent, {50, 50});
    page_->DispatchPointerEvent({event});
    child->SetAttribute("pointer-events", Value(kPointerEventsNone));
    event.type = PointerEvent::EventType::kMoveEvent;
    event.position = {250, 50};
    event.delta = FloatSize(200, 0);
    page_->DispatchPointerEvent({event});
    event.type = ending;
    page_->DispatchPointerEvent({event});
    const auto terminal = ending == PointerEvent::EventType::kUpEvent
                              ? "touchend:3"
                              : "touchcancel:3";
    EXPECT_EQ(records, (std::vector<std::string>{"touchstart:3", "touchmove:3",
                                                 terminal}));
    expect_tap(1);
    child->SetAttribute("pointer-events", Value(kPointerEventsAuto));
  }

  records.clear();
  auto first = CreatePointer(7, PointerEvent::EventType::kDownEvent, {50, 50});
  page_->DispatchPointerEvent({first});
  child->SetAttribute("pointer-events", Value(kPointerEventsNone));
  auto second = CreatePointer(8, PointerEvent::EventType::kDownEvent, {50, 50});
  page_->DispatchPointerEvent({second});
  first.type = second.type = PointerEvent::EventType::kCancel;
  page_->DispatchPointerEvent({first, second});
  EXPECT_EQ(records,
            (std::vector<std::string>{"touchstart:3", "touchstart:1",
                                      "touchcancel:3", "touchcancel:1"}));
}

TEST_F_UI(BaseViewTest, PointerEventsControlNativeViewTouchTarget) {
  auto* fallback = new View(1, page_.get());
  auto* native = new NativeView(2, "test-platform", page_.get());
  page_->AddChild(fallback);
  page_->AddChild(native);
  fallback->SetBound(0, 0, 200, 200);
  native->SetBound(0, 0, 200, 200);
  fallback->OnLayoutUpdated();
  native->OnLayoutUpdated();

  auto expect_target = [&](BaseView* target, int native_id) {
    HitTestResult result;
    EXPECT_TRUE(page_->HitTest(CreateDownPointer(50, 50), result));
    ASSERT_FALSE(result.empty());
    EXPECT_EQ(result.front().get(), target);
    bool has_hit_target = false;
    EXPECT_EQ(page_->GetHitTestingTargetNativeViewId({50, 50}, native->id(),
                                                     &has_hit_target),
              native_id);
    EXPECT_TRUE(has_hit_target);
  };
  expect_target(native, 2);
  native->SetAttribute("pointer-events", Value(kPointerEventsNone));
  expect_target(fallback, -1);
  native->SetAttribute("pointer-events", Value::Null());
  expect_target(native, 2);

  page_->SetAttribute("pointer-events", Value(kPointerEventsNone));
  bool has_hit_target = true;
  EXPECT_EQ(page_->GetHitTestingTargetNativeViewId({50, 50}, native->id(),
                                                   &has_hit_target),
            -1);
  EXPECT_FALSE(has_hit_target);
  EXPECT_FALSE(native->AcceptsPointerEvents());
  native->SetAttribute("pointer-events", Value(kPointerEventsAuto));
  expect_target(native, 2);
}

TEST_F_UI(BaseViewTest, PointerEventsControlTouchScroll) {
  auto* scroll = new ScrollView(1, ScrollDirection::kVertical, page_.get());
  auto* content = new View(2, page_.get());
  auto* cover = new View(3, page_.get());
  page_->AddChild(scroll);
  scroll->AddChild(content, 0);
  page_->AddChild(cover);
  scroll->SetBound(0, 0, 200, 200);
  content->SetBound(0, 0, 200, 600);
  cover->SetBound(0, 0, 200, 200);
  scroll->OnLayoutUpdated();
  cover->OnLayoutUpdated();

  DispatchDragEvent({50, 150}, {50, 50}, false);
  EXPECT_FLOAT_EQ(scroll->GetScrollOffset().y(), 0);
  cover->SetAttribute("pointer-events", Value(kPointerEventsNone));
  scroll->SetAttribute("pointer-events", Value(kPointerEventsNone));
  DispatchDragEvent({50, 150}, {50, 50}, false);
  EXPECT_FLOAT_EQ(scroll->GetScrollOffset().y(), 0);
  content->SetAttribute("pointer-events", Value(kPointerEventsAuto));
  DispatchDragEvent({50, 150}, {50, 50}, false);
  EXPECT_GT(scroll->GetScrollOffset().y(), 0);
}

TEST_F_UI(BaseViewTest, PointerEventsUsageLatchIsMonotonic) {
  auto* child = new View(1, page_.get());
  page_->AddChild(child);

  EXPECT_FALSE(page_->HasExplicitPointerEvents());
  EXPECT_TRUE(child->AcceptsPointerEvents());

  child->SetAttribute("pointer-events", Value(kPointerEventsNone));
  EXPECT_TRUE(page_->HasExplicitPointerEvents());
  EXPECT_FALSE(child->AcceptsPointerEvents());

  child->SetAttribute("pointer-events", Value::Null());
  EXPECT_TRUE(page_->HasExplicitPointerEvents());
  EXPECT_TRUE(child->AcceptsPointerEvents());

  page_->ResetPageView(/*recycle=*/true);
  EXPECT_TRUE(page_->HasExplicitPointerEvents());
}

#if defined(OS_WIN) || defined(OS_MAC) || defined(OS_LINUX)
TEST_F_UI(BaseViewTest, PointerEventsChangeRefreshesPointerBoundaries) {
  auto* fallback = new View(1, page_.get());
  auto* top = new View(2, page_.get());
  page_->AddChild(fallback);
  page_->AddChild(top);

  fallback->SetBound(0, 0, 200, 200);
  top->SetBound(0, 0, 200, 200);
  fallback->OnLayoutUpdated();
  top->OnLayoutUpdated();

  std::vector<std::string> records;
  pointer_event_callback_ = [&records](const std::string& event_name,
                                       int view_id, int, ClayPointerDeviceKind,
                                       bool, int, int, float, float, float,
                                       int64_t, int related_target) {
    records.push_back(event_name + ":" + std::to_string(view_id) + ":" +
                      std::to_string(related_target));
  };

  PointerEvent event(PointerEvent::EventType::kHoverEvent);
  event.device = PointerEvent::DeviceType::kMouse;
  event.pointer_id = 10;
  event.device_id = 10;
  event.position = {50, 50};
  auto* manager = page_->mouse_region_manager();
  manager->HandlePointerEventBefore(page_.get(), event);
  EXPECT_EQ(records,
            (std::vector<std::string>{"pointerover:2:-1", "pointerenter:0:-1",
                                      "pointerenter:2:-1"}));

  records.clear();
  top->SetAttribute("pointer-events", clay::Value(kPointerEventsNone));
  DoAnimation(32);
  EXPECT_EQ(records,
            (std::vector<std::string>{"pointerout:2:1", "pointerleave:2:1",
                                      "pointerover:1:2", "pointerenter:1:2"}));
}
#endif

class BaseViewWithChildrenTest : public UITest {
 protected:
  void UISetUp() override {
    for (int i = 0; i <= 6; i++) {
      nodeList.push_back(std::make_unique<View>(i, page_.get()));
    }

    nodeList[0]->AddChild(nodeList[1].get());
    nodeList[0]->AddChild(nodeList[2].get());
    nodeList[1]->AddChild(nodeList[3].get());
    nodeList[1]->AddChild(nodeList[4].get());
    nodeList[1]->AddChild(nodeList[5].get());
    nodeList[2]->AddChild(nodeList[6].get());
  }

  void UITearDown() override { nodeList.clear(); }

  bool ChildrenPaintingOrderIsDirtyForTesting(BaseView* view) {
    return !view->children_.empty() && view->sorted_children_.empty();
  }

  const std::vector<BaseView*>& GetSortedChildrenForTesting(BaseView* view) {
    view->RebuildSortedChildrenIfNeeded();
    return view->sorted_children_;
  }

  std::vector<std::unique_ptr<BaseView>> nodeList;
};

TEST_F_UI(BaseViewWithChildrenTest, VisitChildrenSnapshotsSiblingsPerParent) {
  auto* root = nodeList[0].get();
  std::vector<int> visited;
  root->VisitChildren([&](BaseView* node) {
    visited.push_back(node->id());
    if (node == nodeList[1].get()) {
      // The root's siblings have already been captured. Keep 2 alive while
      // detached; its subtree must still be visited on this pass.
      root->RemoveChild(nodeList[2].get());
      // Children of 1 have not yet been captured.
      node->RemoveChild(nodeList[4].get());
      node->AddChild(nodeList[4].get());
    }
  });
  EXPECT_EQ(visited, (std::vector<int>{1, 3, 5, 4, 2, 6}));
  visited.clear();
  root->VisitChildren([&](BaseView* node) { visited.push_back(node->id()); });
  EXPECT_EQ(visited, (std::vector<int>{1, 3, 5, 4}));
}

TEST_F_UI(BaseViewWithChildrenTest, PaintOrder) {
  const auto translate_z = [](float value) {
    lynx::gfx::TransformOperations result;
    result.AppendTranslate({}, {}, {value, lynx::gfx::LengthUnit::kNumber});
    return result;
  };
  // Initial state.
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted1 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), false);
  EXPECT_EQ(sorted1[0], nodeList[3].get());
  EXPECT_EQ(sorted1[1], nodeList[4].get());
  EXPECT_EQ(sorted1[2], nodeList[5].get());

  // Set z-index = 5 for node 3.
  nodeList[3]->SetPaintingOrder(5);
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted2 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted2[0], nodeList[4].get());
  EXPECT_EQ(sorted2[1], nodeList[5].get());
  EXPECT_EQ(sorted2[2], nodeList[3].get());

  // Set z-index = 5 for node 3 again.
  nodeList[3]->SetPaintingOrder(5);
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), false);

  // Set translate-z = 1 for node 4.
  auto transform3 = translate_z(1.0f);
  nodeList[4]->SetProperty(ClayAnimationPropertyType::kTransform, transform3,
                           false);
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted3 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted3[0], nodeList[5].get());
  EXPECT_EQ(sorted3[1], nodeList[3].get());
  EXPECT_EQ(sorted3[2], nodeList[4].get());

  // Insert new child to node 1.
  BaseView* obj = new View(7, page_.get());
  nodeList[1]->AddChild(obj);
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted4 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted4[0], nodeList[5].get());
  EXPECT_EQ(sorted4[1], obj);
  EXPECT_EQ(sorted4[2], nodeList[3].get());
  EXPECT_EQ(sorted4[3], nodeList[4].get());

  // Set z-index = 10 for obj.
  obj->SetPaintingOrder(10);
  const auto& sorted5 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted5[0], nodeList[5].get());
  EXPECT_EQ(sorted5[1], nodeList[3].get());
  EXPECT_EQ(sorted5[2], obj);
  EXPECT_EQ(sorted5[3], nodeList[4].get());

  // Set translate-z = 1 for obj.
  auto transform6 = translate_z(1.0f);
  obj->SetProperty(ClayAnimationPropertyType::kTransform, transform6, false);
  const auto& sorted6 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted6[0], nodeList[5].get());
  EXPECT_EQ(sorted6[1], nodeList[3].get());
  EXPECT_EQ(sorted6[2], nodeList[4].get());
  EXPECT_EQ(sorted6[3], obj);

  // Set translate-z = 0 for obj and node 4.
  auto transform7 = translate_z(0.0f);
  nodeList[4]->SetProperty(ClayAnimationPropertyType::kTransform, transform7,
                           false);
  obj->SetProperty(ClayAnimationPropertyType::kTransform, transform7, false);
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted7 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted7[0], nodeList[4].get());
  EXPECT_EQ(sorted7[1], nodeList[5].get());
  EXPECT_EQ(sorted7[2], nodeList[3].get());
  EXPECT_EQ(sorted7[3], obj);

  // Remove node 3.
  nodeList[1]->RemoveChild(nodeList[3].get());
  EXPECT_EQ(ChildrenPaintingOrderIsDirtyForTesting(nodeList[1].get()), true);
  const auto& sorted8 = GetSortedChildrenForTesting(nodeList[1].get());
  EXPECT_EQ(sorted8[0], nodeList[4].get());
  EXPECT_EQ(sorted8[1], nodeList[5].get());
  EXPECT_EQ(sorted8[2], obj);

  // Update root node‘s painting order shouldn't trigger a crash.
  auto transform8 = translate_z(1.0f);
  auto* root = nodeList[0].get();
  root->SetProperty(ClayAnimationPropertyType::kTransform, transform8, false);
  root->SetPaintingOrder(1);
}

TEST_F_UI(BaseViewTest, OnBoundChange) {
  class MockBaseView : public BaseView {
   public:
    using BaseView::BaseView;
    MOCK_METHOD(void, OnBoundsChanged,
                (const FloatRect& old_bounds, const FloatRect& new_bounds),
                (override));
  };

  MockBaseView mock_view(std::make_unique<RenderContainer>(), page_.get());

  EXPECT_CALL(mock_view, OnBoundsChanged(::testing::_, ::testing::_)).Times(1);
  mock_view.SetBound(0, 0, 100, 100);
  ::testing::Mock::VerifyAndClearExpectations(this);

  EXPECT_CALL(mock_view, OnBoundsChanged(FloatRect(0, 0, 100, 100),
                                         FloatRect(0, 0, 200, 300)))
      .Times(1);
  mock_view.SetBound(0, 0, 200, 300);
  ::testing::Mock::VerifyAndClearExpectations(this);

  EXPECT_CALL(mock_view, OnBoundsChanged(::testing::_, ::testing::_)).Times(1);
  mock_view.SetX(10);
  ::testing::Mock::VerifyAndClearExpectations(this);

  EXPECT_CALL(mock_view, OnBoundsChanged(::testing::_, ::testing::_)).Times(1);
  mock_view.SetY(10);
  ::testing::Mock::VerifyAndClearExpectations(this);

  EXPECT_CALL(mock_view, OnBoundsChanged(::testing::_, ::testing::_)).Times(0);
  mock_view.SetBound(10, 10, 200, 300);
}

TEST_F_UI(BaseViewTest, BoundingClientRectReturnsPublicSchema) {
  auto parent = std::make_unique<View>(1, page_.get());
  auto child = std::make_unique<View>(2, page_.get());
  parent->SetIdSelector("parent");
  child->SetIdSelector("child");
  parent->SetBound(10, 20, 200, 300);
  child->SetBound(30, 40, 50, 60);
  page_->AddChild(parent.get());
  parent->AddChild(child.get());

  bool callback_invoked = false;
  InvokeUIMethod(
      child.get(), "boundingClientRect", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        const auto& result = data.GetMap();
        for (const char* key : {"id", "dataset", "left", "right", "top",
                                "bottom", "width", "height"}) {
          EXPECT_NE(result.find(key), result.end()) << key;
        }
        EXPECT_EQ(result.at("id").GetString(), "child");
        EXPECT_TRUE(result.at("dataset").IsMap());
        EXPECT_DOUBLE_EQ(GetNumber(result.at("left")), 40);
        EXPECT_DOUBLE_EQ(GetNumber(result.at("top")), 60);
        EXPECT_DOUBLE_EQ(GetNumber(result.at("right")), 90);
        EXPECT_DOUBLE_EQ(GetNumber(result.at("bottom")), 120);
        EXPECT_DOUBLE_EQ(GetNumber(result.at("width")), 50);
        EXPECT_DOUBLE_EQ(GetNumber(result.at("height")), 60);
      });

  EXPECT_TRUE(callback_invoked);
  parent->RemoveChild(child.get());
  page_->RemoveChild(parent.get());
}

namespace {

class RecordingPaintingListener : public OnPaintingListener {
 public:
  RecordingPaintingListener(std::vector<int>* calls, int identifier)
      : calls_(calls), identifier_(identifier) {}
  void OnPainting() override { calls_->push_back(identifier_); }

 private:
  std::vector<int>* calls_;
  int identifier_;
};

}  // namespace

TEST(ViewTreeObserverTest, DeduplicatesAndPreservesRegistrationOrder) {
  ViewTreeObserver observer;
  std::vector<int> calls;
  RecordingPaintingListener first(&calls, 1);
  RecordingPaintingListener second(&calls, 2);
  observer.AddOnPaintingListener(nullptr);
  observer.AddOnPaintingListener(&first);
  observer.AddOnPaintingListener(&first);
  observer.AddOnPaintingListener(&second);
  observer.DispatchOnPainting();
  EXPECT_EQ(calls, (std::vector<int>{1, 2}));
}

TEST(ViewTreeObserverTest, RemovalSuppressesFutureCallbacks) {
  ViewTreeObserver observer;
  std::vector<int> calls;
  RecordingPaintingListener listener(&calls, 1);
  observer.DispatchOnPainting();
  observer.AddOnPaintingListener(&listener);
  observer.DispatchOnPainting();
  observer.RemoveOnPaintingListener(nullptr);
  observer.RemoveOnPaintingListener(&listener);
  observer.RemoveOnPaintingListener(&listener);
  observer.DispatchOnPainting();
  EXPECT_EQ(calls, (std::vector<int>{1}));
}

TEST(ViewTreeObserverTest, RemovingFirstListenerPreservesRemainingOrder) {
  ViewTreeObserver observer;
  std::vector<int> calls;
  RecordingPaintingListener first(&calls, 1);
  RecordingPaintingListener second(&calls, 2);
  RecordingPaintingListener third(&calls, 3);
  observer.AddOnPaintingListener(&first);
  observer.AddOnPaintingListener(&second);
  observer.AddOnPaintingListener(&third);
  observer.RemoveOnPaintingListener(&first);
  observer.DispatchOnPainting();
  EXPECT_EQ(calls, (std::vector<int>{2, 3}));
}

TEST(ViewTreeObserverTest, ReRegistrationMovesListenerToEnd) {
  ViewTreeObserver observer;
  std::vector<int> calls;
  RecordingPaintingListener first(&calls, 1);
  RecordingPaintingListener second(&calls, 2);
  observer.AddOnPaintingListener(&first);
  observer.AddOnPaintingListener(&second);
  observer.RemoveOnPaintingListener(&first);
  observer.AddOnPaintingListener(&first);
  observer.DispatchOnPainting();
  EXPECT_EQ(calls, (std::vector<int>{2, 1}));
}

}  // namespace clay

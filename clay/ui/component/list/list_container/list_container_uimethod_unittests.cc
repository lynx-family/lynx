// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/component/component.h"
#include "clay/ui/component/list/list_container/list_container_wrapper.h"
#include "clay/ui/component/view.h"
#include "clay/ui/testing/ui_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

class ListContainerUIMethodTest : public UITest {
 protected:
  void UISetUp() override {
    wrapper_ = std::make_unique<ListContainerWrapper>(1, page_.get());
    wrapper_->GetListContainerView()->SetBound(0, 0, 100, 100);
  }

  void UITearDown() override { wrapper_.reset(); }

  std::unique_ptr<ListContainerWrapper> wrapper_;
};

}  // namespace

TEST_F_UI(ListContainerUIMethodTest, LegacyHorizontalRtlStartsAtRightEdge) {
  wrapper_->SetAttribute("vertical-orientation", Value(false));
  wrapper_->SetDirection(static_cast<int>(DirectionType::kRtl));
  wrapper_->UpdateContentOffsetForListContainer(300.f, 0.f, 0.f);

  auto* list = wrapper_->GetListContainerView();
  EXPECT_FLOAT_EQ(200.f, list->GetScrollOffset().x());
  EXPECT_FLOAT_EQ(0.f, list->GetScrollOffset().y());

  // In RTL, the logical anchor moves 40 pixels left while the right edge
  // moves 150 pixels right.
  wrapper_->UpdateContentOffsetForListContainer(450.f, 40.f, 0.f);
  EXPECT_FLOAT_EQ(310.f, list->GetScrollOffset().x());
}

TEST_F_UI(ListContainerUIMethodTest,
          NativeConsumptionCanResumeDuringTouchDrag) {
  wrapper_->SetBound(0, 0, 100, 100);
  page_->AddChild(wrapper_.get());
  wrapper_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  auto* list_view = wrapper_->GetListContainerView();
  list_view->SetTouchSlop(-1);
  wrapper_->UpdateContentOffsetForListContainer(500, 0, 0);
  wrapper_->ConsumeGesture(17, Value{{"consume", Value(false)}});

  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kDownEvent, {50, 80})});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {50, 60}, {0, -20})});
  EXPECT_EQ(list_view->GetScrollOffset().y(), 0);

  wrapper_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {50, 40}, {0, -20})});
  const float offset = list_view->GetScrollOffset().y();
  EXPECT_GT(offset, 0);

  wrapper_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  page_->DispatchPointerEvent({CreatePointer(
      0, PointerEvent::EventType::kMoveEvent, {50, 20}, {0, -20})});
  EXPECT_EQ(list_view->GetScrollOffset().y(), offset);
  page_->DispatchPointerEvent(
      {CreatePointer(0, PointerEvent::EventType::kUpEvent, {50, 20})});
}

TEST_F_UI(ListContainerUIMethodTest,
          NativeConsumptionReturnsUnconsumedGestureDelta) {
  wrapper_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  wrapper_->UpdateContentOffsetForListContainer(500, 0, 0);
  wrapper_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  wrapper_->ConsumeGesture(
      17, Value{{"inner", Value(false)}, {"consume", Value(false)}});

  auto result = wrapper_->GestureScrollBy(0, 40);
  EXPECT_EQ(result, (std::vector<float>{0, 0, 0, 40}));
  EXPECT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(), 0);

  wrapper_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  result = wrapper_->GestureScrollBy(0, 40);
  EXPECT_GT(wrapper_->GetListContainerView()->GetScrollOffset().y(), 0);
  EXPECT_EQ(result[3], 0);
}

TEST_F_UI(ListContainerUIMethodTest,
          AncestorConsumptionPreservesListStateAcrossResume) {
  auto ancestor = std::make_unique<View>(2, page_.get());
  ancestor->SetBound(0, 0, 100, 100);
  ancestor->SetGestureDetectorMap(
      {{18, {18, lynx::tasm::GestureType::NATIVE}}});
  page_->AddChild(ancestor.get());
  ancestor->AddChild(wrapper_.get());
  wrapper_->SetGestureDetectorMap(
      {{17, {17, lynx::tasm::GestureType::NATIVE}}});
  wrapper_->UpdateContentOffsetForListContainer(500, 0, 0);

  ancestor->ConsumeGesture(18, Value{{"consume", Value(false)}});
  wrapper_->ConsumeGesture(17, Value{{"consume", Value(true)}});
  EXPECT_EQ(wrapper_->GestureScrollBy(0, 40),
            (std::vector<float>{0, 0, 0, 40}));
  EXPECT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(), 0);

  ancestor->ConsumeGesture(18, Value{{"consume", Value(true)}});
  wrapper_->GestureScrollBy(0, 40);
  EXPECT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(), 40);

  wrapper_->ConsumeGesture(17, Value{{"consume", Value(false)}});
  ancestor->ConsumeGesture(18, Value{{"consume", Value(false)}});
  ancestor->ConsumeGesture(18, Value{{"consume", Value(true)}});
  wrapper_->GestureScrollBy(0, 40);
  EXPECT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(), 40);
  ancestor->RemoveChild(wrapper_.get());
}

TEST_F_UI(ListContainerUIMethodTest, GetScrollInfoReturnsCurrentSchema) {
  wrapper_->UpdateContentOffsetForListContainer(300, 0, 40);

  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "getScrollInfo", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        const auto& result = data.GetMap();
        for (const char* key :
             {"scrollX", "scrollY", "maxScrollOffset", "scrollLeft",
              "scrollTop", "scrollWidth", "scrollHeight", "isDragging"}) {
          EXPECT_NE(result.find(key), result.end()) << key;
        }
        EXPECT_EQ(result.find("scrollRange"), result.end());
        EXPECT_FLOAT_EQ(result.at("scrollX").GetFloat(), 0);
        EXPECT_FLOAT_EQ(result.at("scrollY").GetFloat(), 40);
        EXPECT_FLOAT_EQ(result.at("maxScrollOffset").GetFloat(), 200);
        EXPECT_FLOAT_EQ(result.at("scrollLeft").GetFloat(), 0);
        EXPECT_FLOAT_EQ(result.at("scrollTop").GetFloat(), 40);
        EXPECT_FALSE(result.at("isDragging").GetBool());
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest, GetVisibleCellsReturnsArray) {
  clay::Value::Array item_keys;
  item_keys.emplace_back("item-key");
  clay::Value::Map list_container_info;
  list_container_info.emplace("itemkeys", clay::Value(std::move(item_keys)));
  wrapper_->SetAttribute("list-container-info",
                         clay::Value(std::move(list_container_info)));

  auto item = std::make_unique<Component>(2, page_.get());
  item->SetIdSelector("item-id");
  item->SetAttribute("item-key", clay::Value("item-key"));
  item->SetBound(10, 20, 30, 40);
  wrapper_->InsertListItemPaintingNode(item.get());

  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "getVisibleCells", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsArray());
        const auto& cells = data.GetArray();
        ASSERT_EQ(cells.size(), 1u);
        ASSERT_TRUE(cells[0].IsMap());
        const auto& cell = cells[0].GetMap();
        EXPECT_EQ(cell.at("id").GetString(), "item-id");
        EXPECT_EQ(cell.at("itemKey").GetString(), "item-key");
        EXPECT_EQ(cell.at("position").GetInt(), 0);
        EXPECT_EQ(cell.at("index").GetInt(), 0);
        EXPECT_FLOAT_EQ(cell.at("left").GetFloat(), 10);
        EXPECT_FLOAT_EQ(cell.at("right").GetFloat(), 40);
        EXPECT_FLOAT_EQ(cell.at("top").GetFloat(), 20);
        EXPECT_FLOAT_EQ(cell.at("bottom").GetFloat(), 60);
      });

  EXPECT_TRUE(callback_invoked);
  wrapper_->RemoveListItemPaintingNode(item.get());
}

TEST_F_UI(ListContainerUIMethodTest, VisibleQueriesFollowUpdatedItemKeys) {
  const auto set_keys = [&](std::initializer_list<const char*> keys) {
    Value::Array values;
    for (const char* key : keys) {
      values.emplace_back(key);
    }
    Value::Map info;
    info.emplace("itemkeys", std::move(values));
    wrapper_->SetAttribute("list-container-info", Value(std::move(info)));
  };
  set_keys({"a", "b"});
  Component a(2, page_.get()), b(3, page_.get());
  a.SetAttribute("item-key", Value("a"));
  b.SetAttribute("item-key", Value("b"));
  a.SetBound(0, 0, 20, 20);
  b.SetBound(0, 20, 20, 20);
  wrapper_->InsertListItemPaintingNode(&a);
  wrapper_->InsertListItemPaintingNode(&b);
  auto* list = wrapper_->GetListContainerView();
  const auto check = [&](const std::vector<int>& indexes,
                         const std::vector<std::string>& keys) {
    const auto positions = list->GetVisiblePositions();
    const auto cells = list->GetVisibleCells();
    ASSERT_EQ(positions.size(), indexes.size());
    ASSERT_EQ(cells.size(), keys.size());
    for (size_t i = 0; i < indexes.size(); ++i) {
      EXPECT_EQ(positions[i].GetInt(), indexes[i]);
      const auto& cell = cells[i].GetMap();
      EXPECT_EQ(cell.at("position").GetInt(), indexes[i]);
      EXPECT_EQ(cell.at("itemKey").GetString(), keys[i]);
    }
  };
  check({0, 1}, {"a", "b"});
  set_keys({"b", "a", "a"});
  check({0, 2}, {"b", "a"});
  set_keys({"a"});
  check({0}, {"a"});
  wrapper_->RemoveListItemPaintingNode(&b);
  wrapper_->RemoveListItemPaintingNode(&a);
}

TEST_F_UI(ListContainerUIMethodTest, GetVisibleItemsPositionsReturnsArray) {
  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "getVisibleItemsPositions", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        EXPECT_TRUE(data.IsArray());
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest, GetScrollInfoClampsNegativeRangeToZero) {
  wrapper_->UpdateContentOffsetForListContainer(50, 0, 0);

  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "getScrollInfo", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        EXPECT_FLOAT_EQ(data.GetMap().at("maxScrollOffset").GetFloat(), 0);
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest, GestureScrollByReportsRemainingDelta) {
  wrapper_->UpdateContentOffsetForListContainer(300, 0, 0);
  const std::vector<float> expected{0.f, 200.f, 3.f, 40.f};

  EXPECT_EQ(wrapper_->ScrollBy(3.f, 240.f), expected);
  EXPECT_FLOAT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(),
                  200.f);
}

TEST_F_UI(ListContainerUIMethodTest, ScrollByRequiresOffset) {
  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "scrollBy", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value&) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kParamInvalid);
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest, ScrollByRejectsNonFiniteOffset) {
  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "scrollBy",
      {{"offset", clay::Value(std::numeric_limits<double>::infinity())}},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value&) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kParamInvalid);
      });

  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest,
          ScrollByReturnsConsumedAndUnconsumedVerticalOffsets) {
  auto metrics = page_->GetViewportMetrics();
  metrics.device_pixel_ratio = 3;
  page_->SetViewportMetrics(metrics);
  wrapper_->GetListContainerView()->SetBound(0, 0, 300, 300);
  wrapper_->UpdateContentOffsetForListContainer(1200, 0, 0);

  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "scrollBy", {{"offset", clay::Value(240)}},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        const auto& result = data.GetMap();
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("consumedX")),
                        0.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("consumedY")),
                        240.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("unconsumedX")),
                        240.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("unconsumedY")),
                        0.f);
      });

  EXPECT_TRUE(callback_invoked);
  EXPECT_FLOAT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().y(),
                  page_->ConvertFrom<kPixelTypeLogical>(240.f));
}

TEST_F_UI(ListContainerUIMethodTest,
          ScrollByUsesHorizontalAxisForHorizontalListContainer) {
  wrapper_->SetAttribute("scroll-orientation", clay::Value("horizontal"));
  wrapper_->UpdateContentOffsetForListContainer(300, 0, 0);

  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "scrollBy", {{"offset", clay::Value(40)}},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
        ASSERT_TRUE(data.IsMap());
        const auto& result = data.GetMap();
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("consumedX")),
                        40.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("consumedY")),
                        0.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("unconsumedX")),
                        0.f);
        EXPECT_FLOAT_EQ(attribute_utils::GetDouble(result.at("unconsumedY")),
                        40.f);
      });

  EXPECT_TRUE(callback_invoked);
  EXPECT_FLOAT_EQ(wrapper_->GetListContainerView()->GetScrollOffset().x(),
                  40.f);
}

TEST_F_UI(ListContainerUIMethodTest, AutoScrollValidatesRate) {
  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "autoScroll", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kParamInvalid);
        ASSERT_TRUE(data.IsString());
        EXPECT_EQ(data.GetString(), "rate is required for autoScroll");
      });
  EXPECT_TRUE(callback_invoked);

  callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "autoScroll",
      {{"start", clay::Value(false)}, {"rate", clay::Value("60px")}},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        EXPECT_TRUE(data.IsNone());
      });
  EXPECT_TRUE(callback_invoked);
}

TEST_F_UI(ListContainerUIMethodTest, ScrollToPositionRequiresIndex) {
  bool callback_invoked = false;
  InvokeUIMethod(
      wrapper_.get(), "scrollToPosition", {},
      [&callback_invoked](LynxUIMethodResult code, const clay::Value& data) {
        callback_invoked = true;
        EXPECT_EQ(code, LynxUIMethodResult::kParamInvalid);
        EXPECT_TRUE(data.IsNone());
      });

  EXPECT_TRUE(callback_invoked);
}

}  // namespace clay

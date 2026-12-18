// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_emitter.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>

#include "core/runtime/lepus/json_parser.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/touch_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/text_event_target.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm::harmony {
namespace {

// EventDispatcher uses this marker for input from an overlay root.
constexpr int64_t kCurrentPageOnly = std::numeric_limits<int64_t>::min();

class PageTarget final : public TextEventTarget {
 public:
  using TextEventTarget::TextEventTarget;

  std::weak_ptr<EventTarget> ParentLynxPageUI() override { return parent; }
  LynxPageUIMap* ChildrenLynxPageUI() override { return &children; }
  void SetEventID(int64_t id) override { forwarded_id = id; }
  void StartEventCapture(int64_t id) override { on_capture(id); }

  std::weak_ptr<EventTarget> parent;
  LynxPageUIMap children;
  int64_t forwarded_id = 0;
  std::function<void(int64_t)> on_capture = [](int64_t) {
    ADD_FAILURE() << "Unexpected capture on this page";
  };
};

class HarmonyEventEmitterTest : public ::testing::Test {
 protected:
  void SetUp() override {
    frame_->children[frame_.get()] = child_;
    child_->parent = root_;
  }

  std::shared_ptr<PageTarget> root_ = std::make_shared<PageTarget>(7);
  std::shared_ptr<PageTarget> frame_ = std::make_shared<PageTarget>(11);
  std::shared_ptr<PageTarget> child_ = std::make_shared<PageTarget>(22);
  UIOwner owner_;
  EventEmitter emitter_{&owner_};
};

TEST_F(HarmonyEventEmitterTest, LeafStartsRootCaptureOncePerTouchEvent) {
  UIOwner child_owner;
  EventEmitter child_emitter(&child_owner);
  size_t captures = 0;
  root_->on_capture = [&](int64_t id) {
    ++captures;
    ASSERT_EQ(child_owner.generated.size(), captures);
    EXPECT_EQ(child_owner.generated.back().GetProperty(4).Number(), id);
    EXPECT_EQ(id, frame_->forwarded_id);
  };

  int64_t previous_id = 0;
  for (const char* name : {TouchEvent::START, TouchEvent::UP}) {
    SCOPED_TRACE(name);
    const auto previous_count = captures;
    TouchEvent outer(frame_->Sign(), name);
    outer.SetTarget(frame_);
    emitter_.SendEvent(outer);
    ASSERT_EQ(owner_.generated.size(), previous_count + 1);
    EXPECT_EQ(captures, previous_count);
    const auto id = frame_->forwarded_id;
    EXPECT_GT(id, previous_id);
    EXPECT_EQ(owner_.generated.back().GetProperty(4).Number(), id);

    child_emitter.SetEventID(id);
    TouchEvent inner(child_->Sign(), name);
    inner.SetTarget(child_);
    child_emitter.SendEvent(inner);
    ASSERT_EQ(child_owner.generated.size(), owner_.generated.size());
    EXPECT_EQ(child_owner.generated.back().GetProperty(2).Number(),
              child_->Sign());
    ASSERT_EQ(captures, previous_count + 1);
    previous_id = id;
  }
  EXPECT_EQ(child_owner.generated[0].GetProperty(0).StdString(), "touchstart");
  EXPECT_EQ(child_owner.generated[1].GetProperty(0).StdString(), "touchend");
  EXPECT_TRUE(owner_.single.empty());
  EXPECT_TRUE(child_owner.single.empty());
}

TEST_F(HarmonyEventEmitterTest, OverlayFrameStartsTapWithBubblingCoordinates) {
  // An overlay hosting its own child page still starts a new sequence there.
  auto outer_page = std::make_shared<PageTarget>(1);
  frame_->parent = outer_page;
  emitter_.SetEventID(41);
  TouchEvent tap(frame_->Sign(), TouchEvent::TAP);
  tap.SetTarget(frame_);
  tap.SetEventID(kCurrentPageOnly);
  tap.SetTimeStamp(1234567890123);
  float client[] = {105.5f, 204.f};
  float page[] = {55.5f, 84.f};
  float local[] = {-4.5f, 14.f};
  tap.SetClientPoint(client);
  tap.SetPagePoint(page);
  tap.SetTargetPoint(local);
  tap.SetCurrentTargetPoints(
      {{frame_->Sign(), -4.5f, 14.f}, {root_->Sign(), 25.5f, 34.f}});
  emitter_.SendEvent(tap);

  ASSERT_EQ(owner_.generated.size(), 1u);
  const auto& params = owner_.generated.front();
  EXPECT_EQ(params.GetProperty(0).StdString(), "tap");
  EXPECT_EQ(params.GetProperty(1).Number(),
            static_cast<int>(LynxEventType::kTouch));
  EXPECT_EQ(params.GetProperty(2).Number(), frame_->Sign());
  EXPECT_EQ(params.GetProperty(3).Number(), tap.TimeStamp());
  EXPECT_EQ(params.GetProperty(4).Number(), frame_->forwarded_id);
  EXPECT_GT(frame_->forwarded_id, 41);
  // The engine reads client, page, local and per-listener positions in order.
  EXPECT_EQ(
      params.GetProperty(5),
      lepus::jsonValueTolepusValue(
          "[false,105.5,204,55.5,84,-4.5,14,[[11,-4.5,14],[7,25.5,34]]]"));
}

TEST_F(HarmonyEventEmitterTest, MultiTouchMoveSnapshotsBothPointers) {
  constexpr char kPointers[] =
      R"({"11":[[0,10,20,8,18,3,6],[9,21,31,19,29,14,17]]})";
  auto touches = lepus::jsonValueTolepusValue(kPointers);
  TouchEvent move(TouchEvent::MOVE, touches);
  move.SetTarget(frame_);
  emitter_.SendEvent(move);

  // The page may consume this event after a pointer has been lifted.
  ASSERT_TRUE(touches.GetProperty("11").Array()->pop_back());
  ASSERT_EQ(owner_.generated.size(), 1u);
  const auto& params = owner_.generated.front();
  EXPECT_EQ(params.GetProperty(0).StdString(), "touchmove");
  const auto detail = params.GetProperty(5);
  EXPECT_TRUE(detail.GetProperty(0).Bool());
  EXPECT_EQ(detail.GetProperty(1), lepus::jsonValueTolepusValue(kPointers));
  EXPECT_TRUE(owner_.multi.empty());
}

TEST_F(HarmonyEventEmitterTest, OverlayLongPressIgnoresUnrelatedChildPages) {
  auto sibling = std::make_shared<PageTarget>(33);
  auto other_page = std::make_shared<PageTarget>(44);
  child_->children[sibling.get()] = other_page;
  TouchEvent press(child_->Sign(), TouchEvent::LONGPRESS);
  press.SetTarget(child_);
  press.SetEventID(kCurrentPageOnly);
  emitter_.SendEvent(press);

  ASSERT_EQ(owner_.single.size(), 1u);
  EXPECT_EQ(owner_.single.front().Name(), "longpress");
  EXPECT_EQ(owner_.single.front().ID(), child_->Sign());
  EXPECT_EQ(owner_.single.front().EventID(), 0);
  EXPECT_TRUE(owner_.generated.empty());
}

TEST_F(HarmonyEventEmitterTest, EmptyCancelStillReachesLocalMultiTouchHandler) {
  TouchEvent cancel(TouchEvent::CANCEL,
                    lepus::Value(lepus::Dictionary::Create()));
  cancel.SetTarget(root_);
  emitter_.SendEvent(cancel);

  ASSERT_EQ(owner_.multi.size(), 1u);
  EXPECT_EQ(owner_.multi.front().Name(), "touchcancel");
  EXPECT_TRUE(owner_.single.empty());
  EXPECT_TRUE(owner_.generated.empty());
}

}  // namespace
}  // namespace lynx::tasm::harmony

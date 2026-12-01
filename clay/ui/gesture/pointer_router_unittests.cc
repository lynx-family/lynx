// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <functional>
#include <string>
#include <vector>

#include "clay/ui/event/gesture_event.h"
#include "clay/ui/gesture/pointer_router.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

using EventType = PointerEvent::EventType;

struct Listener {
  std::function<void(const PointerEvent&)> callback;
  void Handle(const PointerEvent& event) { callback(event); }
  PointerRoute Bind() {
    return PointerRoute::Bind<Listener, &Listener::Handle>(this);
  }
};

void Dispatch(PointerRouter& router, int pointer, EventType type) {
  PointerEvent event(type);
  event.pointer_id = pointer;
  router.Route(event);
}

TEST(PointerRouterTest, NestedDispatchSeesReplacementButOuterCallsOriginal) {
  PointerRouter router;
  std::vector<std::string> calls;
  Listener old{[&](const auto&) { calls.emplace_back("old"); }};
  Listener replacement{[&](const auto&) { calls.emplace_back("replacement"); }};
  Listener removed{[&](const auto&) { calls.emplace_back("removed"); }};
  Listener first{[&](const PointerEvent& event) {
    if (event.type != EventType::kDownEvent) {
      calls.emplace_back("first");
      return;
    }
    calls.emplace_back("down");
    router.RemoveRoute(1, 2);
    router.RemoveRoute(1, 3);
    router.AddRoute(1, 2, replacement.Bind());
    Dispatch(router, 1, EventType::kMoveEvent);
  }};
  router.AddRoute(1, 1, first.Bind());
  router.AddRoute(1, 2, old.Bind());
  router.AddRoute(1, 3, removed.Bind());
  Dispatch(router, 1, EventType::kDownEvent);
  EXPECT_EQ(calls,
            (std::vector<std::string>{"down", "first", "replacement", "old"}));
  calls.clear();
  Dispatch(router, 1, EventType::kUpEvent);
  EXPECT_EQ(calls, (std::vector<std::string>{"first", "replacement"}));
}

TEST(PointerRouterTest, OnlyListenerCanRemoveItselfAndRecreatePointerGroup) {
  PointerRouter router;
  std::vector<EventType> calls;
  Listener next{[&](const auto& event) { calls.push_back(event.type); }};
  Listener initial{[&](const auto& event) {
    calls.push_back(event.type);
    router.RemoveRoute(8, 1);
    Dispatch(router, 8, EventType::kCancel);
    router.AddRoute(8, 1, next.Bind());
    Dispatch(router, 8, EventType::kMoveEvent);
  }};
  router.AddRoute(8, 1, initial.Bind());
  Dispatch(router, 8, EventType::kDownEvent);
  Dispatch(router, 8, EventType::kUpEvent);
  EXPECT_EQ(calls, (std::vector<EventType>{EventType::kDownEvent,
                                           EventType::kMoveEvent,
                                           EventType::kUpEvent}));
}

TEST(PointerRouterTest, SameRouteIdOnDifferentPointersIsIndependent) {
  PointerRouter router;
  std::vector<int> calls;
  Listener listener{
      [&](const auto& event) { calls.push_back(event.pointer_id); }};
  // Insert before, after and between existing pointer groups.
  for (int pointer : {10, 2, 18, 7}) {
    router.AddRoute(pointer, 42, listener.Bind());
  }
  router.RemoveRoute(7, 42);
  router.RemoveRoute(8, 42);  // Missing pointer between two live groups.
  for (int pointer : {7, 18, 8, 2, 10}) {
    Dispatch(router, pointer, EventType::kMoveEvent);
  }
  EXPECT_EQ(calls, (std::vector<int>{18, 2, 10}));
}

}  // namespace
}  // namespace clay

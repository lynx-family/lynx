// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_GESTURE_POINTER_ROUTER_H_
#define CLAY_UI_GESTURE_POINTER_ROUTER_H_

#include <cstdint>
#include <list>
#include <vector>

namespace clay {

struct PointerEvent;

// The recognizer owns the target and removes its routes before destruction.
struct PointerRoute {
  template <class T, void (T::*method)(const PointerEvent&)>
  static PointerRoute Bind(T* target) {
    return {target, [](void* self, const PointerEvent& e) {
              (static_cast<T*>(self)->*method)(e);
            }};
  }
  void* owner;
  void (*call)(void*, const PointerEvent&);
  void operator()(const PointerEvent& event) const { call(owner, event); }
};
// A recognizer can register the same route for multiple pointers.
using RouteId = uint64_t;

inline RouteId GenerateRouteId() {
  static RouteId id = 0;
  return id++;
}

class PointerRouter {
 public:
  void AddRoute(int pointer_id, RouteId id, PointerRoute&& route);
  void RemoveRoute(int pointer_id, RouteId id);
  void Route(const PointerEvent& event);

 private:
  struct Entry {
    uint64_t removed_at;
    RouteId id;
    PointerRoute route;
  };
  struct Routes {
    explicit Routes(int id) : pointer(id) {}
    int pointer;
    std::vector<Entry> entries;
    unsigned depth = 0;
    uint64_t removals = 0;
  };
  // First group whose pointer is at least pointer_id, or end().
  std::list<Routes>::iterator Find(int pointer_id);
  std::list<Routes> routes_;
};

}  // namespace clay

#endif  // CLAY_UI_GESTURE_POINTER_ROUTER_H_

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/gesture/pointer_router.h"

#include <algorithm>

#include "clay/ui/event/gesture_event.h"

namespace clay {
namespace {
template <class Entries>
auto FindLive(Entries& entries, RouteId id) {
  return std::find_if(entries.begin(), entries.end(), [id](const auto& e) {
    return e.id == id && !e.removed_at;
  });
}
}  // namespace

std::list<PointerRouter::Routes>::iterator PointerRouter::Find(int pointer_id) {
  if (routes_.empty() || routes_.back().pointer < pointer_id)
    return routes_.end();
  auto it = routes_.begin();
  while (it->pointer < pointer_id) ++it;
  return it;
}

void PointerRouter::AddRoute(int pointer_id, RouteId id, PointerRoute&& route) {
  auto group = Find(pointer_id);
  if (group == routes_.end() || group->pointer != pointer_id) {
    group = routes_.emplace(group, pointer_id);
  }
  group->entries.push_back({0, id, route});
}

void PointerRouter::RemoveRoute(int pointer_id, RouteId id) {
  auto group = Find(pointer_id);
  if (group == routes_.end() || group->pointer != pointer_id) return;
  auto& routes = *group;
  auto& entries = routes.entries;
  auto it = FindLive(entries, id);
  if (it == entries.end()) return;
  if (routes.depth) {
    // Keep indices stable until the outermost dispatch finishes.
    it->removed_at = ++routes.removals;
  } else {
    entries.erase(it);
    if (entries.empty()) routes_.erase(group);
  }
}

void PointerRouter::Route(const PointerEvent& event) {
  // Bound this dispatch to its initial registrations. Nested dispatch sees
  // later registrations; callbacks may grow the vector, so keep only indices.
  auto group = Find(event.pointer_id);
  if (group == routes_.end() || group->pointer != event.pointer_id) return;
  auto& routes = *group;
  auto& entries = routes.entries;
  const size_t count = entries.size();
  if (count == 1) {
    const Entry entry = entries.front();
    if (!entry.removed_at) entry.route(event);
    return;
  }
  const uint64_t start = routes.removals;
  ++routes.depth;
  for (size_t i = 0; i < count; ++i) {
    const Entry entry = entries[i];
    if (entry.removed_at) {
      if (entry.removed_at <= start) continue;
      // The original callback remains eligible if its ID was re-registered.
      if (FindLive(entries, entry.id) == entries.end()) continue;
    }
    entry.route(event);
  }
  if (!--routes.depth && routes.removals) {
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [](const Entry& e) { return e.removed_at != 0; }),
        entries.end());
    routes.removals = 0;
    if (entries.empty()) routes_.erase(group);
  }
}

}  // namespace clay

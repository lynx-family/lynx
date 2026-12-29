// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_JS_BINDINGS_JS_INTERSECTION_OBSERVER_MANAGER_H_
#define CORE_RUNTIME_JS_BINDINGS_JS_INTERSECTION_OBSERVER_MANAGER_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>

#include "core/renderer/dom/fragment/event/platform_intersection_observer.h"

namespace lynx::runtime::js {

class Runtime;
class Value;

// Owns the native observer registrations for one App on the JS thread.
class JSIntersectionObserverManager {
 public:
  std::optional<tasm::IntersectionObserverCommand> PrepareCommand(
      Runtime& rt, const Value* args, size_t count);
  bool CanDeliver(
      const tasm::IntersectionObserverNotification& notification) const;
  // Returns whether any registrations were cleared.
  bool Reset();

 private:
  std::unordered_map<int32_t,
                     std::shared_ptr<tasm::IntersectionObserverRegistration>>
      registrations_;
};

}  // namespace lynx::runtime::js

#endif  // CORE_RUNTIME_JS_BINDINGS_JS_INTERSECTION_OBSERVER_MANAGER_H_

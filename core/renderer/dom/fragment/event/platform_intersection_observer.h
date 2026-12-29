// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_INTERSECTION_OBSERVER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_INTERSECTION_OBSERVER_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/include/linked_hash_map.h"
#include "base/include/value/base_value.h"

namespace lynx::tasm {

class ObserverSampleContext;

// The JS App owns the registration. The UI thread invalidates it when
// observations are cleared.
struct IntersectionObserverRegistration {
  std::atomic<bool> active{true};
};

struct IntersectionObserverMargin {
  enum class Unit { kCssPx, kPhysicalPx, kRpx };
  float value = 0.f;
  Unit unit = Unit::kCssPx;
};

struct IntersectionObserverOptions {
  int32_t observer_id = 0;
  std::vector<double> thresholds;
  double initial_ratio = 0;
  bool initial_ratio_compatibility = false;
  bool global_event = false;
};

struct IntersectionObserverCommand {
  enum class Operation {
    kCreate,
    kElement,
    kViewport,
    kScreen,
    kObserve,
    kDisconnect,
    kReset
  };
  Operation operation = Operation::kCreate;
  IntersectionObserverOptions options;
  int32_t callback_id = 0;
  std::string selector;
  std::string component_id;
  std::optional<int32_t> sign;
  std::array<IntersectionObserverMargin, 4> margins{};
  std::weak_ptr<IntersectionObserverRegistration> registration;
};

struct IntersectionObserverNotification {
  int32_t observer_id;
  int32_t callback_id;
  bool global_event;
  lepus::Value payload;
  std::weak_ptr<IntersectionObserverRegistration> registration;
};

using IntersectionObserverNotifications =
    std::vector<IntersectionObserverNotification>;

// Owned and accessed by the platform painting reference on the UI thread.
class PlatformIntersectionObserverManager {
 public:
  bool Apply(IntersectionObserverCommand command);
  void Clear();
  bool HasTargets() const;
  IntersectionObserverNotifications Sample(ObserverSampleContext& context,
                                           bool new_targets_only = false);

 private:
  struct Target {
    int32_t callback_id;
    std::string id;
    std::optional<double> previous_ratio;
  };

  struct Observer {
    IntersectionObserverOptions options;
    IntersectionObserverCommand::Operation root =
        IntersectionObserverCommand::Operation::kViewport;
    std::optional<int32_t> root_sign;
    bool root_sampled = false;
    std::array<IntersectionObserverMargin, 4> margins{};
    base::LinkedHashMap<int32_t, Target> targets;
    std::optional<int32_t> first_pending;
  };

  std::map<std::weak_ptr<IntersectionObserverRegistration>, Observer,
           std::owner_less<>>
      observers_;
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_INTERSECTION_OBSERVER_H_

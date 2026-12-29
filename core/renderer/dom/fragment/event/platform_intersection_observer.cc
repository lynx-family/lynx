// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_intersection_observer.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

#include "base/include/timer/time_utils.h"
#include "base/include/value/table.h"
#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"
#include "core/renderer/dom/fragment/event/platform_observer_scheduler.h"

namespace lynx::tasm {
namespace {

using Operation = IntersectionObserverCommand::Operation;
using Rect = std::array<float, 4>;
using EventTarget = fml::RefPtr<PlatformEventTarget>;

constexpr double kNotIntersecting = -1;

bool HasArea(const Rect& rect) {
  return rect[0] < rect[2] && rect[1] < rect[3];
}

double Area(const Rect& rect) {
  return static_cast<double>(rect[2] - rect[0]) * (rect[3] - rect[1]);
}

void Clip(Rect& rect, const Rect& clip, bool x = true, bool y = true) {
  if (x) {
    rect[0] = std::max(rect[0], clip[0]);
    rect[2] = std::min(rect[2], clip[2]);
  }
  if (y) {
    rect[1] = std::max(rect[1], clip[1]);
    rect[3] = std::min(rect[3], clip[3]);
  }
}

Rect Edges(const std::array<float, 4>& geometry) {
  const auto [x, y, width, height] = geometry;
  return {x, y, x + width, y + height};
}

void Expand(Rect& rect,
            const std::array<IntersectionObserverMargin, 4>& margins,
            float css_px, float physical_px, float rpx) {
  using Unit = IntersectionObserverMargin::Unit;
  for (size_t side = 0; side < margins.size(); ++side) {
    const auto& margin = margins[side];
    float factor = css_px;
    switch (margin.unit) {
      case Unit::kCssPx:
        break;
      case Unit::kPhysicalPx:
        factor = physical_px;
        break;
      case Unit::kRpx:
        factor = rpx;
        break;
    }
    rect[side] += margin.value * factor * (side < 2 ? -1 : 1);
  }
}

lepus::Value RectValue(const Rect& rect, float css_px,
                       const std::array<float, 2>& origin) {
  BASE_STATIC_STRING_DECL(kLeft, "left");
  BASE_STATIC_STRING_DECL(kTop, "top");
  BASE_STATIC_STRING_DECL(kRight, "right");
  BASE_STATIC_STRING_DECL(kBottom, "bottom");
  auto value = lepus::Value(lepus::Dictionary::Create());
  const base::String keys[] = {kLeft, kTop, kRight, kBottom};
  const bool has_area = HasArea(rect);
  for (size_t side = 0; side < rect.size(); ++side) {
    const float edge =
        has_area ? (rect[side] + origin[side % 2]) / css_px : 0.f;
    value.SetProperty(keys[side], lepus::Value(edge));
  }
  return value;
}

bool ShouldNotify(const IntersectionObserverOptions& options,
                  std::optional<double> before, double after) {
  if (!before) {
    const double ratio = std::max(0., after);
    if (!options.initial_ratio_compatibility) {
      return ratio > options.initial_ratio;
    }
    return ratio != options.initial_ratio &&
           std::any_of(
               options.thresholds.begin(), options.thresholds.end(),
               [ratio](double threshold) { return ratio >= threshold; });
  }
  if (*before == after) {
    return false;
  }
  const double lower = std::min(*before, after);
  const double upper = std::max(*before, after);
  return std::any_of(options.thresholds.begin(), options.thresholds.end(),
                     [lower, upper](double threshold) {
                       return lower <= threshold && threshold <= upper;
                     });
}

class SampleGeometry {
 public:
  SampleGeometry(ObserverSampleContext& context, const Rect& viewport)
      : context_(context), helper_(context.Helper()), viewport_(viewport) {}

  PlatformEventTargetHelper::RootOrigin PageOrigin() {
    return context_.RootOrigin(kRootId, CoordinateSpace::kScreen);
  }

  std::optional<Rect> TreeRootBounds(int32_t root_id) {
    if (root_id == kRootId) {
      return viewport_;
    }
    auto [entry, inserted] = root_bounds_.try_emplace(root_id);
    if (!inserted) {
      return entry->second;
    }
    const auto page = PageOrigin();
    const auto origin = context_.RootOrigin(root_id, CoordinateSpace::kScreen);
    if (!page || !origin) {
      return std::nullopt;
    }
    const auto root = helper_.GetEventRootTree(root_id);
    std::array<float, 2> size{root->Width(), root->Height()};
    if (!root->IsTransferRoot()) {
      const auto host_size = context_.RootHostSize(root_id);
      if (!host_size) {
        return std::nullopt;
      }
      size = *host_size;
    }
    entry->second = Edges({(*origin)[0] - (*page)[0], (*origin)[1] - (*page)[1],
                           size[0], size[1]});
    return entry->second;
  }

  Rect Bounds(const EventTarget& target, const Rect& tree_root_bounds) {
    if (target->IsRoot() && !target->IsPageRoot()) {
      return tree_root_bounds;
    }
    Rect local{0.f, 0.f, target->Width(), target->Height()};
    Rect rect{};
    helper_.ConvertRectFromTargetToRootTarget(rect.data(), target,
                                              local.data());
    helper_.OffsetRect(rect.data(), tree_root_bounds.data());
    return rect;
  }

  void ClipAncestors(const EventTarget& target, const EventTarget& root,
                     const Rect& tree_root_bounds, Rect& intersection) {
    for (auto ancestor = target; ancestor && HasArea(intersection);
         ancestor = ancestor->ParentTarget()) {
      if (!ancestor->IsVisibleForObservation()) {
        intersection = {};
        return;
      }
      // The relative root is clipped by its margin-adjusted bounds.
      if (ancestor == root || ancestor->IsRoot()) {
        break;
      }
      if (ancestor == target) {
        continue;
      }
      const bool clip_x = !ancestor->OverflowX();
      const bool clip_y = !ancestor->OverflowY();
      if (!clip_x && !clip_y) {
        continue;
      }
      auto [entry, inserted] = ancestor_bounds_.try_emplace(ancestor->Sign());
      if (inserted) {
        entry->second = Bounds(ancestor, tree_root_bounds);
      }
      Clip(intersection, entry->second, clip_x, clip_y);
    }
  }

 private:
  ObserverSampleContext& context_;
  PlatformEventTargetHelper& helper_;
  Rect viewport_;
  base::InlineOrderedFlatMap<int32_t, std::optional<Rect>, 2> root_bounds_;
  std::unordered_map<int32_t, Rect> ancestor_bounds_;
};

}  // namespace

bool PlatformIntersectionObserverManager::Apply(
    IntersectionObserverCommand command) {
  if (command.operation == Operation::kReset) {
    Clear();
    return false;
  }
  if (command.operation == Operation::kDisconnect) {
    observers_.erase(command.registration);
    return false;
  }
  const auto registration = command.registration.lock();
  if (!registration || !registration->active) {
    return false;
  }
  if (command.operation == Operation::kCreate) {
    if (command.options.thresholds.empty()) {
      command.options.thresholds.push_back(0.);
    }
    auto [entry, inserted] = observers_.try_emplace(command.registration);
    if (inserted) {
      entry->second.options = std::move(command.options);
    }
    return false;
  }
  const auto it = observers_.find(command.registration);
  if (it == observers_.end()) {
    return false;
  }
  auto& observer = it->second;
  switch (command.operation) {
    case Operation::kObserve:
      if (command.sign) {
        auto [target, inserted] = observer.targets.insert_if_absent(
            *command.sign, Target{command.callback_id, {}, std::nullopt});
        if (inserted && !observer.first_pending) {
          observer.first_pending = target->first;
        }
        return inserted;
      }
      break;
    case Operation::kElement:
    case Operation::kViewport:
    case Operation::kScreen:
      observer.root = command.operation == Operation::kElement && !command.sign
                          ? Operation::kViewport
                          : command.operation;
      observer.root_sign = command.sign;
      observer.root_sampled = false;
      observer.margins = command.margins;
      break;
    case Operation::kCreate:
    case Operation::kDisconnect:
    case Operation::kReset:
      break;
  }
  return false;
}

void PlatformIntersectionObserverManager::Clear() {
  for (const auto& entry : observers_) {
    if (auto registration = entry.first.lock()) {
      registration->active = false;
    }
  }
  observers_.clear();
}

bool PlatformIntersectionObserverManager::HasTargets() const {
  return std::any_of(
      observers_.begin(), observers_.end(), [](const auto& entry) {
        return !entry.first.expired() && !entry.second.targets.empty();
      });
}

IntersectionObserverNotifications PlatformIntersectionObserverManager::Sample(
    ObserverSampleContext& context, bool new_targets_only) {
  BASE_STATIC_STRING_DECL(kBoundingClientRect, "boundingClientRect");
  BASE_STATIC_STRING_DECL(kRelativeRect, "relativeRect");
  BASE_STATIC_STRING_DECL(kIntersectionRect, "intersectionRect");
  BASE_STATIC_STRING_DECL(kIntersectionRatio, "intersectionRatio");
  BASE_STATIC_STRING_DECL(kIsIntersecting, "isIntersecting");
  BASE_STATIC_STRING_DECL(kObserverId, "observerId");
  BASE_STATIC_STRING_DECL(kRelativeToId, "relativeToId");
  BASE_STATIC_STRING_DECL(kTime, "time");
  IntersectionObserverNotifications notifications;
  auto* helper = &context.Helper();
  const auto page_size = context.RootHostSize(kRootId);
  if (!context.EnsureEventTargetTrees() ||
      (!page_size && helper->GetRootEventTarget()->IsVisibleForObservation())) {
    return notifications;
  }
  const Rect viewport =
      page_size ? Rect{0, 0, (*page_size)[0], (*page_size)[1]} : Rect{};
  SampleGeometry geometry(context, viewport);
  const float css_px = helper->GetLayoutsUnitPerPx();
  const float pixels_per_unit = helper->GetPhysicalPixelsPerLayoutUnit();
  if (!(css_px > 0) || !(pixels_per_unit > 0)) {
    return notifications;
  }
  const auto time = base::CurrentSystemTimeMilliseconds();

  for (auto& [registration, observer] : observers_) {
    if (observer.targets.empty() || registration.expired() ||
        (new_targets_only && !observer.first_pending)) {
      continue;
    }
    const bool screen = observer.root == Operation::kScreen;
    std::array<float, 2> origin{};
    Rect root_bounds = viewport;
    EventTarget root;
    bool root_visible = page_size.has_value();
    bool root_has_size = screen || HasArea(viewport);
    if (screen && root_visible) {
      const auto screen_size = context.ScreenSize();
      const auto page = geometry.PageOrigin();
      if (!page || screen_size[0] <= 0 || screen_size[1] <= 0) {
        continue;
      }
      origin = *page;
      root_bounds =
          Edges({-origin[0], -origin[1], screen_size[0], screen_size[1]});
    } else if (observer.root_sign && root_visible) {
      root = helper->GetEventTarget(*observer.root_sign);
      if (!root && !observer.root_sampled) {
        // Logical selection can precede the root's first committed geometry.
        continue;
      }
      root_visible = root != nullptr;
      if (root) {
        const auto tree_root_bounds = geometry.TreeRootBounds(root->RootId());
        if (!tree_root_bounds) {
          continue;
        }
        root_has_size = HasArea(*tree_root_bounds);
        for (auto ancestor = root; ancestor && root_visible;
             ancestor = ancestor->ParentTarget()) {
          root_visible = ancestor->IsVisibleForObservation();
        }
        if (root_visible) {
          root_bounds = geometry.Bounds(root, *tree_root_bounds);
        }
      }
      if (root_has_size) {
        observer.root_sampled = true;
      }
    }
    if (root_visible && root_has_size) {
      Expand(root_bounds, observer.margins, css_px, 1.f / pixels_per_unit,
             helper->GetLayoutsUnitPerRpx());
    } else {
      root_bounds = {};
    }

    auto current = new_targets_only
                       ? observer.targets.find(*observer.first_pending)
                       : observer.targets.begin();
    observer.first_pending.reset();
    for (; current != observer.targets.end(); ++current) {
      auto& [sign, observation] = *current;
      auto target = helper->GetEventTarget(sign);
      if (!target && !observation.previous_ratio) {
        continue;
      }
      Rect bounds{};
      Rect intersection{};
      if (target && page_size) {
        const auto tree_root_bounds = geometry.TreeRootBounds(target->RootId());
        if (!tree_root_bounds) {
          continue;
        }
        const bool has_host_area = root_has_size && HasArea(*tree_root_bounds);
        if (!has_host_area && !observation.previous_ratio) {
          continue;
        }
        if (target->IsRoot() || (target->Width() > 0 && target->Height() > 0)) {
          bounds = geometry.Bounds(target, *tree_root_bounds);
        }
        if (has_host_area && HasArea(bounds) && HasArea(root_bounds)) {
          intersection = bounds;
          Clip(intersection, root_bounds);
          if (screen || target->RootId() != kRootId) {
            Clip(intersection, *tree_root_bounds);
          }
          geometry.ClipAncestors(target, root, *tree_root_bounds, intersection);
        }
      }

      const bool intersects = HasArea(intersection);
      const double ratio =
          intersects ? Area(intersection) / Area(bounds) : kNotIntersecting;
      const bool notify =
          ShouldNotify(observer.options, observation.previous_ratio, ratio);
      if (target && (notify || !observation.previous_ratio)) {
        observation.id = target->IDSelector();
      }
      observation.previous_ratio = ratio;
      if (!notify) {
        continue;
      }

      auto payload = lepus::Value(lepus::Dictionary::Create());
      payload.SetProperty(kBoundingClientRect,
                          RectValue(bounds, css_px, origin));
      payload.SetProperty(kRelativeRect,
                          RectValue(root_bounds, css_px, origin));
      payload.SetProperty(kIntersectionRect,
                          RectValue(intersection, css_px, origin));
      payload.SetProperty(kIntersectionRatio,
                          lepus::Value(std::max(0., ratio)));
      payload.SetProperty(kIsIntersecting, lepus::Value(intersects));
      payload.SetProperty(kObserverId, lepus::Value(observation.id));
      payload.SetProperty(kRelativeToId, lepus::Value(observation.id));
      payload.SetProperty(kTime, lepus::Value(static_cast<double>(time)));
      notifications.push_back(
          {observer.options.observer_id, observation.callback_id,
           observer.options.global_event, std::move(payload), registration});
    }
  }
  return notifications;
}

}  // namespace lynx::tasm

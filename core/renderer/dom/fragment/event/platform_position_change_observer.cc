// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fragment/event/platform_position_change_observer.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "base/include/fml/time/time_delta.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "core/event/custom_event.h"
#include "core/renderer/dom/fragment/event/platform_event_target.h"
#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

namespace lynx::tasm {

void PlatformPositionChangeObserver::UpdateTarget(int32_t sign, bool listens) {
  if (!listens) {
    if (targets_.erase(sign)) {
      if (targets_.empty()) {
        window_origins_.clear();
      } else {
        RequestCheck();
      }
    }
    return;
  }
  if (targets_.try_emplace(sign).second) {
    ScheduleRootViewCheck();
    RequestCheck();
  }
}

void PlatformPositionChangeObserver::Clear() {
  targets_.clear();
  window_origins_.clear();
  window_origin_lost_ = false;
}

void PlatformPositionChangeObserver::RequestCheck() {
  if (targets_.empty() || check_pending_ || !task_runner_) {
    return;
  }
  check_pending_ = true;
  // The platform ref owns this observer and keeps it alive during callbacks.
  task_runner_->PostTask([this, weak_ref = platform_ref_->weak_from_this()]() {
    if (auto ref = weak_ref.lock()) {
      DispatchPositionChange();
    }
  });
}

void PlatformPositionChangeObserver::ScheduleRootViewCheck() {
  if (targets_.empty() || root_view_check_pending_ || !task_runner_) {
    return;
  }
  root_view_check_pending_ = true;
  // Share the exposure interval so both observers follow observerFrameRate.
  task_runner_->PostDelayedTask(
      [this, weak_ref = platform_ref_->weak_from_this()]() {
        if (auto ref = weak_ref.lock()) {
          root_view_check_pending_ = false;
          CheckRootViewLocation();
          ScheduleRootViewCheck();
        }
      },
      fml::TimeDelta::FromMilliseconds(platform_ref_->GetExposureIntervalMs()));
}

void PlatformPositionChangeObserver::CheckRootViewLocation() {
  for (const auto& [root_id, previous] : window_origins_) {
    auto origin = GetWindowOrigin(root_id);
    if (root_id == kRootId && !origin) {
      window_origin_lost_ = true;
      continue;
    }
    if (origin != previous || (root_id == kRootId && window_origin_lost_)) {
      RequestCheck();
      return;
    }
  }
}

PlatformEventTargetHelper::RootOrigin
PlatformPositionChangeObserver::GetWindowOrigin(int32_t root_id) {
  std::array<float, 2> origin{};
  if (!platform_ref_->GetRootLocation(root_id, CoordinateSpace::kWindow,
                                      origin.data()) ||
      !std::isfinite(origin[0]) || !std::isfinite(origin[1])) {
    return std::nullopt;
  }
  return origin;
}

void PlatformPositionChangeObserver::DispatchPositionChange() {
  check_pending_ = false;
  if (targets_.empty() ||
      platform_ref_->EnsureEventTargetTree(kRootId) == nullptr) {
    return;
  }
  const bool page_was_detached = window_origin_lost_;
  window_origin_lost_ = false;
  window_origins_.clear();
  auto* helper = platform_ref_->GetEventTargetHelper();

  // Snapshot the independent roots before rebuilding their event trees.
  const auto& active_root_ids = helper->GetActiveEventRootIds();
  base::Vector<int32_t> roots;
  roots.reserve(active_root_ids.size());
  for (const int32_t root_id : active_root_ids) {
    roots.push_back(root_id);
  }
  for (const int32_t root_id : roots) {
    platform_ref_->EnsureEventTargetTree(root_id);
  }

  BASE_STATIC_STRING_DECL(kId, "id");
  BASE_STATIC_STRING_DECL(kDataset, "dataset");
  BASE_STATIC_STRING_DECL(kLeft, "left");
  BASE_STATIC_STRING_DECL(kTop, "top");
  BASE_STATIC_STRING_DECL(kRight, "right");
  BASE_STATIC_STRING_DECL(kBottom, "bottom");
  BASE_STATIC_STRING_DECL(kWidth, "width");
  BASE_STATIC_STRING_DECL(kHeight, "height");
  BASE_STATIC_STRING_DECL(kWindowX, "windowX");
  BASE_STATIC_STRING_DECL(kWindowY, "windowY");

  const float pixels_per_unit = helper->GetPhysicalPixelsPerLayoutUnit();

  // Event callbacks can synchronously change listener registrations.
  base::Vector<int32_t> signs;
  signs.reserve(targets_.size());
  for (const auto& [sign, last] : targets_) {
    signs.push_back(sign);
  }
  for (const int32_t sign : signs) {
    auto cached = targets_.find(sign);
    if (cached == targets_.end()) {
      continue;
    }
    auto& last = cached->second;
    // Event bundles own registration; a target outside the tree is skipped.
    auto target = helper->GetEventTarget(sign);
    if (target == nullptr) {
      last.reset();
      continue;
    }

    const int32_t root_id = target->RootId();
    auto [entry, inserted] = window_origins_.try_emplace(root_id);
    if (inserted) {
      entry->second = GetWindowOrigin(root_id);
      if (entry->second && !helper->EnsureEventRootOffsetToPageRoot(root_id)) {
        entry->second.reset();
      }
    }
    const auto& origin = entry->second;
    if (!origin) {
      if (root_id == kRootId) {
        window_origin_lost_ = true;
      } else {
        last.reset();
      }
      continue;
    }
    float rect[4] = {0.f, 0.f, target->Width(), target->Height()};
    if (!helper->ConvertRectFromTargetToRootTarget(rect, target, rect) ||
        !std::all_of(std::begin(rect), std::end(rect),
                     [](float value) { return std::isfinite(value); })) {
      continue;
    }
    const std::array<float, 4> window_rect = {
        (rect[0] + (*origin)[0]) * pixels_per_unit,
        (rect[1] + (*origin)[1]) * pixels_per_unit,
        (rect[2] - rect[0]) * pixels_per_unit,
        (rect[3] - rect[1]) * pixels_per_unit};
    if (last && *last == window_rect &&
        !(root_id == kRootId && page_was_detached)) {
      continue;
    }
    last = window_rect;

    helper->OffsetRect(rect,
                       helper->GetEventRootOffsetToPageRoot(root_id).data());
    auto detail = lepus::Dictionary::Create();
    detail->SetValue(kId, target->IDSelector());
    const auto& dataset = target->Dataset();
    detail->SetValue(kDataset, dataset.IsEmpty()
                                   ? lepus::Value(lepus::Dictionary::Create())
                                   : dataset);
    detail->SetValue(kLeft, rect[0] * pixels_per_unit);
    detail->SetValue(kTop, rect[1] * pixels_per_unit);
    detail->SetValue(kRight, rect[2] * pixels_per_unit);
    detail->SetValue(kBottom, rect[3] * pixels_per_unit);
    detail->SetValue(kWidth, window_rect[2]);
    detail->SetValue(kHeight, window_rect[3]);
    detail->SetValue(kWindowX, window_rect[0]);
    detail->SetValue(kWindowY, window_rect[1]);
    platform_ref_->SendEvent(
        sign, fml::MakeRefCounted<event::CustomEvent>(
                  "positionchange", lepus::Value(std::move(detail)), "detail"));
  }
}

}  // namespace lynx::tasm

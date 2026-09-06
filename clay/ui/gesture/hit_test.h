// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_GESTURE_HIT_TEST_H_
#define CLAY_UI_GESTURE_HIT_TEST_H_

#include <functional>
#include <list>
#include <map>
#include <utility>

#include "base/include/fml/memory/weak_ptr.h"
#include "clay/ui/gesture/scrollable_direction.h"
#include "clay/ui/gesture/slide_direction.h"

namespace clay {

enum class ScrollDirection;
struct PointerEvent;

class HitTestTarget {
 public:
  HitTestTarget() : hit_test_weak_factory_(this) {}

  virtual void HandleEvent(const PointerEvent& event) = 0;

  virtual bool HasDragGestureRecognizer(ScrollDirection direction) const = 0;

  // TODO(zuojinglong.9): Implement a generic method to handle additional
  // gesture recognizers.
  virtual bool HasTapGestureRecognizer() const = 0;
  virtual bool HasLongPressGestureRecognizer() const = 0;

  // TODO(zuojinglong.9): Implement a generic method to handle additional event
  // types.
  virtual bool HasTapEvent() const = 0;
  virtual bool HasLongPressEvent() const = 0;

  virtual bool ShouldBlockNativeEvent() const = 0;
  bool ShouldInterceptGesture() const { return intercept_gesture_; }
  void SetInterceptGesture(bool intercept_gesture) {
    intercept_gesture_ = intercept_gesture;
  }
  void ResetInterceptGesture() { intercept_gesture_ = false; }

  virtual bool ShouldPassEventToNative() const { return false; }

  virtual SlideDirection GetConsumeSlideEventDirection() const {
    return SlideDirection::kNone;
  }
  virtual bool ConsumeSlideEvent(float angle) { return false; }
  virtual ScrollableDirection GetScrollableDirection() const {
    return ScrollableDirection::kNone;
  }

  fml::WeakPtr<HitTestTarget> GetHitTestTargetWeakPtr() const {
    return hit_test_weak_factory_.GetWeakPtr();
  }

 protected:
  fml::WeakPtrFactory<HitTestTarget> hit_test_weak_factory_;

 private:
  bool intercept_gesture_{false};
};

class HitTestEntry {
 public:
  HitTestEntry() = default;
  // NOLINTNEXTLINE(google-explicit-constructor)
  HitTestEntry(fml::WeakPtr<HitTestTarget> target,
               bool blocks_native_event_in_area = false)
      : target_(std::move(target)),
        blocks_native_event_in_area_(blocks_native_event_in_area) {}

  explicit operator bool() const { return static_cast<bool>(target_); }
  HitTestTarget* operator->() const { return target_.operator->(); }
  HitTestTarget* get() const { return target_.get(); }
  bool BlocksNativeEventInArea() const { return blocks_native_event_in_area_; }

 private:
  fml::WeakPtr<HitTestTarget> target_;
  bool blocks_native_event_in_area_ = false;
};

using HitTestResult = std::list<HitTestEntry>;

class HitTestable {
 public:
  virtual bool HitTest(const PointerEvent& event, HitTestResult& result) = 0;
};

}  // namespace clay

#endif  // CLAY_UI_GESTURE_HIT_TEST_H_

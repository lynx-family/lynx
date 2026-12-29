// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_HANDLER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_HANDLER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/renderer/dom/fragment/event/platform_event_target.h"

namespace lynx {

namespace event {
class TouchEvent;
struct TouchEventState;
}  // namespace event

namespace tasm {

class PlatformInputEvent;
class PlatformPointerEvent;
class NativePaintingCtxPlatformRef;

// Ordinary and exclusive raw input share pointer tracking and spatial
// selection. An exclusive receiver owns gesture recognition and feedback for
// its sequence.
class PlatformEventHandler {
 public:
  using PointerHitTargets = base::InlineVector<
      std::pair<int32_t, PlatformEventTarget::HitTestTargets>, 1>;

  class PlatformEventTargetDetail {
   public:
    PlatformEventTargetDetail(int32_t target_sign, float down_point[2]);

    void GetPrePoint(float pre_point[2]) const;
    bool UpdatePoint(const float point[2]);
    bool IsStationary() const { return stationary_; }
    int32_t TargetSign() const { return target_sign_; }

   private:
    int32_t target_sign_;
    float pre_point_[2];
    bool stationary_{false};
  };

  struct Config {
    void SetTapSlop(const std::string& tap_slop, float layouts_unit_per_px);

    float tap_slop{50.f};
    bool has_pointer_pseudo{false};
    bool raw_input_enabled{false};
    bool multi_touch_enabled{false};
  };

  PlatformEventHandler(NativePaintingCtxPlatformRef* platform_ref,
                       int32_t root_id, const Config& config)
      : platform_ref_(platform_ref),
        target_tree_sign_(root_id),
        config_(config) {}

  bool OnInputEvent(int int_event_data[], float float_event_data[],
                    int64_t time_stamp);

  void CancelPointerSequence();
  // Hit-tests and caches behavior for the next pointer-down sequence.
  uint32_t HitTestAndCacheEventBehavior(
      float root_point[2], const PlatformEventThroughConfig& config);
  void OnTap(bool allow_tap = true);
  void OnLongPress();

  bool EventThrough();
  int32_t FirstTargetSign() const { return first_target_sign_; }
  int32_t FirstRendererHostSign() const { return first_renderer_host_sign_; }
  uint32_t EventBehavior() const {
    return config_.raw_input_enabled ? kEventBehaviorRawInputExclusive
                                     : event_behavior_;
  }
  const std::vector<float>& ConsumeSlideEventAngles() const {
    return consume_slide_event_angles_;
  }
  bool CanRespondFocus();

 private:
  std::array<float, 2> GetClientOrigin() const;
  uint32_t ResolveEventBehavior(
      const fml::RefPtr<PlatformEventTarget>& target_tree,
      const fml::RefPtr<PlatformEventTarget>& hit_target, float root_point[2],
      const PlatformEventThroughConfig& config);
  void InitPointerEnv(PlatformPointerEvent& event);
  void ResetPointerEnv(PlatformPointerEvent& event);
  bool HasScrollContainerScrolledForTap();

  void OnPointerDown();
  bool OnPointerMove(PlatformPointerEvent& event);

  void HandlePointerDown(PlatformPointerEvent& event);
  void HandlePointerMove(PlatformPointerEvent& event);
  void HandlePointerUp(PlatformPointerEvent& event);
  void HandlePointerCancel(PlatformPointerEvent& event);
  void DispatchPointerEvent(const std::string& name,
                            const PlatformPointerEvent& source_event);
  const std::shared_ptr<event::TouchEventState>& GetEventRootState();
  void SendTouchEvent(int32_t recipient, fml::RefPtr<event::TouchEvent> event);
  fml::RefPtr<event::TouchEvent> CreateRawTouchEvent(
      const std::string& event_name, const lepus::Value& target_touches,
      const PlatformPointerEvent& source_event,
      const std::array<float, 2>& page_origin);
  lepus::Value CreatePointerHitPaths() const;
  void DispatchSingleTouchEvent(const std::string& name, float root_point[2]);
  fml::RefPtr<PlatformEventTarget> GetTargetTree() const;
  fml::RefPtr<PlatformEventTarget> GetEventTarget(int32_t sign) const;
  fml::RefPtr<PlatformEventTarget> FindTarget(
      float pointer_x, float pointer_y,
      PlatformEventTarget::HitTestTargets* hit_targets = nullptr);
  bool CanRespondTap(fml::RefPtr<PlatformEventTarget> target);
  bool CanDispatchRecognizedGesture();
  void DeactivatePseudoStatus();
  bool IsPointerMoveOutside(fml::RefPtr<PlatformEventTarget> target);
  void GetTargetPoint(fml::RefPtr<PlatformEventTarget> target,
                      float target_point[2], float page_point[2]);
  std::array<float, 2> AddTargetPointerMap(lepus::Value& target_pointer_map,
                                           const PlatformPointerEvent& event);

  // owned by NativePaintingCtxPlatformRef
  NativePaintingCtxPlatformRef* platform_ref_{nullptr};

  // Keep signs across events because rebuilding replaces the target objects.
  const int32_t target_tree_sign_;
  const Config& config_;
  std::shared_ptr<event::TouchEventState> event_root_state_;
  int32_t first_target_sign_{-1};
  // Preserve the response chains established on pointer down.
  std::vector<int32_t> active_target_chain_;
  std::vector<int32_t> click_target_chain_;
  std::unordered_map<int, PlatformEventTargetDetail> target_pointer_map_;
  // Metadata belongs to the current event, not the retained pointer sequence.
  PointerHitTargets pointer_hit_targets_;
  bool starts_pointer_sequence_{false};
  // Reusing a lifted contact's ID must not revive its gesture state.
  int32_t active_first_pointer_id_{-1};
  int32_t gesture_pointer_id_{-1};
  std::unordered_map<int32_t, std::array<float, 2>> scroll_offset_for_tap_;
  int32_t first_renderer_host_sign_{-1};
  uint32_t event_behavior_{kEventBehaviorNone};
  // The hit target's consume-slide-event angles, captured at hit test/DOWN.
  std::vector<float> consume_slide_event_angles_;
  bool has_pending_behavior_{false};
  bool first_pointer_moved_{false};
  bool first_pointer_outside_{false};
  float first_pointer_down_point_[2]{0.f};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_HANDLER_H_

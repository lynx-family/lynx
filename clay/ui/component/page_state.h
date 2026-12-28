// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMPONENT_PAGE_STATE_H_
#define CLAY_UI_COMPONENT_PAGE_STATE_H_

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/fml/memory/weak_ptr.h"
#include "clay/gfx/animation/keyframe_set.h"
#include "clay/gfx/style/color.h"
#include "clay/public/event_delegate.h"
#include "clay/public/ui_component_delegate.h"
#include "clay/ui/common/value_utils.h"
#include "clay/ui/component/css_property.h"

namespace clay {

class BaseView;
class PipelineTimingDelegate;

class PageState {
 public:
  struct Config {
    bool enable_multi_touch = true;
    bool align_mouse_event_with_w3c = false;
    bool enable_pointer_events = false;
    bool enable_mouse_drag_scroll = true;
    int exposure_frequency = 20;
    bool exposure_ui_margin_enabled = false;
    float tap_slop = 0;
    uint64_t long_press_duration = 0;
    bool enable_event_through = false;
    bool enable_accessibility_element = false;
  };

  virtual ~PageState() = default;

  const Config& GetPageConfig() const { return page_config_; }
  bool AlignMouseEventWithW3C() const {
    return page_config_.align_mouse_event_with_w3c;
  }
  void SetAlignMouseEventWithW3C(bool aligned) {
    page_config_.align_mouse_event_with_w3c = aligned;
  }
  void SetEnableMultiTouch(bool enabled) {
    page_config_.enable_multi_touch = enabled;
  }
  virtual void SetEnablePointerEvents(bool enabled) {
    page_config_.enable_pointer_events = enabled;
  }
  bool EnableMouseDragScroll() const {
    return page_config_.enable_mouse_drag_scroll;
  }
  void SetEnableMouseDragScroll(bool enabled) {
    page_config_.enable_mouse_drag_scroll = enabled;
  }
  virtual void SetExposureProps(int freq, bool exposure_ui_margin_enabled);
  virtual void SetTapSlop(float slop) { page_config_.tap_slop = slop; }
  virtual void SetLongPressDuration(uint64_t duration) {
    page_config_.long_press_duration = duration;
  }
  virtual void SetEnableEventThrough(bool enabled) {
    page_config_.enable_event_through = enabled;
  }
  virtual void SetPageEnableAccessibilityElement(bool enabled) {
    page_config_.enable_accessibility_element = enabled;
  }

  void SetEventDelegate(EventDelegate* delegate) { event_delegate_ = delegate; }
  EventDelegate* GetEventDelegate() const { return event_delegate_; }
  void SetUIComponentDelegate(UIComponentDelegate* delegate) {
    ui_component_delegate_ = delegate;
  }
  UIComponentDelegate* GetUIComponentDelegate() {
    return ui_component_delegate_;
  }
  void SetPipelineTimingDelegate(
      std::shared_ptr<PipelineTimingDelegate> delegate) {
    pipeline_timing_delegate_ = std::move(delegate);
  }
  const std::shared_ptr<PipelineTimingDelegate>& GetPipelineTimingDelegate()
      const {
    return pipeline_timing_delegate_;
  }

  template <typename Keys = std::initializer_list<std::string_view>,
            typename... Args>
  void SendEvent(int id, const char* event_name, const Keys& keys,
                 Args&&... args) const {
    SendCustomEvent(id, event_name, CreateClayMap(keys, args...));
  }

  void SendCustomEvent(int id, const char* event_name, clay::Value::Map params,
                       const EventDispatchOptions& options = {}) const {
    if (event_delegate_) {
      event_delegate_->OnSendCustomEventWithOptions(id, event_name,
                                                    std::move(params), options);
    }
  }

  void AddGlobalExposureEvent(bool exposure, clay::Value::Map params,
                              BaseView* view);
  void SendGlobalExposureEvent();
  void ClearExposureEvents();
  void TriggerFirstPaintCallback();
  void ResetFirstPaint() { first_paint_ = false; }

  void SetDefaultBackgroundColor(const Color& color) {
    default_background_color_ = color;
  }
  const std::optional<Color>& GetDefaultBackgroundColor() const {
    return default_background_color_;
  }

  void SetKeyframesData(const Value& keyframes_value);
  void RemoveKeyframe(const std::string& animation_name);
  const KeyframesMap* GetKeyframesMap(const std::string& animation_name) const;

  bool IsRasterAnimationEnabled() const {
    if (ui_component_delegate_) {
      return ui_component_delegate_->OnEnableRasterAnimation();
    }
    return raster_animation_enabled_;
  }

  // The current switch of ui and raster animation is normally set by Lynx.
  // For the purpose of local test, add a interface to enable raster
  // animation.
  void SetRasterAnimationEnabled(bool value) {
    raster_animation_enabled_ = value;
  }

  uint8_t DefaultOverflow() const { return default_overflow_; }
  void SetDefaultOverflow(uint8_t overflow) { default_overflow_ = overflow; }
  void SetInterceptBackKeyOnce(bool intercept) {
    intercept_back_key_once_ = intercept;
  }
  bool ShouldInterceptBackKeyOnce() const { return intercept_back_key_once_; }
  void SetDefaultFocusRingEnabled(bool enabled) {
    default_focus_ring_enable_ = enabled;
  }
  bool DefaultFocusRingEnabled() const { return default_focus_ring_enable_; }

  void EnqueueUIMethodTask(std::function<void()> task) {
    ui_method_tasks_.emplace_back(std::move(task));
  }
  bool HasUIMethodTasks() const { return !ui_method_tasks_.empty(); }
  std::vector<std::function<void()>> TakeUIMethodTasks() {
    return std::move(ui_method_tasks_);
  }

 private:
  struct ExposureBatch {
    clay::Value::Array events;
    std::vector<fml::WeakPtr<BaseView>> owners;
    void Clear();
    clay::Value TakeEvents();
  };
  ExposureBatch exposure_batch_;
  ExposureBatch disexposure_batch_;

  EventDelegate* event_delegate_ = nullptr;
  UIComponentDelegate* ui_component_delegate_ = nullptr;
  std::shared_ptr<PipelineTimingDelegate> pipeline_timing_delegate_;
  std::vector<std::function<void()>> ui_method_tasks_;
  Config page_config_;
  bool first_paint_ = false;
  bool intercept_back_key_once_ = false;
  bool default_focus_ring_enable_ = false;
  std::optional<Color> default_background_color_;
  KeyframesMapData keyframes_data_;
  bool raster_animation_enabled_ = true;
  uint8_t default_overflow_ = CSSProperty::OVERFLOW_XY;
};

}  // namespace clay
#endif  // CLAY_UI_COMPONENT_PAGE_STATE_H_

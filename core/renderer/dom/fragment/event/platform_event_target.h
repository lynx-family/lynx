// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_H_

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/auto_create_optional.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/no_destructor.h"
#include "base/include/vector.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/event/platform_event_target_exposure.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "gfx/geometry/matrix44.h"

namespace lynx {
namespace tasm {

class PlatformEventTargetHelper;

class LynxEventTargetSnapshot {
 public:
  virtual ~LynxEventTargetSnapshot() = default;
};

enum class LynxEventPropStatus {
  kUndefined,
  kDisable,
  kEnable,
};

struct PlatformEventThroughConfig {
  bool enable_event_through{false};
  bool enable_event_through_inherit_from_page{false};
};

// Shared bit layout for the Android and Darwin event behavior bridges.
enum PlatformEventBehavior : uint32_t {
  kEventBehaviorNone = 0,
  kEventBehaviorIgnoreFocus = 1 << 0,
  kEventBehaviorEventThrough = 1 << 1,
  kEventBehaviorBlockNativeEvent = 1 << 2,
  kEventBehaviorEnableSimultaneousTouch = 1 << 3,
  kEventBehaviorHasConsumeSlideEvent = 1 << 4,
  kEventBehaviorRawInputExclusive = 1 << 5,
};

enum class LynxPointerEventsValue {
  kAuto,
  kNone,
  // add new type before kUnset
  kUnset,
};

enum class LynxPseudoStatus {
  kNone = 0,
  kHover = 1,
  kHoverTransition = 1 << 1,
  kActive = 1 << 3,
  kActiveTransition = 1 << 4,
  kFocus = 1 << 6,
  kFocusTransition = 1 << 7,
  kAll = ~0,
};

class PlatformEventTarget
    : public fml::RefCountedThreadSafeStorage,
      public fml::EnableWeakFromThis<PlatformEventTarget> {
  using ChildrenTargetVec =
      base::InlineVector<fml::RefPtr<PlatformEventTarget>, 4>;

 public:
  using HitTestTargets = base::InlineVector<int32_t, 1>;
  using LynxEventTargetSnapshotFactory =
      std::function<std::unique_ptr<LynxEventTargetSnapshot>(
          const PlatformEventTarget&, const LynxEventTargetSnapshot*)>;

  struct EventRegionSizeValue {
    // Layout coordinates match native pointer coordinates: physical pixels on
    // Android, points on iOS, and vp on Harmony. They are not always physical
    // px.
    enum class Type {
      kCssPx,         // Logical CSS pixels.
      kPercentage,    // A fraction of the target width or height.
      kPhysicalPx,    // Physical pixels, before normalization.
      kRpx,           // Responsive pixels, based on 1/750 of the screen width.
      kPlatformUnit,  // Unitless input, already in layout coordinates.
      kLayoutUnit,    // Normalized coordinates; no further scaling is needed.
    };

    Type type{Type::kCssPx};
    float value{0.f};
  };
  using EventRegion = std::array<EventRegionSizeValue, 4>;

  struct HitTestRegion {
    float left{0.f};
    float top{0.f};
    float right{0.f};
    float bottom{0.f};
  };

  PlatformEventTarget(PlatformEventTargetHelper* target_helper, int32_t root_id,
                      int32_t sign, float left, float top, float width,
                      float height)
      : root_id_(root_id),
        sign_(sign),
        left_(left),
        top_(top),
        width_(width),
        height_(height),
        target_helper_(target_helper) {}
  void ReleaseSelf() const override { delete this; }
  // because the target may be reconstructed, we need to check if the current
  // parent is the target with sign.
  bool operator==(const PlatformEventTarget& other) const {
    return sign_ == other.sign_;
  }
  bool operator!=(const PlatformEventTarget& other) const {
    return !(*this == other);
  }

  int32_t RootId() const { return root_id_; }
  int32_t Sign() const { return sign_; }
  int32_t RendererHostSign() const { return renderer_host_sign_; }
  float Left() const { return PlatformPosition(0, left_); }
  float Top() const { return PlatformPosition(1, top_); }
  // Use untransformed native host bounds when published, otherwise layout
  // bounds.
  // TODO: Align non-FLR geometry queries and percentage event regions with
  // native view bounds when they differ from layout bounds.
  float Width() const;
  float Height() const;
  PlatformRendererType GetPlatformRendererType() const {
    return platform_renderer_type_;
  }
  std::optional<int32_t> SiblingOrder() const;
  bool IsScrollContainer() const { return is_scroll_container_; }
  void SetPlatformRenderer(fml::WeakPtr<PlatformRenderer> renderer) {
    platform_renderer_ = std::move(renderer);
  }
  float ScrollOffsetX();
  float ScrollOffsetY();
  void RefreshScrollOffset();
  float OffsetXForCalcPosition() const { return offset_x_for_calc_position_; }
  float OffsetYForCalcPosition() const { return offset_y_for_calc_position_; }
  bool IsVisible() const {
    const auto* state = PublishedPlatformState();
    return !state || state->is_on_tree.value_or(true);
  }
  bool IsOverlayContent() const { return false; }
  LynxEventPropStatus EnableExposureUIClip() const {
    return enable_exposure_ui_clip_;
  }
  bool OverflowX() const { return overflow_x_; }
  bool OverflowY() const { return overflow_y_; }
  bool IsLayoutOnly() const { return is_layout_only_; }
  const gfx::Matrix44* Transform() const;
  bool IsRoot() const { return sign_ == root_id_; }
  bool IsPageRoot() const { return IsRoot() && root_id_ == kRootId; }
  bool HasBuiltinEvent(PlatformEventName name) const {
    return (builtin_event_mask_ & name) != 0;
  }
  PlatformEventMask BuiltinEventMask() const { return builtin_event_mask_; }
  const base::Vector<base::String>* OtherEventNames() const {
    return lynx_event_target_data_
               ? lynx_event_target_data_->other_event_names.get()
               : nullptr;
  }
  const LynxEventTargetSnapshot& GetOrCreateLynxEventTargetSnapshot(
      const LynxEventTargetSnapshotFactory& create_snapshot);
  bool UserInteractionEnabled() const { return user_interaction_enabled_; }
  float ExposureScreenMarginLeft() const {
    return exposure_screen_margin_left_;
  }
  float ExposureScreenMarginRight() const {
    return exposure_screen_margin_right_;
  }
  float ExposureScreenMarginTop() const { return exposure_screen_margin_top_; }
  float ExposureScreenMarginBottom() const {
    return exposure_screen_margin_bottom_;
  }
  float ExposureUIMarginLeft() const { return exposure_ui_margin_left_; }
  float ExposureUIMarginRight() const { return exposure_ui_margin_right_; }
  float ExposureUIMarginTop() const { return exposure_ui_margin_top_; }
  float ExposureUIMarginBottom() const { return exposure_ui_margin_bottom_; }
  float ExposureAreaRatio() const { return exposure_area_ratio_; }
  const std::string& IDSelector() const {
    return GetOptionalValueOrDefault(id_selector_);
  }
  const std::string& ExposureId() const {
    return GetOptionalValueOrDefault(exposure_id_);
  }
  const std::string& ExposureScene() const {
    return GetOptionalValueOrDefault(exposure_scene_);
  }
  const lepus::Value& Dataset() const {
    return GetOptionalValueOrDefault(dataset_);
  }

  void GetExposureTargetRect(float rect[4]) const;
  void GetExposureWindowRect(float rect[4]) const;

  fml::RefPtr<PlatformEventTarget> ParentTarget() const {
    return parent_ ? fml::RefPtr<PlatformEventTarget>(parent_.get()) : nullptr;
  }
  void SetParentTarget(fml::RefPtr<PlatformEventTarget> parent) {
    parent_ =
        parent ? parent->WeakFromThis() : fml::WeakPtr<PlatformEventTarget>();
  }
  const ChildrenTargetVec& ChildrenTargets() const {
    return GetOptionalValueOrDefault(children_);
  }
  void AddChildTarget(fml::RefPtr<PlatformEventTarget> child) {
    if (child == nullptr) {
      return;
    }
    children_->push_back(child);
    child->SetParentTarget(fml::RefPtr<PlatformEventTarget>(this));
  }
  enum class HitTestMode { kDefault, kRegisteredTargets };
  // Optional leaf collection does not change selection. Registered targets
  // opt into minimum target sizes and sibling sharing on the same traversal.
  fml::RefPtr<PlatformEventTarget> HitTest(
      float point[2], HitTestMode mode = HitTestMode::kDefault,
      HitTestTargets* targets = nullptr);
  void SetMinimumTouchTargetSize(float size_px) {
    minimum_touch_target_px_ = size_px;
  }
  void SetShareTouchTarget(bool share) { share_touch_target_ = share; }
  bool ShouldHitTest() const;
  bool GetPointInTarget(float target_point[2],
                        fml::RefPtr<PlatformEventTarget> parent_target,
                        float point[2]);
  bool ContainsPoint(float point[2], HitTestMode mode = HitTestMode::kDefault);
  bool IsVisibleForExposure(
      std::unordered_map<int32_t, CommonAncestorRect>& common_ancestor_rect_map,
      float root_view_origin_on_screen[2], const float window_rect[4]) const;
  void OnResponseChain();
  void OffResponseChain();
  bool IsOnResponseChain() const;

  bool TouchPseudoPropagation() const;

  bool EventThrough(float point[2],
                    const PlatformEventThroughConfig& config = {}) const;
  bool IgnoreFocus() const;
  bool EnableSimultaneousTouch() const { return enable_simultaneous_touch_; }
  LynxPointerEventsValue PointerEvents() const;
  bool BlockNativeEvent(float point[2]) const;
  const std::vector<std::array<float, 2>>& ConsumeSlideEventAngles() const {
    return GetOptionalValueOrDefault(consume_slide_event_angles_);
  }
  bool ConsumeSlideEvent(float angle) const;
  const EventRegion& HitSlop() const {
    return GetOptionalValueOrDefault(hit_slop_);
  }
  void SetHitSlop(EventRegion hit_slop);
  void ResetHitSlop() { hit_slop_.reset(); }

  void SetEventNames(PlatformEventMask builtin_event_mask,
                     PlatformOtherEventNames other_event_names = {}) {
    builtin_event_mask_ = builtin_event_mask;
    if (lynx_event_target_data_ || other_event_names) {
      lynx_event_target_data_->other_event_names = std::move(other_event_names);
    }
  }

  void SetUserInteractionEnabled(bool enabled) {
    user_interaction_enabled_ = enabled;
  }
  void SetExposureScreenMarginLeft(float value) {
    exposure_screen_margin_left_ = value;
  }
  void SetExposureScreenMarginRight(float value) {
    exposure_screen_margin_right_ = value;
  }
  void SetExposureScreenMarginTop(float value) {
    exposure_screen_margin_top_ = value;
  }
  void SetExposureScreenMarginBottom(float value) {
    exposure_screen_margin_bottom_ = value;
  }
  void SetExposureUIMarginLeft(float value) {
    exposure_ui_margin_left_ = value;
  }
  void SetExposureUIMarginRight(float value) {
    exposure_ui_margin_right_ = value;
  }
  void SetExposureUIMarginTop(float value) { exposure_ui_margin_top_ = value; }
  void SetExposureUIMarginBottom(float value) {
    exposure_ui_margin_bottom_ = value;
  }
  void SetExposureArea(float value) { exposure_area_ratio_ = value; }
  void SetEnableExposureUIClip(LynxEventPropStatus value) {
    enable_exposure_ui_clip_ = value;
  }
  void SetIDSelector(std::string value) {
    if (value.empty()) {
      id_selector_.reset();
      return;
    }
    *id_selector_ = std::move(value);
  }
  void SetExposureId(std::string value) {
    if (value.empty()) {
      exposure_id_.reset();
      return;
    }
    *exposure_id_ = std::move(value);
  }
  void SetExposureScene(std::string value) {
    if (value.empty()) {
      exposure_scene_.reset();
      return;
    }
    *exposure_scene_ = std::move(value);
  }
  void SetDataset(lepus::Value dataset) {
    if (dataset.IsNil()) {
      dataset_.reset();
      return;
    }
    *dataset_ = std::move(dataset);
  }
  void SetPlatformRendererType(PlatformRendererType type) {
    platform_renderer_type_ = type;
  }
  void SetRendererHostSign(int32_t sign) { renderer_host_sign_ = sign; }
  void SetScrollContainer(bool is_scroll_container) {
    is_scroll_container_ = is_scroll_container;
  }
  void SetOverflow(bool overflow_x, bool overflow_y) {
    overflow_x_ = overflow_x;
    overflow_y_ = overflow_y;
  }
  void SetLayoutOnly(bool is_layout_only) { is_layout_only_ = is_layout_only; }
  void SetTransform(const float transform[16]);
  void SetEventThrough(LynxEventPropStatus value) { event_through_ = value; }
  void SetEventThroughActiveRegions(std::vector<EventRegion> regions);
  void SetEventsPassThrough(LynxEventPropStatus value) {
    events_pass_through_ = value;
  }
  void SetIgnoreFocus(LynxEventPropStatus value) { ignore_focus_ = value; }
  void SetTouchPseudoPropagation(bool value) {
    touch_pseudo_propagation_ = value;
  }
  void SetBlockNativeEvent(bool value) { block_native_event_ = value; }
  void SetBlockNativeEventAreas(std::vector<EventRegion> areas);
  void SetEnableSimultaneousTouch(bool value) {
    enable_simultaneous_touch_ = value;
  }
  void SetPointerEvents(LynxPointerEventsValue value) {
    pointer_events_ = value;
  }
  void SetConsumeSlideEventAngles(std::vector<std::array<float, 2>> angles) {
    if (angles.empty()) {
      consume_slide_event_angles_.reset();
      return;
    }
    *consume_slide_event_angles_ = std::move(angles);
  }
  void AddHitTestRegion(HitTestRegion region) {
    hit_test_regions_->push_back(std::move(region));
  }

 private:
  struct HitTestResult {
    base::InlineVector<fml::RefPtr<PlatformEventTarget>, 1> targets;
    float distance{0.f};
    bool direct{false};
    bool share{false};
  };
  HitTestResult HitTestInternal(float point[2], HitTestMode mode,
                                bool visit_children);
  float DistanceToTouchTarget(const float point[2]) const;

  template <typename T>
  static const T& GetOptionalValueOrDefault(
      const base::auto_create_optional<T>& value) {
    if (value) {
      return *value;
    }
    static const base::NoDestructor<T> empty;
    return *empty;
  }

  void UpdateScrollOffsetIfNeeded();
  void NormalizeEventRegionUnits(EventRegion* regions, size_t region_count);
  bool EventThroughInternal(float point[2],
                            const PlatformEventThroughConfig& config) const;
  bool HitEventRegions(const std::vector<EventRegion>& regions,
                       float point[2]) const;
  float ConvertEventRegionSizeValue(const EventRegionSizeValue& value,
                                    bool is_horizontal) const;

  void GetOrUpdateTargetScreenRect(
      std::unordered_map<int32_t, CommonAncestorRect>& common_ancestor_rect_map,
      const fml::RefPtr<PlatformEventTarget>& target, float out_rect[4],
      float root_view_origin_on_screen[2]) const;

  const PlatformRendererState* PublishedPlatformState() const;
  float PlatformPosition(int axis, float layout_position) const;

  fml::WeakPtr<PlatformRenderer> platform_renderer_;

  // target props
  int32_t root_id_;
  int32_t sign_;
  int32_t renderer_host_sign_{-1};
  float left_{0.f};
  float top_{0.f};
  float width_{0.f};
  float height_{0.f};
  PlatformRendererType platform_renderer_type_{PlatformRendererType::kUnknown};
  bool is_scroll_container_{false};
  bool overflow_x_{false};
  bool overflow_y_{false};
  bool is_layout_only_{false};
  base::auto_create_optional<gfx::Matrix44> transform_;
  bool scroll_offset_updated_{false};
  float scroll_offset_x_{0.f};
  float scroll_offset_y_{0.f};
  float offset_x_for_calc_position_{0.f};
  float offset_y_for_calc_position_{0.f};
  PlatformEventMask builtin_event_mask_{0};
  struct LynxEventTargetData {
    PlatformOtherEventNames other_event_names;
    std::unique_ptr<LynxEventTargetSnapshot> snapshot;
  };
  base::auto_create_optional<LynxEventTargetData> lynx_event_target_data_;
  bool user_interaction_enabled_{true};
  float exposure_screen_margin_left_{0.f};
  float exposure_screen_margin_right_{0.f};
  float exposure_screen_margin_top_{0.f};
  float exposure_screen_margin_bottom_{0.f};
  float exposure_ui_margin_left_{0.f};
  float exposure_ui_margin_right_{0.f};
  float exposure_ui_margin_top_{0.f};
  float exposure_ui_margin_bottom_{0.f};
  float exposure_area_ratio_{0.f};
  LynxEventPropStatus enable_exposure_ui_clip_{LynxEventPropStatus::kUndefined};
  LynxEventPropStatus event_through_{LynxEventPropStatus::kUndefined};
  LynxEventPropStatus events_pass_through_{LynxEventPropStatus::kUndefined};
  LynxEventPropStatus ignore_focus_{LynxEventPropStatus::kUndefined};
  bool touch_pseudo_propagation_{true};
  base::auto_create_optional<std::vector<EventRegion>>
      event_through_active_regions_;
  bool block_native_event_{false};
  bool enable_simultaneous_touch_{false};
  LynxPointerEventsValue pointer_events_{LynxPointerEventsValue::kUnset};
  // left, top, right, bottom
  base::auto_create_optional<EventRegion> hit_slop_;
  base::auto_create_optional<std::vector<std::array<float, 2>>>
      consume_slide_event_angles_;
  base::auto_create_optional<std::vector<EventRegion>>
      block_native_event_areas_;
  base::auto_create_optional<base::Vector<HitTestRegion>> hit_test_regions_;
  base::auto_create_optional<std::string> id_selector_;
  base::auto_create_optional<std::string> exposure_id_;
  base::auto_create_optional<std::string> exposure_scene_;
  base::auto_create_optional<lepus::Value> dataset_;
  // A negative size leaves this Element out of registered-target hit testing.
  float minimum_touch_target_px_{-1.f};
  bool share_touch_target_{false};

  // event/expose target tree
  fml::WeakPtr<PlatformEventTarget> parent_;
  base::auto_create_optional<ChildrenTargetVec> children_;
  PlatformEventTargetHelper* target_helper_{nullptr};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_H_

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMPONENT_NATIVE_VIEW_H_
#define CLAY_UI_COMPONENT_NATIVE_VIEW_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "clay/gfx/geometry/float_point.h"
#include "clay/gfx/geometry/float_size.h"
#include "clay/gfx/rendering_backend.h"
#include "clay/public/value.h"
#include "clay/ui/common/measure_constraint.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/view_tree_observer.h"
#if OS_HARMONY
#include "clay/ui/gesture/platform_view_gesture_recognizer.h"
#endif
#include "clay/ui/platform/native_view_service.h"

namespace clay {

class NativeView : public WithTypeInfo<NativeView, BaseView>,
                   public OnPaintingListener {
 public:
  NativeView(int id, std::string tag, PageView* page_view);
  ~NativeView() override = default;

  void OnPainting() override;
  void OnAttachToTree() override;
  void OnDetachFromTree() override;
  void OnLayoutFinish();
  void OnNodeReady() override;
  // A snapshot-only view and its descendants must never intercept input.
  void ExcludeFromHitTesting() { exclude_from_hit_testing_ = true; }
  bool HitTest(const PointerEvent& event, HitTestResult& result) override;
  BaseView* GetTopViewToAcceptEvent(const FloatPoint& position,
                                    FloatPoint* relative_position,
                                    int platform_try_hit_id = -1) override;
  void SetPaddings(float padding_left, float padding_top, float padding_right,
                   float padding_bottom) override;
  void SendMotionEvent(const PointerEvent& point_event,
                       const FloatPoint& transformed_postion);
  void SetAttribute(const char* attr, const clay::Value& value) override;
  void DidUpdateAttributes() override;
  void HandleEvent(const PointerEvent& event) override;

  // Invoke platform view's platform method
  void InvokePlatformMethod(const std::string& method_name,
                            clay::Value::Map args,
                            const LynxUIMethodCallback& callback);
  FloatRect bounds() const { return bounds_; }
  bool IsNativeViewAvailable() const { return is_available_; }
  bool IsScrollEnabled() const { return is_scroll_enabled_; }

  MeasureResult Measure(const MeasureConstraint& constraint);
  void MarkLayoutDirty();

  using RasterSnapshotCallback =
      std::function<void(GrDataPtr, int32_t, int32_t, bool)>;
  void RequestSubtreeRasterSnapshot(float scale,
                                    RasterSnapshotCallback callback);

  void MarkAsEditing();
  void OnInsert(int parent_id, int index);
  void UpdateTouchDispatchState(bool handled, int action);
#if OS_HARMONY
  bool HasPendingPlatformGesture(int pointer_id) const;
  bool UpdatePlatformGestureDecision(int pointer_id,
                                     GestureDisposition disposition);
#endif
  NativeViewCompositionPreference GetCompositionPreference() const {
    return composition_preference_;
  }

 private:
  void OnDestroy() override;
  void FocusHasChanged(bool focused, bool is_leaf) override;
  void Invalidate() override;
  void ResignFirstResponder();

  void ApplyUpdateChanged();
  void BindExternalTexture(fml::RefPtr<SharedImageSink> image_sink);
#if OS_IOS
  bool ShouldDeferFocusAttribute(const char* attr) const;
  void CancelPendingPlatformFocus();
  void DeferPlatformFocus();
  void SchedulePendingPlatformFocus();
  void FlushPlatformFocus();
#endif
  bool ShouldIgnoreForTouchHitTest(int platform_try_hit_id = -1) const;

  Puppet<Owner::kUI, std::unique_ptr<NativeViewPlugin>> native_view_plugin_;
  // Cache all attributes which need to be updated
  // then apply these to platform view if needed.
  clay::Value::Map staging_attrs_;

  std::optional<int64_t> tex_id_;
  FloatRect bounds_;
  float device_pixel_ratio_ = 1.0;
  bool is_scroll_enabled_;
#if OS_HARMONY
  std::unique_ptr<PlatformViewGestureRecognizer> platform_gesture_recognizer_;
#endif
  bool is_editing_ = false;
  bool is_available_ = false;
  bool ignore_for_touch_hit_test_ = false;
  bool exclude_from_hit_testing_ = false;
#if OS_IOS
  bool has_layout_finished_ = false;
  // Pending platform focus is kept outside staging_attrs_ until it can be
  // forwarded without overlapping a layout transition.
  bool pending_platform_focus_ = false;
  bool platform_focus_scheduled_ = false;
#endif
  NativeViewCompositionPreference composition_preference_ =
      NativeViewCompositionPreference::kAuto;
};
}  // namespace clay

#endif  // CLAY_UI_COMPONENT_NATIVE_VIEW_H_

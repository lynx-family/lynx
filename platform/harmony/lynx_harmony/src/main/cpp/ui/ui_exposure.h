// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_EXPOSURE_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_EXPOSURE_H_

#include <array>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "core/value_wrapper/value_impl_lepus.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/ui_observer_callback.h"

namespace lynx {
namespace tasm {
namespace harmony {
class UIObserver;
class UIOwner;
class UIBase;

class UIExposure : public UIObserverCallback,
                   public std::enable_shared_from_this<UIExposure> {
 public:
  struct CommonAncestorUIRect {
    int ui_count{0};
    bool ui_rect_updated{false};
    float ui_rect[4] = {0};
  };

  class UIExposureDetail {
   public:
    UIExposureDetail() = default;
    UIExposureDetail(int ui_id, std::string unique_id, std::string exposure_id,
                     std::string exposure_scene, lepus::Value extra_data,
                     bool is_custom_event);
    UIExposureDetail(const UIExposureDetail& registration,
                     const lepus::Value& dataset);

    int ID() const;
    bool IsCustomEvent() const;
    lepus::Value ExposedParams() const;
    bool operator==(const UIExposureDetail& other) const;
    bool operator!=(const UIExposureDetail& other) const;
    bool operator<(const UIExposureDetail& other) const;

   private:
    int ui_id_;
    std::string unique_id_;
    std::string exposure_id_;
    std::string exposure_scene_;
    lepus::Value extra_data_;
    lepus::Value dataset_;
    bool is_custom_event_{false};
  };

  UIExposure(UIObserver* ui_observer, UIOwner* ui_owner);
  virtual ~UIExposure() = default;

  void RegisterExposureCheckCallBack();
  void UnregisterExposureCheckCallBack();
  void AddUIToExposedMap(UIBase* ui, std::string unique_id,
                         lepus::Value extra_data, bool is_custom_event);
  void RemoveUIFromExposedMap(UIBase* ui, std::string unique_id);
  void RefreshUIInExposedMap(UIBase* ui, std::string unique_id);
  void StopExposure(const lepus::Value& options);
  void ResumeExposure();
  void OnRootAttachedToViewTree();
  void OnRootDetachedFromViewTree();
  void SetObserverFrameRate(const lepus::Value& options);
  void ExecExposureCheck(bool only_if_bounds_changed = false);
  void PostTask() override;
  void CheckOnUIThread();

 private:
  enum ExposurePauseReason : uint8_t {
    kRootDetached = 1 << 0,
    kStoppedByAPI = 1 << 1,
  };

  void SendEvent(const std::set<UIExposureDetail>& ui_set,
                 const std::string& event_name) const;
  void ScheduleUIExposureCheck();
  void UpdateExposureCheckScheduling(bool request_check);
  void SetExposurePaused(ExposurePauseReason reason, bool paused);
  bool CanRunExposureCheck() const;
  void AddCommonAncestorUI(UIBase* ui);
  void RemoveCommonAncestorUI(UIBase* ui);
  void ResetCommonAncestorUIRect();

  UIOwner* ui_owner_{nullptr};
  UIObserver* ui_observer_{nullptr};
  std::unordered_map<std::string, UIExposureDetail> exposed_ui_map_;
  std::unordered_set<std::string> force_refresh_exposure_keys_;
  std::unordered_map<int, CommonAncestorUIRect> common_ancestor_ui_rect_map_;
  std::set<UIExposureDetail> ui_visible_before_;
  int time_interval_for_exposure_check_{50};
  long long last_lynxview_check_time_{0};
  int time_interval_for_lynxview_check_{50};
  int64_t last_full_check_time_{0};
  std::array<float, 4> last_root_rect_{};
  std::array<float, 4> last_window_rect_{};
  bool exposure_check_flag_{false};
  bool exposure_vsync_scheduled_{false};
  bool observer_registered_{false};
  uint8_t exposure_pause_reasons_{kRootDetached};
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_EXPOSURE_H_

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_UI_DELEGATE_CLAY_H_
#define CLAY_LYNX_ADAPTOR_UI_DELEGATE_CLAY_H_

#if ENABLE_CLAY_INSPECTOR
#include <functional>
#endif
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/fml/memory/weak_ptr.h"
#include "clay/lynx_adaptor/lynx_event_dispatcher.h"
#include "clay/lynx_adaptor/recorded_page_clay.h"
#include "clay/public/clay.h"
#include "core/public/lynx_resource_loader.h"
#include "core/public/ui_delegate.h"

namespace clay {
class PlatformView;
class ViewContext;
}  // namespace clay

namespace lynx {
namespace tasm {

class ClayComponentOperations;
class LayoutContextClay;
class PerfControllerClay;

class UIDelegateClay : public UIDelegate {
 public:
  UIDelegateClay(
      clay::ViewContext* view_context,
      std::unique_ptr<lynx::runtime::NativeModuleFactory> module_factory,
      std::shared_ptr<base::VSyncMonitorPlatformImpl>
          vsync_monitor_platform_impl = nullptr,
      ClayFragmentPaintingContextFactory fragment_painting_context_factory =
          nullptr);
  ~UIDelegateClay() override;

  std::unique_ptr<PaintingCtxPlatformImpl> CreatePaintingContext() override;
  std::unique_ptr<LayoutCtxPlatformImpl> CreateLayoutContext() override;
  std::unique_ptr<PropBundleCreator> CreatePropBundleCreator() override;
  std::unique_ptr<runtime::NativeModuleFactory> GetCustomModuleFactory()
      override;
  bool UsesLogicalPixels() const override;

  std::shared_ptr<base::VSyncMonitorPlatformImpl> GetVSyncMonitorPlatformImpl()
      const override {
    return vsync_monitor_platform_impl_;
  }
  void SetVSyncMonitorPlatformImpl(
      std::shared_ptr<base::VSyncMonitorPlatformImpl> monitor) {
    vsync_monitor_platform_impl_ = std::move(monitor);
  }

  double GetScreenScaleFactor() const override;

  void OnLynxCreate(
      const std::shared_ptr<shell::ListEngineProxy>& list_engine_proxy,
      const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy,
      const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy,
      const std::shared_ptr<shell::LynxLayoutProxy>& layout_proxy,
      const std::shared_ptr<shell::PerfControllerProxy>& perf_controller_proxy,
      const std::shared_ptr<shell::EventTrackerProxy>& event_tracker_proxy,
      const std::shared_ptr<pub::LynxResourceLoader>& resource_loader,
      const fml::RefPtr<fml::TaskRunner>& ui_task_runner,
      const fml::RefPtr<fml::TaskRunner>& layout_task_runner,
      int32_t instance_id, bool is_embedded_mode = false) override;

  void TakeSnapshot(
      size_t max_width, size_t max_height, int quality,
      const std::string& format, float screen_scale_factor,
      const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
      TakeSnapshotCompletedCallback callback) override;

  int GetNodeForLocation(int x, int y) override;

  std::vector<float> GetTransformValue(
      int id, const std::vector<float>& pad_border_margin_layout) override;

  std::string GetLynxUITree() override;
  std::string GetUINodeInfo(int id) override;
  int SetUIStyle(int id, const std::string& name,
                 const std::string& content) override;

#if ENABLE_CLAY_INSPECTOR
  void SetCompositingHostQuery(std::function<std::string()> query) {
    compositing_host_query_ = std::move(query);
  }
#endif

  void SetEnableFluencyMonitor(bool enable);

  void OnPageConfigDecoded(const std::shared_ptr<PageConfig>& config) override;
  void OnPageChanged(bool is_first_screen) override;

  bool EnableNativeList() const override { return true; }

  void SetPlatformView(fml::WeakPtr<clay::PlatformView> platform_view) {
    platform_view_ = std::move(platform_view);
  }
  void* GetPlatformViewSharedImageSink() override;
  void SetAudioDownstreamCallback(AudioFrameCallback callback,
                                  bool replace_playback) override;
  void* GetCanvasNativeApp() override;
  void PreloadFont(const std::string& font_family, const std::string& src,
                   bool sync) override;

  clay::ViewContext* GetViewContext() const { return view_context_; }

 private:
#if ENABLE_CLAY_INSPECTOR
  std::function<std::string()> compositing_host_query_;
#endif
  clay::ViewContext* view_context_;
  fml::WeakPtr<clay::PlatformView> platform_view_;
  std::unique_ptr<runtime::NativeModuleFactory> module_factory_;
  std::shared_ptr<base::VSyncMonitorPlatformImpl> vsync_monitor_platform_impl_;
  std::unique_ptr<clay::LynxEventDispatcher> event_dispatcher_;
  std::weak_ptr<ClayComponentOperations> component_operations_;
  LayoutContextClay* layout_context_ = nullptr;
  std::shared_ptr<PerfControllerClay> perf_controller_;
  std::optional<bool> platform_enable_fluency_monitor_;
  ClayFragmentPaintingContextFactory fragment_painting_context_factory_;
};

}  // namespace tasm
}  // namespace lynx

extern "C" {
// Register the Fragment Layer Render painting-context factory supplied by the
// integration module. The plain Clay library keeps working when none is set.
CLAY_EXPORT void ClaySetFragmentPaintingContextFactory(
    lynx::tasm::ClayFragmentPaintingContextFactory factory);
CLAY_EXPORT lynx::tasm::ClayFragmentPaintingContextFactory
ClayGetFragmentPaintingContextFactory();
}

#endif  // CLAY_LYNX_ADAPTOR_UI_DELEGATE_CLAY_H_

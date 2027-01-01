// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/services/ui_frame_service.h"

#include <utility>

#include "base/include/auto_reset.h"
#include "base/trace/native/trace_event.h"
#include "clay/fml/logging.h"
#include "clay/shell/common/engine.h"
#include "clay/shell/common/services/platform_const_service.h"
#include "clay/shell/common/services/raster_frame_service.h"
#include "clay/ui/component/page_view.h"
#include "core/base/trace/trace_event_def.h"

namespace clay {

struct RasterFrameServicePuppet {
  explicit RasterFrameServicePuppet(
      clay::Puppet<clay::Owner::kUI, RasterFrameService> puppet)
      : puppet_(std::move(puppet)) {}
  clay::Puppet<clay::Owner::kUI, RasterFrameService> puppet_;
};

std::shared_ptr<UIFrameService> UIFrameService::Create() {
  return std::make_shared<UIFrameService>();
}

void UIFrameService::RequestFrame() {
  if (frame_requested_) {
    return;
  }
  frame_requested_ = true;
  if (!vsync_source_active_) {
    return;
  }
  if (using_sync_compositor_) {
    sync_compositor_service_.Act([](auto& impl) { impl.Invalidate(false); });
  } else {
    raster_frame_service_->puppet_.Act(
        [inside_ui_frame = inside_ui_frame_](auto& impl) {
          impl.RequestUIFrame(inside_ui_frame);
        });
  }
}

void UIFrameService::SetVsyncSourceActive(bool active) {
  if (vsync_source_active_ == active) {
    return;
  }
  vsync_source_active_ = active;
  if (active && frame_requested_) {
    frame_requested_ = false;
    RequestFrame();
  }
}

void UIFrameService::OnFirstMeaningfulLayout() {
  TRACE_EVENT_INSTANT("clay", CLAY_STARTUP_FIRST_MEANINGFUL_LAYOUT);
  raster_frame_service_->puppet_.Act(
      [](auto& impl) { impl.SetMeaningfulLayout(true); });

  if (using_sync_compositor_) {
    // Do not early build LayerTree in sync mode, it may cause duplicate frame
    // when the ClayView is wrap content which is high probability.
    sync_compositor_service_.Act(
        [](auto& impl) { impl.OnFirstMeaningfulLayout(); });
  } else {
    std::unique_ptr<FrameTimingsRecorder> recorder =
        std::make_unique<FrameTimingsRecorder>();
    const fml::TimePoint placeholder_time = fml::TimePoint::Now();
    recorder->RecordVsync(placeholder_time, placeholder_time);
    // Build and push LayerTree in async mode to improve first frame
    // performance.
    ForceBeginFrame(std::move(recorder));
  }
}

bool UIFrameService::PrepareFrame(std::optional<int64_t> frame_time_ns) {
  if (!using_sync_compositor_ || !engine_ || !engine_->GetPageView() ||
      !engine_->GetPageView()->HasMeaningfulLayout()) {
    return false;
  }
  if (frame_requested_) {
    BeginFrame(frame_time_ns);
  }
  return !engine_->HasPendingLayout() &&
         !engine_->GetPageView()->HasPendingFrameChanges();
}

void UIFrameService::DemandDrawHw(std::function<void(bool)> completion,
                                  std::optional<int64_t> frame_time_ns) {
  // Build and push the layer tree synchronously on UI before queuing the
  // scheduler draw on Raster.
  BeginFrame(frame_time_ns);

  raster_frame_service_->puppet_.Act(
      [completion = std::move(completion)](auto& impl) mutable {
        bool result = impl.DemandDrawHw();
        completion(result);
      });
}

void UIFrameService::BeginFrame(std::optional<int64_t> frame_time_ns) {
  auto recorder = std::make_unique<FrameTimingsRecorder>();
  const auto frame_time = frame_time_ns
                              ? fml::TimePoint::FromTicks(*frame_time_ns)
                              : fml::TimePoint::Now();
  recorder->RecordVsync(frame_time, frame_time);
  BeginFrame(std::move(recorder));
}

void UIFrameService::BeginFrame(
    std::unique_ptr<clay::FrameTimingsRecorder> recorder) {
  FML_DCHECK(engine_);
  frame_requested_ = false;
  recorder->RecordBuildStart(fml::TimePoint::Now());
  TRACE_EVENT_WITH_FRAME_NUMBER(recorder, "clay", "UIFrameService::BeginFrame");
  lynx::base::AutoReset<bool> resetter(&inside_ui_frame_, true);
  if (!engine_->BeginFrame(std::move(recorder))) {
    // Commit with no updates if failed to build LayerTree.
    CommitWithNoUpdates();
  }
}

void UIFrameService::ForceBeginFrame(
    std::unique_ptr<clay::FrameTimingsRecorder> recorder,
    fml::closure no_update_callback) {
  raster_frame_service_->puppet_.Act(
      [](auto& impl) { impl.ForceBeginFrame(); });
  recorder->RecordBuildStart(fml::TimePoint::Now());
  FML_DCHECK(engine_);
  lynx::base::AutoReset<bool> resetter(&inside_ui_frame_, true);
  if (!engine_->BeginFrame(std::move(recorder))) {
    // Commit with no updates if failed to build LayerTree.
    CommitWithNoUpdates();
    if (no_update_callback) {
      no_update_callback();
    }
  }
}

void UIFrameService::CommitWithNoUpdates() {
  raster_frame_service_->puppet_.Act(
      [](auto& impl) { impl.CommitWithNoUpdates(); });
}

void UIFrameService::PrepareForRecycle() {
  vsync_source_active_ = true;
  frame_requested_ = false;
  inside_ui_frame_ = false;
}

void UIFrameService::CleanForRecycle() {
  vsync_source_active_ = false;
  frame_requested_ = false;
  inside_ui_frame_ = false;
}

void UIFrameService::OnInit(clay::ServiceManager& service_manager,
                            const clay::UIServiceContext& ctx) {
  engine_ = ctx.engine;
  clay::Puppet<clay::Owner::kUI, RasterFrameService> puppet =
      service_manager.GetService<RasterFrameService>();
  raster_frame_service_ = std::make_unique<RasterFrameServicePuppet>(puppet);
  clay::Puppet<clay::Owner::kUI, PlatformConstService> platform_const_service =
      service_manager.GetService<PlatformConstService>();
  using_sync_compositor_ =
      platform_const_service->GetSettings().enable_sync_compositor;
  if (using_sync_compositor_) {
    sync_compositor_service_ =
        service_manager.GetService<SyncCompositorService>();
  }
}

void UIFrameService::OnDestroy() { raster_frame_service_.reset(); }

}  // namespace clay

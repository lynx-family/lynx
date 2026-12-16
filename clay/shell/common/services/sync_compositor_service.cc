// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/services/sync_compositor_service.h"

#include <future>
#include <memory>
#include <utility>

#include "clay/shell/common/platform_view.h"
#include "clay/shell/common/services/ui_frame_service.h"
#include "clay/shell/common/shell.h"

namespace clay {

std::shared_ptr<SyncCompositorService> SyncCompositorService::Create() {
  return std::make_shared<SyncCompositorService>();
}

void SyncCompositorService::Invalidate(bool is_raster_frame) {
  if (shell_ && !has_invalidated_) {
    shell_->OnPostInvalidate(is_raster_frame);
    has_invalidated_ = true;
  }
}

void SyncCompositorService::OnFirstMeaningfulLayout() {
  first_meaningful_layout_ = true;
  shell_->OnPostInvalidate(false);
}

bool SyncCompositorService::PrepareFrame(std::optional<int64_t> frame_time_ns) {
  has_invalidated_ = false;
  clay::Puppet<clay::Owner::kPlatform, UIFrameService> ui_frame_service =
      shell_->GetServiceManager()->GetService<UIFrameService>();
  static_assert(
      is_owner_same_thread<Owner::kPlatform, UIFrameService::kOwner>::value,
      "PrepareFrame requires synchronous UI preparation");
  bool prepared = false;
  ui_frame_service.Act([&prepared, frame_time_ns](auto& impl) {
    prepared = impl.PrepareFrame(frame_time_ns);
  });
  return prepared;
}

void SyncCompositorService::DemandDrawHw(bool force_draw,
                                         std::function<void(bool)> completion,
                                         std::optional<int64_t> frame_time_ns) {
  has_invalidated_ = false;
  if (!first_meaningful_layout_) {
    // No layer tree can be produced yet.
    if (completion) completion(false);
    return;
  }

  if (force_draw) {
    clay::Puppet<clay::Owner::kPlatform, RasterFrameService>
        raster_frame_service =
            shell_->GetServiceManager()->GetService<RasterFrameService>();
    raster_frame_service.Act(
        [](auto& impl) { impl.RequestRasterFrameForSyncDraw(); });
  }

  clay::Puppet<clay::Owner::kPlatform, UIFrameService> ui_frame_service =
      shell_->GetServiceManager()->GetService<UIFrameService>();
  // Fall back to the platform's future-based completion when no callback is
  // supplied.
  if (!completion) {
    auto promise = std::make_shared<std::promise<bool>>();
    platform_view_->SubmitFrameFuture(promise->get_future());
    completion = [promise](bool result) { promise->set_value(result); };
  }
  ui_frame_service.Act(
      [frame_time_ns, completion = std::move(completion)](auto& impl) mutable {
        impl.DemandDrawHw(std::move(completion), frame_time_ns);
      });
}

void SyncCompositorService::OnInit(clay::ServiceManager& service_manager,
                                   const clay::PlatformServiceContext& ctx) {
  shell_ = ctx.shell;
  platform_view_ = ctx.platform_view;
}

}  // namespace clay

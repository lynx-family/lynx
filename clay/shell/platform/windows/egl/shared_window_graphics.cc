// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/windows/egl/shared_window_graphics.h"

#if defined(ENABLE_SKITY) && !defined(CLAY_FORCE_D3D9)
#include <future>
#include <memory>
#include <utility>

#include "base/include/no_destructor.h"
#include "clay/shell/common/raster_graphics_environment.h"
#include "clay/shell/common/shared_gl_context.h"
#include "clay/shell/platform/windows/egl/manager.h"
#include "clay/shell/platform/windows/egl/shared_skity_queue.h"
#endif

namespace clay::egl {
#if defined(ENABLE_SKITY) && !defined(CLAY_FORCE_D3D9)
namespace {
thread_local bool on_window_raster = false;

class WindowGroup final : public SharedGraphicsEnvironment,
                          public SharedGLContext {
 public:
  explicit WindowGroup(fml::RefPtr<fml::TaskRunner> control)
      : raster_(
            std::make_shared<RasterGraphicsEnvironment>(std::move(control))) {}

  bool Initialize() {
    on_window_raster = true;
    auto native = Manager::CreateSharedHardware();
    if (!native) return false;
    auto runner = fml::RefPtr<fml::TaskRunner>(GetRasterTaskRunner());
    manager = std::shared_ptr<Manager>(
        native.release(), [raster = raster_, runner](Manager* p) {
          fml::TaskRunner::RunNowOrPostTask(runner, [raster, p] { delete p; });
        });
    queue_ = MakeSharedSkityQueue(runner, [native = manager] {
      return native->MakeMaintenanceCurrent();
    });
    return queue_ != nullptr;
  }
  fml::TaskRunner* GetRasterTaskRunner() const override {
    return raster_->GetRasterTaskRunner();
  }
  SharedGLContext* GetSharedGLContext() override { return this; }
  GPUUnrefQueue* GetQueue() const override { return queue_.get(); }
  bool MakeCurrent() override {
    return on_window_raster &&
           GetRasterTaskRunner()->RunsTasksOnCurrentThread() &&
           manager->MakeMaintenanceCurrent();
  }
  bool ClearCurrent() override {
    return GetRasterTaskRunner()->RunsTasksOnCurrentThread() &&
           manager->render_context()->ClearCurrent();
  }
  std::shared_ptr<Manager> manager;

 private:
  std::shared_ptr<RasterGraphicsEnvironment> raster_;
  fml::RefPtr<GPUUnrefQueue> queue_;
};
}  // namespace
#endif

bool SupportsSharedWindowGraphics() {
#if defined(ENABLE_SKITY) && !defined(CLAY_FORCE_D3D9)
  return true;
#else
  return false;
#endif
}

WindowGraphics AcquireWindowGraphicsAndWait(std::chrono::milliseconds timeout) {
#if defined(ENABLE_SKITY) && !defined(CLAY_FORCE_D3D9)
  using Status = WindowGraphics::Status;
  static lynx::base::NoDestructor<fml::Thread> control("clay.window.control");
  if (on_window_raster || control->GetTaskRunner()->RunsTasksOnCurrentThread())
    return {Status::kWrongThread};
  static const auto registry = std::make_shared<SharedGraphicsRegistry>(
      [](const GraphicsKey&, SharedGraphicsRegistry::Initialized done) {
        control->GetTaskRunner()->PostTask([done = std::move(done)]() mutable {
          auto group = std::make_unique<WindowGroup>(control->GetTaskRunner());
          auto* raster = group->GetRasterTaskRunner();
          raster->PostTask(
              [group = std::move(group), done = std::move(done)]() mutable {
                bool ok = group->Initialize();
                done(ok ? std::move(group) : nullptr);
              });
        });
      });
  auto result = std::make_shared<std::promise<SharedGraphicsRegistry::Lease>>();
  auto ready = result->get_future();
  registry->AcquireAsync(
      {GraphicsKey::Backend::kD3D11Hardware, GraphicsKey::Output::kWindow,
       GraphicsKey::Renderer::kSkity},
      [result](SharedGraphicsRegistry::Lease lease) {
        result->set_value(std::move(lease));
      });
  if (ready.wait_for(timeout) != std::future_status::ready)
    return {Status::kTimedOut};
  auto lease = ready.get();
  if (!lease) return {Status::kFailed};
  auto* manager = static_cast<WindowGroup&>(lease->environment()).manager.get();
  return {Status::kReady, std::move(lease), manager};
#else
  return {};
#endif
}
}  // namespace clay::egl

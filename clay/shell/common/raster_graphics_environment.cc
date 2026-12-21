// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/raster_graphics_environment.h"

#include <utility>

#include "clay/fml/logging.h"

namespace clay {

RasterGraphicsEnvironment::RasterGraphicsEnvironment(
    fml::RefPtr<fml::TaskRunner> control_runner)
    : control_runner_(std::move(control_runner)) {
  FML_CHECK(control_runner_);
  raster_thread_ = std::make_unique<fml::Thread>(
      fml::Thread::SetCurrentThreadName,
      fml::Thread::ThreadConfig("lynx.clay.shared.raster",
                                fml::Thread::ThreadPriority::HIGH));
}

RasterGraphicsEnvironment::~RasterGraphicsEnvironment() {
  // The last in-flight lease can drop on Raster. Thread destruction joins;
  // always perform that join on the independent control runner.
  control_runner_->PostTask(
      [thread = std::move(raster_thread_)]() mutable { thread.reset(); });
}

fml::TaskRunner* RasterGraphicsEnvironment::GetRasterTaskRunner() const {
  return raster_thread_->GetTaskRunner().get();
}

}  // namespace clay

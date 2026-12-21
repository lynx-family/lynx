// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_COMMON_RASTER_GRAPHICS_ENVIRONMENT_H_
#define CLAY_SHELL_COMMON_RASTER_GRAPHICS_ENVIRONMENT_H_

#include <memory>

#include "base/include/fml/thread.h"
#include "clay/shell/common/shared_graphics_registry.h"

namespace clay {

// Base for graphics backends that serialize work on a group-owned thread.
// The control runner must outlive retirement; it must not wait for work on
// the raster runner while holding a lock needed by that thread.
class RasterGraphicsEnvironment : public SharedGraphicsEnvironment {
 public:
  explicit RasterGraphicsEnvironment(
      fml::RefPtr<fml::TaskRunner> control_runner);
  ~RasterGraphicsEnvironment() override;
  fml::TaskRunner* GetRasterTaskRunner() const final;

 private:
  const fml::RefPtr<fml::TaskRunner> control_runner_;
  std::unique_ptr<fml::Thread> raster_thread_;
};

}  // namespace clay

#endif  // CLAY_SHELL_COMMON_RASTER_GRAPHICS_ENVIRONMENT_H_

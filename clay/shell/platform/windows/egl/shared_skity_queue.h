// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_SKITY_QUEUE_H_
#define CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_SKITY_QUEUE_H_

#include <EGL/egl.h>

#include <functional>
#include <memory>
#include <utility>

#include "clay/gfx/gpu_object.h"
#include "skity/gpu/gpu_context_gl.hpp"

namespace clay::egl {

// bind owns the native context and its thread, but never a View or the queue.
// External Skity references may outlive both the last View and the queue.
inline fml::RefPtr<GPUUnrefQueue> MakeSharedSkityQueue(
    fml::RefPtr<fml::TaskRunner> raster, std::function<bool()> bind) {
  if (!raster->RunsTasksOnCurrentThread() || !bind()) return nullptr;
  auto gpu = skity::GLContextCreate(reinterpret_cast<void*>(eglGetProcAddress));
  if (!gpu) return nullptr;
  gpu->SetEnableSimpleShapePipeline(true);
  gpu->EnableRenderTargetCache(false);
  auto* raw = gpu.get();
  GrContextPtr context(
      raw, [raster, bind, gpu = std::move(gpu)](GrContext*) mutable {
        // Move owners out at last strong release; a weak observer of the Skity
        // context must not keep the EGL device and native thread alive.
        fml::TaskRunner::RunNowOrPostTask(
            raster, [bind = std::move(bind), gpu = std::move(gpu)]() mutable {
              if (!bind()) eglReleaseThread();
              gpu.reset();
            });
      });
  return fml::MakeRefCounted<GPUUnrefQueue>(
      raster, std::move(context), [bind = std::move(bind)] {
        bool ok = bind();
        if (!ok) eglReleaseThread();
        return std::make_unique<GLContextDefaultResult>(ok);
      });
}
}  // namespace clay::egl
#endif  // CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_SKITY_QUEUE_H_

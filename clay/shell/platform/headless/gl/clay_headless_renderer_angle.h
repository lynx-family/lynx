// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_HEADLESS_GL_CLAY_HEADLESS_RENDERER_ANGLE_H_
#define CLAY_SHELL_PLATFORM_HEADLESS_GL_CLAY_HEADLESS_RENDERER_ANGLE_H_

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <memory>

#include "base/include/fml/macros.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "clay/fml/native_library.h"
#include "clay/shell/platform/headless/gl/clay_headless_renderer_gl.h"

namespace clay {

class HeadlessAngleSurfaceManager {
 public:
  static std::unique_ptr<HeadlessAngleSurfaceManager> Create();

  ~HeadlessAngleSurfaceManager();

  bool MakeCurrent();

  bool ClearContext();

  // May be requested by the platform thread while raster owns the EGL state.
  void StopInitialization() {
    stopping_.store(true, std::memory_order_relaxed);
    stop_event_.Signal();
  }

  bool IsStopping() const { return stopping_.load(std::memory_order_relaxed); }

  // The current D3D device.
  Microsoft::WRL::ComPtr<ID3D11Device> GetDevice();

  BASE_DISALLOW_COPY_AND_ASSIGN(HeadlessAngleSurfaceManager);

 private:
  // Creates a new surface manager retaining reference to the passed-in target
  // for the lifetime of the manager.
  HeadlessAngleSurfaceManager();

  bool TryInitializeD3D11Device();
  // Returns true if shutdown was requested, false if the retry delay expired.
  bool WaitForStopRequest(uint32_t timeout_ms);
  bool EnsureInitialized();
  bool Initialize();
  void CleanUp();

  bool InitializeEGL(
      PFNEGLGETPLATFORMDISPLAYEXTPROC egl_get_platform_display_EXT,
      const EGLint* config, bool should_log);

  EGLDeviceEXT egl_device_;

  EGLDisplay egl_display_;

  EGLContext egl_context_;

  EGLConfig egl_config_;

  // Pbuffer surface to make current
  EGLSurface egl_surface_ = EGL_NO_SURFACE;

  bool initialize_attempted_ = false;
  fml::ManualResetWaitableEvent stop_event_;
  std::atomic_bool stopping_{false};

  bool initialize_succeeded_ = false;

  Microsoft::WRL::ComPtr<ID3D11Device> resolved_device_;

  fml::RefPtr<fml::NativeLibrary> d3d11_;
};

class ClayHeadlessRendererAngle final
    : public ClayHeadlessRendererSharedImageGL {
 public:
  explicit ClayHeadlessRendererAngle(ClayHeadlessEngine* engine,
                                     const ClayHardwareRendererConfig& config);
  ~ClayHeadlessRendererAngle() override;

  // |GPUSurfaceGLDelegate|
  GLProcResolver GetGLProcResolver() const override;

  // |GPUSurfaceGLDelegate|
  GLFBOInfo GLContextFBO(GLFrameInfo frame_info) const override;

  bool MakeCurrent() override;
  bool ClearCurrent() override;
  void StopInitialization() override { surface_manager_->StopInitialization(); }

 protected:
  int64_t FBO(const ClayFrameInfo& frame_info) override;
  void CleanupGPUResources() override;

 private:
  void ClearDepthStencilAttachments();

  std::unique_ptr<HeadlessAngleSurfaceManager> surface_manager_;
  // Rendering is serialized on one GL context. Reattach this scratch buffer
  // for each acquired FBO, whose name may be recycled by the shared image sink.
  uint32_t depth_stencil_attachment_ = 0;
  bool has_depth_stencil_attachment_ = false;
  bool depth_stencil_allocation_failed_ = false;
  uint32_t attachment_width_ = 0;
  uint32_t attachment_height_ = 0;
};

}  // namespace clay

#endif  // CLAY_SHELL_PLATFORM_HEADLESS_GL_CLAY_HEADLESS_RENDERER_ANGLE_H_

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

#include <chrono>
#include <cstdint>
#include <memory>
#include <utility>

#include "base/include/fml/macros.h"
#include "clay/fml/native_library.h"
#include "clay/shell/common/shared_graphics_registry.h"
#include "clay/shell/platform/headless/gl/clay_headless_renderer_gl.h"
#include "clay/shell/platform/headless/headless_graphics_status.h"

namespace clay {

class HeadlessAngleSurfaceManager {
 public:
  static std::unique_ptr<HeadlessAngleSurfaceManager> Create(
      bool require_owned_hardware = false);

  ~HeadlessAngleSurfaceManager();

  bool MakeCurrent();

  bool ClearContext();

  // The current D3D device.
  Microsoft::WRL::ComPtr<ID3D11Device> GetDevice();

  BASE_DISALLOW_COPY_AND_ASSIGN(HeadlessAngleSurfaceManager);

 private:
  // Creates a new surface manager retaining reference to the passed-in target
  // for the lifetime of the manager.
  explicit HeadlessAngleSurfaceManager(bool require_owned_hardware);
  Microsoft::WRL::ComPtr<ID3D11Device> QueryDisplayDevice() const;
  bool VerifyOwnedHardware() const;
  const bool require_owned_hardware_;

  bool TryInitializeD3D11Device();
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

#ifdef ENABLE_SKITY
  static std::pair<HeadlessGraphicsStatus, SharedGraphicsRegistry::Lease>
  AcquireGraphicsAndWait(std::chrono::milliseconds timeout);
  static std::unique_ptr<ClayHeadlessRendererAngle> CreateShared(
      ClayHeadlessEngine* engine, const ClayHardwareRendererConfig& config,
      SharedGraphicsRegistry::Lease lease);
  SharedGLContext* GetSharedGLContext() const override;
#endif

  // |GPUSurfaceGLDelegate|
  GLProcResolver GetGLProcResolver() const override;

  // |GPUSurfaceGLDelegate|
  GLFBOInfo GLContextFBO(GLFrameInfo frame_info) const override;

  bool MakeCurrent() override;
  bool ClearCurrent() override;

 protected:
  int64_t FBO(const ClayFrameInfo& frame_info) override;
  void CleanupGPUResources() override;

 private:
  void ClearDepthStencilAttachments();

#ifdef ENABLE_SKITY
  ClayHeadlessRendererAngle(ClayHeadlessEngine* engine,
                            const ClayHardwareRendererConfig& config,
                            SharedGraphicsRegistry::Lease lease);
  SharedGraphicsRegistry::Lease lease_;
#endif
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

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <memory>

#include "clay/example/glfw/glfw_window_backend.h"
#include "clay/example/glfw/surface_gl_impl.h"
#include "clay/fml/logging.h"
#include "clay/shell/gpu/gpu_surface_gl_skia.h"
#include "third_party/skia/include/gpu/ganesh/SkImageGanesh.h"
#include "third_party/skia/include/gpu/gl/GrGLInterface.h"

namespace clay {
namespace example {

namespace {

constexpr uint32_t kGlTexture2D = 0x0DE1;
constexpr uint32_t kGlRgba8 = 0x8058;

GrBackendTexture MakeBackendTexture(const OffscreenTexture& texture) {
  GrGLTextureInfo gl_texture_info{
      .fTarget = kGlTexture2D,
      .fID = texture.id,
      .fFormat = kGlRgba8,
  };
  return GrBackendTexture(texture.width, texture.height, GrMipmapped::kNo,
                          gl_texture_info);
}

class GlfwWindowBackendSkia final : public GlfwWindowBackend {
 public:
  explicit GlfwWindowBackendSkia(clay::GPUSurfaceGLDelegate* delegate)
      : window_surface_(delegate, true) {}

  void ResetFrontImage() override { front_image_.reset(); }

  void DeleteOffscreenTexture(
      const OffscreenTexture& texture,
      const DeleteTextureFn& /*delete_gl_texture*/) override {
    if (texture.id != 0 && window_surface_.GetContext()) {
      window_surface_.GetContext()->deleteBackendTexture(
          MakeBackendTexture(texture));
    }
  }

  bool DrawToWindow(int width, int height, const OffscreenTexture* new_texture,
                    const DeleteTextureFn& /*delete_gl_texture*/) override {
    std::unique_ptr<clay::SurfaceFrame> frame = window_surface_.AcquireFrame(
        {static_cast<float>(width), static_cast<float>(height)});
    if (!frame || !frame->GetCanvas()) {
      return false;
    }
    SkCanvas* canvas = frame->GetCanvas();
    canvas->clear(SkColor4f{.9f, .3f, .3f, 1.0f});

    if (new_texture && new_texture->id != 0) {
      front_image_ = SkImages::AdoptTextureFrom(
          window_surface_.GetContext(), MakeBackendTexture(*new_texture),
          kBottomLeft_GrSurfaceOrigin, kRGBA_8888_SkColorType);
    }

    if (!front_image_) {
      FML_LOG(INFO) << "Clay: No front_image_!";
      return false;
    }

    canvas->drawImageRect(front_image_, SkRect::MakeIWH(width, height),
                          SkSamplingOptions());
    frame->Submit();
    return true;
  }

 private:
  clay::GPUSurfaceGLSkia window_surface_;
  sk_sp<SkImage> front_image_;
};

}  // namespace

std::unique_ptr<clay::Surface> SurfaceGLImpl::CreateGPUSurface(
    clay::GrContextPtr context) {
  const bool render_to_surface = true;
  return std::make_unique<clay::GPUSurfaceGLSkia>(
      context ? context : GetMainGrContext(),
      this,              // GPU surface GL delegate
      render_to_surface  // render to surface
  );
}

clay::GrContextPtr SurfaceGLImpl::GetMainGrContext() {
  if (!main_context_) {
    main_context_ = clay::GPUSurfaceGLSkia::MakeGLContext(this);
  }
  return main_context_;
}

void SurfaceGLImpl::DestroyMainGrContext() {
  auto gr_context = GetMainGrContext();
  if (!gr_context) {
    return;
  }
  bool has_released = false;
  if (gr_context->backend() == GrBackendApi::kOpenGL) {
    auto status = GLContextMakeCurrent();
    if (status && status->GetResult()) {
      gr_context->releaseResourcesAndAbandonContext();
      GLContextClearCurrent();
      has_released = true;
    }
  }
  if (!has_released) {
    gr_context->releaseResourcesAndAbandonContext();
  }
}

void GlfwWindowBackend::GetOpenGLContextVersion(int* major, int* minor) {
  *major = 3;
  *minor = 3;
}

std::unique_ptr<GlfwWindowBackend> GlfwWindowBackend::Create(
    clay::GPUSurfaceGLDelegate* delegate) {
  return std::make_unique<GlfwWindowBackendSkia>(delegate);
}

}  // namespace example
}  // namespace clay

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>

#include "clay/example/glfw/glfw_window_backend.h"
#include "clay/example/glfw/surface_gl_impl.h"
#include "clay/fml/logging.h"
#include "clay/shell/gpu/gpu_surface_gl_skity.h"
#include "skity/gpu/gpu_context_gl.hpp"

namespace clay {
namespace example {

namespace {

thread_local const clay::GPUSurfaceGLDelegate::GLProcResolver*
    g_glfw_skity_gl_proc_resolver = nullptr;

void* ResolveGlfwSkityGLProc(const char* name) {
  return g_glfw_skity_gl_proc_resolver ? (*g_glfw_skity_gl_proc_resolver)(name)
                                       : nullptr;
}

class ScopedGlfwSkityGLProcResolver {
 public:
  explicit ScopedGlfwSkityGLProcResolver(
      const clay::GPUSurfaceGLDelegate::GLProcResolver& resolver)
      : previous_(g_glfw_skity_gl_proc_resolver) {
    g_glfw_skity_gl_proc_resolver = &resolver;
  }

  ~ScopedGlfwSkityGLProcResolver() {
    g_glfw_skity_gl_proc_resolver = previous_;
  }

 private:
  const clay::GPUSurfaceGLDelegate::GLProcResolver* previous_;
};

std::shared_ptr<skity::GPUContext> MakeGlfwSkityGLContext(
    clay::GPUSurfaceGLDelegate* delegate) {
  auto context_switch = delegate->GLContextMakeCurrent();
  if (!context_switch || !context_switch->GetResult()) {
    return nullptr;
  }
  auto resolver = delegate->GetGLProcResolver();
  ScopedGlfwSkityGLProcResolver scoped_resolver(resolver);
  return skity::GLContextCreate(
      reinterpret_cast<void*>(ResolveGlfwSkityGLProc));
}

class GlfwWindowBackendSkity final : public GlfwWindowBackend {
 public:
  explicit GlfwWindowBackendSkity(clay::GPUSurfaceGLDelegate* delegate)
      : delegate_(delegate),
        window_surface_(delegate, MakeGlfwSkityGLContext(delegate)) {}

  void ResetFrontImage() override { front_image_.reset(); }

  void DeleteOffscreenTexture(
      const OffscreenTexture& texture,
      const DeleteTextureFn& delete_gl_texture) override {
    if (texture.id != 0 && delete_gl_texture) {
      delete_gl_texture(texture.id);
    }
  }

  bool DrawToWindow(int width, int height, const OffscreenTexture* new_texture,
                    const DeleteTextureFn& delete_gl_texture) override {
    if (new_texture && new_texture->id != 0) {
      delegate_->GLContextMakeCurrent();
      auto* gpu_context = window_surface_.GetContext();
      std::shared_ptr<skity::Texture> texture;
      if (gpu_context) {
        skity::GPUBackendTextureInfoGL texture_info = {
            {skity::GPUBackendType::kOpenGL, new_texture->width,
             new_texture->height, skity::TextureFormat::kRGBA,
             skity::AlphaType::kPremul_AlphaType},
            new_texture->id,
            /*owned_by_engine=*/true};
        texture = gpu_context->WrapTexture(&texture_info);
      }
      if (texture) {
        front_image_ = skity::Image::MakeHWImage(texture);
      } else if (delete_gl_texture) {
        delete_gl_texture(new_texture->id);
      }
    }

    if (!front_image_) {
      FML_LOG(INFO) << "Clay: No front_image_!";
      return false;
    }

    std::unique_ptr<clay::SurfaceFrame> frame = window_surface_.AcquireFrame(
        {static_cast<float>(width), static_cast<float>(height)});
    if (!frame || !frame->GetCanvas()) {
      return false;
    }
    skity::Canvas* canvas = frame->GetCanvas();
    canvas->Clear(skity::Color4f{.9f, .3f, .3f, 1.0f});

    // OpenGL FBO textures have bottom-left origin; flip vertically so the
    // offscreen Clay rendering matches Skia's kBottomLeft_GrSurfaceOrigin.
    canvas->Save();
    canvas->Translate(0.f, static_cast<float>(height));
    canvas->Scale(1.f, -1.f);
    canvas->DrawImage(front_image_,
                      skity::Rect::MakeWH(static_cast<float>(width),
                                          static_cast<float>(height)),
                      skity::SamplingOptions());
    canvas->Restore();
    frame->Submit();
    return true;
  }

 private:
  clay::GPUSurfaceGLDelegate* delegate_;
  clay::GPUSurfaceGLSkity window_surface_;
  std::shared_ptr<skity::Image> front_image_;
};

}  // namespace

std::unique_ptr<clay::Surface> SurfaceGLImpl::CreateGPUSurface(
    clay::GrContextPtr context) {
  return std::make_unique<clay::GPUSurfaceGLSkity>(
      this, context ? context : GetMainGrContext());
}

clay::GrContextPtr SurfaceGLImpl::GetMainGrContext() {
  if (!main_context_) {
    main_context_ = MakeGlfwSkityGLContext(this);
  }
  return main_context_;
}

void SurfaceGLImpl::DestroyMainGrContext() {
  auto status = GLContextMakeCurrent();
  if (status && status->GetResult()) {
    main_context_.reset();
    GLContextClearCurrent();
  } else {
    main_context_.reset();
  }
}

void GlfwWindowBackend::GetOpenGLContextVersion(int* major, int* minor) {
  *major = 4;
  *minor = 1;
}

std::unique_ptr<GlfwWindowBackend> GlfwWindowBackend::Create(
    clay::GPUSurfaceGLDelegate* delegate) {
  return std::make_unique<GlfwWindowBackendSkity>(delegate);
}

}  // namespace example
}  // namespace clay

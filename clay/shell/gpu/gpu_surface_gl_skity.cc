// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/gpu/gpu_surface_gl_skity.h"

#include "clay/gfx/color_space.h"

#if !defined(OS_OSX) || \
    (defined(ENABLE_HEADLESS) && defined(ENABLE_SOFTWARE_RENDERING))
#include <EGL/egl.h>
#endif

#include <utility>

#include "base/trace/native/trace_event.h"
#include "clay/common/graphics/persistent_cache.h"
#include "clay/common/trail_settings.h"
#include "clay/fml/base32.h"
#include "clay/fml/logging.h"
#include "clay/fml/size.h"
#include "clay/shell/common/context_options.h"
#include "skity/gpu/gpu_context_gl.hpp"
namespace clay {

#if defined(OS_LINUX)
namespace {

thread_local const GPUSurfaceGLDelegate::GLProcResolver*
    g_skity_gl_proc_resolver = nullptr;

void* ResolveSkityGLProc(const char* name) {
  return g_skity_gl_proc_resolver ? (*g_skity_gl_proc_resolver)(name) : nullptr;
}

class ScopedSkityGLProcResolver {
 public:
  explicit ScopedSkityGLProcResolver(
      const GPUSurfaceGLDelegate::GLProcResolver& resolver)
      : previous_(g_skity_gl_proc_resolver) {
    g_skity_gl_proc_resolver = &resolver;
  }

  ~ScopedSkityGLProcResolver() { g_skity_gl_proc_resolver = previous_; }

 private:
  const GPUSurfaceGLDelegate::GLProcResolver* previous_;
};

}  // namespace
#endif  // defined(OS_LINUX)

std::shared_ptr<skity::GPUContext> GPUSurfaceGLSkity::MakeGLContext(
    GPUSurfaceGLDelegate* delegate) {
  auto context_switch = delegate->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to set up the GPU context.";
    return nullptr;
  }
#if !defined(OS_OSX)
#if defined(OS_LINUX)
  // Do not use the process-global eglGetProcAddress symbol here. Linux builds
  // can contain both ANGLE and Epoxy/Mesa; resolving through the wrong EGL
  // implementation produces a valid-looking GL table whose calls see no
  // current context. Let the platform renderer select the matching resolver.
  auto resolver = delegate->GetGLProcResolver();
  if (resolver) {
    ScopedSkityGLProcResolver scoped_resolver(resolver);
    return skity::GLContextCreate(reinterpret_cast<void*>(ResolveSkityGLProc));
  }
#endif  // defined(OS_LINUX)
  return skity::GLContextCreate(reinterpret_cast<void*>(eglGetProcAddress));
#elif defined(ENABLE_HEADLESS) && defined(ENABLE_SOFTWARE_RENDERING)
  // macOS headless software rendering uses ANGLE EGL. This Skity GL integration
  // does not support native CGL contexts, so require a current EGL context
  // before resolving GL functions through ANGLE.
  // This checks thread-local EGL state, not ownership by the delegate. Binding
  // CGL does not clear a previously bound ANGLE EGL context, so an unrelated
  // EGL context left current can allow a CGL delegate to pass this check.
  if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
    return nullptr;
  }
  return skity::GLContextCreate(reinterpret_cast<void*>(eglGetProcAddress));
#else
  // Native macOS CGL is not supported by this Skity GL integration.
  return nullptr;
#endif
}

GPUSurfaceGLSkity::GPUSurfaceGLSkity(
    GPUSurfaceGLDelegate* delegate,
    std::shared_ptr<skity::GPUContext> skity_context)
    : delegate_(delegate),
      gpu_context_(std::move(skity_context)),
      weak_factory_(this) {
  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to set up the GPU context.";
    return;
  }

  valid_ = gpu_context_ != nullptr;
  if (valid_) {
#if defined(OS_ANDROID)
    gpu_context_->SetEnableSimpleShapePipeline(
        setting::CLAY_ANDROID_ENABLE_SIMPLE_SHAPE_PIPELINE.value());
#else
    gpu_context_->SetEnableSimpleShapePipeline(true);
#endif
    gpu_context_->EnableRenderTargetCache(false);
  }
}

GPUSurfaceGLSkity::~GPUSurfaceGLSkity() {
  if (!valid_) {
    return;
  }
  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR) << "Could not make the context current to destroy the "
                      "GPUContext resource.";
    return;
  }
  gpu_surface_ = nullptr;
  gpu_surface_map_.clear();
  fbo_id_ = 0;
  gpu_context_ = nullptr;
  delegate_->GLContextClearCurrent();
}

// |Surface|
bool GPUSurfaceGLSkity::IsValid() { return valid_; }

// |Surface|
skity::Matrix GPUSurfaceGLSkity::GetRootTransformation() const {
  return delegate_->GLContextSurfaceTransformation();
}

// |Surface|
std::unique_ptr<SurfaceFrame> GPUSurfaceGLSkity::AcquireFrame(
    const skity::Vec2& size) {
  pending_release_fence_ = false;
  if (!IsValid()) {
    FML_LOG(ERROR) << "OpenGL surface was invalid.";
    return nullptr;
  }
  if (!delegate_->GLContextIsOnscreenSurfaceValid()) {
    return nullptr;
  }

  auto swap_callback = [weak = weak_factory_.GetWeakPtr(),
                        delegate = delegate_]() -> bool {
    if (weak) {
      uint32_t fbo_id = 0;
      delegate->GLContextPresent(
          {fbo_id, std::nullopt, std::nullopt, std::nullopt});
    }
    return true;
  };

  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to acquire the frame.";
    return nullptr;
  }

  SurfaceFrame::FramebufferInfo framebuffer_info;

  const auto root_surface_transformation = GetRootTransformation();
  const auto previous_space = color_space_;
  std::shared_ptr<skity::GPUSurface> gpu_surface = AcquireRenderSurface(size);
  if (!gpu_surface) {
    return nullptr;
  }

  SurfaceFrame::EncodeCallback encode_callback =
      [weak = weak_factory_.GetWeakPtr()](const SurfaceFrame& surface_frame,
                                          skity::Canvas* canvas) {
        if (!canvas) {
          FML_LOG(ERROR) << "Canvas is null during submit";
          return false;
        }
        {
          TRACE_EVENT("clay", "skity::Canvas::Flush");
          canvas->Flush();
        }
        return weak ? weak->PresentSurface(surface_frame) : false;
      };

  SurfaceFrame::SubmitCallback submit_callback =
      [](const SurfaceFrame::SubmitInfo& surface_frame) { return true; };

  framebuffer_info = delegate_->GLContextFramebufferInfo();
  framebuffer_info.color_space = color_space_;
  framebuffer_info.color_space_changed = previous_space != color_space_;
  if (framebuffer_info.color_space_changed) {
    framebuffer_info.existing_damage.reset();
  } else if (!framebuffer_info.existing_damage.has_value()) {
    framebuffer_info.existing_damage = existing_damage_;
  }

  auto frame = std::make_unique<SurfaceFrame>(
      std::shared_ptr<skity::GPUSurface>(gpu_surface), framebuffer_info,
      encode_callback, submit_callback, size, std::move(context_switch));
  if (auto* canvas = frame->GetCanvas()) {
    canvas->SetMatrix(root_surface_transformation);
  }

  frame->SetPreparedCallback(
      [weak = weak_factory_.GetWeakPtr()](std::optional<skity::Rect> damage) {
        if (weak) {
          weak->delegate_->GLContextSetDamageRegion(damage);
        }
      });

  return frame;
}

// |Surface|
std::unique_ptr<GLContextResult> GPUSurfaceGLSkity::MakeRenderContextCurrent() {
  return delegate_->GLContextMakeCurrent();
}

// |Surface|
bool GPUSurfaceGLSkity::ClearRenderContext() {
  return delegate_->GLContextClearCurrent();
}

// |Surface|
bool GPUSurfaceGLSkity::EnableRasterCache() const { return true; }

// |Surface|
skity::GPUContext* GPUSurfaceGLSkity::GetContext() {
  return gpu_context_.get();
}

clay::GrContextPtr GPUSurfaceGLSkity::GetContextPtr() { return gpu_context_; }

std::shared_ptr<skity::GPUSurface> GPUSurfaceGLSkity::AcquireRenderSurface(
    const skity::Vec2& size) {
  const uint64_t current_surface_generation =
      delegate_->GLContextSurfaceGeneration();
  if (!has_surface_generation_ ||
      surface_generation_ != current_surface_generation) {
    surface_generation_ = current_surface_generation;
    has_surface_generation_ = true;
    gpu_surface_ = nullptr;
    gpu_surface_map_.clear();
  }

  if (size != size_) {
    size_ = size;
    gpu_surface_ = nullptr;
    gpu_surface_map_.clear();
  }

  GLFrameInfo frame_info = {static_cast<uint32_t>(size.x),
                            static_cast<uint32_t>(size.y)};
  const GLFBOInfo fbo_info = delegate_->GLContextFBO(frame_info);
  if (fbo_info.fbo_id < 0) {
    pending_release_fence_ = fbo_info.pending_release_fence;
    if (pending_release_fence_) return nullptr;
    FML_LOG(ERROR) << "Invalid FBO id: " << fbo_info.fbo_id;
    return nullptr;
  }

  if (color_space_ != fbo_info.color_space) {
    gpu_surface_map_.clear();
    color_space_ = fbo_info.color_space;
  }
  fbo_id_ = fbo_info.fbo_id;
  existing_damage_ = fbo_info.existing_damage;

  auto iter = gpu_surface_map_.find(fbo_info.fbo_id);
  if (iter != gpu_surface_map_.end()) {
    gpu_surface_ = iter->second;
    return gpu_surface_;
  }

  skity::GPUSurfaceDescriptorGL desc{};
  desc.backend = skity::GPUBackendType::kOpenGL;
  desc.width = size.x;
  desc.height = size.y;
  desc.sample_count = delegate_->GetSampleCount();
  desc.content_scale = 1;
  desc.render_options.color_space = ToSkityColorSpace(fbo_info.color_space);
#if defined(OS_LINUX) && defined(ENABLE_HEADLESS)
  desc.render_options.coverage_aa = skity::CoverageAAMode::kAnalytical;
#endif
  desc.gl_id = fbo_info.fbo_id;
  desc.has_stencil_attachment = fbo_info.has_depth_stencil_attachment;
  desc.surface_type = skity::GLSurfaceType::kFramebuffer;

  gpu_surface_ = gpu_context_->CreateSurface(&desc);
  if (!gpu_surface_) {
    FML_LOG(ERROR) << "Could not create Skity onscreen surface.";
    return nullptr;
  }
  gpu_surface_map_[fbo_info.fbo_id] = gpu_surface_;

  return gpu_surface_;
}

bool GPUSurfaceGLSkity::PresentSurface(const SurfaceFrame& frame) {
  if (delegate_ == nullptr || gpu_context_ == nullptr ||
      gpu_surface_ == nullptr) {
    return false;
  }

  {
    TRACE_EVENT("clay", "skity::Surface::Flush");
    gpu_surface_->Flush();
  }

  GLPresentInfo present_info = {
      .fbo_id = fbo_id_,
      .frame_damage = frame.submit_info().frame_damage,
      .presentation_time = frame.submit_info().presentation_time,
      .buffer_damage = frame.submit_info().buffer_damage,
  };
  if (!delegate_->GLContextPresent(present_info)) {
    return false;
  }

  if (delegate_->GLContextFBOResetAfterPresent()) {
    gpu_surface_ = nullptr;
    gpu_surface_map_.erase(fbo_id_);
    fbo_id_ = 0;
    existing_damage_ = {};
    has_surface_generation_ = false;
  }

  return true;
}

}  // namespace clay

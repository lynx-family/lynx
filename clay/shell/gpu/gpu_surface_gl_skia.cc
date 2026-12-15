// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/gpu/gpu_surface_gl_skia.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "base/trace/native/trace_event.h"
#include "clay/common/graphics/persistent_cache.h"
#include "clay/common/settings.h"
#include "clay/fml/base32.h"
#include "clay/fml/logging.h"
#include "clay/fml/size.h"
#include "clay/gfx/color_space.h"
#include "clay/gfx/skity_to_skia_utils.h"
#include "clay/shell/common/context_options.h"
#include "clay/shell/gpu/gpu_surface_gl_delegate.h"
#include "third_party/skia/include/core/SkColorFilter.h"
#include "third_party/skia/include/core/SkColorSpace.h"
#ifdef OS_ANDROID
#include "third_party/skia/include/core/SkGraphics.h"
#endif
#include "third_party/skia/include/core/SkSurface.h"
#include "third_party/skia/include/gpu/GrBackendSurface.h"
#include "third_party/skia/include/gpu/GrContextOptions.h"
#include "third_party/skia/include/gpu/gl/GrGLInterface.h"
// These are common defines present on all OpenGL headers. However, we don't
// want to perform GL header resolution on each platform we support. So just
// define these upfront. It is unlikely we will need more. But, if we do, we can
// add the same here.
#define GPU_GL_RGBA8 0x8058
#define GPU_GL_RGBA4 0x8056
#define GPU_GL_RGB565 0x8D62

namespace clay {

// Default maximum number of bytes of GPU memory of budgeted resources in the
// cache.
// The shell will dynamically increase or decrease this cache based on the
// viewport size, unless a user has specifically requested a size on the Skia
// system channel.
static const size_t kGrCacheMaxByteSize = 24 * (1 << 20);

#ifdef OS_ANDROID
static inline size_t NextPowerOfTwo(size_t n) {
  // First, check if n is already a power of 2.
  if (n != 0 && (n & (n - 1)) == 0) {
    return n;
  }

  int power = 0;
  while ((1 << power) < n) {
    ++power;
  }
  return (1 << power);
}
#endif

sk_sp<GrDirectContext> GPUSurfaceGLSkia::MakeGLContext(
    GPUSurfaceGLDelegate* delegate) {
  auto context_switch = delegate->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to set up the Gr context.";
    return nullptr;
  }

  const auto options =
      MakeDefaultContextOptions(ContextType::kRender, GrBackendApi::kOpenGL);

  auto context = GrDirectContext::MakeGL(delegate->GetGLInterface(), options);

  if (!context) {
    FML_LOG(ERROR) << "Failed to set up Skia Gr context.";
    return nullptr;
  }

  context->setResourceCacheLimit(kGrCacheMaxByteSize);

  PersistentCache::GetCacheForProcess()->PrecompileKnownSkSLs(context.get());

  return context;
}

GPUSurfaceGLSkia::GPUSurfaceGLSkia(GPUSurfaceGLDelegate* delegate,
                                   bool render_to_surface)
    : GPUSurfaceGLSkia(MakeGLContext(delegate), delegate, render_to_surface) {
  context_owner_ = true;
}

GPUSurfaceGLSkia::GPUSurfaceGLSkia(const sk_sp<GrDirectContext>& gr_context,
                                   GPUSurfaceGLDelegate* delegate,
                                   bool render_to_surface)
    : delegate_(delegate),
      context_(gr_context),
      render_to_surface_(render_to_surface),
      weak_factory_(this) {
  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to set up the Gr context.";
    return;
  }

  // Don't clear gl context because:
  // 1. It'll dequeue buffer from SurfaceFlinger, which cause performance issue.
  // 2. Image may be texturized before first frame rasterization, which needs
  //    gl context.
  // delegate_->GLContextClearCurrent();

  valid_ = gr_context != nullptr;
}

GPUSurfaceGLSkia::~GPUSurfaceGLSkia() {
  if (!valid_) {
    return;
  }
  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR) << "Could not make the context current to destroy the "
                      "GrDirectContext resources.";
    return;
  }

  onscreen_surface_ = nullptr;
  fbo_id_ = 0;
  if (context_owner_) {
    context_->releaseResourcesAndAbandonContext();
  }
  context_ = nullptr;

  delegate_->GLContextClearCurrent();
}

// |Surface|
bool GPUSurfaceGLSkia::IsValid() { return valid_; }

static SkColorType FirstSupportedColorType(GrDirectContext* context,
                                           GrGLenum* format) {
#define RETURN_IF_RENDERABLE(x, y)                            \
  if (context && context->colorTypeSupportedAsSurface((x))) { \
    *format = (y);                                            \
    return (x);                                               \
  }
  RETURN_IF_RENDERABLE(kRGBA_8888_SkColorType, GPU_GL_RGBA8);
  RETURN_IF_RENDERABLE(kARGB_4444_SkColorType, GPU_GL_RGBA4);
  RETURN_IF_RENDERABLE(kRGB_565_SkColorType, GPU_GL_RGB565);
  return kUnknown_SkColorType;
}

static sk_sp<SkSurface> WrapOnscreenSurface(GrDirectContext* context,
                                            const skity::Vec2& size,
                                            intptr_t fbo, size_t sample_count,
                                            ClayColorSpace color_space) {
  GrGLenum format = kUnknown_SkColorType;
  const SkColorType color_type = FirstSupportedColorType(context, &format);

  GrGLFramebufferInfo framebuffer_info = {};
  framebuffer_info.fFBOID = static_cast<GrGLuint>(fbo);
  framebuffer_info.fFormat = format;

  GrBackendRenderTarget render_target(
      size.x,                                         // width
      size.y,                                         // height
      sample_count,                                   // sample count
      Settings::ShouldEnableStencilBuffer() ? 8 : 0,  // stencil bits
      framebuffer_info                                // framebuffer info
  );                                                  // NOLINT

  sk_sp<SkColorSpace> colorspace = ToSkColorSpace(color_space);
  uint32_t flags = Settings::ShouldUseSDFTForText()
                       ? SkSurfaceProps::kUseDeviceIndependentFonts_Flag
                       : 0;
  SkSurfaceProps surface_props(flags, kUnknown_SkPixelGeometry);

  return SkSurface::MakeFromBackendRenderTarget(
      context,                                       // Gr context
      render_target,                                 // render target
      GrSurfaceOrigin::kBottomLeft_GrSurfaceOrigin,  // origin
      color_type,                                    // color type
      colorspace,                                    // colorspace
      &surface_props                                 // surface properties
  );                                                 // NOLINT
}

bool GPUSurfaceGLSkia::CreateOrUpdateSurfaces(const skity::Vec2& size) {
  const uint64_t current_surface_generation =
      delegate_->GLContextSurfaceGeneration();
  if (onscreen_surface_ != nullptr && has_surface_generation_ &&
      surface_generation_ == current_surface_generation &&
      size == skity::Vec2(onscreen_surface_->width(),
                          onscreen_surface_->height())) {
    // Surface size appears unchanged. So bail.
    return true;
  }

  // We need to do some updates.
  TRACE_EVENT("clay", "UpdateSurfacesSize");

  // Either way, we need to get rid of previous surface.
  onscreen_surface_ = nullptr;
  fbo_id_ = 0;

  if (size.x == 0 && size.y == 0) {
    FML_LOG(INFO) << "Cannot create surfaces of empty size.";
    return false;
  }

  sk_sp<SkSurface> onscreen_surface;

  GLFrameInfo frame_info = {static_cast<uint32_t>(size.x),
                            static_cast<uint32_t>(size.y)};

  const GLFBOInfo fbo_info = delegate_->GLContextFBO(frame_info);
  if (fbo_info.fbo_id < 0) {
    pending_release_fence_ = fbo_info.pending_release_fence;
    if (pending_release_fence_) return false;
    FML_LOG(ERROR) << "Invalid FBO id: " << fbo_info.fbo_id;
    return false;
  }
  onscreen_surface =
      WrapOnscreenSurface(context_.get(),               // GL context
                          size,                         // root surface size
                          fbo_info.fbo_id,              // window FBO ID
                          delegate_->GetSampleCount(),  // sample count
                          fbo_info.color_space);        // NOLINT

  if (onscreen_surface == nullptr) {
    // If the onscreen surface could not be wrapped. There is absolutely no
    // point in moving forward.
    FML_LOG(ERROR) << "Could not wrap onscreen surface.";
    return false;
  }

  onscreen_surface_ = std::move(onscreen_surface);
  fbo_id_ = fbo_info.fbo_id;
  color_space_ = fbo_info.color_space;
  existing_damage_ = fbo_info.existing_damage;
  surface_generation_ = current_surface_generation;
  has_surface_generation_ = true;

  return true;
}

// |Surface|
skity::Matrix GPUSurfaceGLSkia::GetRootTransformation() const {
  return delegate_->GLContextSurfaceTransformation();
}

// |Surface|
std::unique_ptr<SurfaceFrame> GPUSurfaceGLSkia::AcquireFrame(
    const skity::Vec2& size) {
  pending_release_fence_ = false;
  if (delegate_ == nullptr ||
      (render_to_surface_ && !delegate_->GLContextIsOnscreenSurfaceValid())) {
    return nullptr;
  }
  auto context_switch = delegate_->GLContextMakeCurrent();
  if (!context_switch->GetResult()) {
    FML_LOG(ERROR)
        << "Could not make the context current to acquire the frame.";
    return nullptr;
  }

  SurfaceFrame::FramebufferInfo framebuffer_info;

  // TODO(38466): Refactor GPU surface APIs take into account the fact that an
  // external view embedder may want to render to the root surface.
  if (!render_to_surface_) {
    framebuffer_info.supports_readback = true;
    return std::make_unique<SurfaceFrame>(
        nullptr, framebuffer_info,
        [](const SurfaceFrame& surface_frame, SkCanvas* canvas) {
          return true;
        },
        [](const SurfaceFrame::SubmitInfo) { return true; }, size);
  }

  const auto root_surface_transformation = GetRootTransformation();
  const auto previous_color_space = color_space_;

  sk_sp<SkSurface> surface =
      AcquireRenderSurface(size, root_surface_transformation);

  if (surface == nullptr) {
    return nullptr;
  }

#ifdef OS_ANDROID
  if (size.x * size.y > max_surface_area_) {
    max_surface_area_ = size.x * size.y;
    size_t font_cache_limit = std::max(SkGraphics::GetFontCacheLimit(),
                                       NextPowerOfTwo(max_surface_area_) * 4);
    SkGraphics::SetFontCacheLimit(font_cache_limit);
  }
#endif

  surface->getCanvas()->setMatrix(
      clay::ConvertSkityMatrixToSkMatrix(root_surface_transformation));

  SurfaceFrame::EncodeCallback encode_callback =
      [weak = weak_factory_.GetWeakPtr()](const SurfaceFrame& surface_frame,
                                          SkCanvas* canvas) {
        TRACE_EVENT("clay", "GrDirectContext::flushAndSubmit");
        return weak ? weak->PresentSurface(surface_frame) : false;
      };
  SurfaceFrame::SubmitCallback submit_callback =
      [](const SurfaceFrame::SubmitInfo& surface_frame) { return true; };

  framebuffer_info = delegate_->GLContextFramebufferInfo();
  framebuffer_info.color_space = color_space_.value();
  framebuffer_info.color_space_changed =
      previous_color_space.has_value() && previous_color_space != color_space_;
  if (framebuffer_info.color_space_changed) {
    framebuffer_info.existing_damage.reset();
  } else if (!framebuffer_info.existing_damage.has_value()) {
    framebuffer_info.existing_damage = existing_damage_;
  }
  auto frame = std::make_unique<SurfaceFrame>(surface, framebuffer_info,
                                              encode_callback, submit_callback,
                                              size, std::move(context_switch));

  frame->SetPreparedCallback(
      [weak = weak_factory_.GetWeakPtr()](std::optional<skity::Rect> damage) {
        if (weak) {
          weak->delegate_->GLContextSetDamageRegion(damage);
        }
      });

  return frame;
}

bool GPUSurfaceGLSkia::PresentSurface(const SurfaceFrame& frame) {
  if (delegate_ == nullptr || context_ == nullptr ||
      onscreen_surface_ == nullptr) {
    return false;
  }

  {
    TRACE_EVENT("clay", "SkCanvas::Flush");
    onscreen_surface_->getCanvas()->flush();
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
    onscreen_surface_ = nullptr;
    fbo_id_ = 0;
    existing_damage_ = {};
    has_surface_generation_ = false;
  }

  return true;
}

sk_sp<SkSurface> GPUSurfaceGLSkia::AcquireRenderSurface(
    const skity::Vec2& untransformed_size,
    const skity::Matrix& root_surface_transformation) {
  skity::Rect transformed_rect;
  root_surface_transformation.MapRect(
      &transformed_rect,
      skity::Rect::MakeWH(untransformed_size.x, untransformed_size.y));

  const auto transformed_size =
      skity::Vec2(transformed_rect.Width(), transformed_rect.Height());

  if (!CreateOrUpdateSurfaces(transformed_size)) {
    return nullptr;
  }

  return onscreen_surface_;
}

// |Surface|
GrDirectContext* GPUSurfaceGLSkia::GetContext() { return context_.get(); }

clay::GrContextPtr GPUSurfaceGLSkia::GetContextPtr() { return context_; }

// |Surface|
std::unique_ptr<GLContextResult> GPUSurfaceGLSkia::MakeRenderContextCurrent() {
  return delegate_->GLContextMakeCurrent();
}

// |Surface|
bool GPUSurfaceGLSkia::ClearRenderContext() {
  return delegate_->GLContextClearCurrent();
}

// |Surface|
bool GPUSurfaceGLSkia::AllowsDrawingWhenGpuDisabled() const {
  return delegate_->AllowsDrawingWhenGpuDisabled();
}

}  // namespace clay

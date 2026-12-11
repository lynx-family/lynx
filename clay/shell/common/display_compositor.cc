// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/display_compositor.h"

#include <utility>

#include "base/trace/native/trace_event.h"
#include "clay/flow/compositor/display_scene.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#ifdef ENABLE_SKITY
#include "clay/gfx/skity/skity_image.h"
#endif
#include "clay/gfx/style/color.h"
#include "clay/shell/common/screenshot_utils.h"
#include "clay/shell/common/shared_image_surface.h"

namespace clay {

DisplayCompositor::DisplayCompositor(
    std::unique_ptr<Surface> surface,
    Puppet<Owner::kRaster, CompositorService> compositor_service)
    : surface_(std::move(surface)),
      compositor_service_(std::move(compositor_service)) {}

DisplayCompositor::~DisplayCompositor() {
  if (scene_) {
    auto current = surface_->MakeRenderContextCurrent();
    Clear();
  }
}

void DisplayCompositor::Clear() { scene_.reset(); }

bool DisplayCompositor::Present(
    const fml::RefPtr<SharedImageBacking>& backing,
    const SurfaceFrame::SubmitInfo& submit_info,
    std::unique_ptr<CompositorState> compositor_state, GrImagePtr image) {
  if (!surface_ || !compositor_state ||
      (!compositor_state->GetDisplayScene() && !backing && !image)) {
    return false;
  }
  auto current = surface_->MakeRenderContextCurrent();
  if (!current || !current->GetResult()) {
    return false;
  }
  auto scene = compositor_state->GetDisplayScene();
  const auto size = compositor_state->GetFrameSize();
  const auto transform = surface_->GetRootTransformation();
  if (!Submit(scene.get(), submit_info, std::move(compositor_state), backing,
              std::move(image))) {
    return false;
  }
  // Readers must see the geometry and paint entries of the same submission.
  scene_ = std::move(scene);
  frame_size_ = size;
  root_transform_ = transform;
  return true;
}

bool DisplayCompositor::CanPresentImage(int64_t image_id) const {
  return scene_ && scene_->ContainsImage(image_id);
}

#if ENABLE_CLAY_INSPECTOR
bool DisplayCompositor::PaintRetainedScene(GrCanvas* canvas) const {
  if (!scene_ || root_transform_ != surface_->GetRootTransformation()) {
    return false;
  }
  scene_->Paint(canvas, surface_->GetContext());
  return true;
}
#endif

ScreenshotData DisplayCompositor::Screenshot(uint32_t background_color) {
  if (!scene_ || root_transform_ != surface_->GetRootTransformation()) {
    return {};
  }
  auto current = surface_->MakeRenderContextCurrent();
  if (!current || !current->GetResult()) return {};

  TRACE_EVENT("clay", "DisplayCompositor::Screenshot");
  const auto& size = frame_size_;
  SharedImageSurface snapshot(surface_.get(), 1, false,
                              SharedImageSurface::Storage::kSnapshot);
  auto frame = snapshot.AcquireFrame(size);
  if (!frame || !frame->GetCanvas()) return {};
  auto* canvas = frame->GetCanvas();
  CANVAS_CLEAR(canvas, Color(background_color));
  scene_->Paint(canvas, surface_->GetContext());
  if (!frame->Submit()) return {};

#ifndef ENABLE_SKITY
  auto info = SkImageInfo::MakeN32Premul(size.x, size.y);
  const auto row_bytes = info.minRowBytes();
  auto data = SkData::MakeUninitialized(info.computeByteSize(row_bytes));
  if (!data ||
      !snapshot.image()->readPixels(surface_->GetContext(), info,
                                    data->writable_data(), row_bytes, 0, 0)) {
    return {};
  }
#else
  auto pixmap = snapshot.image()->ReadPixels(surface_->GetContext());
  if (!pixmap || pixmap->RowBytes() != pixmap->Width() * 4) return {};
  auto data = skity::Data::MakeWithCopy(pixmap->Addr(),
                                        pixmap->RowBytes() * pixmap->Height());
#endif
  return {std::move(data), size};
}

bool DisplayCompositor::Present(const SurfaceFrame::SubmitInfo& submit_info) {
  if (!scene_ || root_transform_ != surface_->GetRootTransformation()) {
    return false;
  }
  auto current = surface_->MakeRenderContextCurrent();
  if (!current || !current->GetResult()) {
    return false;
  }
  return Submit(scene_.get(), submit_info,
                std::make_unique<CompositorState>(frame_size_));
}

bool DisplayCompositor::Submit(
    DisplayScene* scene, const SurfaceFrame::SubmitInfo& submit_info,
    std::unique_ptr<CompositorState> compositor_state,
    const fml::RefPtr<SharedImageBacking>& backing, GrImagePtr image) {
  if (scene) {
    SharedImageSurface raster(surface_.get(), 1, false,
                              SharedImageSurface::Storage::kSnapshot);
    bool prepared =
        scene->Prepare([&](EmbedderViewSlice& recording,
                           const skity::Rect& bounds) -> GrImagePtr {
          auto frame = raster.AcquireFrame({bounds.Width(), bounds.Height()});
          if (!frame) return nullptr;
          auto* canvas = frame->GetCanvas();
          CANVAS_CLEAR(canvas, Color::kTransparent());
          CANVAS_TRANSLATE(canvas, -bounds.Left(), -bounds.Top());
          recording.render_into(canvas);
          if (!frame->Submit()) return nullptr;
          return raster.image();
        });
    if (!prepared) return false;
  }
  auto frame = surface_->AcquireFrame(compositor_state->GetFrameSize());
  if (!frame || !frame->GetCanvas()) {
    return false;
  }
  auto* context = surface_->GetContext();
  fml::RefPtr<SharedImageRepresentation> reader;
  if (!scene && backing) {
    // The writer has flushed on this same context and raster task runner.
    if (!context) return false;
#ifndef ENABLE_SKITY
    auto representation = backing->CreateSkiaRepresentation(context);
    image = representation ? representation->GetSkImage() : nullptr;
#else
    auto representation = backing->CreateSkityRepresentation(context);
    auto texture = representation ? representation->GetSkityImage() : nullptr;
    image = texture ? texture->gr_image() : nullptr;
#endif
    if (!image) return false;
    reader = std::move(representation);
  }

  // The raster image is a complete frame. Repaint the output in full even if
  // the window's buffer age permits partial repaint.
  frame->Prepare(std::nullopt);
  auto* canvas = frame->GetCanvas();
  CANVAS_CLEAR(canvas, Color::kTransparent());
  CANVAS_SAVE(canvas);
  // The raster image already includes the root transform. Preserve the output
  // canvas's original matrix for the existing platform-view composition path.
  if (scene) {
    scene->Paint(canvas, context);
  } else {
    CANVAS_RESET_MATRIX(canvas);
#ifndef ENABLE_SKITY
    canvas->drawImage(image, 0, 0);
#else
    if (backing &&
        context->GetBackendType() == skity::GPUBackendType::kOpenGL) {
      CANVAS_TRANSLATE(canvas, 0, backing->GetSize().y);
      CANVAS_SCALE(canvas, 1, -1);
    }
    canvas->DrawImage(image, 0, 0);
#endif
  }
  CANVAS_RESTORE(canvas);
  auto display_submit_info = submit_info;
  display_submit_info.buffer_damage = std::nullopt;
  display_submit_info.frame_damage = std::nullopt;
  frame->set_submit_info(display_submit_info);
  const bool submitted = compositor_service_->SubmitFrame(
      surface_->GetContextPtr(), std::move(frame), std::move(compositor_state));
  return (!reader || reader->EndRead()) && submitted;
}

}  // namespace clay

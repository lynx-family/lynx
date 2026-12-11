// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/flow/compositor/display_scene.h"

#include <utility>

#include "clay/flow/layers/container_layer.h"
#include "clay/flow/layers/drawable_image_layer.h"

namespace clay {
namespace {

bool Visit(const Layer& layer, bool& has_image) {
  if (!layer.SupportsDisplayScene()) return false;
  if (layer.as_drawable_image_layer()) has_image = true;
  if (auto* container = layer.as_container_layer()) {
    for (const auto& child : container->layers()) {
      if (!Visit(*child, has_image)) return false;
    }
  }
  return true;
}

#if ENABLE_CLAY_INSPECTOR
bool VisitForImage(const Layer& layer, int64_t required_image,
                   bool& has_image) {
  if (!layer.SupportsDisplayScene()) return false;
  if (auto* image = layer.as_drawable_image_layer();
      image && !image->frozen() && image->image_id() == required_image) {
    has_image = true;
  }
  if (auto* container = layer.as_container_layer()) {
    for (const auto& child : container->layers()) {
      if (!VisitForImage(*child, required_image, has_image)) return false;
    }
  }
  return true;
}

#endif

}  // namespace

bool DisplayScene::CanRecord(const Layer& root) {
  bool has_image = false;
  return Visit(root, has_image) && has_image;
}

#if ENABLE_CLAY_INSPECTOR
bool DisplayScene::CanRecord(const Layer& root, int64_t required_image) {
  bool has_image = false;
  return VisitForImage(root, required_image, has_image) && has_image;
}
#endif

DisplayScene::DisplayScene(const skity::Rect& bounds,
                           const skity::Matrix& root_transform)
    : bounds_(bounds), root_transform_(root_transform) {
  root_transform.Invert(&inverse_root_);
}

DisplayScene::~DisplayScene() = default;

void DisplayScene::Begin(PaintContext& context) {
#ifndef ENABLE_SKITY
  recording_ = std::make_unique<SkPictureEmbedderViewSlice>(bounds_);
#else
  recording_ = std::make_unique<SkityPictureEmbedderViewSlice>(bounds_);
#endif
  context.canvas = recording_->canvas();
  CANVAS_CONCAT(context.canvas, root_transform_);
  context.state_stack.set_delegate(context.canvas);
}

void DisplayScene::Finish(PaintContext& context) {
  context.state_stack.set_delegate(static_cast<GrCanvas*>(nullptr));
  auto recording = std::move(recording_);
  recording->end_recording();
  skity::Rect bounds = skity::Rect::MakeEmpty();
  for (const auto& rect : recording->searchNonOverlappingDrawnRects(bounds_)) {
    bounds.Join(rect);
  }
  const bool can_rasterize = recording->can_rasterize();
  // Destructive blends still have to execute against earlier entries even
  // when they contribute no drawn rect to the spatial index.
  if (bounds.IsEmpty() && !can_rasterize) bounds = bounds_;
  if (bounds.IsEmpty()) return;
  bounds.Outset(1);
  bounds.RoundOut();
  if (!bounds.Intersect(bounds_)) return;
  Entry entry;
  entry.recording = std::move(recording);
  entry.bounds = bounds;
  entry.can_rasterize = can_rasterize;
  entries_.push_back(std::move(entry));
}

void DisplayScene::RecordImage(const DrawableImageLayer& layer,
                               PaintContext& context) {
  Entry entry;
  entry.draw = layer.CaptureDisplayPaint(context, root_transform_);
#if ENABLE_CLAY_INSPECTOR
  entry.draw_kind = layer.frozen() ? "Frozen external image" : "External image";
  entry.external_image_id = layer.image_id();
#endif
  if (!layer.frozen()) entry.update_image_id = layer.image_id();
  Finish(context);
  entries_.push_back(std::move(entry));
  Begin(context);
}

void DisplayScene::RecordOpacityGroup(const ContainerLayer& layer,
                                      PaintContext& context,
                                      const GrPaint& paint) {
  auto state = context.state_stack.CaptureTransformAndClip();
  const auto local_transform =
      inverse_root_ * context.state_stack.transform_4x4();
  Finish(context);
  Entry begin_group;
#if ENABLE_CLAY_INSPECTOR
  begin_group.draw_kind = "Begin opacity group";
#endif
  begin_group.draw = [root = root_transform_, state = std::move(state),
                      bounds = layer.child_paint_bounds(),
                      paint](GrCanvas* canvas, GrContext*) {
    const auto base = CANVAS_GET_TOTAL_MATRIX(canvas);
    CANVAS_SAVE(canvas);
    CANVAS_CONCAT(canvas, root);
    state(canvas);
    CANVAS_SAVELAYER(canvas, bounds, paint);
    CANVAS_RESET_MATRIX(canvas);
    CANVAS_CONCAT(canvas, base);
  };
  entries_.push_back(std::move(begin_group));

  // Child recordings are in device coordinates. Apply the ancestor clip and
  // opacity when replaying the group instead of on each child.
  LayerStateStack child_state;
  PaintContext child_context = {
      .state_stack = child_state,
      .canvas = nullptr,
      .gr_context = context.gr_context,
      .sample_count = context.sample_count,
#ifndef ENABLE_SKITY
      .dst_color_space = context.dst_color_space,
#endif
      .compositor_state = context.compositor_state,
      .raster_time = context.raster_time,
      .ui_time = context.ui_time,
      .drawable_image_registry = context.drawable_image_registry,
      .raster_cache = nullptr,
      .frame_device_pixel_ratio = context.frame_device_pixel_ratio,
      .display_scene = this,
#ifndef NDEBUG
      .enable_debug_borders = context.enable_debug_borders,
      .enable_raster_cache_tag = context.enable_raster_cache_tag,
#endif
  };
  Begin(child_context);
  {
    auto transform = child_state.save();
    transform.transform(local_transform);
    layer.PaintChildren(child_context);
  }
  Finish(child_context);

  Entry end_group;
#if ENABLE_CLAY_INSPECTOR
  end_group.draw_kind = "End opacity group";
#endif
  end_group.draw = [](GrCanvas* canvas, GrContext*) {
    CANVAS_RESTORE(canvas);
    CANVAS_RESTORE(canvas);
  };
  entries_.push_back(std::move(end_group));
  Begin(context);
}

bool DisplayScene::Prepare(const Rasterize& rasterize) {
  if (prepared_) return true;
  for (auto& entry : entries_) {
    if (entry.recording && entry.can_rasterize) {
      entry.image = rasterize(*entry.recording, entry.bounds);
      if (!entry.image) return false;
      entry.recording.reset();
    }
  }
  prepared_ = true;
  return true;
}

void DisplayScene::Paint(GrCanvas* canvas, GrContext* context) const {
  GrAutoCanvasRestore restore(canvas, true);
  CANVAS_CONCAT(canvas, inverse_root_);
  for (const auto& entry : entries_) {
    if (entry.draw) {
      entry.draw(canvas, context);
    } else if (entry.recording) {
      entry.recording->render_into(canvas);
    } else {
#ifndef ENABLE_SKITY
      canvas->drawImage(entry.image, entry.bounds.Left(), entry.bounds.Top());
#else
      canvas->DrawImage(entry.image, entry.bounds.Left(), entry.bounds.Top());
#endif
    }
  }
}

#if ENABLE_CLAY_INSPECTOR
void DisplayScene::VisitPaintOrder(
    const std::function<void(const char*, std::optional<int64_t>)>& visitor)
    const {
  for (const auto& entry : entries_) {
    const char* kind = entry.draw_kind;
    if (!kind) kind = entry.image ? "Rasterized recording" : "Recording";
    visitor(kind, entry.external_image_id);
  }
}
#endif

bool DisplayScene::ContainsImage(int64_t image_id) const {
  for (const auto& entry : entries_) {
    if (entry.update_image_id == image_id) return true;
  }
  return false;
}

}  // namespace clay

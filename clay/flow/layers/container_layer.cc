// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/flow/layers/container_layer.h"

#include <optional>
#include <utility>

namespace clay {

ContainerLayer::ContainerLayer()
    : child_paint_bounds_(skity::Rect::MakeEmpty()) {}

void ContainerLayer::Diff(DiffContext* context, const Layer* old_layer) {
  auto old_container = static_cast<const ContainerLayer*>(old_layer);
  DiffContext::AutoSubtreeRestore subtree(context);
  DiffChildren(context, old_container);
  context->SetCurrentLayerPaintRegion(this);
}

void ContainerLayer::PreservePaintRegion(DiffContext* context) {
  Layer::PreservePaintRegion(context);
  for (auto& layer : layers_) {
    layer->PreservePaintRegion(context);
  }
}

void ContainerLayer::DiffChildren(DiffContext* context,
                                  const ContainerLayer* old_layer) {
  if (context->IsSubtreeDirty()) {
    for (auto& layer : layers_) {
      layer->Diff(context, nullptr);
    }
    return;
  }
  FML_DCHECK(old_layer);

  const auto& prev_layers = old_layer->layers_;

  // first mismatched element
  int new_children_top = 0;
  int old_children_top = 0;

  // last mismatched element
  int new_children_bottom = layers_.size() - 1;
  int old_children_bottom = prev_layers.size() - 1;

  while ((old_children_top <= old_children_bottom) &&
         (new_children_top <= new_children_bottom)) {
    if (!layers_[new_children_top]->IsReplacing(
            context, prev_layers[old_children_top].get())) {
      break;
    }
    ++new_children_top;
    ++old_children_top;
  }

  while ((old_children_top <= old_children_bottom) &&
         (new_children_top <= new_children_bottom)) {
    if (!layers_[new_children_bottom]->IsReplacing(
            context, prev_layers[old_children_bottom].get())) {
      break;
    }
    --new_children_bottom;
    --old_children_bottom;
  }

  // old layers that don't match
  for (int i = old_children_top; i <= old_children_bottom; ++i) {
    context->AddDamage(
        context->BorrowOldLayerPaintRegion(prev_layers[i].get()));
  }

  for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
    if (i < new_children_top || i > new_children_bottom) {
      int i_prev =
          i < new_children_top ? i : prev_layers.size() - (layers_.size() - i);
      Layer* layer = layers_[i].get();
      const Layer* prev_layer = prev_layers[i_prev].get();
      if (layer == prev_layer) {
        const auto& region = context->BorrowOldLayerPaintRegion(layer);
        if (!region.has_readback() && !region.has_drawable_image() &&
            !region.has_animation() && !region.has_deferred_image()) {
          // Reuse the geometry and keep the subtree indexed for the next diff.
          context->AddExistingPaintRegion(region);
          layer->PreservePaintRegion(context);
          continue;
        }
      }
      layer->Diff(context, prev_layer);
    } else {
      DiffContext::AutoSubtreeRestore subtree(context);
      context->MarkSubtreeDirty();
      layers_[i]->Diff(context, nullptr);
    }
  }
}

void ContainerLayer::Add(std::shared_ptr<Layer> layer) {
  if (!layer || layer.get() == this) {
    FML_LOG(ERROR) << "ContainerLayer::Add rejected a null or self child.";
    return;
  }
  layers_.emplace_back(std::move(layer));
}

void ContainerLayer::Preroll(PrerollContext* context) {
  skity::Rect child_paint_bounds = skity::Rect::MakeEmpty();
  PrerollChildren(context, &child_paint_bounds);
  set_paint_bounds(child_paint_bounds);
}

void ContainerLayer::Paint(PaintContext& context) const {
  FML_DCHECK(needs_painting(context));

  PaintChildren(context);
}

static bool safe_intersection_test(const skity::Rect* rect1,
                                   const skity::Rect& rect2) {
  if (rect1->IsEmpty() || rect2.IsEmpty()) {
    return false;
  }
  return skity::Rect::Intersect(*rect1, rect2);
}

void ContainerLayer::PrerollChildren(PrerollContext* context,
                                     skity::Rect* child_paint_bounds) {
  // Platform views have no children, so context->has_platform_view should
  // always be false.
  FML_DCHECK(!context->has_platform_view);
  FML_DCHECK(!context->has_drawable_image_layer);
  FML_DCHECK(!context->has_punch_hole_layer);

  // Preroll must describe the complete subtree. An ancestor may rasterize
  // it into a cache with a different clip from this frame.
  bool child_has_platform_view = false;
  bool child_has_drawable_image_layer = false;
  bool child_has_punch_hole_layer = false;
  bool child_has_deferred_image = false;
  bool child_has_cacheable_effect = false;
  bool child_has_running_picture_animation = false;
  bool child_has_running_transform_animation = false;
  bool all_renderable_state_flags = LayerStateStack::kCallerCanApplyAnything;

  for (auto& layer : layers_) {
    // Reset context->has_platform_view and context->has_drawable_image_layer to
    // false so that layers aren't treated as if they have a platform view or
    // drawable image layer based on one being previously found in a sibling
    // tree.
    context->has_platform_view = false;
    context->has_drawable_image_layer = false;
    context->has_punch_hole_layer = false;
    context->has_deferred_image = false;
    context->has_cacheable_effect = false;
    context->has_running_picture_animation = false;
    context->has_running_transform_animation = false;

    // Initialize the renderable state flags to false to force the layer to
    // opt-in to applying state attributes during its |Preroll|
    context->renderable_state_flags = 0;

    const bool is_retained =
        layer->WasRetainedForPreroll(context->retained_preroll_generation);
    if (is_retained && layer->CanReusePrerollSummary(*context) &&
        context->state_stack.content_culled(layer->paint_bounds())) {
      layer->RestorePrerollSummary(context);
    } else {
      const size_t raster_cache_entry_count_before =
          context->raster_cached_entries
              ? context->raster_cached_entries->size()
              : 0u;
      layer->Preroll(context);
      layer->SavePrerollSummary(*context, raster_cache_entry_count_before);
    }

    all_renderable_state_flags &= context->renderable_state_flags;
    if (all_renderable_state_flags &&
        safe_intersection_test(child_paint_bounds, layer->paint_bounds())) {
      // This will allow inheritance by a linear sequence of non-overlapping
      // children, but will fail with a grid or other arbitrary 2D layout.
      // See https://github.com/flutter/flutter/issues/93899
      all_renderable_state_flags = false;
    }
    child_paint_bounds->Join(layer->paint_bounds());

    child_has_platform_view |= context->has_platform_view;
    child_has_drawable_image_layer |= context->has_drawable_image_layer;
    child_has_punch_hole_layer |= context->has_punch_hole_layer;
    child_has_deferred_image |= context->has_deferred_image;
    child_has_cacheable_effect |= context->has_cacheable_effect;
    child_has_running_picture_animation |=
        context->has_running_picture_animation;
    child_has_running_transform_animation |=
        context->has_running_transform_animation;
  }

  context->has_platform_view = child_has_platform_view;
  context->has_drawable_image_layer = child_has_drawable_image_layer;
  context->has_punch_hole_layer = child_has_punch_hole_layer;
  context->has_deferred_image = child_has_deferred_image;
  context->has_cacheable_effect = child_has_cacheable_effect;
  context->has_running_picture_animation = child_has_running_picture_animation;
  context->has_running_transform_animation =
      child_has_running_transform_animation;
  context->renderable_state_flags = all_renderable_state_flags;

  set_subtree_has_platform_view(child_has_platform_view);
  set_subtree_has_punch_hole(child_has_punch_hole_layer);
  set_children_renderable_state_flags(all_renderable_state_flags);
  set_child_paint_bounds(*child_paint_bounds);
}

void ContainerLayer::PaintChildren(PaintContext& context) const {
  // We can no longer call FML_DCHECK here on the needs_painting(context)
  // condition as that test is only valid for the PaintContext that
  // is initially handed to a layer's Paint() method. By the time the
  // layer calls PaintChildren(), though, it may have modified the
  // PaintContext so the test doesn't work in this "context".

  // Apply any outstanding state that the children cannot individually
  // and collectively handle.
  auto restore = context.state_stack.applyState(
      child_paint_bounds(), children_renderable_state_flags());

  // Intentionally not tracing here as there should be no self-time
  // and the trace event on this common function has a small overhead.
  for (auto& layer : layers_) {
    if (layer->needs_painting(context)) {
      if (context.only_draw_punch_hole && !layer->subtree_has_punch_hole()) {
        continue;
      }
      layer->Paint(context);
    }
  }
}

#ifndef NDEBUG
void ContainerLayer::DebugDumpTree(int depth) const {
  Layer::DebugDumpTree(depth);
  for (auto& layer : layers_) {
    layer->DebugDumpTree(depth + 1);
  }
}
#endif

}  // namespace clay

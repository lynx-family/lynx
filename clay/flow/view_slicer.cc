// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/flow/view_slicer.h"

#include "base/trace/native/trace_event.h"
#include "clay/flow/embedded_views.h"
#include "clay/gfx/rendering_backend.h"

namespace clay {

std::vector<OverlayData> SliceViews(
    clay::GrCanvas* background_canvas,
    const std::vector<int64_t>& composition_order,
    const std::unordered_map<int64_t, std::unique_ptr<EmbedderViewSlice>>&
        slices,
    const std::unordered_map<int64_t, std::unique_ptr<EmbeddedViewParams>>&
        view_params) {
  TRACE_EVENT("clay", "SliceViews");
  std::vector<OverlayData> overlay_layers;
  int64_t overlay_id = 0;

  auto current_frame_view_count = composition_order.size();

  // Restore the clip context after exiting this method since it's changed
  // below.

  clay::GrAutoCanvasRestore save_restore(background_canvas, true);

  for (size_t i = 0; i < current_frame_view_count; i++) {
    int64_t view_id = composition_order[i];
    EmbedderViewSlice* slice = slices.at(view_id).get();
    if (slice->canvas() == nullptr) {
      continue;
    }

    slice->end_recording();

    EmbeddedViewParams* params = nullptr;
    if (view_params.find(view_id) != view_params.end()) {
      params = view_params.at(view_id).get();
    }
    if (params == nullptr) {
      continue;
    }

    skity::Rect full_joined_rect = skity::Rect::MakeEmpty();
    if (params->NeedsOverlayLayer()) {
      full_joined_rect = params->finalBoundingRect();
    } else {
      // Determinate if Flutter UI intersects with any of the previous
      // platform views stacked by z position.
      //
      // This is done by querying the r-tree that holds the records for the
      // picture recorder corresponding to the flow layers added after a
      // platform view layer.
      for (int j = i; j >= 0; j--) {
        int64_t current_view_id = composition_order[j];
        EmbeddedViewParams* current_view_params = nullptr;
        if (view_params.find(current_view_id) != view_params.end()) {
          current_view_params = view_params.at(current_view_id).get();
        }
        if (current_view_params == nullptr ||
            current_view_params->NeedsOverlayLayer()) {
          continue;
        }

        skity::Rect current_view_rect =
            current_view_params->finalBoundingRect();
        skity::Rect rounded_in_platform_view_rect = current_view_rect;
        rounded_in_platform_view_rect.RoundIn();

        // Ignore hits confined to a fractional edge. Join the original bounds
        // of each remaining hit so its edge pixels are preserved.
        skity::Rect partial_joined_rect = skity::Rect::MakeEmpty();
        for (const auto& rect :
             slice->searchNonOverlappingDrawnRects(current_view_rect)) {
          if (skity::Rect::Intersect(rect, rounded_in_platform_view_rect)) {
            partial_joined_rect.Join(rect);
          }
        }

        current_view_rect.RoundOut();
        if (partial_joined_rect.Intersect(current_view_rect)) {
          full_joined_rect.Join(partial_joined_rect);
        }
      }
    }

    if (!full_joined_rect.IsEmpty()) {
      // Subpixels in the platform may not align with the canvas subpixels.
      //
      // To workaround it, round the floating point bounds and make the rect
      // slightly larger.
      //
      // For example, {0.3, 0.5, 3.1, 4.7} becomes {0, 0, 4, 5}.
      full_joined_rect.RoundOut();
      overlay_layers.push_back(OverlayData{
          .rect = full_joined_rect,
          .view_id = view_id,
          .overlay_id = overlay_id++,
      });

      // Clip the background canvas, so it doesn't contain any of the pixels
      // drawn on the overlay layer.
      CANVAS_CLIP_RECT_WITH_OP(background_canvas, full_joined_rect,
                               clay::GrClipOp::kDifference);
    }
    slice->render_into(background_canvas);
  }

  // Manually trigger the DlAutoCanvasRestore before we submit the frame
  save_restore.restore();

  return overlay_layers;
}

}  // namespace clay

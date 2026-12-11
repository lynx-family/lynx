// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_FLOW_COMPOSITOR_DISPLAY_SCENE_H_
#define CLAY_FLOW_COMPOSITOR_DISPLAY_SCENE_H_

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "clay/flow/embedded_views.h"

namespace clay {
class ContainerLayer;
class Layer;
class DrawableImageLayer;
struct PaintContext;

// Immutable paint order and leaf state, independent of the source LayerTree.
// Static recordings are rasterized once; external images are resolved at each
// display frame using the existing DrawableImage registry and synchronization.
class DisplayScene {
 public:
  using Rasterize =
      std::function<GrImagePtr(EmbedderViewSlice&, const skity::Rect&)>;

  static bool CanRecord(const Layer& root);
#if ENABLE_CLAY_INSPECTOR
  static bool CanRecord(const Layer& root, int64_t required_image);
#endif
  DisplayScene(const skity::Rect& bounds, const skity::Matrix& root_transform);
  ~DisplayScene();

  void Begin(PaintContext& context);
  void RecordImage(const DrawableImageLayer& layer, PaintContext& context);
  void RecordOpacityGroup(const ContainerLayer& layer, PaintContext& context,
                          const GrPaint& paint);
  void Finish(PaintContext& context);
  bool Prepare(const Rasterize& rasterize);
  void Paint(GrCanvas* canvas, GrContext* context) const;
  bool ContainsImage(int64_t image_id) const;
#if ENABLE_CLAY_INSPECTOR
  void VisitPaintOrder(
      const std::function<void(const char*, std::optional<int64_t>)>& visitor)
      const;
#endif

 private:
  struct Entry {
#if ENABLE_CLAY_INSPECTOR
    const char* draw_kind = nullptr;
    std::optional<int64_t> external_image_id;
#endif
    std::unique_ptr<EmbedderViewSlice> recording;
    GrImagePtr image;
    skity::Rect bounds;
    std::function<void(GrCanvas*, GrContext*)> draw;
    bool can_rasterize = false;
    std::optional<int64_t> update_image_id;
  };
  const skity::Rect bounds_;
  const skity::Matrix root_transform_;
  skity::Matrix inverse_root_;
  std::unique_ptr<EmbedderViewSlice> recording_;
  std::vector<Entry> entries_;
  bool prepared_ = false;
};

}  // namespace clay
#endif  // CLAY_FLOW_COMPOSITOR_DISPLAY_SCENE_H_

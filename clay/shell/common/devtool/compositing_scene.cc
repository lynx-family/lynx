// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#if ENABLE_CLAY_INSPECTOR && defined(ENABLE_SKITY) && \
    defined(ENABLE_SKITY_CODEC)
#include <algorithm>
#include <cmath>
#include <vector>

#include "clay/common/service/service_manager.h"
#include "clay/flow/compositor/display_scene.h"
#include "clay/flow/layers/clip_path_layer.h"
#include "clay/flow/layers/clip_rect_layer.h"
#include "clay/flow/layers/clip_rrect_layer.h"
#include "clay/flow/layers/transform_layer.h"
#include "clay/fml/base64.h"
#include "clay/gfx/color_space.h"
#include "clay/shell/common/rasterizer.h"
#include "skity/codec/codec.hpp"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace clay {
namespace {
template <typename Predicate>
bool ContainsLayer(const Layer& layer, Predicate matches) {
  if (matches(layer)) return true;
  if (auto group = layer.as_container_layer()) {
    for (const auto& child : group->layers()) {
      if (ContainsLayer(*child, matches)) return true;
    }
  }
  return false;
}

struct Plane {
  const Layer* layer;
  skity::Matrix parent;
  skity::Rect clip;
  skity::Rect bounds;
  int x = 0, y = 0, width = 0, height = 0;
};

// A SaveLayer starts with transparent pixels and restores with source-over
// for these layer types. Keep its children together, even when one of them
// filters or clears what its siblings drew. A plain Save/Clip/Transform
// does not isolate the destination; neither does an elided opacity layer.
bool NeedsPriorPixels(const Layer& layer) {
  const auto kind = layer.DebugName();
  if (layer.as_punch_hole_layer() || kind == "BackdropFilterLayer") return true;
  if (kind == "ShaderMaskLayer" ||
      (kind == "ClipRectLayer" &&
       static_cast<const ClipRectLayer&>(layer).UsesSaveLayer()) ||
      (kind == "ClipRRectLayer" &&
       static_cast<const ClipRRectLayer&>(layer).UsesSaveLayer()) ||
      (kind == "ClipPathLayer" &&
       static_cast<const ClipPathLayer&>(layer).UsesSaveLayer()))
    return false;
  if (auto group = layer.as_container_layer()) {
    for (const auto& child : group->layers()) {
      if (NeedsPriorPixels(*child)) return true;
    }
  }
  return false;
}

// Decompose only state we can reproduce exactly. Paint opacity, mask, filter,
// and non-axis-aligned clip subtrees as groups using their own Paint methods.
bool Collect(const Layer& layer, skity::Matrix parent, skity::Rect clip,
             std::vector<Plane>& result) {
  auto bounds = parent.MapRect(layer.paint_bounds());
  if (!bounds.Intersect(clip)) return true;
  const auto kind = layer.DebugName();
  if (kind == "TransformLayer" || kind == "ContainerLayer" ||
      (kind == "ClipRectLayer" && parent.OnlyScaleAndTranslate() &&
       !static_cast<const ClipRectLayer&>(layer).UsesSaveLayer())) {
    if (kind == "TransformLayer") {
      parent = parent * static_cast<const TransformLayer&>(layer).GetMatrix();
    } else if (kind == "ClipRectLayer") {
      if (!clip.Intersect(parent.MapRect(
              static_cast<const ClipRectLayer&>(layer).inspector_clip())))
        return true;
    }
    for (const auto& child : layer.as_container_layer()->layers()) {
      if (!Collect(*child, parent, clip, result)) return false;
    }
    return true;
  }
  if (NeedsPriorPixels(layer)) return false;
  result.push_back({&layer, parent, clip,
                    skity::Rect::MakeLTRB(std::floor(bounds.Left()),
                                          std::floor(bounds.Top()),
                                          std::ceil(bounds.Right()),
                                          std::ceil(bounds.Bottom()))});
  return true;
}

// One texture, GPU readback and PNG for both the flat page and its planes.
// A gutter prevents bilinear sampling from bleeding into adjacent sprites.
int Pack(std::vector<Plane>& planes, int width, int page_width, int page_height,
         float scale) {
  int x = page_width + 2, y = 0, row = page_height;
  for (auto& plane : planes) {
    plane.width = std::max(1, int(std::ceil(plane.bounds.Width() * scale)));
    plane.height = std::max(1, int(std::ceil(plane.bounds.Height() * scale)));
    if (plane.width + 2 > width) return 0;
    if (x + plane.width + 1 > width) {
      x = 1;
      y += row + 2;
      row = 0;
    }
    if (y + plane.height + 1 > 4096) return 0;
    plane.x = x;
    plane.y = y;
    x += plane.width + 2;
    row = std::max(row, plane.height);
  }
  return y + row + 1;
}
}  // namespace

void Rasterizer::StopInspectorImageRecording() {
  inspector_image_timeout_.reset();
  submitted_images_.reset();
}

void Rasterizer::RenewInspectorImageRecording() {
  // A lost transport need not send LayerTree.disable. Bound the lifetime of
  // both recording and the last GPU snapshot, even if no more frames arrive.
  if (!inspector_image_timeout_) {
    inspector_image_timeout_ = std::make_unique<fml::OneshotTimer>(
        service_manager_->GetTaskRunners()->SelectTaskRunner<Owner::kRaster>());
  }
  inspector_image_timeout_->Start(fml::TimeDelta::FromSeconds(3),
                                  [this] { StopInspectorImageRecording(); });
}

std::string Rasterizer::CaptureCompositingScene(const std::string& snapshot) {
  auto* tree = GetInspectorLayerTree();
  if (!tree || !tree->root_layer() || !surface_)
    return R"({"error":"No submitted frame."})";
  // System overlay canvases are composed by the host, outside this atlas.
  // Calling ExternalViewLayer::Paint with no compositor silently drops its
  // children.
  if (ContainsLayer(*tree->root_layer(), [](const Layer& layer) {
        return layer.DebugName() == "ExternalViewLayer";
      }))
    return R"({"error":"System overlay capture is unavailable; the page contains an ExternalViewLayer."})";
  const auto size = tree->frame_size();
  if (!(size.x > 0 && size.y > 0 && size.x <= 32768 && size.y <= 32768))
    return R"({"error":"Unsupported surface dimensions."})";
  const auto viewport = skity::Rect::MakeSize(size);
  if (inspector_image_timeout_ ||
      ContainsLayer(*tree->root_layer(), [](const Layer& layer) {
        return layer.as_drawable_image_layer() != nullptr;
      })) {
    const bool starting = !inspector_image_timeout_;
    RenewInspectorImageRecording();
    if (!submitted_images_) {
      // Never sample a live producer for a submission predating inspection.
      // Request one real submission; repeated polls only renew the lease.
      if (starting && raster_frame_service_)
        raster_frame_service_->RequestRasterFrame();
      return R"({"pending":true})";
    }
  }
  std::vector<Plane> planes;
  const bool independent =
      Collect(*tree->root_layer(), skity::Matrix(), viewport, planes);
  const float page_scale = std::min(1.f, 2048.f / std::max(size.x, size.y));
  const int pw = std::ceil(size.x * page_scale),
            ph = std::ceil(size.y * page_scale);
  int aw = pw + 2;
  float scale = page_scale;
  int ah = 0;
  for (int i = 0; independent && i < 12 && planes.size() <= 1024;
       ++i, scale *= .75f) {
    int best_area = 8 * 1024 * 1024 + 1;
    for (int width : {pw + 2, std::min(4096, 2 * pw + 4), 3072, 4096}) {
      if (width < pw + 2) continue;
      const int height = Pack(planes, width, pw, ph, scale);
      if (height && width * height < best_area) {
        best_area = width * height;
        aw = width;
        ah = height;
      }
    }
    if (ah) {
      Pack(planes, aw, pw, ph, scale);
      break;
    }
  }
  const bool split = ah != 0;
  if (!split) {
    planes.clear();
    ah = ph + 1;
  }
  std::string response = R"({"error":"GPU capture unavailable."})";
  auto capture = [&] {
    auto current = surface_->MakeRenderContextCurrent();
    auto* gpu = surface_->GetContext();
    if (!current || !current->GetResult() || !gpu) return;
    DrawableImageRegistry::InspectorFrame empty;
    auto& sources = submitted_images_ ? *submitted_images_ : empty;
    sources.replay = true;
    sources.unavailable = false;
    auto replay_images = GetDrawableImageRegistry()->Inspect(&sources);
    skity::GPURenderTargetDescriptor desc;
    desc.width = aw;
    desc.height = ah;
    desc.sample_count = 1;
    desc.render_options.color_space =
        ToSkityColorSpace(compositing_frame_.output_color_space);
    auto target = gpu->CreateRenderTarget(desc);
    if (!target) return;
    auto* canvas = target->GetCanvas();
    canvas->Clear(Color::kTransparent());
    auto paint = [&](const Layer& layer) {
      LayerStateStack stack;
      stack.set_delegate(canvas);
      PaintContext ctx{.state_stack = stack,
                       .canvas = canvas,
                       .gr_context = gpu,
                       .dst_color_space = desc.render_options.color_space,
                       .compositor_state = nullptr,
                       .raster_time = compositor_context_->raster_time(),
                       .ui_time = compositor_context_->ui_time(),
                       .drawable_image_registry =
                           compositor_context_->drawable_image_registry(),
                       .raster_cache = nullptr,
                       .frame_device_pixel_ratio = tree->device_pixel_ratio()};
      if (layer.needs_painting(ctx)) layer.Paint(ctx);
    };
    canvas->Save();
    canvas->ClipRect(skity::Rect::MakeWH(pw, ph));
    canvas->Scale(page_scale, page_scale);
    const bool retained_page =
        display_compositor_ && display_compositor_->PaintRetainedScene(canvas);
    if (!retained_page) paint(*tree->root_layer());
    canvas->Restore();
    for (const auto& p : planes) {
      canvas->Save();
      canvas->ClipRect(
          skity::Rect::MakeLTRB(p.x, p.y, p.x + p.width, p.y + p.height));
      canvas->Translate(p.x, p.y);
      canvas->Scale(scale, scale);
      canvas->Translate(-p.bounds.Left(), -p.bounds.Top());
      canvas->ClipRect(p.clip);
      canvas->Concat(p.parent);
      paint(*p.layer);
      canvas->Restore();
    }
    if (sources.unavailable) {
      response =
          R"({"error":"External image from this submission is unavailable."})";
      return;
    }
    auto image = gpu->MakeSnapshot(std::move(target));
    auto pixels = image ? image->ReadPixels(gpu) : nullptr;
    auto codec = skity::Codec::MakePngCodec();
    auto png = pixels && codec ? codec->Encode(pixels.get()) : nullptr;
    if (!png || !png->Size()) return;
    std::string bytes(fml::Base64::Encode(png->RawData(), png->Size(), nullptr),
                      '\0');
    fml::Base64::Encode(png->RawData(), png->Size(), bytes.data());
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    auto rect = [&](int x, int y, int width, int height) {
      w.StartArray();
      for (int n : {x, y, width, height}) w.Int(n);
      w.EndArray();
    };
    w.StartObject();
    // Serialized with the atlas in one raster task; no intervening submissions.
    if (!snapshot.empty()) {
      w.Key("snapshot");
      w.RawValue(snapshot.data(), snapshot.size(), rapidjson::kObjectType);
    }
    w.Key("frame");
    w.Uint64(compositing_frame_.sequence);
    if (display_compositor_) {
      w.Key("displayPresent");
      w.Uint64(compositing_frame_.display_sequence);
      w.Key("displayOnly");
      w.Bool(compositing_frame_.display_only);
      w.Key("pageSource");
      w.String(retained_page ? "Retained display scene" : "Flow replay");
      if (retained_page) {
        w.Key("displayEntries");
        w.StartArray();
        display_compositor_->retained_scene()->VisitPaintOrder(
            [&](const char* kind, std::optional<int64_t> id) {
              w.StartObject();
              w.Key("kind");
              w.String(kind);
              if (id) {
                w.Key("imageId");
                w.String(std::to_string(*id).c_str());
              }
              w.EndObject();
            });
        w.EndArray();
      }
    }
    w.Key("rasterSubmitUs");
    w.Int64(compositing_frame_.raster_submit_us);
    w.Key("cacheBytes");
    const auto& cache = compositor_context_->raster_cache();
    w.Uint64(cache.layer_metrics().in_use_bytes +
             cache.picture_metrics().in_use_bytes);
    w.Key("colorSpace");
    w.String(compositing_frame_.output_color_space == kClayColorSpaceDisplayP3
                 ? "display-p3"
                 : "srgb");
    w.Key("rootId");
    w.String(std::to_string(tree->root_layer()->unique_id()).c_str());
    w.Key("page");
    rect(0, 0, pw, ph);
    w.Key("size");
    rect(0, 0, size.x, size.y);
    w.Key("atlas");
    rect(0, 0, aw, ah);
    w.Key("split");
    w.Bool(split);
    if (!independent) {
      w.Key("splitReason");
      w.String("destinationDependency");
    }
    w.Key("planes");
    w.StartArray();
    for (const auto& p : planes) {
      w.StartObject();
      w.Key("id");
      w.String(std::to_string(p.layer->unique_id()).c_str());
      w.Key("originalId");
      w.String(std::to_string(p.layer->original_layer_id()).c_str());
      w.Key("type");
      w.String(p.layer->DebugName().c_str());
      w.Key("tile");
      rect(p.x, p.y, p.width, p.height);
      auto bounds = [&](const char* key, const skity::Rect& r) {
        w.Key(key);
        w.StartArray();
        for (float v : {r.Left(), r.Top(), r.Right(), r.Bottom()}) w.Double(v);
        w.EndArray();
      };
      bounds("outputBounds", p.parent.MapRect(p.layer->paint_bounds()));
      bounds("outputClip", p.clip);
      w.Key("parentToOutput");
      w.StartArray();
      for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row) w.Double(p.parent.Get(row, column));
      w.EndArray();
      w.Key("rect");
      rect(p.bounds.Left(), p.bounds.Top(), p.bounds.Width(),
           p.bounds.Height());
      w.EndObject();
    }
    w.EndArray();
    w.Key("png");
    w.String(bytes.data(), bytes.size());
    w.EndObject();
    response.assign(buffer.GetString(), buffer.GetSize());
  };
  if (surface_->AllowsDrawingWhenGpuDisabled())
    capture();
  else
    platform_const_service_->GetIsGPUDisabledSyncSwitch()->Execute(
        fml::SyncSwitch::Handlers().SetIfFalse(capture));
  return response;
}
}  // namespace clay
#endif

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#if ENABLE_CLAY_INSPECTOR
#include <cmath>
#include <unordered_map>

#include "clay/common/service/service_manager.h"
#include "clay/flow/layers/opacity_layer.h"
#include "clay/flow/layers/picture_layer.h"
#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/shell/common/rasterizer.h"
#include "clay/shell/common/services/rasterizer_service.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/compositing/compositing_pixel_requests.h"
#include "clay/ui/compositing/pending_container_layer.h"
#include "clay/ui/rendering/render_object.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx::tasm {

namespace {
using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
using Owners = std::unordered_map<uint64_t, std::pair<std::string, int>>;

// Copy only identifiers from the UI tree. No UI object crosses to raster.
void CollectOwners(clay::PendingLayer* node, Owners& owners) {
  if (!node) return;
  if (auto layer = node->ReuseLayer()) {
    owners.emplace(layer->unique_id(),
                   std::make_pair(node->GetName(),
                                  node->Owner() ? node->Owner()->ID() : -1));
  }
  for (auto* child = node->FirstChild(); child; child = child->NextSibling()) {
    CollectOwners(child, owners);
  }
}

void WriteRect(Writer& w, const skity::Rect& rect) {
  w.StartArray();
  for (auto v : {rect.Left(), rect.Top(), rect.Right(), rect.Bottom()}) {
    if (std::isfinite(v)) {
      w.Double(v);
    } else {
      w.Null();
    }
  }
  w.EndArray();
}

void WriteLayer(Writer& w, const clay::Layer& layer, const Owners& owners) {
  auto type = layer.DebugName();
  w.StartObject();
  w.Key("id");
  w.String(std::to_string(layer.unique_id()).c_str());
  w.Key("originalId");
  w.String(std::to_string(layer.original_layer_id()).c_str());
  w.Key("type");
  w.String(type.c_str());
  w.Key("bounds");
  WriteRect(w, layer.paint_bounds());
  if (auto it = owners.find(layer.unique_id()); it != owners.end()) {
    w.Key("pendingLayer");
    w.String(it->second.first.c_str());
    if (it->second.second >= 0) {
      w.Key("viewId");
      w.Int(it->second.second);
    }
  }
  if (type == "OpacityLayer") {
    w.Key("opacity");
    w.Double(static_cast<const clay::OpacityLayer&>(layer).opacity());
  }
#ifdef ENABLE_SKITY
  if (auto* picture = layer.as_picture_layer(); picture && picture->picture()) {
    w.Key("displayListOps");
    w.Uint(picture->picture()->OpCount());
#ifdef ENABLE_SKITY_CODEC
    w.Key("canReplay");
    w.Bool(true);
#endif
  }
#endif
  w.Key("children");
  w.StartArray();
  if (auto* group = layer.as_container_layer()) {
    for (auto& child : group->layers()) WriteLayer(w, *child, owners);
  }
  w.EndArray();
  w.EndObject();
}

std::string SnapshotOnRaster(clay::Rasterizer* rasterizer, const Owners& owners,
                             const std::string& host, int page_id) {
  if (rasterizer && rasterizer->InspectorSubmissionFailed())
    return R"({"error":"No successfully submitted tree available."})";
  auto* tree = rasterizer ? rasterizer->GetInspectorLayerTree() : nullptr;
  if (!tree || !tree->root_layer()) return std::string();
  const auto& frame = rasterizer->compositing_frame();
  if (!frame.sequence) return std::string();
  rapidjson::StringBuffer buffer;
  Writer w(buffer);
  w.StartObject();
  w.Key("pageNodeId");
  w.Int(page_id);
  w.Key("frame");
  w.Uint64(frame.sequence);
  if (frame.display_requested) {
    w.Key("displayCompositor");
    w.Bool(rasterizer->UsesDisplayCompositor());
    if (rasterizer->UsesDisplayCompositor()) {
      w.Key("displayPresent");
      w.Uint64(frame.display_sequence);
      w.Key("displayOnly");
      w.Bool(frame.display_only);
      w.Key("displayOnlyCount");
      w.Uint64(frame.display_only_count);
      if (frame.image_updates) {
        w.Key("imageUpdate");
        w.StartObject();
        w.Key("count");
        w.Uint64(frame.image_updates);
        w.Key("imageId");
        w.String(std::to_string(frame.image_id).c_str());
        w.Key("hadScene");
        w.Bool(frame.had_scene);
        w.Key("matched");
        w.Bool(frame.matched_image);
        w.Key("rasterPending");
        w.Bool(frame.raster_pending);
        w.Key("outcome");
        w.String(frame.image_outcome);
        w.EndObject();
      }
    }
  }
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
  w.Key("canCaptureScene");
  w.Bool(true);
#endif
  w.Key("size");
  w.StartArray();
  w.Double(tree->frame_size().x);
  w.Double(tree->frame_size().y);
  w.EndArray();
  w.Key("backend");
#ifdef ENABLE_SKITY
  w.String("Skity");
#else
  w.String("Skia");
#endif
  if (!host.empty()) {
    w.Key("hostView");
    w.String(host.c_str());
  }
  w.Key("output");
  if (frame.path)
    w.String(frame.path);
  else
    w.Null();
  w.Key("functor");
  w.Bool(frame.functor);
  w.Key("treeReused");
  w.Bool(frame.reused);
  w.Key("frameDamage");
  if (frame.frame_damage)
    WriteRect(w, *frame.frame_damage);
  else
    w.Null();
  w.Key("bufferDamage");
  if (frame.buffer_damage)
    WriteRect(w, *frame.buffer_damage);
  else
    w.Null();
  w.Key("root");
  WriteLayer(w, *tree->root_layer(), owners);
  w.EndObject();
  return std::string(buffer.GetString());
}

Owners CopyOwners(clay::ViewContext* context) {
  Owners owners;
  CollectOwners(context->GetPageView()->render_object()->GetLayer(), owners);
  return owners;
}

CompositingFrameRequest::Result StartFrameSample(clay::ViewContext* context,
                                                 const std::string& host) {
  auto manager = context->GetServiceManager();
  if (!manager) return {};
  auto actor = manager->GetService<clay::RasterizerService>();
  if (!actor) return {};
  clay::Puppet<clay::Owner::kPlatform, clay::RasterizerService> raster(actor);
  return raster.ActWithPromise(
      [owners = CopyOwners(context), host,
       page_id = context->GetPageView()->id()](auto& svc) {
        return SnapshotOnRaster(svc.GetRasterizer(), owners, host, page_id);
      });
}
}  // namespace

bool PaintingContextClayRef::SetPaintOverlay(PaintOverlay overlay,
                                             bool enabled) {
  auto context = inspector_context_.lock();
  auto* page = context ? context->GetPageView() : nullptr;
  auto* root = page ? page->render_object() : nullptr;
  auto* renderer = root ? root->GetRenderer() : nullptr;
  if (!renderer) return false;
  if (overlay != PaintOverlay::kLayerBorders)
    renderer->SetShowPaintRects(enabled);
  if (overlay != PaintOverlay::kPaintRects) page->SetShowLayerBorders(enabled);
  return true;
}

std::string PaintingContextClayRef::QueryCompositing(CompositingQuery query,
                                                     uint64_t layer_id) {
  auto context = inspector_context_.lock();
  auto* page = context ? context->GetPageView() : nullptr;
  if (query == CompositingQuery::kEndInspection) {
    frame_request_ = {};
    if (page) page->ResetCompositingRequests();
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
    auto manager = context ? context->GetServiceManager() : nullptr;
    if (auto actor = manager ? manager->GetService<clay::RasterizerService>()
                             : nullptr) {
      clay::Puppet<clay::Owner::kPlatform, clay::RasterizerService> raster(
          actor);
      raster.Act([](auto& service) {
        if (auto* renderer = service.GetRasterizer())
          renderer->StopInspectorImageRecording();
      });
    }
#endif
    return {};
  }
  if (!page || page->id() < 0) {
    frame_request_ = {};
    return R"({"pending":true})";
  }
  if (query == CompositingQuery::kFrame) {
    return frame_request_.Poll(
        page->id(), page->inspector_page_generation(), [&] {
          return StartFrameSample(context.get(),
                                  host_query_ ? host_query_() : std::string());
        });
  }
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
  const int page_id = page->id();
  const bool scene = query == CompositingQuery::kScene;
  return page->GetCompositingPixelRequests().Poll(
      scene ? 0 : layer_id, [&]() -> clay::CompositingPixelRequests::Result {
        auto manager = context->GetServiceManager();
        auto actor =
            manager ? manager->GetService<clay::RasterizerService>() : nullptr;
        if (!actor) return {};
        clay::Puppet<clay::Owner::kPlatform, clay::RasterizerService> raster(
            actor);
        return raster.ActWithPromise(
            [layer_id, scene, page_id,
             owners = scene ? CopyOwners(context.get()) : Owners{},
             host = scene && host_query_ ? host_query_()
                                         : std::string()](auto& service) {
              auto* renderer = service.GetRasterizer();
              if (!renderer) return std::string();
              if (!scene) return renderer->ReplayPictureLayer(layer_id);
              auto snapshot = SnapshotOnRaster(renderer, owners, host, page_id);
              return snapshot.empty()
                         ? std::string(R"({"pending":true})")
                         : renderer->CaptureCompositingScene(snapshot);
            });
      });
#else
  return R"({"error":"This SDK does not expose compositing pixels."})";
#endif
}

}  // namespace lynx::tasm

#endif  // ENABLE_CLAY_INSPECTOR

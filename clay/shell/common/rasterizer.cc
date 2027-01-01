// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/rasterizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "base/include/closure.h"
#include "base/include/fml/make_copyable.h"
#include "base/include/fml/time/time_delta.h"
#include "base/include/fml/time/time_point.h"
#include "base/trace/native/trace_event.h"
#include "clay/common/graphics/persistent_cache.h"
#include "clay/common/service/service_manager.h"
#include "clay/common/trail_settings.h"
#include "clay/flow/compositor/compositor_state.h"
#if ENABLE_CLAY_INSPECTOR
#include "clay/flow/compositor/display_scene.h"
#endif
#include "clay/flow/compositor_context.h"
#include "clay/flow/frame_timings.h"
#include "clay/fml/base64.h"
#if ENABLE_CLAY_INSPECTOR && defined(ENABLE_SKITY) && \
    defined(ENABLE_SKITY_CODEC)
#include "clay/flow/layers/picture_layer.h"
#include "skity/codec/codec.hpp"
#endif
#include "clay/gfx/rendering_backend.h"
#include "clay/shell/common/serialization_callbacks.h"
#include "clay/ui/common/frame_timing_collector.h"
#include "clay/ui/common/isolate.h"
#include "clay/ui/resource/gpu_resource_cache.h"
#include "core/base/trace/trace_event_def.h"

namespace clay {

namespace {
template <typename Callback>
void RunWithGpuAccess(const Surface& surface,
                      const PlatformConstService& platform, Callback callback) {
  if (surface.AllowsDrawingWhenGpuDisabled()) {
    callback();
  } else {
    platform.GetIsGPUDisabledSyncSwitch()->Execute(
        fml::SyncSwitch::Handlers().SetIfFalse(callback));
  }
}
}  // namespace

// The rasterizer will tell Skia to purge cached resources that have not been
// used within this interval.
#ifndef ENABLE_SKITY
static constexpr std::chrono::milliseconds kSkiaCleanupExpiration(15000);
#endif  // ENABLE_SKITY

uint32_t GetRasterCacheSampleCount(const Settings& settings) {
  return settings.msaa_samples > 1 ? settings.msaa_samples : 1;
}

Rasterizer::Rasterizer(std::shared_ptr<clay::ServiceManager> service_manager)
    : service_manager_(service_manager),
      platform_const_service_(
          service_manager->GetService<PlatformConstService>()),
      raster_frame_service_(service_manager->GetService<RasterFrameService>()),
      instrumentation_service_(
          service_manager->GetService<InstrumentationService>()),
      compositor_service_(service_manager->GetService<CompositorService>()),
      compositor_context_(std::make_unique<clay::CompositorContext>(*this)),
      user_override_resource_cache_bytes_(false),
      raster_time_(std::make_shared<FixedRefreshRateStopwatch>()),
      frame_total_time_(std::make_shared<FixedRefreshRateStopwatch>()),
      weak_factory_(this) {
  FML_DCHECK(compositor_context_);
}

Rasterizer::~Rasterizer() {
  // Some gpu objects (like GrDirectContext lives with PageView) may be unrefed
  // after last `Drain()` in `Rasterizer::Teardown()`. So drain again.
  if (unref_queue_) {
    unref_queue_->Drain();
    // Initiate StartAutoPendingDrain after the Rasterizer destructor.
    // This is necessary because some objects containing GPUObject types are
    // reset after the Rasterizer is destructed. For instance, the LayerTree
    // member of the RasterService is reset post-destruction. Additionally, this
    // step accounts for Images that are referenced across multiple pages,
    // ensuring that all associated resources are properly managed and released.
    unref_queue_->StartAutoPendingDrain();
  }
}

fml::WeakPtr<Rasterizer> Rasterizer::GetWeakPtr() const {
  return weak_factory_.GetWeakPtr();
}

void Rasterizer::Setup(std::unique_ptr<Surface> surface) {
  if (display_compositor_) {
    Teardown();
  }
  const bool use_shared_image = SharedImageSurface::IsSupported(surface.get());
  if (platform_const_service_->IsDisplayCompositorEnabled() && surface &&
      (use_shared_image || !surface->GetContext())) {
    display_compositor_ = std::make_unique<DisplayCompositor>(
        std::move(surface), compositor_service_);
    surface_ = std::make_unique<SharedImageSurface>(
        display_compositor_->surface(),
        GetRasterCacheSampleCount(platform_const_service_->GetSettings()), true,
        use_shared_image ? SharedImageSurface::Storage::kSharedImage
                         : SharedImageSurface::Storage::kSnapshot);
  } else {
    surface_ = std::move(surface);
  }
  last_ignore_raster_cache_.store(false, std::memory_order_relaxed);

  if (max_cache_bytes_.has_value()) {
    SetResourceCacheMaxBytes(max_cache_bytes_.value(),
                             user_override_resource_cache_bytes_);
  }

  auto context_switch = surface_->MakeRenderContextCurrent();
  if (context_switch->GetResult()) {
    compositor_context_->OnGrContextCreated();
  }
}

void Rasterizer::Teardown() {
  if (surface_) {
    auto context_switch = surface_->MakeRenderContextCurrent();
    if (context_switch->GetResult()) {
      compositor_context_->OnGrContextDestroyed();
      if ([[maybe_unused]] auto* context = surface_->GetContext()) {
#ifndef ENABLE_SKITY
        context->purgeUnlockedResources(/*scratchResourcesOnly=*/false);
#endif  // ENABLE_SKITY
        if (unref_queue_) {
          unref_queue_->Drain();
        }
      }
    }
    surface_.reset();
  }
  display_compositor_.reset();
#if ENABLE_CLAY_INSPECTOR
  pending_display_image_.reset();
  compositing_frame_ = {};
  submitted_tree_ = nullptr;
  inspector_submission_failed_ = false;
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
  StopInspectorImageRecording();
#endif
#endif

  last_layer_tree_.reset();
  last_ignore_raster_cache_.store(false, std::memory_order_relaxed);
}

void Rasterizer::CleanForRecycle() {
#if ENABLE_CLAY_INSPECTOR
  pending_display_image_.reset();
  compositing_frame_ = {};
  submitted_tree_ = nullptr;
  inspector_submission_failed_ = false;
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
  StopInspectorImageRecording();
#endif
#endif
  user_override_resource_cache_bytes_ = false;
  last_layer_tree_.reset();
  last_ignore_raster_cache_.store(false, std::memory_order_relaxed);
  compositor_context_ = std::make_unique<clay::CompositorContext>(*this);
  if (unref_queue_) {
    unref_queue_->Drain();
    unref_queue_->StartAutoPendingDrain();
  }
}

void Rasterizer::NotifyLowMemoryWarning() const {
  if (!surface_) {
    FML_DLOG(INFO)
        << "Rasterizer::NotifyLowMemoryWarning called with no surface.";
    return;
  }
  auto context = surface_->GetContext();
  if (!context) {
    FML_DLOG(INFO)
        << "Rasterizer::NotifyLowMemoryWarning called with no GrContext.";
    return;
  }
  auto context_switch = surface_->MakeRenderContextCurrent();
  if (!context_switch->GetResult()) {
    return;
  }
#ifndef ENABLE_SKITY
  context->performDeferredCleanup(std::chrono::milliseconds(0));
#endif  // ENABLE_SKITY
  compositor_context_->raster_cache().Clear();
}

std::shared_ptr<DrawableImageRegistry> Rasterizer::GetDrawableImageRegistry() {
  return compositor_context_->drawable_image_registry();
}

clay::LayerTree* Rasterizer::GetLastLayerTree() {
  return last_layer_tree_.get();
}

#if ENABLE_CLAY_INSPECTOR && defined(ENABLE_SKITY) && \
    defined(ENABLE_SKITY_CODEC)
namespace {
const PictureLayer* FindPicture(const Layer* layer, uint64_t id) {
  if (!layer) return nullptr;
  if (layer->unique_id() == id) return layer->as_picture_layer();
  if (const auto* group = layer->as_container_layer()) {
    for (const auto& child : group->layers()) {
      if (auto* match = FindPicture(child.get(), id)) return match;
    }
  }
  return nullptr;
}
}  // namespace

std::string Rasterizer::ReplayPictureLayer(uint64_t layer_id) {
  if (InspectorSubmissionFailed())
    return R"({"error":"No successfully submitted tree available."})";
  const auto* layer = FindPicture(
      last_layer_tree_ ? last_layer_tree_->root_layer() : nullptr, layer_id);
  if (!layer) return R"({"error":"Layer replaced. Refresh the layer tree."})";
  const auto picture = layer->picture();
  if (!picture || picture->Empty()) return R"({"error":"Empty DisplayList."})";
  const auto bounds = picture->GetBounds();
  const double left = std::floor(bounds.Left()), top = std::floor(bounds.Top());
  const double w = std::ceil(bounds.Right()) - left;
  const double h = std::ceil(bounds.Bottom()) - top;
  if (!std::isfinite(w) || !std::isfinite(h) || w <= 0 || h <= 0) {
    return R"({"error":"No finite pixel bounds."})";
  }
  if (!surface_) return R"({"error":"Raster surface unavailable."})";
  std::string response = R"({"error":"GPU replay unavailable."})";
  RunWithGpuAccess(*surface_, *platform_const_service_, [&] {
    auto current = surface_->MakeRenderContextCurrent();
    auto* gpu = surface_->GetContext();
    if (!current || !current->GetResult() || !gpu) return;
    // Preserve individual recording pixels unless the readback itself is too
    // large. A long, narrow text layer need not lose detail like a square one.
    const double scale = std::min(
        {1.0, 4096.0 / std::max(w, h), std::sqrt((4.0 * 1024 * 1024) / w / h)});
    skity::GPURenderTargetDescriptor desc;
    desc.width = std::max(1.0, std::ceil(w * scale));
    desc.height = std::max(1.0, std::ceil(h * scale));
    desc.sample_count = 1;
    auto target = gpu->CreateRenderTarget(desc);
    if (!target) return;
    auto* canvas = target->GetCanvas();
    canvas->Clear(Color::kTransparent());
    canvas->Scale(scale, scale);
    canvas->Translate(-left, -top);
    picture->Draw(canvas);
    const auto image = gpu->MakeSnapshot(std::move(target));
    const auto pixels = image ? image->ReadPixels(gpu) : nullptr;
    const auto codec = skity::Codec::MakePngCodec();
    const auto png = pixels && codec ? codec->Encode(pixels.get()) : nullptr;
    if (!png || !png->Size()) return;
    std::string base64(
        fml::Base64::Encode(png->RawData(), png->Size(), nullptr), '\0');
    fml::Base64::Encode(png->RawData(), png->Size(), base64.data());
    response = "{\"layerId\":\"" + std::to_string(layer_id) +
               "\",\"width\":" + std::to_string(desc.width) +
               ",\"height\":" + std::to_string(desc.height) + ",\"png\":\"" +
               base64 + "\"}";
  });
  return response;
}
#endif

bool Rasterizer::CanPresentImage(int64_t image_id) const {
  return display_compositor_ && display_compositor_->CanPresentImage(image_id);
}

#if ENABLE_CLAY_INSPECTOR
bool Rasterizer::NotifyImageFrameAvailable(int64_t id, bool raster_pending) {
  if (!display_compositor_) return false;
  const bool matched = CanPresentImage(id);
  pending_display_image_ = id;
  auto& frame = compositing_frame_;
  ++frame.image_updates;
  frame.image_id = id;
  frame.had_scene = display_compositor_->retained_scene() != nullptr;
  frame.matched_image = matched;
  frame.raster_pending = raster_pending;
  frame.image_outcome = "Pending";
  frame.image_outcome_pending = true;
  return matched;
}

void Rasterizer::TraceImageDraw(const char* outcome) {
  if (compositing_frame_.image_outcome_pending) {
    compositing_frame_.image_outcome = outcome;
    compositing_frame_.image_outcome_pending = false;
  }
}
#endif

void Rasterizer::ClearDisplay() {
#if ENABLE_CLAY_INSPECTOR
  inspector_submission_failed_ = true;
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
  StopInspectorImageRecording();
#endif
  pending_display_image_.reset();
  // Do not attribute a recycled page's texture notification to the new page.
  compositing_frame_.image_updates = 0;
  compositing_frame_.image_outcome_pending = false;
#endif
  if (display_compositor_) {
    auto current = display_compositor_->surface()->MakeRenderContextCurrent();
    display_compositor_->Clear();
  }
}

bool Rasterizer::DrawDisplay(fml::TimePoint presentation_time) {
  if (!display_compositor_ || !next_frame_snapshot_callbacks_.empty()) {
    return false;
  }
  TRACE_EVENT("clay", "Rasterizer::DrawDisplay");
  bool presented = false;
  RunWithGpuAccess(*surface_, *platform_const_service_, [&] {
#if ENABLE_CLAY_INSPECTOR && defined(ENABLE_SKITY) && \
    defined(ENABLE_SKITY_CODEC)
    DrawableImageRegistry::InspectorFrame images;
    auto record = GetDrawableImageRegistry()->Inspect(
        inspector_image_timeout_ ? &images : nullptr);
#endif
    SurfaceFrame::SubmitInfo info;
    if (presentation_time > fml::TimePoint::Now()) {
      info.presentation_time = presentation_time;
    }
    presented = display_compositor_->Present(info);
#if ENABLE_CLAY_INSPECTOR && defined(ENABLE_SKITY) && \
    defined(ENABLE_SKITY_CODEC)
    if (inspector_image_timeout_ && presented && !inspector_submission_failed_)
      submitted_images_ = std::move(images);
#endif
  });
#if ENABLE_CLAY_INSPECTOR
  if (presented) {
    pending_display_image_.reset();
    ++compositing_frame_.display_sequence;
    ++compositing_frame_.display_only_count;
    compositing_frame_.display_only = true;
  }
#endif
  if (presented) FireNextFrameCallbackIfPresent();
  return presented;
}

RasterStatus Rasterizer::DrawLastLayerTree() {
  if (!last_layer_tree_ || !surface_) {
    return RasterStatus::kFailed;
  }
  return DrawToSurface(nullptr, *last_layer_tree_);
}

RasterStatus Rasterizer::Draw(std::shared_ptr<LayerTree> layer_tree,
                              std::unique_ptr<FrameTimingsRecorder> recorder,
                              LayerTreeDiscardCallback discard_callback,
                              bool report_instrumentation) {
  TRACE_EVENT("clay", "GPURasterizer::Draw");
  fml::ScopedCleanupClosure instrumentation;
  if (report_instrumentation) {
    instrumentation.SetClosure([this] {
      instrumentation_service_.Act([](auto& impl) {
        impl.GetFrameTimingCollector()
            ->InsertFocusChangedUntilFirstRasterFinish();
        impl.GetFrameTimingCollector()->SetReceivedFocusTime(
            0, clay::FocusManager::Direction::kUnknown);
      });
    });
  }

  FML_DCHECK(service_manager_->GetTaskRunners()
                 ->SelectTaskRunner<clay::Owner::kRaster>()
                 ->RunsTasksOnCurrentThread());

  // Retained texture or animation updates can redraw the already committed
  // tree while a screenshot is waiting for a new commit.
  const bool notify_snapshots =
      !display_compositor_ || layer_tree != last_layer_tree_;
  RasterStatus raster_status = RasterStatus::kFailed;
  if (discard_callback(*layer_tree.get())) {
    raster_status = RasterStatus::kDiscarded;
  } else {
    raster_status = DoDraw(std::move(recorder), std::move(layer_tree));
  }

  if (raster_status == RasterStatus::kSuccess && notify_snapshots) {
    FireNextFrameSnapshotCallbackIfPresent();
  }
  return raster_status;
}

fml::RefPtr<PaintImage> Rasterizer::MakeRasterSnapshot(
    std::unique_ptr<LayerTree> layer_tree) {
  return TakeScreenshot(std::move(layer_tree), surface_.get(),
                        compositor_context_.get());
}

fml::RefPtr<PaintImage> Rasterizer::MakeRasterSnapshot(GrPicturePtr picture,
                                                       skity::Vec2 size) {
  return TakeScreenshot(picture, size);
}

fml::Milliseconds Rasterizer::GetFrameBudget() const {
  return platform_const_service_->GetFrameBudget();
}

RasterStatus Rasterizer::DoDraw(
    std::unique_ptr<FrameTimingsRecorder> frame_timings_recorder,
    std::shared_ptr<clay::LayerTree> layer_tree) {
  TRACE_EVENT_WITH_FRAME_NUMBER(frame_timings_recorder, "clay",
                                "Rasterizer::DoDraw");
  FML_DCHECK(service_manager_->GetTaskRunners()
                 ->SelectTaskRunner<clay::Owner::kRaster>()
                 ->RunsTasksOnCurrentThread());
  if (!layer_tree || !surface_) {
    return RasterStatus::kFailed;
  }

#ifndef ENABLE_SKITY
  PersistentCache* persistent_cache = PersistentCache::GetCacheForProcess();
  persistent_cache->ResetStoredNewShaders();
#endif  // ENABLE_SKITY

  bool need_next_animation_frame = false;
  if (layer_tree->HasAnimations()) {
    if (last_layer_tree_ != layer_tree) {
      layer_tree->MergeAnimations(last_layer_tree_.get());
    }
    const int64_t frame_time = frame_timings_recorder->GetVsyncTargetTime()
                                   .ToEpochDelta()
                                   .ToMilliseconds();
    need_next_animation_frame = !layer_tree->DoAnimations(frame_time);
  }

  RasterStatus raster_status =
      DrawToSurface(frame_timings_recorder.get(), *layer_tree);

  // In order to release the `SkiaGPUObject`s held by the `LayerTree`s in time.
  fml::ScopedCleanupClosure unref_queue_drain([unref_queue = unref_queue_] {
    if (unref_queue) {
      unref_queue->Drain();
    }
  });

  if (raster_status == RasterStatus::kSuccess) {
    if (last_layer_tree_ != layer_tree && !!last_layer_tree_) {
      last_layer_tree_->ResetServiceManagerForAnimation();
    }
    last_layer_tree_ = std::move(layer_tree);
  } else if (raster_status == RasterStatus::kDiscarded ||
             raster_status == RasterStatus::kFailed) {
    return raster_status;
  }
#ifndef ENABLE_SKITY
  if (persistent_cache->IsDumpingSkp() &&
      persistent_cache->StoredNewShaders()) {
    auto screenshot = ScreenshotLastLayerTree(
        ScreenshotData::ScreenshotType::SkiaPicture, false);
    persistent_cache->DumpSkp(*screenshot.data);
  }
#endif  // ENABLE_SKITY

  // TODO(liyuqian): in Fuchsia, the rasterization doesn't finish when
  // Rasterizer::DoDraw finishes. Future work is needed to adapt the timestamp
  // for Fuchsia to capture SceneUpdateContext::ExecutePaintTasks.
  instrumentation_service_.Act(
      [time = frame_timings_recorder->GetRecordedTime()](auto& impl) {
        impl.OnFrameRasterized(time);
      });

  if (need_next_animation_frame) {
    raster_frame_service_->RequestRasterFrame();
  }

// SceneDisplayLag events are disabled on Fuchsia.
// see: https://github.com/flutter/flutter/issues/56598
#if !defined(OS_FUCHSIA)
#if FLUTTER_TIMELINE_ENABLED
  const fml::TimePoint raster_finish_time =
      frame_timings_recorder->GetRasterEndTime();
  fml::TimePoint frame_target_time =
      frame_timings_recorder->GetVsyncTargetTime();
  if (raster_finish_time > frame_target_time) {
    fml::TimePoint latest_frame_target_time =
        delegate_.GetLatestFrameTargetTime();
    const auto frame_budget_millis = delegate_.GetFrameBudget().count();
    if (latest_frame_target_time < raster_finish_time) {
      latest_frame_target_time =
          latest_frame_target_time +
          fml::TimeDelta::FromMillisecondsF(frame_budget_millis);
    }
    const auto frame_lag =
        (latest_frame_target_time - frame_target_time).ToMillisecondsF();
    const int vsync_transitions_missed = round(frame_lag / frame_budget_millis);
    fml::tracing::TraceEventAsyncComplete(
        "clay",                       // category
        "SceneDisplayLag",            // name
        raster_finish_time,           // begin_time
        latest_frame_target_time,     // end_time
        "frame_target_time",          // arg_key_1
        frame_target_time,            // arg_val_1
        "current_frame_target_time",  // arg_key_2
        latest_frame_target_time,     // arg_val_2
        "vsync_transitions_missed",   // arg_key_3
        vsync_transitions_missed      // arg_val_3
    );                                // NOLINT
  }
#endif
#endif

  return raster_status;
}

RasterStatus Rasterizer::DrawToSurface(
    FrameTimingsRecorder* frame_timings_recorder, clay::LayerTree& layer_tree) {
  TRACE_EVENT("clay", "Rasterizer::DrawToSurface");
  FML_DCHECK(surface_);
#if ENABLE_CLAY_INSPECTOR
  // Preroll and animation can mutate even a reused tree. If submission
  // fails we cannot safely label it with the previous submission number.
  inspector_submission_failed_ = true;
#endif

  if (frame_timings_recorder) {
    instrumentation_service_.Act(
        [raster_time = raster_time_, now = fml::TimePoint::Now()](auto& impl) {
          if (impl.GetFrameTimingCollector()->IsRecordingFirstFramePerf()) {
            impl.GetFrameTimingCollector()->BeginRecord(
                clay::Perf::kFirstRasterCost);
          } else {
            raster_time->Start(now);
          }
        });
  }

  RasterStatus raster_status = RasterStatus::kDiscarded;
  RunWithGpuAccess(*surface_, *platform_const_service_, [&] {
    raster_status = DrawToSurfaceUnsafe(frame_timings_recorder, layer_tree);
  });

  if (frame_timings_recorder) {
    layer_tree.AppendFrameTimings(frame_timings_recorder->TakeFrameTimings(),
                                  true);
  }
  return raster_status;
}

/// Unsafe because it assumes we have access to the GPU which isn't the case
/// when iOS is backgrounded, for example.
/// \see Rasterizer::DrawToSurface
RasterStatus Rasterizer::DrawToSurfaceUnsafe(
    FrameTimingsRecorder* frame_timings_recorder, clay::LayerTree& layer_tree) {
  FML_DCHECK(surface_);

#if ENABLE_CLAY_INSPECTOR
  // A new tree normally goes straight to the output. If an image update was
  // coalesced with this commit, record the new geometry on this raster so the
  // next image frame can present it. Never reuse the previous tree's scene.
  const bool new_tree =
      last_layer_tree_ && last_layer_tree_.get() != &layer_tree;
  const bool draw_directly =
      display_compositor_ && new_tree &&
      !(pending_display_image_ && layer_tree.root_layer() &&
        DisplayScene::CanRecord(*layer_tree.root_layer(),
                                *pending_display_image_));
#else
  const bool draw_directly = display_compositor_ && last_layer_tree_ &&
                             last_layer_tree_.get() != &layer_tree;
#endif
  auto* draw_surface =
      draw_directly ? display_compositor_->surface() : surface_.get();
  const bool use_display_compositor = display_compositor_ && !draw_directly;

  if (frame_timings_recorder) {
    frame_timings_recorder->RecordFrameTime(FrameTimingKey::kDoDrawStart);
    compositor_context_->ui_time().SetLapTime(
        frame_timings_recorder->GetBuildDuration());
  }

  std::unique_ptr<SurfaceFrame> frame = nullptr;
  {
    TRACE_EVENT("clay", "GPURasterizer::AcquireFrame");
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordFrameTime(
          FrameTimingKey::kAcquireFrameStart);
    }
    frame = draw_surface->AcquireFrame(layer_tree.frame_size());
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordFrameTime(FrameTimingKey::kAcquireFrameEnd);
    }
  }
  if (frame == nullptr) {
    // Retry the active tree on the next frame signal, even for static content.
    if (draw_surface->HasPendingReleaseFence() && raster_frame_service_) {
      raster_frame_service_->RequestRasterFrame();
    }
    return RasterStatus::kFailed;
  }
  if (frame->framebuffer_info().color_space_changed) {
    compositor_context_->raster_cache().Clear();
  }
  auto compositor_state =
      std::make_unique<CompositorState>(layer_tree.frame_size());

  if (frame_timings_recorder) {
    instrumentation_service_.Act(
        [supports_partial_repaint =
             frame->framebuffer_info().supports_partial_repaint](auto& impl) {
          if (impl.GetFrameTimingCollector()->IsRecordingFirstFramePerf()) {
            impl.GetFrameTimingCollector()->InsertRecord(
                clay::Perf::kEnablePartialRepaint, supports_partial_repaint);
          }
        });
  }

  auto compositor_frame = compositor_context_->AcquireFrame(
      draw_surface->GetContext(),             // skia GrContext
      frame->GetCanvas(),                     // root surface canvas
      compositor_state.get(),                 // compositor state
      draw_surface->GetRootTransformation(),  // root surface transformation
      frame_timings_recorder != nullptr,      // instrumentation enabled
      frame->framebuffer_info()
          .supports_readback,  // surface supports pixel reads
      GetRasterCacheSampleCount(platform_const_service_->GetSettings()));

  if (compositor_frame) {
    compositor_frame->set_output_color_space(
        frame->framebuffer_info().color_space);
    compositor_context_->raster_cache().BeginFrame();
#if ENABLE_CLAY_INSPECTOR
    const auto inspector_raster_start = fml::TimePoint::Now();
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
    DrawableImageRegistry::InspectorFrame images;
    auto record_images = GetDrawableImageRegistry()->Inspect(
        inspector_image_timeout_ ? &images : nullptr);
#endif
#endif
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordRasterStart(fml::TimePoint::Now());
    }

    std::optional<FrameDamage> damage;
    if (frame->framebuffer_info().supports_partial_repaint) {
      damage.emplace();
      if (frame->framebuffer_info().existing_damage &&
          (!display_compositor_ ||
           (last_layer_tree_ &&
            !last_layer_tree_->paint_region_map().empty()))) {
        damage->SetPreviousLayerTree(last_layer_tree_.get());
        damage->AddAdditionalDamage(*frame->framebuffer_info().existing_damage);
        damage->SetClipAlignment(
            frame->framebuffer_info().horizontal_clip_alignment,
            frame->framebuffer_info().vertical_clip_alignment);
      }
    }

    last_memory_strategy_ =
        render_settings_ && render_settings_->ShouldLowMemoryUsage();
#if defined(OS_ANDROID) || defined(OS_IOS)
    const bool force_ignore_raster_cache =
        clay::setting::CLAY_FORCE_IGNORE_RASTER_CACHE.value();
#else
    const bool force_ignore_raster_cache = false;
#endif
    bool ignore_raster_cache;
    if (force_ignore_raster_cache) {
      ignore_raster_cache = true;
    } else {
      ignore_raster_cache =
          last_memory_strategy_ || !draw_surface->EnableRasterCache() ||
          (render_settings_ && render_settings_->IgnoreRasterCache());
    }

    bool last_ignore_raster_cache =
        last_ignore_raster_cache_.load(std::memory_order_relaxed);
    if (ignore_raster_cache && !last_ignore_raster_cache) {
      // Clear once when entering bypass mode so stale cache state is not
      // carried into subsequent frames.
      compositor_context_->raster_cache().Clear();
    }
    last_ignore_raster_cache_.store(ignore_raster_cache,
                                    std::memory_order_relaxed);
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordFrameTime(FrameTimingKey::kRasterStart);
    }
    RasterStatus raster_status = compositor_frame->Raster(
        layer_tree, ignore_raster_cache, damage ? &*damage : nullptr,
        Color::kTransparent().Value(), use_display_compositor, [&] {
          frame->Prepare(damage ? damage->GetBufferDamage() : std::nullopt);
        });
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordFrameTime(FrameTimingKey::kRasterEnd);
      const auto timestamp =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::system_clock::now().time_since_epoch())
              .count();
      instrumentation_service_.Act([timestamp](auto& impl) {
        if (impl.GetFrameTimingCollector()->IsRecordingFirstFramePerf()) {
          impl.GetFrameTimingCollector()->InsertRecord(
              clay::Perf::kFirstRasterEnd, timestamp);
          impl.GetFrameTimingCollector()->EndRecord(
              clay::Perf::kFirstRasterCost);
        }
      });
    }
    if (raster_status == RasterStatus::kFailed) {
      return raster_status;
    }

    SurfaceFrame::SubmitInfo submit_info;
    // TODO (https://github.com/flutter/flutter/issues/105596):  // NOLINT
    // this can be in the past and might need to get snapped to future as this
    // frame could have been resubmitted. `presentation_time` on `submit_info`
    // is not set in this case.
    if (frame_timings_recorder) {
      const auto presentation_time =
          frame_timings_recorder->GetVsyncTargetTime();
      if (presentation_time > fml::TimePoint::Now()) {
        submit_info.presentation_time = presentation_time;
      }
    }
    if (damage) {
      submit_info.frame_damage = damage->GetFrameDamage();
      submit_info.buffer_damage = damage->GetBufferDamage();
    }

    frame->set_submit_info(submit_info);
#if ENABLE_CLAY_INSPECTOR
    const auto submitted_color_space = frame->framebuffer_info().color_space;
    bool inspector_submitted = true;
#endif
    {
      TRACE_EVENT("clay", "GPURasterizer::SubmitFrame");
      if (frame_timings_recorder) {
        frame_timings_recorder->RecordFrameTime(
            FrameTimingKey::kSubmitFrameStart);
      }
      bool submitted = false;
      if (use_display_compositor) {
#if ENABLE_CLAY_INSPECTOR
        const bool scene = !!compositor_state->GetDisplayScene();
#endif
        const bool rasterized =
            compositor_state->GetDisplayScene() || frame->Submit();
        auto* raster_surface = static_cast<SharedImageSurface*>(surface_.get());
        if (!rasterized ||
            !display_compositor_->Present(
                raster_surface->backing(), submit_info,
                std::move(compositor_state), raster_surface->image())) {
          // The display compositor can acquire the output FBO after the
          // offscreen raster has already succeeded.
          if (rasterized &&
              display_compositor_->surface()->HasPendingReleaseFence() &&
              raster_frame_service_) {
            raster_frame_service_->RequestRasterFrame();
          }
          compositor_context_->raster_cache().EndFrame();
          return RasterStatus::kFailed;
        }
        // A shared-image raster does not update the direct surface's damage.
        layer_tree.paint_region_map().clear();
#if ENABLE_CLAY_INSPECTOR
        compositing_frame_.path = scene                       ? "Display scene"
                                  : raster_surface->backing() ? "Shared image"
                                                              : "Snapshot";
        ++compositing_frame_.display_sequence;
#endif
        submitted = true;
      } else {
        if (draw_directly) display_compositor_->Clear();
        submitted = compositor_service_->SubmitFrame(
            draw_surface->GetContextPtr(), std::move(frame),
            std::move(compositor_state));
        if (draw_directly && !submitted) {
          compositor_context_->raster_cache().EndFrame();
          return RasterStatus::kFailed;
        }
#if ENABLE_CLAY_INSPECTOR
        inspector_submitted = submitted;
        if (submitted) compositing_frame_.path = "Surface";
        if (draw_directly && submitted) ++compositing_frame_.display_sequence;
#endif
      }
#if ENABLE_CLAY_INSPECTOR
      if (inspector_submitted && raster_status == RasterStatus::kSuccess) {
        submitted_tree_ = &layer_tree;
        inspector_submission_failed_ = false;
#if defined(ENABLE_SKITY) && defined(ENABLE_SKITY_CODEC)
        if (inspector_image_timeout_) submitted_images_ = std::move(images);
#endif
        ++compositing_frame_.sequence;
        compositing_frame_.display_requested =
            platform_const_service_->IsDisplayCompositorEnabled();
        compositing_frame_.display_only = false;
        compositing_frame_.raster_submit_us =
            (fml::TimePoint::Now() - inspector_raster_start).ToMicroseconds();
        compositing_frame_.reused = last_layer_tree_.get() == &layer_tree;
#ifdef OS_ANDROID
        compositing_frame_.functor =
            platform_const_service_->GetSettings().enable_sync_compositor;
#endif
        compositing_frame_.frame_damage = submit_info.frame_damage;
        compositing_frame_.output_color_space = submitted_color_space;
        compositing_frame_.buffer_damage = submit_info.buffer_damage;
        pending_display_image_.reset();
      }
#endif
      if (submitted && !has_traced_first_successful_submit_) {
        has_traced_first_successful_submit_ = true;
        TRACE_EVENT_INSTANT(
            "clay", CLAY_STARTUP_FIRST_FRAME_SUBMITTED, "frame_number",
            frame_timings_recorder ? frame_timings_recorder->GetFrameNumber()
                                   : 0);
      }
      if (frame_timings_recorder) {
        frame_timings_recorder->RecordFrameTime(
            FrameTimingKey::kSubmitFrameEnd);
      }
    }
    compositor_context_->raster_cache().EndFrame();
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordRasterEnd(
          &compositor_context_->raster_cache());
    }

    FireNextFrameCallbackIfPresent();

    if (unref_queue_) {
      unref_queue_->Drain();
    }

    if (frame_timings_recorder) {
      const fml::TimePoint now = fml::TimePoint::Now();
      const auto timestamp =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::system_clock::now().time_since_epoch())
              .count();
      instrumentation_service_.Act(
          [raster_time = raster_time_, frame_total_time = frame_total_time_,
           now, lap_time = now - frame_timings_recorder->GetBuildStartTime(),
           sync_compositor =
               platform_const_service_->GetSettings().enable_sync_compositor,
           timestamp](auto& impl) {
            if (impl.GetFrameTimingCollector()->IsRecordingFirstFramePerf() &&
                !sync_compositor) {
              impl.GetFrameTimingCollector()->InsertRecord(
                  clay::Perf::kFirstPresentEnd, timestamp);
            } else {
              raster_time->Stop(now);
              impl.GetFrameTimingCollector()->InsertRasterRecord(*raster_time);
              frame_total_time->SetLapTime(lap_time);
              impl.GetFrameTimingCollector()->InsertFrameTotalCostRecord(
                  *frame_total_time);
            }
          });
    }
    if (surface_->GetContext()) {
#ifndef ENABLE_SKITY
      surface_->GetContext()->performDeferredCleanup(kSkiaCleanupExpiration);
#endif  // ENABLE_SKITY
    }
    if (auto* info = compositor_context_->GetRasterCacheInfo()) {
      instrumentation_service_.Act([raster_cache_info = *info](auto& impl) {
        impl.UpdateRasterCacheInfo(raster_cache_info);
      });
    }
    if (frame_timings_recorder) {
      frame_timings_recorder->RecordFrameTime(FrameTimingKey::kDoDrawEnd);
    }
    return raster_status;
  }

  return RasterStatus::kFailed;
}

ScreenshotData Rasterizer::ScreenshotDisplayScene(uint32_t background_color) {
  if (!display_compositor_) return {};
  ScreenshotData result;
  RunWithGpuAccess(*surface_, *platform_const_service_, [&] {
    result = display_compositor_->Screenshot(background_color);
  });
  return result;
}

ScreenshotData Rasterizer::ScreenshotLastLayerTree(
    ScreenshotData::ScreenshotType type, bool base64_encode,
    uint32_t background_color) {
  auto* layer_tree = GetLastLayerTree();
  return TakeScreenshotWithBase64(layer_tree, type, surface_.get(),
                                  compositor_context_.get(), base64_encode,
                                  background_color);
}

void Rasterizer::AddNextFrameCallback(const fml::closure& callback) {
  next_frame_callbacks_.push_back(callback);
}

uint64_t Rasterizer::AddNextFrameSnapshotCallback(
    const fml::closure& callback) {
  const uint64_t callback_id = next_frame_snapshot_callback_id_++;
  next_frame_snapshot_callbacks_.emplace_back(callback_id, callback);
  return callback_id;
}

void Rasterizer::CompleteNextFrameSnapshotCallback(uint64_t callback_id) {
  auto callback = std::find_if(
      next_frame_snapshot_callbacks_.begin(),
      next_frame_snapshot_callbacks_.end(),
      [callback_id](const auto& entry) { return entry.first == callback_id; });
  if (callback == next_frame_snapshot_callbacks_.end()) {
    return;
  }
  fml::closure closure = std::move(callback->second);
  next_frame_snapshot_callbacks_.erase(callback);
  if (closure) {
    closure();
  }
}

void Rasterizer::FireNextFrameCallbackIfPresent() {
  if (next_frame_callbacks_.empty()) {
    return;
  }
  // It is safe for callbacks to register new callbacks.
  std::vector<fml::closure> callbacks;
  callbacks.swap(next_frame_callbacks_);
  for (auto& cb : callbacks) {
    if (cb) {
      cb();
    }
  }
}

void Rasterizer::FireNextFrameSnapshotCallbackIfPresent() {
  if (next_frame_snapshot_callbacks_.empty()) {
    return;
  }
  std::vector<std::pair<uint64_t, fml::closure>> callbacks;
  callbacks.swap(next_frame_snapshot_callbacks_);
  for (auto& [callback_id, callback] : callbacks) {
    if (callback) {
      callback();
    }
  }
}

void Rasterizer::SetResourceCacheMaxBytes(size_t max_bytes, bool from_user) {
  user_override_resource_cache_bytes_ |= from_user;

  if (!from_user && user_override_resource_cache_bytes_) {
    // We should not update the setting here if a user has explicitly set a
    // value for this over the flutter/skia channel.
    return;
  }

  max_cache_bytes_ = max_bytes;
  if (!surface_) {
    return;
  }

#ifndef ENABLE_SKITY
  GrDirectContext* context = surface_->GetContext();
  if (context) {
    auto context_switch = surface_->MakeRenderContextCurrent();
    if (!context_switch->GetResult()) {
      return;
    }
    context->setResourceCacheLimit(max_bytes);
  }
#else
// TODO(zhangzhijian.123): Since the function
// 'skity::GPUContext::SetResourceCacheLimit()' is unstable, so do nothing
// now. We'll fix this issue later.
#endif  // ENABLE_SKITY
}

std::optional<size_t> Rasterizer::GetResourceCacheMaxBytes() const {
  if (!surface_) {
    return std::nullopt;
  }
#ifndef ENABLE_SKITY
  GrDirectContext* context = surface_->GetContext();
  if (context) {
    return context->getResourceCacheLimit();
  }
#endif  // ENABLE_SKITY
  return std::nullopt;
}

void Rasterizer::SetRenderSettings(
    fml::RefPtr<clay::RenderSettings> render_settings) {
  render_settings_ = render_settings;
}
}  // namespace clay

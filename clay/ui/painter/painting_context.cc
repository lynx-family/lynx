// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/painter/painting_context.h"

#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "clay/fml/logging.h"
#include "clay/gfx/geometry/float_rounded_rect.h"
#include "clay/gfx/gpu_object.h"
#include "clay/gfx/rendering_backend.h"
#include "clay/ui/compositing/pending_container_layer.h"
#include "clay/ui/compositing/pending_drawable_image_layer.h"
#include "clay/ui/compositing/pending_effect_layer.h"
#include "clay/ui/compositing/pending_external_view_layer.h"
#include "clay/ui/compositing/pending_layer.h"
#include "clay/ui/compositing/pending_offset_layer.h"
#include "clay/ui/compositing/pending_picture_layer.h"
#include "clay/ui/compositing/pending_platform_view_layer.h"
#include "clay/ui/compositing/pending_punch_hole_layer.h"
#include "clay/ui/compositing/pending_transform_layer.h"
#include "clay/ui/painter/image_painter.h"
#include "clay/ui/rendering/render_external_view.h"
#include "clay/ui/rendering/render_object.h"

namespace clay {

namespace {
// Keep this painter copyable by value: a render object can wrap it in its
// own painter. Each nested context receives just the remaining effects.
struct CompositedPainter {
  enum Effect {
    kContainer = 1,
    kOpacity = 2,
    kColor = 4,
    kBlur = 8,
    kClip = 16
  };
  RenderObject* child;
  unsigned effects = 0;

  void operator()(PaintingContext& ctx, const FloatPoint& offset) const {
    if (effects & kClip) {
      const auto& clip = child->ClipPath();
      if (auto rect = std::get_if<FloatRoundedRect>(&clip)) {
        ctx.PushClipRRect(*rect, offset, Without(kClip));
      } else if (auto path = std::get_if<GrPath>(&clip)) {
        ctx.PushClipPath(*path, offset, Without(kClip));
      }
    } else if (effects & kBlur) {
      float blur = GraphicsContext::ConvertRadiusToSigma(child->BlurRadius());
      ctx.PushImageFilter(
          std::make_shared<BlurImageFilter>(blur, blur, TileMode::kDecal),
          offset, Without(kBlur));
    } else if (effects & kColor) {
      float matrix[20];
      std::copy_n(child->ColorFilterMatrix().data(), 20, matrix);
      ctx.PushColorFilter(ColorFilter::MakeMatrix(matrix), offset,
                          Without(kColor));
    } else if (effects & kOpacity) {
      int alpha =
          child->HasOpacity() ? static_cast<int>(child->Opacity() * 255) : 255;
      ctx.PushOpacity(alpha, offset, Without(kOpacity));
    } else if (effects & kContainer) {
      if (child->IsExternalView()) {
        auto* view = static_cast<RenderExternalView*>(child);
        ctx.PushExternalContainer(view->element_id(), Without(kContainer),
                                  view->GetSize());
      } else {
        ctx.PushContainer(offset, Without(kContainer));
      }
    } else {
      child->PaintWithContext(ctx, offset);
    }
  }

  CompositedPainter Without(Effect effect) const {
    return {child, effects & ~effect};
  }
};

PaintingContextCallback MakeCompositedPainter(RenderObject* child) {
  auto paint_child = [child](PaintingContext& ctx, const FloatPoint& offset) {
    child->PaintWithContext(ctx, offset);
  };
  if (!child->CanDisplay()) {
    return paint_child;
  }

  unsigned effects = 0;
  if (child->IsRepaintBoundary() && !child->GetContainerLayer()) {
    effects |= CompositedPainter::kContainer;
  }
  if (child->HasOpacity() || child->HasOpacityRasterAnimation()) {
    effects |= CompositedPainter::kOpacity;
  }
  if (child->HasColorFilter()) {
    effects |= CompositedPainter::kColor;
  }
  if (child->HasBlur()) {
    effects |= CompositedPainter::kBlur;
  }
  if (child->HasClipPath()) {
    effects |= CompositedPainter::kClip;
  }
  if (!effects) {
    return child->FixupPainterIfNeeded(paint_child);
  }
  return child->FixupPainterIfNeeded(CompositedPainter{child, effects});
}
}  // namespace

// static
void PaintingContext::RepaintCompositedChild(
    RenderObject* child, fml::RefPtr<GPUUnrefQueue> unref_queue,
    PaintingContext* parent_context) {
  PendingContainerLayer* layer = child->GetLayer();
  if (layer) {
    layer->RemoveAllChildren();
    child->UnloadAllEffectLayers();
  } else {
    layer = new PendingOffsetLayer();
    child->SetLayer(std::unique_ptr<PendingContainerLayer>(layer));
  }

  auto painter = MakeCompositedPainter(child);

  PaintingContext child_context(layer, child, unref_queue);
  // Inherit valid CacheStrategy from parent_context or from render object.
  if (parent_context &&
      parent_context->GetCacheStrategy() != CacheStrategy::None) {
    child_context.SetCacheStrategy(parent_context->GetCacheStrategy());
  } else {
    child_context.SetCacheStrategy(child->GetCacheStrategy());
  }

  bool has_mask = child->HasMask();
#ifdef ENABLE_SKITY
  if (has_mask) {
    const auto bounds = child->GetFrameRect();
    // Layout can temporarily give a masked object an empty size. Validate
    // before converting to texture dimensions or scheduling GPU work.
    const double width = std::ceil(static_cast<double>(bounds.width()));
    const double height = std::ceil(static_cast<double>(bounds.height()));
    has_mask = std::isfinite(width) && std::isfinite(height) && width > 0 &&
               height > 0 && width <= std::numeric_limits<uint32_t>::max() &&
               height <= std::numeric_limits<uint32_t>::max();
  }
#endif
  if (has_mask) {
    float width = child->GetFrameRect().width(),
          height = child->GetFrameRect().height();
#ifndef ENABLE_SKITY
    SkPictureRecorder recorder;
    SkCanvas* canvas = recorder.beginRecording(SkRect::MakeXYWH(
        0, 0, child->GetFrameRect().width(), child->GetFrameRect().height()));
    ImagePainter(static_cast<RenderBox*>(child)).PaintMaskImage(canvas);

    auto composite_picture = recorder.finishRecordingAsPicture();
    auto composite_shader = composite_picture->makeShader(
        SkTileMode::kClamp, SkTileMode::kClamp, SkFilterMode::kLinear);
    auto composite_color_source =
        std::make_shared<UnknownColorSource>(composite_shader);
#else
    const auto pixel_width = static_cast<uint32_t>(std::ceil(width));
    const auto pixel_height = static_cast<uint32_t>(std::ceil(height));
    auto deferred_image = skity::Image::MakeDeferredTextureImage(
        skity::TextureFormat::kRGBA, pixel_width, pixel_height,
        skity::AlphaType::kPremul_AlphaType);
    auto composite_shader = skity::Shader::MakeShader(deferred_image);
    auto composite_color_source =
        std::make_shared<UnknownColorSource>(composite_shader);

    skity::PictureRecorder recorder;
    recorder.BeginRecording(skity::Rect::MakeWH(width, height));
    skity::RecordingCanvas* canvas = recorder.GetRecordingCanvas();
    if (canvas) {
      ImagePainter(static_cast<RenderBox*>(child))
          .PaintMaskImage(canvas, unref_queue);
    }
    auto dl = recorder.FinishRecording();

    if (dl && deferred_image && unref_queue && unref_queue->GetContext()) {
      unref_queue->GetTaskRunner()->PostTask(
          [dl = std::move(dl), context = unref_queue->GetContext(), pixel_width,
           pixel_height, deferred_image] {
            auto gpu_context = context;
            if (!gpu_context) {
              return;
            }
            skity::GPURenderTargetDescriptor desc = {
                .width = pixel_width,
                .height = pixel_height,
            };
            auto render_target = gpu_context->CreateRenderTarget(desc);
            if (!render_target) {
              FML_LOG(ERROR) << "Could not create the mask render target.";
              return;
            }
            auto canvas = render_target->GetCanvas();
            if (!canvas) {
              FML_LOG(ERROR) << "Could not create the mask recording canvas.";
              return;
            }
            dl->Draw(canvas);
            canvas->Flush();
            std::shared_ptr<skity::Image> snapshot =
                gpu_context->MakeSnapshot(std::move(render_target));
            if (!snapshot || !snapshot->GetTexture() ||
                !*snapshot->GetTexture()) {
              FML_LOG(ERROR) << "Could not create the mask snapshot.";
              return;
            }
            deferred_image->SetTexture(*(snapshot->GetTexture()));
          });
    }
#endif  // ENABLE_SKITY
    painter = [width, height, composite_color_source, old_painter = painter](
                  PaintingContext& ctx, const FloatPoint& offset) {
      ctx.PushShaderMask(composite_color_source, FloatRect(0, 0, width, height),
                         BlendMode::kDstIn, offset, old_painter);
    };
  }

  if (child->HasOffsetTransform()) {
    FML_DCHECK(child->IsRepaintBoundary());
    painter = [child, old_painter = painter](PaintingContext& ctx,
                                             const FloatPoint& offset) {
      ctx.PushTransform(child->GetOffsetTransformOperations(), {0, 0}, 0,
                        FloatPoint(), old_painter);
    };
  }

  if (child->HasTransform() || child->HasTransformRasterAnimation()) {
    FML_DCHECK(child->IsRepaintBoundary());
    painter = [child, old_painter = painter](PaintingContext& ctx,
                                             const FloatPoint& offset) {
      ctx.PushTransform(child->HasTransformOperations()
                            ? child->GetTransformOperations()
                            : lynx::gfx::TransformOperations(),
                        child->GetTransformOrigin(), child->GetPerspective(),
                        FloatPoint(), old_painter);
    };
  }

  painter(child_context, FloatPoint());
}

PaintingContext::PaintingContext(PendingContainerLayer* layer,
                                 RenderObject* object,
                                 fml::RefPtr<GPUUnrefQueue> unref_queue)
    : graphics_context_(std::move(unref_queue)),
      render_object_(object),
      container_layer_(layer) {
  FML_DCHECK(render_object_);
}

PaintingContext::~PaintingContext() { StopRecordingIfNeeded(); }

GraphicsContext* PaintingContext::GetGraphicsContext() {
  if (!graphics_context_.IsRecording()) {
    StartRecording();
  }
  return &graphics_context_;
}

bool PaintingContext::IsRecording() const {
  return graphics_context_.IsRecording();
}

void PaintingContext::StartRecording() {
  FML_DCHECK(render_object());
  FML_DCHECK(!IsRecording());

  current_layer_ = new PendingPictureLayer();
  current_layer_->SetCacheStrategy(strategy_);
  double giant_scalar = 1.0E+9;
  skity::Rect rect = skity::Rect::MakeLTRB(-giant_scalar, -giant_scalar,
                                           giant_scalar, giant_scalar);
  auto success = graphics_context_.BeginRecording(rect);
  FML_DCHECK(success);
  container_layer_->AppendChild(current_layer_);
}

void PaintingContext::StopRecordingIfNeeded() {
  if (!IsRecording()) {
    return;
  }

  auto picture = graphics_context_.FinishRecording();
  if (!picture->IsEmpty()) {
#if ENABLE_CLAY_INSPECTOR
    auto* renderer = render_object_->GetRenderer();
    if (renderer && renderer->ShowPaintRects()) {
#ifdef ENABLE_SKITY
      auto bounds = picture->picture()->raw()->GetBounds();
#else
      auto bounds =
          ConvertSkRectToSkityRect(picture->picture()->raw()->cullRect());
#endif
      renderer->FlashRecordedPicture(container_layer_, bounds);
    }
#endif
    current_layer_->set_picture(std::move(picture));
  }
  current_layer_ = nullptr;
}

void PaintingContext::SetIsComplexHint() {
  FML_DCHECK(current_layer_);
  if (current_layer_) {
    current_layer_->SetIsComplexHint();
  }
}

void PaintingContext::SetWillChangeHint() {
  FML_DCHECK(current_layer_);
  if (current_layer_) {
    current_layer_->SetWillChangeHint();
  }
}

void PaintingContext::PaintChild(RenderObject* child,
                                 const FloatPoint& offset) {
  if (!child->Visible()) {
    return;
  }
  // If the child has its own composited layer, the child will be composited
  // into the layer subtree associated with this painting context. Otherwise,
  // the child will be painted into the current PendingPictureLayer for this
  // context
  if (!child->IsRepaintBoundary()) {
    child->PaintWithContext(*this, offset);
  } else {
    // In actual scenarios, the child may overlap with its own brother or
    // father's brother, or there may be other more complex situations.
    // Similar to how flutter handles overlay case, use different
    // |PendingPictureLayer| to record the remaining nodes.
    StopRecordingIfNeeded();
    CompositeChild(child, offset);
  }
}

void PaintingContext::CompositeChild(RenderObject* child,
                                     const FloatPoint& offset) {
  FML_DCHECK(child->IsRepaintBoundary());
  if (child->NeedsPaint() || child->NeedsEffect()) {
    RepaintCompositedChild(child, graphics_context_.GetUnrefQueue(), this);
  }
  FML_DCHECK(child->GetLayer());
  if (!child->ShouldBuildIntoLayerTree()) {
    if (child->GetLayer()) {
      child->GetLayer()->Remove();
    }
    return;
  }
  // Overlay will to add root layer to keep absolute position in page rather
  // add to parent's layer.
  if (!child->IsOverlay()) {
    AppendLayer(child->GetLayer());
  }

  PendingOffsetLayer* layer =
      static_cast<PendingOffsetLayer*>(child->GetLayer());
  if (layer) {
    if (!child->IsExternalView()) {
      layer->SetOffset(offset);
    } else {
#if OS_WIN || OS_MAC
      // On Windows and macOS, the external view is not full screen by default,
      // so we need to set the specific offset.
      layer->SetOffset(offset);
#else
      layer->SetOffset({});
#endif
    }
  }
}

void PaintingContext::AppendLayer(PendingLayer* layer) {
  layer->Remove();
  container_layer_->AppendChild(layer);
  if (strategy_ != CacheStrategy::None) {
    // When append a layer with CacheStrategy::None, do not recursively set in
    // case of descendant layers may using different strategy.
    layer->SetCacheStrategyRecursively(strategy_);
  }
}

void PaintingContext::AddLayer(PendingLayer* layer) { AppendLayer(layer); }

void PaintingContext::PushLayer(PendingContainerLayer* child_layer,
                                const PaintingContextCallback& painter,
                                const FloatPoint& offset) {
  // If a layer is being reused, it may already contain children. We remove
  // them so that `painter` can add children that are relevant for this frame.
  if (child_layer->HasChildren()) {
    child_layer->RemoveAllChildren();
  }
  AppendLayer(child_layer);
  PaintingContext child_context(child_layer, render_object(),
                                graphics_context_.GetUnrefQueue());
  child_context.SetCacheStrategy(strategy_);
  painter(child_context, offset);
}

void PaintingContext::PushOpacity(int alpha, const FloatPoint& offset,
                                  const PaintingContextCallback& painter) {
  PendingEffectLayer* opacity_layer =
      render_object()->GetOrCreateEffectLayer(EffectType::kOpacity);
  opacity_layer->SetOpacity(alpha);
  opacity_layer->SetOffset(offset);
  PushLayer(opacity_layer, painter, FloatPoint());
}

void PaintingContext::PushColorFilter(std::shared_ptr<ColorFilter> color_filter,
                                      const FloatPoint& offset,
                                      const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer =
      render_object()->GetOrCreateEffectLayer(EffectType::kColorFilter);
  effect_layer->SetColorFilter(color_filter);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushImageFilter(std::shared_ptr<ImageFilter> image_filter,
                                      const FloatPoint& offset,
                                      const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer =
      render_object()->GetOrCreateEffectLayer(EffectType::kImageFilter);
  effect_layer->SetImageFilter(image_filter);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushBackdropFilter(
    std::shared_ptr<ImageFilter> backdrop_filter, const FloatPoint& offset,
    const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer =
      render_object()->GetOrCreateEffectLayer(EffectType::kBackdropFilter);
  effect_layer->SetBackdropFilter(backdrop_filter);

  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushTransform(
    const lynx::gfx::TransformOperations& operations, const FloatPoint& origin,
    const float perspective, const FloatPoint& offset,
    const PaintingContextCallback& painter) {
  PendingTransformLayer* layer =
      new PendingTransformLayer(operations, origin, perspective);
  AppendLayer(layer);
  PaintingContext child_context(layer, render_object(),
                                graphics_context_.GetUnrefQueue());
  child_context.SetCacheStrategy(strategy_);
  painter(child_context, offset);
}

void PaintingContext::PushClipRect(const FloatRect& clip_rect,
                                   const FloatPoint& offset,
                                   const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer = new PendingEffectLayer();
  effect_layer->SetClipRect(clip_rect);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushClipRRect(const FloatRoundedRect& clip_rrect,
                                    const FloatPoint& offset,
                                    const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer = new PendingEffectLayer();
  effect_layer->SetClipRRect(clip_rrect);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushClipPath(const GrPath& clip_path,
                                   const FloatPoint& offset,
                                   const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer = new PendingEffectLayer();
  effect_layer->SetClipPath(clip_path);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushShaderMask(std::shared_ptr<ColorSource> color_source,
                                     const FloatRect& mask_rect,
                                     BlendMode blend_mode,
                                     const FloatPoint& offset,
                                     const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer = new PendingEffectLayer();
  effect_layer->SetShaderMask(std::move(color_source), mask_rect, blend_mode);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushPictureMask(std::shared_ptr<Picture> picture,
                                      const FloatRect& mask_rect,
                                      BlendMode blend_mode,
                                      const FloatPoint& offset,
                                      const PaintingContextCallback& painter) {
  PendingEffectLayer* effect_layer = new PendingEffectLayer();
  effect_layer->SetPictureMask(std::move(picture), mask_rect, blend_mode);
  PushLayer(effect_layer, painter, offset);
}

void PaintingContext::PushContainer(const FloatPoint& offset,
                                    const PaintingContextCallback& painter) {
  PendingContainerLayer* container_layer = new PendingContainerLayer();
  PushLayer(container_layer, painter, offset);
}

void PaintingContext::AddDrawableImage(float dx, float dy, float width,
                                       float height, int64_t image_id,
                                       clay::DrawableImage::FitMode fit_mode) {
  StopRecordingIfNeeded();
  PendingDrawableImageLayer* image_layer =
      new PendingDrawableImageLayer(dx, dy, width, height, image_id, fit_mode);
  AppendLayer(image_layer);
}

void PaintingContext::AddPlatformView(float dx, float dy, float width,
                                      float height, int64_t view_id) {
  StopRecordingIfNeeded();
  PendingPlatformViewLayer* platform_view_layer =
      new PendingPlatformViewLayer(dx, dy, width, height, view_id);
  AppendLayer(platform_view_layer);
}

void PaintingContext::AddPunchHole(const Rect& punch_hole_rect) {
  StopRecordingIfNeeded();
  PendingPunchHoleLayer* punch_hole_layer =
      new PendingPunchHoleLayer(punch_hole_rect);
  AppendLayer(punch_hole_layer);
}

void PaintingContext::PushExternalContainer(
    const ElementId& element_id, const PaintingContextCallback& painter,
    const skity::Vec2& size) {
  StopRecordingIfNeeded();
  PendingExternalViewLayer* external_view_layer =
      new PendingExternalViewLayer(element_id, size);
  PushLayer(external_view_layer, painter, {});
}

}  // namespace clay

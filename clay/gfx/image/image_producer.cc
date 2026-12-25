// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/image/image_producer.h"

#include <algorithm>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "base/include/closure.h"
#include "base/trace/native/trace_event.h"
#include "clay/gfx/gfx_rendering_backend.h"
#include "clay/gfx/graphics_isolate.h"
#include "clay/gfx/image/graphics_image.h"
#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/skimage_holder.h"
#include "clay/gfx/rendering_backend.h"
#include "clay/gfx/skity_to_skia_utils.h"

namespace clay {
namespace {

class PromiseImageContext
    : public fml::RefCountedThreadSafe<PromiseImageContext> {
 public:
  fml::RefPtr<GPUUnrefQueue> unref_queue;
  fml::RefPtr<fml::TaskRunner> raster_runner;
  std::future<fml::RefPtr<GraphicsImage>> image_future;
  fml::RefPtr<GraphicsImage> texture_image;
};

template <class T>
class SafePromise {
 public:
  SafePromise() = default;

  ~SafePromise() {
    if (!has_set_) {
      promise_.set_value(nullptr);
    }
  }

  void SetValue(T value) {
    promise_.set_value(value);
    has_set_ = true;
  }

  std::future<T> GetFuture() { return promise_.get_future(); }

 private:
  std::promise<T> promise_;
  bool has_set_ = false;
};

#ifndef ENABLE_SKITY
sk_sp<SkPromiseImageTexture> GetPromiseImage(void* context) {
  TRACE_EVENT("clay", "GetPromiseImage");
  PromiseImageContext* image_context =
      static_cast<PromiseImageContext*>(context);

  auto decode_image = image_context->image_future.get();
  if (!decode_image) {
    return nullptr;
  }

  auto gpu = image_context->unref_queue->GetContext();
  if (!gpu) return nullptr;
  image_context->texture_image = decode_image->makeTextureImage(gpu.get());
  if (!image_context->texture_image ||
      !image_context->texture_image->gr_image()) {
    return nullptr;
  }
  GrBackendTexture backend_texture;
  if (!SkImages::GetBackendTextureFromImage(
          image_context->texture_image->gr_image(), &backend_texture, false)) {
    FML_DLOG(ERROR) << "PromiseImage get backend texture failed";
    return nullptr;
  }

  if (!backend_texture.isValid()) {
    FML_DLOG(ERROR) << "PromiseImage backend texture is invalid";
    return nullptr;
  }
  return SkPromiseImageTexture::Make(backend_texture);
}
#else
std::shared_ptr<skity::Texture> GetPromiseImage(void* context) {
  TRACE_EVENT("clay", "GetPromiseImage");
  PromiseImageContext* image_context =
      static_cast<PromiseImageContext*>(context);

  auto decode_image = image_context->image_future.get();
  if (!decode_image) {
    return nullptr;
  }
  if (decode_image->isTextureBacked()) {
    return *(decode_image->gr_image()->GetTexture());
  }

  auto gpu = image_context->unref_queue->GetContext();
  if (!gpu) return nullptr;
  image_context->texture_image = decode_image->makeTextureImage(gpu.get());
  if (!image_context->texture_image ||
      !image_context->texture_image->gr_image()) {
    return nullptr;
  }
  return *(image_context->texture_image->gr_image()->GetTexture());
}
#endif  // ENABLE_SKITY

void ReleasePromiseImage(void* context) {
  TRACE_EVENT("clay", "ReleasePromiseImage");

  fml::RefPtr<PromiseImageContext> image_context =
      fml::AdoptRef(static_cast<PromiseImageContext*>(context));
  // In most cases, this function is called in Raster Thread.
  // However, currently `skottie::Animation` holds `sk_sp<SkImage>` in UI
  // thread, makes it possible to release SkImage in UI thread, we must post the
  // release task to raster thread in this case.
  fml::TaskRunner::RunNowOrPostTask(image_context->raster_runner,
                                    [image_context] {});
}
}  // namespace

std::shared_ptr<ImageProducer> ImageProducer::CreateImageProducer(
    bool is_svg, GrDataPtr data, fml::RefPtr<ImageDescriptor> descriptor,
    const ImageProduceContext& produce_context,
    const std::shared_ptr<std::recursive_mutex>& mutex,
    bool use_texture_backend, bool enable_low_quality_image) {
  auto ptr = new ImageProducer(is_svg, std::move(data), std::move(descriptor),
                               produce_context, mutex, use_texture_backend,
                               enable_low_quality_image);
  return std::shared_ptr<ImageProducer>(ptr);
}

ImageProducer::ImageProducer(bool is_svg, GrDataPtr&& data,
                             fml::RefPtr<ImageDescriptor>&& descriptor,
                             const ImageProduceContext& produce_context,
                             const std::shared_ptr<std::recursive_mutex>& mutex,
                             bool use_texture_backend,
                             bool enable_low_quality_image)
    : is_svg_(is_svg),
      raw_data_(std::move(data)),
      produce_context_(produce_context),
      mutex_(mutex),
      use_texture_backend_(use_texture_backend) {
  if (!use_texture_backend_) {
    // In fact, "PromiseImage" is available only when we pretend to use
    // texture-backend image.
    produce_context_.use_promise = false;
    produce_context_.decode_with_priority = false;
  }
  enable_low_quality_image_ = enable_low_quality_image;
  if (is_svg_) {
    asset_.source = std::move(descriptor);
  } else if (descriptor) {
    asset_.SetSource(std::move(descriptor));
  }
  if (raw_data_ || is_svg_) EnsureDescriptorInitialized();
}

ImageProducer::~ImageProducer() { Reset(); }

bool ImageProducer::IsSingleFrameImage() const { return FrameCount() == 1; }

void ImageProducer::SetData(bool is_svg, GrDataPtr data) {
  Reset();
  is_svg_ = is_svg;
  raw_data_ = std::move(data);
  if (raw_data_) EnsureDescriptorInitialized();
}

#if defined(ENABLE_SVG)
void ImageProducer::DecodeSVG() {
  if (!raw_data_) {
    return;
  }

  if (!svg_frame_) {
    svg_frame_ = fml::MakeRefCounted<SVGImageHolder>();
  }

  svg_frame_->CreateSVGDOM(raw_data_);
  if (use_texture_backend_) {
    FetchHardwareSVGImage();
  } else {
    FetchSoftwareSVGImage();
  }
}

#ifndef ENABLE_SKITY
static void RenderSVG(SkCanvas* canvas, SkSVGDOM* dom,
                      const SkImageInfo& image_info) {
  canvas->clear(SK_AlphaTRANSPARENT);
  auto root = dom->getRoot();
  auto svg_height = root->getHeight(), svg_width = root->getWidth();
  if (svg_height.unit() != SkSVGLength::Unit::kPercentage &&
      svg_width.unit() != SkSVGLength::Unit::kPercentage) {
    canvas->scale(image_info.width() / root->getWidth().value(),
                  image_info.height() / root->getHeight().value());
  } else {
    dom->setContainerSize(
        SkSize::Make(image_info.width(), image_info.height()));
  }
  dom->render(canvas);
}
#endif  // ENABLE_SKITY

void ImageProducer::NotifySVGReady(const fml::RefPtr<fml::TaskRunner>& runner,
                                   const fml::RefPtr<SVGImageHolder>& frame) {
  fml::TaskRunner::RunNowOrPostTask(runner, [weak = weak_from_this(), frame] {
    auto self = weak.lock();
    if (!self) return;
    const auto& ctx = self->produce_context_;
    std::optional<std::lock_guard<std::recursive_mutex>> lock;
    if (ctx.is_deferred) lock.emplace(*self->mutex_);
    if (frame != self->svg_frame_) return;
    if (ctx.decode_callback) ctx.decode_callback(true);
    if (ctx.decode_with_priority && ctx.upload_callback &&
        frame == self->svg_frame_)
      ctx.upload_callback(true);
  });
}

void ImageProducer::FetchHardwareSVGImage() {
  if (asset_.target.isEmpty()) {
    FML_DLOG(WARNING) << "The size of SVG is empty";
    return;
  }
  auto graphics_image = svg_frame_->GetGraphicsImage();
  if (!graphics_image || graphics_image->width() < asset_.target.width() ||
      graphics_image->height() < asset_.target.height()) {
    fml::TaskRunner::RunNowOrPostTask(
        produce_context_.raster_task_runner,
        [weak = weak_from_this(), unref_queue = produce_context_.unref_queue,
         render_info = asset_.target, svg_frame = svg_frame_,
         callback_runner = produce_context_.is_deferred
                               ? produce_context_.raster_task_runner
                               : produce_context_.ui_task_runner] {
          if (auto self = weak.lock()) {
            auto svg_dom = svg_frame->GetSVGDOM();
            if (!svg_dom) {
              FML_LOG(WARNING) << "SVGDOM is null, cannot decode an empty svg.";
              return;
            }
#ifndef ENABLE_SKITY
            // Ensure that the Context for the unref_queue has been
            // properly set.
            FML_DCHECK(unref_queue->GetContext());
            sk_sp<SkSurface> surface =
                SkSurface::MakeRenderTarget(unref_queue->GetContext().get(),
                                            skgpu::Budgeted::kYes, render_info);
            if (!surface) {
              FML_LOG(ERROR) << "Failed to create SkSurface of SVG";
              return;
            }
            RenderSVG(surface->getCanvas(), svg_dom.get(), render_info);

            auto gpu_object = GPUObject(
                GraphicsImage::Make(surface->makeImageSnapshot()), unref_queue);
#else
            auto svg_image = svg_dom->Render(render_info.width(),
                                             render_info.height(), unref_queue);
            if (!svg_image) {
              FML_LOG(ERROR) << "Failed to render SVG";
              return;
            }
            auto image = GraphicsImage::Make(svg_image);
            auto gpu_object = GPUObject(
                image->makeTextureImage(unref_queue->GetContext().get()),
                unref_queue);
#endif  // ENABLE_SKITY
            svg_frame->SetGraphicsImage(
                fml::MakeRefCounted<GpuGraphicsImageWrapper>(
                    std::move(gpu_object)));
            self->NotifySVGReady(callback_runner, svg_frame);
          }
        });
  }
}

void ImageProducer::FetchSoftwareSVGImage() {
  if (asset_.target.isEmpty()) {
    FML_DLOG(WARNING) << "The size of SVG is empty";
    return;
  }
  auto graphics_image = svg_frame_->GetGraphicsImage();
  if (!graphics_image || graphics_image->width() < asset_.target.width() ||
      graphics_image->height() < asset_.target.height()) {
    GraphicsIsolate::Instance().GetConcurrentWorkerTaskRunner()->PostTask(
        [weak = weak_from_this(), render_info = asset_.target,
         svg_frame = svg_frame_,
         callback_runner = produce_context_.is_deferred
                               ? produce_context_.raster_task_runner
                               : produce_context_.ui_task_runner]() {
          if (auto self = weak.lock()) {
            auto svg_dom = svg_frame->GetSVGDOM();
            if (!svg_dom) {
              FML_LOG(WARNING) << "SVGDOM is null, cannot decode an empty svg.";
              return;
            }
#ifndef ENABLE_SKITY
            SkBitmap bitmap;
            if (!bitmap.tryAllocPixels(render_info)) return;
            {
              SkCanvas canvas(bitmap);
              RenderSVG(&canvas, svg_dom.get(), render_info);
            }
            bitmap.setImmutable();
            auto image = GraphicsImage::MakeFromBitmap(bitmap);
            if (!image) return;
#else
            auto svg_image = svg_dom->Render(render_info.width(),
                                             render_info.height(), nullptr);
            if (!svg_image) {
              FML_LOG(ERROR) << "Failed to render SVG";
              return;
            }
            auto image = GraphicsImage::Make(svg_image);
#endif  // ENABLE_SKITY
            svg_frame->SetGraphicsImage(
                fml::MakeRefCounted<CpuGraphicsImageWrapper>(image));
            self->NotifySVGReady(callback_runner, svg_frame);
          }
        });
  }
}

fml::RefPtr<SVGImageHolder> ImageProducer::GetSVGFrame() const {
  return svg_frame_;
}
#endif

bool ImageProducer::SVGFrameReady() const {
#if defined(ENABLE_SVG)
  if (!svg_frame_ || !svg_frame_->GetSVGDOM()) {
    return false;
  }

  auto graphics_image = svg_frame_->GetGraphicsImage();
  if (!graphics_image) {
    return false;
  }

  return asset_.Matches(*graphics_image);
#endif
  return false;
}

void ImageProducer::CancelPendingUpload() {
  if (!produce_context_.decode_with_priority || produce_context_.use_promise)
    return;
  std::optional<std::lock_guard<std::recursive_mutex>> lock;
  if (produce_context_.is_deferred) lock.emplace(*mutex_);
  if (pending_) {
    pending_ = nullptr;
    decoded_ = false;
  }
}

void ImageProducer::Reset(bool reuse) {
  cursor_.reset();
  ReleaseAllFrames(reuse);
  if (!reuse) asset_.SetSource(nullptr);
}

void ImageProducer::EnsureDescriptorInitialized() {
  if (is_svg_) {
    // SVG has no intrinsic raster size. Keep the initial layout non-empty.
    if (asset_.original.isEmpty()) {
#ifndef ENABLE_SKITY
      asset_.original =
          SkImageInfo::Make(1, 1, kBGRA_8888_SkColorType, kPremul_SkAlphaType);
#else
      asset_.original = ImageInfo::makeWH(1, 1);
#endif
    }
    return;
  }
  if (asset_.source) return;
  if (!raw_data_) {
    FML_LOG(ERROR) << "The data is null, cannot create ImageDescriptor";
    return;
  }

  asset_.SetSource(
      ImageDescriptor::Create(raw_data_, enable_low_quality_image_));
  if (!asset_.source) FML_LOG(ERROR) << "Failed to create ImageDescriptor";
}

size_t ImageProducer::FrameCount() const {
  return asset_.source ? asset_.source->FrameCount() : 1;
}

template <typename Callback>
void ImageProducer::RequestFrame(Callback callback) {
  asset_.PostFrame(GraphicsIsolate::Instance().GetConcurrentWorkerTaskRunner(),
                   weak_from_this(), cursor_, std::move(callback));
}

void ImageProducer::DecodeNextFrame() {
  if (pending_) return;
  EnsureDescriptorInitialized();
  if (!asset_.source || asset_.original.isEmpty()) return;
  if (asset_.source->IsSingleFrame()) {
    if (CurrentFrameReady() || NextFrameReady()) return;
    if (asset_.target.isEmpty()) asset_.target = asset_.original;
  } else {
    asset_.target = asset_.original;
    if (!cursor_) cursor_ = std::make_shared<FrameCursor>();
  }
  auto frame =
      fml::MakeRefCounted<SkImageHolder>(produce_context_.decode_with_priority);
  frame->MarkLoadStart();
  if (!use_texture_backend_) {
    auto info = asset_.source->DecodeFrame(
        asset_.target.width(), asset_.target.height(), cursor_.get());
    if (info.image) {
      frame->CacheFrame(info.duration,
                        {std::move(info.image), produce_context_.unref_queue});
    }
    OnFrameDecoded(frame, frame->FrameIsReady());
    return;
  }
  pending_ = frame;
  if (produce_context_.use_promise) {
    DecodePromiseFrame(frame);
  } else {
    DecodeBackendTextureFrame(frame);
  }
}

void ImageProducer::DecodeBackendTextureFrame(
    const fml::RefPtr<SkImageHolder>& frame) {
  const auto& ctx = produce_context_;
  RequestFrame(
      [weak = weak_from_this(), frame, queue = ctx.unref_queue,
       priority = ctx.decode_with_priority, raster = ctx.raster_task_runner,
       callback = ctx.is_deferred ? ctx.raster_task_runner
                                  : ctx.ui_task_runner](FrameInfo info) {
        TRACE_EVENT("clay", "DecodeFinish");
        if (weak.expired()) return;
        if (!info.image) {
          callback->PostTask([weak, frame] {
            if (auto self = weak.lock())
              self->OnFrameDecoded(frame, false, true);
          });
          return;
        }

        // Both schedules use the same raster task. Priority decoding signals
        // CPU completion before the scheduler runs the upload.
        auto upload = [weak, frame, queue, callback, priority,
                       info = std::move(info)] {
          TRACE_EVENT("clay", "makeTextureImage");
          auto context = queue->GetContext();
          auto texture =
              context ? info.image->makeTextureImage(context.get()) : nullptr;
          if (texture) texture->flushAndSubmit(context.get());
          callback->PostTask([weak, frame, queue, priority,
                              duration = info.duration,
                              texture = std::move(texture)] {
            const bool ready = !!texture;
            // Release through the raster queue even if the consumer is gone.
            auto self = weak.lock();
            if (ready) {
              auto gpu = GPUObject(texture, queue);
              if (self) frame->CacheFrame(duration, std::move(gpu));
            }
            if (!self) return;
            if (priority) {
              self->OnFrameUploaded(frame, ready);
            } else {
              self->OnFrameDecoded(frame, ready, true);
            }
          });
        };
        if (!priority) {
          raster->PostTask(std::move(upload));
          return;
        }
        callback->PostTask([weak, frame, upload = std::move(upload)] {
          if (auto self = weak.lock()) {
            std::optional<std::lock_guard<std::recursive_mutex>> lock;
            if (self->produce_context_.is_deferred) lock.emplace(*self->mutex_);
            if (self->pending_ != frame) return;
            const auto& schedule =
                self->produce_context_.register_upload_callback;
            if (schedule) schedule(upload);
            self->OnFrameDecoded(frame, !!schedule);
          }
        });
      });
}

void ImageProducer::DecodePromiseFrame(
    const fml::RefPtr<clay::SkImageHolder>& frame) {
  auto context = produce_context_.unref_queue
                     ? produce_context_.unref_queue->GetContext()
                     : nullptr;
  if (!context) {
    OnFrameDecoded(frame, false);
    return;
  }
  fml::RefPtr<PromiseImageContext> promise_context =
      fml::MakeRefCounted<PromiseImageContext>();
  promise_context->unref_queue = produce_context_.unref_queue;
  std::shared_ptr<SafePromise<fml::RefPtr<GraphicsImage>>> promise_image =
      std::make_shared<SafePromise<fml::RefPtr<GraphicsImage>>>();
  promise_context->image_future = promise_image->GetFuture();
  promise_context->raster_runner = produce_context_.raster_task_runner;

  RequestFrame([weak = weak_from_this(), next_frame = frame,
                promise_image = std::move(promise_image),
                unref_queue = produce_context_.unref_queue,
                callback_runner = produce_context_.is_deferred
                                      ? produce_context_.raster_task_runner
                                      : produce_context_.ui_task_runner](
                   FrameInfo frame_info) {
    TRACE_EVENT("clay", "DecodeFinish");
    if (!weak.lock()) {
      return;
    }
    if (!frame_info.image) {
      callback_runner->PostTask([weak, next_frame]() {
        if (auto self = weak.lock()) {
          self->OnFrameDecoded(next_frame, false, true);
        }
      });
      return;
    }
    promise_image->SetValue(frame_info.image);
    callback_runner->PostTask([unref_queue, frame_info, next_frame, weak] {
      if (auto self = weak.lock()) {
        next_frame->CacheFrame(frame_info.duration,
                               {frame_info.image, unref_queue}, true);
        self->OnFrameDecoded(next_frame, true, true);
      }
    });
  });

  auto info = GetInfo();
#ifndef ENABLE_SKITY
  sk_sp<GrContextThreadSafeProxy> gpu_context_proxy =
      context->threadSafeProxy();
  GrBackendFormat backend_format = gpu_context_proxy->defaultBackendFormat(
      info.colorType(), GrRenderable::kYes);
  promise_context->AddRef();
  frame->SetPromiseImage(
      {GraphicsImage::MakePromiseTexture(
           gpu_context_proxy, backend_format, {info.width(), info.height()},
           GrMipmapped::kNo, kTopLeft_GrSurfaceOrigin, info.colorType(),
           info.alphaType(), info.refColorSpace(), GetPromiseImage,
           ReleasePromiseImage, promise_context.get()),
       produce_context_.unref_queue});
#else
  promise_context->AddRef();
  frame->SetPromiseImage(
      {GraphicsImage::MakePromiseTexture(
           skity::TextureFormat::kRGBA, info.width(), info.height(),
           ConvertToSkityAlphaType(info.alphaType()), GetPromiseImage,
           ReleasePromiseImage, promise_context.get()),
       produce_context_.unref_queue});
#endif  // ENABLE_SKITY
  frame->MarkLoadResult(true);
  next_frame_ = frame;
}

void ImageProducer::UpdateCurrentFrame() {
  if (next_frame_ && next_frame_ != current_frame_ &&
      next_frame_->GetGraphicsImage()) {
    if (current_frame_) {
      current_frame_->ReleaseResource();
    }
    current_frame_ = std::move(next_frame_);
  } else {
    next_frame_ = nullptr;
  }
}

fml::RefPtr<SkImageHolder> ImageProducer::GetCurrentFrame() const {
  return current_frame_;
}

bool ImageProducer::FrameReady(const fml::RefPtr<SkImageHolder>& frame) const {
  if (!frame || !frame->FrameIsReady()) return false;
  auto image = frame->GetGraphicsImage();
  return image && asset_.Matches(*image);
}

bool ImageProducer::NextFrameReady() const { return FrameReady(next_frame_); }

bool ImageProducer::CurrentFrameReady() const {
  return FrameReady(current_frame_);
}

const GrImageInfo& ImageProducer::GetInfo() {
  EnsureDescriptorInitialized();
  return asset_.Info();
}

void ImageProducer::OnFrameUploaded(const fml::RefPtr<SkImageHolder>& holder,
                                    bool result) {
  // holder can't be null
  FML_DCHECK(holder);
  std::optional<std::lock_guard<std::recursive_mutex>> lock;
  if (produce_context_.is_deferred) {
    lock.emplace(*mutex_);
  }

  if (holder != pending_) return;
  pending_ = nullptr;
  holder->MarkUploadResult(result);
  next_frame_ = holder;

  if (produce_context_.upload_callback) {
    produce_context_.upload_callback(result);
  }
}

void ImageProducer::OnFrameDecoded(const fml::RefPtr<SkImageHolder>& holder,
                                   bool result, bool is_async) {
  // holder can't be null
  FML_DCHECK(holder);

  // Deferred callbacks can arrive on raster while the UI updates the target.
  std::optional<std::lock_guard<std::recursive_mutex>> lock;
  if (produce_context_.is_deferred && is_async) {
    lock.emplace(*mutex_);
  }

  if (use_texture_backend_ && holder != pending_) return;
  // Priority uploads keep the destination reserved until upload or
  // cancellation.
  const bool awaiting_upload = result &&
                               produce_context_.decode_with_priority &&
                               !produce_context_.use_promise;
  if (!awaiting_upload) pending_ = nullptr;
  decoded_ = IsSingleFrameImage();
  holder->MarkLoadResult(result);
  if (!produce_context_.use_promise && !awaiting_upload) {
    next_frame_ = holder;
  }

  if (produce_context_.decode_callback) {
    produce_context_.decode_callback(result);
  }
}

void ImageProducer::ReleaseAllFrames(bool keep_current) {
  pending_ = nullptr;
  decoded_ = false;
  if (!keep_current) current_frame_ = nullptr;
  next_frame_ = nullptr;
#if defined(ENABLE_SVG)
  svg_frame_ = nullptr;
#endif
}

size_t ImageProducer::GetAllocationSize() const {
  if (is_svg_) {
#if defined(ENABLE_SVG)
    return svg_frame_ ? svg_frame_->GetAllocationSize() : 0;
#else
    return 0;
#endif
  }
  if (current_frame_ && current_frame_->FrameIsReady()) {
    return current_frame_->GetAllocationSize();
  }
  if (next_frame_ && next_frame_->FrameIsReady()) {
    return next_frame_->GetAllocationSize();
  }
  return 0;
}

bool ImageProducer::WillNextFrameSizeChange() const {
  if (is_svg_) {
    return true;
  }
  if (!next_frame_ || !next_frame_->FrameIsReady()) {
    return false;
  }
  if (!current_frame_ || !current_frame_->FrameIsReady()) {
    return true;
  }
  return current_frame_->GetGraphicsImage()->dimensions() !=
         next_frame_->GetGraphicsImage()->dimensions();
}

void ImageProducer::SetExpectSizeCalculator(
    std::function<skity::Vec2(skity::Vec2)> calculator,
    bool force_use_original_size) {
  EnsureDescriptorInitialized();
  if (asset_.original.isEmpty() ||
      (!is_svg_ && (!asset_.source || !asset_.source->IsSingleFrame() ||
                    asset_.original == asset_.target)))
    return;
  const auto size = calculator(
      skity::Vec2(asset_.original.width(), asset_.original.height()));
  const bool had_size = !asset_.target.isEmpty();
  if (asset_.SetSize(size, force_use_original_size, is_svg_) && had_size) {
    ReleaseAllFrames();
  }
}

}  // namespace clay

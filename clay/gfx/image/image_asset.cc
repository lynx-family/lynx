// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/image/image_asset.h"

#include "clay/gfx/image/animated_image_player.h"
#include "clay/gfx/image/deferred_raster_image.h"
#include "clay/gfx/image/image_descriptor.h"

namespace clay {

// Only animated sources need a handler, and only their consumers own clocks.
class ImageAsset::Playback final
    : public ImageInstance,
      public std::enable_shared_from_this<Playback> {
 public:
  Playback(std::shared_ptr<ImageAsset> asset,
           fml::WeakPtr<AnimationHandler> handler)
      : asset_(std::move(asset)),
        player_(
            asset_->decode_.source->CreateAnimation(), std::move(handler),
            [this] {
              upload_.image.reset();
              if (repaint_) repaint_();
            },
            nullptr) {
    player_.SetAutoPlay(true);
  }

  ImageAsset* GetImage() override { return asset_.get(); }
  int GetWidth() const override { return asset_->GetWidth(); }
  int GetHeight() const override { return asset_->GetHeight(); }
  AnimatedImagePlayer* GetPlayer() override { return &player_; }
  void SetAnimationFrameCallback(std::function<void()> callback) override {
    repaint_ = std::move(callback);
  }
  std::shared_ptr<ImageInstance> Clone() override {
    auto copy = asset_->NewInstance();
    copy->SetAnimationFrameCallback(repaint_);
    copy->GetPlayer()->SetLoopCount(player_.LoopCount());
    copy->GetPlayer()->SetAutoPlay(player_.AutoPlay());
    return copy;
  }
  size_t GetGraphicsImageAllocSize() const override {
    auto frame = upload_.Current();
    return frame ? static_cast<size_t>(frame->width()) * frame->height() * 4
                 : 0;
  }
  fml::RefPtr<GraphicsImage> GetGraphicsImage() const override {
    return upload_.Current();
  }
  fml::RefPtr<GraphicsImage> GetOrPrepareImage(fml::RefPtr<GPUUnrefQueue> queue,
                                               Size) override {
    if (!player_.IsValid()) return nullptr;
    player_.EnsureAnimationScheduled();
    return asset_->PrepareFrame(
        upload_, std::move(queue), player_.GetAnimation(),
        player_.GetCurrentFrameIndex(), weak_from_this());
  }

 private:
  std::shared_ptr<ImageAsset> asset_;
  std::function<void()> repaint_;
  UploadState upload_;
  AnimatedImagePlayer player_;
};

std::shared_ptr<ImageAsset> ImageAsset::Make(
    std::string url, std::shared_ptr<ImageSource> source,
    fml::WeakPtr<AnimationHandler> handler) {
  struct Animated final : ImageAsset {
    explicit Animated(fml::WeakPtr<AnimationHandler> handler)
        : handler_(std::move(handler)) {
      type_ = ImageType::kAnimated;
    }
    std::shared_ptr<ImageInstance> NewInstance() override {
      return std::make_shared<Playback>(shared_from_this(), handler_);
    }
    fml::WeakPtr<AnimationHandler> handler_;
  };
  auto resource = source->IsAnimated()
                      ? std::make_shared<Animated>(std::move(handler))
                      : std::make_shared<ImageAsset>();
  resource->url_ = std::move(url);
  resource->decode_.SetSource(std::move(source));
  return resource;
}

fml::RefPtr<GraphicsImage> ImageAsset::PrepareFrame(
    UploadState& state, fml::RefPtr<GPUUnrefQueue> queue,
    std::shared_ptr<AnimatedImageSource> animation, int frame,
    std::weak_ptr<ImageInstance> lifetime) {
  if (!queue || !decode_.source || decode_.original.isEmpty()) {
    return nullptr;
  }
  auto context = use_software_rendering_ ? nullptr : queue->GetContext();
  if (!use_software_rendering_ && !context) {
    state.image.reset();
    return nullptr;
  }
  const auto& info = decode_.Info();
  const bool mipmapped = context && ShouldUseMipmap();
  if (auto existing = state.image.object()) {
    // Animation frames belong to individual players, so a resize cannot
    // invalidate them centrally like the shared static frame.
    if ((!animation || decode_.Matches(*existing)) &&
        (context
             ? state.context.lock() == context && state.mipmapped == mipmapped
             : !existing->isTextureBacked())) {
      if (existing->failed.load()) return nullptr;
      return existing;
    }
    state.image.reset();
  }

  std::shared_ptr<skity::Image> deferred;
  if (context) {
    deferred = skity::Image::MakeDeferredTextureImage(
        skity::Texture::FormatFromColorType(decode_.source->GetColorType()),
        info.width(), info.height(), decode_.source->GetAlphaType());
  } else {
    deferred = std::make_shared<DeferredRasterImage>(
        info.width(), info.height(), decode_.source->GetAlphaType());
  }
  if (!deferred) {
    return nullptr;
  }
  auto result = fml::MakeRefCounted<Frame>(std::move(deferred));
  state.image = GPUObject(result, queue);
  state.context = context;
  state.mipmapped = mipmapped;

  // Capture the frame and destination together: an old scene may still
  // reference this image after playback advances or the target size changes.
  if (!animation) lifetime = weak_from_this();
  decode_.PostFrame(
      queue->GetTaskRunner(), std::move(lifetime), std::move(animation),
      [result, mipmapped,
       context = std::move(context)](std::shared_ptr<skity::Pixmap> pixels) {
        auto deferred = result->gr_image();
        if (!pixels) {
          result->failed.store(true);
          FML_LOG(ERROR) << "Could not prepare image pixels";
          return;
        }
        if (!context) {
          static_cast<DeferredRasterImage*>(deferred.get())
              ->SetPixmap(std::move(pixels));
          return;
        }
        skity::TextureDescriptor desc{};
        desc.format =
            skity::Texture::FormatFromColorType(pixels->GetColorType());
        desc.width = pixels->Width();
        desc.height = pixels->Height();
        desc.alpha_type = pixels->GetAlphaType();
        desc.mipmapped = mipmapped;
        if (auto texture = context->CreateTextureWithDesc(&desc)) {
          auto* target =
              static_cast<skity::DeferredTextureImage*>(deferred.get());
          target->SetColorSpace(pixels->GetColorSpace());
          texture->DeferredUploadImage(std::move(pixels));
          target->SetTexture(texture);
        } else {
          result->failed.store(true);
        }
      },
      frame);
  return result;
}

void ImageAsset::SetRenderSize(skity::Vec2 size) {
  if (decode_.SetSize(size)) upload_.image.reset();
}

bool ImageAsset::HasResized() const {
  if (decode_.target.isEmpty()) {
    return false;
  }
  return decode_.target.width() != decode_.original.width() ||
         decode_.target.height() != decode_.original.height();
}

}  // namespace clay

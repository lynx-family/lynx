// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_IMAGE_IMAGE_ASSET_H_
#define CLAY_GFX_IMAGE_IMAGE_ASSET_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

#include "base/include/compiler_specific.h"
#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/image_source.h"

#ifdef ENABLE_SKITY

#include "clay/gfx/animation/animation_handler.h"
#include "clay/gfx/geometry/size.h"
#include "clay/gfx/gpu_object.h"
#include "clay/gfx/image/graphics_image.h"
#include "clay/gfx/image/graphics_image_skity.h"
#include "clay/gfx/image/image_info.h"
#endif

namespace clay {
// Decoded dimensions and source belong together. Playback and upload state
// stay with the consumer. A submitted Skia frame retains its descriptor.
// Host tasks use a weak source so cancellation can release platform objects.
template <typename SourcePtr, typename TaskSource = SourcePtr>
struct ImageAssetState : ImageDecodeState {
  SourcePtr source;

  ALWAYS_INLINE void SetSource(SourcePtr value) {
    source = std::move(value);
    target.reset();
    if (source)
      original = source->image_info();
    else
      original.reset();
  }

  template <typename Runner, typename Cursor, typename Callback,
            typename... Args>
  ALWAYS_INLINE void PostFrame(const Runner& runner, std::weak_ptr<void> owner,
                               std::shared_ptr<Cursor> cursor,
                               Callback callback, Args... args) const {
    const auto& info = Info();
    runner->PostTask([owner = std::move(owner), width = info.width(),
                      height = info.height(), source = TaskSource(source),
                      cursor = std::move(cursor),
                      callback = std::move(callback), args...] {
      if (owner.expired()) return;
      if constexpr (std::is_same_v<TaskSource, SourcePtr>) {
        callback(source->DecodeFrame(width, height, cursor.get(), args...));
      } else if (auto live = source.lock()) {
        callback(live->DecodeFrame(width, height, cursor.get(), args...));
      }
    });
  }
};

#ifndef ENABLE_SKITY
using ImageAsset = ImageAssetState<fml::RefPtr<ImageSource>>;
#else
class ImageAsset;
class AnimatedImagePlayer;

// Static images implement this interface directly. Only SVG and animated
// images need per-consumer state.
class ImageInstance {
 public:
  virtual ~ImageInstance() = default;
  virtual std::shared_ptr<ImageInstance> Clone() = 0;
  virtual ImageAsset* GetImage() = 0;
  virtual int GetWidth() const = 0;
  virtual int GetHeight() const = 0;
  virtual size_t GetGraphicsImageAllocSize() const = 0;
  virtual fml::RefPtr<GraphicsImage> GetGraphicsImage() const = 0;
  virtual fml::RefPtr<GraphicsImage> GetOrPrepareImage(
      fml::RefPtr<GPUUnrefQueue> queue, Size size) = 0;

  virtual AnimatedImagePlayer* GetPlayer() { return nullptr; }
  virtual void SetAnimationFrameCallback(std::function<void()>) {}
};

enum class ImageType {
  kStatic,
  kAnimated,
  kSVG,
};

class ImageAsset : public ImageInstance,
                   public std::enable_shared_from_this<ImageAsset> {
 public:
  static std::shared_ptr<ImageAsset> Make(
      std::string url, std::shared_ptr<ImageSource> source,
      fml::WeakPtr<AnimationHandler> handler = {});
  ImageAsset* GetImage() override { return this; }
  std::shared_ptr<ImageInstance> Clone() override { return NewInstance(); }

  ImageType GetType() const { return type_; }
  int GetWidth() const override { return decode_.original.width(); }
  int GetHeight() const override { return decode_.original.height(); }
  fml::RefPtr<GraphicsImage> GetOrPrepareImage(fml::RefPtr<GPUUnrefQueue> queue,
                                               Size size) override {
    // Static frames are invalidated on size and backend changes. Software
    // hits need neither a GPU context lookup nor another size check.
    if (use_software_rendering_ && queue) {
      if (auto frame = upload_.image.object()) {
        if (frame->failed.load()) return nullptr;
        return frame;
      }
    }
    return PrepareFrame(upload_, std::move(queue));
  }
  fml::RefPtr<GraphicsImage> GetGraphicsImage() const override {
    return upload_.Current();
  }
  size_t GetGraphicsImageAllocSize() const override {
    auto image = upload_.image.object();
    const int width = image ? image->width() : decode_.original.width();
    const int height = image ? image->height() : decode_.original.height();
    return width > 0 && height > 0 ? static_cast<size_t>(width) * height * 4
                                   : 0;
  }

  void SetUseSoftwareRendering(bool use_software_rendering) {
    if (use_software_rendering_ != use_software_rendering) {
      upload_.image.reset();
      use_software_rendering_ = use_software_rendering;
    }
  }

  template <typename Calculator>
  void SetExpectSizeCalculator(Calculator&& calculator, bool force_original) {
    if (decode_.original.isEmpty()) return;
    auto size = decode_.original.dimensions();
    SetRenderSize(force_original ? size : calculator(size));
  }
  const std::string& GetUrl() const { return url_; }
  const std::string& GetCacheIdentifier() const {
    return cache_identifier_.empty() ? url_ : cache_identifier_;
  }
  void SetCacheIdentifier(const std::string& cache_identifier) {
    cache_identifier_ = cache_identifier;
  }
  // Bounds used by the decoder; zero means intrinsic resolution.
  Size GetDecodeSize() const { return decode_size_; }
  void SetDecodeSize(Size size) { decode_size_ = size; }

  bool IsSVG() const { return type_ == ImageType::kSVG; }

  void SetMipmapped(bool mipmapped) { mipmapped_ = mipmapped; }
  bool IsMipmapped() const { return mipmapped_; }
  bool HasResized() const;
  bool ShouldUseMipmap() const { return IsMipmapped() && HasResized(); }

  bool MatchesDecodeSize(Size request) const {
    return decode_size_.IsZero() ||
           (!request.IsZero() && request.width() <= decode_size_.width() &&
            request.height() <= decode_size_.height());
  }

  virtual std::shared_ptr<ImageInstance> NewInstance() {
    // A failed attempt is retried on a new request, never on every paint.
    if (auto frame = upload_.image.object(); frame && frame->failed.load()) {
      upload_.image.reset();
    }
    return shared_from_this();
  }

 protected:
  void SetRenderSize(skity::Vec2 size);

  // The failure bit travels with the destination. Late failures cannot
  // invalidate a newer frame and require no extra allocation or UI task.
  struct Frame final : GraphicsImageSkity {
    using GraphicsImageSkity::GraphicsImageSkity;
    std::atomic<bool> failed{false};
  };

  struct UploadState {
    fml::RefPtr<GraphicsImage> Current() const {
      auto frame = image.object();
      if (frame && frame->failed.load()) return nullptr;
      return frame;
    }
    GPUObject<Frame> image;
    std::weak_ptr<skity::GPUContext> context;
    bool mipmapped = false;
  };

  fml::RefPtr<GraphicsImage> PrepareFrame(
      UploadState& state, fml::RefPtr<GPUUnrefQueue> queue,
      std::shared_ptr<AnimatedImageSource> animation = nullptr, int frame = 0,
      std::weak_ptr<ImageInstance> lifetime = {});
  class Playback;

  std::string url_;
  // Only data URIs and inline SVG need a key distinct from the URL.
  std::string cache_identifier_;
  Size decode_size_;
  ImageType type_ = ImageType::kStatic;
  ImageAssetState<std::shared_ptr<ImageSource>, std::weak_ptr<ImageSource>>
      decode_;
  UploadState upload_;
  bool mipmapped_ = false;
  bool use_software_rendering_ = false;
};

#endif  // ENABLE_SKITY
}  // namespace clay
#endif  // CLAY_GFX_IMAGE_IMAGE_ASSET_H_

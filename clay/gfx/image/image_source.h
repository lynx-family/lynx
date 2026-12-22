// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_IMAGE_IMAGE_SOURCE_H_
#define CLAY_GFX_IMAGE_IMAGE_SOURCE_H_

#ifndef ENABLE_SKITY
#include "clay/gfx/image/image_descriptor.h"

namespace clay {
// Skia's descriptor already owns the generator and serializes frame decoding.
// Keep its intrusive reference counting and native frame format.
using ImageSource = ImageDescriptor;
}  // namespace clay
#else
#include <memory>
#include <tuple>

#include "base/include/compiler_specific.h"
#include "clay/gfx/image/image_info.h"
#include "clay/gfx/rendering_backend.h"
#include "clay/gfx/shared_image/shared_image_sink.h"

namespace clay {

class AnimatedImageSource {
 public:
  virtual ~AnimatedImageSource() = default;

  // Raw frame durations are in milliseconds. Playback timing and loop state
  // belong exclusively to AnimatedImagePlayer.
  virtual int GetFrameCount() const = 0;
  virtual int64_t GetFrameDuration(int frame_index) const = 0;

  // Returns a complete frame snapshot, including any required composition.
  // Calls may skip frames or seek backwards. Mutable decoder caches must be
  // synchronized because decoding runs independently of playback updates.
  virtual std::shared_ptr<skity::Pixmap> DecodeFrame(
      int frame_index, const ImageInfo& render_info) = 0;
};

class ImageSource : public std::enable_shared_from_this<ImageSource> {
 public:
  // Decode encoded bytes at their intrinsic size for CPU pixel consumers.
  // Implemented by the Android and iOS platform image backends.
  static std::shared_ptr<skity::Pixmap> DecodeToPixmap(const void* bytes,
                                                       size_t size);

  virtual ~ImageSource() = default;

  ALWAYS_INLINE ImageInfo image_info() {
    return ImageInfo::makeWH(GetWidth(), GetHeight());
  }

  ALWAYS_INLINE std::shared_ptr<skity::Pixmap> DecodeFrame(
      int width, int height, AnimatedImageSource* animation, int frame) {
    auto info = ImageInfo::makeWH(width, height);
    return animation ? animation->DecodeFrame(frame, info) : ToBitmap(info);
  }

  virtual int GetWidth() = 0;
  virtual int GetHeight() = 0;
  virtual skity::ColorType GetColorType() = 0;
  virtual skity::AlphaType GetAlphaType() = 0;

  virtual std::shared_ptr<skity::Pixmap> ToBitmap(
      const ImageInfo& render_info) = 0;

  virtual bool IsAnimated() = 0;
  virtual std::unique_ptr<AnimatedImageSource> CreateAnimation() = 0;
};
}  // namespace clay

#endif  // ENABLE_SKITY
#endif  // CLAY_GFX_IMAGE_IMAGE_SOURCE_H_

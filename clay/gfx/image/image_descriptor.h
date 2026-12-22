// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_IMAGE_IMAGE_DESCRIPTOR_H_
#define CLAY_GFX_IMAGE_IMAGE_DESCRIPTOR_H_

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

#include "base/include/fml/macros.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/task_runner.h"
#include "clay/gfx/gfx_rendering_backend.h"
#include "clay/gfx/image/graphics_image.h"
#include "clay/gfx/rendering_backend.h"

#ifndef ENABLE_SKITY
#include "third_party/skia/include/core/SkBitmap.h"
class SkCodec;
class SkImageGenerator;
#endif

namespace clay {

#ifdef ENABLE_SKITY
class ImageSource;
#endif

struct FrameInfo {
  fml::RefPtr<GraphicsImage> image;
  int duration = 0;
};

// Resource geometry and scheduling shared by software and texture sources.
// The owner thread updates the target. Tasks only see the submitted size.
struct ImageDecodeState {
  GrImageInfo original;
  GrImageInfo target;

  const GrImageInfo& Info() const {
    return target.isEmpty() ? original : target;
  }

  bool Matches(const GraphicsImage& image) const {
    const auto& info = Info();
    const auto size = image.dimensions();
    return size.x == info.width() && size.y == info.height();
  }

  // Reuse a fitting target. When either axis grows, use the requested pair
  // rather than combining unrelated aspect ratios into a larger texture.
  bool SetSize(skity::Vec2 size, bool force_original = false,
               bool svg = false) {
    if (!force_original &&
        (!(size.x > 0 && size.y > 0) ||
         (size.x <= target.width() && size.y <= target.height())))
      return false;
    int width = original.width();
    int height = original.height();
    if (!force_original && size.x <= width && size.y <= height) {
      // Match the original pixel truncation. A subpixel dimension must not
      // produce an empty bitmap or fall back to a full-size allocation.
      width = std::max(1, static_cast<int>(size.x));
      height = std::max(1, static_cast<int>(size.y));
    } else if (svg) {
      width = std::max(target.width(), static_cast<int>(size.x));
      height = std::max(target.height(), static_cast<int>(size.y));
    }
    if (width == target.width() && height == target.height()) return false;
    target = original.makeWH(width, height);
    return true;
  }
};

// Only animated consumers allocate a cursor. A retained bitmap shares the
// immutable pixels of a published frame.
struct FrameCursor {
#ifndef ENABLE_SKITY
  int next = 0;
  int prior_index = -1;
  SkBitmap prior;
#endif
};

// Immutable image metadata and pixel source. Only animated playback needs
// per-consumer frame state.
class ImageDescriptor final
    : public fml::RefCountedThreadSafe<ImageDescriptor> {
 public:
  ~ImageDescriptor();
#ifdef ENABLE_SKITY
  explicit ImageDescriptor(std::shared_ptr<ImageSource> image);
  static fml::RefPtr<ImageDescriptor> FromPlatform(
      std::shared_ptr<ImageSource> image);
#else
  ImageDescriptor(GrDataPtr data, const SkImageInfo& info, size_t row_bytes);
  ImageDescriptor(GrDataPtr data, std::unique_ptr<SkCodec> codec,
                  bool low_quality);
  ImageDescriptor(GrDataPtr data, std::unique_ptr<SkImageGenerator> generator);
#endif
  static fml::RefPtr<ImageDescriptor> Create(
      GrDataPtr data, bool enable_low_quality_image = false);
  FrameInfo DecodeFrame(uint32_t width, uint32_t height,
                        FrameCursor* cursor = nullptr);
  int FrameCount() const { return frame_count_; }
  bool IsSingleFrame() const { return frame_count_ == 1; }
  int width() const { return image_info_.width(); }
  int height() const { return image_info_.height(); }
  const GrImageInfo& image_info() const { return image_info_; }

 private:
#ifdef ENABLE_SKITY
  std::shared_ptr<ImageSource> image_;
#else
  fml::RefPtr<GraphicsImage> DecodeRaster(uint32_t width, uint32_t height);
  fml::RefPtr<GraphicsImage> DecodeBitmap(const SkImageInfo& info);
  fml::RefPtr<GraphicsImage> Get565Image() const;

  GrDataPtr buffer_;
  size_t row_bytes_ = 0;
  std::unique_ptr<SkCodec> codec_;
  std::unique_ptr<SkImageGenerator> platform_image_generator_;
  std::mutex mutex_;
#endif
  GrImageInfo image_info_;
  int frame_count_ = 1;

  FML_FRIEND_MAKE_REF_COUNTED(ImageDescriptor);
  FML_FRIEND_REF_COUNTED_THREAD_SAFE(ImageDescriptor);
};

}  // namespace clay

#endif  // CLAY_GFX_IMAGE_IMAGE_DESCRIPTOR_H_

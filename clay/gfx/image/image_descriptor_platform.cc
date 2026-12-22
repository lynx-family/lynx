// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <utility>

#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/image_source.h"
#include "skity/graphic/image.hpp"

namespace clay {

ImageDescriptor::~ImageDescriptor() = default;
fml::RefPtr<ImageDescriptor> ImageDescriptor::Create(
    GrDataPtr data, bool enable_low_quality_image) {
  return nullptr;
}

fml::RefPtr<ImageDescriptor> ImageDescriptor::FromPlatform(
    std::shared_ptr<ImageSource> codec) {
  if (!codec) return nullptr;
  return fml::MakeRefCounted<ImageDescriptor>(std::move(codec));
}

ImageDescriptor::ImageDescriptor(std::shared_ptr<ImageSource> image)
    : image_(std::move(image)) {
  image_info_ = image_->image_info();
}

FrameInfo ImageDescriptor::DecodeFrame(uint32_t width, uint32_t height,
                                       FrameCursor*) {
  auto pixels = image_->ToBitmap(ImageInfo::makeWH(width, height));
  auto image = pixels ? skity::Image::MakeImage(std::move(pixels)) : nullptr;
  return {image ? GraphicsImage::Make(std::move(image)) : nullptr, 0};
}

}  // namespace clay

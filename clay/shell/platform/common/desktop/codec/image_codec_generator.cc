// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/common/desktop/codec/image_codec_generator.h"

#include <memory>
#include <mutex>
#include <utility>

#include "skity/graphic/image.hpp"

namespace clay {
namespace {

std::shared_ptr<skity::Pixmap> ScalePixmap(
    std::shared_ptr<skity::Pixmap> pixmap, const ImageInfo& render_info) {
  if (!pixmap || render_info.width() <= 0 || render_info.height() <= 0) {
    return pixmap;
  }
  auto target_width = static_cast<uint32_t>(render_info.width());
  auto target_height = static_cast<uint32_t>(render_info.height());
  if (pixmap->Width() == target_width && pixmap->Height() == target_height) {
    return pixmap;
  }

  auto image = skity::Image::MakeImage(pixmap);
  if (!image) {
    return pixmap;
  }
  auto scaled_pixmap = std::make_shared<skity::Pixmap>(
      target_width, target_height, pixmap->GetAlphaType(),
      pixmap->GetColorType());
  scaled_pixmap->SetColorInfo(pixmap->GetAlphaType(), pixmap->GetColorType(),
                              pixmap->GetColorSpace());
  if (!image->ScalePixels(scaled_pixmap, nullptr,
                          skity::SamplingOptions(skity::FilterMode::kLinear,
                                                 skity::MipmapMode::kNone))) {
    return pixmap;
  }
  return scaled_pixmap;
}

}  // namespace

std::shared_ptr<skity::Pixmap> DesktopImageAnimation::DecodeFrame(
    int index, const ImageInfo& render_info) {
  if (index < 0 || index >= GetFrameCount()) return nullptr;
  std::shared_ptr<skity::Pixmap> frame;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index < index_) {
      index_ = -1;
      current_.reset();
    }
    while (index_ < index) {
      auto next = DecodeNext(index_ + 1, current_);
      if (!next) {
        // A failed decoder may already have advanced its internal cursor.
        current_.reset();
        index_ = -1;
        return nullptr;
      }
      current_ = std::move(next);
      ++index_;
    }
    frame = current_;
  }
  return ScalePixmap(std::move(frame), render_info);
}

std::shared_ptr<skity::Pixmap> ImageCodecGenerator::ToBitmap(
    const ImageInfo& info) {
  return ScalePixmap(initial_pixmap_, info);
}

}  // namespace clay

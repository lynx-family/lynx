// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_SKITY_IMAGE_CODEC_H_
#define CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_SKITY_IMAGE_CODEC_H_

#include <memory>
#include <mutex>

#include "clay/gfx/geometry/size.h"
#include "clay/shell/platform/common/desktop/codec/image_codec_generator.h"
#include "skity/codec/codec.hpp"
#include "skity/io/data.hpp"

namespace clay {

class SkityImageCodecGenerator final : public ImageCodecGenerator {
 public:
  static std::shared_ptr<ImageCodecGenerator> Create(
      std::shared_ptr<skity::Data> encoded_data, const Size& decode_size);

  bool IsAnimated() override { return true; }
  std::shared_ptr<skity::Pixmap> ToBitmap(const ImageInfo& info) override;
  std::unique_ptr<AnimatedImageSource> CreateAnimation() override;

 private:
  class Animation;
  SkityImageCodecGenerator(
      std::shared_ptr<skity::Codec> codec,
      std::shared_ptr<skity::MultiFrameDecoder> multi_frame_decoder,
      std::shared_ptr<skity::Pixmap> initial_pixmap, int frame_count);

  const std::shared_ptr<skity::Codec> codec_;
  const std::shared_ptr<skity::MultiFrameDecoder> multi_frame_decoder_;
  const int frame_count_;
  std::mutex mutex_;
};

}  // namespace clay

#endif  // CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_SKITY_IMAGE_CODEC_H_

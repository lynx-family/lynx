// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_IMAGE_CODEC_GENERATOR_H_
#define CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_IMAGE_CODEC_GENERATOR_H_

#include <memory>
#include <mutex>
#include <utility>

#include "clay/gfx/image/image_source.h"
#include "skity/io/pixmap.hpp"

namespace clay {

// Sequential desktop decoders share seeking, frame retention and scaling.
// Each playback owns one cursor. Only the decoder knows how to compose a frame.
class DesktopImageAnimation : public AnimatedImageSource {
 public:
  std::shared_ptr<skity::Pixmap> DecodeFrame(
      int index, const ImageInfo& render_info) final;

 private:
  // Index zero begins a fresh sequence. Never modify a published predecessor.
  virtual std::shared_ptr<skity::Pixmap> DecodeNext(
      int index, const std::shared_ptr<skity::Pixmap>& previous) = 0;
  std::mutex mutex_;
  std::shared_ptr<skity::Pixmap> current_;
  int index_ = -1;
};

// A static source only retains the decoded pixels. Animated codecs extend
// this source with the state needed to create independent playback cursors.
class ImageCodecGenerator : public ImageSource {
 public:
  explicit ImageCodecGenerator(std::shared_ptr<skity::Pixmap> pixels)
      : initial_pixmap_(std::move(pixels)) {}

  int GetWidth() override { return initial_pixmap_->Width(); }
  int GetHeight() override { return initial_pixmap_->Height(); }
  skity::ColorType GetColorType() override {
    return initial_pixmap_->GetColorType();
  }
  skity::AlphaType GetAlphaType() override {
    return initial_pixmap_->GetAlphaType();
  }
  std::shared_ptr<skity::Pixmap> ToBitmap(const ImageInfo& info) override;
  bool IsAnimated() override { return false; }
  std::unique_ptr<AnimatedImageSource> CreateAnimation() override {
    return nullptr;
  }

 protected:
  const std::shared_ptr<skity::Pixmap> initial_pixmap_;
};

}  // namespace clay

#endif  // CLAY_SHELL_PLATFORM_COMMON_DESKTOP_CODEC_IMAGE_CODEC_GENERATOR_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/common/desktop/codec/skity_image_codec.h"

#include <limits>
#include <memory>
#include <utility>

#include "skity/codec/codec.hpp"

namespace clay {
namespace {

bool IsValidPixmap(const std::shared_ptr<skity::Pixmap>& pixmap) {
  return pixmap && pixmap->Addr() && pixmap->Width() > 0 &&
         pixmap->Height() > 0 && pixmap->RowBytes() > 0;
}

std::shared_ptr<skity::Pixmap> CopyPixmap(
    const std::shared_ptr<skity::Pixmap>& source) {
  if (!IsValidPixmap(source) ||
      source->Height() >
          std::numeric_limits<size_t>::max() / source->RowBytes()) {
    return nullptr;
  }
  auto data = skity::Data::MakeWithCopy(source->Addr(),
                                        source->RowBytes() * source->Height());
  if (!data) {
    return nullptr;
  }
  auto copy = std::make_shared<skity::Pixmap>(
      std::move(data), source->RowBytes(), source->Width(), source->Height(),
      source->GetAlphaType(), source->GetColorType());
  copy->SetColorInfo(source->GetAlphaType(), source->GetColorType(),
                     source->GetColorSpace());
  return copy;
}

std::shared_ptr<skity::Pixmap> DecodeInitialPixmap(
    const std::shared_ptr<skity::Codec>& codec, const Size& decode_size,
    bool is_animated) {
  if (is_animated || decode_size.IsZero()) {
    return codec->Decode();
  }
  auto pixmap = codec->Decode(
      skity::DecodeOptions{decode_size.width(), decode_size.height()});
  return pixmap ? pixmap : codec->Decode();
}

}  // namespace

std::shared_ptr<ImageCodecGenerator> SkityImageCodecGenerator::Create(
    std::shared_ptr<skity::Data> encoded_data, const Size& decode_size) {
  if (!encoded_data || encoded_data->IsEmpty()) {
    return nullptr;
  }
  auto codec = skity::Codec::MakeFromData(encoded_data);
  if (!codec) {
    return nullptr;
  }
  codec->SetData(encoded_data);
  auto multi_frame_decoder = codec->DecodeMultiFrame();
  const int decoded_frame_count =
      multi_frame_decoder ? multi_frame_decoder->GetFrameCount() : 0;
  const bool is_animated = decoded_frame_count > 1;

  auto current_pixmap = DecodeInitialPixmap(codec, decode_size, is_animated);
  if (!IsValidPixmap(current_pixmap)) {
    return nullptr;
  }
  if (!current_pixmap->SetColorInfo(skity::AlphaType::kPremul_AlphaType,
                                    current_pixmap->GetColorType(),
                                    current_pixmap->GetColorSpace())) {
    return nullptr;
  }
  if (!is_animated)
    return std::make_shared<ImageCodecGenerator>(std::move(current_pixmap));
  return std::shared_ptr<SkityImageCodecGenerator>(new SkityImageCodecGenerator(
      std::move(codec), std::move(multi_frame_decoder),
      std::move(current_pixmap), decoded_frame_count));
}

SkityImageCodecGenerator::SkityImageCodecGenerator(
    std::shared_ptr<skity::Codec> codec,
    std::shared_ptr<skity::MultiFrameDecoder> multi_frame_decoder,
    std::shared_ptr<skity::Pixmap> initial_pixmap, int frame_count)
    : ImageCodecGenerator(std::move(initial_pixmap)),
      codec_(std::move(codec)),
      multi_frame_decoder_(std::move(multi_frame_decoder)),
      frame_count_(frame_count) {}

std::shared_ptr<skity::Pixmap> SkityImageCodecGenerator::ToBitmap(
    const ImageInfo& info) {
  // Never expose the animation's compositing seed. Scaling already produced
  // a private snapshot unless the original pixels were returned as fallback.
  auto pixels = ImageCodecGenerator::ToBitmap(info);
  return pixels == initial_pixmap_ ? CopyPixmap(pixels) : pixels;
}

class SkityImageCodecGenerator::Animation final : public DesktopImageAnimation {
 public:
  explicit Animation(std::shared_ptr<SkityImageCodecGenerator> source)
      : source_(std::move(source)) {}

  int GetFrameCount() const override { return source_->frame_count_; }

  int64_t GetFrameDuration(int index) const override {
    if (index < 0 || index >= GetFrameCount()) return 0;
    std::lock_guard<std::mutex> lock(source_->mutex_);
    auto info = source_->multi_frame_decoder_->GetFrameInfo(index);
    return info ? info->GetDuration() : -1;
  }

 private:
  std::shared_ptr<skity::Pixmap> DecodeNext(
      int index, const std::shared_ptr<skity::Pixmap>& previous) override {
    // Skity may composite into its input. Keep the source and published
    // snapshots immutable and copy only when another frame is requested.
    auto pixels = CopyPixmap(previous ? previous : source_->initial_pixmap_);
    if (!pixels ||
        !pixels->SetColorInfo(skity::AlphaType::kUnpremul_AlphaType,
                              pixels->GetColorType(), pixels->GetColorSpace()))
      return nullptr;
    std::lock_guard<std::mutex> lock(source_->mutex_);
    auto& decoder = source_->multi_frame_decoder_;
    auto info = decoder->GetFrameInfo(index);
    if (!info) return nullptr;
    auto frame = decoder->DecodeFrame(info, std::move(pixels));
    if (!IsValidPixmap(frame) ||
        !frame->SetColorInfo(skity::AlphaType::kPremul_AlphaType,
                             frame->GetColorType(), frame->GetColorSpace()))
      return nullptr;
    return frame;
  }

  const std::shared_ptr<SkityImageCodecGenerator> source_;
};

std::unique_ptr<AnimatedImageSource>
SkityImageCodecGenerator::CreateAnimation() {
  return std::make_unique<Animation>(
      std::static_pointer_cast<SkityImageCodecGenerator>(shared_from_this()));
}

}  // namespace clay

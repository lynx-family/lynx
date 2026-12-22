// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <utility>

#include "base/trace/native/trace_event.h"
#include "build/build_config.h"
#include "clay/fml/logging.h"
#include "clay/fml/mapping.h"
#include "clay/gfx/graphics_isolate.h"
#include "clay/gfx/image/image_descriptor.h"
#include "third_party/skia/include/codec/SkCodec.h"
#include "third_party/skia/include/codec/SkCodecAnimation.h"
#include "third_party/skia/include/codec/SkPixmapUtils.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkColorPriv.h"
#include "third_party/skia/include/core/SkImageGenerator.h"
#include "third_party/skia/include/core/SkImageInfo.h"

#ifdef ENABLE_TT_HEIF_DECODER
#include "clay/gfx/image/heif_decoder.h"
#endif

#ifdef OS_MACOSX
#include "third_party/skia/include/ports/SkImageGeneratorCG.h"
#define PLATFORM_IMAGE_GENERATOR(data) \
  SkImageGeneratorCG::MakeFromEncodedCG(data)
#elif OS_WIN
#include "third_party/skia/include/ports/SkImageGeneratorWIC.h"
#define PLATFORM_IMAGE_GENERATOR(data) \
  SkImageGeneratorWIC::MakeFromEncodedWIC(data)
#else
#define PLATFORM_IMAGE_GENERATOR(data) \
  std::unique_ptr<SkImageGenerator>(nullptr)
#endif

namespace clay {

// static
fml::RefPtr<ImageDescriptor> ImageDescriptor::Create(
    sk_sp<SkData> data, bool enable_low_quality_image) {
  if (!data) {
    FML_DLOG(ERROR) << "Buffer parameter must not be null";
    return nullptr;
  }

  // This call will succeed if Skia has a built-in codec for this.
  // If it fails, we will check if the platform knows how to decode this image.
  std::unique_ptr<SkCodec> codec = SkCodec::MakeFromData(data);
  if (codec) {
    return fml::MakeRefCounted<ImageDescriptor>(
        std::move(data), std::move(codec), enable_low_quality_image);
  }

  std::unique_ptr<SkImageGenerator> generator = PLATFORM_IMAGE_GENERATOR(data);
  if (generator) {
    return fml::MakeRefCounted<ImageDescriptor>(std::move(data),
                                                std::move(generator));
  }
  // We don't have a Skia codec for this image, and the platform doesn't
  // know how to decode it.
#ifdef ENABLE_TT_HEIF_DECODER
  // Try using fresco decoder
  const uint8_t* heif_data = data->bytes();
  uint32_t data_size = data->size();
  if (HeifDecoder::IsHeifFile(heif_data, data_size)) {
    uint32_t width, height, rotation = 0;
    uint64_t duration = 0;
    bool is_sequence = false;
    HeifDecoder::GetHeifImageInfo(heif_data, data_size, &width, &height,
                                  &rotation, &is_sequence, &duration);
    if (!is_sequence) {
      HeifOutputStream output = enable_low_quality_image
                                    ? HeifDecoder::DecodeStaticHeifImgToRgb(
                                          heif_data, data_size, width, height)
                                    : HeifDecoder::DecodeStaticHeifImgToRgba(
                                          heif_data, data_size, width, height);
      if (output.size == 0 || output.data == nullptr) {
        FML_DLOG(ERROR) << "Fresco decode failed";
        return nullptr;
      }
      auto info = SkImageInfo::Make(
          width, height,
          enable_low_quality_image ? kRGB_565_SkColorType
                                   : kRGBA_8888_SkColorType,
          enable_low_quality_image ? kOpaque_SkAlphaType : kPremul_SkAlphaType);
      return fml::MakeRefCounted<ImageDescriptor>(
          SkData::MakeWithCopy(output.data, output.size), info,
          info.minRowBytes());
    } else {
      // TODO(fangzheyuan): support anim heic.
      FML_DLOG(ERROR) << "UnSupport decoding anim heic format current";
      return nullptr;
    }
  }
#endif
  FML_DLOG(ERROR) << "Invalid image data";
  return nullptr;
}

ImageDescriptor::~ImageDescriptor() = default;

ImageDescriptor::ImageDescriptor(GrDataPtr buffer, const SkImageInfo& info,
                                 size_t row_bytes)
    : buffer_(std::move(buffer)), row_bytes_(row_bytes), image_info_(info) {}

ImageDescriptor::ImageDescriptor(GrDataPtr buffer,
                                 std::unique_ptr<SkCodec> codec,
                                 bool low_quality)
    : buffer_(std::move(buffer)), codec_(std::move(codec)) {
  if (!codec_) return;
  image_info_ = codec_->getInfo();
  if (SkEncodedOriginSwapsWidthHeight(codec_->getOrigin()))
    image_info_ = SkPixmapUtils::SwapWidthHeight(image_info_);
  if (low_quality) {
    image_info_ = SkImageInfo::Make(width(), height(), kRGB_565_SkColorType,
                                    kOpaque_SkAlphaType);
  } else if (image_info_.alphaType() == kUnpremul_SkAlphaType) {
    image_info_ = image_info_.makeAlphaType(kPremul_SkAlphaType);
  }
  frame_count_ = std::max(1, codec_->getFrameCount());
}

ImageDescriptor::ImageDescriptor(sk_sp<SkData> buffer,
                                 std::unique_ptr<SkImageGenerator> generator)
    : buffer_(std::move(buffer)),
      platform_image_generator_(std::move(generator)) {
  if (platform_image_generator_)
    image_info_ = platform_image_generator_->getInfo();
}

namespace {
// Keep Skia's partial-image behavior for truncated or damaged streams.
bool ReadPixels(SkCodec& codec, SkBitmap& bitmap,
                const SkCodec::Options* options = nullptr) {
  auto result = codec.getPixels(bitmap.pixmap(), options);
  return result == SkCodec::kSuccess || result == SkCodec::kIncompleteInput ||
         result == SkCodec::kErrorInInput;
}

// Prior frames are in encoded coordinates. Apply EXIF only to the output,
// never to the pixels used by the codec to compose the next frame.
bool Orient(SkBitmap& bitmap, SkEncodedOrigin origin) {
  if (origin == kTopLeft_SkEncodedOrigin) return true;
  SkBitmap output;
  auto info = bitmap.info();
  if (SkEncodedOriginSwapsWidthHeight(origin))
    info = SkPixmapUtils::SwapWidthHeight(info);
  if (!output.tryAllocPixels(info) ||
      !SkPixmapUtils::Orient(output.pixmap(), bitmap.pixmap(), origin))
    return false;
  bitmap.swap(output);
  return true;
}
}  // namespace

FrameInfo ImageDescriptor::DecodeFrame(uint32_t width, uint32_t height,
                                       FrameCursor* cursor) {
  TRACE_EVENT("clay", "DecodeImage");
  if (!buffer_ || !buffer_->size() || image_info_.isEmpty()) return {};
  // The codec is shared, but the playback position belongs to its consumer.
  std::lock_guard<std::mutex> lock(mutex_);
  if (!cursor || IsSingleFrame()) return {DecodeRaster(width, height), 0};
  const int index = cursor->next;
  cursor->next = (index + 1) % frame_count_;
  SkCodec::FrameInfo frame{};
  if (!codec_->getFrameInfo(index, &frame)) return {};
  auto info = codec_->getInfo().makeColorType(kN32_SkColorType);
  if (info.alphaType() == kUnpremul_SkAlphaType)
    info = info.makeAlphaType(kPremul_SkAlphaType);
  SkBitmap bitmap;
  if (!bitmap.tryAllocPixels(info)) return {};
  SkCodec::Options options;
  options.fFrameIndex = index;
  // Reuse only a legal predecessor. Otherwise SkCodec reconstructs it.
  if (frame.fRequiredFrame != SkCodec::kNoFrame &&
      cursor->prior_index >= frame.fRequiredFrame &&
      cursor->prior_index < index &&
      cursor->prior.readPixels(bitmap.pixmap())) {
    options.fPriorFrame = cursor->prior_index;
  }
  if (!ReadPixels(*codec_, bitmap, &options)) return {};
  bitmap.setImmutable();
  if (frame.fDisposalMethod !=
      SkCodecAnimation::DisposalMethod::kRestorePrevious) {
    cursor->prior = bitmap;
    cursor->prior_index = index;
  }
  if (!Orient(bitmap, codec_->getOrigin())) return {};
  bitmap.setImmutable();
  return {GraphicsImage::MakeFromBitmap(bitmap), frame.fDuration};
}

fml::RefPtr<GraphicsImage> ImageDescriptor::DecodeBitmap(
    const SkImageInfo& info) {
  if (!codec_ && !platform_image_generator_) {
    if (!info.validRowBytes(row_bytes_) ||
        info.computeByteSize(row_bytes_) > buffer_->size())
      return nullptr;
    return GraphicsImage::MakeRasterData(info, buffer_, row_bytes_);
  }
  SkBitmap bitmap;
  auto raw = codec_ && SkEncodedOriginSwapsWidthHeight(codec_->getOrigin())
                 ? SkPixmapUtils::SwapWidthHeight(info)
                 : info;
  if (!bitmap.tryAllocPixels(raw)) return nullptr;
  if (codec_) {
    if (!ReadPixels(*codec_, bitmap) || !Orient(bitmap, codec_->getOrigin()))
      return nullptr;
  } else if (!platform_image_generator_->getPixels(bitmap.pixmap())) {
    return nullptr;
  }
  bitmap.setImmutable();
  return GraphicsImage::MakeFromBitmap(bitmap);
}

fml::RefPtr<GraphicsImage> ImageDescriptor::DecodeRaster(uint32_t width,
                                                         uint32_t height) {
  const auto original = image_info_.dimensions();
  const auto target = SkISize::Make(width, height);
  const bool resize = !target.isEmpty() && target != original;
  fml::RefPtr<GraphicsImage> image;
  if (codec_ && resize) {
    // JPEG codecs round native sampling to eighths. Round up before the final
    // scale.
    float scale = std::max(static_cast<float>(width) / original.width(),
                           static_cast<float>(height) / original.height());
    auto dimensions = [&] {
      auto size = codec_->getScaledDimensions(scale);
      if (SkEncodedOriginSwapsWidthHeight(codec_->getOrigin()))
        std::swap(size.fWidth, size.fHeight);
      return size;
    };
    auto sampled = dimensions();
    while (scale < 1.f && (sampled.width() < target.width() ||
                           sampled.height() < target.height())) {
      scale += 0.0625f;
      sampled = dimensions();
    }
    if (sampled != original && !sampled.isEmpty())
      image = DecodeBitmap(image_info_.makeDimensions(sampled));
  }
  if (!image) {
    const bool convert_565 =
        codec_ && image_info_.colorType() == kRGB_565_SkColorType &&
        codec_->getInfo().alphaType() != kOpaque_SkAlphaType;
    image = convert_565 ? Get565Image() : DecodeBitmap(image_info_);
  }
  if (!image || !image->gr_image()) return nullptr;
  if (!resize || image->imageInfo().dimensions() == target) return image;
  SkBitmap scaled;
  if (!scaled.tryAllocPixels(image->imageInfo().makeDimensions(target)) ||
      !image->scalePixels(
          scaled.pixmap(),
          SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kNone),
          SkImage::kDisallow_CachingHint))
    return nullptr;
  scaled.setImmutable();
  return GraphicsImage::MakeFromBitmap(scaled);
}

fml::RefPtr<GraphicsImage> ImageDescriptor::Get565Image() const {
  FML_DCHECK(codec_);
  SkImageInfo info = codec_->getInfo();
  int width = info.width();
  int height = info.height();

  SkBitmap temp_bitmap;
  SkImageInfo temp_info =
      info.makeColorType(kN32_SkColorType).makeAlphaType(kPremul_SkAlphaType);
  if (!temp_bitmap.tryAllocPixels(temp_info)) {
    FML_DLOG(ERROR) << "Failed to allocate memory for bitmap of size "
                    << temp_info.computeMinByteSize() << "B";
    return nullptr;
  }

  if (!ReadPixels(*codec_, temp_bitmap)) {
    FML_DLOG(ERROR) << "Failed to get pixels for image.";
    return nullptr;
  }

  SkImageInfo dst_info = info.makeColorType(kRGB_565_SkColorType)
                             .makeAlphaType(kOpaque_SkAlphaType);
  SkBitmap dst_bitmap;
  if (!dst_bitmap.tryAllocPixels(dst_info)) {
    FML_DLOG(ERROR) << "Failed to allocate memory for bitmap of size "
                    << dst_info.computeMinByteSize() << "B";
    return nullptr;
  }

  for (int y = 0; y < height; ++y) {
    uint32_t* src_row = temp_bitmap.getAddr32(0, y);
    uint16_t* dst_row = dst_bitmap.getAddr16(0, y);
    for (int x = 0; x < width; ++x) {
      uint32_t c = src_row[x];
      // Convert 8888->565
      unsigned r = SkGetPackedR32(c);
      unsigned g = SkGetPackedG32(c);
      unsigned b = SkGetPackedB32(c);
      dst_row[x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
  }

  if (!Orient(dst_bitmap, codec_->getOrigin())) return nullptr;
  dst_bitmap.setImmutable();
  return GraphicsImage::MakeFromBitmap(dst_bitmap);
}

}  // namespace clay

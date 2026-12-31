// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/public/clay.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/include/fml/macros.h"
#include "build/build_config.h"
#include "clay/fml/logging.h"
#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/image_source.h"
#include "clay/gfx/rendering_backend.h"
#if OS_ANDROID
#include "clay/gfx/shared_image/android_native_fence_sync.h"
#endif
#include "clay/gfx/shared_image/fence_sync.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#include "clay/gfx/shared_image/shared_image_sink.h"
#include "clay/gfx/shared_image/shared_image_sink_accessor.h"
#include "clay/net/loader/data_image_loader.h"
#include "clay/ui/common/isolate.h"
#if OS_HARMONY
#include "clay/gfx/shared_image/native_image_image_backing.h"
#endif
#ifdef ENABLE_SKITY
#ifdef ENABLE_SKITY_CODEC
#include "skity/codec/codec.hpp"
#endif
#include "skity/io/data.hpp"
#include "skity/io/pixmap.hpp"
#endif

namespace clay {

namespace {

ClayFenceSyncResult UnsupportedFenceOperation(const char* operation) {
#if defined(OS_WIN)
  FML_LOG(WARNING) << operation
                   << " is unsupported for this fence on Windows; "
                      "no GPU wait or completion is implied.";
#endif
  return kClayFenceSyncUnsupported;
}

SharedImageBacking::BackingType ClaySharedImageBackingTypeToBackingType(
    ClaySharedImageBackingType type) {
  switch (type) {
    case kClaySharedImageBackingTypeIOSurface:
      return SharedImageBacking::BackingType::kIOSurface;
    case kClaySharedImageBackingTypeCVPixelBuffer:
      return SharedImageBacking::BackingType::kCVPixelBuffer;
    case kClaySharedImageBackingTypeD3DTexture:
      return SharedImageBacking::BackingType::kD3DTexture;
    case kClaySharedImageBackingTypeNativeImage:
      return SharedImageBacking::BackingType::kNativeImage;
    case kClaySharedImageBackingTypeShmImage:
      return SharedImageBacking::BackingType::kShmImage;
    case kClaySharedImageBackingTypeAngleShmImage:
      return SharedImageBacking::BackingType::kAngleShmImage;
    case kClaySharedImageBackingTypeEGLImage:
      return SharedImageBacking::BackingType::kEGLImage;
    case kClaySharedImageBackingTypeAHardwareBuffer:
      return SharedImageBacking::BackingType::kAHardwareBuffer;
  }
  FML_UNREACHABLE();
}

SharedImageBacking::PixelFormat ClaySharedImageBackingPixelFormatToPixelFormat(
    ClaySharedImageBackingPixelFormat type) {
  switch (type) {
    case kClaySharedImageBackingPixelFormatNative8888:
      return SharedImageBacking::PixelFormat::kNative8888;
    case kClaySharedImageBackingPixelFormatRGBA8:
      return SharedImageBacking::PixelFormat::kRGBA8888;
  }
  FML_UNREACHABLE();
}

class ExternalFenceSync final : public FenceSync {
 public:
  ExternalFenceSync(ClayVoidCallback wait_callback,
                    ClayVoidCallback delete_callback, void* user_data)
      : wait_callback_(wait_callback),
        delete_callback_(delete_callback),
        user_data_(user_data) {}

  ExternalFenceSync(ClayFenceWaitCallback wait_callback,
                    ClayVoidCallback delete_callback, void* user_data)
      : result_callback_(wait_callback),
        delete_callback_(delete_callback),
        user_data_(user_data) {
    MarkReverse();
  }

  ~ExternalFenceSync() override {
    if (delete_callback_) {
      delete_callback_(user_data_);
    }
  }

  bool ClientWait() override {
    if (result_callback_) {
      return CheckAccess(UINT64_MAX) == PollResult::kSignaled;
    }
    if (wait_callback_) {
      wait_callback_(user_data_);
      return true;
    }
    return false;
  }

  PollResult CheckAccess(uint64_t timeout_ns) override {
    if (!result_callback_) return PollResult::kUnsupported;
    const auto state = terminal_.load();
    if (state != PollResult::kPending) return state;
    switch (result_callback_(user_data_, timeout_ns)) {
      case kClayFenceSyncSignaled:
        return terminal_ = PollResult::kSignaled;
      case kClayFenceSyncPending:
        return PollResult::kPending;
      default:
        return terminal_ = PollResult::kFailed;
    }
  }

  Type GetType() const override {
    return clay::FenceSync::Type::kClientWaitOnly;
  }

 private:
  ClayVoidCallback wait_callback_ = nullptr;
  std::atomic<PollResult> terminal_{PollResult::kPending};
  ClayFenceWaitCallback result_callback_ = nullptr;
  ClayVoidCallback delete_callback_;
  void* user_data_;
};
// ClayBitmap has no stride field. Borrow packed RGBA directly and allocate
// once for a format conversion or padded rows.
#ifndef ENABLE_SKITY
using DecodedPixels = fml::RefPtr<GraphicsImage>;
#else
using DecodedPixels = std::shared_ptr<skity::Pixmap>;
#endif

[[maybe_unused]] bool MakeClayBitmap(DecodedPixels image, ClayBitmap* out) {
#ifndef ENABLE_SKITY
  SkPixmap pixels;
  if (!image || !image->peekPixels(&pixels) || !pixels.addr() ||
      pixels.width() <= 0 || pixels.height() <= 0)
    return false;
  const uint32_t width = pixels.width(), height = pixels.height();
  const auto info = SkImageInfo::Make(width, height, kRGBA_8888_SkColorType,
                                      kPremul_SkAlphaType);
  const bool packed = pixels.colorType() == info.colorType() &&
                      pixels.alphaType() == info.alphaType() &&
                      pixels.rowBytes() == info.minRowBytes();
#else
  if (!image || !image->Addr() ||
      image->GetColorType() != skity::ColorType::kRGBA || !image->Width() ||
      !image->Height() || image->Width() > image->RowBytes() / 4 ||
      image->Height() > std::numeric_limits<size_t>::max() / image->RowBytes())
    return false;
  const uint32_t width = image->Width(), height = image->Height();
  const bool packed = image->RowBytes() == static_cast<size_t>(width) * 4;
#endif
  if (width > std::numeric_limits<size_t>::max() / 4 / height) return false;
  const size_t stride = static_cast<size_t>(width) * 4;
  const size_t size = stride * height;
  if (packed) {
#ifndef ENABLE_SKITY
    ClayDataHolder holder{size, pixels.addr(), image.AbandonRef(),
                          [](const void*, void* owner) {
                            static_cast<GraphicsImage*>(owner)->Release();
                          }};
#else
    ClayDataHolder holder{size, image->Addr(),
                          new DecodedPixels(std::move(image)),
                          [](const void*, void* owner) {
                            delete static_cast<DecodedPixels*>(owner);
                          }};
#endif
    *out = {sizeof(*out), width, height, holder};
    return true;
  }
  auto* buffer = static_cast<uint8_t*>(std::malloc(size));
  if (!buffer) return false;
#ifndef ENABLE_SKITY
  if (!pixels.readPixels(info, buffer, stride)) {
    std::free(buffer);
    return false;
  }
#else
  for (uint32_t y = 0; y < height; ++y) {
    std::memcpy(buffer + y * stride, image->Addr8(0, y), stride);
  }
#endif
  *out = {sizeof(*out),
          width,
          height,
          {size, buffer, buffer,
           [](const void*, void* owner) { std::free(owner); }}};
  return true;
}

// The synchronous API calls this directly. Only the asynchronous API posts
// work.
const char* DecodeBitmap(GrDataPtr data, ClayBitmap* out) {
  if (!data) return "Invalid image data.";
#ifndef ENABLE_SKITY
  auto source = ImageDescriptor::Create(std::move(data));
  if (!source) return "Invalid image data.";
  auto pixels = source->DecodeFrame(source->width(), source->height()).image;
#elif defined(CLAY_USE_PLATFORM_BITMAP_CODEC)
  auto pixels =
      ImageSource::DecodeToPixmap(DATA_GET_DATA(data), DATA_GET_SIZE(data));
#elif defined(ENABLE_SKITY_CODEC)
  auto codec = skity::Codec::MakeFromData(data);
  if (!codec) return "Invalid image data.";
  codec->SetData(data);
  auto pixels = codec->Decode();
  if (!pixels || !pixels->SetColorInfo(skity::AlphaType::kPremul_AlphaType,
                                       pixels->GetColorType())) {
    return "Failed to decode image";
  }
#else
  return "Image decoding requires Skity codec support.";
#endif
#if !defined(ENABLE_SKITY) || defined(CLAY_USE_PLATFORM_BITMAP_CODEC) || \
    defined(ENABLE_SKITY_CODEC)
  return MakeClayBitmap(std::move(pixels), out) ? nullptr
                                                : "Failed to decode image";
#endif
}

class ClayBitmapCallbackWrapper {
 public:
  ClayBitmapCallbackWrapper(ClayBitmapDecodeCallback callback, void* user_data)
      : callback_(callback), user_data_(user_data) {}

  void Complete(const char* error, const ClayBitmap* result) {
    std::exchange(callback_, nullptr)(error, error ? nullptr : result,
                                      user_data_);
  }

  ~ClayBitmapCallbackWrapper() {
    if (callback_) {
      callback_("Unable to call Callback due to shutdown", nullptr, user_data_);
    }
  }

  BASE_DISALLOW_COPY_AND_ASSIGN(ClayBitmapCallbackWrapper);

 private:
  ClayBitmapDecodeCallback callback_;
  void* user_data_;
};

}  // namespace

CLAY_EXTERN_C ClaySharedImageRef ClayCreateSharedImage(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size) {
  return ClayCreateSharedImageWithColorSpace(type, pixel_format, size,
                                             kClayColorSpaceSRGB);
}

CLAY_EXTERN_C ClaySharedImageRef ClayCreateSharedImageFromHandle(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClaySharedImageNativeHandle handle) {
  return ClayCreateSharedImageFromHandleWithColorSpace(
      type, pixel_format, size, handle, kClayColorSpaceSRGB);
}

CLAY_EXTERN_C ClaySharedImageRef ClayCreateSharedImageWithColorSpace(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClayColorSpace color_space) {
  return ClayCreateSharedImageFromHandleWithColorSpace(type, pixel_format, size,
                                                       nullptr, color_space);
}

CLAY_EXTERN_C ClaySharedImageRef ClayCreateSharedImageFromHandleWithColorSpace(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClaySharedImageNativeHandle handle, ClayColorSpace color_space) {
  if (!size) {
    return nullptr;
  }
  skity::Vec2 sk_size{static_cast<int32_t>(size->width),
                      static_cast<int32_t>(size->height)};
  auto backing = SharedImageBacking::Create(
      ClaySharedImageBackingTypeToBackingType(type),
      ClaySharedImageBackingPixelFormatToPixelFormat(pixel_format), sk_size,
      handle ? std::optional<GraphicsMemoryHandle>(
                   reinterpret_cast<GraphicsMemoryHandle>(handle))
             : std::nullopt,
      color_space);
  if (!backing) {
    return nullptr;
  }
  backing->AddRef();
  return reinterpret_cast<ClaySharedImageRef>(backing.get());
}

CLAY_EXTERN_C ClayColorSpace
ClaySharedImageGetColorSpace(ClaySharedImageRef shared_image_ref) {
  return shared_image_ref
             ? reinterpret_cast<SharedImageBacking*>(shared_image_ref)
                   ->GetColorSpace()
             : kClayColorSpaceSRGB;
}

CLAY_EXTERN_C ClaySharedImageRef
ClayRetainSharedImage(ClaySharedImageRef shared_image_ref) {
  reinterpret_cast<SharedImageBacking*>(shared_image_ref)->AddRef();
  return shared_image_ref;
}

CLAY_EXTERN_C void ClayReleaseSharedImage(ClaySharedImageRef shared_image_ref) {
  if (shared_image_ref) {
    reinterpret_cast<SharedImageBacking*>(shared_image_ref)->Release();
  }
}

CLAY_EXTERN_C void ClaySharedImageGetBacking(
    ClaySharedImageRef shared_image_ref, ClaySharedImageBackingType* out_type,
    ClaySharedImageBackingPixelFormat* out_format,
    ClaySharedImageNativeHandle* out_handle) {
  SharedImageBacking* shared_image =
      reinterpret_cast<SharedImageBacking*>(shared_image_ref);
  if (out_type) {
    switch (shared_image->GetType()) {
      case SharedImageBacking::BackingType::kIOSurface:
        *out_type = kClaySharedImageBackingTypeIOSurface;
        break;
      case SharedImageBacking::BackingType::kCVPixelBuffer:
        *out_type = kClaySharedImageBackingTypeCVPixelBuffer;
        break;
      case SharedImageBacking::BackingType::kD3DTexture:
        *out_type = kClaySharedImageBackingTypeD3DTexture;
        break;
      case SharedImageBacking::BackingType::kNativeImage:
        *out_type = kClaySharedImageBackingTypeNativeImage;
        break;
      case SharedImageBacking::BackingType::kShmImage:
        *out_type = kClaySharedImageBackingTypeShmImage;
        break;
      case SharedImageBacking::BackingType::kAngleShmImage:
        *out_type = kClaySharedImageBackingTypeAngleShmImage;
        break;
      case SharedImageBacking::BackingType::kEGLImage:
        *out_type = kClaySharedImageBackingTypeEGLImage;
        break;
      case SharedImageBacking::BackingType::kAHardwareBuffer:
        *out_type = kClaySharedImageBackingTypeAHardwareBuffer;
        break;
      default:
        break;
    }
  }
  if (out_format) {
    switch (shared_image->GetPixelFormat()) {
      case SharedImageBacking::PixelFormat::kNative8888:
        *out_format = kClaySharedImageBackingPixelFormatNative8888;
        break;
      case SharedImageBacking::PixelFormat::kRGBA8888:
        *out_format = kClaySharedImageBackingPixelFormatRGBA8;
        break;
      default:
        break;
    }
  }
  if (out_handle) {
    *out_handle = reinterpret_cast<ClaySharedImageNativeHandle>(
        shared_image->GetGFXHandle());
  }
}

CLAY_EXTERN_C void ClaySharedImageGetSize(ClaySharedImageRef shared_image_ref,
                                          ClaySize* out) {
  auto& size =
      reinterpret_cast<SharedImageBacking*>(shared_image_ref)->GetSize();
  out->width = size.x;
  out->height = size.y;
}

CLAY_EXTERN_C void ClaySharedImageGetTransformation(
    ClaySharedImageRef shared_image_ref, ClayTransformation* out) {
  auto& mat = reinterpret_cast<SharedImageBacking*>(shared_image_ref)
                  ->GetTransformation();

  out->scaleX = mat.GetScaleX();
  out->skewX = mat.GetSkewX();
  out->transX = mat.GetTranslateX();
  out->skewY = mat.GetSkewY();
  out->scaleY = mat.GetScaleY();
  out->transY = mat.GetTranslateY();
  out->pers0 = mat.GetPersp0();
  out->pers1 = mat.GetPersp1();
  out->pers2 = mat.GetPersp2();
}

CLAY_EXTERN_C void ClaySharedImageSetTransformation(
    ClaySharedImageRef shared_image_ref,
    const ClayTransformation* transformation) {
  skity::Matrix mat = skity::Matrix(
      transformation->scaleX, transformation->skewX, transformation->transX,
      transformation->skewY, transformation->scaleY, transformation->transY,
      transformation->pers0, transformation->pers1, transformation->pers2);

  reinterpret_cast<SharedImageBacking*>(shared_image_ref)
      ->SetTransformation(mat);
}

CLAY_EXTERN_C ClayFenceSyncRef
ClayCreateExternalFenceSync(ClayVoidCallback wait_callback,
                            ClayVoidCallback delete_callback, void* user_data) {
  return reinterpret_cast<ClayFenceSyncRef>(
      new ExternalFenceSync(wait_callback, delete_callback, user_data));
}

CLAY_EXTERN_C bool ClayFenceSyncClientWait(ClayFenceSyncRef fence_sync) {
  if (fence_sync) {
    return reinterpret_cast<FenceSync*>(fence_sync)->ClientWait();
  }
  return true;
}

// Keep optional entry points discovered by name in statically linked hosts.
#if defined(_WIN32)
#define CLAY_KEEP_OPTIONAL_FENCE
#else
#define CLAY_KEEP_OPTIONAL_FENCE __attribute__((used))
#endif

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClayFenceSyncResult
ClayFenceSyncPoll(ClayFenceSyncRef fence_sync) {
  if (!fence_sync) return kClayFenceSyncSignaled;
  switch (reinterpret_cast<FenceSync*>(fence_sync)->Poll()) {
    case FenceSync::PollResult::kSignaled:
      return kClayFenceSyncSignaled;
    case FenceSync::PollResult::kPending:
      return kClayFenceSyncPending;
    case FenceSync::PollResult::kUnsupported:
      return UnsupportedFenceOperation("ClayFenceSyncPoll");
    case FenceSync::PollResult::kFailed:
      return kClayFenceSyncFailed;
  }
  return kClayFenceSyncFailed;
}

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClayFenceSyncResult
ClayFenceSyncServerWait(ClayFenceSyncRef fence_sync,
                        const ClayFenceSyncWaitContext* context) {
  if (!context || context->struct_size < sizeof(ClayFenceSyncWaitContext)) {
    return kClayFenceSyncFailed;
  }
  switch (context->type) {
    case kClayFenceSyncWaitCurrentGL:
      if (context->command_buffer) return kClayFenceSyncFailed;
      break;
    case kClayFenceSyncWaitMetalCommandBuffer:
      if (!context->command_buffer) return kClayFenceSyncFailed;
      break;
    default:
      return UnsupportedFenceOperation("ClayFenceSyncServerWait");
  }
  if (!fence_sync) return kClayFenceSyncSignaled;
  auto* fence = reinterpret_cast<FenceSync*>(fence_sync);
  if (context->type == kClayFenceSyncWaitCurrentGL) {
    switch (fence->EnqueueWaitResult()) {
      case FenceSync::WaitResult::kSuccess:
        return kClayFenceSyncSuccess;
      case FenceSync::WaitResult::kContextLost:
      case FenceSync::WaitResult::kFailed:
        return kClayFenceSyncFailed;
      case FenceSync::WaitResult::kUnsupported:
        return UnsupportedFenceOperation("ClayFenceSyncServerWait");
    }
    return kClayFenceSyncFailed;
  }
#if OS_MACOSX || OS_IOS
  if (fence->EncodeMetalWait(context->command_buffer))
    return kClayFenceSyncSuccess;
  return fence->GetType() == FenceSync::Type::kMetalEvent
             ? kClayFenceSyncFailed
             : UnsupportedFenceOperation("ClayFenceSyncServerWait");
#else
  return UnsupportedFenceOperation("ClayFenceSyncServerWait");
#endif
}

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClayFenceSyncResult
ClayFenceSyncExport(ClayFenceSyncRef fence_sync, ClayFenceSyncExportType type,
                    ClayFenceSyncExportInfo* output) {
  if (!output || output->struct_size < sizeof(ClayFenceSyncExportInfo)) {
    return kClayFenceSyncFailed;
  }
  output->native_fence_fd = -1;
  output->metal_shared_event_handle = nullptr;
  output->metal_event_value = 0;
  output->release_metal_shared_event_handle = nullptr;
  if (type != kClayFenceSyncExportNativeFD &&
      type != kClayFenceSyncExportMetalSharedEvent) {
    return UnsupportedFenceOperation("ClayFenceSyncExport");
  }
  if (!fence_sync) return kClayFenceSyncSignaled;
  auto* fence = reinterpret_cast<FenceSync*>(fence_sync);
  const auto result =
      type == kClayFenceSyncExportNativeFD
          ? fence->DupNativeFenceFD(&output->native_fence_fd)
          : fence->CopyMetalSharedEvent(
                &output->metal_shared_event_handle, &output->metal_event_value,
                &output->release_metal_shared_event_handle);
  switch (result) {
    case FenceSync::NativeExportResult::kExported:
      return kClayFenceSyncSuccess;
    case FenceSync::NativeExportResult::kSignaled:
      return kClayFenceSyncSignaled;
    case FenceSync::NativeExportResult::kUnsupported:
      return UnsupportedFenceOperation(
          type == kClayFenceSyncExportNativeFD
              ? "ClayFenceSyncExport(NativeFD)"
              : "ClayFenceSyncExport(MetalSharedEvent)");
    case FenceSync::NativeExportResult::kFailed:
      return kClayFenceSyncFailed;
  }
  return kClayFenceSyncFailed;
}

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClayFenceSyncRef
ClayCreateExternalFenceSyncWithStatus(ClayFenceWaitCallback wait_callback,
                                      ClayVoidCallback delete_callback,
                                      void* user_data) {
  if (!wait_callback) return nullptr;
  return reinterpret_cast<ClayFenceSyncRef>(
      new ExternalFenceSync(wait_callback, delete_callback, user_data));
}

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClayFenceSyncResult ClayFenceSyncImport(
    const ClayFenceSyncImportInfo* input, ClayFenceSyncRef* out) {
  if (!out) return kClayFenceSyncFailed;
  *out = nullptr;
  using Info = ClayFenceSyncImportInfo;
  const size_t size = input ? input->struct_size : 0;
  if (size < offsetof(Info, type) + sizeof(input->type)) {
    return kClayFenceSyncFailed;
  }
  std::unique_ptr<FenceSync> fence;
  switch (input->type) {
#if OS_ANDROID
    case kClayFenceSyncImportNativeFD:
      if (size <
          offsetof(Info, native_fence_fd) + sizeof(input->native_fence_fd)) {
        return kClayFenceSyncFailed;
      }
      fence = AndroidNativeFenceSync::Import(input->native_fence_fd);
      break;
#endif
#if OS_MACOSX || OS_IOS
    case kClayFenceSyncImportMetalSharedEvent: {
      if (size < offsetof(Info, metal_event_value) +
                     sizeof(input->metal_event_value) ||
          !input->metal_shared_event) {
        return kClayFenceSyncFailed;
      }
      void* commands =
          size >= sizeof(*input) ? input->metal_command_buffer : nullptr;
      if (__builtin_available(macOS 10.14, iOS 12.0, tvOS 12.0, *)) {
        fence = FenceSync::ImportMetalEvent(commands, input->metal_shared_event,
                                            input->metal_event_value);
      } else {
        return kClayFenceSyncUnsupported;
      }
      break;
    }
#endif
    default:
      return UnsupportedFenceOperation("ClayFenceSyncImport");
  }
  if (!fence) return kClayFenceSyncFailed;
  fence->MarkReverse();
  *out = reinterpret_cast<ClayFenceSyncRef>(fence.release());
  return kClayFenceSyncSuccess;
}

CLAY_EXTERN_C void ClayDestroyFenceSync(ClayFenceSyncRef fence_sync) {
  delete reinterpret_cast<FenceSync*>(fence_sync);
}

CLAY_EXTERN_C void ClaySharedImageSetFenceSync(
    ClaySharedImageRef shared_image_ref, ClayFenceSyncRef fence_sync_ref) {
  reinterpret_cast<SharedImageBacking*>(shared_image_ref)
      ->SetFenceSync(std::unique_ptr<FenceSync>(
          reinterpret_cast<FenceSync*>(fence_sync_ref)));
}

CLAY_EXTERN_C ClayFenceSyncRef
ClaySharedImageGetFenceSync(ClaySharedImageRef shared_image_ref) {
  std::unique_ptr<FenceSync> fence_sync =
      reinterpret_cast<SharedImageBacking*>(shared_image_ref)
          ->GetFenceSyncForClient();
  return reinterpret_cast<ClayFenceSyncRef>(fence_sync.release());
}

CLAY_EXTERN_C ClaySharedImageSinkRef
ClayCreateSharedImageSink(ClaySharedImageSinkBufferMode clay_buffer_mode,
                          ClaySharedImageBackingType type,
                          ClaySharedImageBackingPixelFormat pixel_format) {
  return ClayCreateSharedImageSinkWithColorSpace(
      clay_buffer_mode, type, pixel_format, kClayColorSpaceSRGB);
}

CLAY_EXTERN_C ClaySharedImageSinkRef ClayCreateSharedImageSinkWithColorSpace(
    ClaySharedImageSinkBufferMode clay_buffer_mode,
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format,
    ClayColorSpace color_space) {
  if (color_space != kClayColorSpaceSRGB &&
      color_space != kClayColorSpaceDisplayP3) {
    return nullptr;
  }
  if (color_space == kClayColorSpaceDisplayP3) {
#if OS_MACOSX || OS_IOS
    if (type != kClaySharedImageBackingTypeIOSurface) return nullptr;
#elif defined(_WIN32)
    if (type != kClaySharedImageBackingTypeD3DTexture) return nullptr;
#else
    return nullptr;
#endif
  }
  SharedImageSink::BufferMode buffer_mode;
  switch (clay_buffer_mode) {
    case kClaySharedImageSinkBufferModeSingleBuffer:
      buffer_mode = SharedImageSink::kSingleBuffer;
      break;
    case kClaySharedImageSinkBufferModeDoubleBuffer:
      buffer_mode = SharedImageSink::kDoubleBuffer;
      break;
    case kClaySharedImageSinkBufferModeTripleBuffer:
      buffer_mode = SharedImageSink::kTripleBuffer;
      break;
    default:
      FML_LOG(ERROR) << "unknown ClaySharedImageSinkBufferMode value: "
                     << clay_buffer_mode;
      return nullptr;
  }
#if OS_HARMONY
  if (type == kClaySharedImageBackingTypeNativeImage) {
    fml::RefPtr<SharedImageSink> sink =
        fml::MakeRefCounted<SharedImageSinkUnmanaged>(
            fml::MakeRefCounted<NativeImageImageBacking>(
                ClaySharedImageBackingPixelFormatToPixelFormat(pixel_format),
                skity::Vec2{0, 0}));
    sink->AddRef();
    return reinterpret_cast<ClaySharedImageSinkRef>(sink.get());
  }
#endif
  fml::RefPtr<SharedImageSink> sink =
      fml::MakeRefCounted<SharedImageSinkManaged>(
          buffer_mode,
          [type, pixel_format, color_space](
              skity::Vec2 size, std::optional<GraphicsMemoryHandle> gfx_handle)
              -> fml::RefPtr<SharedImageBacking> {
            ClaySize clay_size;
            clay_size.width = size.x;
            clay_size.height = size.y;
            SharedImageBacking* backing;
            if (gfx_handle.has_value() && gfx_handle.value()) {
              backing = reinterpret_cast<SharedImageBacking*>(
                  ClayCreateSharedImageFromHandleWithColorSpace(
                      type, pixel_format, &clay_size, gfx_handle.value(),
                      color_space));
            } else {
              backing = reinterpret_cast<SharedImageBacking*>(
                  ClayCreateSharedImageWithColorSpace(type, pixel_format,
                                                      &clay_size, color_space));
            }
            if (!backing) {
              return nullptr;
            }
            fml::RefPtr<SharedImageBacking> result(backing);
            backing->Release();
            return result;
          });
  sink->AddRef();

  return reinterpret_cast<ClaySharedImageSinkRef>(sink.get());
}

CLAY_EXTERN_C ClaySharedImageSinkRef
ClayRetainSharedImageSink(ClaySharedImageSinkRef sink_ref) {
  reinterpret_cast<SharedImageSink*>(sink_ref)->AddRef();
  return sink_ref;
}

CLAY_EXTERN_C void ClayReleaseSharedImageSink(ClaySharedImageSinkRef sink_ref) {
  if (sink_ref) {
    reinterpret_cast<SharedImageSink*>(sink_ref)->Release();
  }
}

CLAY_EXTERN_C ClaySharedImageSinkBufferMode
ClaySharedImageSinkGetBufferMode(ClaySharedImageSinkRef sink_ref) {
  uint32_t capacity = reinterpret_cast<SharedImageSink*>(sink_ref)->Capacity();
  switch (capacity) {
    case 1:
      return kClaySharedImageSinkBufferModeSingleBuffer;
    case 2:
      return kClaySharedImageSinkBufferModeDoubleBuffer;
    case 3:
      return kClaySharedImageSinkBufferModeTripleBuffer;
  }
  FML_LOG(ERROR) << "Unknown buffer mode, capacity: " << capacity;
  // We don't known the result, but single buffer is safest
  return kClaySharedImageSinkBufferModeSingleBuffer;
}

CLAY_EXTERN_C void ClaySharedImageSinkSetFrameAvailableCallback(
    ClaySharedImageSinkRef sink_ref, ClayVoidCallback callback,
    void* user_data) {
  if (callback) {
    reinterpret_cast<SharedImageSink*>(sink_ref)->SetFrameAvailableCallback(
        [callback, user_data] { callback(user_data); });
  } else {
    reinterpret_cast<SharedImageSink*>(sink_ref)->SetFrameAvailableCallback(
        nullptr);
  }
}

CLAY_EXTERN_C bool ClaySharedImageSinkUpdateFront(
    ClaySharedImageSinkRef sink_ref, ClayFenceSyncRef produced_fence_sync_ref,
    ClaySharedImageRef* out) {
  SharedImageSink* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  std::unique_ptr<FenceSync> produced_fence_sync(
      reinterpret_cast<FenceSync*>(produced_fence_sync_ref));
  fml::RefPtr<SharedImageBacking> backing =
      sink->UpdateFront(std::move(produced_fence_sync));
  if (!backing) {
    return false;
  }
  if (out) {
    *out = reinterpret_cast<ClaySharedImageRef>(backing.get());
  }
  return true;
}

CLAY_EXTERN_C void ClaySharedImageSinkReleaseFront(
    ClaySharedImageSinkRef sink_ref, ClayFenceSyncRef produced_fence_sync_ref) {
  SharedImageSink* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  std::unique_ptr<FenceSync> produced_fence_sync(
      reinterpret_cast<FenceSync*>(produced_fence_sync_ref));
  sink->ReleaseFront(std::move(produced_fence_sync));
}

CLAY_EXTERN_C bool ClaySharedImageSinkAcquireBack(
    ClaySharedImageSinkRef sink_ref, const ClaySize* size,
    ClaySharedImageRef* out, uint32_t* out_buffer_age) {
  SharedImageSink* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  auto [backing, buffer_age] =
      sink->AcquireBack(skity::Vec2(size->width, size->height));
  if (!backing) {
    return false;
  }
  if (out) {
    *out = reinterpret_cast<ClaySharedImageRef>(backing.get());
  }
  if (out_buffer_age) {
    *out_buffer_age = buffer_age;
  }
  return true;
}

namespace {
ClaySharedImageAcquireResult TryAcquireForAccess(
    ClaySharedImageSinkRef sink_ref, const ClaySize* size,
    const ClayFenceSyncWaitContext* context, ClaySharedImageRef* out,
    uint32_t* out_buffer_age, ClaySharedImageNativeHandle handle, bool legacy) {
  if (!sink_ref || !size || (!legacy && !out)) {
    return kClaySharedImageAcquireFailed;
  }
  auto* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  if (!legacy) {
    if (!sink->IsManaged()) return kClaySharedImageAcquireUnsupported;
    if (!sink->IsAttached()) return kClaySharedImageAcquireDetached;
    if (context) {
      auto valid = ClayFenceSyncServerWait(nullptr, context);
      if (valid == kClayFenceSyncUnsupported)
        return kClaySharedImageAcquireUnsupported;
      if (valid != kClayFenceSyncSignaled) return kClaySharedImageAcquireFailed;
    }
  }

  std::optional<GraphicsMemoryHandle> gfx_handle;
  if (handle) gfx_handle = handle;
  const auto attempts = std::max(1u, sink->Capacity());
  for (uint32_t i = 0; i < attempts; ++i) {
    auto [backing, age, status] = sink->TryAcquireBack(
        skity::Vec2(size->width, size->height), gfx_handle);
    if (!backing) {
      switch (status) {
        case SharedImageSink::AcquireBackStatus::kFencePending:
          return kClaySharedImageAcquirePending;
        case SharedImageSink::AcquireBackStatus::kFullAttach:
          return kClaySharedImageAcquireBusy;
        case SharedImageSink::AcquireBackStatus::kFullDetach:
        case SharedImageSink::AcquireBackStatus::kDetached:
          return kClaySharedImageAcquireDetached;
        default:
          return kClaySharedImageAcquireFailed;
      }
    }
    auto fence = backing->GetFenceSync();
    auto result = kClaySharedImageAcquireReady;
    if (fence && legacy && !fence->IsReverse()) {
      if (!fence->ClientWait()) {
        backing->SetFenceSync(std::move(fence));
        return kClaySharedImageAcquireFailed;
      }
    } else if (fence) {
      const auto state = fence->CheckAccess(0);
      const bool failed = state == FenceSync::PollResult::kFailed;
      if (state != FenceSync::PollResult::kSignaled) {
        result = failed ? kClaySharedImageAcquireFailed
                        : kClaySharedImageAcquirePending;
        if (context && !failed &&
            fence->GetType() != FenceSync::Type::kClientWaitOnly) {
          const auto wait = ClayFenceSyncServerWait(
              reinterpret_cast<ClayFenceSyncRef>(fence.get()), context);
          if (wait == kClayFenceSyncSuccess) {
            result = kClaySharedImageAcquireOrdered;
          } else if (wait == kClayFenceSyncUnsupported) {
            result = kClaySharedImageAcquireUnsupported;
          } else {
            // Context/encoding errors do not prove the dependency is lost.
            result = kClaySharedImageAcquireFailed;
          }
        } else if (state == FenceSync::PollResult::kUnsupported) {
          result = kClaySharedImageAcquireUnsupported;
        }
        if (result != kClaySharedImageAcquireOrdered) {
          backing->SetFenceSync(std::move(fence));
          const bool retry = !handle &&
                             result == kClaySharedImageAcquirePending &&
                             i + 1 < attempts;
          if (sink->DeferBack(backing.get(), failed, retry ? i + 1 : 0) &&
              retry) {
            continue;
          }
          return result;
        }
      }
    }
    if (!legacy && !sink->IsAttached()) {
      backing->SetFenceSync(std::move(fence));
      sink->DeferBack(backing.get(), false);
      return kClaySharedImageAcquireDetached;
    }
    if (out) *out = reinterpret_cast<ClaySharedImageRef>(backing.get());
    if (out_buffer_age) *out_buffer_age = age;
    return result;
  }
  return kClaySharedImageAcquirePending;
}
}  // namespace

CLAY_EXTERN_C CLAY_KEEP_OPTIONAL_FENCE ClaySharedImageAcquireResult
ClaySharedImageSinkTryAcquireBackWithWait(
    ClaySharedImageSinkRef sink_ref, const ClaySize* size,
    const ClayFenceSyncWaitContext* context, ClaySharedImageRef* out,
    uint32_t* out_buffer_age, ClaySharedImageNativeHandle handle) {
  return TryAcquireForAccess(sink_ref, size, context, out, out_buffer_age,
                             handle, false);
}

#undef CLAY_KEEP_OPTIONAL_FENCE

CLAY_EXTERN_C bool ClaySharedImageSinkTryAcquireBack(
    ClaySharedImageSinkRef sink_ref, const ClaySize* size,
    ClaySharedImageRef* out, uint32_t* out_buffer_age,
    ClaySharedImageNativeHandle handle) {
  return TryAcquireForAccess(sink_ref, size, nullptr, out, out_buffer_age,
                             handle, true) == kClaySharedImageAcquireReady;
}

CLAY_EXTERN_C bool ClaySharedImageSinkSwapBack(
    ClaySharedImageSinkRef sink_ref, ClayFenceSyncRef fence_sync_ref) {
  SharedImageSink* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  std::unique_ptr<FenceSync> fence_sync(
      reinterpret_cast<FenceSync*>(fence_sync_ref));
  return sink->SwapBack(std::move(fence_sync));
}

CLAY_EXTERN_C ClaySharedImageSinkAccessorRef ClayCreateSharedImageSinkAccessor(
    ClaySharedImageSinkRef sink_ref,
    const ClaySharedImageRepresentationConfig* config) {
  SharedImageSink* sink = reinterpret_cast<SharedImageSink*>(sink_ref);
  return reinterpret_cast<ClaySharedImageSinkAccessorRef>(
      new SharedImageSinkAccessor(fml::Ref(sink), *config));
}

CLAY_EXTERN_C void ClayDestroySharedImageSinkAccessor(
    ClaySharedImageSinkAccessorRef sink_accessor) {
  delete reinterpret_cast<SharedImageSinkAccessor*>(sink_accessor);
}

CLAY_EXTERN_C bool ClaySharedImageSinkRead(
    ClaySharedImageSinkAccessorRef sink_accessor_ref,
    ClaySharedImageRef* out_image, ClaySharedImageReadResult* out) {
  SharedImageSinkAccessor* sink_accessor =
      reinterpret_cast<SharedImageSinkAccessor*>(sink_accessor_ref);
  fml::RefPtr<SharedImageRepresentation> repr = sink_accessor->UpdateFront();
  if (!repr) {
    return false;
  }
  if (out_image) {
    *out_image = reinterpret_cast<ClaySharedImageRef>(repr->GetBacking());
  }
  if (out) {
    if (!repr->BeginRead(out)) {
      return false;
    }
  }
  return true;
}

CLAY_EXTERN_C void ClaySharedImageSinkEndRead(
    ClaySharedImageSinkAccessorRef sink_accessor_ref) {
  SharedImageSinkAccessor* sink_accessor =
      reinterpret_cast<SharedImageSinkAccessor*>(sink_accessor_ref);
  sink_accessor->ReleaseFront();
}

CLAY_EXTERN_C bool ClaySharedImageSinkBeginWrite(
    ClaySharedImageSinkAccessorRef sink_accessor_ref, const ClaySize* size,
    ClaySharedImageRef* out_image, ClaySharedImageWriteResult* out,
    uint32_t* out_buffer_age) {
  SharedImageSinkAccessor* sink_accessor =
      reinterpret_cast<SharedImageSinkAccessor*>(sink_accessor_ref);
  auto [repr, buffer_age] =
      sink_accessor->AcquireBack(skity::Vec2(size->width, size->height));
  if (!repr) {
    return false;
  }
  if (out_image) {
    *out_image = reinterpret_cast<ClaySharedImageRef>(repr->GetBacking());
  }
  if (out) {
    if (!repr->BeginWrite(out)) {
      return false;
    }
  }
  if (out_buffer_age) {
    *out_buffer_age = buffer_age;
  }
  return true;
}

CLAY_EXTERN_C bool ClaySharedImageSinkEndWrite(
    ClaySharedImageSinkAccessorRef sink_accessor_ref) {
  SharedImageSinkAccessor* sink_accessor =
      reinterpret_cast<SharedImageSinkAccessor*>(sink_accessor_ref);
  return sink_accessor->SwapBack();
}

CLAY_EXTERN_C void ClayDecodeImage(const ClayDataHolder* data_holder,
                                   ClayBitmapDecodeCallback decode_callback,
                                   void* user_data) {
  if (!decode_callback) return;
  if (!data_holder || !data_holder->ptr || !data_holder->size) {
    if (data_holder && data_holder->destruction_callback)
      data_holder->destruction_callback(data_holder->ptr,
                                        data_holder->user_data);
    decode_callback("Invalid image data.", nullptr, user_data);
    return;
  }
  GrDataPtr data = GrData::MakeWithProc(data_holder->ptr, data_holder->size,
                                        data_holder->destruction_callback,
                                        data_holder->user_data);

  auto callback =
      std::make_shared<ClayBitmapCallbackWrapper>(decode_callback, user_data);
  Isolate::Instance().GetConcurrentWorkerTaskRunner()->PostTask(
      [data = std::move(data), callback = std::move(callback)] {
        ClayBitmap result{};
        auto error = DecodeBitmap(data, &result);
        callback->Complete(error, &result);
      });
}

CLAY_EXTERN_C bool ClayDecodeDataUrlImage(const char* data_url, size_t length,
                                          ClayBitmap* out) {
  if (!out || !data_url || !length) return false;
  clay::DataImageLoader data_image_loader(nullptr);
  clay::RawResource raw_resource =
      data_image_loader.LoadSync(std::string(data_url, length));
  if (!raw_resource.data) {
    return false;
  }

  auto data = GrData::MakeWithProc(raw_resource.data.get(), raw_resource.length,
                                   nullptr, nullptr);
  ClayBitmap result{};
  if (DecodeBitmap(std::move(data), &result)) return false;
  *out = result;
  return true;
}

CLAY_EXTERN_C bool ClayEncodeBitmap(const ClayBitmap* bitmap,
                                    ClayImageFormat encoding,
                                    float compress_ratio, ClayDataHolder* out) {
#if defined(ENABLE_SKITY) && !defined(ENABLE_SKITY_CODEC) && \
    !defined(CLAY_USE_PLATFORM_BITMAP_CODEC)
  return false;
#else
  if (!bitmap || !out || !bitmap->pixels.ptr || bitmap->width == 0 ||
      bitmap->height == 0 ||
      bitmap->pixels.size / bitmap->height / 4 < bitmap->width) {
    return false;
  }
#ifndef ENABLE_SKITY
  SkEncodedImageFormat format;

  switch (encoding) {
    case kClayImageFormatJPEG:
      format = SkEncodedImageFormat::kJPEG;
      break;
    case kClayImageFormatPNG:
      format = SkEncodedImageFormat::kPNG;
      break;
    default:
      return false;
  }

  SkImageInfo image_info =
      SkImageInfo::Make(bitmap->width, bitmap->height, kRGBA_8888_SkColorType,
                        kPremul_SkAlphaType);
  SkPixmap pixmap(image_info, bitmap->pixels.ptr, bitmap->width * 4);
  sk_sp<SkImage> image = SkImages::RasterFromPixmap(pixmap, nullptr, nullptr);
  sk_sp<SkData> data = image->encodeToData(format, compress_ratio * 100);
  if (!data) {
    return false;
  }
  out->size = data->size();
  out->ptr = data->data();
  out->destruction_callback = [](const void*, void* user_data) {
    static_cast<SkData*>(user_data)->unref();
  };
  out->user_data = data.release();
#else
#ifdef CLAY_USE_PLATFORM_BITMAP_CODEC
  if (encoding != kClayImageFormatJPEG && encoding != kClayImageFormatPNG) {
    return false;
  }
  // Keep platform encoder quality within its accepted range, including NaN.
  auto data = ImageSource::EncodeBitmap(
      *bitmap, encoding, std::min(1.f, std::max(0.f, compress_ratio)));
#else
  std::shared_ptr<skity::Codec> codec;
  switch (encoding) {
    case kClayImageFormatJPEG:
      codec = skity::Codec::MakeJPEGCodec();
      break;
    case kClayImageFormatPNG:
      codec = skity::Codec::MakePngCodec();
      break;
    default:
      return false;
  }
  if (!codec) {
    return false;
  }

  // Encoding is synchronous, so the input pixels can be borrowed.
  auto pixels = skity::Data::MakeWithProc(
      bitmap->pixels.ptr, bitmap->pixels.size, nullptr, nullptr);
  skity::Pixmap pixmap(std::move(pixels), bitmap->width, bitmap->height,
                       skity::AlphaType::kPremul_AlphaType,
                       skity::ColorType::kRGBA);
  // Skity does not expose encoding quality options; JPEG uses quality 100.
  auto data = codec->Encode(&pixmap);
#endif
  if (!data) {
    return false;
  }
  auto* shared_ptr_holder = new GrDataPtr(std::move(data));
  out->size = (*shared_ptr_holder)->Size();
  out->ptr = (*shared_ptr_holder)->RawData();
  out->destruction_callback = [](const void*, void* user_data) {
    delete static_cast<GrDataPtr*>(user_data);
  };
  out->user_data = shared_ptr_holder;
#endif  // ENABLE_SKITY
  return true;
#endif
}

}  // namespace clay

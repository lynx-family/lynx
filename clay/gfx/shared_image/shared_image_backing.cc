// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/shared_image/shared_image_backing.h"

#include <utility>

#include "build/build_config.h"
#include "clay/fml/logging.h"
#include "clay/gfx/shared_image/fence_sync.h"

#if !defined(NDEBUG) && (!defined(ENABLE_SKITY) || defined(ENABLE_SKITY_CODEC))
#include "clay/fml/file.h"
#include "clay/fml/mapping.h"
#endif  // NDEBUG

#if OS_MACOSX || OS_IOS
#include "clay/gfx/shared_image/cv_pixelbuffer_image_backing.h"
#include "clay/gfx/shared_image/iosurface_image_backing.h"
#elif OS_WIN
#include "clay/gfx/shared_image/d3d9_texture_image_backing.h"
#include "clay/gfx/shared_image/d3d_texture_image_backing.h"
#elif OS_ANDROID
#include "clay/gfx/shared_image/android/android_hardwarebuffer_utils.h"
#include "clay/gfx/shared_image/android_hardwarebuffer_image_backing.h"
#include "clay/gfx/shared_image/egl_image_backing.h"
#elif OS_HARMONY
#include "clay/gfx/shared_image/native_image_image_backing.h"
#elif OS_LINUX
#if !defined(ENABLE_SOFTWARE_RENDERING)
#include "clay/gfx/shared_image/epoxy_shm_image_backing.h"
#endif
// ANGLE SHM is shared by both Skia and Skity software configurations.
#if defined(ENABLE_SOFTWARE_RENDERING)
#include "clay/gfx/shared_image/angle_software_shm_image_backing.h"
#endif
#endif

namespace clay {
#if !defined(NDEBUG) && (!defined(ENABLE_SKITY) || defined(ENABLE_SKITY_CODEC))
namespace {

bool WriteDataToFile(const std::string& file_name, const void* data,
                     size_t size) {
  const size_t separator = file_name.find_last_of("/\\");
  const std::string directory =
      separator == std::string::npos ? "." : file_name.substr(0, separator);
  const std::string basename = separator == std::string::npos
                                   ? file_name
                                   : file_name.substr(separator + 1);
  if (basename.empty()) {
    return false;
  }

  fml::UniqueFD directory_fd = fml::OpenDirectory(
      directory.c_str(), false, fml::FilePermission::kReadWrite);
  if (!directory_fd.is_valid()) {
    return false;
  }

  fml::NonOwnedMapping mapping(static_cast<const uint8_t*>(data), size);
  return fml::WriteAtomically(directory_fd, basename.c_str(), mapping);
}

}  // namespace
#endif  // NDEBUG

SharedImageBacking::SharedImageBacking(PixelFormat pixel_format,
                                       skity::Vec2 size,
                                       ClayColorSpace color_space)
    : color_space_(color_space), pixel_format_(pixel_format), size_(size) {
  FML_DLOG(INFO) << "Create SharedImageBacking with size: " << size.x << "x"
                 << size.y;
}

SharedImageBacking::~SharedImageBacking() {
  FML_DLOG(INFO) << "Destory SharedImageBacking with size: " << size_.x << "x"
                 << size_.y;
}

void SharedImageBacking::SetFenceSync(std::unique_ptr<FenceSync> fence_sync) {
  fence_sync_ = std::move(fence_sync);
}

bool SharedImageBacking::CanDiscardAfterFailure() const {
  return fence_sync_ && fence_sync_->IsReverse() &&
         fence_sync_->CanDiscardAfterFailure();
}

bool SharedImageBacking::HasReverseFence() const {
  return fence_sync_ && fence_sync_->IsReverse();
}

std::unique_ptr<FenceSync> SharedImageBacking::GetFenceSync() {
  return std::move(fence_sync_);
}

std::unique_ptr<FenceSync> SharedImageBacking::GetFenceSyncForClient() {
  return GetFenceSync();
}

fml::RefPtr<SharedImageBacking> SharedImageBacking::Create(
    BackingType type, PixelFormat pixel_format, skity::Vec2 size,
    std::optional<GraphicsMemoryHandle> gfx_handle,
    ClayColorSpace color_space) {
  if (color_space != kClayColorSpaceSRGB &&
      color_space != kClayColorSpaceDisplayP3) {
    return nullptr;
  }
  if (color_space == kClayColorSpaceDisplayP3 &&
      type != BackingType::kIOSurface && type != BackingType::kD3DTexture) {
    return nullptr;
  }
#if OS_MACOSX || OS_IOS
  if (type == BackingType::kIOSurface) {
    if (__builtin_available(macos 10.6, ios 11.0, tvos 11.0, *)) {
      return fml::MakeRefCounted<IOSurfaceImageBacking>(
          pixel_format, size, gfx_handle, color_space);
    }
  } else if (type == BackingType::kCVPixelBuffer) {
    return fml::MakeRefCounted<CVPixelBufferImageBacking>(pixel_format, size,
                                                          gfx_handle);
  }
#elif OS_WIN
  if (type == BackingType::kD3DTexture) {
    // D3D11 can query both dimensions from an imported texture.
    const bool infer_size =
        gfx_handle.value_or(nullptr) && size.x == 0 && size.y == 0;
    if (!infer_size && (size.x == 0 || size.y == 0)) return nullptr;
    if (D3DTextureImageBacking::IsSupported()) {
      auto backing = fml::MakeRefCounted<D3DTextureImageBacking>(
          pixel_format, size, gfx_handle, color_space);
      // A failed native allocation must not reserve an acquired sink slot.
      if (!backing->IsValid()) return nullptr;
      return backing;
    } else {
      if (color_space != kClayColorSpaceSRGB) {
        return nullptr;
      }
      FML_LOG(INFO) << "Fallback to D3D9TextureImageBacking because D3D11 is "
                       "not supported.";
      return fml::MakeRefCounted<D3D9TextureImageBacking>(pixel_format, size,
                                                          gfx_handle);
    }
  }
#elif OS_ANDROID
  if (type == BackingType::kAHardwareBuffer) {
    if (AHardwareBufferUtils::GetInstance().IsSupportAvailable()) {
      return fml::MakeRefCounted<AHardwareBufferImageBacking>(
          pixel_format, size, std::nullopt);
    }
    FML_LOG(INFO) << "Fallback to EGLImageBacking because AHardwareBuffer is "
                     "not supported.";
    return fml::MakeRefCounted<EGLImageBacking>(pixel_format, size,
                                                std::nullopt);
  } else if (type == BackingType::kEGLImage) {
    return fml::MakeRefCounted<EGLImageBacking>(pixel_format, size,
                                                std::nullopt);
  }
#elif OS_HARMONY
  if (type == BackingType::kNativeImage) {
    return fml::MakeRefCounted<NativeImageImageBacking>(pixel_format, size,
                                                        gfx_handle);
  }
#elif OS_LINUX
#if !defined(ENABLE_SOFTWARE_RENDERING)
  if (type == BackingType::kShmImage) {
    return fml::MakeRefCounted<EpoxyShmImageBacking>(pixel_format, size,
                                                     std::nullopt);
  }
#endif
#if defined(ENABLE_SOFTWARE_RENDERING)
  if (type == BackingType::kAngleShmImage) {
    return fml::MakeRefCounted<AngleSoftwareShmImageBacking>(pixel_format,
                                                             size);
  }
#endif
#endif

  FML_LOG(ERROR) << "Unable to Create SharedImageBacking with type: "
                 << static_cast<uint32_t>(type);

  return nullptr;
}

bool SharedImageBacking::ReadbackToMemory(SharedImageReadbackPixmap* pixmaps,
                                          uint32_t planes) {
  FML_UNIMPLEMENTED()
  return false;
}

#if !defined(NDEBUG) && (!defined(ENABLE_SKITY) || defined(ENABLE_SKITY_CODEC))
void SharedImageBacking::DumpToPng(const std::string& file_name) {
#ifndef ENABLE_SKITY
  SkBitmap bitmap;
  auto image_info =
      SkImageInfo::Make(SkISize::Make(size_.x, size_.y), kBGRA_8888_SkColorType,
                        kPremul_SkAlphaType);
  bool success = bitmap.tryAllocPixels(image_info, 0);
  FML_DCHECK(success);
  SkPixmap pixmap;
  success = bitmap.peekPixels(&pixmap);
  FML_DCHECK(success);
  success = ReadbackToMemory(&pixmap, 1);
  FML_DCHECK(success);
  SkDynamicMemoryWStream buf;
  success = SkPngEncoder::Encode(&buf, bitmap.pixmap(), {});
  FML_DCHECK(success);
  sk_sp<SkData> data = buf.detachAsData();
  success = WriteDataToFile(file_name, data->data(), data->size());
  FML_DCHECK(success);
#else
  skity::Pixmap pixmap(size_.x, size_.y);
  bool success = ReadbackToMemory(&pixmap, 1);
  FML_DCHECK(success);
  auto codec = skity::Codec::MakePngCodec();
  FML_DCHECK(codec);
  auto data = codec->Encode(&pixmap);
  FML_DCHECK(data);
  success = WriteDataToFile(file_name, data->RawData(), data->Size());
  FML_DCHECK(success);
#endif  // ENABLE_SKITY
}
#endif  // NDEBUG

SharedImageBackingUnmanaged::SharedImageBackingUnmanaged(
    PixelFormat pixel_format, skity::Vec2 size)
    : SharedImageBacking(pixel_format, size) {}

bool SharedImageBackingUnmanaged::AcceptFence(
    std::unique_ptr<FenceSync> fence) {
  return false;
}

}  // namespace clay

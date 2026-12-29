// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/resource/lynx_resource_handle_android.h"

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>

#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "platform/android/lynx_android/src/main/jni/gen/LynxResourceHandle_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxResourceHandle_register_jni.h"

namespace lynx {
namespace jni {

bool RegisterJNIForLynxResourceHandle(JNIEnv* env) {
  return RegisterNativesImpl(env);
}

}  // namespace jni
}  // namespace lynx

namespace {

using ResourceHandlePtr = std::shared_ptr<lynx::pub::LynxResourceHandle>;

void ThrowIllegalArgumentException(JNIEnv* env, const char* message) {
  jclass exception_class = env->FindClass("java/lang/IllegalArgumentException");
  if (exception_class != nullptr) {
    env->ThrowNew(exception_class, message);
    env->DeleteLocalRef(exception_class);
  }
}

bool ReadByteArray(JNIEnv* env, jbyteArray array, std::string& out) {
  if (array == nullptr) {
    return true;
  }
  const jsize size = env->GetArrayLength(array);
  if (env->ExceptionCheck()) {
    return false;
  }
  out.resize(size);
  if (size > 0) {
    env->GetByteArrayRegion(array, 0, size,
                            reinterpret_cast<jbyte*>(out.data()));
    if (env->ExceptionCheck()) {
      return false;
    }
  }
  return true;
}

}  // namespace

namespace lynx {
namespace shell {

std::shared_ptr<pub::LynxResourceHandle> GetResourceHandleFromJavaObject(
    JNIEnv* env, jobject java_handle) {
  if (java_handle == nullptr) {
    return nullptr;
  }
  auto* handle = reinterpret_cast<ResourceHandlePtr*>(
      Java_LynxResourceHandle_getNativePtr(env, java_handle));
  return handle == nullptr ? nullptr : std::atomic_load(handle);
}

}  // namespace shell
}  // namespace lynx

jlong CreateFromFilePath(JNIEnv* env, jclass jcaller, jbyteArray file_path) {
  std::string path;
  if (!ReadByteArray(env, file_path, path)) return 0;
  auto result = lynx::pub::LynxResourceHandle::CreateFile(path);
  if (!result.has_value()) {
    ThrowIllegalArgumentException(env, result.error().c_str());
    return 0;
  }
  return reinterpret_cast<jlong>(
      new ResourceHandlePtr(std::move(result.value())));
}

jlong CreateFromAssets(JNIEnv* env, jclass jcaller, jobject asset_manager,
                       jbyteArray asset_path) {
  if (asset_manager == nullptr) {
    ThrowIllegalArgumentException(env, "AssetManager must not be null");
    return 0;
  }
  std::string path;
  if (!ReadByteArray(env, asset_path, path)) return 0;
  if (path.empty()) {
    ThrowIllegalArgumentException(env, "Asset path must not be empty");
    return 0;
  }
  auto* manager = AAssetManager_fromJava(env, asset_manager);
  if (manager == nullptr) {
    ThrowIllegalArgumentException(env, "AssetManager is not available");
    return 0;
  }
  const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset(
      AAssetManager_open(manager, path.c_str(), AASSET_MODE_STREAMING),
      &AAsset_close);
  if (!asset) {
    ThrowIllegalArgumentException(env, "Failed to open asset");
    return 0;
  }
  const off_t length = AAsset_getLength(asset.get());
  if (length < 0 ||
      static_cast<uint64_t>(length) >
          static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
    ThrowIllegalArgumentException(env, "Asset has an invalid size");
    return 0;
  }
  std::vector<uint8_t> bytes(static_cast<size_t>(length));
  size_t offset = 0;
  while (offset < bytes.size()) {
    const int32_t count =
        AAsset_read(asset.get(), bytes.data() + offset,
                    static_cast<size_t>(bytes.size() - offset));
    if (count <= 0) {
      ThrowIllegalArgumentException(env, "Failed to read asset");
      return 0;
    }
    offset += static_cast<size_t>(count);
  }
  auto result =
      lynx::pub::LynxResourceHandle::CreateFromBytes(std::move(bytes));
  if (!result.has_value()) {
    ThrowIllegalArgumentException(env, result.error().c_str());
    return 0;
  }
  return reinterpret_cast<jlong>(
      new ResourceHandlePtr(std::move(result.value())));
}

jlong GetSize(JNIEnv* env, jobject jcaller) {
  auto handle = lynx::shell::GetResourceHandleFromJavaObject(env, jcaller);
  return handle == nullptr ? -1 : static_cast<jlong>(handle->Size());
}

jlong Retain(JNIEnv* env, jobject jcaller) {
  auto handle = lynx::shell::GetResourceHandleFromJavaObject(env, jcaller);
  if (env->ExceptionCheck()) return 0;
  return reinterpret_cast<jlong>(new ResourceHandlePtr(std::move(handle)));
}

jboolean IsValid(JNIEnv* env, jobject jcaller) {
  return lynx::shell::GetResourceHandleFromJavaObject(env, jcaller) != nullptr;
}

void Invalidate(JNIEnv* env, jobject jcaller) {
  auto* handle = reinterpret_cast<ResourceHandlePtr*>(
      Java_LynxResourceHandle_getNativePtr(env, jcaller));
  if (handle != nullptr) {
    std::atomic_store(handle, ResourceHandlePtr{});
  }
}

void Release(JNIEnv* env, jclass jcaller, jlong native_ptr) {
  delete reinterpret_cast<ResourceHandlePtr*>(native_ptr);
}

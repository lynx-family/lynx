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

#include "base/include/platform/android/jni_convert_helper.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "base/include/timer/time_utils.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxResourceHandle_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxResourceHandle_register_jni.h"
#include "service_api/services/security/security_service.h"
#include "service_api/services/security/security_service_android.h"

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

std::shared_ptr<const std::vector<uint8_t>> ResolveResourceHandleSnapshot(
    JNIEnv* env, jobject java_handle, std::string* error) {
  auto set_error = [&](std::string message) {
    if (error != nullptr) {
      *error = std::move(message);
    }
  };
  auto handle = GetResourceHandleFromJavaObject(env, java_handle);
  if (env->ExceptionCheck()) {
    return nullptr;
  }
  if (handle == nullptr) {
    set_error("Cannot read from an invalidated resource handle");
    return nullptr;
  }
  auto result = handle->GetData();
  if (!result.has_value() || result.value() == nullptr) {
    set_error(result.has_value() ? "Resource snapshot is null"
                                 : result.error());
    return nullptr;
  }
  if (result.value()->empty()) {
    set_error("Cannot read from an empty resource");
    return nullptr;
  }
  return std::move(result.value());
}

bool VerifyResourceHandleTemplate(
    JNIEnv* env, const std::shared_ptr<const std::vector<uint8_t>>& snapshot,
    jstring j_url, const std::string& utf8_url, jobject target, jobject service,
    jboolean native_verification, uint64_t* verify_start, uint64_t* verify_end,
    std::string* error_message) {
  auto set_error = [&](std::string message) {
    if (error_message != nullptr) {
      *error_message = std::move(message);
    }
  };
  bool use_native_verification =
      native_verification ||
      (service == nullptr &&
       lynx::service::get_service<
           lynx::service::security_service::LynxSecurityService>() != nullptr);
  if (use_native_verification) {
    if (verify_start != nullptr) {
      *verify_start = lynx::base::CurrentSystemTimeMicroseconds();
    }
    auto* security_service = lynx::service::get_service<
        lynx::service::security_service::LynxSecurityService>();
    if (!security_service) {
      set_error("Native security service is unavailable");
      return false;
    }
    lynx::service::security_service::AndroidVerificationContext context{
        env, service, target};
    auto verify_result = security_service->VerifyTASM(
        snapshot->data(), snapshot->size(), utf8_url,
        lynx::service::security_service::LynxTasmType::kTemplate, &context);
    if (env->ExceptionCheck()) {
      return false;
    }
    if (verify_end != nullptr) {
      *verify_end = lynx::base::CurrentSystemTimeMicroseconds();
    }
    if (!verify_result.verified) {
      set_error(verify_result.error_message.empty()
                    ? "Template verification failed"
                    : std::move(verify_result.error_message));
      return false;
    }
  } else if (service != nullptr) {
    if (verify_start != nullptr) {
      *verify_start = lynx::base::CurrentSystemTimeMicroseconds();
    }
    // Only legacy/custom services export bytes to Java. Java takes its own
    // copy so retained buffers never borrow the snapshot's allocation.
    lynx::base::android::ScopedLocalJavaRef<jobject> buffer(
        env, env->NewDirectByteBuffer(const_cast<uint8_t*>(snapshot->data()),
                                      snapshot->size()));
    if (env->ExceptionCheck() || buffer.Get() == nullptr) {
      if (!env->ExceptionCheck()) {
        set_error("Failed to allocate verification buffer");
      }
      return false;
    }
    auto verification_error = Java_LynxResourceHandle_verifyResourceHandle(
        env, service, target, buffer.Get(), j_url);
    if (env->ExceptionCheck()) {
      return false;
    }
    if (verify_end != nullptr) {
      *verify_end = lynx::base::CurrentSystemTimeMicroseconds();
    }
    if (verification_error.Get() != nullptr) {
      std::string message;
      if (!ReadByteArray(env, verification_error.Get(), message)) {
        return false;
      }
      set_error(std::move(message));
      return false;
    }
  }
  return true;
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

jbyteArray ReadAllBytes(JNIEnv* env, jobject jcaller) {
  auto handle = lynx::shell::GetResourceHandleFromJavaObject(env, jcaller);
  if (env->ExceptionCheck() || handle == nullptr) {
    return nullptr;
  }
  auto result = handle->GetData();
  if (!result.has_value() || result.value() == nullptr) {
    return nullptr;
  }
  const auto& bytes = *result.value();
  if (bytes.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
    return nullptr;
  }
  auto array = lynx::base::android::JNIConvertHelper::ConvertToJNIByteArray(
      env, bytes.empty() ? nullptr : bytes.data(),
      static_cast<int32_t>(bytes.size()));
  if (env->ExceptionCheck() || array.IsNull()) {
    return nullptr;
  }
  return static_cast<jbyteArray>(env->NewLocalRef(array.Get()));  // NOLINT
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

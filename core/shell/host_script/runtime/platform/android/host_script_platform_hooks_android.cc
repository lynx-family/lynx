// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/platform/android/jni_convert_helper.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "core/base/android/android_jni.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/HostScriptPlatformHooks_jni.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/HostScriptPlatformHooks_register_jni.h"

namespace {
using lynx::base::android::JNIConvertHelper;
using lynx::base::android::ScopedLocalJavaRef;
using lynx::shell::HostScriptPlatformProxy;
using lynx::shell::HostScriptPlatformRegistry;
using lynx::shell::PlatformCommandPayload;
using lynx::shell::PlatformCommandResult;

std::mutex& CallbackMutex() {
  static auto* mutex = new std::mutex();
  return *mutex;
}

std::unordered_map<int64_t, HostScriptPlatformProxy::CommandCallback>&
PendingCallbacks() {
  static auto* callbacks =
      new std::unordered_map<int64_t,
                             HostScriptPlatformProxy::CommandCallback>();
  return *callbacks;
}

int64_t RegisterCallback(HostScriptPlatformProxy::CommandCallback callback) {
  static std::atomic<int64_t> next_id{1};
  int64_t id = next_id.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(CallbackMutex());
  PendingCallbacks().emplace(id, std::move(callback));
  return id;
}

HostScriptPlatformProxy::CommandCallback TakeCallback(int64_t id) {
  std::lock_guard<std::mutex> lock(CallbackMutex());
  auto found = PendingCallbacks().find(id);
  if (found == PendingCallbacks().end()) return {};
  auto callback = std::move(found->second);
  PendingCallbacks().erase(found);
  return callback;
}

ScopedLocalJavaRef<jbyteArray> ToJavaBytes(JNIEnv* env,
                                           const std::string& bytes) {
  return JNIConvertHelper::ConvertToJNIByteArray(env, bytes);
}

std::vector<uint8_t> FromJavaBytes(JNIEnv* env, jbyteArray array) {
  if (!array) return {};
  const jsize len = env->GetArrayLength(array);
  if (len <= 0) return {};
  std::vector<uint8_t> out(static_cast<size_t>(len));
  env->GetByteArrayRegion(array, 0, len, reinterpret_cast<jbyte*>(out.data()));
  return out;
}

class AndroidPlatformProxy final : public HostScriptPlatformProxy {
 public:
  std::optional<std::string> Query(const std::string& key,
                                   const std::string& params_json) override {
    JNIEnv* env = lynx::base::android::AttachCurrentThread();
    if (!env) return std::nullopt;
    auto key_bytes = ToJavaBytes(env, key);
    auto params_bytes = ToJavaBytes(env, params_json);
    auto result = Java_HostScriptPlatformHooks_query(env, key_bytes.Get(),
                                                     params_bytes.Get());
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      return std::nullopt;
    }
    if (!result.Get()) return std::nullopt;
    return JNIConvertHelper::ConvertToString(env, result.Get());
  }

  bool Dispatch(const std::string& op, PlatformCommandPayload payload,
                CommandCallback callback) override {
    JNIEnv* env = lynx::base::android::AttachCurrentThread();
    if (!env) return false;
    int64_t cb_id = callback ? RegisterCallback(std::move(callback)) : 0;
    auto op_bytes = ToJavaBytes(env, op);
    auto params_bytes = ToJavaBytes(env, payload.params_json);
    ScopedLocalJavaRef<jbyteArray> binary_bytes;
    if (payload.has_binary) {
      binary_bytes = JNIConvertHelper::ConvertToJNIByteArray(
          env, reinterpret_cast<const char*>(payload.binary.data()),
          payload.binary.size());
    }
    jboolean accepted = Java_HostScriptPlatformHooks_dispatch(
        env, op_bytes.Get(), params_bytes.Get(), binary_bytes.Get(), cb_id);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      accepted = JNI_FALSE;
    }
    if (!accepted) {
      if (cb_id != 0) TakeCallback(cb_id);
      return false;
    }
    return true;
  }
};

}  // namespace

namespace lynx::jni {
bool RegisterJNIForHostScriptPlatformHooks(JNIEnv* env) {
  if (!RegisterNativesImpl(env)) return false;
  HostScriptPlatformRegistry::GetInstance().SetProxy(
      std::make_shared<AndroidPlatformProxy>());
  Java_HostScriptPlatformHooks_setAvailable(env);
  return true;
}
}  // namespace lynx::jni

static void CompleteCommand(JNIEnv* env, jclass, jlong callback_id,
                            jbyteArray error_bytes,
                            jbyteArray result_json_bytes, jbyteArray binary) {
  auto callback = TakeCallback(static_cast<int64_t>(callback_id));
  if (!callback) return;
  if (error_bytes) {
    callback(JNIConvertHelper::ConvertToString(env, error_bytes), std::nullopt);
    return;
  }
  PlatformCommandResult result;
  if (result_json_bytes) {
    result.result_json =
        JNIConvertHelper::ConvertToString(env, result_json_bytes);
  }
  if (binary) {
    result.has_binary = true;
    result.binary = FromJavaBytes(env, binary);
  }
  callback(std::nullopt, std::move(result));
}

static void EmitEvent(JNIEnv* env, jclass, jbyteArray type_bytes,
                      jbyteArray payload_json_bytes) {
  if (!type_bytes) return;
  auto type = JNIConvertHelper::ConvertToString(env, type_bytes);
  auto payload_json = payload_json_bytes ? JNIConvertHelper::ConvertToString(
                                               env, payload_json_bytes)
                                         : "{}";
  HostScriptPlatformRegistry::GetInstance().EmitEvent(std::move(type),
                                                      std::move(payload_json));
}

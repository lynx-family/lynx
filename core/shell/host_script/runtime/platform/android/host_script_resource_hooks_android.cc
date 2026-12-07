// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <limits>

#include "base/include/platform/android/jni_convert_helper.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/base_string.h"
#include "base/include/value/byte_array.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/HostScriptResourceHooks_jni.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/HostScriptResourceHooks_register_jni.h"

namespace {
const auto kBytes = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyBytes);
const auto kUrl = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyUrl);
}  // namespace

namespace lynx::jni {
bool RegisterJNIForHostScriptResourceHooks(JNIEnv* env) {
  if (!RegisterNativesImpl(env)) return false;
  Java_HostScriptResourceHooks_setAvailable(env);
  return true;
}
}  // namespace lynx::jni

static jboolean HasHandler(JNIEnv*, jclass, jlong view_id) {
  return lynx::shell::Interceptor::HasResourceFetchHandler(view_id);
}

static jobject Dispatch(JNIEnv* env, jclass, jlong view_id, jbyteArray url,
                        jstring resource_type) {
  using lynx::base::android::JNIConvertHelper;
  using lynx::shell::Interceptor;
  auto decision = Interceptor::DispatchResourceFetch(
      view_id, JNIConvertHelper::ConvertToString(env, url),
      JNIConvertHelper::ConvertToString(env, resource_type));
  if (decision.mock.IsTable()) {
    auto bytes_value = decision.mock.GetProperty(kBytes);
    if (!bytes_value.IsByteArray() || !bytes_value.ByteArray()) {
      Interceptor::ReportCoverageGap(lynx::shell::InterceptKind::kResourceFetch,
                                     "Mock payload is missing bytes");
      return nullptr;
    }
    auto bytes = bytes_value.ByteArray();
    if (bytes->GetLength() > std::numeric_limits<jsize>::max()) {
      Interceptor::ReportCoverageGap(lynx::shell::InterceptKind::kResourceFetch,
                                     "Mock exceeds the Android array size");
      return nullptr;
    }
    auto result = JNIConvertHelper::ConvertToJNIByteArray(
        env, bytes->GetPtr(), static_cast<jsize>(bytes->GetLength()));
    return env->NewLocalRef(result.Get());  // NOLINT(lynx_custom/new_java_ref)
  }
  if (!decision.patch.IsTable()) return nullptr;
  if (auto url_patch = decision.patch.GetProperty(kUrl); url_patch.IsString()) {
    auto utf16 = lynx::base::U8StringToU16(url_patch.StdString());
    auto result = JNIConvertHelper::ConvertToJNIString(
        env, reinterpret_cast<const jchar*>(utf16.data()), utf16.size());
    return env->NewLocalRef(result.Get());  // NOLINT(lynx_custom/new_java_ref)
  }
  return nullptr;
}

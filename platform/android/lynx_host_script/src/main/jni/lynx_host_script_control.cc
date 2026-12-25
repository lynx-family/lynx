// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <jni.h>

#include <memory>
#include <string>
#include <utility>

#include "base/include/platform/android/jni_convert_helper.h"
#include "base/include/platform/android/jni_utils.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "base/include/string/string_utils.h"
#include "core/shell/host_script/runtime/platform/android/process_runtime_android.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/LynxHostScript_jni.h"
#include "platform/android/lynx_host_script/src/main/jni/gen/LynxHostScript_register_jni.h"

namespace {
using lynx::base::android::JNIConvertHelper;
using lynx::base::android::ScopedGlobalJavaRef;
using lynx::base::android::ScopedLocalJavaRef;
using lynx::shell::ProcessRuntime;

// Convert through UTF-16 at the JNI boundary to preserve supplementary
// characters.
ScopedLocalJavaRef<jstring> ToJavaString(JNIEnv* env,
                                         const std::string& value) {
  auto utf16 = lynx::base::U8StringToU16(value);
  return JNIConvertHelper::ConvertToJNIString(
      env, reinterpret_cast<const jchar*>(utf16.data()),
      static_cast<jsize>(utf16.size()));
}

std::string ToNativeString(JNIEnv* env, jstring value) {
  if (!value) return {};
  const jsize length = env->GetStringLength(value);
  std::u16string utf16(static_cast<size_t>(length), u'\0');
  if (length > 0) {
    env->GetStringRegion(value, 0, length,
                         reinterpret_cast<jchar*>(utf16.data()));
  }
  return lynx::base::U16StringToU8(utf16);
}

ProcessRuntime::Completion ToJavaCallback(JNIEnv* env, jobject callback) {
  auto java_callback =
      std::make_shared<ScopedGlobalJavaRef<jobject>>(env, callback);
  return [java_callback](ProcessRuntime::Result result) {
    std::string error = result.error;
    if (!result.success && error.empty()) error = "HSR_FAILED";
    JNIEnv* env = lynx::base::android::AttachCurrentThread();
    ScopedLocalJavaRef<jstring> java_value;
    ScopedLocalJavaRef<jstring> java_error;
    if (!result.success) {
      java_error = ToJavaString(env, error);
    } else if (result.has_value) {
      java_value = ToJavaString(env, result.value_json);
    }
    Java_LynxHostScript_onComplete(env, java_callback->Get(), java_value.Get(),
                                   java_error.Get());
  };
}
}  // namespace

namespace lynx {
namespace jni {
bool RegisterJNIForLynxHostScript(JNIEnv* env) {
  return RegisterNativesImpl(env);
}
}  // namespace jni
}  // namespace lynx

static void LoadScript(JNIEnv* env, jclass, jstring source, jstring url,
                       jint domain, jobject callback) {
  lynx::shell::LoadHostScriptRuntime(
      ToNativeString(env, source), ToNativeString(env, url),
      ToJavaCallback(env, callback),
      static_cast<ProcessRuntime::Domain>(domain));
}

static void Evaluate(JNIEnv* env, jclass, jstring source, jstring url,
                     jint domain, jobject callback) {
  lynx::shell::EvaluateHostScriptRuntime(
      static_cast<ProcessRuntime::Domain>(domain), ToNativeString(env, source),
      ToNativeString(env, url), ToJavaCallback(env, callback));
}

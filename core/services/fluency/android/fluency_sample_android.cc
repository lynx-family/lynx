// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <stdlib.h>

#include <string>

#include "core/services/fluency/fluency_sampling_service.h"
#include "core/services/fluency/fluency_tracer.h"
#include "platform/android/lynx_android/src/main/jni/gen/FluencySample_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/FluencySample_register_jni.h"

namespace lynx {
namespace jni {
bool RegisterJNIForFluencySample(JNIEnv* env) {
  return RegisterNativesImpl(env);
}
}  // namespace jni
}  // namespace lynx

void SetFluencySample(JNIEnv* env, jclass jcaller, jboolean enable) {
  lynx::tasm::FluencyTracer::SetForceEnable(enable);
}
void NeedCheckFluencyEnable(JNIEnv* env, jclass jcaller) {
  lynx::tasm::FluencyTracer::SetNeedCheck();
}

jboolean InstallPageSamplingConfig(JNIEnv* env, jclass jcaller,
                                   jbyteArray config) {
  using lynx::tasm::FluencySamplingService;
  if (config == nullptr) {
    return false;
  }
  const auto size = env->GetArrayLength(config);
  if (size == 0 ||
      static_cast<size_t>(size) > FluencySamplingService::kMaxConfigBytes) {
    return false;
  }
  std::string json(size, '\0');
  env->GetByteArrayRegion(config, 0, size,
                          reinterpret_cast<jbyte*>(json.data()));
  return !env->ExceptionCheck() &&
         FluencySamplingService::GetInstance().Install(json);
}

jdoubleArray SamplePage(JNIEnv* env, jclass jcaller, jstring page_id) {
  using lynx::tasm::FluencySamplingService;
  if (page_id == nullptr || static_cast<size_t>(env->GetStringLength(page_id)) >
                                FluencySamplingService::kMaxPageIdBytes) {
    return nullptr;
  }
  const char* chars = env->GetStringUTFChars(page_id, nullptr);
  if (chars == nullptr) {
    return nullptr;
  }
  const std::string key(chars);
  env->ReleaseStringUTFChars(page_id, chars);
  const auto decision = FluencySamplingService::GetInstance().SamplePage(key);
  if (!decision) {
    return nullptr;
  }
  // The wire version is restricted to the range of exact double integers.
  const jdouble result[] = {static_cast<jdouble>(decision->config_version),
                            decision->sample_rate,
                            decision->collect ? 1.0 : 0.0};
  auto array = env->NewDoubleArray(3);
  if (array != nullptr) {
    env->SetDoubleArrayRegion(array, 0, 3, result);
  }
  return array;
}

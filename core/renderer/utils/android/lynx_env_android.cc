// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/utils/android/lynx_env_android.h"

#include <atomic>
#include <string>
#include <utility>

#include "base/include/log/logging.h"
#include "base/include/memory/memory_pressure_level.h"
#include "base/include/no_destructor.h"
#include "base/include/notification_center.h"
#include "core/base/android/jni_helper.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/lynx_global_pool.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/bytecode/android/bytecode_callback.h"
#include "core/runtime/js/bytecode/js_cache_manager_facade.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/ssr/ssr_type_info.h"
#include "core/services/timing_handler/timing.h"
#include "core/shell/host_script/android/runtime/process_runtime_init_android.h"
#include "core/value_wrapper/android/value_impl_android.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxEnv_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxEnv_register_jni.h"

namespace {
std::atomic<bool> g_has_global_lynx_event_listener{false};
}  // namespace

namespace lynx {
namespace jni {
bool RegisterJNIForLynxEnv(JNIEnv* env) {
  tasm::Config::InitializeVersion(
      std::to_string(android_get_device_api_level()));
  return lynxenv::RegisterNativesImpl(env);
}
}  // namespace jni
}  // namespace lynx

namespace lynxenv {

void SetHasGlobalLynxEventListener(JNIEnv*, jclass, jboolean has_listener) {
  g_has_global_lynx_event_listener.store(has_listener,
                                         std::memory_order_release);
}

jstring GetSSRApiVersion(JNIEnv* env, jobject jcaller) {
  return env->NewStringUTF(lynx::ssr::kSSRCurrentApiVersion);  // NOLINT
}

void PrepareLynxGlobalPool(JNIEnv* env, jclass jcaller) {
  lynx::tasm::LynxGlobalPool::GetInstance().PreparePool();
}

void PrepareLynxGlobalPoolByContextType(JNIEnv* env, jclass jcaller,
                                        jint context_type, jint count) {
  if (context_type < lynx::runtime::ContextType::VMContextType ||
      context_type > lynx::runtime::ContextType::RTSNativeContextType) {
    LOGE("PrepareLynxGlobalPoolByContextType invalid context type: "
         << context_type);
    return;
  }
  lynx::tasm::LynxGlobalPool::GetInstance().PreparePool(
      static_cast<lynx::runtime::ContextType>(context_type), count);
}

void PrepareLynxGlobalPoolByContextTypeOnJavaThread(JNIEnv* env, jclass jcaller,
                                                    jint context_type,
                                                    jint count) {
  if (context_type < lynx::runtime::ContextType::VMContextType ||
      context_type > lynx::runtime::ContextType::RTSNativeContextType) {
    LOGE("PrepareLynxGlobalPoolByContextTypeOnJavaThread invalid context type: "
         << context_type);
    return;
  }
  lynx::tasm::LynxGlobalPool::GetInstance().PreparePoolSync(
      static_cast<lynx::runtime::ContextType>(context_type), count);
}

void SetLocalEnv(JNIEnv* env, jobject jcaller, jstring key, jstring value) {
  lynx::tasm::LynxEnv::GetInstance().SetLocalEnv(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key),
      lynx::base::android::JNIConvertHelper::ConvertToString(env, value));
}

void CleanExternalCache(JNIEnv* env, jobject jcaller) {
  lynx::tasm::LynxEnv::GetInstance().CleanExternalCache();
}

void SetGroupedEnv(JNIEnv* env, jobject jcaller, jstring key, jboolean value,
                   jstring group_key) {
  lynx::tasm::LynxEnv::GetInstance().SetGroupedEnv(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key),
      value == JNI_TRUE,
      lynx::base::android::JNIConvertHelper::ConvertToString(env, group_key));
}

void SetGroupedEnvWithGroupSet(JNIEnv* env, jobject jcaller, jstring group_key,
                               jobject set) {
  lynx::tasm::LynxEnv::GetInstance().SetGroupedEnv(
      lynx::base::android::JNIConvertHelper::ConvertJavaStringSetToSTLStringSet(
          env, set),
      lynx::base::android::JNIConvertHelper::ConvertToString(env, group_key));
}

jstring GetDebugEnvDescription(JNIEnv* env, jobject jcaller) {
  std::string envJsonString =
      lynx::tasm::LynxEnv::GetInstance().GetDebugDescription();
  return env->NewStringUTF(envJsonString.c_str());  // NOLINT
}

void InitUIThread(JNIEnv* env, jclass jcaller) {
  lynx::base::UIThread::Init();
  static lynx::base::NoDestructor<lynx::base::NotificationCallback>
      high_memory_callback(
          lynx::tasm::performance::kHighMemoryEventNotification,
          [](const std::string&, intptr_t data) {
            lynx::pub::ValueImplLepus value(
                *reinterpret_cast<const lynx::lepus::Value*>(data));
            auto event =
                lynx::pub::ValueUtilsAndroid::ConvertValueToJavaValue(value);
            Java_LynxEnv_onHighMemoryEvent(
                lynx::base::android::AttachCurrentThread(),
                event.Map()->jni_object());
          });
  // Records UI readiness even while debugging is off. Prepare checks the
  // effective LynxEnv debug state before creating any routing or bindings.
  lynx::shell::PrepareHostScriptRuntime();
}

void OnMemoryPressure(JNIEnv* env, jclass jcaller, jint pressure) {
  if (static_cast<lynx::base::MemoryPressureLevel>(pressure) !=
      lynx::base::MemoryPressureLevel::MEMORY_PRESSURE_LEVEL_NONE) {
    lynx::base::NotificationCallback::Notify(
        lynx::base::MEMORY_PRESSURE_NOTIFICATION, pressure);
  }
}

void RunJavaTaskOnConcurrentLoop(JNIEnv* env, jclass jcaller, jlong task_id,
                                 jint task_type) {
  lynx::base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [task_id, task_type]() {
        lynxenv::Java_LynxEnv_onJavaTaskOnConcurrentLoop(
            lynx::base::android::AttachCurrentThread(), task_id, task_type);
      },
      static_cast<lynx::base::ConcurrentTaskType>(task_type));
}

void ClearBytecode(JNIEnv* env, jclass jcaller, jstring bytecodeSourceUrl,
                   jboolean useV8) {
  std::string template_url =
      lynx::base::android::JNIConvertHelper::ConvertToString(env,
                                                             bytecodeSourceUrl);
  lynx::runtime::js::cache::JsCacheManagerFacade::ClearBytecode(
      template_url, useV8 ? lynx::runtime::js::JSRuntimeType::v8
                          : lynx::runtime::js::JSRuntimeType::quickjs);
}

void SetGlobalBytecodeGenerateCallback(JNIEnv* env, jclass jcaller,
                                       jobject callback) {
  lynx::runtime::js::cache::JsCacheManagerFacade::
      SetGlobalBytecodeGenerateCallback(
          lynx::runtime::js::cache::CreateBytecodeCallback(env, callback));
}

}  // namespace lynxenv

namespace lynx {
namespace tasm {

bool LynxEnvAndroid::HasGlobalLynxEventListener() {
  return g_has_global_lynx_event_listener.load(std::memory_order_acquire);
}

void LynxEnvAndroid::onPiperInvoked(const std::string& module_name,
                                    const std::string& method_name,
                                    const std::string& param_str,
                                    const std::string& url) {
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_module =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, module_name);
  auto j_method =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, method_name);
  auto j_param =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, param_str);
  auto j_url = base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, url);
  lynxenv::Java_LynxEnv_reportPiperInvoked(env, j_module.Get(), j_method.Get(),
                                           j_param.Get(), j_url.Get());
}

std::optional<std::string> LynxEnvAndroid::GetStringFromExternalEnv(
    const std::string& key) {
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_key = base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, key);
  auto value = lynxenv::Java_LynxEnv_getStringFromExternalEnv(env, j_key.Get());
  if (value.Get() == nullptr) {
    return std::nullopt;
  } else {
    return base::android::JNIConvertHelper::ConvertToString(env, value.Get());
  }
}

}  // namespace tasm
}  // namespace lynx

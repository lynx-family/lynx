// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "base/include/string/string_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/base/android/jni_helper.h"
#include "core/base/thread/atomic_lifecycle.h"
#include "core/public/lynx_extension_delegate.h"
#include "core/public/ui_delegate.h"
#include "core/renderer/data/android/platform_data_android.h"
#include "core/renderer/dom/android/lepus_message_consumer.h"
#include "core/renderer/utils/android/event_converter_android.h"
#include "core/renderer/utils/android/value_converter_android.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/resource/lazy_bundle/lazy_bundle_loader.h"
#include "core/resource/lynx_resource_loader_android.h"
#include "core/runtime/js/bindings/modules/android/module_factory_android.h"
#include "core/runtime/js/js_execution_control.h"
#include "core/services/performance/android/performance_controller_android.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/shell/android/javascript_execution_callback_android.h"
#include "core/shell/android/lynx_engine_proxy_android.h"
#include "core/shell/android/lynx_runtime_wrapper_android.h"
#include "core/shell/android/native_facade_android.h"
#include "core/shell/android/platform_call_back_android.h"
#include "core/shell/android/tasm_platform_invoker_android.h"
#include "core/shell/common/shell_trace_event_def.h"
#include "core/shell/event_tracker_proxy_impl.h"
#include "core/shell/host_script/runtime/process_runtime_init.h"
#include "core/shell/lynx_engine_proxy_impl.h"
#include "core/shell/lynx_engine_wrapper.h"
#include "core/shell/lynx_entity_id_generator.h"
#include "core/shell/lynx_layout_proxy_impl.h"
#include "core/shell/lynx_shell.h"
#include "core/shell/lynx_shell_builder.h"
#include "core/shell/perf_controller_proxy_impl.h"
#include "core/shell/runtime/bts/lynx_bts_runtime_proxy_impl.h"
#include "core/shell/runtime/common/module_delegate_impl.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxJNI_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/LynxJNI_register_jni.h"

namespace lynx {
namespace jni {
bool RegisterJNIForLynxJNI(JNIEnv* env) { return RegisterNativesImpl(env); }
}  // namespace jni
}  // namespace lynx

using lynx::base::AtomicLifecycle;
using lynx::base::android::AttachCurrentThread;
using lynx::base::android::JavaOnlyArray;
using lynx::base::android::JavaOnlyMap;
using lynx::base::android::JNIConvertHelper;
using lynx::base::android::ScopedGlobalJavaRef;
using lynx::lepus::Value;
using lynx::shell::LynxShell;

namespace {

constexpr std::intptr_t kLockFreeLifecycle = -1;

inline bool IsLockFreeLifecycle(AtomicLifecycle* lifecycle) {
  return reinterpret_cast<std::intptr_t>(lifecycle) == kLockFreeLifecycle;
}

// The explicit sentinel is the client-enabled lock-free path. In that mode,
// the client must serialize every native-shell call with destruction. Null
// remains invalid so calls arriving before initialization or after destruction
// continue to fail safely.
inline bool TryLockLifecycle(AtomicLifecycle* lifecycle) {
  return IsLockFreeLifecycle(lifecycle) || AtomicLifecycle::TryLock(lifecycle);
}

inline void TryFreeLifecycle(AtomicLifecycle* lifecycle) {
  if (!IsLockFreeLifecycle(lifecycle)) {
    AtomicLifecycle::TryFree(lifecycle);
  }
}

Value ConvertJavaData(JNIEnv* env, jobject j_data, jint length) {
  if (j_data == nullptr || length <= 0) {
    return Value();
  }

  char* data = static_cast<char*>(env->GetDirectBufferAddress(j_data));
  if (data == nullptr) {
    return Value();
  }

  lynx::tasm::LepusDecoder decoder;
  return decoder.DecodeMessage(data, length);
}

// TODO(heshan):use template optimize java only container
template <typename T>
std::unique_ptr<JavaOnlyArray> ConvertToJavaArray(const std::vector<T>& vec) {
  auto array = std::make_unique<JavaOnlyArray>();
  for (auto index : vec) {
    array->PushInt(static_cast<int32_t>(index));
  }
  return array;
}

std::unique_ptr<JavaOnlyArray> ConvertToJavaArray(
    const std::vector<std::string>& vec) {
  auto array = std::make_unique<JavaOnlyArray>();
  for (const auto& str : vec) {
    array->PushString(str);
  }
  return array;
}

template <typename T>
std::unique_ptr<JavaOnlyArray> ConvertToJavaArray(
    const lynx::base::Vector<T>& vec) {
  auto array = std::make_unique<JavaOnlyArray>();
  for (auto index : vec) {
    array->PushInt(static_cast<int32_t>(index));
  }
  return array;
}

std::unique_ptr<JavaOnlyArray> ConvertToJavaArray(
    const lynx::base::Vector<std::string>& vec) {
  auto array = std::make_unique<JavaOnlyArray>();
  for (const auto& str : vec) {
    array->PushString(str);
  }
  return array;
}

template <typename T>
void AddToJavaMap(JavaOnlyMap& map, const std::string& key, const T& vec) {
  map.PushArray(key, ConvertToJavaArray(vec).get());
}

void DispatchHeapSnapshotResult(const ScopedGlobalJavaRef<jobject>& callback,
                                const char* error) {
  if (callback.IsNull()) {
    return;
  }
  JNIEnv* env = AttachCurrentThread();
  // Native snapshot errors are fixed ASCII messages, never user-provided text.
  jstring message = error ? env->NewStringUTF(error) : nullptr;  // NOLINT
  Java_LynxJNI_dispatchHeapSnapshotResult(env, callback.Get(), message);
  env->DeleteLocalRef(message);
}

std::shared_ptr<lynx::tasm::PipelineOptions> ProcessLoadTemplateTimingOption(
    JNIEnv* env, jlong ptr, jobject j_timing_option, jint options) {
  auto timing_option =
      lynx::tasm::android::ValueConverterAndroid::ConvertJavaOnlyMapToLepus(
          env, j_timing_option);
  // Process TimingOption, generate PipelineOptions
  const auto& pipeline_origin =
      timing_option
          .GetProperty(BASE_STATIC_STRING(lynx::tasm::timing::kPipelineOrigin))
          .StdString();
  auto timingStampMap = timing_option.GetProperty(
      BASE_STATIC_STRING(lynx::tasm::timing::kTimestampMap));

  uint64_t pipeline_start_timestamp = static_cast<uint64_t>(
      timingStampMap
          .GetProperty(BASE_STATIC_STRING(lynx::tasm::timing::kPipelineStart))
          .Int64());
  std::shared_ptr<lynx::tasm::PipelineOptions> pipeline_options =
      std::make_shared<lynx::tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = pipeline_origin;
  pipeline_options->pipeline_start_timestamp = pipeline_start_timestamp;
  pipeline_options->need_timestamps = true;
  pipeline_options->render_for_recreate_engine =
      options & lynx::tasm::PipelineOptions::kRenderForRecreateEngine;
  pipeline_options->enable_dump_element_tree =
      options & lynx::tasm::PipelineOptions::kDumpElement;
  reinterpret_cast<LynxShell*>(ptr)->OnPipelineStart(
      pipeline_options->pipeline_id, pipeline_origin, pipeline_start_timestamp);

  // mark all timing
  lynx::tasm::ForEachLepusValue(
      timingStampMap,
      [&ptr, &pipeline_options](const lynx::lepus::Value& timingKey,
                                const lynx::lepus::Value& timingStamp) {
        reinterpret_cast<LynxShell*>(ptr)->SetTiming(
            static_cast<uint64_t>(timingStamp.Int64()), timingKey.StdString(),
            pipeline_options->pipeline_id);
      });
  return pipeline_options;
}

std::shared_ptr<lynx::tasm::TemplateData> CreateTemplateData(
    JNIEnv* env, const Value& value, bool read_only_value,
    std::string processor_name, jobject android_template_data) {
  if (value.IsNil()) {
    return nullptr;
  }

  auto template_data = std::make_shared<lynx::tasm::TemplateData>(
      value, read_only_value, std::move(processor_name));
  template_data->SetPlatformData(
      std::make_unique<lynx::tasm::PlatformDataAndroid>(
          lynx::base::android::ScopedGlobalJavaRef<jobject>(
              env, android_template_data)));
  return template_data;
}

void InternalLoadTemplate(JNIEnv* env, jlong ptr, jlong lifecycle,
                          jstring j_url, std::vector<uint8_t> j_binary,
                          const Value& value, const bool read_only_value,
                          bool enable_pre_painting,
                          const std::string& processor_name,
                          jobject android_template_data,
                          bool enable_recycle_template_bundle,
                          jobject j_timing_option, jint options) {
  auto template_data = CreateTemplateData(
      env, value, read_only_value, processor_name, android_template_data);

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto pipeline_options =
      ProcessLoadTemplateTimingOption(env, ptr, j_timing_option, options);
  pipeline_options->enable_pre_painting = enable_pre_painting;
  pipeline_options->enable_recycle_template_bundle =
      enable_recycle_template_bundle;

  reinterpret_cast<LynxShell*>(ptr)->LoadTemplate(
      JNIConvertHelper::ConvertToString(env, j_url), std::move(j_binary),
      pipeline_options, template_data);
  TryFreeLifecycle(lifecycle_ptr);
}

void InternalLoadSSRData(JNIEnv* env, jlong ptr, jlong lifecycle, jstring j_url,
                         jbyteArray j_binary, const Value& value,
                         const bool read_only_value,
                         const std::string& processor_name,
                         jobject android_template_data) {
  auto template_data = CreateTemplateData(
      env, value, read_only_value, processor_name, android_template_data);

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->LoadSSRData(
      JNIConvertHelper::ConvertToString(env, j_url),
      JNIConvertHelper::ConvertJavaBinary(env, j_binary), template_data);
  TryFreeLifecycle(lifecycle_ptr);
}

std::shared_ptr<lynx::tasm::TemplateData> ConvertToTemplateData(
    JNIEnv* env, jlong ptr, jboolean readOnly, jstring processorName,
    jobject android_template_data) {
  // TODO(songshourui.null): add a method to get template_data with
  // android_template_data
  auto template_data = std::make_shared<lynx::tasm::TemplateData>(
      ptr ? *(reinterpret_cast<Value*>(ptr)) : Value(), readOnly,
      JNIConvertHelper::ConvertToString(env, processorName));
  if (template_data) {
    template_data->SetPlatformData(
        std::make_unique<lynx::tasm::PlatformDataAndroid>(
            lynx::base::android::ScopedGlobalJavaRef<jobject>(
                env, android_template_data)));
  }
  return template_data;
}
}  // namespace

jlong GenerateViewId(JNIEnv* env, jclass jcaller) {
  return static_cast<jlong>(lynx::shell::GenerateLynxEntityId());
}

jlong Create(JNIEnv* env, jclass jcaller, jlong view_id,
             jlong runtime_wrapper_ptr, jobject native_facade,
             jobject j_performance_controller, jobject platform_loader,
             jint thread_strategy, jboolean enable_layout_safe_point,
             jboolean enable_layout_only, jint screen_width, jint screen_height,
             jfloat density, jstring locale, jboolean enable_js,
             jboolean enable_multi_async_thread,
             jboolean enable_pre_update_data,
             jboolean enable_vsync_aligned_msg_loop,
             jboolean enable_async_hydration, jboolean enable_js_group_thread,
             jstring js_group_thread_name, jobject tasm_platform_invoker,
             jlong white_board_ptr, jlong ui_delegate_ptr,
             jboolean use_invoke_ui_method, jboolean long_task_monitor_disabled,
             jboolean force_layout_on_background_thread,
             jboolean enable_unified_pipeline, jint embedded_mode,
             jboolean has_logic_executor, jboolean debuggable,
             jlong engine_wrapper_ptr, jobject module_factory,
             jboolean accessibility_enabled) {
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);

  auto* engine_wrapper =
      reinterpret_cast<lynx::shell::LynxEngineWrapper*>(engine_wrapper_ptr);

  auto lynx_env_config =
      ui_delegate->UsesLogicalPixels()
          ? lynx::tasm::LynxEnvConfig(screen_width / density,
                                      screen_height / density, 1.f, density)
          : lynx::tasm::LynxEnvConfig(screen_width, screen_height, density,
                                      1.f);
  auto* runtime_wrapper =
      reinterpret_cast<lynx::shell::LynxRuntimeWrapperAndroid*>(
          runtime_wrapper_ptr);
  const auto vsync_source = ui_delegate->GetVSyncMonitorPlatformImpl();
  // TODO(chenyouhui): Create LazyBundleLoader in LynxShellBuilder
  auto loader = std::make_shared<lynx::tasm::LazyBundleLoader>(
      std::make_shared<lynx::shell::LynxResourceLoaderAndroid>(
          env, platform_loader));

  std::unique_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager;
  if (module_factory != nullptr) {
    native_module_manager =
        std::make_unique<lynx::pub::LynxNativeModuleManager>();
    native_module_manager->SetPlatformModuleFactory(
        std::make_shared<lynx::runtime::js::ModuleFactoryAndroid>(
            env, module_factory));
  }
  lynx::shell::ShellOption shell_option;
  shell_option.view_id_ = static_cast<lynx::base::LynxEntityId>(view_id);
  lynx::shell::RegisterHostScriptView(shell_option.view_id_);
  shell_option.enable_multi_tasm_thread_ = enable_multi_async_thread;
  shell_option.enable_multi_layout_thread_ = enable_multi_async_thread;
  shell_option.enable_js_ = enable_js;
  shell_option.enable_vsync_aligned_msg_loop_ = enable_vsync_aligned_msg_loop;
  shell_option.enable_async_hydration_ = enable_async_hydration;
  shell_option.enable_js_group_thread_ = enable_js_group_thread;
  shell_option.js_group_thread_name_ =
      JNIConvertHelper::ConvertToString(env, js_group_thread_name);
  shell_option.instance_id_ =
      runtime_wrapper == nullptr
          ? -1  // {kUnknownInstanceId};
          : runtime_wrapper->BTSRuntimeStandalone().GetRuntimeId();
  shell_option.page_options_.SetInstanceID(shell_option.instance_id_);
  shell_option.page_options_.SetLongTaskMonitorDisabled(
      long_task_monitor_disabled);
  shell_option.page_options_.SetEmbeddedMode(
      static_cast<lynx::tasm::EmbeddedMode>(embedded_mode));
  shell_option.page_options_.SetDebuggable(debuggable);
  shell_option.page_options_.SetHasLogicExecutor(has_logic_executor);
  shell_option.page_options_.SetAccessibilityEnabled(accessibility_enabled);

  std::shared_ptr<lynx::tasm::WhiteBoard> white_board = nullptr;
  if (white_board_ptr != 0) {
    white_board = *reinterpret_cast<std::shared_ptr<lynx::tasm::WhiteBoard>*>(
        white_board_ptr);
  }

  return reinterpret_cast<jlong>(
      lynx::shell::LynxShellBuilder()
          .SetUseInvokeUIMethodFunction(use_invoke_ui_method)
          .SetNativeFacade(std::make_unique<lynx::shell::NativeFacadeAndroid>(
              env, native_facade))
          .SetPaintingContextPlatformImpl(
              (engine_wrapper && engine_wrapper->HasInit())
                  ? nullptr
                  : ui_delegate->CreatePaintingContext())
          .SetLynxEnvConfig(lynx_env_config)
          .SetEnableElementManagerVsyncMonitor(true)
          .SetVSyncMonitorPlatformImpl(vsync_source)
          .SetEnableLayoutOnly(enable_layout_only)
          .SetEnableNativeList(ui_delegate->EnableNativeList())
          .SetWhiteBoard(white_board)
          .SetLazyBundleLoader(loader)
          .SetNativeModuleManager(std::move(native_module_manager))
          .SetEnableUnifiedPipeline(enable_unified_pipeline)
          .SetTasmLocale(JNIConvertHelper::ConvertToString(env, locale))
          .SetEnablePreUpdateData(enable_pre_update_data)
          .SetLayoutContextPlatformImpl(
              (engine_wrapper && engine_wrapper->HasInit())
                  ? nullptr
                  : ui_delegate->CreateLayoutContext())
          .SetStrategy(static_cast<lynx::base::ThreadStrategyForRendering>(
              thread_strategy))
          .SetLynxEngineWrapper(engine_wrapper)
          .SetRuntimeActor(
              (runtime_wrapper != nullptr)
                  ? runtime_wrapper->BTSRuntimeStandalone().GetRuntimeActor()
                  : nullptr)
          .SetRuntimeCreationContext(
              runtime_wrapper != nullptr
                  ? &runtime_wrapper->BTSRuntimeStandalone()
                         .GetCreationLogContext()
                  : nullptr)
          .SetPerfControllerActor((runtime_wrapper != nullptr)
                                      ? runtime_wrapper->BTSRuntimeStandalone()
                                            .GetPerfControllerActor()
                                      : nullptr)
          .SetPerformanceControllerPlatform(
              j_performance_controller != nullptr
                  ? std::make_unique<
                        lynx::tasm::performance::PerformanceControllerAndroid>(
                        env, j_performance_controller)
                  : nullptr)
          .SetShellOption(shell_option)
          .SetPropBundleCreator(ui_delegate->CreatePropBundleCreator())
          .SetTasmPlatformInvoker(
              std::make_unique<lynx::shell::TasmPlatformInvokerAndroid>(
                  env, tasm_platform_invoker, ui_delegate))
          .SetForceLayoutOnBackgroundThread(force_layout_on_background_thread)
          .build());
}

void RebuildLynxEngine(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jlong ui_delegate_ptr, jobject tasm_platform_invoker,
                       jobject module_factory) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  std::unique_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager;
  if (module_factory != nullptr) {
    native_module_manager =
        std::make_unique<lynx::pub::LynxNativeModuleManager>();
    native_module_manager->SetPlatformModuleFactory(
        std::make_shared<lynx::runtime::js::ModuleFactoryAndroid>(
            env, module_factory));
  }
  reinterpret_cast<LynxShell*>(ptr)->RebuildLynxEngine(
      ui_delegate->CreateLayoutContext(), ui_delegate->CreatePaintingContext(),
      std::make_unique<lynx::shell::TasmPlatformInvokerAndroid>(
          env, tasm_platform_invoker, ui_delegate),
      std::move(native_module_manager));
  TryFreeLifecycle(lifecycle_ptr);
}

void Destroy(JNIEnv* env, jclass jcaller, jlong ptr,
             jobject main_thread_module_factory) {
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  auto task_runner = main_thread_module_factory
                         ? shell->GetEngineActor()->GetRunner()
                         : nullptr;
  ScopedGlobalJavaRef<jobject> factory(env, main_thread_module_factory);
  lynx::shell::UnregisterHostScriptView(shell->GetLogContextSnapshot().view_id);
  delete shell;
  if (task_runner) {
    // Keep the runner alive until teardown and any in-flight MTS call finish.
    task_runner->PostTask([task_runner, factory = std::move(factory)] {
      Java_LynxJNI_destroyMTSModules(AttachCurrentThread(), factory.Get());
    });
  }
}

jlong LifecycleCreate(JNIEnv* env, jclass jclass) {
  return reinterpret_cast<jlong>(new AtomicLifecycle());
}

jboolean LifecycleTryTerminate(JNIEnv* env, jclass jclass, jlong lifecycle) {
  return AtomicLifecycle::TryTerminate(
      reinterpret_cast<AtomicLifecycle*>(lifecycle));
}

void LifecycleDestroy(JNIEnv* env, jclass jclass, jlong lifecycle) {
  delete reinterpret_cast<AtomicLifecycle*>(lifecycle);
}

jint GetInstanceId(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  jint id = -1;
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return id;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  id = shell->GetInstanceId();
  TryFreeLifecycle(lifecycle_ptr);
  return id;
}

void AttachRuntime(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                   jlong background_runtime) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->AttachRuntime();
  TryFreeLifecycle(lifecycle_ptr);
}

void InitRuntime(JNIEnv* env, jclass jcaller, jlong ptr,
                 jobject resource_loader, jobject java_module_factory,
                 jstring java_group_id, jstring java_monitoring_group_label,
                 jobjectArray preload_js_paths, jstring bytecode_source_url,
                 jint runtime_flag, jlong ui_delegate_ptr) {
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  // Create native module manager
  std::shared_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager =
      std::make_shared<lynx::pub::LynxNativeModuleManager>();
  // Set platform module factory
  native_module_manager->SetPlatformModuleFactory(
      lynx::runtime::js::ModuleFactoryAndroid::CreateOrReuse(
          env, java_module_factory));
  native_module_manager->SetContextID(shell->GetInstanceId());
  // Set native module factory
  if (ui_delegate_ptr != 0) {
    auto ui_delegate =
        reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
    native_module_manager->SetModuleFactory(
        ui_delegate->GetCustomModuleFactory());
  }
  std::string group_id = JNIConvertHelper::ConvertToString(env, java_group_id);
  std::string monitoring_group_label =
      JNIConvertHelper::ConvertToString(env, java_monitoring_group_label);
  std::string source_url =
      JNIConvertHelper::ConvertToString(env, bytecode_source_url);
  auto paths = JNIConvertHelper::ConvertJavaStringArrayToStringVector(
      env, preload_js_paths);

  auto loader = std::make_shared<lynx::shell::LynxResourceLoaderAndroid>(
      env, resource_loader);
  auto on_runtime_actor_created = [&native_module_manager, &shell,
                                   ui_delegate_ptr](auto& actor) {
    native_module_manager->SetModuleDelegate(
        std::make_shared<lynx::shell::ModuleDelegateImpl>(actor));
  };
  shell->InitRuntime(group_id, loader, native_module_manager,
                     std::move(on_runtime_actor_created), std::move(paths),
                     runtime_flag, source_url,
                     shell->GetVSyncMonitorPlatformImpl(),
                     std::move(monitoring_group_label));
}

void OnLynxEngineCreated(JNIEnv* env, jclass jcaller, jlong ptr,
                         jlong uiDelegatePtr) {
  auto shell = reinterpret_cast<LynxShell*>(ptr);
  auto ui_delegate = reinterpret_cast<lynx::tasm::UIDelegate*>(uiDelegatePtr);
  shell->SetPlatformUIDelegate(*ui_delegate);
  auto runtime_proxy = std::make_shared<lynx::shell::LynxBTSRuntimeProxyImpl>(
      shell->GetRuntimeActor());
  auto engine_proxy = std::make_shared<lynx::shell::LynxEngineProxyImpl>(
      shell->GetEngineActor());
  auto perf_controller_proxy =
      std::make_shared<lynx::shell::PerfControllerProxyImpl>(
          shell->GetPerfControllerActor());
  auto event_tracker_proxy =
      std::make_shared<lynx::shell::EventTrackerProxyImpl>();
  auto layout_proxy = std::make_shared<lynx::shell::LynxLayoutProxyImpl>(
      shell->GetLayoutActor());
  ui_delegate->OnLynxCreate(
      shell->GetListEngineProxy(), std::move(engine_proxy),
      std::move(runtime_proxy), std::move(layout_proxy),
      std::move(perf_controller_proxy), std::move(event_tracker_proxy), nullptr,
      nullptr, nullptr, shell->GetInstanceId(),
      shell->GetPageOptions().IsLayoutInElementModeOn());
  lynx::shell::OnHostScriptViewCreated();
}

jbyteArray StringToJavaByteArray(JNIEnv* env, const std::string& value) {
  auto result = JNIConvertHelper::ConvertToJNIByteArray(env, value);
  // Return a separate local reference that survives the scoped wrapper.
  return static_cast<jbyteArray>(env->NewLocalRef(result.Get()));  // NOLINT
}

jbyteArray GetLynxUITree(JNIEnv* env, jclass jcaller, jlong ui_delegate_ptr) {
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  return StringToJavaByteArray(
      env, ui_delegate ? ui_delegate->GetLynxUITree() : std::string());
}

jbyteArray GetUINodeInfo(JNIEnv* env, jclass jcaller, jlong ui_delegate_ptr,
                         jint id) {
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  return StringToJavaByteArray(
      env, ui_delegate ? ui_delegate->GetUINodeInfo(id) : std::string());
}

jint SetUIStyle(JNIEnv* env, jclass jcaller, jlong ui_delegate_ptr, jint id,
                jstring name, jstring content) {
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  if (ui_delegate == nullptr) {
    return -1;
  }
  return ui_delegate->SetUIStyle(
      id, lynx::base::android::JNIConvertHelper::ConvertToString(env, name),
      lynx::base::android::JNIConvertHelper::ConvertToString(env, content));
}

void StartRuntime(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->StartJsRuntime();
  TryFreeLifecycle(lifecycle_ptr);
}

void PageOutJSRuntimeMemory(JNIEnv* env, jclass jcaller, jlong ptr,
                            jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->PageOutJSRuntimeMemory();
  TryFreeLifecycle(lifecycle_ptr);
}

void ProcessRender(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ForceFlush();
  TryFreeLifecycle(lifecycle_ptr);
}

void SetEnableUIFlush(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                      jboolean enable_ui_flush) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SetEnableUIFlush(enable_ui_flush);
  TryFreeLifecycle(lifecycle_ptr);
}

void OnEnterForeground(JNIEnv* env, jclass jcaller, jlong ptr,
                       jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->OnEnterForeground();
  TryFreeLifecycle(lifecycle_ptr);
}

void OnEnterBackground(JNIEnv* env, jclass jcaller, jlong ptr,
                       jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->OnEnterBackground();
  TryFreeLifecycle(lifecycle_ptr);
}

void Pause(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->Pause();
  TryFreeLifecycle(lifecycle_ptr);
}

void Resume(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->Resume();
  TryFreeLifecycle(lifecycle_ptr);
}

void LoadSSRDataByPreParsedData(JNIEnv* env, jclass jcaller, jlong ptr,
                                jlong lifecycle, jstring j_url,
                                jbyteArray ssr_data, jlong data,
                                jboolean read_only, jstring name,
                                jobject template_data) {
  std::string processor_name = JNIConvertHelper::ConvertToString(env, name);
  InternalLoadSSRData(env, ptr, lifecycle, j_url, ssr_data,
                      data ? *(reinterpret_cast<Value*>(data)) : Value(),
                      read_only, processor_name, template_data);
}

void LoadTemplateByPreParsedData(JNIEnv* env, jclass jcaller, jlong ptr,
                                 jlong lifecycle, jstring j_url,
                                 jbyteArray j_binary, jboolean is_pre_painting,
                                 jboolean enable_recycle_template_bundle,
                                 jlong data, jboolean readOnly, jstring name,
                                 jobject template_data, jint options,
                                 jobject j_timing_option) {
  std::string processor_name = JNIConvertHelper::ConvertToString(env, name);
  std::vector<uint8_t> vec = JNIConvertHelper::ConvertJavaBinary(env, j_binary);
  InternalLoadTemplate(env, ptr, lifecycle, j_url, std::move(vec),
                       data ? *(reinterpret_cast<Value*>(data)) : Value(),
                       readOnly, is_pre_painting, processor_name, template_data,
                       enable_recycle_template_bundle, j_timing_option,
                       options);
}

void LoadLynxML(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                jstring j_url, jbyteArray j_source, jlong data,
                jboolean read_only, jstring name, jobject android_template_data,
                jobject j_timing_option) {
  std::string processor_name = JNIConvertHelper::ConvertToString(env, name);
  auto value = data ? *(reinterpret_cast<Value*>(data)) : Value();
  auto template_data = CreateTemplateData(
      env, value, read_only, std::move(processor_name), android_template_data);

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto pipeline_options =
      ProcessLoadTemplateTimingOption(env, ptr, j_timing_option, 0);
  reinterpret_cast<LynxShell*>(ptr)->LoadLynxML(
      JNIConvertHelper::ConvertToString(env, j_url),
      JNIConvertHelper::ConvertToString(env, j_source), pipeline_options,
      template_data);
  TryFreeLifecycle(lifecycle_ptr);
}

void LoadTemplateBufferByPreParsedData(
    JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle, jstring url,
    jobject bufferPtr, jboolean is_pre_painting,
    jboolean enable_recycle_template_bundle, jlong data, jboolean read_only,
    jstring j_processor_name, jobject template_data, jint options,
    jobject timing_option) {
  std::string processor_name =
      JNIConvertHelper::ConvertToString(env, j_processor_name);
  auto* buffer_ptr =
      bufferPtr != nullptr
          ? static_cast<uint8_t*>(env->GetDirectBufferAddress(bufferPtr))
          : nullptr;
  if (buffer_ptr == nullptr) {
    LOGE("Error: Not a direct buffer!");
    return;
  }
  jlong capacity = env->GetDirectBufferCapacity(bufferPtr);
  if (capacity <= 0) {
    return;
  }
  std::vector<uint8_t> vec(buffer_ptr, buffer_ptr + capacity);
  InternalLoadTemplate(env, ptr, lifecycle, url, std::move(vec),
                       data ? *(reinterpret_cast<Value*>(data)) : Value(),
                       read_only, is_pre_painting, processor_name,
                       template_data, enable_recycle_template_bundle,
                       timing_option, options);
}

void LoadTemplateBundleByPreParsedData(JNIEnv* env, jclass jcaller, jlong ptr,
                                       jlong lifecycle, jstring j_url,
                                       jlong bundlePtr,
                                       jboolean is_pre_painting, jlong data,
                                       jboolean readOnly, jstring processorName,
                                       jobject android_template_data,
                                       jint options, jobject j_timing_option) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ANDROID_LOAD_TEMPLATE_BUNDLE);
  std::string processor_name =
      JNIConvertHelper::ConvertToString(env, processorName);
  std::string url = JNIConvertHelper::ConvertToString(env, j_url);
  auto value = data ? *(reinterpret_cast<Value*>(data)) : Value();
  auto template_data = CreateTemplateData(env, value, readOnly, processor_name,
                                          android_template_data);

  auto bundle = reinterpret_cast<lynx::tasm::LynxTemplateBundle*>(bundlePtr);
  lynx::tasm::LynxTemplateBundle copied_bundle = *bundle;

  if (bundle->GetContainsElementTree()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY,
                ANDROID_LOAD_TEMPLATE_BUNDLE_CLONE_ELEMENT_TREE);
    // The Element Bundle cannot be reused for rendering and is disposable.
    // Therefore, a deep copy is needed here to ensure that the internal
    // rendering does not invalidate the element bundle passed in by the
    // business.
    copied_bundle.SetElementBundle(bundle->GetElementBundle().DeepClone());
  }

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto pipeline_options =
      ProcessLoadTemplateTimingOption(env, ptr, j_timing_option, options);
  pipeline_options->enable_pre_painting = is_pre_painting;

  reinterpret_cast<LynxShell*>(ptr)->LoadTemplateBundle(
      url, std::move(copied_bundle), pipeline_options, template_data);
  TryFreeLifecycle(lifecycle_ptr);
}

void PreloadLazyBundles(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                        jobjectArray urls) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->PreloadLazyBundles(
      JNIConvertHelper::ConvertJavaStringArrayToStringVector(env, urls));
  TryFreeLifecycle(lifecycle_ptr);
}

jboolean RegisterLazyBundle(JNIEnv* env, jclass jcaller, jlong ptr,
                            jlong lifecycle, jstring url, jlong bundle_ptr) {
  const auto& bundle =
      *reinterpret_cast<lynx::tasm::LynxTemplateBundle*>(bundle_ptr);
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return false;
  }
  reinterpret_cast<LynxShell*>(ptr)->RegisterLazyBundle(
      JNIConvertHelper::ConvertToString(env, url), bundle);
  TryFreeLifecycle(lifecycle_ptr);
  return true;
}

void UpdateDataByPreParsedData(JNIEnv* env, jclass jcaller, jlong ptr,
                               jlong lifecycle, jlong data,
                               jstring j_processor_name,
                               jboolean read_only_value,
                               jobject android_template_data,
                               jboolean is_reuse_engine) {
  // TODO(songshourui.null): add a method to get template_data with
  // android_template_data
  const auto& value = data ? *(reinterpret_cast<Value*>(data)) : Value();
  std::string processor_name =
      JNIConvertHelper::ConvertToString(env, j_processor_name);
  std::shared_ptr<lynx::tasm::TemplateData> template_data =
      std::make_shared<lynx::tasm::TemplateData>(value, read_only_value,
                                                 processor_name);
  if (template_data) {
    template_data->SetPlatformData(
        std::make_unique<lynx::tasm::PlatformDataAndroid>(
            lynx::base::android::ScopedGlobalJavaRef<jobject>(
                env, android_template_data)));
  }

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateDataByParsedData(template_data,
                                                            is_reuse_engine);
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateMetaData(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                    jlong dataPtr, jstring processorName, jboolean readOnly,
                    jobject templateData, jlong globalPropsPtr) {
  std::shared_ptr<lynx::tasm::TemplateData> updated_data = nullptr;
  if (dataPtr != 0) {
    std::string processor_name =
        JNIConvertHelper::ConvertToString(env, processorName);
    const auto& value = *(reinterpret_cast<Value*>(dataPtr));
    updated_data = std::make_shared<lynx::tasm::TemplateData>(value, readOnly,
                                                              processor_name);
  }
  if (updated_data) {
    updated_data->SetPlatformData(
        std::make_unique<lynx::tasm::PlatformDataAndroid>(
            lynx::base::android::ScopedGlobalJavaRef<jobject>(env,
                                                              templateData)));
  }

  auto updated_global_props =
      globalPropsPtr ? *(reinterpret_cast<Value*>(globalPropsPtr)) : Value();

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<lynx::base::AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateMetaData(updated_data,
                                                    updated_global_props);
  TryFreeLifecycle(lifecycle_ptr);
}

void ResetDataByPreParsedData(JNIEnv* env, jclass jcaller, jlong ptr,
                              jlong lifecycle, jlong data_ptr,
                              jstring j_processor_name, jboolean read_only,
                              jobject android_template_data) {
  // TODO(songshourui.null): add a method to get template_data with
  // android_template_data
  const auto& value =
      data_ptr ? *(reinterpret_cast<Value*>(data_ptr)) : Value();
  std::string processor_name =
      JNIConvertHelper::ConvertToString(env, j_processor_name);

  std::shared_ptr<lynx::tasm::TemplateData> template_data =
      std::make_shared<lynx::tasm::TemplateData>(value, read_only,
                                                 processor_name);
  if (template_data) {
    template_data->SetPlatformData(
        std::make_unique<lynx::tasm::PlatformDataAndroid>(
            lynx::base::android::ScopedGlobalJavaRef<jobject>(
                env, android_template_data)));
  }

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ResetDataByParsedData(template_data);
  TryFreeLifecycle(lifecycle_ptr);
}

void ReloadTemplate(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                    jlong j_data_ptr, jlong j_props_ptr,
                    jstring j_data_processor_name, jboolean j_data_readonly,
                    jobject j_global_props, jobject android_template_data,
                    jobject j_timing_option) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ResetTimingBeforeReload();
  auto pipeline_options =
      ProcessLoadTemplateTimingOption(env, ptr, j_timing_option, 0);
  pipeline_options->is_reload_template = true;
  /*
   * Null j global props -> Nil Value;
   * Empty j global props -> Table Value;
   */
  if (j_global_props == nullptr) {
    reinterpret_cast<LynxShell*>(ptr)->ReloadTemplate(
        ConvertToTemplateData(env, j_data_ptr, j_data_readonly,
                              j_data_processor_name, android_template_data),
        pipeline_options);
  } else {
    Value* prop_value = reinterpret_cast<Value*>(j_props_ptr);
    reinterpret_cast<LynxShell*>(ptr)->ReloadTemplate(
        ConvertToTemplateData(env, j_data_ptr, j_data_readonly,
                              j_data_processor_name, android_template_data),
        pipeline_options,
        prop_value ? *prop_value : Value(lynx::lepus::Dictionary::Create()));
  }
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateConfig(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                  jobject j_config, jint length) {
  Value config = ConvertJavaData(env, j_config, length);
  if (!config.IsNil()) {
    AtomicLifecycle* lifecycle_ptr =
        reinterpret_cast<AtomicLifecycle*>(lifecycle);
    if (!TryLockLifecycle(lifecycle_ptr)) {
      return;
    }
    reinterpret_cast<LynxShell*>(ptr)->UpdateConfig(config);
    TryFreeLifecycle(lifecycle_ptr);
  }
}

void UpdateGlobalProps(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jlong j_props) {
  auto* props = reinterpret_cast<Value*>(j_props);

  if (props != nullptr && !props->IsNil()) {
    AtomicLifecycle* lifecycle_ptr =
        reinterpret_cast<AtomicLifecycle*>(lifecycle);
    if (!TryLockLifecycle(lifecycle_ptr)) {
      return;
    }
    reinterpret_cast<LynxShell*>(ptr)->UpdateGlobalProps(*props);
    TryFreeLifecycle(lifecycle_ptr);
  }
}

void UpdateViewport(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                    jint width, jint width_mode, jint height, jint height_mode,
                    jfloat scale, jlong ui_delegate_ptr, jboolean need_layout) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  if (ui_delegate->UsesLogicalPixels()) {
    reinterpret_cast<LynxShell*>(ptr)->UpdateViewport(
        width / scale, width_mode, height / scale, height_mode, need_layout);
  } else {
    reinterpret_cast<LynxShell*>(ptr)->UpdateViewport(width, width_mode, height,
                                                      height_mode, need_layout);
  }
  TryFreeLifecycle(lifecycle_ptr);
}

void SetSessionStorageItem(JNIEnv* env, jclass jcaller, jlong ptr,
                           jlong lifecycle, jstring key, jlong value,
                           jboolean readonly) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  std::string shared_key =
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key);
  const auto& shared_data =
      value ? *(reinterpret_cast<Value*>(value)) : Value();
  reinterpret_cast<lynx::shell::LynxShell*>(ptr)->SetSessionStorageItem(
      std::move(shared_key),
      std::make_shared<lynx::tasm::TemplateData>(shared_data, readonly));
  TryFreeLifecycle(lifecycle_ptr);
}

void GetSessionStorageItem(JNIEnv* env, jclass jcaller, jlong ptr,
                           jlong lifecycle, jstring key, jobject callback) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto shared_key =
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key);
  auto platform_callback =
      std::make_unique<lynx::shell::PlatformCallBackAndroid>(env, callback);
  reinterpret_cast<lynx::shell::LynxShell*>(ptr)->GetSessionStorageItem(
      std::move(shared_key), std::move(platform_callback));
  TryFreeLifecycle(lifecycle_ptr);
}

jdouble SubscribeSessionStorage(JNIEnv* env, jclass jcaller, jlong ptr,
                                jlong lifecycle, jstring key,
                                jobject callBack) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return -1;
  }
  std::string shared_key =
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key);
  auto platform_callback =
      std::make_unique<lynx::shell::PlatformCallBackAndroid>(env, callBack);
  auto id =
      reinterpret_cast<lynx::shell::LynxShell*>(ptr)->SubscribeSessionStorage(
          std::move(shared_key), std::move(platform_callback));
  TryFreeLifecycle(lifecycle_ptr);
  return id;
}

void UnsubscribeSessionStorage(JNIEnv* env, jclass jcaller, jlong ptr,
                               jlong lifecycle, jstring key, jdouble id) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  std::string shared_key =
      lynx::base::android::JNIConvertHelper::ConvertToString(env, key);
  reinterpret_cast<lynx::shell::LynxShell*>(ptr)->UnSubscribeSessionStorage(
      std::move(shared_key), id);
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateScreenMetrics(JNIEnv* env, jclass jcaller, jlong ptr,
                         jlong lifecycle, jint width, jint height, jfloat scale,
                         jlong ui_delegate_ptr) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* ui_delegate =
      reinterpret_cast<lynx::tasm::UIDelegate*>(ui_delegate_ptr);
  if (ui_delegate->UsesLogicalPixels()) {
    reinterpret_cast<LynxShell*>(ptr)->UpdateScreenMetrics(
        width / scale, height / scale, scale);
  } else {
    reinterpret_cast<LynxShell*>(ptr)->UpdateScreenMetrics(width, height,
                                                           scale);
  }
  TryFreeLifecycle(lifecycle_ptr);
}

void SetFontScale(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                  jfloat scale) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SetFontScale(scale);
  TryFreeLifecycle(lifecycle_ptr);
}

void SetPlatformConfig(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jstring platform_config) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SetPlatformConfig(
      JNIConvertHelper::ConvertToString(env, platform_config));
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateFontScale(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                     jfloat scale) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateFontScale(scale);
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateColorScheme(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jint scheme, jboolean use_act_lite) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateColorScheme(
      scheme, static_cast<bool>(use_act_lite));
  TryFreeLifecycle(lifecycle_ptr);
}

void SyncFetchLayoutResult(JNIEnv* env, jclass jcaller, jlong ptr,
                           jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SyncFetchLayoutResult();
  TryFreeLifecycle(lifecycle_ptr);
}

void SendTouchEvent(JNIEnv* env, jclass jcaller, jlong ptr, jstring name,
                    jint tag, jfloat client_x, jfloat client_y, jfloat page_x,
                    jfloat page_y, jfloat view_x, jfloat view_y) {
  reinterpret_cast<LynxShell*>(ptr)->SendTouchEvent(
      JNIConvertHelper::ConvertToString(env, name), tag, view_x, view_y,
      client_x, client_y, page_x, page_y);
}

void SendCustomEvent(JNIEnv* env, jclass jcaller, jlong ptr, jstring name,
                     jint tag, jobject params, jint length,
                     jstring params_name) {
  reinterpret_cast<LynxShell*>(ptr)->SendCustomEvent(
      JNIConvertHelper::ConvertToString(env, name), tag,
      ConvertJavaData(env, params, length),
      JNIConvertHelper::ConvertToString(env, params_name));
}

void SendGestureEvent(JNIEnv* env, jobject jcaller, jlong ptr, jstring name,
                      jint tag, jint gesture_id, jobject params, jint length) {
  // Convert the Java objects and invoke the SendGestureEvent method.
  reinterpret_cast<LynxShell*>(ptr)->SendGestureEvent(
      tag, gesture_id, JNIConvertHelper::ConvertToString(env, name),
      ConvertJavaData(env, params, length));
}

void SendSsrGlobalEvent(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                        jstring name, jobject buffer, jint length) {
  std::string event_name = JNIConvertHelper::ConvertToString(env, name);
  Value params = ConvertJavaData(env, buffer, length);
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SendSsrGlobalEvent(event_name, params);
  TryFreeLifecycle(lifecycle_ptr);
}

jboolean MayHaveMTSGlobalEventListener(JNIEnv* env, jclass jcaller, jlong ptr,
                                       jlong lifecycle, jstring name) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return false;
  }
  const bool may_have_listener =
      reinterpret_cast<LynxShell*>(ptr)->MayHaveMTSGlobalEventListener(
          JNIConvertHelper::ConvertToString(env, name));
  TryFreeLifecycle(lifecycle_ptr);
  return may_have_listener;
}

void SendGlobalEventToMTS(JNIEnv* env, jclass jcaller, jlong ptr,
                          jlong lifecycle, jstring name, jobject buffer,
                          jint length) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  // Keep the encoded snapshot alive until the engine checks for a listener.
  reinterpret_cast<LynxShell*>(ptr)->SendGlobalEventToMTS(
      JNIConvertHelper::ConvertToString(env, name),
      [buffer = ScopedGlobalJavaRef<jobject>(env, buffer), length]() {
        return ConvertJavaData(AttachCurrentThread(), buffer.Get(), length);
      });
  TryFreeLifecycle(lifecycle_ptr);
}

void SendGlobalEventToLepus(JNIEnv* env, jclass jcaller, jlong ptr,
                            jlong lifecycle, jstring name, jobject buffer,
                            jint length) {
  std::string event_name = JNIConvertHelper::ConvertToString(env, name);
  Value params = ConvertJavaData(env, buffer, length);
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->SendGlobalEventToLepus(event_name, params);
  TryFreeLifecycle(lifecycle_ptr);
}

void TriggerEventBus(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                     jstring name, jobject buffer, jint length) {
  std::string event_name = JNIConvertHelper::ConvertToString(env, name);
  Value params = ConvertJavaData(env, buffer, length);
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->TriggerEventBus(event_name, params);
  TryFreeLifecycle(lifecycle_ptr);
}

void GetDataAsync(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                  jobject callback) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto data = reinterpret_cast<LynxShell*>(ptr)->GetCurrentData();
  TryFreeLifecycle(lifecycle_ptr);
  if (data != nullptr) {
    lynx::tasm::LepusEncoder encoder;
    std::vector<int8_t> encoded_data = encoder.EncodeMessage(*data);
    if (!encoded_data.empty()) {
      Java_LynxJNI_getDataBack(
          env,
          env->NewDirectByteBuffer(encoded_data.data(), encoded_data.size()),
          callback);
    }
  }
}

jobject GetPageDataByKey(JNIEnv* env, jclass jcaller, jlong ptr,
                         jlong lifecycle, jobjectArray keys) {
  auto keys_vec =
      JNIConvertHelper::ConvertJavaStringArrayToStringVector(env, keys);
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return nullptr;
  }
  auto data =
      reinterpret_cast<LynxShell*>(ptr)->GetPageDataByKey(std::move(keys_vec));
  TryFreeLifecycle(lifecycle_ptr);

  lynx::tasm::LepusEncoder encoder;
  std::vector<int8_t> encoded_data = encoder.EncodeMessage(data);
  if (!encoded_data.empty()) {
    auto buffer =
        env->NewDirectByteBuffer(encoded_data.data(), encoded_data.size());
    auto result_from_java = Java_LynxJNI_decodeByteBuffer(env, buffer);
    return env->NewLocalRef(result_from_java.Get());  // NOLINT
  }
  return nullptr;
}

jobject GetAllJsSource(JNIEnv* env, jclass jcaller, jlong ptr,
                       jlong lifecycle) {
  JavaOnlyMap jni_map;
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return env->NewLocalRef(jni_map.jni_object());  // NOLINT
  }
  for (const auto& item : reinterpret_cast<LynxShell*>(ptr)->GetAllJsSource()) {
    jni_map.PushString(item.first, item.second);
  }
  TryFreeLifecycle(lifecycle_ptr);
  return env->NewLocalRef(jni_map.jni_object());  // NOLINT
}

void TakeHeapSnapshot(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                      jbyteArray output_path, jobject callback, jstring type) {
  std::string native_output_path =
      JNIConvertHelper::ConvertToString(env, output_path);
  lynx::runtime::HeapSnapshotCallback completion =
      [callback = ScopedGlobalJavaRef<jobject>(env, callback)](
          const char* error) mutable {
        DispatchHeapSnapshotResult(callback, error);
      };
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (ptr == 0 || !TryLockLifecycle(lifecycle_ptr)) {
    lynx::runtime::HeapSnapshotRequest(std::move(native_output_path),
                                       std::move(completion))
        .Fail("View destroyed");
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->TakeHeapSnapshot(
      std::move(native_output_path), std::move(completion),
      JNIConvertHelper::ConvertToString(env, type));
  TryFreeLifecycle(lifecycle_ptr);
}

void TakeBtsResidualHeapSnapshot(JNIEnv* env, jclass jcaller,
                                 jbyteArray output_path, jobject callback,
                                 jint instance_id) {
  lynx::tasm::performance::GlobalMemoryMonitor::GetInstance()
      .TakeBtsResidualHeapSnapshot(
          JNIConvertHelper::ConvertToString(env, output_path),
          [callback = ScopedGlobalJavaRef<jobject>(env, callback)](
              const char* error) mutable {
            DispatchHeapSnapshotResult(callback, error);
          },
          instance_id);
}

void RenderChild(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                 jint tag, jint index, jlong operation_id) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->RenderListChild(
      tag, static_cast<uint32_t>(index), operation_id);
  TryFreeLifecycle(lifecycle_ptr);
}

void UpdateChild(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                 jint tag, jint sign, jint index, jlong operation_id) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateListChild(
      tag, static_cast<uint32_t>(sign), static_cast<uint32_t>(index),
      operation_id);
  TryFreeLifecycle(lifecycle_ptr);
}

void RemoveChild(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                 jint tag, jint sign) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->RemoveListChild(
      tag, static_cast<uint32_t>(sign));
  TryFreeLifecycle(lifecycle_ptr);
}

jint ObtainChild(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                 jint tag, jint index, jlong operation_id,
                 jboolean enable_reuse_notification) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return -1;
  }
  jint ret = reinterpret_cast<LynxShell*>(ptr)->ObtainListChild(
      tag, static_cast<uint32_t>(index), operation_id,
      enable_reuse_notification);
  TryFreeLifecycle(lifecycle_ptr);
  return ret;
}

void ObtainChildAsync(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                      jint tag, jint index, jlong operation_id) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->LoadListNode(static_cast<uint32_t>(tag),
                                                  static_cast<uint32_t>(index),
                                                  operation_id, true);
  TryFreeLifecycle(lifecycle_ptr);
}

void RecycleChild(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                  jint tag, jint sign) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->RecycleListChild(
      tag, static_cast<uint32_t>(sign));
  TryFreeLifecycle(lifecycle_ptr);
}

void RecycleChildAsync(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jint tag, jint sign) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->EnqueueListNode(
      static_cast<uint32_t>(tag), static_cast<uint32_t>(sign));
  TryFreeLifecycle(lifecycle_ptr);
}

void ScrollByListContainer(JNIEnv* env, jclass jcaller, jlong ptr,
                           jlong lifecycle, jint sign, jfloat dx, jfloat dy,
                           jfloat originalX, jfloat originalY) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ScrollByListContainer(
      sign, dx, dy, originalX, originalY);
  TryFreeLifecycle(lifecycle_ptr);
}

void ScrollToPosition(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                      jint sign, jint position, jfloat offset, jint align,
                      jboolean smooth) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ScrollToPosition(sign, position, offset,
                                                      align, smooth);
  TryFreeLifecycle(lifecycle_ptr);
}

void ScrollStopped(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                   jint sign) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->ScrollStopped(sign);
  TryFreeLifecycle(lifecycle_ptr);
}

jlong GetListEngineProxy(JNIEnv* env, jclass jcaller, jlong ptr,
                         jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return 0;
  }
  auto shell = reinterpret_cast<lynx::shell::LynxShell*>(ptr);
  auto engine_proxy = shell->GetListEngineProxy();
  TryFreeLifecycle(lifecycle_ptr);
  if (!engine_proxy) {
    return 0;
  }
  return reinterpret_cast<jlong>(engine_proxy.get());
};

jobject GetListPlatformInfo(JNIEnv* env, jclass jcaller, jlong ptr,
                            jlong lifecycle, jint tag) {
  JavaOnlyMap jni_map;
  auto assembler = [&jni_map](auto* node) {
    jni_map.PushBoolean("diffable", node->Diffable());
    jni_map.PushBoolean("newarch", node->NewArch());
    AddToJavaMap(jni_map, "viewTypes", node->component_info());
    AddToJavaMap(jni_map, "fullspan", node->fullspan());
    AddToJavaMap(jni_map, "stickyTop", node->sticky_top());
    AddToJavaMap(jni_map, "stickyBottom", node->sticky_bottom());
    AddToJavaMap(jni_map, "estimatedHeight", node->estimated_height());
    AddToJavaMap(jni_map, "estimatedHeightPx", node->estimated_height_px());
    AddToJavaMap(jni_map, "itemkeys", node->item_keys());

    JavaOnlyMap diff_result;
    AddToJavaMap(diff_result, "insertions", node->DiffResult().insertions_);
    AddToJavaMap(diff_result, "removals", node->DiffResult().removals_);
    AddToJavaMap(diff_result, "updateFrom", node->DiffResult().update_from_);
    AddToJavaMap(diff_result, "updateTo", node->DiffResult().update_to_);
    AddToJavaMap(diff_result, "moveFrom", node->DiffResult().move_from_);
    AddToJavaMap(diff_result, "moveTo", node->DiffResult().move_to_);
    jni_map.PushMap("diffResult", &diff_result);
  };

  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return nullptr;
  }
  reinterpret_cast<LynxShell*>(ptr)->AssembleListPlatformInfo(
      tag, std::move(assembler));
  TryFreeLifecycle(lifecycle_ptr);
  return env->NewLocalRef(jni_map.jni_object());  // NOLINT
}

void UpdateI18nResource(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                        jstring key, jstring data, jint) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->UpdateI18nResource(
      JNIConvertHelper::ConvertToString(env, key),
      JNIConvertHelper::ConvertToString(env, data));
  TryFreeLifecycle(lifecycle_ptr);
}

void MarkDirty(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->MarkDirty();
  TryFreeLifecycle(lifecycle_ptr);
}

void Flush(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  reinterpret_cast<LynxShell*>(ptr)->Flush();
  TryFreeLifecycle(lifecycle_ptr);
}

void GetLynxElementRoot(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                        jobject callback) {
  auto platform_callback =
      std::make_unique<lynx::shell::PlatformCallBackStrongRefAndroid>(env,
                                                                      callback);
  if (ptr == 0) {
    LOGW("GetLynxElementRoot failed since native render is null.");
    platform_callback->InvokeWithValue(
        lynx::lepus::Value(static_cast<int32_t>(lynx::tasm::kInvalidImplId)));
    return;
  }

  auto* lifecycle_ptr = reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    LOGW("GetLynxElementRoot failed since native lifecycle is terminated.");
    platform_callback->InvokeWithValue(
        lynx::lepus::Value(static_cast<int32_t>(lynx::tasm::kInvalidImplId)));
    return;
  }

  reinterpret_cast<LynxShell*>(ptr)->GetLynxElementRootSignAsync(
      std::move(platform_callback));
  TryFreeLifecycle(lifecycle_ptr);
}

void LynxElementToJSONString(JNIEnv* env, jclass jcaller, jlong ptr,
                             jlong lifecycle, jint sign, jobject callback) {
  auto platform_callback =
      std::make_unique<lynx::shell::PlatformCallBackStrongRefAndroid>(env,
                                                                      callback);
  if (ptr == 0 || sign == static_cast<jint>(lynx::tasm::kInvalidImplId)) {
    LOGW("LynxElementToJSONString failed since native render or sign is null.");
    platform_callback->InvokeWithValue(lynx::lepus::Value(""));
    return;
  }

  auto* lifecycle_ptr = reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    LOGW(
        "LynxElementToJSONString failed since native lifecycle is terminated.");
    platform_callback->InvokeWithValue(lynx::lepus::Value(""));
    return;
  }

  reinterpret_cast<LynxShell*>(ptr)->GetLynxElementTreeAsJSONStringAsync(
      sign, std::move(platform_callback));
  TryFreeLifecycle(lifecycle_ptr);
}

void SyncPackageExternalPath(JNIEnv* env, jclass jcaller, jlong ptr,
                             jstring path) {
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  lynx::tasm::TemplateAssembler* tasm =
      shell->GetEngineActor()->Impl()->GetTasm();
  tasm->SyncAndroidPackageExternalPath(
      JNIConvertHelper::ConvertToString(env, path));
}

void SetEnableBytecode(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                       jboolean enable, jstring url) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->SetEnableBytecode(enable, JNIConvertHelper::ConvertToString(env, url));
  TryFreeLifecycle(lifecycle_ptr);
}

void DispatchMessageEvent(JNIEnv* env, jclass jcaller, jlong ptr,
                          jlong lifecycle, jobject event) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->DispatchMessageEvent(lynx::tasm::android::EventConverterAndroid::
                                  ConvertJavaOnlyMapToMessageEvent(env, event));
  TryFreeLifecycle(lifecycle_ptr);
}

void SetTiming(JNIEnv* env, jobject jcaller, jlong ptr, jlong lifecycle,
               jlong usTimestamp, jstring timingKey, jstring updateFlag) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->SetTiming(usTimestamp,
                   JNIConvertHelper::ConvertToString(env, timingKey),
                   JNIConvertHelper::ConvertToString(env, updateFlag));
  TryFreeLifecycle(lifecycle_ptr);
}

void SetSSRTimingData(JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle,
                      jstring url, jlong dataSize) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->SetSSRTimingData(JNIConvertHelper::ConvertToString(env, url),
                          dataSize);
  TryFreeLifecycle(lifecycle_ptr);
}

jobject GetAllTimingInfo(JNIEnv* env, jclass jcaller, jlong ptr,
                         jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    JavaOnlyMap jni_map;
    return env->NewLocalRef(jni_map.jni_object());  // NOLINT
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  auto all_timing =
      lynx::tasm::android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(
          shell->GetAllTimingInfo());
  TryFreeLifecycle(lifecycle_ptr);
  return env->NewLocalRef(all_timing.jni_object());  // NOLINT
}

void ClearPipelineTimingInfo(JNIEnv* env, jclass jcaller, jlong ptr,
                             jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->ClearPipelineTimingInfo();
  TryFreeLifecycle(lifecycle_ptr);
}

void SetLongTaskMonitorDisabled(JNIEnv* env, jclass jcaller, jlong ptr,
                                jlong lifecycle, jboolean disabled) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);

  auto options = shell->GetPageOptions();
  options.SetLongTaskMonitorDisabled(disabled);
  shell->SetPageOptions(options);
  TryFreeLifecycle(lifecycle_ptr);
}

void AttachEngineToUIThread(JNIEnv* env, jclass jcaller, jlong ptr,
                            jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->AttachEngineToUIThread();

  TryFreeLifecycle(lifecycle_ptr);
}

void DetachEngineFromUIThread(JNIEnv* env, jclass jcaller, jlong ptr,
                              jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->DetachEngineFromUIThread();

  TryFreeLifecycle(lifecycle_ptr);
}

void SetExtensionDelegate(JNIEnv* env, jclass jcaller, jlong ptr,
                          jlong lifecycle, jlong delegate_ptr) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  auto* extension_delegate =
      reinterpret_cast<lynx::pub::LynxExtensionDelegate*>(delegate_ptr);
  extension_delegate->SetRuntimeActor(shell->GetRuntimeActor());
  TryFreeLifecycle(lifecycle_ptr);
}

void SetContextHasAttached(JNIEnv* env, jclass jcaller, jlong ptr,
                           jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->SetContextHasAttached();
  TryFreeLifecycle(lifecycle_ptr);
}

void ReattachLynxEngineWrapper(JNIEnv* env, jclass jcaller, jlong ptr,
                               jlong lifecycle, jlong engine_ptr,
                               jlong proxy_ptr) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  auto* engine_wrapper =
      reinterpret_cast<lynx::shell::LynxEngineWrapper*>(engine_ptr);
  shell->ReattachLynxEngineWrapper(engine_wrapper);
  if (proxy_ptr != 0) {
    lynx::shell::LynxEngineProxyAndroid* engine_proxy =
        reinterpret_cast<lynx::shell::LynxEngineProxyAndroid*>(proxy_ptr);
    engine_proxy->ResetActor(shell->GetEngineActor());
  }
  TryFreeLifecycle(lifecycle_ptr);
}

void DetachLynxEngineWrapper(JNIEnv* env, jclass jcaller, jlong ptr,
                             jlong lifecycle) {
  AtomicLifecycle* lifecycle_ptr =
      reinterpret_cast<AtomicLifecycle*>(lifecycle);
  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }
  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->PrepareEngineHandoff();
  TryFreeLifecycle(lifecycle_ptr);
}

void EnforceRelayoutOnCurrentThreadWithUpdatedViewport(
    JNIEnv* env, jclass jcaller, jlong ptr, jlong lifecycle, jint width,
    jint width_mode, jint height, jint height_mode) {
  auto* lifecycle_ptr = reinterpret_cast<AtomicLifecycle*>(lifecycle);

  if (!TryLockLifecycle(lifecycle_ptr)) {
    return;
  }

  auto* shell = reinterpret_cast<LynxShell*>(ptr);
  shell->LayoutImmediatelyWithUpdatedViewport(
      static_cast<float>(width), static_cast<int32_t>(width_mode),
      static_cast<float>(height), static_cast<int32_t>(height_mode));

  TryFreeLifecycle(lifecycle_ptr);
}

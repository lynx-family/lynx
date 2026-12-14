// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_template_renderer.h"

#include <js_native_api.h>

#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "base/include/fml/platform/harmony/message_loop_harmony.h"
#include "base/include/log/logging.h"
#include "base/include/memory/memory_pressure_level.h"
#include "base/include/no_destructor.h"
#include "base/include/notification_center.h"
#include "base/include/platform/harmony/harmony_vsync_manager.h"
#include "base/include/platform/harmony/napi_util.h"
#include "base/include/value/table.h"
#include "base/trace/native/platform/harmony/trace_controller_delegate_harmony.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/napi_convert_helper.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/public/page_options.h"
#include "core/renderer/data/harmony/template_data_harmony.h"
#include "core/renderer/dom/harmony/lynx_template_bundle_harmony.h"
#include "core/renderer/ui_wrapper/painting/harmony/ui_delegate_harmony.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/renderer/utils/base/event_converter.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/bytecode/harmony/js_cache_manager_harmony.h"
#include "core/services/performance/harmony/performance_controller_harmony.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/shell/common/platform_call_back.h"
#include "core/shell/event_tracker_proxy_impl.h"
#include "core/shell/harmony/native_facade_harmony.h"
#include "core/shell/harmony/platform_call_back_harmony.h"
#include "core/shell/harmony/tasm_platform_invoker_harmony.h"
#include "core/shell/host_script/runtime/process_runtime_init.h"
#include "core/shell/lynx_engine_proxy_impl.h"
#include "core/shell/lynx_entity_id_generator.h"
#include "core/shell/lynx_layout_proxy_impl.h"
#include "core/shell/lynx_shell.h"
#include "core/shell/lynx_shell_builder.h"
#include "core/shell/perf_controller_proxy_impl.h"
#include "core/shell/runtime/bts/lynx_bts_runtime_proxy_impl.h"
#include "core/shell/runtime/common/module_delegate_impl.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/base/base_trace_backend.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_white_board_harmony.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/emoji_resource_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_new_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"
#include "platform/harmony/lynx_jsvm_initializer/src/main/cpp/jsvm_initializer.h"

#if ENABLE_TESTBENCH_REPLAY
#include "core/services/replay/testbench_utils_embedder.h"
#endif

namespace lynx {
namespace harmony {

namespace {

// Check napi_unwrap object, print error message if failed.
// Do not throw if failed because we have not defined the exceptions for js api.
bool CheckNapiUnwrapObject(napi_status status, void* obj, const char* message) {
  if (status != napi_ok) {
    LOGE("napi unwrap status error: " << base::NapiUtil::StatusToString(status)
                                      << ", " << message);
    return false;
  }
  if (!obj) {
    LOGE("napi unwrap object is null: " << message);
    return false;
  }
  return true;
}

bool IsNapiFunction(napi_env env, napi_value value) {
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  return type == napi_function;
}

void ReportDataConversionError(LynxTemplateRenderer* renderer,
                               const std::string& message) {
  if (message.empty()) {
    return;
  }
  renderer->OnErrorOccurred(static_cast<int>(base::LynxErrorLevel::Error),
                            error::E_DATA_FLOW_UPDATE_EXCEPTION, message,
                            "Remove cycles or reduce data nesting.", {}, false,
                            "");
}

runtime::HeapSnapshotCallback CreateHeapSnapshotCallback(napi_env env,
                                                         napi_value callback) {
  if (!callback || !IsNapiFunction(env, callback)) {
    napi_throw_type_error(env, nullptr, "Invalid snapshot callback");
    return {};
  }
  napi_value name = nullptr;
  napi_create_string_utf8(env, "LynxHeapSnapshot", NAPI_AUTO_LENGTH, &name);
  napi_threadsafe_function function = nullptr;
  auto status = napi_create_threadsafe_function(
      env, callback, nullptr, name, 0, 1, nullptr, nullptr, nullptr,
      [](napi_env env, napi_value callback, void*, void* data) {
        const auto* error = static_cast<const char*>(data);
        // NAPI may drain queued data after env teardown without calling JS.
        if (!env || !callback) return;
        napi_value receiver = nullptr;
        napi_get_undefined(env, &receiver);
        napi_value arg = receiver;
        if (error) {
          napi_create_string_utf8(env, error, NAPI_AUTO_LENGTH, &arg);
        }
        napi_call_function(env, receiver, callback, 1, &arg, nullptr);
      },
      &function);
  if (status != napi_ok) {
    napi_throw_error(env, nullptr, "Snapshot callback creation failed");
    return {};
  }
  napi_unref_threadsafe_function(env, function);
  return [function](const char* error) {
    // Snapshot errors are static and can be passed directly across threads.
    auto status = napi_call_threadsafe_function(
        function, const_cast<char*>(error), napi_tsfn_nonblocking);
    if (status != napi_closing) {
      napi_release_threadsafe_function(function, napi_tsfn_release);
    }
  };
}

#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
struct MemoryTraceTrimCallback {
  napi_env env = nullptr;
  napi_ref function = nullptr;
};

// Accessed only on the UI thread, including the env cleanup hook.
MemoryTraceTrimCallback& GetMemoryTraceTrimCallback() {
  static MemoryTraceTrimCallback callback;
  return callback;
}

void RegisterMemoryTraceTrimCallback(napi_env env, napi_value function) {
  auto& callback = GetMemoryTraceTrimCallback();
  if (napi_create_reference(env, function, 1, &callback.function) != napi_ok) {
    return;
  }
  callback.env = env;

  if (napi_add_env_cleanup_hook(
          env,
          [](void* data) {
            // NAPI releases the reference with the env. Queued tasks read this
            // state on the UI thread instead of retaining an expired env.
            *static_cast<MemoryTraceTrimCallback*>(data) = {};
          },
          &callback) != napi_ok) {
    napi_delete_reference(env, callback.function);
    callback = {};
  }
}
#endif

void PrepareEnvWidthScreenSize(int width, int height, float density,
                               float ratio, float display_density) {
  tasm::Config::InitializeVersion("1.0");
  tasm::Config::InitPixelValues(width * ratio, height * ratio, display_density);
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_TOP_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_BOTTOM_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_LEFT_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_RIGHT_ = 0;
}

}  // namespace

LynxTemplateRenderer::LynxTemplateRenderer(napi_env env, napi_value js_this,
                                           double display_density)
    : env_(env),
      display_density_(display_density),
      weak_flag_(std::make_shared<WeakFlag>(this)) {
  napi_create_reference(env, js_this, 0, &template_renderer_ref_);
}

LynxTemplateRenderer::~LynxTemplateRenderer() {
  LOGI("~TemplateRenderer");
  int32_t instance_id = GetInstanceId();
  if (weak_flag_) {
    weak_flag_->renderer.store(nullptr, std::memory_order_release);
  }
  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    inspector_owner_.store(nullptr, std::memory_order_release);
  }
  if (auto lynx_context = lynx_context_.lock()) {
    lynx_context->SetConsoleMessageCallback(nullptr);
    lynx_context->SetInvokeCDPFromSDKCallback(nullptr);
  }
  if (resource_loader_) {
    static_cast<LynxResourceLoaderHarmony*>(resource_loader_.get())
        ->DeleteRef();
  }
  if (auto runtime_loader = runtime_resource_loader_.lock()) {
    runtime_loader->SetLynxContext(env_, nullptr);
  }
  for (auto& it : session_storage_callback_refs_) {
    napi_delete_reference(env_, it.second);
  }
  session_storage_callback_refs_.clear();
  if (shell_) {
    shell::UnregisterHostScriptView(shell_->GetLogContextSnapshot().view_id);
  }
  napi_delete_reference(env_, template_renderer_ref_);
  tasm::report::EventTracker::ClearCache(instance_id);
}

void LynxTemplateRenderer::SetUpLynxShell(
    napi_env env, tasm::UIDelegate* ui_delegate,
    const std::shared_ptr<LynxResourceLoaderHarmony>& resource_loader,
    float width, float height, bool is_host_renderer,
    tasm::performance::PerformanceControllerHarmonyJSWrapper*
        js_perf_controller_wrapper,
    int32_t thread_mode, std::string group_id, std::string js_group_thread_name,
    bool use_quickjs, bool enable_js_group_thread,
    std::vector<std::string> preload_js_paths, bool enable_bytecode,
    std::string bytecode_source_url, bool enable_js,
    std::unique_ptr<ModuleFactoryHarmony> jsbridge_module_factory,
    std::unique_ptr<ModuleFactoryHarmony> main_thread_module_factory,
    LynxRuntimeWrapper* runtime_wrapper, LynxWhiteBoard* white_board,
    bool enable_multi_async_thread, base::LynxEntityId view_id,
    int32_t embedded_mode, bool enable_new_share_group,
    bool enable_pending_js_task, bool debuggable, bool has_logic_executor) {
  ui_delegate_ = ui_delegate;
  resource_loader_ = resource_loader;
  is_host_renderer_ = is_host_renderer;
  // Reset can replace the delegate while the old context is still alive.
  lynx_context_.reset();
  napi_value devtool_param[1];
  devtool_param[0] =
      base::NapiUtil::CreatePtrArray(env, reinterpret_cast<uintptr_t>(this));
  base::NapiUtil::InvokeJsMethod(env, template_renderer_ref_, "prepareDevTool",
                                 1, devtool_param, nullptr);
  if (is_host_renderer_) {
    SyncInspectorOwnerToLynxContext();
    SyncWindowInfoToLynxContext();
  }

  float w = width / display_density_;
  float h = height / display_density_;

  // If the screen size is physical, density equals the device pixel ratio and
  // the ratio should be 1. If the screen size is a logical size, density equals
  // 1, the ratio should be device pixel ratio.
  const float density = ui_delegate->UsesLogicalPixels() ? 1 : display_density_;
  const float ratio = ui_delegate->UsesLogicalPixels() ? display_density_ : 1;
  PrepareEnvWidthScreenSize(w, h, density, ratio, display_density_);
  auto lynx_env_config = tasm::LynxEnvConfig(w, h, density, ratio);
  auto loader = std::make_shared<tasm::LazyBundleLoader>(resource_loader);

  shell::ShellOption shell_option;
  shell_option.js_group_thread_name_ =
      enable_js_group_thread ? js_group_thread_name : "";
  shell_option.enable_js_group_thread_ = enable_js_group_thread;
  shell_option.enable_js_ = enable_js;
  shell_option.enable_multi_tasm_thread_ = enable_multi_async_thread;
  shell_option.enable_multi_layout_thread_ = enable_multi_async_thread;
  shell_option.view_id_ = view_id;
  shell_option.instance_id_ =
      runtime_wrapper ? runtime_wrapper->RuntimeStandalone().GetRuntimeId()
                      : -1;
  auto mode = static_cast<tasm::EmbeddedMode>(embedded_mode);
  shell_option.page_options_.SetEmbeddedMode(mode);
  shell_option.page_options_.SetHasLogicExecutor(has_logic_executor);
  shell_option.page_options_.SetDebuggable(debuggable);
  auto lynx_context = GetHarmonyLynxContext();
  if (lynx_context != nullptr) {
    lynx_context->SetEmbeddedMode(mode);
  }

  std::unique_ptr<tasm::performance::PerformanceControllerPlatformImpl>
      performance_controller_platform;
  if (js_perf_controller_wrapper != nullptr) {
    performance_controller_platform =
        std::make_unique<tasm::performance::PerformanceControllerHarmony>(
            std::shared_ptr<
                tasm::performance::PerformanceControllerHarmonyJSWrapper>(
                js_perf_controller_wrapper));
  }

  auto invoker = std::make_unique<TasmPlatformInvokerHarmony>(
      weak_flag_->weak_from_this());
  auto* invoker_ptr = invoker.get();
  auto native_module_manager = std::make_unique<pub::LynxNativeModuleManager>();
  native_module_manager->SetModuleFactory(
      ui_delegate_->GetCustomModuleFactory());
  native_module_manager->SetPlatformModuleFactory(
      std::shared_ptr<runtime::NativeModuleFactory>(
          std::move(main_thread_module_factory)));
  if (shell_) {
    shell::UnregisterHostScriptView(shell_->GetLogContextSnapshot().view_id);
  }
  shell::RegisterHostScriptView(view_id);
  shell_.reset(
      shell::LynxShellBuilder()
          .SetNativeFacade(std::make_unique<NativeFacadeHarmony>(this))
          .SetUseInvokeUIMethodFunction(true)
          .SetPaintingContextPlatformImpl(ui_delegate_->CreatePaintingContext())
          .SetLynxEnvConfig(lynx_env_config)
          .SetEnableElementManagerVsyncMonitor(true)
          .SetEnableNewAnimator(is_host_renderer)
          .SetEnableNativeList(is_host_renderer ||
                               ui_delegate_->EnableNativeList())
          .SetLazyBundleLoader(loader)
          //.SetEnablePreUpdateData(enable_pre_update_data_)
          .SetLayoutContextPlatformImpl(ui_delegate_->CreateLayoutContext())
          .SetStrategy(
              static_cast<base::ThreadStrategyForRendering>(thread_mode))
          .SetPropBundleCreator(ui_delegate_->CreatePropBundleCreator())
          .SetShellOption(shell_option)
          .SetTasmPlatformInvoker(std::move(invoker))
          .SetPerformanceControllerPlatform(
              std::move(performance_controller_platform))
          .SetRuntimeActor(
              (runtime_wrapper != nullptr)
                  ? runtime_wrapper->RuntimeStandalone().GetRuntimeActor()
                  : nullptr)
          .SetRuntimeCreationContext((runtime_wrapper != nullptr)
                                         ? &runtime_wrapper->RuntimeStandalone()
                                                .GetCreationLogContext()
                                         : nullptr)
          .SetPerfControllerActor((runtime_wrapper != nullptr)
                                      ? runtime_wrapper->RuntimeStandalone()
                                            .GetPerfControllerActor()
                                      : nullptr)
          .SetNativeModuleManager(std::move(native_module_manager))
          .SetWhiteBoard(white_board ? white_board->GetWhiteBoard() : nullptr)
          .build());
  resource_loader->SetUITaskRunner(shell_->GetRunners()->GetUITaskRunner());
  if (lynx_context != nullptr) {
    if (auto painting_context = lynx_context->GetNativePaintingContext()) {
      painting_context->SetLynxEngineActorForPlatformContextRef(
          shell_->GetEngineActor());
    }
  }
  invoker_ptr->SetUITaskRunner(shell_->GetRunners()->GetUITaskRunner());

  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    auto* inspector_owner = inspector_owner_.load(std::memory_order_acquire);
    if (inspector_owner != nullptr) {
      inspector_owner->SetUITaskRunner(shell_->GetRunners()->GetUITaskRunner());
      inspector_owner->OnTemplateAssemblerCreated(
          reinterpret_cast<intptr_t>(shell_.get()));
    }
  }
  engine_proxy_ =
      std::make_shared<shell::LynxEngineProxyImpl>(shell_->GetEngineActor());
  runtime_proxy_.reset();
  if (enable_js) {
    if (runtime_wrapper) {
      auto module_manager = runtime_wrapper->GetModuleManager().lock();
      if (module_manager) {
        module_manager->SetModuleFactory(
            ui_delegate_->GetCustomModuleFactory());
      }
      runtime_wrapper->SetAttached(true);
      shell_->AttachRuntime();
      runtime_proxy_ = std::make_shared<shell::LynxBTSRuntimeProxyImpl>(
          shell_->GetRuntimeActor());
      if (module_manager) {
        module_manager->runtime_proxy = runtime_proxy_;
      }
    } else {
      // InitJSBridge
      auto module_manager = std::make_shared<runtime::js::LynxModuleManager>();
      module_manager->SetModuleFactory(ui_delegate_->GetCustomModuleFactory());
      module_manager->SetModuleFactory(std::move(jsbridge_module_factory));
      napi_value module_param[1];
      module_param[0] = base::NapiUtil::CreatePtrArray(
          env, reinterpret_cast<uintptr_t>(module_manager.get()));
      base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_,
                                     "initNativeSetModule", 1, module_param,
                                     nullptr);

      auto on_runtime_actor_created = [this, module_manager](auto& actor) {
        auto module_delegate = std::make_shared<shell::ModuleDelegateImpl>(
            shell_->GetRuntimeActor(), shell_->GetFacadeActor());
        module_manager->initBindingPtr(module_manager, module_delegate);
        runtime_proxy_ =
            std::make_shared<shell::LynxBTSRuntimeProxyImpl>(actor);
        module_manager->runtime_proxy = runtime_proxy_;
      };

      auto runtime_flags =
          shell::CalcRuntimeFlags(false, use_quickjs, enable_pending_js_task,
                                  enable_bytecode, enable_new_share_group);
      shell_->InitRuntime(group_id, resource_loader_, module_manager,
                          std::move(on_runtime_actor_created),
                          std::move(preload_js_paths), runtime_flags,
                          bytecode_source_url);
    }
  }

  perf_controller_proxy_ = std::make_shared<shell::PerfControllerProxyImpl>(
      shell_->GetPerfControllerActor());
  layout_proxy_ =
      std::make_shared<shell::LynxLayoutProxyImpl>(shell_->GetLayoutActor());
  ui_delegate_->OnLynxCreate(
      shell_->GetListEngineProxy(), engine_proxy_, runtime_proxy_,
      layout_proxy_, perf_controller_proxy_,
      std::make_shared<shell::EventTrackerProxyImpl>(), resource_loader,
      shell_->GetRunners()->GetUITaskRunner(),
      shell_->GetRunners()->GetLayoutTaskRunner(), shell_->GetInstanceId(),
      shell_->GetPageOptions().IsLayoutInElementModeOn());
  ui_delegate_->SetInstanceId(GetInstanceId());
  shell::OnHostScriptViewCreated();
}

void LynxTemplateRenderer::UpdateViewport(float width, int width_mode,
                                          float height, int height_mode) {
  if (shell_->IsDestroyed()) {
    return;
  }
  shell_->UpdateViewport(width, width_mode, height, height_mode, true);
}

void LynxTemplateRenderer::OnEnterForeground() {
  if (shell_->IsDestroyed()) {
    return;
  }
  shell_->OnEnterForeground();
}

void LynxTemplateRenderer::OnEnterBackground() {
  if (shell_->IsDestroyed()) {
    return;
  }
  shell_->OnEnterBackground();
}

void LynxTemplateRenderer::Pause() {
  if (shell_->IsDestroyed()) {
    return;
  }
  shell_->Pause();
}

void LynxTemplateRenderer::Resume() {
  if (shell_->IsDestroyed()) {
    return;
  }
  shell_->Resume();
}

void LynxTemplateRenderer::StartLynxRuntime() {
  if (!shell_ || shell_->IsDestroyed()) {
    return;
  }
  shell_->StartJsRuntime();
}

void LynxTemplateRenderer::UpdateScreenMetrics(float width, float height,
                                               float display_density) {
  if (shell_->IsDestroyed()) {
    return;
  }
  display_density_ = display_density;
  // The width/height is in pixels, convert to logical size if needed.
  if (ui_delegate_->UsesLogicalPixels()) {
    width = width / display_density_;
    height = height / display_density_;
  }
  float pixel_ratio =
      ui_delegate_->UsesLogicalPixels() ? display_density_ : 1.0f;
  ui_delegate_->OnUpdateScreenMetrics(width, height, pixel_ratio);
  shell_->UpdateScreenMetrics(width, height, pixel_ratio);
}

void LynxTemplateRenderer::SetWindowInfo(int32_t window_id,
                                         int32_t window_left_px,
                                         int32_t window_top_px) {
  window_id_ = window_id;
  window_left_px_ = window_left_px;
  window_top_px_ = window_top_px;
  SyncWindowInfoToLynxContext();
}

void LynxTemplateRenderer::MergeGlobalProps(lepus::Value global_props) {
  if (!global_props.IsTable()) {
    return;
  }
  if (global_props_.IsTable()) {
    tasm::ForEachLepusValue(
        global_props_,
        [&global_props](const lepus::Value& key, const lepus::Value& value) {
          if (!global_props.Table()->Contains(key.String())) {
            global_props.SetProperty(key.String(), value);
          }
        });
  }
  global_props_ = std::move(global_props);
}

void LynxTemplateRenderer::UpdateGlobalProps(lepus::Value value) {
  if (!value.IsTable()) {
    return;
  }
  MergeGlobalProps(std::move(value));
  shell_->UpdateGlobalProps(global_props_);
}

void LynxTemplateRenderer::UpdateMetaData(
    const std::shared_ptr<tasm::TemplateData>& data, lepus::Value global_props,
    shell::LynxUpdateMode update_mode) {
  MergeGlobalProps(std::move(global_props));
  shell_->UpdateMetaData(data, global_props_, update_mode);
}

void LynxTemplateRenderer::LoadTemplate(
    const std::string& url, std::vector<uint8_t> source,
    const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& template_data,
    bool enable_recycle_template_bundle) {
  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    auto* inspector_owner = inspector_owner_.load(std::memory_order_acquire);
    if (inspector_owner != nullptr) {
      inspector_owner->OnLoadTemplate(url, source, template_data);
      inspector_owner->OnLoaded(url);
    }
  }
  pipeline_options->enable_pre_painting = false;
  pipeline_options->enable_recycle_template_bundle =
      enable_recycle_template_bundle;
  shell_->LoadTemplate(url, source, pipeline_options, template_data);
}

void LynxTemplateRenderer::ReloadTemplate(
    const std::shared_ptr<tasm::TemplateData>& data,
    const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
    lepus::Value global_props) {
  auto lynx_context = GetHarmonyLynxContext();
  if (lynx_context && lynx_context->EnableExposureWhenReload()) {
    lynx_context->StopExposure(lepus::Value());
    lynx_context->ResumeExposure();
  }
  global_props_ = std::move(global_props);
  shell_->ReloadTemplate(data, pipeline_options, global_props_);
}

void LynxTemplateRenderer::LoadTemplateBundle(
    const std::string& url, const lynx::tasm::LynxTemplateBundle& bundle,
    const std::shared_ptr<lynx::tasm::PipelineOptions>& pipeline_options,
    const std::shared_ptr<lynx::tasm::TemplateData>& template_data,
    bool enable_dump_element_tree) {
  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    auto* inspector_owner = inspector_owner_.load(std::memory_order_acquire);
    if (inspector_owner != nullptr) {
      LOGI("LoadTemplateBundle, inspector_owner_ is not null, do OnLoaded");
      inspector_owner->OnLoaded(url);
    }
  }
  pipeline_options->enable_pre_painting = false;
  pipeline_options->enable_dump_element_tree = enable_dump_element_tree;
  shell_->LoadTemplateBundle(url, bundle, pipeline_options, template_data);
}

bool LynxTemplateRenderer::RegisterLazyBundle(
    const std::string& url, const lynx::tasm::LynxTemplateBundle& bundle) {
  if (!shell_) {
    return false;
  }
  shell_->RegisterLazyBundle(url, bundle);
  return true;
}

std::shared_ptr<tasm::PipelineOptions>
LynxTemplateRenderer::ProcessLoadTemplateTimingOption(
    napi_env env, napi_value arg, std::string pipeline_origin) {
  std::shared_ptr<tasm::PipelineOptions> pipeline_options =
      std::make_shared<tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = std::move(pipeline_origin);
  pipeline_options->need_timestamps = true;
  napi_valuetype type;
  napi_typeof(env, arg, &type);
  if (type != napi_object) {
    shell_->OnPipelineStart(pipeline_options->pipeline_id,
                            pipeline_options->pipeline_origin,
                            pipeline_options->pipeline_start_timestamp);
    return pipeline_options;
  }
  // Process TimingOption, generate PipelineOptions
  lepus::Value timing_option;
  /**
   * @see: performance/timing/TimingOption.ets
   * TimingOption: Record<string, string | <string, double>>
   * {
   * "pipelineOrigin": "loadBundle",
   * "timingStampMap": {
   *   "loadBundleStart": 1688308322318,
   *   "pipelineStart": 1688308322318,
   *   "verifyTasmStart": 1688308322318,
   *   "verifyTasmEnd": 1688308322318,
   *   "ffiStart": 1688308322318,
   *    ....
   *  },
   * }
   */
  timing_option = base::NapiConvertHelper::ConvertToLepusValue(env, arg);

  // 1. update `pipeline_origin` if exists.
  auto timing_pipeline_origin = timing_option.GetProperty(
      BASE_STATIC_STRING(tasm::timing::kPipelineOrigin));
  if (timing_pipeline_origin.IsString()) {
    pipeline_options->pipeline_origin = timing_pipeline_origin.StdString();
  }
  // 2. update `pipeline_start_timestamp` if exists.
  auto timestamp_map = timing_option.GetProperty(
      BASE_STATIC_STRING(tasm::timing::kTimestampMap));
  if (!timestamp_map.IsEmpty()) {
    auto timing_pipeline_origin = timestamp_map.GetProperty(
        BASE_STATIC_STRING(tasm::timing::kPipelineStart));
    if (timing_pipeline_origin.IsNumber()) {
      pipeline_options->pipeline_start_timestamp =
          static_cast<uint64_t>(timing_pipeline_origin.Number());
    }
  }
  // 3. start pipeline
  shell_->OnPipelineStart(pipeline_options->pipeline_id,
                          pipeline_options->pipeline_origin,
                          pipeline_options->pipeline_start_timestamp);
  // 4. set all timing
  tasm::ForEachLepusValue(timestamp_map, [this, &pipeline_options](
                                             const lepus::Value& timingKey,
                                             const lepus::Value& timingStamp) {
    this->shell_->SetTiming(static_cast<uint64_t>(timingStamp.Number()),
                            timingKey.StdString(),
                            pipeline_options->pipeline_id);
  });
  return pipeline_options;
}

void LynxTemplateRenderer::ResetTimingBeforeReload() const {
  shell_->ResetTimingBeforeReload();
}

lepus::Value LynxTemplateRenderer::GetAllTimingInfo() const {
  return shell_->GetAllTimingInfo();
}

int32_t LynxTemplateRenderer::GetInstanceId() const {
  return shell_->GetInstanceId();
}

bool LynxTemplateRenderer::ShouldSendEventToMainThread() const {
  return shell_ && !shell_->IsDestroyed() && should_send_event_to_main_thread_;
}

void LynxTemplateRenderer::UpdateFontScale(float font_scale) {
  shell_->UpdateFontScale(font_scale);
}

void LynxTemplateRenderer::UpdateColorScheme(int scheme) {
  shell_->UpdateColorScheme(scheme);
}

void LynxTemplateRenderer::SetEnableBytecode(bool enable,
                                             std::string source_url) {
  shell_->SetEnableBytecode(enable, std::move(source_url));
}

lepus::Value LynxTemplateRenderer::GetPageDataByKey(
    std::vector<std::string> keys) {
  return shell_->GetPageDataByKey(std::move(keys));
}

void LynxTemplateRenderer::OnReloadTemplate(
    const std::string& url, const std::vector<uint8_t>& source,
    const std::shared_ptr<tasm::TemplateData>& data) {
  base::NapiHandleScope scope(env_);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onReloadTemplate", 0, nullptr);
}

void LynxTemplateRenderer::OnLoaded(const std::string& url) {
  base::NapiHandleScope scope(env_);
  napi_value param[1];
  napi_create_string_utf8(env_, url.c_str(), url.length(), &param[0]);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_, "onLoaded",
                                      1, param);
}

void LynxTemplateRenderer::SetEmbeddedTiming(const std::string& timing_key,
                                             uint64_t timestamp_us,
                                             const std::string& pipeline_id) {
  base::NapiHandleScope scope(env_);
  napi_value params[3];
  napi_create_double(env_, static_cast<double>(timestamp_us), &params[0]);
  napi_create_string_utf8(env_, timing_key.c_str(), timing_key.length(),
                          &params[1]);
  napi_create_string_utf8(env_, pipeline_id.c_str(), pipeline_id.length(),
                          &params[2]);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_, "setTiming",
                                      3, params);
}

void LynxTemplateRenderer::OnLynxEvent(const lepus::Value& event_detail) {
  base::NapiHandleScope scope(env_);
  napi_value event =
      base::NapiConvertHelper::CreateNapiValue(env_, event_detail);
  base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_, "onLynxEvent", 1,
                                 &event, nullptr);
}

void LynxTemplateRenderer::OnRuntimeReady() {
  base::NapiHandleScope scope(env_);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onRuntimeReady", 0, nullptr);
}

void LynxTemplateRenderer::OnDataUpdated() {
  base::NapiHandleScope scope(env_);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onDataUpdated", 0, nullptr);
}

void LynxTemplateRenderer::OnUpdateDataWithoutChange() {
  base::NapiHandleScope scope(env_);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onUpdateDataWithoutChange", 0, nullptr);
}

void LynxTemplateRenderer::OnPageChanged(bool is_first_screen) {
  base::NapiHandleScope scope(env_);
  napi_value param[1];
  napi_get_boolean(env_, is_first_screen, &param[0]);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onPageChanged", 1, param);
}
void LynxTemplateRenderer::OnFirstLoadPerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {
  base::NapiHandleScope scope(env_);
  napi_value param[2];
  param[0] = base::NapiUtil::CreateMap(env_, perf);
  param[1] = base::NapiUtil::CreateMap(env_, perf_timing);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onFirstLoadPerfReady", 2, param);
}

void LynxTemplateRenderer::OnUpdatePerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {
  base::NapiHandleScope scope(env_);
  napi_value param[2];
  param[0] = base::NapiUtil::CreateMap(env_, perf);
  param[1] = base::NapiUtil::CreateMap(env_, perf_timing);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onUpdatePerfReady", 2, param);
}

void LynxTemplateRenderer::OnErrorOccurred(
    int level, int32_t error_code, const std::string& message,
    const std::string& fix_suggestion,
    const std::unordered_map<std::string, std::string>& custom_info,
    bool is_logbox_only, const std::string& root_cause) {
  base::NapiHandleScope scope(env_);
  std::string level_str = base::LynxError::GetLevelString(level);
  napi_value param[7];
  napi_create_string_utf8(env_, level_str.c_str(), level_str.length(),
                          &param[0]);
  napi_create_int32(env_, error_code, &param[1]);
  napi_create_string_utf8(env_, message.c_str(), message.length(), &param[2]);
  napi_create_string_utf8(env_, fix_suggestion.c_str(), fix_suggestion.length(),
                          &param[3]);
  param[4] = base::NapiUtil::CreateMap(env_, custom_info);
  napi_get_boolean(env_, is_logbox_only, &param[5]);
  napi_create_string_utf8(env_, root_cause.c_str(), root_cause.length(),
                          &param[6]);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onErrorOccurred", 7, param);
}

void LynxTemplateRenderer::OnThemeUpdatedByJs(
    const std::unordered_map<std::string, std::string>& theme) {
  base::NapiHandleScope scope(env_);
  napi_value param[1];
  param[0] = base::NapiUtil::CreateMap(env_, theme);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "onThemeUpdatedByJs", 1, param);
}

void LynxTemplateRenderer::OnShouldSendEventToMainThreadChanged(bool enable) {
  should_send_event_to_main_thread_ = enable;
  base::NapiHandleScope scope(env_);
  napi_value param[1];
  napi_get_boolean(env_, enable, &param[0]);
  base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_,
                                 "onShouldSendEventToMainThreadChanged", 1,
                                 param);
}

void LynxTemplateRenderer::OnTemplateBundleReady(
    const tasm::LynxTemplateBundle& bundle) {
  base::NapiHandleScope scope(env_);
  napi_value param[2] = {nullptr, nullptr};
  auto status = base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_,
                                               "createTemplateBundle", 0,
                                               nullptr, &param[0]);
  if (status != napi_ok || param[0] == nullptr) {
    LOGE("create template bundle failed");
    return;
  }

  LynxTemplateBundleHarmony* bundle_harmony = nullptr;
  status =
      napi_unwrap(env_, param[0], reinterpret_cast<void**>(&bundle_harmony));
  if (status == napi_ok && bundle_harmony != nullptr) {
    bundle_harmony->SetBundle(bundle);
    napi_create_string_utf8(env_, "", 0, &param[1]);
  } else {
    LOGE("unwrap bundle failed");
    napi_create_string_utf8(env_, "native TemplateBundle doesn't exist",
                            NAPI_AUTO_LENGTH, &param[1]);
  }

  base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_,
                                 "onTemplateBundleReady", 2, param, nullptr);
}

void LynxTemplateRenderer::OnEventCapture(long target_id, bool is_catch,
                                          int64_t event_id) {
  if (auto lynx_context = GetHarmonyLynxContext()) {
    lynx_context->OnEventCapture(target_id, is_catch, event_id);
  }
}

void LynxTemplateRenderer::OnEventBubble(long target_id, bool is_catch,
                                         int64_t event_id) {
  if (auto lynx_context = GetHarmonyLynxContext()) {
    lynx_context->OnEventBubble(target_id, is_catch, event_id);
  }
}

void LynxTemplateRenderer::OnEventFire(long target_id, bool is_stop,
                                       int64_t event_id) {
  if (auto lynx_context = GetHarmonyLynxContext()) {
    lynx_context->OnEventFire(target_id, is_stop, event_id);
  }
}

void LynxTemplateRenderer::OnLogContextUpdated(
    const base::LogContext& context) {
  base::NapiHandleScope scope(env_);
  napi_value params[3];
  napi_create_int64(env_, context.view_id, &params[0]);
  napi_create_int64(env_, context.engine_id, &params[1]);
  napi_create_int64(env_, context.runtime_id, &params[2]);
  const auto status = base::NapiUtil::InvokeJsMethod(
      env_, template_renderer_ref_, "onLogContextUpdated", 3, params);
  if (status != napi_ok) {
    LOGE("Failed to update Harmony LogContext "
         << context << ": " << base::NapiUtil::StatusToString(status));
  }
}

#define DECLARE_NAPI_METHOD(name, func) \
  { name, 0, func, 0, 0, 0, napi_default, 0 }

#define NAPI_METHOD_COUNT(properties) sizeof(properties) / sizeof(properties[0])

napi_value LynxTemplateRenderer::Init(napi_env env, napi_value exports) {
  napi_property_descriptor properties[] = {
      DECLARE_NAPI_METHOD("nativeAttach", NativeAttach),
      DECLARE_NAPI_METHOD("nativeDetach", NativeDetach),
      DECLARE_NAPI_METHOD("nativeQueryLynxElement", NativeQueryLynxElement),
      DECLARE_NAPI_METHOD("nativeReset", NativeReset),
      DECLARE_NAPI_METHOD("updateGlobalProps", UpdateGlobalProps),
      DECLARE_NAPI_METHOD("updateMetaData", UpdateMetaData),
      DECLARE_NAPI_METHOD("loadTemplate", LoadTemplate),
      DECLARE_NAPI_METHOD("reloadTemplate", ReloadTemplate),
      DECLARE_NAPI_METHOD("loadTemplateBundle", LoadTemplateBundle),
      DECLARE_NAPI_METHOD("registerLazyBundle", RegisterLazyBundle),
      DECLARE_NAPI_METHOD("updateViewport", UpdateViewport),
      DECLARE_NAPI_METHOD("updateScreenMetrics", UpdateScreenMetrics),
      DECLARE_NAPI_METHOD("nativeSetWindowInfo", NativeSetWindowInfo),
      DECLARE_NAPI_METHOD("triggerEventBus", TriggerEventBus),
      DECLARE_NAPI_METHOD("sendGlobalEventToMTS", SendGlobalEventToMTS),
      DECLARE_NAPI_METHOD("shouldSendEventToMainThread",
                          ShouldSendEventToMainThread),
      DECLARE_NAPI_METHOD("callJSFunction", CallJSFunction),
      DECLARE_NAPI_METHOD("callJSApiCallbackWithValue",
                          CallJSApiCallbackWithValue),
      DECLARE_NAPI_METHOD("callJSIntersectionObserver",
                          CallJSIntersectionObserver),
      DECLARE_NAPI_METHOD("evaluateScript", EvaluateScript),
      DECLARE_NAPI_METHOD("rejectDynamicComponentLoad",
                          RejectDynamicComponentLoad),
      DECLARE_NAPI_METHOD("sendTouchEvent", SendTouchEvent),
      DECLARE_NAPI_METHOD("sendCustomEvent", SendCustomEvent),
      DECLARE_NAPI_METHOD("scrollByListContainer", ScrollByListContainer),
      DECLARE_NAPI_METHOD("scrollToPosition", ScrollToPosition),
      DECLARE_NAPI_METHOD("scrollStopped", ScrollStopped),
      DECLARE_NAPI_METHOD("getAllTimingInfo", GetAllTimingInfo),
      DECLARE_NAPI_METHOD("getInstanceId", GetInstanceId),
      DECLARE_NAPI_METHOD("updateFontScale", UpdateFontScale),
      DECLARE_NAPI_METHOD("updateColorScheme", UpdateColorScheme),
      DECLARE_NAPI_METHOD("nativeSetPlatformConfig", NativeSetPlatformConfig),
      DECLARE_NAPI_METHOD("nativeSetEnableBytecode", NativeSetEnableBytecode),
      DECLARE_NAPI_METHOD("getPageDataByKey", GetPageDataByKey),
      DECLARE_NAPI_METHOD("getPageDataByKeyAsync", GetPageDataByKeyAsync),
      DECLARE_NAPI_METHOD("setupExtensionDelegate", SetupExtensionDelegate),
      DECLARE_NAPI_METHOD("onEnterForeground", OnEnterForeground),
      DECLARE_NAPI_METHOD("onEnterBackground", OnEnterBackground),
      DECLARE_NAPI_METHOD("pause", Pause),
      DECLARE_NAPI_METHOD("resume", Resume),
      DECLARE_NAPI_METHOD("startLynxRuntime", StartLynxRuntime),
      DECLARE_NAPI_METHOD("nativeSetSessionStorageItem", SetSessionStorageItem),
      DECLARE_NAPI_METHOD("nativeGetSessionStorageItem", GetSessionStorageItem),
      DECLARE_NAPI_METHOD("nativeSubscribeSessionStorage",
                          SubscribeSessionStorage),
      DECLARE_NAPI_METHOD("nativeUnsubscribeSessionStorage",
                          UnsubscribeSessionStorage),
      DECLARE_NAPI_METHOD("nativeGetAllJsSource", GetAllJsSource),
      DECLARE_NAPI_METHOD("nativeGetAllJsSourceAsync", GetAllJsSourceAsync),
      DECLARE_NAPI_METHOD("nativeTakeHeapSnapshot", TakeHeapSnapshot),
      DECLARE_NAPI_METHOD("invokeLepusCallback", InvokeLepusCallback),
  };

  napi_value cons;
  std::string export_class = "LynxTemplateRenderer";
  napi_define_class(env, export_class.c_str(), NAPI_AUTO_LENGTH, New, nullptr,
                    NAPI_METHOD_COUNT(properties), properties, &cons);

  napi_set_named_property(env, exports, export_class.c_str(), cons);

  NAPI_CREATE_FUNCTION(env, exports, "initGlobalEnv", InitGlobalEnv);
  NAPI_CREATE_FUNCTION(env, exports, "setJSVMInitOptions", SetJSVMInitOptions);
  NAPI_CREATE_FUNCTION(env, exports, "setupHarmonyMessageLoopPromiseMicrotask",
                       SetupHarmonyMessageLoopPromiseMicrotask);
  NAPI_CREATE_FUNCTION(env, exports, "registerImageService",
                       RegisterImageService);
  NAPI_CREATE_FUNCTION(env, exports, "setEmojiResourceFetcher",
                       SetEmojiResourceFetcher);
  NAPI_CREATE_FUNCTION(env, exports, "preloadCommonEmojiResources",
                       PreloadCommonEmojiResources);
  NAPI_CREATE_FUNCTION(env, exports, "getBaseTraceBackend",
                       GetBaseTraceBackend);
  NAPI_CREATE_FUNCTION(env, exports, "traceEventBegin", TraceEventBegin);
  NAPI_CREATE_FUNCTION(env, exports, "traceEventEnd", TraceEventEnd);
  NAPI_CREATE_FUNCTION(env, exports, "traceInstant", TraceInstant);
  NAPI_CREATE_FUNCTION(env, exports, "parserTestBenchRecordData",
                       ParserTestBenchRecordData);
  NAPI_CREATE_FUNCTION(env, exports, "setCacheDirPath", SetCacheDirPath);
  NAPI_CREATE_FUNCTION(env, exports, "notifyMemoryPressure",
                       NotifyMemoryPressure);
  NAPI_CREATE_FUNCTION(env, exports, "generateViewId", GenerateViewId);
  NAPI_CREATE_FUNCTION(env, exports, "takeBtsResidualHeapSnapshot",
                       TakeBtsResidualHeapSnapshot);

  return exports;
}

napi_value LynxTemplateRenderer::GenerateViewId(napi_env env,
                                                napi_callback_info info) {
  napi_value result;
  napi_create_int64(env, shell::GenerateLynxEntityId(), &result);
  return result;
}

napi_value LynxTemplateRenderer::GetBaseTraceBackend(napi_env env,
                                                     napi_callback_info info) {
  napi_value result;
  napi_create_int64(env, reinterpret_cast<int64_t>(lynx::base::BaseTraceEvent),
                    &result);
  return result;
}

napi_value LynxTemplateRenderer::GetAllJsSource(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetAllJsSource failed")) {
    return nullptr;
  }
  auto js_source = obj->shell_->GetAllJsSource();
  return base::NapiUtil::CreateMap(env, js_source);
}

napi_value LynxTemplateRenderer::GetAllJsSourceAsync(napi_env env,
                                                     napi_callback_info info) {
  napi_value js_this = nullptr;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  if (argc < 1 || !IsNapiFunction(env, args[0])) {
    return nullptr;
  }

  auto callback =
      std::make_unique<shell::PlatformCallBackHarmony>(env, args[0]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetAllJsSourceAsync failed")) {
    callback->InvokeWithValue(lepus::Value(lepus::Dictionary::Create()));
    return nullptr;
  }

  if (!obj->shell_ || obj->shell_->IsDestroyed()) {
    callback->InvokeWithValue(lepus::Value(lepus::Dictionary::Create()));
    return nullptr;
  }

  obj->shell_->GetAllJsSourceAsync(std::move(callback));
  return nullptr;
}

napi_value LynxTemplateRenderer::TakeHeapSnapshot(napi_env env,
                                                  napi_callback_info info) {
  size_t argc = 3;
  napi_value args[3] = {};
  napi_value receiver = nullptr;
  napi_get_cb_info(env, info, &argc, args, &receiver, nullptr);
  auto callback = CreateHeapSnapshotCallback(env, args[1]);
  if (!callback) return nullptr;
  auto path = base::NapiUtil::ConvertToString(env, args[0]);
  LynxTemplateRenderer* obj = nullptr;
  auto status = napi_unwrap(env, receiver, reinterpret_cast<void**>(&obj));
  if (status != napi_ok || !obj || !obj->shell_) {
    runtime::HeapSnapshotRequest(std::move(path), std::move(callback))
        .Fail("LynxView unavailable");
  } else {
    obj->shell_->TakeHeapSnapshot(
        std::move(path), std::move(callback),
        base::NapiUtil::ConvertToString(env, args[2]));
  }
  return nullptr;
}

napi_value LynxTemplateRenderer::TakeBtsResidualHeapSnapshot(
    napi_env env, napi_callback_info info) {
  size_t argc = 3;
  napi_value args[3] = {};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  auto callback = CreateHeapSnapshotCallback(env, args[1]);
  if (!callback) return nullptr;
  auto path = base::NapiUtil::ConvertToString(env, args[0]);
  int32_t instance_id = -1;
  napi_get_value_int32(env, args[2], &instance_id);
  tasm::performance::GlobalMemoryMonitor::GetInstance()
      .TakeBtsResidualHeapSnapshot(std::move(path), std::move(callback),
                                   instance_id);
  return nullptr;
}

napi_value LynxTemplateRenderer::InvokeLepusCallback(napi_env env,
                                                     napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "InvokeLepusCallback failed")) {
    return nullptr;
  }

  int id = base::NapiUtil::ConvertToDouble(env, args[0]);
  auto entry = base::NapiUtil::ConvertToString(env, args[1]);
  auto lepus_value = base::NapiConvertHelper::ConvertToLepusValue(env, args[2]);
  obj->shell_->GetEngineActor()->Act([id, entry, lepus_value](auto& engine) {
    return engine->InvokeLepusCallback(id, entry, lepus_value);
  });
  return nullptr;
}

napi_value LynxTemplateRenderer::SetJSVMInitOptions(napi_env env,
                                                    napi_callback_info info) {
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  int32_t values[3] = {};
  bool valid =
      napi_get_cb_info(env, info, &argc, args, nullptr, nullptr) == napi_ok &&
      argc == 3;
  for (size_t i = 0; valid && i < argc; ++i) {
    double value = 0;
    valid = napi_get_value_double(env, args[i], &value) == napi_ok &&
            std::isfinite(value) && std::trunc(value) == value && value >= 0 &&
            value <= std::numeric_limits<int32_t>::max();
    if (valid) {
      values[i] = static_cast<int32_t>(value);
    }
  }
  valid = valid && values[0] <= 100 && values[1] > 0 && values[2] >= values[1];
  bool accepted = false;
  if (!valid) {
    LOGE(
        "Invalid JSVM initialization options: expected an integer trigger in "
        "[0, 100] and positive int32 semi-space sizes in MiB with min <= max");
  } else {
    accepted = Lynx_JSVM_SetInitOptions(values[0], values[1], values[2]);
    if (!accepted) {
      LOGW("Cannot set JSVM options after shared initialization has started");
    }
  }
  napi_value result = nullptr;
  napi_get_boolean(env, accepted, &result);
  return result;
}

napi_value LynxTemplateRenderer::InitGlobalEnv(napi_env env,
                                               napi_callback_info info) {
  static std::once_flag instance_once_flag;
  std::call_once(instance_once_flag, [&env, &info]() {
    uv_loop_t* loop;
    napi_get_uv_event_loop(env, &loop);
    lynx::base::UIThread::Init(loop);
    lynx::shell::PrepareHostScriptRuntime();
    tasm::performance::GlobalMemoryMonitor::GetInstance();

    size_t argc = 3;
    napi_value args[3] = {nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    harmony::LynxResourceLoaderHarmony::resource_manager =
        OH_ResourceManager_InitNativeResourceManager(env, args[0]);
    if (argc >= 2 && IsNapiFunction(env, args[1])) {
      napi_ref callback = nullptr;
      napi_create_reference(env, args[1], 1, &callback);
      static base::NoDestructor<base::NotificationCallback>
          high_memory_callback(
              tasm::performance::kHighMemoryEventNotification,
              [env, callback](const std::string&, intptr_t data) {
                auto event = *reinterpret_cast<const lepus::Value*>(data);
                base::UIThread::GetRunner()->PostTask(
                    [env, callback, event = std::move(event)] {
                      base::NapiHandleScope scope(env);
                      napi_value function = nullptr;
                      napi_get_reference_value(env, callback, &function);
                      if (!function) return;
                      napi_value receiver = nullptr;
                      napi_get_undefined(env, &receiver);
                      napi_value argument =
                          base::NapiConvertHelper::CreateNapiValue(env, event);
                      napi_call_function(env, receiver, function, 1, &argument,
                                         nullptr);
                    });
              });
    }
#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
    if (argc >= 3 && IsNapiFunction(env, args[2])) {
      RegisterMemoryTraceTrimCallback(env, args[2]);
    }
#endif
  });

  return nullptr;
}

#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
void LynxTemplateRenderer::TrimMemory(base::MemoryPressureLevel pressure) {
  fml::TaskRunner::RunNowOrPostTask(base::UIThread::GetRunner(), [pressure] {
    const auto& callback = GetMemoryTraceTrimCallback();
    if (!callback.env) {
      return;
    }
    base::NapiHandleScope scope(callback.env);
    napi_value function = nullptr;
    if (napi_get_reference_value(callback.env, callback.function, &function) !=
            napi_ok ||
        !function) {
      return;
    }
    napi_value receiver = nullptr;
    napi_get_undefined(callback.env, &receiver);
    napi_value argument = nullptr;
    napi_create_int32(callback.env, static_cast<int32_t>(pressure), &argument);
    napi_call_function(callback.env, receiver, function, 1, &argument, nullptr);
  });
}
#endif

napi_value LynxTemplateRenderer::SetupHarmonyMessageLoopPromiseMicrotask(
    napi_env env, napi_callback_info info) {
  static std::once_flag setup_once_flag;
  static bool enabled = false;
  std::call_once(setup_once_flag, [env]() {
    enabled =
        tasm::LynxEnv::GetInstance().EnableHarmonyMessageLoopPromiseMicrotask();
    if (enabled) {
      auto* ui_loop = static_cast<fml::MessageLoopHarmony*>(
          base::UIThread::GetRunner()->GetLoop().get());
      ui_loop->SetupNapiCallback(env);
    }
  });

  napi_value result;
  napi_get_boolean(env, enabled, &result);
  return result;
}

napi_value LynxTemplateRenderer::RegisterImageService(napi_env env,
                                                      napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  auto service_num = base::NapiUtil::ConvertToPtr(env, args[0]);
  tasm::harmony::UIOwner::image_service =
      reinterpret_cast<tasm::harmony::ImageService*>(service_num);
  return nullptr;
}

napi_value LynxTemplateRenderer::SetEmojiResourceFetcher(
    napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc >= 1 && args[0]) {
    tasm::harmony::EmojiResourceManager::GetInstance().SetEmojiResourceFetcher(
        env, args[0]);
  }
  return nullptr;
}

napi_value LynxTemplateRenderer::PreloadCommonEmojiResources(
    napi_env env, napi_callback_info info) {
  tasm::harmony::EmojiResourceManager::GetInstance()
      .EnsureEmojiResourcesLoaded();
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeAttach(napi_env env,
                                              napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  double screen_density;
  napi_get_value_double(env, args[0], &screen_density);

  LynxTemplateRenderer* renderer =
      new LynxTemplateRenderer(env, js_this, screen_density);

  static auto noop_finalizer = [](napi_env env, void* data, void* hint) {
    // An empty implementation of the napi_finalize callback function is
    // provided here. This is because on the HarmonyOS platform, passing
    // nullptr directly as napi_finalize will result in a failure. The
    // native object will not be cleaned up within the napi_finalize
    // function; instead, it will be actively cleaned up through
    // NativeDetach method.
    LOGI("napi_finalize callback.");
  };

  napi_status status =
      napi_wrap(env, js_this, renderer, noop_finalizer, nullptr, nullptr);

  NAPI_THROW_IF_FAILED_NULL(env, status,
                            "NativeAttach failed due to napi_wrap failed!");
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeReset(napi_env env,
                                             napi_callback_info info) {
  napi_value js_this;
  size_t argc = 27;
  napi_value args[27] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  // UIDelegate
  uint64_t delegate_num = base::NapiUtil::ConvertToPtr(env, args[0]);
  auto* delegate_ptr = reinterpret_cast<tasm::UIDelegate*>(delegate_num);

  // providers
  auto resource_loader =
      std::make_shared<LynxResourceLoaderHarmony>(env, args[1]);

  // size
  double screen_width;
  napi_get_value_double(env, args[2], &screen_width);
  double screen_height;
  napi_get_value_double(env, args[3], &screen_height);

  bool is_host_renderer;
  napi_get_value_bool(env, args[4], &is_host_renderer);

  // PerformanceController
  tasm::performance::PerformanceControllerHarmonyJSWrapper*
      js_perf_controller_wrapper = nullptr;
  napi_valuetype perf_controller_type = napi_undefined;
  napi_typeof(env, args[5], &perf_controller_type);
  if (perf_controller_type != napi_undefined &&
      perf_controller_type != napi_null) {
    napi_unwrap(env, args[5],
                reinterpret_cast<void**>(&js_perf_controller_wrapper));
  }

  int thread_mode = 0;
  napi_get_value_int32(env, args[6], &thread_mode);

  // runtime options

  // js group
  std::string group_id = base::NapiUtil::ConvertToString(env, args[7]);
  std::string js_group_thread_name =
      base::NapiUtil::ConvertToString(env, args[8]);
  bool use_quickjs;
  napi_get_value_bool(env, args[9], &use_quickjs);
  bool enable_js_group_thread;
  napi_get_value_bool(env, args[10], &enable_js_group_thread);
  std::vector<std::string> preload_js_paths;
  base::NapiUtil::ConvertToArrayString(env, args[11], preload_js_paths);

  // bytecode
  bool enable_bytecode = false;
  napi_get_value_bool(env, args[12], &enable_bytecode);
  std::string bytecode_source_url =
      base::NapiUtil::ConvertToString(env, args[13]);

  bool enable_js = true;
  napi_get_value_bool(env, args[14], &enable_js);

  // module
  static constexpr uint32_t kArgsSize = 5;
  napi_value module_args[kArgsSize];
  base::NapiUtil::ConvertToArray(env, args[15], module_args, kArgsSize);
  napi_value sendable_module_args[kArgsSize];
  base::NapiUtil::ConvertToArray(env, args[16], sendable_module_args,
                                 kArgsSize);
  auto main_thread_module_factory = std::make_unique<ModuleFactoryHarmony>(
      env, module_args, sendable_module_args);

  // LynxRuntimeWrapper
  LynxRuntimeWrapper* runtime_wrapper = nullptr;
  napi_unwrap(env, args[17], reinterpret_cast<void**>(&runtime_wrapper));
  if (runtime_wrapper && (!enable_js || runtime_wrapper->IsDestroyed())) {
    runtime_wrapper = nullptr;
  }
  std::unique_ptr<ModuleFactoryHarmony> jsbridge_module_factory;
  if (runtime_wrapper == nullptr) {
    jsbridge_module_factory = std::make_unique<ModuleFactoryHarmony>(
        env, module_args, sendable_module_args);
  }

  LynxWhiteBoard* white_board = nullptr;
  if (argc > 18) {
    napi_unwrap(env, args[18], reinterpret_cast<void**>(&white_board));
  }

  bool enable_multi_async_thread = true;
  if (argc > 19) {
    napi_get_value_bool(env, args[19], &enable_multi_async_thread);
  }

  int64_t view_id;
  if (argc <= 20 || napi_get_value_int64(env, args[20], &view_id) != napi_ok) {
    LOGE("LynxTemplateRenderer NativeReset requires a valid view ID.");
    return nullptr;
  }

  int32_t embedded_mode = static_cast<int32_t>(tasm::EmbeddedMode::UNSET);
  if (argc > 21) {
    napi_get_value_int32(env, args[21], &embedded_mode);
  }

  bool enable_new_share_group = false;
  if (argc > 22) {
    napi_get_value_bool(env, args[22], &enable_new_share_group);
  }

  bool enable_pending_js_task = false;
  if (argc > 23) {
    napi_get_value_bool(env, args[23], &enable_pending_js_task);
  }

  bool debuggable = false;
  if (argc > 24) {
    napi_get_value_bool(env, args[24], &debuggable);
  }

  napi_value lynx_context = nullptr;
  if (argc > 25) {
    lynx_context = args[25];
  }
  bool has_logic_executor = false;
  if (argc > 26) {
    napi_get_value_bool(env, args[26], &has_logic_executor);
  }

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "LynxTemplateRenderer NativeReset failed")) {
    return nullptr;
  }

  resource_loader->SetLynxContext(env, lynx_context);
  if (auto old_runtime_loader = obj->runtime_resource_loader_.lock()) {
    old_runtime_loader->SetLynxContext(env, nullptr);
  }
  obj->runtime_resource_loader_.reset();
  if (runtime_wrapper != nullptr) {
    if (auto runtime_resource_loader = runtime_wrapper->GetResourceLoader()) {
      runtime_resource_loader->SetLynxContext(env, lynx_context);
      obj->runtime_resource_loader_ = runtime_resource_loader;
    }
  }
  obj->SetUpLynxShell(
      env, delegate_ptr, resource_loader, static_cast<float>(screen_width),
      static_cast<float>(screen_height), is_host_renderer,
      js_perf_controller_wrapper, thread_mode, std::move(group_id),
      std::move(js_group_thread_name), use_quickjs, enable_js_group_thread,
      std::move(preload_js_paths), enable_bytecode,
      std::move(bytecode_source_url), enable_js,
      std::move(jsbridge_module_factory), std::move(main_thread_module_factory),
      runtime_wrapper, white_board, enable_multi_async_thread,
      static_cast<base::LynxEntityId>(view_id), embedded_mode,
      enable_new_share_group, enable_pending_js_task, debuggable,
      has_logic_executor);
  return nullptr;
}

napi_value LynxTemplateRenderer::SetCacheDirPath(napi_env env,
                                                 napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string cache_dir = base::NapiUtil::ConvertToString(env, args[0]);
  lynx::runtime::js::cache::JsCacheManagerHarmony::SetCacheDir(cache_dir);
  return nullptr;
}

napi_value LynxTemplateRenderer::TraceEventBegin(napi_env env,
                                                 napi_callback_info info) {
#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
  static constexpr int STATIC_ARG_SIZE = 3;
  size_t argc = STATIC_ARG_SIZE;
  napi_value args[STATIC_ARG_SIZE] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string trace_category = base::NapiUtil::ConvertToString(env, args[0]);
  std::string name = base::NapiUtil::ConvertToString(env, args[1]);
  std::unordered_map<std::string, std::string> props{};
  if (argc >= STATIC_ARG_SIZE) {
    base::NapiUtil::ConvertToMap(env, args[2], props);
  }
  TRACE_EVENT_BEGIN(
      trace_category.c_str(), name, [&props](lynx::perfetto::EventContext ctx) {
        for (const auto& pair : props) {
          ctx.event()->add_debug_annotations(pair.first, pair.second);
        }
      });
#endif
  return nullptr;
}

napi_value LynxTemplateRenderer::TraceEventEnd(napi_env env,
                                               napi_callback_info info) {
#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string trace_category = base::NapiUtil::ConvertToString(env, args[0]);
  std::string name = base::NapiUtil::ConvertToString(env, args[1]);
  TRACE_EVENT_END(trace_category.c_str(), [&name](perfetto::EventContext ctx) {
    ctx.event()->set_name(name);
  });
#endif
  return nullptr;
}

napi_value LynxTemplateRenderer::TraceInstant(napi_env env,
                                              napi_callback_info info) {
#if ENABLE_TRACE_PERFETTO
  static constexpr int STATIC_ARG_SIZE = 3;
  size_t argc = STATIC_ARG_SIZE;
  napi_value args[STATIC_ARG_SIZE] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string trace_category = base::NapiUtil::ConvertToString(env, args[0]);
  std::string name = base::NapiUtil::ConvertToString(env, args[1]);
  std::unordered_map<std::string, std::string> props{};
  if (argc >= STATIC_ARG_SIZE) {
    base::NapiUtil::ConvertToMap(env, args[2], props);
  }
  TRACE_EVENT_INSTANT(trace_category.c_str(), nullptr,
                      [&name, &props](perfetto::EventContext ctx) {
                        ctx.event()->set_name(name);
                        for (const auto& pair : props) {
                          ctx.event()->add_debug_annotations(pair.first,
                                                             pair.second);
                        }
                      });
#endif
  return nullptr;
}

napi_value LynxTemplateRenderer::NotifyMemoryPressure(napi_env env,
                                                      napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc < 1) {
    return nullptr;
  }

  int32_t pressure = base::NapiUtil::ConvertToInt32(env, args[0]);
  if (pressure < 0) {
    pressure = 0;
  } else if (pressure > 2) {
    pressure = 2;
  }
  if (static_cast<lynx::base::MemoryPressureLevel>(pressure) !=
      lynx::base::MemoryPressureLevel::MEMORY_PRESSURE_LEVEL_NONE) {
    lynx::base::NotificationCallback::Notify(
        lynx::base::MEMORY_PRESSURE_NOTIFICATION, pressure);
  }
  return nullptr;
}

napi_value LynxTemplateRenderer::ParserTestBenchRecordData(
    napi_env env, napi_callback_info info) {
  napi_value args[1] = {nullptr};
  size_t argc = 1;
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string source = base::NapiUtil::ConvertToString(env, args[0]);
  napi_value value;
  std::string result;
#if ENABLE_TESTBENCH_REPLAY
  result =
      tasm::replay::TestBenchUtilsEmbedder::ParserTestBenchRecordData(source);
#endif
  napi_create_string_utf8(env, result.c_str(), result.size(), &value);
  return value;
}

napi_value LynxTemplateRenderer::New(napi_env env, napi_callback_info info) {
  napi_value js_this;
  napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
  return js_this;
}

napi_value LynxTemplateRenderer::UpdateViewport(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto width = base::NapiUtil::ConvertToFloat(env, args[0]);
  auto width_mode = base::NapiUtil::ConvertToInt32(env, args[1]);
  auto height = base::NapiUtil::ConvertToFloat(env, args[2]);
  auto height_mode = base::NapiUtil::ConvertToInt32(env, args[3]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeUpdateViewport failed")) {
    return nullptr;
  }
  obj->UpdateViewport(width, width_mode, height, height_mode);
  return nullptr;
}

napi_value LynxTemplateRenderer::UpdateScreenMetrics(napi_env env,
                                                     napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto width = base::NapiUtil::ConvertToFloat(env, args[0]);
  auto height = base::NapiUtil::ConvertToFloat(env, args[1]);
  auto scale = base::NapiUtil::ConvertToFloat(env, args[2]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeUpdateScreenMetrics failed")) {
    return nullptr;
  }
  obj->UpdateScreenMetrics(width, height, scale);
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeSetWindowInfo(napi_env env,
                                                     napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  int32_t window_id = base::NapiUtil::ConvertToInt32(env, args[0]);
  int32_t window_left_px = base::NapiUtil::ConvertToInt32(env, args[1]);
  int32_t window_top_px = base::NapiUtil::ConvertToInt32(env, args[2]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeSetWindowInfo failed")) {
    return nullptr;
  }
  obj->SetWindowInfo(window_id, window_left_px, window_top_px);
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeDetach(napi_env env,
                                              napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* renderer = nullptr;
  napi_status status =
      napi_remove_wrap(env, js_this, reinterpret_cast<void**>(&renderer));
  if (!CheckNapiUnwrapObject(status, renderer, "NativeDetach failed")) {
    return nullptr;
  }
  delete renderer;
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeQueryLynxElement(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  if (argc < 4 || args[3] == nullptr) {
    return nullptr;
  }
  napi_valuetype callback_type;
  napi_typeof(env, args[3], &callback_type);
  if (callback_type != napi_function) {
    return nullptr;
  }

  napi_ref callback_ref = nullptr;
  napi_status status = napi_create_reference(env, args[3], 1, &callback_ref);
  if (status != napi_ok || callback_ref == nullptr) {
    return nullptr;
  }
  auto invoke_callback = [env, callback_ref](lepus::Value value) mutable {
    base::NapiHandleScope scope(env);
    napi_value callback = nullptr;
    napi_get_reference_value(env, callback_ref, &callback);
    if (callback != nullptr) {
      napi_value js_this = nullptr;
      napi_get_undefined(env, &js_this);
      napi_value result = base::NapiConvertHelper::CreateNapiValue(env, value);
      napi_call_function(env, js_this, callback, 1, &result, nullptr);
    }
    napi_delete_reference(env, callback_ref);
  };

  LynxTemplateRenderer* obj = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeQueryLynxElement failed")) {
    invoke_callback(lepus::Value());
    return nullptr;
  }

  int32_t sign = argc > 0 ? base::NapiUtil::ConvertToInt32(env, args[0]) : 0;
  int32_t query_type =
      argc > 1 ? base::NapiUtil::ConvertToInt32(env, args[1]) : 0;
  std::string argument;
  if (argc > 2 && args[2] != nullptr) {
    napi_valuetype argument_type;
    napi_typeof(env, args[2], &argument_type);
    if (argument_type == napi_string) {
      argument = base::NapiUtil::ConvertToString(env, args[2]);
    }
  }

  auto ui_task_runner =
      obj->shell_ ? obj->shell_->GetRunners()->GetUITaskRunner() : nullptr;
  auto finish_with_value = [invoke_callback,
                            ui_task_runner](lepus::Value value) mutable {
    auto post_callback = [invoke_callback, value = std::move(value)]() mutable {
      invoke_callback(std::move(value));
    };
    if (ui_task_runner) {
      fml::TaskRunner::RunNowOrPostTask(ui_task_runner,
                                        std::move(post_callback));
    } else {
      post_callback();
    }
  };

  if (!obj->shell_ || obj->shell_->IsDestroyed() || !obj->engine_proxy_) {
    finish_with_value(lepus::Value());
    return nullptr;
  }

  std::static_pointer_cast<shell::LynxEngineProxyImpl>(obj->engine_proxy_)
      ->QueryLynxElement(sign, query_type, std::move(argument),
                         std::move(finish_with_value));
  return nullptr;
}

napi_value LynxTemplateRenderer::UpdateGlobalProps(napi_env env,
                                                   napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "UpdateGlobalProps failed")) {
    return nullptr;
  }

  std::string conversion_error;
  lepus_value global_props = tasm::TemplateDataHarmony::GenerateLepusValue(
      env, args[0], &conversion_error);
  ReportDataConversionError(obj, conversion_error);
  obj->UpdateGlobalProps(std::move(global_props));

  return nullptr;
}

napi_value LynxTemplateRenderer::UpdateMetaData(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 5;
  napi_value args[5] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "UpdateMetaData failed")) {
    return nullptr;
  }

  std::string conversion_error;
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[1], args[2], args[0], &conversion_error);

  std::string global_props_error;
  lepus_value global_props = tasm::TemplateDataHarmony::GenerateLepusValue(
      env, args[3], &global_props_error);
  ReportDataConversionError(
      obj, conversion_error.empty() ? global_props_error : conversion_error);
  shell::LynxUpdateMode update_mode = shell::LynxUpdateMode::UPDATE;
  if (argc >= 5) {
    napi_valuetype type;
    napi_typeof(env, args[4], &type);
    if (type == napi_number) {
      int32_t mode = 0;
      napi_get_value_int32(env, args[4], &mode);
      update_mode = static_cast<shell::LynxUpdateMode>(mode);
    } else if (type == napi_boolean) {
      // Backward compatibility: legacy boolean means RESET/UPDATE.
      update_mode = base::NapiUtil::ConvertToBoolean(env, args[4])
                        ? shell::LynxUpdateMode::RESET
                        : shell::LynxUpdateMode::UPDATE;
    }
  }

  obj->UpdateMetaData(template_data, std::move(global_props), update_mode);
  return nullptr;
}

napi_value LynxTemplateRenderer::LoadTemplate(napi_env env,
                                              napi_callback_info info) {
  napi_value js_this;
  size_t argc = 7;
  napi_value args[7] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "LoadTemplate failed")) {
    return nullptr;
  }

  std::string url = base::NapiUtil::ConvertToString(env, args[0]);
  std::vector<uint8_t> source;
  base::NapiUtil::ConvertToArrayBuffer(env, args[1], source);

  std::string conversion_error;
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[3], args[4], args[2], &conversion_error);
  ReportDataConversionError(obj, conversion_error);

  napi_valuetype type;
  napi_typeof(env, args[5], &type);
  bool enable_recycle_template_bundle = false;
  if (type == napi_boolean) {
    enable_recycle_template_bundle =
        base::NapiUtil::ConvertToBoolean(env, args[5]);
  }

  auto pipeline_options = obj->ProcessLoadTemplateTimingOption(
      env, args[6], tasm::timing::kLoadBundle);
  obj->LoadTemplate(url, std::move(source), pipeline_options, template_data,
                    enable_recycle_template_bundle);

  return nullptr;
}

napi_value LynxTemplateRenderer::ReloadTemplate(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 5;
  napi_value args[5] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "ReloadTemplate failed")) {
    return nullptr;
  }

  std::string conversion_error;
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[1], args[2], args[0], &conversion_error);

  std::string global_props_error;
  lepus_value global_props = tasm::TemplateDataHarmony::GenerateLepusValue(
      env, args[3], &global_props_error);
  ReportDataConversionError(
      obj, conversion_error.empty() ? global_props_error : conversion_error);

  obj->ResetTimingBeforeReload();
  auto pipeline_options = obj->ProcessLoadTemplateTimingOption(
      env, args[4], tasm::timing::kReloadBundleFromNative);
  pipeline_options->is_reload_template = true;
  obj->ReloadTemplate(template_data, pipeline_options, std::move(global_props));
  return nullptr;
}

napi_value LynxTemplateRenderer::LoadTemplateBundle(napi_env env,
                                                    napi_callback_info info) {
  napi_value js_this;
  size_t argc = 7;
  napi_value args[7] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "LoadTemplateBundle failed")) {
    return nullptr;
  }

  std::string url = base::NapiUtil::ConvertToString(env, args[0]);

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, args[1], reinterpret_cast<void**>(&bundle));
  if (status != napi_ok || bundle == nullptr || !bundle->IsValid()) {
    LOGE("get invalid template bundle");
    return nullptr;
  }

  std::string conversion_error;
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[3], args[4], args[2], &conversion_error);
  ReportDataConversionError(obj, conversion_error);

  napi_valuetype type;
  napi_typeof(env, args[5], &type);
  bool enable_dump_element_tree = false;
  if (type == napi_boolean) {
    enable_dump_element_tree = base::NapiUtil::ConvertToBoolean(env, args[5]);
  }

  auto pipeline_options = obj->ProcessLoadTemplateTimingOption(
      env, args[6], tasm::timing::kLoadBundle);
  obj->LoadTemplateBundle(std::move(url), bundle->GetBundle(), pipeline_options,
                          template_data, enable_dump_element_tree);
  return nullptr;
}

napi_value LynxTemplateRenderer::RegisterLazyBundle(napi_env env,
                                                    napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  bool success = false;
  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (argc == 2 &&
      CheckNapiUnwrapObject(status, obj, "RegisterLazyBundle failed")) {
    const std::string url = base::NapiUtil::ConvertToString(env, args[0]);
    LynxTemplateBundleHarmony* bundle = nullptr;
    status = napi_unwrap(env, args[1], reinterpret_cast<void**>(&bundle));
    if (!url.empty() && status == napi_ok && bundle != nullptr &&
        bundle->IsValid()) {
      success = obj->RegisterLazyBundle(url, bundle->GetBundle());
    }
  }

  napi_value result = nullptr;
  napi_get_boolean(env, success, &result);
  return result;
}

napi_value LynxTemplateRenderer::GetAllTimingInfo(napi_env env,
                                                  napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetAllTimingInfo failed")) {
    return nullptr;
  }
  const auto result =
      base::NapiConvertHelper::CreateNapiValue(env, obj->GetAllTimingInfo());
  return result;
}

napi_value LynxTemplateRenderer::GetInstanceId(napi_env env,
                                               napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  napi_value result;
  if (!CheckNapiUnwrapObject(status, obj, "GetInstanceId failed")) {
    napi_create_int32(env, tasm::report::kUnknownInstanceId, &result);
  } else {
    napi_create_int32(env, obj->GetInstanceId(), &result);
  }
  return result;
}

napi_value LynxTemplateRenderer::ShouldSendEventToMainThread(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  napi_value result;
  napi_get_boolean(env,
                   CheckNapiUnwrapObject(
                       status, obj, "ShouldSendEventToMainThread failed") &&
                       obj->ShouldSendEventToMainThread(),
                   &result);
  return result;
}

napi_value LynxTemplateRenderer::CallJSFunction(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string module_id = base::NapiUtil::ConvertToShortString(env, args[0]);
  std::string method = base::NapiUtil::ConvertToShortString(env, args[1]);

  auto lepus_value = base::NapiConvertHelper::ConvertToLepusValue(env, args[2]);
  auto params = std::make_unique<pub::ValueImplLepus>(std::move(lepus_value));

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "CallJSFunction failed")) {
    return nullptr;
  }
  if (!obj->runtime_proxy_) {
    return nullptr;
  }
  obj->runtime_proxy_->CallJSFunction(module_id, method, std::move(params));

  return nullptr;
}

napi_value LynxTemplateRenderer::SendGlobalEventToMTS(napi_env env,
                                                      napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SendGlobalEventToMTS failed")) {
    return nullptr;
  }

  std::string name = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (obj->shell_->MayHaveMTSGlobalEventListener(name)) {
    obj->shell_->SendGlobalEventToMTS(
        name, base::NapiConvertHelper::ConvertToLepusValue(env, args[1]));
  }
  return nullptr;
}

napi_value LynxTemplateRenderer::TriggerEventBus(napi_env env,
                                                 napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string name = base::NapiUtil::ConvertToShortString(env, args[0]);
  auto params = base::NapiConvertHelper::ConvertToLepusValue(env, args[1]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "TriggerEventBus failed")) {
    return nullptr;
  }
  obj->shell_->TriggerEventBus(name, params);
  return nullptr;
}

napi_value LynxTemplateRenderer::CallJSApiCallbackWithValue(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[0]);
  auto lepus_value = base::NapiConvertHelper::ConvertToLepusValue(env, args[1]);
  auto params = std::make_unique<pub::ValueImplLepus>(std::move(lepus_value));

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "CallJSApiCallbackWithValue failed")) {
    return nullptr;
  }
  if (!obj->runtime_proxy_) {
    return nullptr;
  }
  obj->runtime_proxy_->CallJSApiCallbackWithValue(callback_id,
                                                  std::move(params));
  return nullptr;
}

napi_value LynxTemplateRenderer::CallJSIntersectionObserver(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  int32_t observer_id = base::NapiUtil::ConvertToInt32(env, args[0]);
  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[1]);
  auto lepus_value = base::NapiConvertHelper::ConvertToLepusValue(env, args[2]);
  auto params = std::make_unique<pub::ValueImplLepus>(std::move(lepus_value));

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "CallJSIntersectionObserver failed")) {
    return nullptr;
  }
  if (!obj->runtime_proxy_) {
    return nullptr;
  }
  obj->runtime_proxy_->CallJSIntersectionObserver(observer_id, callback_id,
                                                  std::move(params));

  return nullptr;
}

napi_value LynxTemplateRenderer::EvaluateScript(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 3;
  napi_value args[3] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string url = base::NapiUtil::ConvertToString(env, args[0]);
  std::string script = base::NapiUtil::ConvertToString(env, args[1]);
  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[2]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "EvaluateScript failed")) {
    return nullptr;
  }
  if (!obj->runtime_proxy_) {
    return nullptr;
  }
  obj->runtime_proxy_->EvaluateScript(url, std::move(script), callback_id);

  return nullptr;
}

napi_value LynxTemplateRenderer::RejectDynamicComponentLoad(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string url = base::NapiUtil::ConvertToString(env, args[0]);
  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[1]);
  int32_t err_code = base::NapiUtil::ConvertToInt32(env, args[2]);
  std::string err_msg = base::NapiUtil::ConvertToShortString(env, args[3]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj,
                             "RejectDynamicComponentLoad failed")) {
    return nullptr;
  }
  if (!obj->runtime_proxy_) {
    return nullptr;
  }
  obj->runtime_proxy_->RejectDynamicComponentLoad(url, callback_id, err_code,
                                                  err_msg);
  return nullptr;
}

napi_value LynxTemplateRenderer::SendTouchEvent(napi_env env,
                                                napi_callback_info info) {
  napi_value js_this;
  size_t argc = 8;
  napi_value args[8] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string name = base::NapiUtil::ConvertToShortString(env, args[0]);
  int32_t tag = base::NapiUtil::ConvertToInt32(env, args[1]);
  float x = base::NapiUtil::ConvertToFloat(env, args[2]);
  float y = base::NapiUtil::ConvertToFloat(env, args[3]);
  float client_x = base::NapiUtil::ConvertToFloat(env, args[4]);
  float client_y = base::NapiUtil::ConvertToFloat(env, args[5]);
  float page_x = base::NapiUtil::ConvertToFloat(env, args[6]);
  float page_y = base::NapiUtil::ConvertToFloat(env, args[7]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SendTouchEvent failed")) {
    return nullptr;
  }
  obj->shell_->SendTouchEvent(name, tag, x, y, client_x, client_y, page_x,
                              page_y);
  return nullptr;
}

napi_value LynxTemplateRenderer::SendCustomEvent(napi_env env,
                                                 napi_callback_info info) {
  napi_value js_this;
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::string name = base::NapiUtil::ConvertToShortString(env, args[0]);
  int32_t tag = base::NapiUtil::ConvertToInt32(env, args[1]);
  lepus_value params =
      base::NapiConvertHelper::ConvertToLepusValue(env, args[2]);
  std::string param_name = base::NapiUtil::ConvertToShortString(env, args[3]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SendCustomEvent failed")) {
    return nullptr;
  }
  obj->shell_->SendCustomEvent(name, tag, params, param_name);
  return nullptr;
}

napi_value LynxTemplateRenderer::ScrollByListContainer(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 5;
  napi_value args[5] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "ScrollByListContainer failed")) {
    return nullptr;
  }

  int32_t tag = base::NapiUtil::ConvertToInt32(env, args[0]);
  float x = base::NapiUtil::ConvertToFloat(env, args[1]);
  float y = base::NapiUtil::ConvertToFloat(env, args[2]);
  float original_x = base::NapiUtil::ConvertToFloat(env, args[3]);
  float original_y = base::NapiUtil::ConvertToFloat(env, args[4]);
  obj->shell_->ScrollByListContainer(tag, x, y, original_x, original_y);

  return nullptr;
}

napi_value LynxTemplateRenderer::ScrollToPosition(napi_env env,
                                                  napi_callback_info info) {
  napi_value js_this;
  size_t argc = 5;
  napi_value args[5] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "ScrollToPosition failed")) {
    return nullptr;
  }

  int32_t tag = base::NapiUtil::ConvertToInt32(env, args[0]);
  int index = base::NapiUtil::ConvertToInt32(env, args[1]);
  float offset = base::NapiUtil::ConvertToFloat(env, args[2]);
  int32_t align = base::NapiUtil::ConvertToInt32(env, args[3]);
  bool smooth = base::NapiUtil::ConvertToBoolean(env, args[4]);
  obj->shell_->ScrollToPosition(tag, index, offset, align, smooth);

  return nullptr;
}

napi_value LynxTemplateRenderer::ScrollStopped(napi_env env,
                                               napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "ScrollStopped failed")) {
    return nullptr;
  }

  int32_t tag = base::NapiUtil::ConvertToInt32(env, args[0]);
  obj->shell_->ScrollStopped(tag);

  return nullptr;
}

napi_value LynxTemplateRenderer::UpdateFontScale(napi_env env,
                                                 napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto scale = base::NapiUtil::ConvertToFloat(env, args[0]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeUpdateFontScale failed")) {
    return nullptr;
  }
  obj->UpdateFontScale(scale);
  return nullptr;
}

napi_value LynxTemplateRenderer::UpdateColorScheme(napi_env env,
                                                   napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto scheme = base::NapiUtil::ConvertToInt32(env, args[0]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeUpdateColorScheme failed")) {
    return nullptr;
  }
  obj->UpdateColorScheme(scheme);
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeSetPlatformConfig(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  LynxTemplateRenderer* obj = nullptr;
  auto status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (CheckNapiUnwrapObject(status, obj, "NativeSetPlatformConfig failed") &&
      obj->shell_ && argc == 1) {
    obj->shell_->SetPlatformConfig(
        base::NapiUtil::ConvertToString(env, args[0]));
  }
  return nullptr;
}

napi_value LynxTemplateRenderer::NativeSetEnableBytecode(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  bool enable = false;
  napi_get_value_bool(env, args[0], &enable);
  std::string source_url = base::NapiUtil::ConvertToString(env, args[1]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "NativeUpdateFontScale failed")) {
    return nullptr;
  }
  obj->SetEnableBytecode(enable, source_url);

  return nullptr;
}

napi_value LynxTemplateRenderer::GetPageDataByKey(napi_env env,
                                                  napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  std::vector<std::string> keys;
  base::NapiUtil::ConvertToArrayString(env, args[0], keys);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetPageDataByKey failed")) {
    return nullptr;
  }
  auto result = base::NapiConvertHelper::CreateNapiValue(
      env, obj->GetPageDataByKey(std::move(keys)));

  return result;
}

napi_value LynxTemplateRenderer::GetPageDataByKeyAsync(
    napi_env env, napi_callback_info info) {
  napi_value js_this = nullptr;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  if (argc < 2 || !IsNapiFunction(env, args[1])) {
    return nullptr;
  }

  std::vector<std::string> keys;
  base::NapiUtil::ConvertToArrayString(env, args[0], keys);
  auto callback =
      std::make_unique<shell::PlatformCallBackHarmony>(env, args[1]);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetPageDataByKeyAsync failed")) {
    callback->InvokeWithValue(lepus::Value());
    return nullptr;
  }

  if (!obj->shell_ || obj->shell_->IsDestroyed()) {
    callback->InvokeWithValue(lepus::Value());
    return nullptr;
  }
  obj->shell_->GetPageDataByKeyAsync(std::move(keys), std::move(callback));
  return nullptr;
}

napi_value LynxTemplateRenderer::SetupExtensionDelegate(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto delegate_num = base::NapiUtil::ConvertToPtr(env, args[0]);
  auto* delegate_ptr =
      reinterpret_cast<pub::LynxExtensionDelegate*>(delegate_num);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SetupExtensionDelegate failed")) {
    return nullptr;
  }

  obj->SetupExtensionDelegate(delegate_ptr);
  return nullptr;
}

napi_value LynxTemplateRenderer::OnEnterForeground(napi_env env,
                                                   napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "OnEnterForeground failed")) {
    return nullptr;
  }
  obj->OnEnterForeground();
  return nullptr;
}

napi_value LynxTemplateRenderer::OnEnterBackground(napi_env env,
                                                   napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "OnEnterBackground failed")) {
    return nullptr;
  }
  obj->OnEnterBackground();
  return nullptr;
}

napi_value LynxTemplateRenderer::Pause(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "Pause failed")) {
    return nullptr;
  }
  obj->Pause();
  return nullptr;
}

napi_value LynxTemplateRenderer::Resume(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "Resume failed")) {
    return nullptr;
  }
  obj->Resume();
  return nullptr;
}

napi_value LynxTemplateRenderer::StartLynxRuntime(napi_env env,
                                                  napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_value args[0];
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "StartLynxRuntime failed")) {
    return nullptr;
  }
  obj->StartLynxRuntime();
  return nullptr;
}

napi_value LynxTemplateRenderer::SetSessionStorageItem(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SetSessionStorageItem failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    return nullptr;
  }

  napi_value undefined_value = nullptr;
  napi_get_undefined(env, &undefined_value);
  std::string conversion_error;
  auto template_data = tasm::TemplateDataHarmony::GenerateTemplateData(
      env, args[1], undefined_value, undefined_value, &conversion_error);
  ReportDataConversionError(obj, conversion_error);
  if (!template_data) {
    return nullptr;
  }
  obj->shell_->SetSessionStorageItem(std::move(key), template_data);
  return nullptr;
}

napi_value LynxTemplateRenderer::GetSessionStorageItem(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "GetSessionStorageItem failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    return nullptr;
  }

  napi_valuetype callback_type;
  napi_typeof(env, args[1], &callback_type);
  if (callback_type != napi_function) {
    return nullptr;
  }

  napi_ref callback_ref = nullptr;
  napi_create_reference(env, args[1], 1, &callback_ref);
  auto callback = std::make_unique<shell::PlatformCallBack>(
      [env, callback_ref](const lepus::Value& value) {
        base::NapiHandleScope scope(env);
        napi_value callback_fn = nullptr;
        napi_get_reference_value(env, callback_ref, &callback_fn);
        if (callback_fn == nullptr) {
          napi_delete_reference(env, callback_ref);
          return;
        }
        napi_value js_this = nullptr;
        napi_get_undefined(env, &js_this);
        napi_value arg = base::NapiConvertHelper::CreateNapiValue(env, value);
        napi_call_function(env, js_this, callback_fn, 1, &arg, nullptr);
        napi_delete_reference(env, callback_ref);
      });
  obj->shell_->GetSessionStorageItem(std::move(key), std::move(callback));
  return nullptr;
}

napi_value LynxTemplateRenderer::SubscribeSessionStorage(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "SubscribeSessionStorage failed")) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  if (key.empty()) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  napi_valuetype callback_type;
  napi_typeof(env, args[1], &callback_type);
  if (callback_type != napi_function) {
    napi_value invalid_id;
    napi_create_int32(env, -1, &invalid_id);
    return invalid_id;
  }

  napi_ref callback_ref = nullptr;
  napi_create_reference(env, args[1], 1, &callback_ref);
  auto callback = std::make_unique<shell::PlatformCallBack>(
      [env, callback_ref](const lepus::Value& value) {
        base::NapiHandleScope scope(env);
        napi_value callback_fn = nullptr;
        napi_get_reference_value(env, callback_ref, &callback_fn);
        if (callback_fn == nullptr) {
          return;
        }
        napi_value js_this = nullptr;
        napi_get_undefined(env, &js_this);
        napi_value arg = base::NapiConvertHelper::CreateNapiValue(env, value);
        napi_call_function(env, js_this, callback_fn, 1, &arg, nullptr);
      });
  int32_t callback_id =
      obj->shell_->SubscribeSessionStorage(std::move(key), std::move(callback));
  if (callback_id < 0) {
    napi_delete_reference(env, callback_ref);
  } else {
    obj->session_storage_callback_refs_[callback_id] = callback_ref;
  }
  napi_value listener_id;
  napi_create_int32(env, callback_id, &listener_id);
  return listener_id;
}

napi_value LynxTemplateRenderer::UnsubscribeSessionStorage(
    napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  LynxTemplateRenderer* obj = nullptr;
  napi_status status =
      napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!CheckNapiUnwrapObject(status, obj, "UnsubscribeSessionStorage failed")) {
    return nullptr;
  }

  std::string key = base::NapiUtil::ConvertToShortString(env, args[0]);
  int32_t callback_id = base::NapiUtil::ConvertToInt32(env, args[1]);
  if (key.empty() || callback_id < 0) {
    return nullptr;
  }

  obj->shell_->UnSubscribeSessionStorage(std::move(key), callback_id);
  auto it = obj->session_storage_callback_refs_.find(callback_id);
  if (it != obj->session_storage_callback_refs_.end()) {
    napi_delete_reference(env, it->second);
    obj->session_storage_callback_refs_.erase(it);
  }
  return nullptr;
}

void LynxTemplateRenderer::OnPageConfigDecoded(
    const std::shared_ptr<tasm::PageConfig>& config) {
  // Main thread
  ui_delegate_->OnPageConfigDecoded(config);
}

lepus::Value LynxTemplateRenderer::TriggerLepusMethod(
    const std::string& method_name, const lepus::Value& args) {
  base::NapiHandleScope scope(env_);
  napi_value param[2];
  napi_create_string_utf8(env_, method_name.c_str(), method_name.length(),
                          &param[0]);
  napi_value result;
  param[1] = base::NapiConvertHelper::CreateNapiValue(env_, args);
  base::NapiUtil::InvokeJsMethod(env_, template_renderer_ref_,
                                 "triggerLepusMethod", 2, param, &result);
  return base::NapiConvertHelper::ConvertToLepusValue(env_, result);
}

void LynxTemplateRenderer::TriggerLepusMethodAsync(
    const std::string& method_name, const lepus::Value& args) {
  base::NapiHandleScope scope(env_);
  napi_value param[2];
  napi_create_string_utf8(env_, method_name.c_str(), method_name.length(),
                          &param[0]);
  param[1] = base::NapiConvertHelper::CreateNapiValue(env_, args);
  base::NapiUtil::AsyncInvokeJsMethod(env_, template_renderer_ref_,
                                      "triggerLepusMethodAsync", 2, param);
}

void LynxTemplateRenderer::ReloadTemplate(
    const std::string& url, const std::vector<uint8_t>& source,
    const std::shared_ptr<tasm::TemplateData>& data) {
  OnReloadTemplate(url, source, data);
}

std::vector<uint8_t> LynxTemplateRenderer::LoadJSSource(
    const std::string& url) {
  if (!resource_loader_) {
    return std::vector<uint8_t>();
  }
  std::promise<std::vector<uint8_t>> promise;
  std::future<std::vector<uint8_t>> future = promise.get_future();
  auto request = pub::LynxResourceRequest{
      .url = url, .type = pub::LynxResourceType::kAssets};
  resource_loader_->LoadResource(
      request, [promise = std::move(promise)](
                   pub::LynxResourceResponse& response) mutable {
        promise.set_value(std::move(response.data));
      });
  return future.get();
}

void LynxTemplateRenderer::LoadTemplateFromURL(
    const std::string& url,
    const std::shared_ptr<tasm::TemplateData> init_data) {
  // TODO(zhangkaijie.9): replace nullptr to std::shared<tasm::PipelineOptions>
  std::shared_ptr<lynx::tasm::PipelineOptions> pipeline_options = nullptr;
  static const char* FILE_SCHEME = "file://";
  static const char* ASSETS_SCHEME = "assets://";
  if (memcmp(url.c_str(), FILE_SCHEME, strlen(FILE_SCHEME)) == 0 ||
      memcmp(url.c_str(), ASSETS_SCHEME, strlen(ASSETS_SCHEME)) == 0) {
    LoadTemplate(url, LoadJSSource(url), pipeline_options, init_data, false);
    return;
  }

  if (!resource_loader_) {
    return;
  }

  pub::LynxResourceRequest req{.url = url,
                               .type = pub::LynxResourceType::kTemplate};
  resource_loader_->LoadResource(
      req, [weak_flag = weak_flag_->weak_from_this(), url, init_data,
            &pipeline_options](pub::LynxResourceResponse& response) {
        auto flag = weak_flag.lock();
        auto* renderer =
            flag ? flag->renderer.load(std::memory_order_acquire) : nullptr;
        if (!renderer) {
          return;
        }
        auto data_size = response.data.size();
        LOGI("LoadTemplateFromURL data_size: " << data_size);
        renderer->LoadTemplate(url, std::move(response.data), pipeline_options,
                               init_data, false);
      });
}

double LynxTemplateRenderer::GetScreenScaleFactor() { return display_density_; }

void LynxTemplateRenderer::TakeSnapshot(
    size_t max_width, size_t max_height, int quality, const std::string& format,
    float screen_scale_factor,
    const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
    tasm::TakeSnapshotCompletedCallback callback) {
  ui_delegate_->TakeSnapshot(max_width, max_height, quality, format,
                             screen_scale_factor, screenshot_runner, callback);
}

int LynxTemplateRenderer::GetNodeForLocation(int x, int y) {
  return ui_delegate_->GetNodeForLocation(x, y);
}

bool LynxTemplateRenderer::SetScreenshotMode(
    const std::string& screen_shot_mode) {
  if (!is_host_renderer_ || !ui_delegate_) {
    return false;
  }
  const std::string actual_screen_shot_mode =
      screen_shot_mode == "fullscreen" ? "fullscreen" : "lynxview";
  static_cast<tasm::harmony::UIDelegateHarmony*>(ui_delegate_)
      ->SetScreenshotMode(actual_screen_shot_mode);
  return true;
}

std::string LynxTemplateRenderer::GetActualScreenshotMode() {
  if (!is_host_renderer_ || !ui_delegate_) {
    return "lynxview";
  }
  return static_cast<tasm::harmony::UIDelegateHarmony*>(ui_delegate_)
      ->GetActualScreenshotMode();
}

bool LynxTemplateRenderer::ConvertLegacyTouchPoint(double& x, double& y) {
  if (!ui_delegate_) {
    return false;
  }
  if (!is_host_renderer_) {
    // Custom renderers do not use the ArkUI legacy touch path.
    return true;
  }
  // Legacy Harmony touch takes physical pixels. The synthetic window target
  // uses logical coordinates with the display density supplied by LynxEnv.
  const double density = GetScreenScaleFactor();
  if (!std::isfinite(density) || density <= 0.) {
    return false;
  }
  if (GetActualScreenshotMode() != "fullscreen") {
    auto context = GetHarmonyLynxContext();
    auto* root = context ? context->Root() : nullptr;
    float offset[2];
    if (!root || !root->IsAttachedToViewTree() ||
        !root->GetOffsetToWindow(offset)) {
      return false;
    }
    // GetOffsetToWindow() is in layout units. Add its physical pixel offset
    // before normalizing x/y to the synthetic target's logical units.
    const double layout_density = context->ScaledDensity();
    x += offset[0] * layout_density;
    y += offset[1] * layout_density;
  }
  x /= density;
  y /= density;
  return true;
}

std::vector<float> LynxTemplateRenderer::GetRectToWindow() {
  return ui_delegate_ ? ui_delegate_->GetRectToWindow() : std::vector<float>{};
}

std::vector<int32_t> LynxTemplateRenderer::GetViewLocationOnScreen() {
  return ui_delegate_ ? ui_delegate_->GetViewLocationOnScreen()
                      : std::vector<int32_t>{};
}

std::vector<float> LynxTemplateRenderer::GetTransformValue(
    int id, const std::vector<float>& pad_border_margin_layout) {
  return ui_delegate_->GetTransformValue(id, pad_border_margin_layout);
}

std::string LynxTemplateRenderer::GetLynxUITree() {
  return ui_delegate_->GetLynxUITree();
}

std::string LynxTemplateRenderer::GetUINodeInfo(int id) {
  return ui_delegate_->GetUINodeInfo(id);
}

int LynxTemplateRenderer::SetUIStyle(int id, const std::string& name,
                                     const std::string& content) {
  return ui_delegate_->SetUIStyle(id, name, content);
}

void LynxTemplateRenderer::SetupExtensionDelegate(
    pub::LynxExtensionDelegate* delegate) {
  delegate->SetRuntimeActor(shell_->GetRuntimeActor());
}

void LynxTemplateRenderer::SetInspectorOwner(
    devtool::LynxInspectorOwner* owner) {
  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    inspector_owner_.store(owner, std::memory_order_release);
  }
  SyncInspectorOwnerToLynxContext();
}

std::shared_ptr<tasm::harmony::LynxContext>
LynxTemplateRenderer::GetHarmonyLynxContext() {
  // A custom renderer can supply a delegate that has no ArkUI context.
  if (!is_host_renderer_ || !ui_delegate_) {
    return nullptr;
  }
  auto lynx_context = lynx_context_.lock();
  if (!lynx_context) {
    lynx_context = static_cast<tasm::harmony::UIDelegateHarmony*>(ui_delegate_)
                       ->GetLynxContext();
    lynx_context_ = lynx_context;
  }
  return lynx_context;
}

void LynxTemplateRenderer::SyncInspectorOwnerToLynxContext() {
  auto lynx_context = GetHarmonyLynxContext();
  if (!lynx_context) {
    return;
  }
  {
    std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
    if (inspector_owner_.load(std::memory_order_acquire) == nullptr) {
      lynx_context->SetConsoleMessageCallback(nullptr);
      lynx_context->SetInvokeCDPFromSDKCallback(nullptr);
      return;
    }
  }
  std::weak_ptr<WeakFlag> weak_flag = weak_flag_;
  lynx_context->SetConsoleMessageCallback(
      [weak_flag](const std::string& message, int32_t level,
                  int64_t time_stamp) {
        auto flag = weak_flag.lock();
        auto* renderer =
            flag ? flag->renderer.load(std::memory_order_acquire) : nullptr;
        if (!renderer) {
          return;
        }
        std::lock_guard<std::recursive_mutex> lock(
            renderer->inspector_owner_mutex_);
        auto* inspector_owner =
            renderer->inspector_owner_.load(std::memory_order_acquire);
        if (!inspector_owner) {
          return;
        }
        inspector_owner->DispatchConsoleMessage(message, level, time_stamp);
      });
  lynx_context->SetInvokeCDPFromSDKCallback(
      [weak_flag](const std::string& cdp_msg,
                  tasm::harmony::LynxContext::CDPResultCallback callback) {
        auto flag = weak_flag.lock();
        auto* renderer =
            flag ? flag->renderer.load(std::memory_order_acquire) : nullptr;
        if (!renderer) {
          return;
        }
        std::lock_guard<std::recursive_mutex> lock(
            renderer->inspector_owner_mutex_);
        auto* inspector_owner =
            renderer->inspector_owner_.load(std::memory_order_acquire);
        if (!inspector_owner) {
          return;
        }
        inspector_owner->InvokeCDPFromSDK(cdp_msg, std::move(callback));
      });
}

void LynxTemplateRenderer::SyncWindowInfoToLynxContext() {
  auto lynx_context = GetHarmonyLynxContext();
  if (!lynx_context) {
    return;
  }
  lynx_context->SetWindowInfo(window_id_, window_left_px_, window_top_px_);
}

void LynxTemplateRenderer::EmulateTouch(const std::string& event_type, int x,
                                        int y, const std::string& button,
                                        float delta_x, float delta_y,
                                        int modifiers, int click_count) {
  if (!ui_delegate_) {
    return;
  }
  ui_delegate_->EmulateTouch(event_type, x, y, button, delta_x, delta_y,
                             modifiers, click_count);
}

void LynxTemplateRenderer::DispatchMessageEvent(
    const devtool::VMEvent& message) {
  if (!shell_ || shell_->IsDestroyed()) {
    return;
  }
  shell_->DispatchMessageEvent(
      tasm::EventConverter::ConvertVMEventToMessageEvent(message));
}

void LynxTemplateRenderer::OnReceiveMessageEvent(
    const runtime::MessageEvent& event) {
  std::lock_guard<std::recursive_mutex> lock(inspector_owner_mutex_);
  auto* inspector_owner = inspector_owner_.load(std::memory_order_acquire);
  if (inspector_owner) {
    inspector_owner->OnReceiveMessageEvent(
        tasm::EventConverter::ConvertMessageEventToVMEvent(event));
  }
}

}  // namespace harmony
}  // namespace lynx

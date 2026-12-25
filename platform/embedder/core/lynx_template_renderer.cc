// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/core/lynx_template_renderer.h"

#include "base/include/log/logging.h"
#include "base/include/string/string_utils.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/public/jsb/extension_module_factory.h"
#include "core/renderer/utils/base/event_converter.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/performance/performance_controller.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/shell/event_tracker_proxy_impl.h"
#include "core/shell/runtime/bts/bts_runtime_standalone_helper.h"
#include "core/shell/runtime/common/module_delegate_impl.h"
#include "platform/embedder/core/lynx_canvas_host.h"
#include "platform/embedder/core/lynx_template_renderer_host_script.h"
#include "platform/embedder/core/native_facade_impl.h"
#include "platform/embedder/core/performance/performance_controller_impl.h"
#include "platform/embedder/core/tasm_platform_invoker_impl.h"
#include "platform/embedder/lynx_devtool/lynx_devtool_provider.h"

namespace lynx {
namespace embedder {

namespace {
// Publish the completed page factories on the JS runner. Standalone startup
// and preload scripts may still be using the original module manager.
class PageModuleFactory : public runtime::NativeModuleFactory {
 public:
  explicit PageModuleFactory(
      std::shared_ptr<runtime::js::LynxModuleManager> modules)
      : modules_(std::move(modules)) {}

  std::shared_ptr<runtime::LynxNativeModule> CreateModule(
      const std::string& name) override {
    auto module = modules_->LynxNativeModuleManager::GetModule(name);
    const auto& extensions = modules_->GetExtensionModuleFactory();
    return !module && extensions ? extensions->CreateModule(name) : module;
  }

  void AttachOpaqueContext(void* context) override {
    modules_->AttachOpaqueContext(context);
  }
  void DetachOpaqueContext(void* context) override {
    modules_->DetachOpaqueContext(context);
  }

 private:
  std::shared_ptr<runtime::js::LynxModuleManager> modules_;
};

class CallbackEventSimulationProxy final
    : public pub::LynxEventSimulationProxy {
 public:
  CallbackEventSimulationProxy(lynx_emulate_touch_fn emulate_touch_callback,
                               lynx_focus_fn focus_callback,
                               lynx_insert_text_fn insert_text_callback,
                               void* context)
      : emulate_touch_callback_(emulate_touch_callback),
        focus_callback_(focus_callback),
        insert_text_callback_(insert_text_callback),
        context_(context) {}

  void EmulateTouch(const std::string& event_type, int x, int y,
                    const std::string& button, float delta_x, float delta_y,
                    int modifiers, int click_count) override {
    if (emulate_touch_callback_) {
      emulate_touch_callback_(context_, event_type.c_str(), x, y,
                              button.c_str(), delta_x, delta_y, modifiers,
                              click_count);
    }
  }

  void Focus(int node_id) override {
    if (focus_callback_) {
      focus_callback_(context_, node_id);
    }
  }

  void InsertText(const std::string& text) override {
    if (insert_text_callback_) {
      insert_text_callback_(context_, text.c_str());
    }
  }

 private:
  lynx_emulate_touch_fn emulate_touch_callback_;
  lynx_focus_fn focus_callback_;
  lynx_insert_text_fn insert_text_callback_;
  void* context_;
};

void PrepareEnvWidthScreenSize(int width, int height, float density,
                               float ratio) {
  tasm::Config::InitializeVersion("1.0");
  tasm::Config::InitPixelValues(width * ratio, height * ratio, ratio);

  starlight::ComputedCSSStyle::SAFE_AREA_INSET_TOP_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_BOTTOM_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_LEFT_ = 0;
  starlight::ComputedCSSStyle::SAFE_AREA_INSET_RIGHT_ = 0;
}
}  // namespace

LynxTemplateRenderer::LynxTemplateRenderer(
    const LynxTemplateRenderer::Settings& settings,
    tasm::UIDelegate* ui_delegate,
    std::shared_ptr<runtime::js::LynxModuleManager> module_manager,
    std::unique_ptr<tasm::performance::PerformanceControllerPlatformImpl>
        perf_controller_ptr)
    : LynxTemplateRenderer(settings, ui_delegate, module_manager,
                           std::move(perf_controller_ptr), nullptr) {}

LynxTemplateRenderer::LynxTemplateRenderer(
    const Settings& settings, tasm::UIDelegate* ui_delegate,
    std::shared_ptr<runtime::js::LynxModuleManager> module_manager,
    std::unique_ptr<tasm::performance::PerformanceControllerPlatformImpl>
        perf_controller_ptr,
    RuntimeProxyCallback runtime_proxy_callback)
    : settings_(settings),
      log_context_{shell::GenerateLynxEntityId(),
                   base::kUnavailableLynxEntityId,
                   base::kUnavailableLynxEntityId},
      ui_delegate_(ui_delegate),
      weak_flag_(std::make_shared<WeakFlag>(this)),
      preset_module_manager_(module_manager),
      perf_controller_ptr_(std::move(perf_controller_ptr)),
      runtime_proxy_callback_(runtime_proxy_callback) {}

void LynxTemplateRenderer::Initialize(
    shell::BTSRuntimeStandalone* background_runtime,
    std::shared_ptr<runtime::js::LynxModuleManager> background_modules) {
  CHECK(!shell_);
  CreateShell(background_runtime, std::move(background_modules));
}

LynxTemplateRenderer::~LynxTemplateRenderer() {
  auto instance_id = GetInstanceId();
  devtools_.reset();
  if (shell_) {
    OnEmbedderTemplateRendererShellDestroyed(GetViewId());
  }
  shell_.reset();
  runtime_proxy_.reset();
  engine_proxy_.reset();
  perf_controller_proxy_.reset();
  ClearGenericInfo(instance_id);
}

int32_t LynxTemplateRenderer::GetInstanceId() {
  if (!shell_) {
    return shell::kUnknownInstanceId;
  }
  return shell_->GetInstanceId();
}

void LynxTemplateRenderer::OnLogContextUpdated(
    const base::LogContext& context) {
  log_context_ = context;
}

void LynxTemplateRenderer::Reset(bool wait_for_runtime_detach) {
  if (shell_ && wait_for_runtime_detach) {
    // For some scenarios, we need to wait for runtime detach to complete before
    // resetting the shell. Post an empty sync task to ensure that.
    auto task_runner = shell_->GetRunners()->GetJSTaskRunner();
    OnEmbedderTemplateRendererShellDestroyed(GetViewId());
    shell_.reset();
    task_runner->PostSyncTask([]() {});
  }
  CreateShell(nullptr, nullptr);
}

void LynxTemplateRenderer::CreateShell(
    shell::BTSRuntimeStandalone* background_runtime,
    std::shared_ptr<runtime::js::LynxModuleManager> background_modules) {
  // If the screen size is physical, density equals the device pixel ratio and
  // the ratio should be 1. If the screen size is a logical size, density equals
  // 1, the ratio should be device pixel ratio.
  const float density =
      ui_delegate_->UsesLogicalPixels() ? 1 : settings_.device_pixel_ratio;
  const float ratio =
      ui_delegate_->UsesLogicalPixels() ? settings_.device_pixel_ratio : 1;
  auto screen_size = settings_.screen_size;
  PrepareEnvWidthScreenSize(screen_size.cx, screen_size.cy, density, ratio);

  auto view_size = settings_.viewport_size;
  auto lynx_env_config =
      tasm::LynxEnvConfig(view_size.cx, view_size.cy, density, ratio);
  auto instance_id = GetInstanceId();
  if (shell_) {
    OnEmbedderTemplateRendererShellDestroyed(GetViewId());
  }
  shell_.reset();
  ClearGenericInfo(instance_id);
  if (!perf_controller_ptr_) {
    perf_controller_ptr_ = std::make_unique<PerformanceControllerImpl>(
        weak_flag_->weak_from_this());
  }
#if ENABLE_INSPECTOR
  if (!devtools_) {
    devtools_ = CreateEmbedderDevTool(this);
    if (devtools_) {
      inspector_owner_ = devtools_->GetInspectorOwner();
    }
  }
#endif
  auto native_facade = std::make_unique<NativeFacadeImpl>(this);
  auto loader =
      std::make_shared<tasm::LazyBundleLoader>(settings_.resource_loader);
  shell::LynxShellBuilder builder{};
  shell::ShellOption shell_option;
  shell_option.view_id_ = GetViewId();
  if (background_runtime) {
    builder.SetRuntimeActor(background_runtime->GetRuntimeActor())
        .SetRuntimeCreationContext(&background_runtime->GetCreationLogContext())
        .SetPerfControllerActor(background_runtime->GetPerfControllerActor());
    shell_option.instance_id_ = background_runtime->GetRuntimeId();
    shell_option.js_group_thread_name_ = background_runtime->GroupName();
    shell_option.enable_js_group_thread_ =
        !shell_option.js_group_thread_name_.empty();
  } else {
    shell_option.enable_js_group_thread_ = settings_.enable_js_group_thread;
    if (settings_.enable_js_group_thread) {
      shell_option.js_group_thread_name_ =
          settings_.js_group_thread_name.empty()
              ? settings_.group_id
              : settings_.js_group_thread_name;
    }
  }
  shell_option.enable_js_ = settings_.enable_js;
  shell_option.page_options_.SetEmbeddedMode(settings_.embedded_mode);
  // The manager belongs to this MTS shell and is recreated on every Reset().
  auto native_module_manager = settings_.native_module_manager_creator
                                   ? settings_.native_module_manager_creator()
                                   : nullptr;
  OnEmbedderTemplateRendererShellCreating(GetViewId());
  shell_.reset(
      builder.SetNativeFacade(std::move(native_facade))
          .SetUseInvokeUIMethodFunction(true)
          .SetPaintingContextPlatformImpl(ui_delegate_->CreatePaintingContext())
          .SetLynxEnvConfig(lynx_env_config)
          .SetVSyncMonitorPlatformImpl(settings_.vsync_monitor_platform_impl)
          .SetEnableElementManagerVsyncMonitor(true)
          .SetEnableNewAnimator(settings_.enable_new_animator)
          .SetEnableNativeList(settings_.enable_native_list ||
                               ui_delegate_->EnableNativeList())
          .SetWhiteBoard(settings_.white_board)
          .SetLazyBundleLoader(loader)
          .SetLayoutContextPlatformImpl(ui_delegate_->CreateLayoutContext())
          .SetStrategy(static_cast<base::ThreadStrategyForRendering>(
              settings_.thread_mode))
          .SetPropBundleCreator(ui_delegate_->CreatePropBundleCreator())
          .SetShellOption(shell_option)
          .SetTasmPlatformInvoker(std::make_unique<TasmPlatformInvokerImpl>(
              weak_flag_->weak_from_this()))
          .SetPerformanceControllerPlatform(std::move(perf_controller_ptr_))
          .SetNativeModuleManager(std::move(native_module_manager))
          .build());
#if ENABLE_INSPECTOR
  NotifyInspectorOwnerAttached();
#endif

  engine_proxy_ =
      std::make_shared<shell::LynxEngineProxyImpl>(shell_->GetEngineActor());
  perf_controller_proxy_ = std::make_shared<shell::PerfControllerProxyImpl>(
      shell_->GetPerfControllerActor());
  layout_proxy_ =
      std::make_shared<shell::LynxLayoutProxyImpl>(shell_->GetLayoutActor());

  runtime_proxy_.reset();
  module_manager_.reset();

  if (settings_.global_props) {
    shell_->UpdateGlobalProps(*settings_.global_props);
  }

  if (settings_.enable_js) {
    // InitJSBridge
    module_manager_ = preset_module_manager_;
    if (!module_manager_) {
      module_manager_ = std::make_shared<runtime::js::LynxModuleManager>();
    }
    module_manager_->SetModuleFactory(ui_delegate_->GetCustomModuleFactory());
#if ENABLE_INSPECTOR
    InitializeEmbedderDevToolModuleManager(module_manager_.get());
#endif
    auto configure_proxy = [this](const auto& actor) {
      runtime_proxy_ = std::make_shared<shell::LynxBTSRuntimeProxyImpl>(actor);
      module_manager_->runtime_proxy = runtime_proxy_;
      if (runtime_proxy_callback_) {
        // There's cases that need to inject runtime life cycle before JSRuntime
        // creating, so add an early callback here.
        // e.g. inject JSB `LynxRecorderReplayDataModule` for testbench.
        runtime_proxy_callback_(engine_proxy_, runtime_proxy_, module_manager_,
                                shell_->GetRunners()->GetJSTaskRunner());
      }
    };
    if (background_runtime) {
      const auto& actor = background_runtime->GetRuntimeActor();
      configure_proxy(actor);
      actor->ActAsync([modules = background_modules, page = module_manager_,
                       proxy = runtime_proxy_](auto&) {
        modules->SetModuleFactory(std::make_unique<PageModuleFactory>(page));
        modules->runtime_proxy = proxy;
      });
      module_manager_ = std::move(background_modules);
      shell_->AttachRuntime();
    } else {
      auto on_runtime_actor_created = [this, &configure_proxy](auto& actor) {
        module_manager_->initBindingPtr(
            module_manager_, std::make_shared<shell::ModuleDelegateImpl>(
                                 actor, shell_->GetFacadeActor()));
        configure_proxy(actor);
      };
      auto runtime_flags = shell::CalcRuntimeFlags(
          false, settings_.use_quickjs, false, settings_.enable_bytecode);
      shell_->InitRuntime(settings_.group_id, settings_.resource_loader,
                          module_manager_, std::move(on_runtime_actor_created),
                          settings_.preload_js_paths, runtime_flags,
                          settings_.bytecode_source_url,
                          settings_.vsync_monitor_platform_impl);
    }
  }

  ui_delegate_->SetInstanceId(shell_->GetInstanceId());
  ui_delegate_->OnLynxCreate(
      shell_->GetListEngineProxy(), engine_proxy_, runtime_proxy_,
      layout_proxy_, perf_controller_proxy_,
      std::make_shared<shell::EventTrackerProxyImpl>(),
      settings_.resource_loader, shell_->GetRunners()->GetUITaskRunner(),
      shell_->GetRunners()->GetLayoutTaskRunner(), shell_->GetInstanceId(),
      shell_->GetPageOptions().IsLayoutInElementModeOn());
  if (settings_.canvas_host) {
    if (auto actor = shell_->GetRuntimeActor()) {
      settings_.canvas_host->SetupCanvas(actor);
    }
  }
  OnEmbedderTemplateRendererShellCreated(
      shell_->GetRunners()->GetUITaskRunner());
}

void LynxTemplateRenderer::LoadTemplate(
    const std::string& url, std::vector<uint8_t> source,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& init_data,
    bool enable_recycle_template_bundle) {
  UpdateGenericInfoURL(url);

  if (source.empty()) {
    OnErrorOccurred(1, -1,
                    "Failed to load template " + url + ": empty resource.", "",
                    {}, false);
    return;
  }
  if (template_verification_) {
    const char* error_msg = nullptr;
    if (!template_verification_(&source[0], source.size(), url, &error_msg)) {
      const std::string cause = error_msg && error_msg[0]
                                    ? error_msg
                                    : "Template verification failed.";
      OnErrorOccurred(0, error::E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE,
                      "Failed to verify template " + url + ": " + cause, "", {},
                      false, cause);
      return;
    }
  }

  if (settings_.canvas_host) {
    settings_.canvas_host->OnTemplateLoad(url);
  }
  for (auto* client : clients_) {
    client->OnLoadTemplate(url, source, init_data);
  }
  if (inspector_owner_) {
    inspector_owner_->OnLoadTemplate(url, source, init_data);
    inspector_owner_->OnLoaded(url);
  }
  std::shared_ptr<tasm::PipelineOptions> options = nullptr;
  if (!pipeline_options) {
    options = std::make_shared<tasm::PipelineOptions>();
    options->need_timestamps = true;
    options->pipeline_origin = tasm::timing::kLoadBundle;
    shell_->OnPipelineStart(options->pipeline_id, options->pipeline_origin,
                            options->pipeline_start_timestamp);
  } else {
    options = pipeline_options;
  }

  if (perf_controller_proxy_) {
    perf_controller_proxy_->MarkTiming(
        tasm::timing::TimestampKey(tasm::timing::kLoadBundleStart),
        options->pipeline_id);
    perf_controller_proxy_->MarkTiming(
        tasm::timing::TimestampKey(tasm::timing::kFfiStart),
        options->pipeline_id);
  }

  options->enable_recycle_template_bundle = enable_recycle_template_bundle;
  options->enable_pre_painting = false;
  shell_->LoadTemplate(url, std::move(source), options, init_data);
}

void LynxTemplateRenderer::LoadLynxML(
    const std::string& url, std::string source,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& init_data) {
  UpdateGenericInfoURL(url);

  if (inspector_owner_) {
    inspector_owner_->OnLoaded(url);
  }

  std::shared_ptr<tasm::PipelineOptions> options = nullptr;
  if (!pipeline_options) {
    options = std::make_shared<tasm::PipelineOptions>();
    options->need_timestamps = true;
    options->pipeline_origin = tasm::timing::kLoadBundle;
    shell_->OnPipelineStart(options->pipeline_id, options->pipeline_origin,
                            options->pipeline_start_timestamp);
  } else {
    options = pipeline_options;
  }

  if (perf_controller_proxy_) {
    perf_controller_proxy_->MarkTiming(
        tasm::timing::TimestampKey(tasm::timing::kLoadBundleStart),
        options->pipeline_id);
    perf_controller_proxy_->MarkTiming(
        tasm::timing::TimestampKey(tasm::timing::kFfiStart),
        options->pipeline_id);
  }

  options->enable_pre_painting = false;
  shell_->LoadLynxML(url, std::move(source), options, init_data);
}

void LynxTemplateRenderer::LoadTemplateBundle(
    const std::string& url, tasm::LynxTemplateBundle template_bundle,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& init_data,
    bool enable_dump_element_tree) {
  UpdateGenericInfoURL(url);

  if (settings_.canvas_host) {
    settings_.canvas_host->OnTemplateLoad(url);
  }
  for (auto* client : clients_) {
    client->OnLoadTemplateBundle(url, template_bundle, init_data);
  }

  if (inspector_owner_) {
    LOGI("LoadTemplateBundle, inspector_owner_ is not null");
    inspector_owner_->OnLoaded(url);
  }

  std::shared_ptr<tasm::PipelineOptions> options = nullptr;
  if (!pipeline_options) {
    options = std::make_shared<tasm::PipelineOptions>();
    options->need_timestamps = true;
    options->pipeline_origin = tasm::timing::kLoadBundle;
    shell_->OnPipelineStart(options->pipeline_id, options->pipeline_origin,
                            options->pipeline_start_timestamp);
  } else {
    options = pipeline_options;
  }

  options->enable_pre_painting = false;
  options->enable_dump_element_tree = enable_dump_element_tree;
  shell_->LoadTemplateBundle(url, std::move(template_bundle), options,
                             init_data);
}

void LynxTemplateRenderer::UpdateGlobalProps(const lepus::Value& global_props) {
  shell_->UpdateGlobalProps(global_props);
}

void LynxTemplateRenderer::UpdateMetaData(
    const std::shared_ptr<tasm::TemplateData>& data,
    const lepus::Value& global_props) {
  shell_->UpdateMetaData(data, global_props);
}

void LynxTemplateRenderer::UpdateDataByParsedData(
    const std::shared_ptr<tasm::TemplateData>& data) {
  shell_->UpdateDataByParsedData(data);
}

void LynxTemplateRenderer::ResetDataByParsedData(
    const std::shared_ptr<tasm::TemplateData>& data) {
  shell_->ResetDataByParsedData(data);
}

void LynxTemplateRenderer::ReloadTemplate(
    const std::shared_ptr<tasm::TemplateData>& data,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    const lepus::Value& global_props) {
  shell_->ReloadTemplate(data, pipeline_options, global_props);
}

void LynxTemplateRenderer::PreloadDynamicComponents(
    std::vector<std::string> urls) {
  shell_->PreloadLazyBundles(urls);
}

void LynxTemplateRenderer::RegisterDynamicComponent(
    std::string url, tasm::LynxTemplateBundle template_bundle) {
  shell_->RegisterLazyBundle(url, template_bundle);
}

void LynxTemplateRenderer::UpdateScreenMetrics(float width, float height,
                                               float device_ratio) {
  DCHECK(device_ratio > 0.f);
  settings_.device_pixel_ratio = device_ratio;
  // The width/height is in pixels, convert to logical size if needed.
  if (ui_delegate_->UsesLogicalPixels()) {
    width = width / device_ratio;
    height = height / device_ratio;
  }
  settings_.screen_size.cx = width;
  settings_.screen_size.cy = height;
  float device_pixel_ratio =
      ui_delegate_->UsesLogicalPixels() ? device_ratio : 1.0f;
  ui_delegate_->OnUpdateScreenMetrics(width, height, device_pixel_ratio);
  tasm::Config::InitPixelValues(width, height, device_pixel_ratio);
  shell_->UpdateScreenMetrics(width, height, device_pixel_ratio);
}

void LynxTemplateRenderer::UpdateViewport(float width, int width_mode,
                                          float height, int height_mode,
                                          bool need_layout) {
  settings_.has_viewport = true;
  settings_.viewport_size.cx = width;
  settings_.viewport_size.cy = height;
  settings_.viewport_width_mode = width_mode;
  settings_.viewport_height_mode = height_mode;
  shell_->UpdateViewport(width, width_mode, height, height_mode, need_layout);
}

void LynxTemplateRenderer::SetFontScale(float scale) {
  shell_->SetFontScale(scale);
}

void LynxTemplateRenderer::UpdateFontScale(float scale) {
  shell_->UpdateFontScale(scale);
}

void LynxTemplateRenderer::UpdateColorScheme(int scheme) {
  shell_->UpdateColorScheme(scheme);
}

void LynxTemplateRenderer::TriggerEventBus(const std::string& name,
                                           const lepus::Value& params) {
  shell_->TriggerEventBus(name, params);
}

void LynxTemplateRenderer::SendGlobalEvent(const std::string& name,
                                           const lepus::Value& params) {
  shell_->SendGlobalEventToMTS(name, params);
  if (!runtime_proxy_) {
    return;
  }
  auto args = lepus::CArray::Create();
  args->emplace_back(name);
  args->push_back(params);
  runtime_proxy_->CallJSFunction(
      "GlobalEventEmitter", "emit",
      std::make_unique<pub::ValueImplLepus>(lepus_value(args)));
}

bool LynxTemplateRenderer::SendTouchEvent(const std::string& name, int32_t tag,
                                          float x, float y, float client_x,
                                          float client_y, float page_x,
                                          float page_y) {
  return engine_proxy_->SendTouchEvent(name, tag, x, y, client_x, client_y,
                                       page_x, page_y);
}

void LynxTemplateRenderer::SetInputEventTarget(
    const std::shared_ptr<devtool::input::InputEventTarget>& target) {
  input_event_target_ = target;
  if (devtools_) {
    devtools_->SetInputEventTarget(target);
  }
}

void LynxTemplateRenderer::InvokeCDPFromSDK(
    const std::string& cdp_msg,
    std::function<void(const std::string&)>&& callback) {
  if (inspector_owner_) {
    inspector_owner_->InvokeCDPFromSDK(cdp_msg, std::move(callback));
  }
}

void LynxTemplateRenderer::OnReceiveMessageEvent(
    const devtool::VMEvent& event) {
  if (inspector_owner_) {
    inspector_owner_->OnReceiveMessageEvent(event);
  }
}

void LynxTemplateRenderer::AddClient(TemplateRendererClient* client) {
  if (std::find(clients_.begin(), clients_.end(), client) == clients_.end()) {
    clients_.emplace_back(client);
  }
}

void LynxTemplateRenderer::RemoveClient(TemplateRendererClient* client) {
  clients_.erase(std::remove(clients_.begin(), clients_.end(), client),
                 clients_.end());
}

void LynxTemplateRenderer::OnEnterForeground() { shell_->OnEnterForeground(); }

void LynxTemplateRenderer::OnEnterBackground() { shell_->OnEnterBackground(); }

void LynxTemplateRenderer::OnLoaded(const std::string& url) {
  for (auto* client : clients_) {
    client->OnLoaded(url);
  }
}

void LynxTemplateRenderer::OnRuntimeReady() {
  for (auto* client : clients_) {
    client->OnRuntimeReady();
  }
}

void LynxTemplateRenderer::OnDataUpdated() {
  for (auto* client : clients_) {
    client->OnDataUpdated();
  }
}

void LynxTemplateRenderer::OnPageChanged(bool is_first_page) {
  ui_delegate_->OnPageChanged(is_first_page);
  for (auto* client : clients_) {
    client->OnPageChanged(is_first_page);
  }
}

void LynxTemplateRenderer::OnFirstLoadPerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {
  for (auto* client : clients_) {
    client->OnFirstLoadPerfReady(perf, perf_timing);
  }
}

void LynxTemplateRenderer::OnUpdatePerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {
  for (auto* client : clients_) {
    client->OnUpdatePerfReady(perf, perf_timing);
  }
}

void LynxTemplateRenderer::OnErrorOccurred(
    int level, int32_t error_code, const std::string& message,
    const std::string& fix_suggestion,
    const std::unordered_map<std::string, std::string>& custom_info,
    bool is_logbox_only, const std::string& root_cause) {
  for (auto* client : clients_) {
    client->OnErrorOccurred(level, error_code, message, fix_suggestion,
                            custom_info, is_logbox_only, root_cause);
  }
}

void LynxTemplateRenderer::OnModuleMethodInvoked(const std::string& module,
                                                 const std::string& method,
                                                 int32_t code) {
  for (auto* client : clients_) {
    client->OnModuleMethodInvoked(module, method, code);
  }
}

void LynxTemplateRenderer::OnThemeUpdatedByJs(
    const std::unordered_map<std::string, std::string>& theme) {
  for (auto* client : clients_) {
    client->OnThemeUpdatedByJs(theme);
  }
}

void LynxTemplateRenderer::OnTemplateBundleReady(
    const tasm::LynxTemplateBundle& bundle) {
  for (auto* client : clients_) {
    client->OnTemplateBundleReady(bundle);
  }
}

void LynxTemplateRenderer::OnPerformanceEvent(
    const lepus::Value& entry, const lepus::Value& fallback_report) {
  for (auto* client : clients_) {
    client->OnPerformanceEntry(entry);
    if (!fallback_report.IsNaN()) {
      client->OnPerformanceEvent(fallback_report);
    }
  }
}

void LynxTemplateRenderer::OnPageConfigDecoded(
    const std::shared_ptr<tasm::PageConfig>& config) {
  // Main thread
  for (auto* client : clients_) {
    client->OnPageConfigDecoded(config);
  }
  ui_delegate_->OnPageConfigDecoded(config);
}

void LynxTemplateRenderer::OnTimingSetup(const lepus::Value& timing_info) {
  for (auto* client : clients_) {
    client->OnTimingSetup(timing_info);
  }
}

void LynxTemplateRenderer::OnTimingUpdate(const lepus::Value& timing_info,
                                          const lepus::Value& update_timing,
                                          const std::string& update_flag) {
  for (auto* client : clients_) {
    client->OnTimingUpdate(timing_info, update_timing, update_flag);
  }
}

void LynxTemplateRenderer::SetTiming(uint64_t us_timestamp,
                                     std::string timing_key,
                                     std::string pipeline_id) const {
  return shell_->SetTiming(us_timestamp, std::move(timing_key),
                           std::move(pipeline_id));
}

void LynxTemplateRenderer::SetExtraTiming(lynx_extra_timing_key_t key,
                                          int64_t timestamp_ms) const {
  if (timestamp_ms <= 0 || shell_->GetPageOptions().IsEmbeddedBaseModeOn()) {
    return;
  }
  const char* name;
  switch (key) {
    case kLynxExtraTimingOpenTime:
      name = tasm::timing::kOpenTime;
      break;
    case kLynxExtraTimingContainerInitStart:
      name = tasm::timing::kContainerInitStart;
      break;
    case kLynxExtraTimingContainerInitEnd:
      name = tasm::timing::kContainerInitEnd;
      break;
    case kLynxExtraTimingPrepareTemplateStart:
      name = tasm::timing::kPrepareTemplateStart;
      break;
    case kLynxExtraTimingPrepareTemplateEnd:
      name = tasm::timing::kPrepareTemplateEnd;
      break;
    default:
      return;
  }
  SetTiming(static_cast<uint64_t>(timestamp_ms) * 1000, name, "");
}

const lepus::Value LynxTemplateRenderer::GetAllTimingInfo() const {
  return shell_->GetAllTimingInfo();
}

std::unordered_map<std::string, std::string>
LynxTemplateRenderer::GetAllJsSource() const {
  if (shell_ == nullptr) {
    return {};
  }
  return shell_->GetAllJsSource();
}

// TBD: LynxEmbedderProxy
void LynxTemplateRenderer::ReloadTemplate(
    const std::string& url, const std::vector<uint8_t>& source,
    const std::shared_ptr<tasm::TemplateData>& data) {
  for (auto* client : clients_) {
    client->OnReloadTemplate(url, source, data);
  }
}

void LynxTemplateRenderer::LoadTemplateFromURL(
    const std::string& url,
    const std::shared_ptr<tasm::TemplateData> init_data) {
  UpdateGenericInfoURL(url);

  static constexpr const char* kFileScheme = "file://";
  static constexpr const char* kAssetsScheme = "assets://";
  const bool is_local_scheme = base::BeginsWith(url, kFileScheme) ||
                               base::BeginsWith(url, kAssetsScheme);

  auto resource_loader = settings_.resource_loader;
  if (!resource_loader) {
    if (is_local_scheme) {
      LoadTemplate(url, LoadJSSource(url), nullptr, init_data);
    } else {
      OnErrorOccurred(
          1, -1, "Failed to load template " + url + ": no resource loader.", "",
          {}, false);
    }
    return;
  }

  pub::LynxResourceRequest req{.url = url,
                               .type = pub::LynxResourceType::kTemplate};
  resource_loader->LoadResource(
      req, [weak_flag = weak_flag_->weak_from_this(),
            task_runner = shell_->GetRunners()->GetUITaskRunner(), url,
            init_data, is_local_scheme](pub::LynxResourceResponse& response) {
        std::shared_ptr<tasm::LynxTemplateBundle> bundle;
        if (response.Success() && response.bundle) {
          // The provider's bundle is borrowed until this callback returns.
          bundle = std::make_shared<tasm::LynxTemplateBundle>(
              *static_cast<tasm::LynxTemplateBundle*>(response.bundle));
        }
        const bool fallback = is_local_scheme && !bundle &&
                              (!response.Success() || response.data.empty());
        fml::TaskRunner::RunNowOrPostTask(
            task_runner,
            [weak_flag, data = std::move(response.data),
             bundle = std::move(bundle), url, init_data, fallback,
             error_code = response.err_code,
             error_message = std::move(response.err_msg)]() mutable {
              if (auto self = weak_flag.lock()) {
                auto* renderer = self->renderer;
                if (bundle) {
                  renderer->LoadTemplateBundle(url, std::move(*bundle), nullptr,
                                               init_data);
                  return;
                }
                if (fallback) {
                  data = renderer->LoadJSSource(url);
                  if (!data.empty()) {
                    error_code = 0;
                  }
                }
                if (error_code != 0) {
                  renderer->OnErrorOccurred(
                      1, error_code,
                      "Failed to load template " + url + ": " + error_message,
                      "", {}, false, error_message);
                  return;
                }
                renderer->LoadTemplate(url, std::move(data), nullptr,
                                       init_data);
              }
            });
      });
}

double LynxTemplateRenderer::GetScreenScaleFactor() {
  return ui_delegate_->GetScreenScaleFactor();
}

void LynxTemplateRenderer::TakeSnapshot(
    size_t max_width, size_t max_height, int quality, const std::string& format,
    float screen_scale_factor,
    const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
    tasm::TakeSnapshotCompletedCallback callback) {
  ui_delegate_->TakeSnapshot(max_width, max_height, quality, format,
                             screen_scale_factor, screenshot_runner,
                             std::move(callback));
}

int LynxTemplateRenderer::GetNodeForLocation(int x, int y) {
  return ui_delegate_->GetNodeForLocation(x, y);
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

void LynxTemplateRenderer::SetInspectorOwner(
    devtool::LynxInspectorOwner* owner) {
  inspector_owner_ = owner;
}

void LynxTemplateRenderer::NotifyInspectorOwnerAttached() {
#if ENABLE_INSPECTOR
  if (inspector_owner_ && shell_) {
    inspector_owner_->SetUITaskRunner(shell_->GetRunners()->GetUITaskRunner());
    if (devtools_) {
      devtools_->SetInputEventTarget(input_event_target_);
    }
    inspector_owner_->OnTemplateAssemblerCreated(
        reinterpret_cast<intptr_t>(shell_.get()));
  }
#endif
}

void LynxTemplateRenderer::EmulateTouch(const std::string& event_type, int x,
                                        int y, const std::string& button,
                                        float delta_x, float delta_y,
                                        int modifiers, int click_count) {
  if (event_proxy_) {
    event_proxy_->EmulateTouch(event_type, x, y, button, delta_x, delta_y,
                               modifiers, click_count);
  }
}

void LynxTemplateRenderer::EmulateMouse(const std::string& event_type, int x,
                                        int y, const std::string& button,
                                        float delta_x, float delta_y,
                                        int modifiers, int click_count) {
  if (event_proxy_) {
    event_proxy_->EmulateMouse(event_type, x, y, button, delta_x, delta_y,
                               modifiers, click_count);
  }
}

void LynxTemplateRenderer::SetEventSimulationCallbacks(
    lynx_emulate_touch_fn emulate_touch_callback, lynx_focus_fn focus_callback,
    lynx_insert_text_fn insert_text_callback, void* context) {
  if (emulate_touch_callback || focus_callback || insert_text_callback) {
    SetTemplateRendererEventSimulationProxy(
        std::make_unique<CallbackEventSimulationProxy>(
            emulate_touch_callback, focus_callback, insert_text_callback,
            context));
  } else {
    event_proxy_.reset();
  }
}

void LynxTemplateRenderer::Focus(int node_id) {
  if (event_proxy_) {
    event_proxy_->Focus(node_id);
  }
}

void LynxTemplateRenderer::InsertText(const std::string& text) {
  if (event_proxy_) {
    event_proxy_->InsertText(text);
  }
}

bool LynxTemplateRenderer::DispatchKeyEvent(const std::string& type,
                                            const std::string& key,
                                            const std::string& text,
                                            int modifiers, bool auto_repeat) {
  if (!event_proxy_ || !event_proxy_->SupportsKeyEvents()) {
    return false;
  }
  event_proxy_->DispatchKeyEvent(type, key, text, modifiers, auto_repeat);
  return true;
}

std::shared_ptr<shell::LynxRuntimeProxy> LynxTemplateRenderer::GetRuntimeProxy()
    const {
  return runtime_proxy_;
}

std::shared_ptr<runtime::js::LynxModuleManager>
LynxTemplateRenderer::GetModuleManager() const {
  return module_manager_;
}

std::vector<uint8_t> LynxTemplateRenderer::LoadJSSource(
    const std::string& url) {
  auto resource_loader = settings_.resource_loader;
  if (!resource_loader) {
    return std::vector<uint8_t>();
  }
  std::promise<std::vector<uint8_t>> promise;
  std::future<std::vector<uint8_t>> future = promise.get_future();
  auto request = pub::LynxResourceRequest{
      .url = url, .type = pub::LynxResourceType::kAssets};
  resource_loader->LoadResource(
      request, [promise = std::move(promise)](
                   pub::LynxResourceResponse& response) mutable {
        promise.set_value(std::move(response.data));
      });
  return future.get();
}

void LynxTemplateRenderer::UpdateGenericInfoURL(const std::string& url) {
  tasm::report::EventTracker::UpdateGenericInfo(GetInstanceId(),
                                                tasm::report::kPropURL, url);
}

void LynxTemplateRenderer::ClearGenericInfo(int32_t instance_id) {
  if (instance_id != shell::kUnknownInstanceId) {
    tasm::report::EventTracker::ClearCache(instance_id);
  }
}

void LynxTemplateRenderer::DispatchMessageEvent(
    const devtool::VMEvent& message) {
  if (!shell_) {
    return;
  }
  shell_->DispatchMessageEvent(
      tasm::EventConverter::ConvertVMEventToMessageEvent(message));
}

int32_t LynxTemplateRenderer::GetDevtoolSessionId() {
  if (inspector_owner_) {
    return inspector_owner_->GetSessionId();
  }
  return 0;
}

std::string LynxTemplateRenderer::GetDevtoolTemplateUrl() {
  if (inspector_owner_) {
    return inspector_owner_->GetTemplateUrl();
  }
  return {};
}

}  // namespace embedder
}  // namespace lynx

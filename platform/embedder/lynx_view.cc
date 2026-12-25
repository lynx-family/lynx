// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>

#include "base/include/byte_utils.h"
#include "base/include/fml/thread.h"
#include "base/include/no_destructor.h"
#include "core/renderer/data/lynx_view_data_manager.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/shell/native_facade_empty_implementation.h"
#include "core/shell/runtime/bts/bts_runtime_standalone_helper.h"
#include "core/shell/runtime/bts/lynx_bts_runtime_proxy_impl.h"
#include "core/shell/runtime/common/module_delegate_impl.h"
#include "platform/embedder/fetcher/lynx_generic_resource_fetcher_priv.h"
#include "platform/embedder/fetcher/lynx_resource_fetcher_holder.h"
#include "platform/embedder/lynx_group_priv.h"
#include "platform/embedder/lynx_load_meta_priv.h"
#include "platform/embedder/lynx_runtime_lifecycle_observer_priv.h"
#include "platform/embedder/lynx_update_meta_priv.h"
#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_event_simulation_proxy.h"
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
#include "platform/embedder/lynx_devtool/devtool_env_embedder.h"
#endif
#include "platform/embedder/lynx_view_priv.h"
#if ENABLE_EMBEDDER_SERVICE
#include "platform/embedder/lynx_service/lynx_security_service_priv.h"  // nogncheck
#include "platform/embedder/lynx_service/lynx_service_center_priv.h"  // nogncheck
#endif
#if ENABLE_EMBEDDER_CUSTOM_VSYNC
#include "platform/embedder/lynx_vsync_monitor_priv.h"
#endif
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
#include "platform/embedder/module/extension_module_factory_impl.h"
#include "platform/embedder/module/lynx_module_manager_napi.h"
#endif
#include "platform/embedder/lynx_view_host_script.h"
#include "platform/embedder/module/global_module_registry.h"
#include "platform/embedder/resource/lynx_resource_loader_embedder.h"

#if defined(OS_IOS) && ENABLE_NAPI_BINDING
extern "C" void InstallPrimJSWeakNodeApiBridgeForApple();
#endif

#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
namespace {

void SetupLogBoxWrapper(lynx_view_t* view, NativeWindow parent) {
  auto& devtool_env = lynx::embedder::DevToolEnvEmbedder::GetInstance();
  if (!devtool_env.IsLynxDebugEnabled() || !devtool_env.IsLogBoxEnabled()) {
    return;
  }

  view->lynx_logbox_wrapper =
      std::make_unique<lynx::embedder::LynxLogBoxWrapperEmbedder>(
          view->lynx_ui_renderer->GetNativeWindow(),
          view->lynx_template_renderer.get());
  if (!view->lynx_logbox_wrapper->HasBridge()) {
    view->lynx_logbox_wrapper.reset();
    return;
  }

  view->lynx_template_renderer->AddClient(view->lynx_logbox_wrapper.get());
  if (parent != nullptr) {
    view->lynx_logbox_wrapper->OnHostViewAttached();
  }
}

}  // namespace
#endif

namespace {

lynx::fml::RefPtr<lynx::fml::TaskRunner> GetSnapshotTaskRunner() {
  static lynx::base::NoDestructor<lynx::fml::Thread> snapshot_thread(
      "LynxViewSnapshotThread");
  return snapshot_thread->GetTaskRunner();
}

class LynxViewEventSimulationTargetImpl final
    : public lynx::embedder::LynxViewEventSimulationTarget {
 public:
  explicit LynxViewEventSimulationTargetImpl(lynx_view_t* view) : view_(view) {}

  void EmulateMouseSyntheticEvent(const std::string& event_type, int x, int y,
                                  const std::string& button, float delta_x,
                                  float delta_y, int modifiers,
                                  int click_count) override {
    view_->lynx_ui_renderer->EmulateMouseSyntheticEvent(
        event_type.c_str(), x, y, button.c_str(), delta_x, delta_y, modifiers,
        click_count);
  }

  void EmulateTouchSyntheticEvent(const std::string& event_type, int x, int y,
                                  const std::string& button, float delta_x,
                                  float delta_y, int modifiers,
                                  int click_count) override {
    view_->lynx_ui_renderer->EmulateTouchSyntheticEvent(
        event_type.c_str(), x, y, button.c_str(), delta_x, delta_y, modifiers,
        click_count);
  }

  void Focus(int node_id) override { view_->lynx_ui_renderer->Focus(node_id); }

  void InsertText(const std::string& text) override {
    view_->lynx_ui_renderer->InsertText(text);
  }

  void DispatchKeyEvent(const std::string& type, const std::string& key,
                        const std::string& text, int modifiers,
                        bool auto_repeat) override {
    view_->lynx_ui_renderer->DispatchKeyEvent(type, key, text, modifiers,
                                              auto_repeat);
  }

 private:
  lynx_view_t* view_;
};

}  // namespace

LYNX_EXTERN_C lynx_view_t* lynx_view_create(lynx_view_builder_t* builder,
                                            void* user_data) {
  if (!builder || (builder->background_runtime &&
                   (!builder->enable_js_runtime ||
                    !builder->background_runtime->modules))) {
    return nullptr;
  }
#if defined(OS_IOS) && defined(ENABLE_WINDOWLESS)
  // The iOS C API hosts offscreen views; UIView uses its native entry point.
  if (!builder->ui_renderer_creator && !builder->windowless_renderer) {
    return nullptr;
  }
#if ENABLE_NAPI_BINDING
  InstallPrimJSWeakNodeApiBridgeForApple();
#endif
#endif
  lynx::embedder::HostScriptCreateOptions hsr_create =
      lynx::embedder::BeforeEmbedderHostScriptViewCreate(*builder);
  lynx_view_builder_t* effective_builder = &hsr_create.builder;
  const int initial_thread_mode = hsr_create.thread_mode;
  const int32_t initial_width_mode = hsr_create.initial_width_mode;
  const int32_t initial_height_mode = hsr_create.initial_height_mode;
  lynx_view_t* view = new lynx_view_t;
  view->user_data = user_data;
  const char* webview_fixed_runtime_path =
      effective_builder->GetWebView2FixedRuntimePath();
  view->webview2_fixed_runtime_path =
      webview_fixed_runtime_path ? webview_fixed_runtime_path : "";
  // Construct ui renderer with builder.
  if (effective_builder->ui_renderer_creator) {
    view->lynx_ui_renderer =
        effective_builder->ui_renderer_creator(effective_builder);
  } else {
#if defined(OS_IOS)
#if defined(ENABLE_WINDOWLESS)
    view->lynx_ui_renderer =
        lynx::embedder::LynxUIRenderer::CreateWindowlessUIRenderer(
            effective_builder);
#else
    delete view;
    return nullptr;
#endif
#elif defined(ENABLE_WINDOWLESS)
    if (effective_builder->windowless_renderer) {
      view->lynx_ui_renderer =
          lynx::embedder::LynxUIRenderer::CreateWindowlessUIRenderer(
              effective_builder);
    } else {
      view->lynx_ui_renderer =
          lynx::embedder::LynxUIRenderer::CreateWithBuilder(effective_builder);
    }
#else
    view->lynx_ui_renderer =
        lynx::embedder::LynxUIRenderer::CreateWithBuilder(effective_builder);
#endif
  }
  // get UIDelegate from lynx_ui_renderer.
  auto* ui_delegate = view->lynx_ui_renderer
                          ? view->lynx_ui_renderer->GetUIDelegate()
                          : nullptr;
  if (!ui_delegate) {
    delete view;
    return nullptr;
  }

  // Construct template renderer with builder.
  lynx::embedder::LynxTemplateRenderer::Settings settings;
  settings.thread_mode = initial_thread_mode;
  settings.screen_size.cx = effective_builder->screen_size.width;
  settings.screen_size.cy = effective_builder->screen_size.height;
  settings.has_viewport = effective_builder->has_initial_viewport;
  settings.viewport_size.cx = effective_builder->frame.width;
  settings.viewport_size.cy = effective_builder->frame.height;
  settings.viewport_width_mode = initial_width_mode;
  settings.viewport_height_mode = initial_height_mode;
  settings.device_pixel_ratio = effective_builder->screen_size.pixel_ratio;
  settings.enable_js = effective_builder->enable_js_runtime;
  settings.enable_bytecode = effective_builder->enable_bytecode;
  settings.bytecode_source_url = effective_builder->bytecode_source_url;
  settings.embedded_mode = effective_builder->embedded_mode;
  settings.use_quickjs = effective_builder->use_quickjs;
  auto resource_loader =
      std::make_shared<lynx::embedder::LynxResourceLoaderEmbedder>();
  settings.resource_loader = resource_loader;
  if (builder->generic_fetcher) {
    view->resource_fetcher_holder =
        std::make_shared<lynx::embedder::LynxResourceFetcherHolder>(
            builder->generic_fetcher);
    resource_loader->SetResourceFetcherHolder(view->resource_fetcher_holder);
  }
  if (builder->group) {
    settings.group_id = builder->group->id;
    settings.enable_js_group_thread = builder->group->enable_js_group_thread;
    settings.js_group_thread_name = builder->group->js_group_thread_name;
    settings.preload_js_paths = builder->group->preload_js_paths;
    settings.white_board = builder->group->white_board;
    if (builder->group->enable_canvas && settings.enable_js) {
      settings.canvas_host = view->lynx_ui_renderer->GetCanvasHost();
    }
  }
#if defined(OS_HARMONY) && defined(ENABLE_WINDOWLESS)
  settings.use_quickjs = true;
#endif
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  std::unordered_map<std::string,
                     std::tuple<extension_module_creator, bool, void*>>
      extension_module_creators;
  lynx::embedder::GlobalModuleRegistry::GetInstance()
      .MergeWithInstanceExtensionModuleMap(builder->extension_modules_,
                                           extension_module_creators);
  auto mts_extension_module_creators = extension_module_creators;
  view->extension_factory_ =
      std::make_shared<lynx::embedder::ExtensionModuleFactoryImpl>(
          std::move(extension_module_creators));
  view->extension_factory_->OnLynxViewCreate(view, ui_delegate);
#endif
#if ENABLE_EMBEDDER_CUSTOM_VSYNC
  settings.vsync_monitor_platform_impl = builder->custom_vsync_monitor;
#endif

#if ENABLE_EMBEDDER_LITE
  if (!builder->capi_modules.empty()) {
    view->capi_module_registry =
        std::make_shared<lynx::embedder::LynxCapiModuleRegistry>(
            std::exchange(builder->capi_modules, {}));
  }
#endif

#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  std::unordered_map<std::string, std::pair<napi_module_creator, void*>>
      mts_module_creators;
  lynx::embedder::GlobalModuleRegistry::GetInstance()
      .MergeWithInstanceModuleMap(builder->native_modules, mts_module_creators);
  // Match BTS priority: CAPI, native NAPI, then extension NAPI modules.
  settings.native_module_manager_creator =
      [view, module_creators = std::move(mts_module_creators),
       extension_module_creators =
           std::move(mts_extension_module_creators)]() mutable {
        auto manager = std::make_unique<lynx::pub::LynxNativeModuleManager>();
#if ENABLE_EMBEDDER_LITE
        if (view->capi_module_registry) {
          manager->SetModuleFactory(
              std::make_unique<lynx::embedder::LynxCapiModuleFactory>(
                  view->capi_module_registry));
        }
#endif
        auto factory =
            std::make_unique<lynx::embedder::LynxMTSModuleFactoryNAPI>(
                view, module_creators);
        view->mts_module_factory = factory.get();
        manager->SetModuleFactory(std::move(factory));
        // Register the MTS extension NAPI module factory as the fallback.
        auto extension_factory =
            std::make_unique<lynx::embedder::LynxMTSExtensionModuleFactoryNAPI>(
                extension_module_creators);
        view->mts_extension_module_factory = extension_factory.get();
        manager->SetModuleFactory(std::move(extension_factory));
        return manager;
      };
  lynx::embedder::RuntimeProxyCallback runtime_proxy_callback =
      [view, native_modules = builder->native_modules](
          std::shared_ptr<lynx::shell::LynxEngineProxy>,
          std::shared_ptr<lynx::shell::LynxRuntimeProxy> proxy,
          std::shared_ptr<lynx::runtime::js::LynxModuleManager> module_manager,
          const fml::RefPtr<fml::TaskRunner>& js_runner) {
        std::unordered_map<std::string, std::pair<napi_module_creator, void*>>
            module_creators;
        lynx::embedder::GlobalModuleRegistry::GetInstance()
            .MergeWithInstanceModuleMap(native_modules, module_creators);
        view->lynx_module_manager =
            std::make_shared<lynx::embedder::LynxModuleManagerNAPI>(
                view, module_manager, std::move(module_creators));
        // Setup the runtime lifecycle listener.
        view->lynx_module_manager->SetupRuntimeLifecycleListener(proxy);
        module_manager->SetExtensionModuleFactory(view->extension_factory_);
        view->extension_factory_->OnRuntimeInit(js_runner);
      };
#else
  lynx::embedder::RuntimeProxyCallback runtime_proxy_callback = nullptr;
#endif
#if ENABLE_EMBEDDER_LITE
  const auto* platform = builder->platform_module_factories;
  if (view->capi_module_registry || platform) {
    auto install_capi = [view](lynx::pub::LynxNativeModuleManager& manager) {
      if (view->capi_module_registry) {
        manager.SetModuleFactory(
            std::make_unique<lynx::embedder::LynxCapiModuleFactory>(
                view->capi_module_registry));
      }
    };
    settings.native_module_manager_creator = [install_capi, platform] {
      auto manager = std::make_unique<lynx::pub::LynxNativeModuleManager>();
      install_capi(*manager);
      if (platform) {
        manager->SetPlatformModuleFactory(platform->mts);
      }
      return manager;
    };
    runtime_proxy_callback = [install_capi, platform](auto, auto, auto manager,
                                                      const auto&) {
      install_capi(*manager);
      if (platform) {
        manager->SetPlatformModuleFactory(platform->bts);
      }
    };
  }
#endif

  auto lynx_template_renderer =
      std::make_unique<lynx::embedder::LynxTemplateRenderer>(
          settings, ui_delegate, nullptr, nullptr,
          std::move(runtime_proxy_callback));
  view->lynx_template_renderer = std::move(lynx_template_renderer);
  resource_loader->SetViewId(view->lynx_template_renderer->GetViewId());
#if ENABLE_INSPECTOR && ENABLE_EMBEDDER_BUILTIN_UI
  view->lynx_template_renderer->SetInputEventTarget(
      view->lynx_ui_renderer->GetInputEventTarget());
  view->lynx_template_renderer->SetTemplateRendererEventSimulationProxy(
      std::make_unique<lynx::embedder::LynxViewEventSimulationProxy>(
          std::make_unique<LynxViewEventSimulationTargetImpl>(view)));
#endif
  if (effective_builder->enable_js_runtime && builder->background_runtime) {
    auto runtime = std::move(builder->background_runtime);
    if (runtime->resource_loader) {
      runtime->resource_loader->SetViewId(
          view->lynx_template_renderer->GetViewId());
    }
    view->lynx_template_renderer->Initialize(runtime->standalone.get(),
                                             std::move(runtime->modules));
  } else {
    view->lynx_template_renderer->Initialize();
  }
  view->lynx_view_clients =
      std::make_unique<lynx::embedder::LynxViewClients>(view);
  view->lynx_ui_renderer->AddClient(view->lynx_view_clients.get());
  view->lynx_template_renderer->AddClient(view->lynx_view_clients.get());
  lynx::embedder::RegisterEmbedderHostScriptView(view);
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
  SetupLogBoxWrapper(view, builder->parent);
#endif
#if ENABLE_EMBEDDER_SERVICE
  view->lynx_template_renderer->SetTemplateVerification(
      [](uint8_t* content, size_t length, const std::string url,
         const char** error_msg) {
        lynx_security_service_t* security_service =
            reinterpret_cast<lynx_security_service_t*>(lynx_service_get_service(
                lynx_service_get_center_instance(), kServiceTypeSecurity));
        // verify content with security service.
        if (lynx_security_service_verify_tasm(security_service, content, length,
                                              url.c_str(), kTypeTemplate,
                                              error_msg) != 0) {
          LOGE("LynxTemplateRenderer LoadTemplate verification failed");
          return false;
        }
        return true;
      });
#endif

  if (effective_builder->font_scale != 1.0f) {
    view->lynx_template_renderer->SetFontScale(effective_builder->font_scale);
  }
  if (effective_builder->has_initial_viewport) {
    view->lynx_template_renderer->UpdateViewport(
        effective_builder->frame.width, initial_width_mode,
        effective_builder->frame.height, initial_height_mode, true);
  }
  return view;
}

LYNX_EXTERN_C lynx_background_runtime_t* lynx_background_runtime_create(
    lynx_group_t* group, lynx_generic_resource_fetcher_t* fetcher,
    lynx_template_data_t* global_props, bool enable_bytecode,
    const char* bytecode_source_url) {
  auto loader = std::make_shared<lynx::embedder::LynxResourceLoaderEmbedder>();
  if (fetcher) {
    loader->SetResourceFetcherHolder(
        std::make_shared<lynx::embedder::LynxResourceFetcherHolder>(fetcher));
  }
  lynx::embedder::RegisterEmbedderHostScriptModuleInterceptor();
  auto modules = std::make_shared<lynx::runtime::js::LynxModuleManager>();
  const lynx_group_t default_group{.id = LYNX_SINGLE_GROUP};
  const auto& config = group ? *group : default_group;
  const auto& thread_name = config.js_group_thread_name.empty()
                                ? config.id
                                : config.js_group_thread_name;
  auto standalone = lynx::shell::BTSRuntimeStandalone::InitRuntimeStandalone(
      config.enable_js_group_thread ? thread_name : "", config.id,
      std::make_unique<lynx::shell::NativeFacadeEmptyImpl>(), nullptr, loader,
      modules, nullptr, config.white_board,
      [&modules](const auto& actor, const auto& facade) {
        modules->initBindingPtr(
            modules,
            std::make_shared<lynx::shell::ModuleDelegateImpl>(actor, facade));
      },
      config.preload_js_paths, bytecode_source_url ? bytecode_source_url : "",
      lynx::shell::CalcRuntimeFlags(false, EMBEDDER_USE_QUICKJS, false,
                                    enable_bytecode),
      global_props ? &global_props->template_data->GetValue() : nullptr);
  auto runtime = lynx::fml::MakeRefCounted<lynx_background_runtime_t>();
  runtime->standalone = std::move(standalone);
  runtime->modules = std::move(modules);
  runtime->resource_loader = std::move(loader);
  return runtime.AbandonRef();
}

lynx_background_runtime_t::~lynx_background_runtime_t() {
  if (modules) standalone->DestroyRuntime();
  // Pending JS work still uses the standalone bundle holder.
  auto runner = standalone->GetRuntimeActor()->GetRunner();
  runner->PostTask([holder = std::move(standalone)] {});
}

LYNX_EXTERN_C void lynx_background_runtime_release(
    lynx_background_runtime_t* runtime) {
  if (runtime) runtime->Release();
}

LYNX_EXTERN_C void* lynx_view_get_user_data(lynx_view_t* view) {
  return view->user_data;
}

LYNX_EXTERN_C bool lynx_view_get_devtool_target(lynx_view_t* view,
                                                lynx_devtool_target_t* target) {
  if (!view || !target) {
    return false;
  }
  const int32_t session_id =
      view->lynx_template_renderer->GetDevtoolSessionId();
  if (session_id <= 0) {
    return false;
  }
  view->devtool_target_url =
      view->lynx_template_renderer->GetDevtoolTemplateUrl();
  target->session_id = session_id;
  target->url = view->devtool_target_url.c_str();
  return true;
}

LYNX_EXTERN_C const char* lynx_view_get_webview2_fixed_runtime_path(
    lynx_view_t* view) {
  return view->webview2_fixed_runtime_path.c_str();
}

LYNX_EXTERN_C void lynx_view_add_client(lynx_view_t* view,
                                        lynx_view_client_t* client) {
  if (!client) {
    return;
  }
  view->lynx_view_clients->AddClient(client);
}

LYNX_EXTERN_C void lynx_view_remove_client(lynx_view_t* view,
                                           lynx_view_client_t* client) {
  if (!client) {
    return;
  }
  view->lynx_view_clients->RemoveClient(client);
}

LYNX_EXTERN_C void lynx_view_register_runtime_lifecycle_observer(
    lynx_view_t* view, lynx_runtime_lifecycle_observer_t* observer) {
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  auto runtime_proxy = view->lynx_template_renderer->GetRuntimeProxy();
  static_cast<lynx::shell::LynxBTSRuntimeProxyImpl*>(runtime_proxy.get())
      ->AddLifecycleListener(
          std::make_unique<
              lynx::embedder::LynxRuntimeLifecycleListenerDelegate>(observer));
#endif
}

LYNX_EXTERN_C void lynx_view_preload_font(lynx_view_t* view,
                                          const char* font_family,
                                          const char* src, bool sync) {
  if (!font_family || !src) {
    return;
  }
  if (auto* delegate = view->lynx_ui_renderer->GetUIDelegate()) {
    delegate->PreloadFont(font_family, src, sync);
  }
}

LYNX_EXTERN_C void lynx_view_load_template(lynx_view_t* view,
                                           lynx_load_meta_t* load_meta) {
  lynx::embedder::HostScriptLoadMeta hsr_load =
      lynx::embedder::BeforeEmbedderHostScriptLoadTemplate(view, *load_meta);
  const lynx_load_meta_t* resolved_meta = &hsr_load.meta;
  if (resolved_meta->global_props) {
    view->global_props = resolved_meta->global_props;
    view->lynx_template_renderer->UpdateGlobalProps(
        resolved_meta->global_props->GetValue());
  }
  if (resolved_meta->template_bundle) {
    view->lynx_template_renderer->LoadTemplateBundle(
        resolved_meta->url, *resolved_meta->template_bundle, nullptr,
        resolved_meta->initial_data);
  } else if (resolved_meta->binary_data.data &&
             resolved_meta->binary_data.length > 0) {
    auto source = lynx::base::CopyByteArray(resolved_meta->binary_data.data,
                                            resolved_meta->binary_data.length);
    view->lynx_template_renderer->LoadTemplate(resolved_meta->url,
                                               std::move(source), nullptr,
                                               resolved_meta->initial_data);
  } else if (!resolved_meta->url.empty()) {
    view->lynx_template_renderer->LoadTemplateFromURL(
        resolved_meta->url, resolved_meta->initial_data);
  } else {
    // UNREACHABLE.
  }
}

LYNX_EXTERN_C void lynx_view_load_lynx_ml(lynx_view_t* view, const char* source,
                                          const char* url,
                                          lynx_template_data_t* initial_data) {
#if ENABLE_EMBEDDER_BUILTIN_UI
  if (!source || !url) {
    return;
  }
  view->lynx_template_renderer->LoadLynxML(
      url, source, nullptr,
      initial_data ? initial_data->template_data : nullptr);
#endif
}

LYNX_EXTERN_C void lynx_view_update_data(lynx_view_t* view,
                                         lynx_update_meta_t* update_meta) {
  lynx_update_meta_t hsr_update =
      lynx::embedder::BeforeEmbedderHostScriptUpdateMetaData(view,
                                                             *update_meta);
  const lynx_update_meta_t* resolved_meta = &hsr_update;
  const auto& updated_props = resolved_meta->global_props;
  lynx::lepus::Value global_props;
  if (updated_props && updated_props->GetValue().IsTable()) {
    global_props = lynx::lepus::Value(lynx::lepus::Dictionary::Create());
    if (view->global_props) {
      lynx::tasm::LynxViewDataManager::MergeData(
          global_props, view->global_props->GetValue());
    }
    lynx::tasm::LynxViewDataManager::MergeData(global_props,
                                               updated_props->GetValue());
    view->global_props =
        std::make_shared<lynx::tasm::TemplateData>(global_props, false);
  } else if (!resolved_meta->update_data) {
    return;
  }
  view->lynx_template_renderer->UpdateMetaData(resolved_meta->update_data,
                                               global_props);
}

LYNX_EXTERN_C void lynx_view_reset_data(lynx_view_t* view,
                                        lynx_template_data_t* data) {
  if (data) {
    view->lynx_template_renderer->ResetDataByParsedData(data->template_data);
  }
}

LYNX_EXTERN_C void lynx_view_reload_template(
    lynx_view_t* view, lynx_template_data_t* data,
    lynx_template_data_t* global_props) {
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
  if (view->lynx_logbox_wrapper) {
    view->lynx_logbox_wrapper->OnReload();
  }
#endif
  const bool has_global_props =
      global_props && global_props->template_data &&
      !global_props->template_data->GetValue().IsNil();
  if (has_global_props) {
    view->global_props = global_props->template_data;
  }
  view->lynx_view_clients->OnTemplateReloadStart();
  view->lynx_template_renderer->ReloadTemplate(
      data->template_data, nullptr,
      has_global_props ? view->global_props->GetValue() : lynx::lepus::Value());
}

LYNX_EXTERN_C void lynx_view_send_global_event(lynx_view_t* view,
                                               const char* name,
                                               const char* json) {
  if (name == nullptr) {
    return;
  }
  view->lynx_template_renderer->SendGlobalEvent(
      name, lynx::lepus::jsonValueTolepusValue(json == nullptr ? "" : json));
}

LYNX_EXTERN_C int lynx_view_send_global_event_with_value(lynx_view_t* view,
                                                         const char* name,
                                                         lynx_value arguments) {
  if (!view || !view->lynx_template_renderer || !name ||
      arguments.type != lynx_value_array || !arguments.val_ptr) {
    return 0;
  }
  view->lynx_template_renderer->SendGlobalEvent(
      name, lynx::lepus::Value(nullptr, arguments));
  return 1;
}

LYNX_EXTERN_C void lynx_view_update_screen_metrics(lynx_view_t* view,
                                                   const float& width,
                                                   const float& height,
                                                   const float& pixel_ratio) {
  view->lynx_template_renderer->UpdateScreenMetrics(
      width * pixel_ratio, height * pixel_ratio, pixel_ratio);
  view->lynx_ui_renderer->SetPixelRatio(pixel_ratio);
}

LYNX_EXTERN_C void lynx_view_set_frame(lynx_view_t* view, const float& x,
                                       const float& y, const float& width,
                                       const float& height) {
  float resolved_width = width;
  int32_t resolved_width_mode = 1;
  float resolved_height = height;
  int32_t resolved_height_mode = 1;
  lynx::embedder::BeforeEmbedderHostScriptUpdateViewport(
      view, &resolved_width, &resolved_width_mode, &resolved_height,
      &resolved_height_mode);
  view->lynx_template_renderer->UpdateViewport(
      resolved_width, resolved_width_mode, resolved_height,
      resolved_height_mode, true);
  view->lynx_ui_renderer->SetFrame(x, y, resolved_width, resolved_height);
}

LYNX_EXTERN_C void lynx_view_set_viewport(lynx_view_t* view, float width,
                                          int32_t width_mode, float height,
                                          int32_t height_mode) {
  float resolved_width = width;
  int32_t resolved_width_mode = width_mode;
  float resolved_height = height;
  int32_t resolved_height_mode = height_mode;
  lynx::embedder::BeforeEmbedderHostScriptUpdateViewport(
      view, &resolved_width, &resolved_width_mode, &resolved_height,
      &resolved_height_mode);
  view->lynx_template_renderer->UpdateViewport(
      resolved_width, resolved_width_mode, resolved_height,
      resolved_height_mode, true);
  view->lynx_ui_renderer->SetFrame(0.f, 0.f, resolved_width, resolved_height);
}

LYNX_EXTERN_C void lynx_view_update_screen_metrics_v2(lynx_view_t* view,
                                                      float width, float height,
                                                      float pixel_ratio) {
  lynx_view_update_screen_metrics(view, width, height, pixel_ratio);
}

LYNX_EXTERN_C void lynx_view_set_font_scale(lynx_view_t* view,
                                            const float& font_scale) {
  view->lynx_template_renderer->UpdateFontScale(font_scale);
}

LYNX_EXTERN_C void lynx_view_set_font_scale_v2(lynx_view_t* view,
                                               float font_scale) {
  lynx_view_set_font_scale(view, font_scale);
}

LYNX_EXTERN_C void lynx_view_set_extra_timing(lynx_view_t* view,
                                              lynx_extra_timing_key_t key,
                                              int64_t timestamp_ms) {
  view->lynx_template_renderer->SetExtraTiming(key, timestamp_ms);
}

LYNX_EXTERN_C void lynx_view_set_parent(lynx_view_t* view,
                                        NativeWindow parent) {
  view->lynx_ui_renderer->SetParent(parent);
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
  if (view->lynx_logbox_wrapper) {
    view->lynx_logbox_wrapper->OnHostViewAttached();
  }
#endif
}

LYNX_EXTERN_C NativeWindow lynx_view_get_native_window(lynx_view_t* view) {
  return view->lynx_ui_renderer->GetNativeWindow();
}

LYNX_EXTERN_C bool lynx_view_take_snapshot(lynx_view_t* view, size_t max_width,
                                           size_t max_height, int quality,
                                           lynx_view_snapshot_format_e format,
                                           lynx_view_snapshot_callback callback,
                                           void* context) {
  if (!view || !view->lynx_template_renderer || !callback) {
    return false;
  }

  const char* format_string = nullptr;
  switch (format) {
    case kLynxViewSnapshotFormatPNG:
      format_string = "png";
      break;
    case kLynxViewSnapshotFormatJPEG:
      format_string = "jpeg";
      break;
    default:
      return false;
  }

  auto* renderer = view->lynx_template_renderer.get();
  renderer->TakeSnapshot(
      max_width, max_height, quality, format_string,
      renderer->GetScreenScaleFactor(), GetSnapshotTaskRunner(),
      [callback, context](std::string data, float, float, float, float) {
        callback(context, data.data(), data.size());
      });
  return true;
}

LYNX_CAPI_EXPORT lynx_generic_resource_fetcher_t*
lynx_view_get_generic_resource_fetcher(lynx_view_t* view) {
  if (!view->resource_fetcher_holder) {
    return nullptr;
  }
  auto* fetcher = view->resource_fetcher_holder->GenericFetcher();
  if (fetcher) {
    // Manually increment the ref count before handing the pointer to the
    // outside world. The caller is now responsible for calling
    // release(lynx_generic_resource_fetcher_release).
    lynx_generic_resource_fetcher_ref(fetcher);
  }
  return fetcher;
}

LYNX_EXTERN_C void lynx_view_enter_foreground(lynx_view_t* view) {
  view->lynx_template_renderer->OnEnterForeground();
  view->lynx_ui_renderer->OnEnterForeground();
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  view->extension_factory_->OnEnterForeground();
#endif
}

LYNX_EXTERN_C void lynx_view_enter_background(lynx_view_t* view) {
  view->lynx_template_renderer->OnEnterBackground();
  view->lynx_ui_renderer->OnEnterBackground();
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  view->extension_factory_->OnEnterBackground();
#endif
}

LYNX_EXTERN_C void lynx_view_inject_bubble_event(lynx_view_t* view,
                                                 const char* params) {
  view->lynx_ui_renderer->InjectBubbleEvent(params);
}

LYNX_EXTERN_C void lynx_view_register_native_view(
    lynx_view_t* view, const char* name, lynx_native_view_creator creator,
    void* opaque) {
#if ENABLE_EMBEDDER_BUILTIN_UI
  view->lynx_ui_renderer->RegisterNativeView(name, creator, opaque);
#endif
}

LYNX_EXTERN_C void lynx_view_register_ime_handler(lynx_view_t* view,
                                                  void* ime_handler,
                                                  void* opaque) {
  view->lynx_ui_renderer->RegisterIMEHandler(ime_handler, opaque);
}

LYNX_EXTERN_C void lynx_view_release(lynx_view_t* view) {
  lynx::embedder::UnregisterEmbedderHostScriptView(view);
  view->lynx_ui_renderer->PrepareForDestroy();
  view->user_data = nullptr;
#if ENABLE_EMBEDDER_LITE
  if (view->capi_module_registry) {
    view->capi_module_registry->Detach();
  }
#endif
#if ENABLE_NAPI_BINDING && ENABLE_EMBEDDER_NAPI_MODULE
  // Detach napi modules.
  if (view->lynx_module_manager) {
    view->lynx_module_manager->Detach();
    view->lynx_module_manager.reset();
  }
  if (view->mts_module_factory) {
    view->mts_module_factory->Detach();
  }
  if (view->mts_extension_module_factory) {
    view->mts_extension_module_factory->Detach();
  }
  view->mts_module_factory = nullptr;
  view->mts_extension_module_factory = nullptr;
  view->extension_factory_->OnLynxViewDestroy();
#endif
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
  if (view->lynx_logbox_wrapper) {
    view->lynx_logbox_wrapper->OnDestroy();
    view->lynx_template_renderer->RemoveClient(view->lynx_logbox_wrapper.get());
    view->lynx_logbox_wrapper.reset();
  }
#endif
  // Destroy template renderer and ui renderer.
  view->lynx_template_renderer.reset();
  view->lynx_view_clients.reset();
  view->lynx_ui_renderer.reset();
  delete view;
}

LYNX_EXTERN_C void lynx_view_set_event_simulation_proxy(
    lynx_view_t* view, lynx_emulate_touch_fn callback, void* context) {
  view->lynx_template_renderer->SetEventSimulationCallbacks(callback, nullptr,
                                                            nullptr, context);
}

LYNX_EXTERN_C void lynx_view_set_event_simulation_callbacks(
    lynx_view_t* view, lynx_emulate_touch_fn emulate_touch_callback,
    lynx_focus_fn focus_callback, lynx_insert_text_fn insert_text_callback,
    void* context) {
  view->lynx_template_renderer->SetEventSimulationCallbacks(
      emulate_touch_callback, focus_callback, insert_text_callback, context);
}

LYNX_EXTERN_C void lynx_view_send_touch_event(lynx_view_t* view,
                                              const char* name, int32_t id,
                                              float x, float y, float client_x,
                                              float client_y, float page_x,
                                              float page_y) {
  view->lynx_template_renderer->SendTouchEvent(name, id, x, y, client_x,
                                               client_y, page_x, page_y);
}

LYNX_EXTERN_C int lynx_view_get_node_for_location(lynx_view_t* view, int x,
                                                  int y) {
  return view->lynx_template_renderer->GetNodeForLocation(x, y);
}

LYNX_EXTERN_C void lynx_view_emulate_mouse_event(lynx_view_t* view,
                                                 const char* event_name,
                                                 float x, float y,
                                                 float delta_x, float delta_y) {
  view->lynx_ui_renderer->EmulateMouseEvent(event_name, x, y, delta_x, delta_y);
}

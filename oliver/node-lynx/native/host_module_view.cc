// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/host_module_view.h"

#include <memory>
#include <string>
#include <utility>

#include "core/public/jsb/native_module_factory.h"
#include "oliver/node-lynx/native/headless_native_module_bridge.h"
#include "platform/embedder/lynx_group_priv.h"
#include "platform/embedder/lynx_service/lynx_security_service_priv.h"
#include "platform/embedder/public/capi/lynx_service_center_capi.h"
#include "platform/embedder/resource/lynx_resource_loader_embedder.h"

namespace lynx::node {

HostModuleView::HostModuleView(
    lynx_view_builder_t* builder,
    const std::shared_ptr<NativeModuleBridgeState>& bridge) {
  auto& ui = view.lynx_ui_renderer;
  ui = embedder::LynxUIRenderer::CreateWindowlessUIRenderer(builder);
  if (!ui || !ui->GetUIDelegate()) return;

  embedder::LynxTemplateRenderer::Settings settings;
  settings.screen_size = {builder->screen_size.width,
                          builder->screen_size.height};
  settings.viewport_size = {builder->frame.width, builder->frame.height};
  settings.device_pixel_ratio = builder->screen_size.pixel_ratio;
  settings.has_viewport = builder->has_initial_viewport;
  settings.enable_js = builder->enable_js_runtime;
  settings.use_quickjs = builder->use_quickjs;
  if (auto* group = builder->group) {
    settings.group_id = group->id;
    settings.enable_js_group_thread = group->enable_js_group_thread;
    settings.js_group_thread_name = group->js_group_thread_name;
    settings.preload_js_paths = group->preload_js_paths;
    settings.white_board = group->white_board;
    if (group->enable_canvas && settings.enable_js) {
      settings.canvas_host = ui->GetCanvasHost();
    }
  }

  view.resource_fetcher_holder =
      std::make_shared<embedder::LynxResourceFetcherHolder>(
          builder->generic_fetcher);
  auto loader = std::make_shared<embedder::LynxResourceLoaderEmbedder>();
  loader->SetResourceFetcherHolder(view.resource_fetcher_holder);
  settings.resource_loader = std::move(loader);

  // Both hooks run again on Page.reload. Each shell gets new callback
  // state, and the previous shell's replies are discarded.
  settings.native_module_manager_creator = [bridge] {
    auto manager = std::make_unique<pub::LynxNativeModuleManager>();
    auto factory = std::make_unique<runtime::NativeModuleFactory>();
    InstallMtsModules(bridge, *factory);
    manager->SetModuleFactory(std::move(factory));
    return manager;
  };
  auto& renderer = view.lynx_template_renderer;
  renderer = std::make_unique<embedder::LynxTemplateRenderer>(
      settings, ui->GetUIDelegate(), nullptr, nullptr,
      [bridge](auto, auto, const auto& manager, const auto&) {
        InstallBtsModules(bridge, manager);
      });
  renderer->SetInputEventTarget(ui->GetInputEventTarget());
  renderer->SetTemplateVerification([](uint8_t* data, size_t size,
                                       const std::string& url,
                                       const char** error) {
    auto* service =
        static_cast<lynx_security_service_t*>(lynx_service_get_service(
            lynx_service_get_center_instance(), kServiceTypeSecurity));
    return lynx_security_service_verify_tasm(service, data, size, url.c_str(),
                                             kTypeTemplate, error) == 0;
  });
  renderer->Initialize();
  view.lynx_view_clients = std::make_unique<embedder::LynxViewClients>(&view);
  ui->AddClient(view.lynx_view_clients.get());
  renderer->AddClient(view.lynx_view_clients.get());
  if (settings.has_viewport) {
    renderer->UpdateViewport(builder->frame.width, 1, builder->frame.height, 1,
                             true);
  }
}

HostModuleView::~HostModuleView() {
  if (view.lynx_ui_renderer) view.lynx_ui_renderer->PrepareForDestroy();
  view.lynx_template_renderer.reset();
  view.lynx_view_clients.reset();
  view.lynx_ui_renderer.reset();
}

}  // namespace lynx::node

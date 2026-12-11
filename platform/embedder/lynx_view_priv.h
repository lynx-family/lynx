// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_LYNX_VIEW_PRIV_H_
#define PLATFORM_EMBEDDER_LYNX_VIEW_PRIV_H_

#include <memory>
#include <string>

#include "platform/embedder/core/lynx_template_renderer.h"
#include "platform/embedder/fetcher/lynx_resource_fetcher_holder.h"
#include "platform/embedder/lynx_ui_renderer.h"
#include "platform/embedder/lynx_view_clients.h"
#include "platform/embedder/public/capi/lynx_view_capi.h"
#if ENABLE_EMBEDDER_LITE
#include "platform/embedder/capi_module/lynx_capi_module.h"
#endif
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
#include "platform/embedder/lynx_devtool/logbox/lynx_logbox_wrapper_embedder.h"
#endif

namespace lynx {
namespace embedder {
class ExtensionModuleFactoryImpl;
class LynxMTSExtensionModuleFactoryNAPI;
class LynxMTSModuleFactoryNAPI;
class LynxModuleManagerNAPI;
}  // namespace embedder
}  // namespace lynx

struct lynx_view_t {
  std::unique_ptr<lynx::embedder::LynxTemplateRenderer> lynx_template_renderer =
      nullptr;
  std::unique_ptr<lynx::embedder::LynxViewClients> lynx_view_clients = nullptr;
#if ENABLE_INSPECTOR && LYNX_ENABLE_LOGBOX
  std::unique_ptr<lynx::embedder::LynxLogBoxWrapperEmbedder>
      lynx_logbox_wrapper = nullptr;
#endif
#if ENABLE_NAPI_BINDING
  std::shared_ptr<lynx::embedder::LynxModuleManagerNAPI> lynx_module_manager =
      nullptr;
  lynx::embedder::LynxMTSModuleFactoryNAPI* mts_module_factory = nullptr;
  lynx::embedder::LynxMTSExtensionModuleFactoryNAPI*
      mts_extension_module_factory = nullptr;
  std::shared_ptr<lynx::embedder::ExtensionModuleFactoryImpl>
      extension_factory_ = nullptr;
#endif
#if ENABLE_EMBEDDER_LITE
  std::shared_ptr<lynx::embedder::LynxCapiModuleRegistry> capi_module_registry;
#endif
  std::unique_ptr<lynx::embedder::LynxUIRenderer> lynx_ui_renderer = nullptr;
  std::shared_ptr<lynx::embedder::LynxResourceFetcherHolder>
      resource_fetcher_holder = nullptr;
  std::shared_ptr<lynx::tasm::TemplateData> global_props = nullptr;
  void* user_data = nullptr;
  std::string devtool_target_url;
  std::string webview2_fixed_runtime_path;
#if defined(OS_HARMONY)
  int64_t host_window_id = 0;
#endif
};

#endif  // PLATFORM_EMBEDDER_LYNX_VIEW_PRIV_H_

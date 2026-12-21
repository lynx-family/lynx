// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_LYNX_VIEW_BUILDER_PRIV_H_
#define PLATFORM_EMBEDDER_LYNX_VIEW_BUILDER_PRIV_H_

#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "core/public/page_options.h"
#include "platform/embedder/public/capi/lynx_env_capi.h"
#include "platform/embedder/public/capi/lynx_generic_resource_fetcher_capi.h"
#include "platform/embedder/public/capi/lynx_group_capi.h"
#include "platform/embedder/public/capi/lynx_native_module_capi.h"
#include "platform/embedder/public/capi/lynx_native_view_capi.h"
#include "platform/embedder/public/capi/lynx_view_builder_capi.h"
#if ENABLE_EMBEDDER_LITE
#include "platform/embedder/capi_module/lynx_capi_module.h"
#endif
#if defined(ENABLE_WINDOWLESS)
#include "platform/embedder/windowless/lynx_windowless_renderer_priv.h"
#endif

namespace lynx {
namespace runtime {
class NativeModuleFactory;
}  // namespace runtime
namespace embedder {
struct HarmonyBehaviorArgs;
class LynxUIRenderer;
class LynxVSyncMonitor;
}  // namespace embedder
namespace runtime::js {
class LynxModuleManager;
}  // namespace runtime::js
namespace shell {
class BTSRuntimeStandalone;
}  // namespace shell
}  // namespace lynx

struct lynx_background_runtime_t
    : lynx::fml::RefCountedThreadSafe<lynx_background_runtime_t> {
  // Builder-only targets release this handle without linking lynx_view.cc.
  virtual ~lynx_background_runtime_t();
  std::unique_ptr<lynx::shell::BTSRuntimeStandalone> standalone;
  std::shared_ptr<lynx::runtime::js::LynxModuleManager> modules;
};

struct lynx_view_builder_t {
  std::unique_ptr<lynx::embedder::LynxUIRenderer> (*ui_renderer_creator)(
      lynx_view_builder_t*) = nullptr;
  void* ui_renderer_context = nullptr;
  struct screen_size {
    float width = 0;
    float height = 0;
    float pixel_ratio = 1.0;
  } screen_size;
  struct frame {
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
  } frame;
  bool has_initial_viewport = true;
  float font_scale = 1.0;
  std::optional<uint32_t> default_background_color;
  std::shared_ptr<lynx::embedder::LynxVSyncMonitor> custom_vsync_monitor;

  bool enable_js_runtime = true;
  lynx::fml::RefPtr<lynx_background_runtime_t> background_runtime;
  bool enable_bytecode = false;
  std::string bytecode_source_url;
  lynx::tasm::EmbeddedMode embedded_mode = lynx::tasm::EmbeddedMode::UNSET;
  bool use_quickjs = false;
  bool enable_software_rendering = false;
  lynx_graphics_sharing_mode_e graphics_mode = kLynxGraphicsDedicated;
  lynx_graphics_result_e graphics_result = kLynxGraphicsSuccess;
  lynx_color_space_e color_space = kLynxColorSpaceSRGB;
  std::string icu_data_path;
  std::string webview2_fixed_runtime_path;
  lynx_group_t* group = nullptr;
  NativeWindow parent = nullptr;
#if defined(ENABLE_WINDOWLESS)
  lynx::fml::RefPtr<lynx::embedder::LynxWindowlessRenderer>
      windowless_renderer = nullptr;
#endif
  lynx_generic_resource_fetcher_t* generic_fetcher = nullptr;

  std::unordered_map<std::string, std::pair<napi_module_creator, void*>>
      native_modules;
  std::unordered_map<std::string,
                     std::tuple<extension_module_creator, bool, void*>>
      extension_modules_;
#if ENABLE_EMBEDDER_LITE
  lynx::embedder::LynxCapiModuleMap capi_modules;
#endif
  struct PlatformModuleFactories {
    std::shared_ptr<lynx::runtime::NativeModuleFactory> mts;
    std::shared_ptr<lynx::runtime::NativeModuleFactory> bts;
  };
  const PlatformModuleFactories* platform_module_factories = nullptr;
  std::unordered_map<std::string, std::pair<lynx_native_view_creator, void*>>
      native_view_creators;
  std::shared_ptr<lynx::embedder::HarmonyBehaviorArgs> harmony_behavior_args;

  const char* GetICUDataPath() const {
    return !icu_data_path.empty() ? icu_data_path.c_str()
                                  : lynx_env_get_icu_data_path();
  }

  const char* GetWebView2FixedRuntimePath() const {
    return !webview2_fixed_runtime_path.empty()
               ? webview2_fixed_runtime_path.c_str()
               : nullptr;
  }
};

#endif  // PLATFORM_EMBEDDER_LYNX_VIEW_BUILDER_PRIV_H_

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "base/include/log/logging.h"
#include "build/build_config.h"
#include "platform/embedder/lynx_view_builder_priv.h"
#if ENABLE_EMBEDDER_CUSTOM_VSYNC
#include "platform/embedder/lynx_vsync_monitor_priv.h"
#endif
#include "platform/embedder/native_view/lynx_texture_view.h"

LYNX_EXTERN_C lynx_view_builder_t* lynx_view_builder_create() {
  auto builder = new lynx_view_builder_t();

#if defined(OS_WIN) || defined(OS_MAC)
  lynx_view_builder_register_native_view(
      builder, "x-texture-view",
      [](void* opaque) -> lynx_native_view_t* {
        return (new LynxTextureView(opaque))->native_view();
      },
      nullptr);
#endif
  return builder;
}

LYNX_EXTERN_C void lynx_view_builder_set_screen_size(
    lynx_view_builder_t* builder, const float& width, const float& height,
    const float& pixel_ratio) {
  builder->screen_size.width = width;
  builder->screen_size.height = height;
  builder->screen_size.pixel_ratio = pixel_ratio;
}

LYNX_EXTERN_C void lynx_view_builder_set_frame(lynx_view_builder_t* builder,
                                               const float& x, const float& y,
                                               const float& width,
                                               const float& height) {
  builder->has_initial_viewport = true;
  builder->frame.x = x;
  builder->frame.y = y;
  builder->frame.width = width;
  builder->frame.height = height;
}

LYNX_EXTERN_C void lynx_view_builder_set_font_scale(
    lynx_view_builder_t* builder, const float& scale) {
  builder->font_scale = scale;
}

LYNX_EXTERN_C void lynx_view_builder_set_custom_vsync_monitor(
    lynx_view_builder_t* builder, lynx_vsync_monitor_t* monitor) {
#if ENABLE_EMBEDDER_CUSTOM_VSYNC
  if (builder->custom_vsync_monitor &&
      builder->custom_vsync_monitor->GetCMonitor() == monitor) {
    return;
  }
  builder->custom_vsync_monitor =
      monitor ? std::make_shared<lynx::embedder::LynxVSyncMonitor>(monitor)
              : nullptr;
#endif
}

LYNX_EXTERN_C void lynx_view_builder_set_enable_js_runtime(
    lynx_view_builder_t* builder, bool enable) {
  builder->enable_js_runtime = enable;
}

LYNX_EXTERN_C void lynx_view_builder_set_background_runtime(
    lynx_view_builder_t* builder, lynx_background_runtime_t* runtime) {
  builder->background_runtime =
      lynx::fml::RefPtr<lynx_background_runtime_t>(runtime);
}

LYNX_EXTERN_C void lynx_view_builder_set_user_bytecode(
    lynx_view_builder_t* builder, bool enable, const char* source_url) {
  builder->enable_bytecode = enable;
  builder->bytecode_source_url = source_url ? source_url : "";
}

LYNX_EXTERN_C void lynx_view_builder_set_embedded_mode(
    lynx_view_builder_t* builder, int32_t mode) {
  builder->embedded_mode = static_cast<lynx::tasm::EmbeddedMode>(mode);
}

LYNX_EXTERN_C bool lynx_view_builder_set_color_space(
    lynx_view_builder_t* builder, lynx_color_space_e color_space) {
  if (!builder || (color_space != kLynxColorSpaceSRGB &&
                   color_space != kLynxColorSpaceDisplayP3))
    return false;
  builder->color_space = color_space;
  return true;
}

LYNX_EXTERN_C void lynx_view_builder_set_enable_software_rendering(
    lynx_view_builder_t* builder, bool enable) {
  if (builder) {
    builder->enable_software_rendering = enable;
  }
}

LYNX_EXTERN_C bool lynx_view_builder_set_graphics_sharing_mode(
    lynx_view_builder_t* builder, lynx_graphics_sharing_mode_e mode) {
  if (!builder ||
      (mode != kLynxGraphicsDedicated && mode != kLynxGraphicsShared)) {
    return false;
  }
  builder->graphics_mode = mode;
  return true;
}

LYNX_EXTERN_C lynx_graphics_result_e
lynx_view_builder_get_graphics_result(const lynx_view_builder_t* builder) {
  return builder ? builder->graphics_result : kLynxGraphicsViewAttachFailed;
}

LYNX_EXTERN_C void lynx_view_builder_set_default_background_color(
    lynx_view_builder_t* builder, uint32_t color) {
  builder->default_background_color = color;
}

LYNX_EXTERN_C void lynx_view_builder_set_icu_data_path(
    lynx_view_builder_t* builder, const char* icu_data_path) {
  builder->icu_data_path = icu_data_path ? icu_data_path : "";
}

LYNX_EXTERN_C void lynx_view_builder_set_webview2_fixed_runtime_path(
    lynx_view_builder_t* builder, const char* webview2_fixed_runtime_path) {
  builder->webview2_fixed_runtime_path =
      webview2_fixed_runtime_path ? webview2_fixed_runtime_path : "";
}

LYNX_EXTERN_C void lynx_view_builder_set_lynx_group(
    lynx_view_builder_t* builder, lynx_group_t* group) {
  builder->group = group;
}

LYNX_EXTERN_C void lynx_view_builder_set_parent(lynx_view_builder_t* builder,
                                                NativeWindow parent) {
  builder->parent = parent;
}

LYNX_EXTERN_C void lynx_view_builder_set_windowless_renderer(
    lynx_view_builder_t* builder,
    lynx_windowless_renderer_t* windowless_renderer) {
#if defined(ENABLE_WINDOWLESS)
  builder->windowless_renderer =
      lynx::fml::RefPtr<lynx::embedder::LynxWindowlessRenderer>(
          reinterpret_cast<lynx::embedder::LynxWindowlessRenderer*>(
              windowless_renderer));
#else
  UNIMPLEMENTED();
#endif
}

LYNX_EXTERN_C void lynx_view_builder_set_generic_resource_fetcher(
    lynx_view_builder_t* builder,
    lynx_generic_resource_fetcher_t* generic_fetcher) {
  builder->generic_fetcher = generic_fetcher;
}

LYNX_EXTERN_C void lynx_view_builder_register_native_module(
    lynx_view_builder_t* builder, const char* module_name,
    napi_module_creator module_creator, void* opaque) {
#if ENABLE_EMBEDDER_NAPI_MODULE
  builder->native_modules[module_name] = {module_creator, opaque};
#endif
}

LYNX_EXTERN_C void lynx_view_builder_register_extension_module(
    lynx_view_builder_t* builder, const char* name,
    extension_module_creator creator, bool is_lazy_create, void* opaque) {
#if ENABLE_EMBEDDER_NAPI_MODULE
  builder->extension_modules_.emplace(
      name, std::make_tuple(creator, is_lazy_create, opaque));
#endif
}

LYNX_EXTERN_C void lynx_view_builder_register_native_view(
    lynx_view_builder_t* builder, const char* name,
    lynx_native_view_creator creator, void* opaque) {
#if ENABLE_EMBEDDER_BUILTIN_UI
  builder->native_view_creators[name] = {creator, opaque};
#endif
}

LYNX_EXTERN_C void lynx_view_builder_release(lynx_view_builder_t* builder) {
  delete builder;
}

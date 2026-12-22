// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_BUILDER_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_BUILDER_CAPI_H_

#include <stdint.h>

#include "lynx_background_runtime_capi.h"
#include "lynx_export.h"
#include "lynx_extension_module_types_capi.h"
#include "lynx_generic_resource_fetcher_capi.h"
#include "lynx_group_capi.h"
#include "lynx_native_view_capi.h"
#include "lynx_types.h"
#include "lynx_vsync_monitor_capi.h"
#include "lynx_windowless_renderer_capi.h"

LYNX_EXTERN_C_BEGIN

typedef void* NativeWindow;

typedef struct lynx_view_builder_t lynx_view_builder_t;
LYNX_CAPI_EXPORT lynx_view_builder_t* lynx_view_builder_create();

typedef enum {
  kLynxGraphicsDedicated = 0,
  kLynxGraphicsShared = 1,
} lynx_graphics_sharing_mode_e;

typedef enum {
  kLynxGraphicsSuccess = 0,
  kLynxGraphicsUnsupportedBackend,
  kLynxGraphicsIncompatibleExecutionDomain,
  kLynxGraphicsInitializationFailed,
  kLynxGraphicsWaitTimedOut,
  kLynxGraphicsViewAttachFailed,
} lynx_graphics_result_e;

// Dedicated is the default. Shared currently supports Windows accelerated
// windowless output and DirectComposition windows with a parent HWND, using
// Skity and hardware D3D11. A shared request never
// falls back to dedicated.
// Configure and inspect the builder on its owning thread.
LYNX_CAPI_EXPORT bool lynx_view_builder_set_graphics_sharing_mode(
    lynx_view_builder_t* builder, lynx_graphics_sharing_mode_e mode);
// Checks the configured backend without starting threads or creating devices.
// A supported backend can still fail to initialize on the actual adapter.
LYNX_CAPI_EXPORT bool lynx_view_builder_supports_shared_graphics(
    const lynx_view_builder_t* builder);
// Result of the most recent synchronous view creation on this builder.
LYNX_CAPI_EXPORT lynx_graphics_result_e
lynx_view_builder_get_graphics_result(const lynx_view_builder_t* builder);

// Requests a desktop window output space (default sRGB). Unsupported window
// presenters fall back to sRGB. Windowless output is configured on its
// renderer. Returns false for NULL or an invalid space. Call before creating
// the view.
LYNX_CAPI_EXPORT bool lynx_view_builder_set_color_space(
    lynx_view_builder_t* builder, lynx_color_space_e color_space);

// Sets a custom VSync source before lynx_view_create. Drives script and core
// animation VSync without a system-clock fallback. With a Clay windowless
// renderer, also drives asynchronous raster VSync from initialization.
// Forced frames are unchanged. Host requests may arrive from
// different threads; reply with monotonic start and target timestamps in
// nanoseconds, matching Lynx's monotonic clock origin. Requests may arrive
// before lynx_view_create returns; bind the callback before creating the view.
// Ownership of a non-null monitor transfers to the builder. The builder and all
// views created from it share the source. Replacing, clearing, or releasing the
// builder does not change existing views. The monitor is released when the last
// reference to its source is released. Do not assign the same monitor handle to
// multiple builders or reuse it after replacing or clearing it.
// Has no effect in Lite builds, which use the platform VSync source.
LYNX_CAPI_EXPORT void lynx_view_builder_set_custom_vsync_monitor(
    lynx_view_builder_t* builder, lynx_vsync_monitor_t* monitor);

// Controls whether the LynxView creates and runs a JavaScript runtime.
LYNX_CAPI_EXPORT void lynx_view_builder_set_enable_js_runtime(
    lynx_view_builder_t*, bool enable);

// Retains a prewarmed runtime for the next successful lynx_view_create.
// The view must enable JS and use the same group. A runtime can be attached
// only once. Pass NULL to clear the setting. Call on the UI thread.
LYNX_CAPI_EXPORT void lynx_view_builder_set_background_runtime(
    lynx_view_builder_t* builder, lynx_background_runtime_t* runtime);

// Configures user JavaScript bytecode caching for new runtimes. The optional
// source URL is copied and may be NULL.
LYNX_CAPI_EXPORT void lynx_view_builder_set_user_bytecode(
    lynx_view_builder_t* builder, bool enable, const char* source_url);

// Sets the page's native EmbeddedMode bitmask. Zero selects the default mode.
LYNX_CAPI_EXPORT void lynx_view_builder_set_embedded_mode(
    lynx_view_builder_t* builder, int32_t mode);

// Enables CPU software rendering for a windowed LynxView on macOS (Skia or
// Skity) and Windows (Skia). Windows Skity builds keep hardware rendering.
// Disabled by default. Call before lynx_view_create. Other platforms and
// windowless renderers do not use this setting.
LYNX_CAPI_EXPORT void lynx_view_builder_set_enable_software_rendering(
    lynx_view_builder_t* builder, bool enable);

// Sets the default page background using a non-premultiplied 0xAARRGGBB color.
// For example, 0x00000000 is transparent and 0xFFFFFFFF is opaque white.
// Call before lynx_view_create. The color is retained across page reloads and
// resets; an explicit page CSS background color can override it. If not set,
// the platform's existing default background is preserved.
LYNX_CAPI_EXPORT void lynx_view_builder_set_default_background_color(
    lynx_view_builder_t* builder, uint32_t color);

// Sets the ICU data path for the LynxView being built. This function allows you
// to specify the path to the ICU (International Components for Unicode) data
// file that the LynxView will use for Unicode-related operations such as text
// processing, collation, and formatting. The ICU data is essential for proper
// handling of international text and multilingual support in the LynxView.
LYNX_CAPI_EXPORT void lynx_view_builder_set_icu_data_path(
    lynx_view_builder_t*, const char* icu_data_path);

// Sets the fixed WebView2 runtime path for the LynxView being built. Windows
// WebView native views first try the system WebView2 runtime, then retry with
// this fixed runtime path if the system runtime is unavailable or fails.
LYNX_CAPI_EXPORT void lynx_view_builder_set_webview2_fixed_runtime_path(
    lynx_view_builder_t*, const char* webview2_fixed_runtime_path);

// Associates a Lynx group with the LynxView being built. This function allows
// you to assign a specific Lynx group to the LynxView that is currently under
// construction using the provided builder. The Lynx group can contain shared
// resources, configurations, or state that the LynxView may utilize. By
// associating a Lynx group, the LynxView can inherit and interact with the
// group's context, which can be useful for managing resources and coordinating
// behavior across multiple views.
LYNX_CAPI_EXPORT void lynx_view_builder_set_lynx_group(lynx_view_builder_t*,
                                                       lynx_group_t* group);

// Sets the parent window for the Lynx view being built. This function assigns a
// parent native window to the Lynx view that is being constructed using the
// provided builder. The parent window will contain the Lynx view, and the
// view's position and behavior may be influenced by its parent.
LYNX_CAPI_EXPORT void lynx_view_builder_set_parent(lynx_view_builder_t*,
                                                   NativeWindow parent);

// Sets the windowless renderer for the Lynx view being built. This function
// assigns a windowless renderer to the Lynx view that is being constructed
// using the provided builder. The windowless renderer is responsible for
// rendering the Lynx view without a visible window, which can be useful for
// offscreen rendering or headless scenarios.
LYNX_CAPI_EXPORT void lynx_view_builder_set_windowless_renderer(
    lynx_view_builder_t*, lynx_windowless_renderer_t*);

// generic fetcher.
LYNX_CAPI_EXPORT void lynx_view_builder_set_generic_resource_fetcher(
    lynx_view_builder_t*, lynx_generic_resource_fetcher_t* fetcher);

LYNX_CAPI_EXPORT void lynx_view_builder_release(lynx_view_builder_t* builder);

#if defined(__cplusplus)
// Keep the legacy reference-based entry points available to C++ callers.
// Sets the screen size and pixel ratio for the LynxView being built. This
// function allows you to specify the screen size and pixel ratio of the device
// for the LynxView that is being constructed using the provided builder. The
// screen size affects the layout and rendering of the LynxView, and the pixel
// ratio is used to adjust the rendering quality of high - DPI displays.
LYNX_CAPI_EXPORT void lynx_view_builder_set_screen_size(
    lynx_view_builder_t*, const float& width, const float& height,
    const float& pixel_ratio);

// Set the initial position and size of the LynxView. This function allows you
// to specify the initial position and dimensions of the LynxView being built
// using the provided builder. The position is defined by the `x` and `y`
// coordinates, and the size is defined by the `width` and `height` parameters.
LYNX_CAPI_EXPORT void lynx_view_builder_set_frame(lynx_view_builder_t*,
                                                  const float& x,
                                                  const float& y,
                                                  const float& width,
                                                  const float& height);

// Sets the font scaling ratio for the LynxView being built. This function
// allows you to specify a scaling factor for the font size within the LynxView.
// The text size in the LynxView will be multiplied by this scaling ratio. For
// example, a value of 1.5 will increase the text size by 50%, while 0.8 will
// reduce it by 20%.
LYNX_CAPI_EXPORT void lynx_view_builder_set_font_scale(lynx_view_builder_t*,
                                                       const float& scale);
#endif

// Instance-level extension modules take precedence over global registrations.
// Has no effect when NAPI modules are disabled.
LYNX_CAPI_EXPORT void lynx_view_builder_register_extension_module(
    lynx_view_builder_t* builder, const char* name,
    extension_module_creator creator, bool is_lazy_create, void* opaque);

// Register an instance-level view factory. Has no effect without built-in UI.
LYNX_CAPI_EXPORT void lynx_view_builder_register_native_view(
    lynx_view_builder_t* builder, const char* name,
    lynx_native_view_creator creator, void* opaque);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_BUILDER_CAPI_H_

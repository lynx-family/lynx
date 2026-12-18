// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_CAPI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "base/include/value/lynx_value_types.h"
#include "lynx_export.h"
#include "lynx_load_meta_capi.h"
#include "lynx_update_meta_capi.h"
#include "lynx_view_builder_capi.h"
#include "lynx_view_client_capi.h"

LYNX_EXTERN_C_BEGIN

// LynxView is the main entry point for rendering and interacting with Lynx.
// It provides methods for loading and rendering templates, updating data, and
// sending events. Users should call lynx_view_release() to release the LynxView
// when it is no longer needed.
//
// All operations, including release, must run on the host UI thread.
typedef struct lynx_view_t lynx_view_t;

typedef struct lynx_devtool_target_t {
  int32_t session_id;
  // Owned by the LynxView and valid until the next target query or release.
  const char* url;
} lynx_devtool_target_t;

typedef void (*lynx_view_snapshot_callback)(void* context,
                                            const char* base64_data,
                                            size_t data_size);

typedef enum lynx_view_snapshot_format_e {
  kLynxViewSnapshotFormatPNG = 0,
  kLynxViewSnapshotFormatJPEG,
} lynx_view_snapshot_format_e;

// Create lynx view with builder.
// On iOS, the builder must have a windowless renderer; otherwise returns NULL.
LYNX_CAPI_EXPORT lynx_view_t* lynx_view_create(lynx_view_builder_t* builder,
                                               void* user_data);
LYNX_CAPI_EXPORT void* lynx_view_get_user_data(lynx_view_t*);

// Register lifecycle event observer for LynxView. The client passed in is the
// structure implemented by user and registered to the LynxView instance is used
// to obtain the callbacks of each process in the LynxView lifecycle.
LYNX_CAPI_EXPORT void lynx_view_add_client(lynx_view_t* view,
                                           lynx_view_client_t* client);
LYNX_CAPI_EXPORT void lynx_view_remove_client(lynx_view_t* view,
                                              lynx_view_client_t* client);

// Returns false until this LynxView is attached to the DebugRouter.
LYNX_CAPI_EXPORT bool lynx_view_get_devtool_target(
    lynx_view_t*, lynx_devtool_target_t* target);

// Get the fixed WebView2 runtime path configured by the builder. Returns an
// empty string if no fixed runtime path was configured.
LYNX_CAPI_EXPORT const char* lynx_view_get_webview2_fixed_runtime_path(
    lynx_view_t*);

// Preloads a font from a path or URL. Clay caches fonts by family across views.
// For first layout, call with sync=true before lynx_view_load_template.
// Synchronous fetchers must complete without waiting on the UI thread.
// Asynchronous loading does not delay template execution.
LYNX_CAPI_EXPORT void lynx_view_preload_font(lynx_view_t* view,
                                             const char* font_family,
                                             const char* src, bool sync);

// Using LynxLoadMeta to render LynxView, it is the main entrance for the client
// to load Lynx templates.
// Loading retains the bundle and data; the caller still owns their handles.
LYNX_CAPI_EXPORT void lynx_view_load_template(lynx_view_t* view,
                                              lynx_load_meta_t* meta);

// Using LynxUpdateMeta to update LynxView, it is the main entrance for the
// client to update template data.
LYNX_CAPI_EXPORT void lynx_view_update_data(lynx_view_t* view,
                                            lynx_update_meta_t* meta);

// Clears the current page data before applying the replacement data.
LYNX_CAPI_EXPORT void lynx_view_reset_data(lynx_view_t* view,
                                           lynx_template_data_t* data);

// Reload the template of the LynxView with the given data. This function
// reloads the template of the specified LynxView using the provided template
// data and global properties. It can be used when you need to refresh the view
// with updated data or different template configurations.
// A non-null global_props value replaces the current global props. A null
// handle or value keeps the current global props.
LYNX_CAPI_EXPORT void lynx_view_reload_template(
    lynx_view_t* view, lynx_template_data_t* data,
    lynx_template_data_t* global_props);

// Send global events to the front end through the client, and the front end can
// listen to the event through GlobalEventEmitter.
// The JSON string contains the event argument array.
LYNX_CAPI_EXPORT void lynx_view_send_global_event(lynx_view_t* view,
                                                  const char* name,
                                                  const char* json);
// Sends a portable lynx_value array as positional event arguments, without JSON
// conversion. Runtime-backed extended values are not supported. The caller
// keeps ownership and may release arguments after this call. Queued work
// retains it. Returns 1 when accepted, or 0 for a null view/name or a non-array
// argument.
LYNX_CAPI_EXPORT int lynx_view_send_global_event_with_value(
    lynx_view_t* view, const char* name, lynx_value arguments);
// Measure modes are 0 for indefinite, 1 for definite, and 2 for at-most.
// Dimensions use the UI backend's coordinate system.
LYNX_CAPI_EXPORT void lynx_view_set_viewport(lynx_view_t* view, float width,
                                             int32_t width_mode, float height,
                                             int32_t height_mode);
// Screen dimensions are in logical pixels. The pixel ratio converts them to
// physical pixels. Same behavior as lynx_view_update_screen_metrics, with
// dimensions and pixel ratio passed by value for C callers.
LYNX_CAPI_EXPORT void lynx_view_update_screen_metrics_v2(lynx_view_t* view,
                                                         float width,
                                                         float height,
                                                         float pixel_ratio);
// Same behavior as lynx_view_set_font_scale, with the font scaling ratio passed
// by value for C callers.
LYNX_CAPI_EXPORT void lynx_view_set_font_scale_v2(lynx_view_t* view,
                                                  float font_scale);

typedef int32_t lynx_extra_timing_key_t;
enum {
  kLynxExtraTimingUnknown = -1,
  kLynxExtraTimingOpenTime = 1,
  kLynxExtraTimingContainerInitStart = 2,
  kLynxExtraTimingContainerInitEnd = 3,
  kLynxExtraTimingPrepareTemplateStart = 4,
  kLynxExtraTimingPrepareTemplateEnd = 5,
};

// Records a positive Unix timestamp in milliseconds for a known key.
// Has no effect in embedded mode.
LYNX_CAPI_EXPORT void lynx_view_set_extra_timing(lynx_view_t* view,
                                                 lynx_extra_timing_key_t key,
                                                 int64_t timestamp_ms);

// Set the parent window of the LynxView.
LYNX_CAPI_EXPORT void lynx_view_set_parent(lynx_view_t*, NativeWindow parent);

// Get the native window of the LynxView.
LYNX_CAPI_EXPORT NativeWindow lynx_view_get_native_window(lynx_view_t*);

// Takes an asynchronous snapshot of the LynxView. The encoded image is
// returned as Base64 data through the callback.
LYNX_CAPI_EXPORT bool lynx_view_take_snapshot(
    lynx_view_t*, size_t max_width, size_t max_height, int quality,
    lynx_view_snapshot_format_e format, lynx_view_snapshot_callback callback,
    void* context);

// Get the generic resource fetcher of the LynxView. This function increases the
// reference count of the returned fetcher. The caller assumes ownership and is
// responsible for calling `lynx_generic_resource_fetcher_release` to release
// it when no longer needed.
LYNX_CAPI_EXPORT lynx_generic_resource_fetcher_t*
lynx_view_get_generic_resource_fetcher(lynx_view_t*);

// Instruct the LynxView to enter the foreground state. This function should be
// called when the LynxView becomes visible or active again after being in the
// background. It may trigger necessary operations such as resuming animations,
// reloading resources, or updating the UI.
LYNX_CAPI_EXPORT void lynx_view_enter_foreground(lynx_view_t* view);

// Instruct the LynxView to enter the background state. This function should be
// called when the LynxView is about to become hidden or inactive, such as when
// the app is sent to the background. It may trigger operations like pausing
// animations, releasing resources, or saving the current state to ensure
// efficient resource usage and a smooth transition when the view returns to the
// foreground.
LYNX_CAPI_EXPORT void lynx_view_enter_background(lynx_view_t* view);

// Send bubble event to lynx view. This function is only used by test bench to
// replay the bubble event.
LYNX_CAPI_EXPORT void lynx_view_inject_bubble_event(lynx_view_t*,
                                                    const char* params);

// Register Input Method Editor (IME) handler for the LynxView.
// When registering IME (handler != NULL), the provided handler will be invoked
// to handle keyboard events. When releasing IME (handler == NULL), the IME
// will be hidden and no further keyboard events will be sent.
LYNX_CAPI_EXPORT void lynx_view_register_ime_handler(lynx_view_t* view,
                                                     void* handler,
                                                     void* opaque);

// Users should call lynx_view_release() to release the LynxView when it is no
// longer needed. Do not call from a view client callback; schedule release on
// the host UI thread after the callback and its enclosing API call return.
LYNX_CAPI_EXPORT void lynx_view_release(lynx_view_t* view);

// Callback type for event simulation (devtool).
typedef void (*lynx_emulate_touch_fn)(void* context, const char* event_type,
                                      int x, int y, const char* button,
                                      float delta_x, float delta_y,
                                      int modifiers, int click_count);
typedef void (*lynx_focus_fn)(void* context, int node_id);
typedef void (*lynx_insert_text_fn)(void* context, const char* text);

// Set event simulation proxy for devtool. The callback will be invoked to
// emulate touch/mouse events. Pass NULL callback to clear the proxy.
LYNX_CAPI_EXPORT void lynx_view_set_event_simulation_proxy(
    lynx_view_t* view, lynx_emulate_touch_fn callback, void* context);

// Set all event simulation callbacks for devtool. This additive API preserves
// the touch-only setter above for existing C API consumers.
LYNX_CAPI_EXPORT void lynx_view_set_event_simulation_callbacks(
    lynx_view_t* view, lynx_emulate_touch_fn emulate_touch_callback,
    lynx_focus_fn focus_callback, lynx_insert_text_fn insert_text_callback,
    void* context);

LYNX_CAPI_EXPORT void lynx_view_send_touch_event(lynx_view_t* view,
                                                 const char* name, int32_t id,
                                                 float x, float y,
                                                 float client_x, float client_y,
                                                 float page_x, float page_y);

LYNX_CAPI_EXPORT int lynx_view_get_node_for_location(lynx_view_t* view, int x,
                                                     int y);

LYNX_CAPI_EXPORT void lynx_view_emulate_mouse_event(lynx_view_t* view,
                                                    const char* event_name,
                                                    float x, float y,
                                                    float delta_x,
                                                    float delta_y);

#if defined(__cplusplus)
// Keep the legacy reference-based entry points available to C++ callers.
// Update the screen metrics of the LynxView. This function allows you to modify
// the screen-related properties of an existing LynxView, including the screen
// width, height, and pixel ratio.
LYNX_CAPI_EXPORT void lynx_view_update_screen_metrics(lynx_view_t*,
                                                      const float& width,
                                                      const float& height,
                                                      const float& pixel_ratio);

// Updates the position and size of the LynxView. This function allows you to
// change the position and dimensions of an existing LynxView. The position is
// defined by the `x` and `y` coordinates of the top-left corner of the view,
// and the size is defined by the `width` and `height` parameters.
LYNX_CAPI_EXPORT void lynx_view_set_frame(lynx_view_t*, const float& x,
                                          const float& y, const float& width,
                                          const float& height);

// Changing the font scaling ratio in client settings will automatically change
// the text size.
LYNX_CAPI_EXPORT void lynx_view_set_font_scale(lynx_view_t*,
                                               const float& font_scale);
#endif

// EXPERIMENTAL API.
// Loads a LynxML source document with initial template data. LynxML is a
// single-file template format that is parsed and built into a template bundle
// at load time. Both this API and the LynxML format may change in future
// releases. The initial data may be null. Has no effect without built-in UI.
LYNX_CAPI_EXPORT void lynx_view_load_lynx_ml(
    lynx_view_t*, const char* source, const char* url,
    lynx_template_data_t* initial_data);

typedef struct lynx_runtime_lifecycle_observer_t
    lynx_runtime_lifecycle_observer_t;

// Registers an observer for runtime attach and detach events.
// Without NAPI modules, this call does not retain or notify the observer.
LYNX_CAPI_EXPORT void lynx_view_register_runtime_lifecycle_observer(
    lynx_view_t*, lynx_runtime_lifecycle_observer_t*);

// Register an instance-level view factory. Has no effect without built-in UI.
LYNX_CAPI_EXPORT void lynx_view_register_native_view(
    lynx_view_t*, const char* name, lynx_native_view_creator creator,
    void* opaque);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VIEW_CAPI_H_

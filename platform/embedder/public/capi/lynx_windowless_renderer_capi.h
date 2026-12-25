// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_WINDOWLESS_RENDERER_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_WINDOWLESS_RENDERER_CAPI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lynx_export.h"
#include "lynx_types.h"

LYNX_EXTERN_C_BEGIN

/* ----- Global UI Task Runner Configuration ----- */
// These APIs provide a way to inject a host-provided task runner for Lynx's
// global UI thread. This is useful when embedding Lynx in a windowless mode
// where the host wants to control the UI thread execution.
//
// These functions are process-global and should be called only once, before
// any windowless renderer is created. After the first windowless renderer is
// initialized, subsequent calls will have no effect.

// Callback function type for checking if the current thread is the UI thread.
// Should return true if the calling thread is the UI thread where tasks should
// be executed.
typedef bool (*lynx_windowless_ui_task_runner_runs_on_current_thread_callback)(
    void* user_data);

// Callback function type for posting a task to the UI thread.
// The target_time_nanos is the absolute time (in nanoseconds since epoch)
// when the task should be executed.
typedef void (*lynx_windowless_ui_task_runner_post_task_callback)(
    lynx_task_t task, uint64_t target_time_nanos, void* user_data);

// Configuration structure for the global UI task runner.
// This structure must be zero-initialized before use.
typedef struct lynx_windowless_ui_task_runner_config_t {
  // The size of this struct. Must be set to
  // sizeof(lynx_windowless_ui_task_runner_config_t).
  size_t struct_size;
  // User data pointer that will be passed to the callbacks.
  void* user_data;
  // Callback to check if current thread is UI thread.
  lynx_windowless_ui_task_runner_runs_on_current_thread_callback
      runs_on_current_thread_callback;
  // Callback to post a task to the UI thread.
  lynx_windowless_ui_task_runner_post_task_callback post_task_callback;
} lynx_windowless_ui_task_runner_config_t;

// Configures the global UI task runner for windowless mode.
// This function must be called before creating any windowless renderer.
// Returns true if the configuration was successfully set, false if it was
// already set or UIThread has already been initialized.
LYNX_CAPI_EXPORT bool lynx_windowless_set_global_ui_task_runner(
    const lynx_windowless_ui_task_runner_config_t* config);

// Runs a UI task that was posted via the global UI task runner.
// This function should be called by the host on the UI thread.
// Returns true if the task was found and executed successfully.
LYNX_CAPI_EXPORT bool lynx_windowless_run_ui_task(lynx_task_t task);

/* ----- End of Global UI Task Runner Configuration ----- */

// The type of the windowless renderer.
typedef enum lynx_windowless_renderer_type_e {
  // The software renderer type that renders content on CPU.
  // Desktop Skity builds use ANGLE SwiftShader and require the software
  // rendering build option and its Vulkan runtime libraries.
  kRendererTypeSoftware = 0,
  // The GL renderer type that renders content with host OpenGL context.
  // Unlike kRendererTypeGLDirect, this renderer type will be running as a
  // bitmap uploader, underneath will render view using a SharedImageSink and
  // readback GPU memory to a CPU bitmap. It may be SLOW for large views, but
  // all components will work well.
  kRendererTypeGL,
  // The GL renderer type that renders content with host OpenGL context.
  // This renderer type will be running directly on the host OpenGL context, it
  // can speed normal UI rendering, but components using external textures like
  // video or canvas maybe NOT work.
  kRendererTypeGLDirect,
  // The accelerated renderer type that uses shared texture.
  kRendererTypeAccelerated,
} lynx_windowless_renderer_type_e;

// Forward declaration of the windowless renderer structure.
// This is an opaque type that represents the internal implementation
// of the windowless renderer. Users should not directly access its
// fields but instead use the provided API functions to interact with it.
typedef struct lynx_windowless_renderer_t lynx_windowless_renderer_t;

// Creates a new windowless handler instance.
// This function is the entry point for initializing a windowless handler
// with the specified type and optional user data. The finalizer function
// will be called when the renderer is released.
LYNX_CAPI_EXPORT lynx_windowless_renderer_t*
lynx_windowless_renderer_create_with_finalizer(
    lynx_windowless_renderer_type_e type, void* user_data,
    void (*finalizer)(lynx_windowless_renderer_t*, void*));

// Display P3 is supported on macOS and Windows. The default is sRGB.
// Configure before attaching the renderer to a view. The returned pixels or
// native texture handles use this immutable encoding. The host must present
// them with matching color management; native handles do not carry it on all
// platforms. Returns false after initialization or for invalid arguments.
LYNX_CAPI_EXPORT bool lynx_windowless_renderer_set_color_space(
    lynx_windowless_renderer_t* renderer, lynx_color_space_e color_space);
LYNX_CAPI_EXPORT lynx_color_space_e
lynx_windowless_renderer_get_color_space(lynx_windowless_renderer_t* renderer);

LYNX_CAPI_EXPORT void* lynx_windowless_renderer_get_user_data(
    lynx_windowless_renderer_t*);

// Optional platform-driven synchronous composition for windowless embedders.
// Currently validated only on the Linux windowless backend. Other platforms
// have not been validated and are not guaranteed to work. API presence and a
// successful configuration request do not guarantee backend compatibility.
// Configure before building the LynxView. Call these APIs on the host/platform
// thread, which also runs UI tasks in the windowless implementation.
// Invalidation is delivered there too. Defer preparation and draw requests
// to a later host-loop iteration; do not call them reentrantly from this
// callback.
typedef void (*on_invalidate)(lynx_windowless_renderer_t*);
// Disabled by default. Returns true when the configuration is accepted.
// Must be configured before creating the LynxView; later requests return false.
// Disabling before creation also clears the invalidation callback.
// This does not validate the rendering backend. Hosts must check preparation
// and the result supplied to each draw callback.
LYNX_CAPI_EXPORT bool lynx_windowless_renderer_set_sync_compositor(
    lynx_windowless_renderer_t*, bool enabled);
// Disabled by default. In synchronous composition, demand_draw_hw waits
// asynchronously for tracked image src loads before building the frame.
// When enabled, src and placeholder use the target decode size when known
// and the original image size otherwise. Placeholder loads do not delay a draw.
// CSS background images load normally and do not delay a draw, so the frame
// may be delivered before its background image is ready. Animated images wait
// only for their initial decode. Failed and cancelled loads stop delaying
// the draw. After one second, drawing proceeds with the available resources.
// Timed-out loads continue without delaying subsequent draws.
// prepare_frame is unchanged.
// Configure before creating the LynxView, in either order with
// set_sync_compositor. Returns false for a null or locked renderer or a
// renderer type other than GLDirect. Only Skity builds support enabling
// this option; on other builds, enabled=true returns false.
// TODO: Include SVG image sources in the wait.
LYNX_CAPI_EXPORT bool
lynx_windowless_renderer_set_wait_for_resources_before_draw(
    lynx_windowless_renderer_t* renderer, bool enabled);
// Registers the notification for new frame work in synchronous composition.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_invalidate(
    lynx_windowless_renderer_t*, on_invalidate);
// Build UI and execute layout-dependent methods, without drawing on Raster.
// Call this to complete layout-dependent methods while collecting inputs.
// Call on the host/UI thread with no draw in progress. Returns false when
// unavailable or UI preparation remains incomplete. This does not replace UI
// preparation inside a draw request.
// frame_time_ns is a timestamp in nanoseconds in the renderer's monotonic
// clock domain, not wall time. For export, anchor
// timeline offsets to that clock and use the same timestamp for all preparation
// and draw calls for a frame. Zero is passed through; negative values return
// false. This signature changes the C ABI and requires a matching SDK binary.
LYNX_CAPI_EXPORT bool lynx_windowless_renderer_prepare_frame(
    lynx_windowless_renderer_t*, int64_t frame_time_ns);
// Completion of one GLDirect synchronous draw request.
typedef enum lynx_windowless_draw_result_e {
  // Raster finished issuing the draw. GPU work and host readback may still be
  // pending. The callback supplies frame information with GL current.
  kLynxWindowlessDrawSubmitted = 0,
  // The request completed without a reported draw. No frame is supplied; this
  // does not indicate that a previous frame can be reused.
  kLynxWindowlessDrawNoOutput,
  // The request was not started: the renderer/mode is unavailable, the calling
  // thread is incorrect.
  kLynxWindowlessDrawRejected,
  // A draw was reported, but no usable presented frame was produced.
  // No frame is supplied.
  kLynxWindowlessDrawFailed,
  // View teardown cancelled the request before its result was delivered.
  kLynxWindowlessDrawCancelled,
} lynx_windowless_draw_result_e;

// Borrowed metadata, valid only during a successful callback. FBO names belong
// to the current Raster GL context, not to a reader's shared context. The host
// owns the backing storage and must retain it and prevent the target from being
// reused or overwritten until its readback finishes.
typedef struct lynx_windowless_gl_frame_info_t {
  uint32_t fbo;
  int32_t width;
  int32_t height;
} lynx_windowless_gl_frame_info_t;

typedef void (*lynx_windowless_draw_callback)(
    void* user_data, lynx_windowless_draw_result_e result,
    const lynx_windowless_gl_frame_info_t* frame_info);

// Request a draw in GLDirect synchronous mode after loading the template
// or bundle. Call on the host/UI thread with a pumped event loop and a non-null
// callback, and keep user_data alive through its invocation.
// Each call with a non-null callback invokes it exactly once, including
// rejected requests. The host must serialize requests: submit the next draw
// only after receiving the previous callback. Overlapping requests are
// unsupported. Host readback and encoding may continue while the next draw
// runs, provided the host prevents reuse of targets whose readback has not
// finished. Callbacks run directly on the thread that determines the result;
// rejection and no-output may invoke it before this function returns. The host
// dispatches its continuation to the appropriate thread. Successful submission
// runs after the draw returns, on Raster with GL current, instead of calling
// on_gl_present. The host may fence/flush and queue readback there (or read
// synchronously for one FBO). It must not wait for host-thread work, reenter
// draw APIs or destroy the view from the callback. Submission does not mean
// GPU/readback completion. No-output/failure runs on the thread where
// preparation or drawing completes. Cancellation runs on the UI thread during
// view teardown. For every result other than kLynxWindowlessDrawSubmitted,
// frame_info is NULL and no GL context is guaranteed. Hosts should post their
// own continuation to their event loop.
// frame_time_ns follows the prepare_frame timestamp contract; a negative value
// rejects the request through the callback. This signature changes the C ABI
// and requires a matching SDK binary.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_demand_draw_hw(
    lynx_windowless_renderer_t* renderer, int64_t frame_time_ns,
    lynx_windowless_draw_callback callback, void* user_data);

/* ----- Callbacks for GL renderer type ----- */
// The callback function type for making the current context. Returns true if
// the context is made successfully.
typedef bool (*on_gl_make_current)(lynx_windowless_renderer_t*);
// The callback function type for clearing the current context. Returns true if
// the context is cleared successfully.
typedef bool (*on_gl_clear_current)(lynx_windowless_renderer_t*);
// The callback function type for presenting the rendered content. The return
// value indicates success of the present call.
typedef bool (*on_gl_present)(lynx_windowless_renderer_t*);
// The callback function type for creating a framebuffer object. Returns the
// framebuffer object if the creation is successful.
typedef uint32_t (*on_gl_create_fbo)(lynx_windowless_renderer_t*, int w, int h);
// The callback function type for resolving the GL procedure. Returns the
// procedure address if the resolution is successful.
typedef void* (*on_gl_proc_resolver)(lynx_windowless_renderer_t*, const char*);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_gl_make_current(
    lynx_windowless_renderer_t*, on_gl_make_current);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_gl_clear_current(
    lynx_windowless_renderer_t*, on_gl_clear_current);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_gl_present(
    lynx_windowless_renderer_t*, on_gl_present);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_gl_create_fbo(
    lynx_windowless_renderer_t*, on_gl_create_fbo);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_gl_proc_resolver(
    lynx_windowless_renderer_t*, on_gl_proc_resolver);
/* ----- Callbacks for GL renderer type ----- */

/* ----- Callbacks for Software renderer type ----- */
// The callback function type for presenting the rendered content when the
// renderer is in software mode. The return value indicates success of the
// present call.
// Pixels are 8-bit premultiplied, with the top row first. Skity with
// SwiftShader returns RGBA on all desktop platforms; Skia returns RGBA on macOS
// and BGRA on Windows/Linux. Use on_software_present_v2 to receive the actual
// pixel format. row_bytes is the byte stride of a row. The engine owns
// allocation; copy it during the callback if it is needed afterwards.
typedef bool (*on_software_present)(lynx_windowless_renderer_t*,
                                    const void* allocation, size_t row_bytes,
                                    size_t height);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_software_present(
    lynx_windowless_renderer_t*, on_software_present);

// Like on_software_present, with the actual pixel format of this frame.
// Rows are top-down. The allocation is valid only during the callback.
typedef bool (*on_software_present_v2)(lynx_windowless_renderer_t*,
                                       const void* allocation, size_t row_bytes,
                                       size_t height,
                                       lynx_color_type_e color_type);
// Bind before creating the view. If both callbacks are bound, only v2 is
// invoked, including when it returns false. Passing NULL restores the legacy
// callback. Change bindings only when rendering is not in progress.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_software_present_v2(
    lynx_windowless_renderer_t*, on_software_present_v2);
/* ----- Callbacks for Software renderer type ----- */

/* ----- Callbacks for accelerated renderer type ----- */
typedef bool (*on_accelerated_present)(lynx_windowless_renderer_t*);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_accelerated_present(
    lynx_windowless_renderer_t*, on_accelerated_present);

// Gets the accelerated paint info of the windowless renderer. The accelerated
// paint info used for presenting on screen is generally obtained by calling
// from the host's render thread. Returns true if the call is successful, false
// otherwise.
LYNX_CAPI_EXPORT bool lynx_windowless_renderer_get_accelerated_paint_info(
    lynx_windowless_renderer_t*, lynx_accelerated_paint_info_t* paint_info);
/* ----- Callbacks for accelerated renderer type ----- */

// The callback function type for posting a task to the main thread.
// The task is a function pointer that will be executed on the main thread.
// The interval_nanoseconds is the time interval in nanoseconds at which the
// task should be executed.
typedef void (*on_post_task)(lynx_windowless_renderer_t*, lynx_task_t task,
                             uint64_t interval_nanoseconds);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_on_post_task(
    lynx_windowless_renderer_t*, on_post_task);

// Runs a task on the main thread.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_run_task(
    lynx_windowless_renderer_t*, lynx_task_t task);

// Sends a pointer event to the windowless renderer.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_send_pointer_event(
    lynx_windowless_renderer_t*, lynx_pointer_event_t* event);
// Sends a key event to the windowless renderer.
LYNX_CAPI_EXPORT void lynx_windowless_renderer_send_key_event(
    lynx_windowless_renderer_t*, lynx_key_event_t* event);

/* ----- Callbacks for platform function ----- */
typedef const char* (*get_clipboard_data)(lynx_windowless_renderer_t*);
typedef void (*set_clipboard_data)(lynx_windowless_renderer_t*,
                                   const char* data);
typedef void (*activate_system_cursor)(lynx_windowless_renderer_t*,
                                       lynx_cursor_type_e type,
                                       const char* path);
typedef void (*show_text_input)(lynx_windowless_renderer_t*, bool show);
typedef void (*update_caret_position)(lynx_windowless_renderer_t*, float x,
                                      float y, float width, float height);
typedef void (*set_cursor_position)(lynx_windowless_renderer_t*, int position);
typedef void (*set_marked_text_rect)(lynx_windowless_renderer_t*, float x,
                                     float y, float width, float height);
typedef void (*set_editable_transform)(lynx_windowless_renderer_t*,
                                       const float transform_matrix[16]);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_get_clipboard_data(
    lynx_windowless_renderer_t*, get_clipboard_data);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_set_clipboard_data(
    lynx_windowless_renderer_t*, set_clipboard_data);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_activate_system_cursor(
    lynx_windowless_renderer_t*, activate_system_cursor);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_show_text_input(
    lynx_windowless_renderer_t*, show_text_input);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_update_caret_position(
    lynx_windowless_renderer_t*, update_caret_position);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_set_cursor_position(
    lynx_windowless_renderer_t*, set_cursor_position);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_set_marked_text_rect(
    lynx_windowless_renderer_t*, set_marked_text_rect);
LYNX_CAPI_EXPORT void lynx_windowless_renderer_bind_set_editable_transform(
    lynx_windowless_renderer_t*, set_editable_transform);
/* ----- Callbacks for platform function ----- */

LYNX_CAPI_EXPORT void lynx_windowless_renderer_release(
    lynx_windowless_renderer_t*);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_WINDOWLESS_RENDERER_CAPI_H_

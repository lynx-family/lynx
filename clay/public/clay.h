// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_PUBLIC_CLAY_H_
#define CLAY_PUBLIC_CLAY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef CLAY_LIBRARY_IMPLEMENTATION

// Add visibility/export annotations when building the library.
#ifdef _WIN32
#define CLAY_EXPORT __declspec(dllexport)
#else
#define CLAY_EXPORT __attribute__((visibility("default")))
#endif

#else  // CLAY_LIBRARY_IMPLEMENTATION

#ifdef _WIN32
#define CLAY_EXPORT __declspec(dllimport)
#else
#define CLAY_EXPORT
#endif

#endif  // CLAY_LIBRARY_IMPLEMENTATION

#if defined(__cplusplus)
#define CLAY_EXTERN_C extern "C"
#define CLAY_EXTERN_C_BEGIN CLAY_EXTERN_C {
#define CLAY_EXTERN_C_END }
#else  // defined(__cplusplus)
#define CLAY_EXTERN_C
#define CLAY_EXTERN_C_BEGIN
#define CLAY_EXTERN_C_END
#endif  // defined(__cplusplus)

CLAY_EXTERN_C_BEGIN

//------------------------------------------------------------------------------
// Handles
//------------------------------------------------------------------------------

// IOSurfaceRef on Darwin
// D3DSharedHandle on Win
typedef void* ClaySharedImageNativeHandle;

/// id<MTLDevice> in Metal
typedef void* ClayMetalDeviceHandle;

/// id<MTLCommandQueue> in Metal
typedef void* ClayMetalCommandQueueHandle;

/// ID3D11Device* in D3D
typedef void* ClayD3DDeviceHandle;

/// id<MTLTexture> in Metal
typedef void* ClayMetalTextureHandle;

/// ID3D11Texture2D* in D3D
typedef void* ClayD3DTextureHandle;

//------------------------------------------------------------------------------
// Callbacks
//------------------------------------------------------------------------------
typedef void (*ClayVoidCallback)(void* /* user data */);
typedef bool (*ClayBoolCallback)(void* /* user data */);
typedef void (*ClayDestructionCallback)(const void* /* ptr */,
                                        void* /* user_data */);
typedef void (*ClayKeyEventCallback)(bool /* handled */, void* /* user_data */);
typedef void (*ClayNetLoadResultCallback)(size_t request_seq, bool success,
                                          const uint8_t* data, size_t length);

//------------------------------------------------------------------------------
// Host VSync (Android and iOS)
//------------------------------------------------------------------------------
/// Opaque source handle; never dereference it.
typedef struct ClayCustomVSyncMonitor* ClayCustomVSyncMonitorRef;
/// Reply with monotonic nanoseconds, target >= start. Android uses
/// CLOCK_MONOTONIC. iOS uses std::chrono::steady_clock's epoch, matching
/// fml::TimePoint::Now(). Convert timestamps from other clock origins into this
/// timebase before replying. Echo request_data unchanged; never dereference or
/// free it. Late and duplicate replies are ignored.
typedef void (*ClayVSyncReply)(void* request_data, int64_t frame_start_time_ns,
                               int64_t frame_target_time_ns);
/// Requests and replies may run on any thread. Register the request and return
/// promptly; reply on the next host tick. Unanswered requests have no system
/// VSync fallback.
typedef void (*ClayVSyncRequest)(void* user_data, ClayVSyncReply reply,
                                 void* request_data);

/// Creates a source for Clay's asynchronous compositor and its Lynx consumers.
/// Configure LynxUIRendererClayCreator (Android) or LynxUIRendererCreatorClay
/// (iOS) with setCustomVSyncMonitorHandle before View creation. On iOS, a
/// Creator source is written into the View builder before renderer creation,
/// with a warning if a builder monitor is overwritten. An unconfigured Creator
/// leaves the builder setting intact; with neither configured, system VSync
/// applies. Clearing the Creator does not restore a builder already
/// overwritten. Select an asynchronous Clay mode. Do not supply a pre-created
/// LynxBackgroundRuntime or shared logic executor; keep the same source when
/// reusing Core engines. Callers enforce these constraints.
/// Returns an owned handle, or NULL for a missing request/exhausted handles.
/// On failure, user_data stays caller-owned. On success, finalizer (if
/// provided) runs on any thread after all source references are released.
CLAY_EXPORT ClayCustomVSyncMonitorRef ClayCreateCustomVSyncMonitor(
    void* user_data, ClayVSyncRequest request, ClayVoidCallback finalizer);

/// Returns an independently owned handle to the same source.
/// Use the returned value, which may differ; input ownership is unchanged.
/// Returns NULL for invalid/released input or exhausted handles.
/// Creator configuration already retains its own source reference.
CLAY_EXPORT ClayCustomVSyncMonitorRef
ClayRetainCustomVSyncMonitor(ClayCustomVSyncMonitorRef monitor);

/// Releases one owned handle. Pair each successful Create/Retain
/// with one call. Release is safe after
/// either platform Creator's setCustomVSyncMonitorHandle returns successfully,
/// even before View creation: the Creator retains its own source reference.
/// Complete all borrowing calls before release; never use the handle
/// afterwards.
CLAY_EXPORT void ClayReleaseCustomVSyncMonitor(
    ClayCustomVSyncMonitorRef monitor);

//------------------------------------------------------------------------------
// Enumerations
//------------------------------------------------------------------------------
typedef enum {
  kClaySharedImageBackingPixelFormatNative8888,  // BGRA8888
  kClaySharedImageBackingPixelFormatRGBA8,
} ClaySharedImageBackingPixelFormat;

typedef enum {
  kClaySharedImageBackingTypeIOSurface,      /// Darwin
  kClaySharedImageBackingTypeCVPixelBuffer,  /// Darwin
  kClaySharedImageBackingTypeD3DTexture,     /// Windows
  kClaySharedImageBackingTypeNativeImage,    /// Harmony
  kClaySharedImageBackingTypeShmImage,       /// Linux
  kClaySharedImageBackingTypeAngleShmImage,  /// Linux software rendering
  kClaySharedImageBackingTypeEGLImage,  /// Android, process-local EGLImageKHR
  kClaySharedImageBackingTypeAHardwareBuffer,  /// Android, AHardwareBuffer*
} ClaySharedImageBackingType;

typedef enum {
  /// CGL on OSX
  /// ANGLE on Windows, DO NOT use unless you are using the same ANGLE library
  /// EGL on Android
  kClaySharedImageRepresentationTypeGL,
  kClaySharedImageRepresentationTypeMetal,  /// OSX and iOS
  kClaySharedImageRepresentationTypeD3D,    /// Windows
  kClaySharedImageRepresentationTypeVulkan,
  kClaySharedImageRepresentationTypeShm,
} ClaySharedImageRepresentationType;

typedef enum {
  // In single buffer mode
  // the user must call ClaySharedImageSinkReleaseFront after read
  kClaySharedImageSinkBufferModeSingleBuffer,
  kClaySharedImageSinkBufferModeDoubleBuffer,
  kClaySharedImageSinkBufferModeTripleBuffer,
} ClaySharedImageSinkBufferMode;

/// The format of image ecodeing.
typedef enum { kClayImageFormatPNG, kClayImageFormatJPEG } ClayImageFormat;

//------------------------------------------------------------------------------
// The headless of embebbder.
typedef enum {
  kClayPointerPhaseCancel,
  /// The pointer, which must have been down (see kDown), is now up.
  ///
  /// For touch, this means that the pointer is no longer in contact with the
  /// screen. For a mouse, it means the last button was released. Note that if
  /// any other buttons are still pressed when one button is released, that
  /// should be sent as a kMove rather than a kUp.
  kClayPointerPhaseUp,
  /// The pointer, which must have been been up, is now down.
  ///
  /// For touch, this means that the pointer has come into contact with the
  /// screen. For a mouse, it means a button is now pressed. Note that if any
  /// other buttons are already pressed when a new button is pressed, that
  /// should be sent as a kMove rather than a kDown.
  kClayPointerPhaseDown,
  /// The pointer moved while down.
  ///
  /// This is also used for changes in button state that don't cause a kDown or
  /// kUp, such as releasing one of two pressed buttons.
  kClayPointerPhaseMove,
  /// The pointer is now sending input to Clay. For instance, a mouse has
  /// entered the area where the Clay content is displayed.
  ///
  /// A pointer should always be added before sending any other events.
  kClayPointerPhaseAdd,
  /// The pointer is no longer sending input to Clay. For instance, a mouse
  /// has left the area where the Clay content is displayed.
  ///
  /// A removed pointer should no longer send events until sending a new kAdd.
  kClayPointerPhaseRemove,
  /// The pointer moved while up.
  kClayPointerPhaseHover,
  /// A pan/zoom started on this pointer.
  kClayPointerPhasePanZoomStart,
  /// The pan/zoom updated.
  kClayPointerPhasePanZoomUpdate,
  /// The pan/zoom ended.
  kClayPointerPhasePanZoomEnd,
} ClayPointerPhase;

typedef enum {
  kClayPointerSignalKindNone,
  kClayPointerSignalKindScroll,
  kClayPointerSignalKindScrollInertiaCancel,
  kClayPointerSignalKindScale,
} ClayPointerSignalKind;

typedef enum {
  kClayPointerDeviceKindMouse = 1,
  kClayPointerDeviceKindTouch,
  kClayPointerDeviceKindStylus,
  kClayPointerDeviceKindTrackpad,
  kClayPointerDeviceKindInvertedStylus,
} ClayPointerDeviceKind;

/// Flags for the `buttons` field of `ClayPointerEvent` when `device_kind`
/// is `kClayPointerDeviceKindMouse`.
typedef enum {
  kClayPointerMouseButtonsMousePrimary = 1 << 0,
  kClayPointerMouseButtonsMouseSecondary = 1 << 1,
  kClayPointerMouseButtonsMouseMiddle = 1 << 2,
  kClayPointerMouseButtonsMouseBack = 1 << 3,
  kClayPointerMouseButtonsMouseForward = 1 << 4,
  /// If a mouse has more than five buttons, send higher bit shifted values
  /// corresponding to the button number: 1 << 5 for the 6th, etc.
} ClayPointerMouseButtons;

typedef enum {
  kClayKeyEventTypeUp = 1,
  kClayKeyEventTypeDown,
  kClayKeyEventTypeRepeat,
} ClayKeyEventType;

typedef enum {
  kClayEventTypeUnknown = 0,

  // touch events
  kClayEventTypeTouchStart,
  kClayEventTypeTouchMove,
  kClayEventTypeTouchCancel,
  kClayEventTypeTouchEnd,
  kClayEventTypeTap,
  kClayEventTypeLongPress,

  // mouse events
  kClayEventTypeMouseDown,
  kClayEventTypeMouseUp,
  kClayEventTypeMouseMove,
  kClayEventTypeMouseClick,
  kClayEventTypeMouseDoubleClick,
  kClayEventTypeMouseLongPress,
  kClayEventTypeMouseEnter,
  kClayEventTypeMouseOver,
  kClayEventTypeMouseLeave,
  // mouse drag and drop events
  kClayEventTypeDragEnter,
  kClayEventTypeDragOver,
  kClayEventTypeDragLeave,
  kClayEventTypeDrop,

  // wheel event
  kClayEventTypeWheel,

  // trackpad event
  kClayEventTypePanZoom,

  // key events
  kClayEventTypeKeyDown,
  kClayEventTypeKeyUp,
  // animation events
  kClayEventTypeAnimationStart,
  kClayEventTypeAnimationRepeat,
  kClayEventTypeAnimationEnd,
  kClayEventTypeAnimationCancel,
  kClayEventTypeTransitionStart,
  kClayEventTypeTransitionEnd,
  kClayEventTypeTransitionCancel,
} ClayEventType;

//------------------------------------------------------------------------------
// structs
//------------------------------------------------------------------------------
typedef struct ClaySize {
  uint32_t width;
  uint32_t height;
} ClaySize;

typedef struct ClayDataHolder {
  size_t size;
  const void* ptr;
  void* user_data;
  ClayDestructionCallback destruction_callback;
} ClayDataHolder;

typedef struct ClayPointer {
  typedef enum {
    kClayPointerTypeVoidPtr = 0,  // Internal usage. Invalid pointer
    kClayPointerTypeTransform,
    kClayPointerTypeExternal,
    kClayPointerTypeFilter,
    kClayPointerTypeBoxShadow,
  } ClayPointerType;

  // Type of the pointer.
  ClayPointerType type;
  void* pointer;
} ClayPointer;

typedef struct ClayTransformation {
  /// horizontal scale factor
  float scaleX;
  /// horizontal skew factor
  float skewX;
  /// horizontal translation
  float transX;
  /// vertical skew factor
  float skewY;
  /// vertical scale factor
  float scaleY;
  /// vertical translation
  float transY;
  /// input x-axis perspective factor
  float pers0;
  /// input y-axis perspective factor
  float pers1;
  /// perspective scale factor
  float pers2;
} ClayTransformation;

/// The container of native handle
typedef struct ClayCanvasView* ClayCanvasViewRef;

typedef struct ClaySharedImage* ClaySharedImageRef;

typedef struct ClayFenceSync* ClayFenceSyncRef;

typedef struct ClaySharedImageSink* ClaySharedImageSinkRef;

typedef struct ClaySharedImageSinkAccessor* ClaySharedImageSinkAccessorRef;

typedef struct ClaySharedImageGLRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageGLRepresentationConfig).
  size_t struct_size;
  /// An optional parameter used on Windows ANGLE to support multiple ANGLE
  /// binaries, must be `eglGetProcAddress` proc address
  void* get_proc_address;
} ClaySharedImageGLRepresentationConfig;

typedef struct ClaySharedImageVKRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageVKRepresentationConfig).
  size_t struct_size;
  void* physical_device;
  void* device;
  void* queue;
} ClaySharedImageVKRepresentationConfig;

typedef struct ClaySharedImageMetalRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageMetalRepresentationConfig).
  size_t struct_size;
  ClayMetalDeviceHandle device;
  ClayMetalCommandQueueHandle command_queue;
} ClaySharedImageMetalRepresentationConfig;

typedef struct ClaySharedImageD3DRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageD3DRepresentationConfig).
  size_t struct_size;
  ClayD3DDeviceHandle device;
} ClaySharedImageD3DRepresentationConfig;

typedef struct ClaySharedImageShmRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageShmRepresentationConfig).
  size_t struct_size;
} ClaySharedImageShmRepresentationConfig;

typedef struct ClaySharedImageRepresentationConfig {
  /// The size of this struct. Must be
  /// sizeof(ClaySharedImageRepresentationConfig).
  size_t struct_size;
  ClaySharedImageRepresentationType type;
  union {
    ClaySharedImageGLRepresentationConfig gl_config;
    ClaySharedImageMetalRepresentationConfig metal_config;
    ClaySharedImageD3DRepresentationConfig d3d_config;
    ClaySharedImageVKRepresentationConfig vk_config;
    ClaySharedImageShmRepresentationConfig shm_config;
  };
} ClaySharedImageRepresentationConfig;

typedef struct ClayMetalTexture {
  /// The size of this struct. Must be sizeof(ClayMetalTexture).
  size_t struct_size;
  /// id<MTLTexture> in Metal
  /// The value is owned by engine, user must retain to persist it.
  ClayMetalTextureHandle texture;
  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;
  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
} ClayMetalTexture;

typedef struct ClayD3DTexture {
  /// The size of this struct. Must be sizeof(ClayD3DTexture).
  size_t struct_size;
  /// ID3D11Texture2D* in D3D
  /// The value is owned by engine, user must retain to persist it.
  ClayD3DTextureHandle texture;
  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;
  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
} ClayD3DTexture;

typedef struct ClayOpenGLTexture {
  /// The size of this struct. Must be sizeof(ClayOpenGLTexture).
  size_t struct_size;
  /// Target texture of the active texture unit (example GL_TEXTURE_2D or
  /// GL_TEXTURE_RECTANGLE).
  uint32_t target;
  /// The name of the texture.
  uint32_t name;
  /// The texture format (example GL_RGBA8).
  uint32_t format;
  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;
  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
  /// Optional parameters for texture height/width, default is 0, non-zero means
  /// the texture has the specified width/height. Usually, when the texture type
  /// is GL_TEXTURE_RECTANGLE, we need to specify the texture width/height to
  /// tell the embedder to scale when rendering.
  ClaySize size;
} ClayOpenGLTexture;

typedef struct ClayVulkanImage {
  /// The size of this struct. Must be sizeof(ClayVulkanImage).
  size_t struct_size;
  void* vulkan_image;
  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;
  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
} ClayVulkanImage;

typedef struct ClayOpenGLFramebuffer {
  /// The size of this struct. Must be sizeof(ClayOpenGLFramebuffer).
  size_t struct_size;

  /// The target of the color attachment of the frame-buffer. For example,
  /// GL_TEXTURE_2D or GL_RENDERBUFFER.
  uint32_t target;

  /// The name of the framebuffer.
  uint32_t name;

  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;

  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
} ClayOpenGLFramebuffer;

typedef struct ClaySharedMemoryImage {
  /// The size of this struct. Must be sizeof(ClaySharedMemoryImage).
  size_t struct_size;

  /// The fd of the shared memory
  int shm_fd;

  /// The size of the shared image.
  int32_t width;
  int32_t height;

  /// User data to be returned on the invocation of the destruction callback.
  void* user_data;

  /// The callback invoked by the engine when it no longer needs this backing
  /// store.
  ClayVoidCallback destruction_callback;
} ClaySharedMemoryImage;

typedef struct ClaySharedImageReadResult {
  /// The size of this struct. Must be sizeof(ClaySharedImageReadResult).
  size_t struct_size;
  ClaySharedImageRepresentationType type;
  union {
    ClayOpenGLTexture opengl_texture;
    ClayMetalTexture metal_texture;
    ClayD3DTexture d3d_texture;
    ClayVulkanImage vulkan_image;
    ClaySharedMemoryImage shm_image;
  };
} ClaySharedImageReadResult;

typedef struct ClaySharedImageWriteResult {
  /// The size of this struct. Must be sizeof(ClaySharedImageWriteResult).
  size_t struct_size;
  ClaySharedImageRepresentationType type;
  union {
    ClayOpenGLFramebuffer opengl_framebuffer;
    ClayMetalTexture metal_texture;
    ClayD3DTexture d3d_texture;
    ClaySharedMemoryImage shm_image;
  };
} ClaySharedImageWriteResult;

/// Currently only support RGBA8 bitmap with premultiplied alpha
typedef struct ClayBitmap {
  size_t struct_size;
  uint32_t width;
  uint32_t height;
  ClayDataHolder pixels;
} ClayBitmap;

typedef struct ClayPointerEvent {
  /// The size of this struct. Must be sizeof(ClayPointerEvent).
  size_t struct_size;
  ClayPointerPhase phase;
  /// The timestamp at which the pointer event was generated.
  size_t timestamp;
  /// The x coordinate of the pointer event in physical pixels.
  double x;
  /// The y coordinate of the pointer event in physical pixels.
  double y;
  /// An optional device identifier. If this is not specified, it is assumed
  /// that the embedder has no multi-touch capability.
  int32_t device;
  ClayPointerSignalKind signal_kind;
  /// The x offset of the scroll in physical pixels.
  double scroll_delta_x;
  /// The y offset of the scroll in physical pixels.
  double scroll_delta_y;
  /// The type of the device generating this event.
  /// Backwards compatibility note: If this is not set, the device will be
  /// treated as a mouse, with the primary button set for `kDown` and `kMove`.
  /// If set explicitly to `ClayPointerDeviceKind::kMouse`, you must set the
  /// correct buttons.
  ClayPointerDeviceKind device_kind;
  /// The buttons currently pressed, if any.
  int64_t buttons;
  /// The x offset of the pan/zoom in physical pixels.
  double pan_x;
  /// The y offset of the pan/zoom in physical pixels.
  double pan_y;
  /// The scale of the pan/zoom, where 1.0 is the initial scale.
  double scale;
  /// The rotation of the pan/zoom in radians, where 0.0 is the initial angle.
  double rotation;
  /// Whether the event is triggered by the touchpad
  size_t is_precise_scroll;
} ClayPointerEvent;

/// A structure to represent a key event.
typedef struct ClayKeyEvent {
  /// The size of this struct. Must be sizeof(ClayKeyEvent).
  size_t struct_size;
  /// The timestamp at which the key event was generated.
  double timestamp;
  /// The event kind.
  ClayKeyEventType type;
  /// The USB HID code for the physical key of the event.
  ///
  /// For the full definition and list of pre-defined physical keys, see
  /// `PhysicalKeyboardKey` from the framework.
  ///
  /// The only case that `physical` might be 0 is when this is an empty event.
  uint64_t physical;
  /// The key ID for the logical key of this event.
  ///
  /// For the full definition and a list of pre-defined logical keys, see
  /// `LogicalKeyboardKey` from `clay/ui/event/keyboard_key.h`.
  ///
  /// The only case that `logical` might be 0 is when this is an empty event.
  uint64_t logical;
  /// Null-terminated character input from the event. Can be null. Ignored for
  /// up events.
  const char* character;
  /// True if this event does not correspond to a native event.
  ///
  /// The embedder is likely to skip events and/or construct new events that do
  /// not correspond to any native events in order to conform the regularity
  /// of events (as documented in `ClayKeyEvent`). An example is when a key
  /// up is missed due to loss of window focus, on a platform that provides
  /// query to key pressing status, the embedder might realize that the key has
  /// been released at the next key event, and should construct a synthesized up
  /// event immediately before the actual event.
  ///
  /// An event being synthesized means that the `timestamp` might greatly
  /// deviate from the actual time when the event occurs physically.
  bool synthesized;
} ClayKeyEvent;

/// This information is passed to the headless when requesting a frame buffer
/// object.
typedef struct ClayFrameInfo {
  /// The size of this struct. Must be sizeof(ClayFrameInfo).
  size_t struct_size;
  /// The size of the surface that will be backed by the fbo.
  uint32_t width;
  uint32_t height;
} ClayFrameInfo;

/// Callback for when a frame buffer object is requested.
typedef uint32_t (*ClayFrameInfoCallback)(
    void* /* user data */, const ClayFrameInfo* /* frame info */);
typedef void* (*ClayProcResolver)(void* /* user data */,
                                  const char* /* name */);

typedef bool (*ClaySoftwarePresentCallback)(void* /* user data */,
                                            const void* /* allocation */,
                                            size_t /* row bytes */,
                                            size_t /* height */);

typedef bool (*ClaySoftwarePresentCallbackV2)(
    void* /* user data */, const void* /* allocation */, size_t /* row bytes */,
    size_t /* height */, ClaySharedImageBackingPixelFormat /* pixel format */);

/// RGB primaries and transfer function of pixel values. Both spaces use the
/// sRGB transfer function and a D65 white point. Pixel format alone does not
/// specify a color space. Zero-initialized configurations use sRGB.
typedef enum {
  kClayColorSpaceSRGB = 0,
  kClayColorSpaceDisplayP3 = 1,
} ClayColorSpace;

typedef struct ClayOpenGLRendererConfig {
  /// The size of this struct. Must be sizeof(ClayOpenGLRendererConfig).
  size_t struct_size;
  ClayBoolCallback make_current;
  ClayBoolCallback clear_current;
  /// Specifying `present` is required. The return value indicates success of
  /// the present call.
  ClayBoolCallback present;
  /// Specifying the `fbo_callback` or is required. The return value indicates
  /// the id of the frame buffer object that will obtain the gl
  /// surface from.
  ClayFrameInfoCallback fbo_callback;
  ClayProcResolver gl_proc_resolver;

  /// ATTENTION
  /// Host GL mode is very limited. In most cases, you should use
  /// ClayHardwareRendererConfig instead of host gl mode.
  ///
  /// If enable_shared_image_sink is true, host GL will be running as a bitmap
  /// uploader, underneath will render view using a SharedImageSink
  /// and readback GPU memory to a CPU bitmap. It may be SLOW for large views,
  /// but all components will work well.
  ///
  /// Disable shared image sink will disable the CPU bitmap readback, it can
  /// speed normal UI rendering, but components using external textures like
  /// video or canvas can NOT work.
  bool enable_shared_image_sink;
  ClaySharedImageSinkBufferMode
      shared_image_sink_buffer_mode;  // double buffer by default
  /// Encoding written to the host FBO. The host must present it in this space.
  ClayColorSpace color_space;
} ClayOpenGLRendererConfig;

typedef struct ClayHardwareRendererConfig {
  /// The size of this struct. Must be sizeof(ClayHardwareRendererConfig).
  size_t struct_size;
  ClaySharedImageSinkRef sink_ref;
  bool disable_partial_repaint;
} ClayHardwareRendererConfig;

typedef struct ClaySoftwareRendererConfig {
  /// The size of this struct. Must be sizeof(ClaySoftwareRendererConfig).
  size_t struct_size;
  /// The callback presented to the embedder to present a fully populated buffer
  /// to the user. Pixels are top-down, premultiplied RGBA8888 for SwiftShader
  /// and native N32 for Skia. The buffer is owned by the engine and must be
  /// copied in this callback if needed.
  ClaySoftwarePresentCallback present_callback;
  /// Optional callback with the actual pixel format. Takes precedence over
  /// present_callback, including when it returns false. The buffer lifetime
  /// and top-down row order are the same as for present_callback.
  ClaySoftwarePresentCallbackV2 present_callback_v2;
  /// Encoding of presented pixels. The host owns display color management.
  ClayColorSpace color_space;
} ClaySoftwareRendererConfig;

typedef enum {
  /// ClayOpenGLRendererConfig
  /// Use Host envrionment passed OpenGL callbacks
  kClayRendererTypeHostGL,

  /// ClayHardwareRendererConfig
  kClayRendererTypeOpenGL,  /// native GL
  /// Metal is only supported on Darwin platforms (macOS / iOS).
  /// iOS version >= 10.0 (device), 13.0 (simulator)
  /// macOS version >= 10.14
  kClayRendererTypeMetal,
  kClayRendererTypeVulkan,

  /// ClaySoftwareRendererConfig
  kClayRendererTypeSoftware,
} ClayRendererType;

typedef struct ClayHeadlessRendererConfig {
  ClayRendererType type;
  union {
    ClayOpenGLRendererConfig opengl;
    ClayHardwareRendererConfig hardware;
    ClaySoftwareRendererConfig software;
  };
} ClayHeadlessRendererConfig;

typedef struct ClayTaskRunner_* ClayTaskRunner;

typedef struct ClayTask {
  ClayTaskRunner runner;
  uint64_t task;
} ClayTask;

typedef void (*ClayTaskRunnerPostTaskCallback)(ClayTask /* task */,
                                               uint64_t /* target time nanos */,
                                               void* /* user data */);

/// An interface used by the Headless engine to execute tasks at the target time
/// on a specified thread. There should be a 1-1 relationship between a thread
/// and a task runner. It is undefined behavior to run a task on a thread that
/// is not associated with its task runner.
typedef struct ClayTaskRunnerDescription {
  /// The size of this struct. Must be sizeof(ClayTaskRunnerDescription).
  size_t struct_size;
  void* user_data;
  /// May be called from any thread. Should return true if tasks posted on the
  /// calling thread will be run on that same thread.
  ClayBoolCallback runs_task_on_current_thread_callback;
  /// May be called from any thread.
  ClayTaskRunnerPostTaskCallback post_task_callback;
  /// A unique identifier for the task runner. If multiple task runners service
  /// tasks on the same thread, their identifiers must match.
  size_t identifier;
} ClayTaskRunnerDescription;

//------------------------------------------------------------------------------
// SharedImage
//------------------------------------------------------------------------------
CLAY_EXPORT ClaySharedImageRef ClayCreateSharedImage(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size);
CLAY_EXPORT ClaySharedImageRef ClayCreateSharedImageFromHandle(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClaySharedImageNativeHandle handle);
/// Creates an image with immutable color-space metadata. This does not convert
/// pixel values. Producers must write pixels in the declared color space.
/// Returns NULL for an invalid color space or unsupported backing.
CLAY_EXPORT ClaySharedImageRef ClayCreateSharedImageWithColorSpace(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClayColorSpace color_space);
/// Imports pixels in the declared space without modifying the native handle's
/// metadata. The declaration must agree with the producer's pixel values.
CLAY_EXPORT ClaySharedImageRef ClayCreateSharedImageFromHandleWithColorSpace(
    ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, const ClaySize* size,
    ClaySharedImageNativeHandle handle, ClayColorSpace color_space);
/// Returns sRGB for NULL. Native handle export does not carry this metadata;
/// consumers must also query the color space when exporting a handle.
CLAY_EXPORT ClayColorSpace
ClaySharedImageGetColorSpace(ClaySharedImageRef shared_image_ref);
CLAY_EXPORT ClaySharedImageRef
ClayRetainSharedImage(ClaySharedImageRef shared_image_ref);
CLAY_EXPORT void ClayReleaseSharedImage(ClaySharedImageRef shared_image_ref);
/// Get backing type, format and the native handle from ClaySharedImage
/// The returned handle is not owned. Users must retain the value to persist it.
/// But it's safe to use the handle whenever the shared_image_ref is valid.
/// Android EGLImage handles are borrowed from that image and must not be
/// destroyed by the consumer. Import them on the same EGLDisplay as the
/// producer.
CLAY_EXPORT void ClaySharedImageGetBacking(
    ClaySharedImageRef shared_image_ref, ClaySharedImageBackingType* out_type,
    ClaySharedImageBackingPixelFormat* out_format,
    ClaySharedImageNativeHandle* out_handle);

CLAY_EXPORT void ClaySharedImageGetSize(ClaySharedImageRef shared_image_ref,
                                        ClaySize* out);

/// The transformation matrix maps (u, v, 1) to the final tex coord
/// We use OpenGL texture coordinates(Bottom-Left Origin, +Y up) as the
/// standard coordinate system.
///
/// By default, the transformation matrix is the identity matrix.
///
/// For example, to use the graphics buffer as an Skia Image
/// ```
/// auto image = SkImages::BorrowTextureFrom(
///   context, tex,
///   GrSurfaceOrigin::kBottomLeft_GrSurfaceOrigin, kRGBA_8888_SkColorType,
///   kPremul_SkAlphaType, nullptr)
/// if (!transform.isIdentity()) {
///   sk_sp<SkShader> shader = image->makeShader(SkTileMode::kRepeat,
///     SkTileMode::kRepeat,
///     sampling,
///     transform);
///
///   SkPaint paintWithShader = paint;
///   paintWithShader.setShader(shader);
///   context.canvas->drawRect(SkRect::MakeWH(1, 1), paintWithShader);
/// } else {
///   context.canvas->drawImage(image, 0, 0, sampling, paint);
/// }
/// ```
CLAY_EXPORT void ClaySharedImageGetTransformation(
    ClaySharedImageRef shared_image_ref, ClayTransformation* out);
/// Write the transformation to the graphics buffer
/// usually used after a cpu or gpu write
CLAY_EXPORT void ClaySharedImageSetTransformation(
    ClaySharedImageRef shared_image_ref,
    const ClayTransformation* transformation);

CLAY_EXPORT ClayFenceSyncRef
ClayCreateExternalFenceSync(ClayVoidCallback wait_callback,
                            ClayVoidCallback delete_callback, void* user_data);

/// Blocking CPU wait. Android EGL fences use EGL_FOREVER_KHR (no timeout).
/// An imported event without an error-reporting buffer can wait indefinitely
/// if its signal is never submitted. Use Poll for a nonblocking query.
/// Metal errors and unsubmitted command buffers fail without waiting.
/// A null fence is already complete. False indicates a synchronization error.
CLAY_EXPORT bool ClayFenceSyncClientWait(ClayFenceSyncRef fence_sync);

/// Nonblocking synchronization reports completion separately from establishing
/// GPU order or transferring ownership of an exported resource.
typedef enum {
  kClayFenceSyncSignaled,
  kClayFenceSyncPending,
  kClayFenceSyncUnsupported,
  kClayFenceSyncFailed,
  kClayFenceSyncSuccess,
} ClayFenceSyncResult;

/// Return Signaled, Pending or Failed. Zero requests an immediate check.
/// Explicit ClientWait passes UINT64_MAX. Honor the supplied budget, as Clay
/// cannot interrupt a callback. Public Poll and ServerWait never invoke it.
/// Failed permanently disqualifies this storage for managed producer reuse.
/// Retain resources used by outstanding GPU reads until they are safe to free,
/// even if the sink is destroyed. The optional finalizer runs once on destroy.
typedef ClayFenceSyncResult (*ClayFenceWaitCallback)(void* user_data,
                                                     uint64_t timeout_ns);
CLAY_EXPORT ClayFenceSyncRef ClayCreateExternalFenceSyncWithStatus(
    ClayFenceWaitCallback wait, ClayVoidCallback destroy, void* user_data);

typedef enum {
  kClayFenceSyncImportNativeFD,
  kClayFenceSyncImportMetalSharedEvent,
} ClayFenceSyncImportType;

typedef struct {
  size_t struct_size;
  ClayFenceSyncImportType type;
  /// Android sync_file FD (>= 0). Ownership transfers only on Success.
  /// No current EGL display or context is required.
  int native_fence_fd;
  /// Apple: borrowed id<MTLSharedEvent> and its target value. Submit the
  /// signal after the last read before handing off the fence. Higher values
  /// must also cover that read. Supply a committed id<MTLCommandBuffer>
  /// optionally for error observation. Clay retains both supplied objects.
  void* metal_shared_event;
  uint64_t metal_event_value;
  void* metal_command_buffer;
} ClayFenceSyncImportInfo;

/// Import a consumer dependency without CPU waiting. Zero-initialize input,
/// set struct_size and the selected fields. Transfer the resulting fence to
/// ReleaseFront or UpdateFront, or destroy it. On Android do not close or
/// reuse the transferred FD. On failure all inputs remain caller-owned.
/// Unsupported backend/capability returns Unsupported. Invalid inputs or
/// creation errors return Failed. Both clear *out and require another proof
/// of completion before reuse. Never pass a failed import as a null fence.
/// If the producer cannot enqueue a wait, Clay checks completion
/// without blocking and retains an unresolved dependency on the backing.
/// A queued GPU wait cannot report subsequent asynchronous device errors.
CLAY_EXPORT ClayFenceSyncResult ClayFenceSyncImport(
    const ClayFenceSyncImportInfo* input, ClayFenceSyncRef* out);

/// Never waits for CPU completion or invokes an external CPU wait callback.
/// A null fence is Signaled. Metal buffers not yet committed report Failed.
/// Unsupported/Failed never mean ready.
/// Android Vulkan fences query vkGetFenceStatus without waiting.
/// Linux EGL fences (libepoxy or ANGLE) use zero-timeout EGL queries; keep the
/// producing EGLDisplay initialized until every fence has been destroyed.
/// Apple GL fences use zero-timeout queries on a retained private shared
/// context; the caller need not have a current GL context. Legacy production
/// may finish GPU work if sync creation is unavailable, preserving ClientWait.
/// Poll, ServerWait and Export never invoke that blocking fallback.
/// SurfaceTexture fences describe commands after updateTexImage or submitted
/// reads. They cannot predict whether a subsequent updateTexImage will block.
CLAY_EXPORT ClayFenceSyncResult ClayFenceSyncPoll(ClayFenceSyncRef fence_sync);

typedef enum {
  kClayFenceSyncWaitCurrentGL,
  kClayFenceSyncWaitMetalCommandBuffer,
} ClayFenceSyncWaitType;

typedef struct {
  size_t struct_size;
  ClayFenceSyncWaitType type;
  /// Metal: borrowed MTLCommandBuffer bridged as void*, uncommitted, retaining
  /// references, with no active encoder. For pending imported events use
  /// a buffer that has not been enqueued unless the supplied signal buffer
  /// proves the queues differ. GL: nullptr, using the caller's
  /// current GL context. EGL requires a compatible display; Apple GL requires
  /// the producer's share group. No context is created or switched for waits.
  void* command_buffer;
} ClayFenceSyncWaitContext;

/// GL/Metal GPU wait on the actual consumer command stream. Never CPU waits,
/// commits a Metal buffer, or consumes fence_sync. Success establishes GPU
/// order, not CPU completion. A null fence is Signaled. Invalid arguments are
/// Failed; unsupported backends are Unsupported. Retain the fence/backing for
/// retry. A sufficiently sized context is required; larger structs are
/// accepted.
/// Android Vulkan producer fences support CurrentGL through native fence FD
/// import into the current EGL context. Missing import support reports Failed.
/// Linux EGL requires the producer's EGL implementation and display to be
/// current; EGL 1.5 core wait or EGL_KHR_wait_sync is required. Poll remains
/// available without a current context. SHM readback/legacy acquisition may
/// still block and are not made asynchronous by these fence operations.
/// Apple GL supports CurrentGL only within its share group; unrelated GL
/// contexts and Metal consumers report Unsupported and may poll/retry instead.
/// Apple GL has no native FD or Metal event export.
/// SurfaceTexture EGL fences require EGL_KHR_wait_sync for CurrentGL; missing
/// support reports Unsupported without falling back to a CPU wait. GPU order
/// does not allow sampling the OES texture outside its owning context.
CLAY_EXPORT ClayFenceSyncResult ClayFenceSyncServerWait(
    ClayFenceSyncRef fence_sync, const ClayFenceSyncWaitContext* context);

typedef enum {
  kClayFenceSyncExportNativeFD,
  kClayFenceSyncExportMetalSharedEvent,
} ClayFenceSyncExportType;

typedef struct {
  size_t struct_size;
  /// NativeFD: duplicated caller-owned FD; close or transfer to EGL.
  /// eglCreateSyncKHR takes ownership on the call, even on creation failure.
  int native_fence_fd;
  /// MetalSharedEvent: owned MTLSharedEventHandle plus its exact timeline
  /// value. Release exactly once via release_metal_shared_event_handle(handle),
  /// even when import fails. Do not close as an FD. Import on the consuming
  /// MTLDevice with newSharedEventWithHandle:, then encode a GPU wait for
  /// metal_event_value before the first dependent pass. No separate release
  /// export is needed.
  void* metal_shared_event_handle;
  uint64_t metal_event_value;
  ClayVoidCallback release_metal_shared_event_handle;
} ClayFenceSyncExportInfo;

/// Export without CPU waiting or consuming fence_sync. Success transfers the
/// requested resource to the caller; it does not mean GPU completion. A null
/// fence is Signaled and needs no resource. Unknown types/backends report
/// Unsupported. Invalid arguments or export errors report Failed. Neither means
/// ready: preserve the exact fence/backing for poll/retry.
/// A non-null, sufficiently sized output is required. Valid output is reset to
/// fd=-1/handle=null/value=0/release=null before validation. Larger structs are
/// accepted and fields beyond this version's known size are left untouched.
/// Release or transfer any earlier output resource before reusing the output.
/// Resources outlive the original fence but do not retain the image backing.
/// Metal handles use shared events (iOS 12/macOS 10.14+) and carry no producer
/// error notification; preserve the caller's error/abandonment policy. Invoke
/// release callbacks before unloading this library.
/// Linux EGL supports NativeFD when EGL_ANDROID_native_fence_sync is exposed;
/// otherwise export reports Unsupported. Every successful export owns a new FD.
/// Android Vulkan supports NativeFD. Repeated exports duplicate the same
/// semaphore payload; a completed payload may report Signaled with fd=-1.
/// SurfaceTexture supports NativeFD when EGL_ANDROID_native_fence_sync is
/// available. Exports duplicate the same snapshot independently; they are not
/// the original BufferQueue producer's acquire fence.
CLAY_EXPORT ClayFenceSyncResult
ClayFenceSyncExport(ClayFenceSyncRef fence_sync, ClayFenceSyncExportType type,
                    ClayFenceSyncExportInfo* output);

CLAY_EXPORT void ClayDestroyFenceSync(ClayFenceSyncRef);

CLAY_EXPORT void ClaySharedImageSetFenceSync(
    ClaySharedImageRef shared_image_ref, ClayFenceSyncRef fence_sync_ref);

/// Transfers a fence installed by SetFenceSync to the caller. SurfaceTexture,
/// when no installed fence remains, returns an owned completion snapshot:
/// after updateTexImage, after EndRead, or of work submitted so far during a
/// read. Retrieve on its owning EGL context and destroy with
/// ClayDestroyFenceSync. Repeated closed-read snapshots share the sync
/// lifetime. Before a successful update or after synchronization failure,
/// returns a non-null failed fence; unavailable EGL fence capabilities use the
/// legacy producer-side completion fallback, so ClientWait remains usable
/// without the optional extension.
CLAY_EXPORT ClayFenceSyncRef
ClaySharedImageGetFenceSync(ClaySharedImageRef shared_image_ref);

CLAY_EXPORT ClaySharedImageSinkRef ClayCreateSharedImageSink(
    ClaySharedImageSinkBufferMode buffer_mode, ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format);

/// All buffers allocated by this sink have the specified immutable color space,
/// including buffers allocated after resizing. Defaults are unchanged in the
/// original ClayCreateSharedImageSink API.
CLAY_EXPORT ClaySharedImageSinkRef ClayCreateSharedImageSinkWithColorSpace(
    ClaySharedImageSinkBufferMode buffer_mode, ClaySharedImageBackingType type,
    ClaySharedImageBackingPixelFormat pixel_format, ClayColorSpace color_space);

CLAY_EXPORT ClaySharedImageSinkRef
ClayRetainSharedImageSink(ClaySharedImageSinkRef sink_ref);

CLAY_EXPORT void ClayReleaseSharedImageSink(ClaySharedImageSinkRef sink_ref);

CLAY_EXPORT ClaySharedImageSinkBufferMode
ClaySharedImageSinkGetBufferMode(ClaySharedImageSinkRef sink_ref);

CLAY_EXPORT void ClaySharedImageSinkSetFrameAvailableCallback(
    ClaySharedImageSinkRef sink_ref, ClayVoidCallback callback,
    void* user_data);

/// It's better to use ClaySharedImageSinkAccessor instead of the raw interfaces
/// below. UpdateFront and ReleaseFront consume produced_fence_sync for the
/// previous front even when no next image is available. Null means no pending
/// reads. A successful update does not indicate completion of the old reads.

/// The out ClaySharedImageRef is owned by sink
/// User must call `ClayRetainSharedImage` to retain it
CLAY_EXPORT bool ClaySharedImageSinkUpdateFront(
    ClaySharedImageSinkRef sink_ref, ClayFenceSyncRef produced_fence_sync,
    ClaySharedImageRef* out);

/// Explicitly release the front buffer
/// This function is only required in single buffer mode
CLAY_EXPORT void ClaySharedImageSinkReleaseFront(
    ClaySharedImageSinkRef sink_ref, ClayFenceSyncRef produced_fence_sync);

/// The out ClaySharedImageRef is owned by sink
/// User must call `ClayRetainSharedImage` to retain it
CLAY_EXPORT bool ClaySharedImageSinkAcquireBack(ClaySharedImageSinkRef sink_ref,
                                                const ClaySize* size,
                                                ClaySharedImageRef* out,
                                                uint32_t* out_buffer_age);
/// Legacy acquisition: does not wait for a free slot, but may CPU-wait for
/// its fence. Imported native fences are polled once instead. A pending import
/// or failed wait returns false without changing outputs and keeps
/// the dependency on the back slot for retry. This is not a nonblocking fence
/// operation; use the raw acquisition/get-fence APIs with explicit Poll or
/// ServerWait when managing synchronization yourself.
CLAY_EXPORT bool ClaySharedImageSinkTryAcquireBack(
    ClaySharedImageSinkRef sink_ref, const ClaySize* size,
    ClaySharedImageRef* out, uint32_t* out_buffer_age,
    ClaySharedImageNativeHandle handle = nullptr);

typedef enum {
  kClaySharedImageAcquireReady,
  kClaySharedImageAcquireOrdered,
  kClaySharedImageAcquireBusy,
  kClaySharedImageAcquirePending,
  kClaySharedImageAcquireUnsupported,
  kClaySharedImageAcquireFailed,
  kClaySharedImageAcquireDetached,
} ClaySharedImageAcquireResult;

/// Managed sinks, serialized producer only. Null context checks completion
/// without GPU ordering. Only Ready or Ordered writes outputs. Ordered allows
/// GPU access exclusively on the supplied stream. Commit that stream before
/// SwapBack. Never abandon a queued wait or use Ordered for CPU mapping.
/// Pending retains the dependency. Failed may retire unusable storage. Retry
/// acquisition for a fresh buffer (age zero), or fall back to independent
/// storage if the sink cannot replace it. Drain external GPU use before
/// teardown.
CLAY_EXPORT ClaySharedImageAcquireResult
ClaySharedImageSinkTryAcquireBackWithWait(
    ClaySharedImageSinkRef sink, const ClaySize* size,
    const ClayFenceSyncWaitContext* context, ClaySharedImageRef* out,
    uint32_t* out_buffer_age, ClaySharedImageNativeHandle handle = nullptr);

CLAY_EXPORT bool ClaySharedImageSinkSwapBack(ClaySharedImageSinkRef sink_ref,
                                             ClayFenceSyncRef fence_sync);

CLAY_EXPORT ClaySharedImageSinkAccessorRef ClayCreateSharedImageSinkAccessor(
    ClaySharedImageSinkRef sink_ref,
    const ClaySharedImageRepresentationConfig* config);

CLAY_EXPORT void ClayDestroySharedImageSinkAccessor(
    ClaySharedImageSinkAccessorRef sink_ref);

/// The out ClaySharedImageRef is owned by sink
/// User must call `ClayRetainSharedImage` to retain it
CLAY_EXPORT bool ClaySharedImageSinkRead(
    ClaySharedImageSinkAccessorRef sink_accessor_ref,
    ClaySharedImageRef* out_image, ClaySharedImageReadResult* out);

/// Explicitly notify the read is done
/// This function is only required in single buffer mode
CLAY_EXPORT void ClaySharedImageSinkEndRead(
    ClaySharedImageSinkAccessorRef sink_accessor_ref);

/// The out ClaySharedImageRef is owned by sink
/// User must call `ClayRetainSharedImage` to retain it
CLAY_EXPORT bool ClaySharedImageSinkBeginWrite(
    ClaySharedImageSinkAccessorRef sink_accessor_ref, const ClaySize* size,
    ClaySharedImageRef* out_image, ClaySharedImageWriteResult* out,
    uint32_t* out_buffer_age);

CLAY_EXPORT bool ClaySharedImageSinkEndWrite(
    ClaySharedImageSinkAccessorRef sink_accessor_ref);

//------------------------------------------------------------------------------
// Bitmap
//------------------------------------------------------------------------------
typedef void (*ClayBitmapDecodeCallback)(const char* /* error message */,
                                         const ClayBitmap* /* bitmap */,
                                         void* /* user_data */);
CLAY_EXPORT void ClayDecodeImage(const ClayDataHolder* data_holder,
                                 ClayBitmapDecodeCallback decode_callback,
                                 void* user_data);
CLAY_EXPORT bool ClayDecodeDataUrlImage(const char* data_url, size_t length,
                                        ClayBitmap* out);
CLAY_EXPORT bool ClayEncodeBitmap(const ClayBitmap* bitmap,
                                  ClayImageFormat encoding,
                                  float compress_ratio, ClayDataHolder* out);

CLAY_EXTERN_C_END

#endif  // CLAY_PUBLIC_CLAY_H_

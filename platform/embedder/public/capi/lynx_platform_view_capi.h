// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_

#include <stdint.h>

#include "lynx_export.h"

LYNX_EXTERN_C_BEGIN

// Pass the borrowed LynxShell pointer from LynxView.getLynxShellHandle(). Call
// synchronously on the UI thread and obtain a fresh handle for each callback.
// Returns NULL until the view has attached SharedImage output. Retain the
// returned sink before keeping it or passing it to another thread.
LYNX_CAPI_EXPORT void* lynx_view_get_shared_image_sink(void* user_data);

// Pass a fresh borrowed LynxShell handle and call on the UI thread, as above.
// Returns the current Canvas backend's native app, or NULL if unavailable.
// Use the borrowed pointer synchronously; do not cache or release it.
LYNX_CAPI_EXPORT void* lynx_view_get_canvas_native_app(void* user_data);

typedef enum lynx_audio_downstream_mode_e {
  kLynxAudioDownstreamModeKeepPlayback = 0,
  kLynxAudioDownstreamModeReplacePlayback = 1,
} lynx_audio_downstream_mode_e;

// Interleaved signed 16-bit PCM, borrowed for the duration of the callback.
// samples is the number of samples per channel; timestamp_us is in
// microseconds. Called on a background audio delivery thread. Copy data before
// using it on another thread.
typedef void (*lynx_audio_downstream_callback)(
    void* context, const int16_t* data, int32_t byte_length, int32_t samples,
    int32_t sample_rate, int32_t channels, int64_t timestamp_us);

// Pass a fresh borrowed LynxShell handle and call on the UI thread, as above.
// Supported by Clay Canvas; other renderers ignore this call. Settings also
// apply when Canvas initializes later or its runtime is recreated.
// KeepPlayback taps audio while playing it locally. ReplacePlayback sends audio
// only to the callback. NULL clears the callback and restores local playback.
// context is not owned by Lynx and must remain valid through any in-flight
// callbacks, including after clearing the callback or destroying the view.
LYNX_CAPI_EXPORT void lynx_view_set_audio_downstream_callback(
    void* user_data, lynx_audio_downstream_callback callback, void* context,
    lynx_audio_downstream_mode_e mode);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/public/capi/lynx_platform_view_capi.h"

#include <utility>

#include "core/shell/lynx_shell.h"

namespace lynx {
namespace shell {

void LynxShell::SetPlatformUIDelegate(tasm::UIDelegate& delegate) {
  platform_ui_delegate_ = delegate.GetWeakFlag();
}

void* LynxShell::GetPlatformViewSharedImageSink() {
  if (!runners_.GetUITaskRunner()->RunsTasksOnCurrentThread() ||
      IsDestroyed()) {
    return nullptr;
  }
  auto flag = platform_ui_delegate_.lock();
  auto* delegate = flag ? flag->ui_delegate : nullptr;
  return delegate ? delegate->GetPlatformViewSharedImageSink() : nullptr;
}

void* LynxShell::GetCanvasNativeApp() {
  if (!runners_.GetUITaskRunner()->RunsTasksOnCurrentThread() ||
      IsDestroyed()) {
    return nullptr;
  }
  auto flag = platform_ui_delegate_.lock();
  auto* delegate = flag ? flag->ui_delegate : nullptr;
  return delegate ? delegate->GetCanvasNativeApp() : nullptr;
}

void LynxShell::SetAudioDownstreamCallback(
    tasm::UIDelegate::AudioFrameCallback callback, bool replace_playback) {
  if (!runners_.GetUITaskRunner()->RunsTasksOnCurrentThread() ||
      IsDestroyed()) {
    return;
  }
  auto flag = platform_ui_delegate_.lock();
  auto* delegate = flag ? flag->ui_delegate : nullptr;
  if (delegate) {
    delegate->SetAudioDownstreamCallback(std::move(callback), replace_playback);
  }
}

}  // namespace shell
}  // namespace lynx

void* lynx_view_get_shared_image_sink(void* user_data) {
  auto* shell = static_cast<lynx::shell::LynxShell*>(user_data);
  return shell ? shell->GetPlatformViewSharedImageSink() : nullptr;
}

LYNX_EXTERN_C void* lynx_view_get_canvas_native_app(void* user_data) {
  auto* shell = static_cast<lynx::shell::LynxShell*>(user_data);
  return shell ? shell->GetCanvasNativeApp() : nullptr;
}

LYNX_EXTERN_C void lynx_view_set_audio_downstream_callback(
    void* user_data, lynx_audio_downstream_callback callback, void* context,
    lynx_audio_downstream_mode_e mode) {
  auto* shell = static_cast<lynx::shell::LynxShell*>(user_data);
  if (!shell) {
    return;
  }
  lynx::tasm::UIDelegate::AudioFrameCallback native_callback;
  if (callback) {
    native_callback = [callback, context](const int16_t* data,
                                          int32_t byte_length, int32_t samples,
                                          int32_t sample_rate, int32_t channels,
                                          int64_t timestamp_us) {
      callback(context, data, byte_length, samples, sample_rate, channels,
               timestamp_us);
    };
  }
  shell->SetAudioDownstreamCallback(
      std::move(native_callback),
      callback && mode == kLynxAudioDownstreamModeReplacePlayback);
}

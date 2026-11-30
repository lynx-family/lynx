// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/public/capi/lynx_platform_view_capi.h"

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

}  // namespace shell
}  // namespace lynx

void* lynx_view_get_shared_image_sink(void* user_data) {
  auto* shell = static_cast<lynx::shell::LynxShell*>(user_data);
  return shell ? shell->GetPlatformViewSharedImageSink() : nullptr;
}

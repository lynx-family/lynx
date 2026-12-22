// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_WINDOW_GRAPHICS_H_
#define CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_WINDOW_GRAPHICS_H_

#include <chrono>

#include "clay/shell/common/shared_graphics_registry.h"

namespace clay::egl {
class Manager;
struct WindowGraphics {
  enum class Status { kReady, kUnsupported, kFailed, kTimedOut, kWrongThread };
  Status status = Status::kUnsupported;
  SharedGraphicsRegistry::Lease lease;
  Manager* manager = nullptr;  // Borrowed for the lifetime of lease.
};
bool SupportsSharedWindowGraphics();
WindowGraphics AcquireWindowGraphicsAndWait(std::chrono::milliseconds timeout);
}  // namespace clay::egl
#endif  // CLAY_SHELL_PLATFORM_WINDOWS_EGL_SHARED_WINDOW_GRAPHICS_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_HEADLESS_HEADLESS_GRAPHICS_STATUS_H_
#define CLAY_SHELL_PLATFORM_HEADLESS_HEADLESS_GRAPHICS_STATUS_H_

namespace clay {
enum class HeadlessGraphicsStatus {
  kSuccess,
  kUnsupportedBackend,
  kIncompatibleExecutionDomain,
  kInitializationFailed,
  kWaitTimedOut,
  kViewAttachFailed,
};
}  // namespace clay
#endif  // CLAY_SHELL_PLATFORM_HEADLESS_HEADLESS_GRAPHICS_STATUS_H_

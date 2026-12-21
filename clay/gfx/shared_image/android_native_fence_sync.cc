// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/shared_image/android_native_fence_sync.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "clay/gfx/shared_image/android_egl_image_representation.h"

namespace clay {

std::unique_ptr<FenceSync> AndroidNativeFenceSync::Import(int fd) {
  if (fd < 0 || Query(fd) == PollResult::kFailed) return nullptr;
  return std::unique_ptr<FenceSync>(new AndroidNativeFenceSync(fd));
}

FenceSync::PollResult AndroidNativeFenceSync::Query(int fd) {
  sync_file_info info{};
  if (TEMP_FAILURE_RETRY(ioctl(fd, SYNC_IOC_FILE_INFO, &info)) < 0 ||
      info.status < 0) {
    return PollResult::kFailed;
  }
  return info.status > 0 ? PollResult::kSignaled : PollResult::kPending;
}

FenceSync::PollResult AndroidNativeFenceSync::Poll() {
  return Query(fd_.get());
}

bool AndroidNativeFenceSync::CanDiscardAfterFailure() const {
  // The aggregate may already report an error while other readers are
  // still active. Only discard storage once every constituent has ended.
  // Unknown or oversized sets stay quarantined.
  constexpr uint32_t kMaxFences = 32;
  sync_fence_info details[kMaxFences]{};
  sync_file_info info{};
  info.num_fences = kMaxFences;
  info.sync_fence_info = reinterpret_cast<uintptr_t>(details);
  if (TEMP_FAILURE_RETRY(ioctl(fd_.get(), SYNC_IOC_FILE_INFO, &info)) < 0 ||
      !info.num_fences || info.num_fences > kMaxFences) {
    return false;
  }
  for (uint32_t i = 0; i < info.num_fences; ++i) {
    if (details[i].status == 0) return false;
  }
  return true;
}

bool AndroidNativeFenceSync::ClientWait() {
  pollfd pfd{fd_.get(), POLLIN, 0};
  return TEMP_FAILURE_RETRY(poll(&pfd, 1, -1)) == 1 &&
         !(pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) &&
         Poll() == PollResult::kSignaled;
}

FenceSync::NativeExportResult AndroidNativeFenceSync::DupNativeFenceFD(
    int* out) {
  if (!out) return NativeExportResult::kFailed;
  *out = fcntl(fd_.get(), F_DUPFD_CLOEXEC, 0);
  return *out < 0 ? NativeExportResult::kFailed : NativeExportResult::kExported;
}

FenceSync::WaitResult AndroidNativeFenceSync::EnqueueWaitResult() {
  using EGLFence = AndroidEGLFenceSync;
  const EGLDisplay display = eglGetCurrentDisplay();
  if (display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT) {
    return WaitResult::kFailed;
  }
  if (!EGLFence::CheckAndroidNativeFenceSupported() ||
      !EGLFence::CheckEGLWaitSupported()) {
    return WaitResult::kUnsupported;
  }
  int copy;
  if (DupNativeFenceFD(&copy) != NativeExportResult::kExported) {
    return WaitResult::kFailed;
  }
  // EGL takes ownership even on creation failure.
  const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, copy, EGL_NONE};
  EGLSyncKHR sync =
      EGLFence::eglCreateSyncKHR(display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
  if (sync == EGL_NO_SYNC_KHR) {
    return eglGetError() == EGL_CONTEXT_LOST ? WaitResult::kContextLost
                                             : WaitResult::kFailed;
  }
  const bool waited = EGLFence::WaitEGLSync(display, sync);
  // Capture the wait error before cleanup can replace it.
  const EGLint error = waited ? EGL_SUCCESS : eglGetError();
  EGLFence::eglDestroySyncKHR(display, sync);
  if (error == EGL_CONTEXT_LOST) return WaitResult::kContextLost;
  return waited ? WaitResult::kSuccess : WaitResult::kFailed;
}

}  // namespace clay

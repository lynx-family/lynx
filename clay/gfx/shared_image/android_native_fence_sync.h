// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_SHARED_IMAGE_ANDROID_NATIVE_FENCE_SYNC_H_
#define CLAY_GFX_SHARED_IMAGE_ANDROID_NATIVE_FENCE_SYNC_H_

#include <memory>

#include "base/include/fml/unique_fd.h"
#include "clay/gfx/shared_image/fence_sync.h"

namespace clay {

// The release FD belongs to no particular display. Keep the original for
// retries and transfer independent duplicates to EGL or Vulkan.
class AndroidNativeFenceSync final : public FenceSync {
 public:
  // Takes ownership of fd only on success.
  static std::unique_ptr<FenceSync> Import(int fd);

  Type GetType() const override { return Type::kEGL; }
  PollResult Poll() override;
  bool ClientWait() override;
  bool CanDiscardAfterFailure() const override;
  NativeExportResult DupNativeFenceFD(int* out) override;
  WaitResult EnqueueWaitResult() override;

 private:
  explicit AndroidNativeFenceSync(int fd) : fd_(fd) {}
  static PollResult Query(int fd);

  fml::UniqueFD fd_;
};

}  // namespace clay

#endif  // CLAY_GFX_SHARED_IMAGE_ANDROID_NATIVE_FENCE_SYNC_H_

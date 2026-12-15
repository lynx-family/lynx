// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_SHARED_IMAGE_FENCE_SYNC_H_
#define CLAY_GFX_SHARED_IMAGE_FENCE_SYNC_H_

#include <cstdint>
#include <memory>

#include "base/include/fml/macros.h"
#include "build/build_config.h"

namespace clay {

class FenceSync {
 public:
  enum class Type {
    kCGL,
    kEAGL,
    kEGL,
    kANGLE,
    kMetalEvent,
    kClientWaitOnly,
    kVulkan,
    kLinuxEGL,
  };

  FenceSync() = default;

  virtual ~FenceSync() = default;

  virtual bool ClientWait() = 0;

  // A failed proof never authorizes reuse. Some backends can independently
  // prove that the submitted work has ended, allowing storage to be dropped.
  // Must not block or invoke user code: called under the sink mutex.
  virtual bool CanDiscardAfterFailure() const { return false; }

  virtual Type GetType() const = 0;

  enum class PollResult { kSignaled, kPending, kUnsupported, kFailed };
  // Reverse dependencies must never implicitly block a producer. Legacy
  // fences keep their original blocking contract.
  void MarkReverse() { reverse_ = true; }
  bool IsReverse() const { return reverse_; }
  virtual PollResult CheckAccess(uint64_t timeout_ns) { return Poll(); }
  bool WaitForAccess() {
    return IsReverse() ? CheckAccess(0) == PollResult::kSignaled : ClientWait();
  }

  // Never falls back to a blocking ClientWait. Only orders the current context.
  bool EnqueueWait() { return EnqueueWaitResult() == WaitResult::kSuccess; }
  enum class WaitResult { kSuccess, kUnsupported, kFailed, kContextLost };
  virtual WaitResult EnqueueWaitResult() {
    return GetType() == Type::kEGL || GetType() == Type::kVulkan
               ? WaitResult::kFailed
               : WaitResult::kUnsupported;
  }
  // Unsupported implementations must not call ClientWait here.
  virtual PollResult Poll() { return PollResult::kUnsupported; }

#if OS_MACOSX || OS_IOS
  static std::unique_ptr<FenceSync> ImportMetalEvent(void* buffer, void* event,
                                                     uint64_t value);
  // Metal has no implicit current queue. Encode into the actual consumer
  // command buffer before its first encoder; never submit or CPU-wait here.
  virtual bool EncodeMetalWait(void*) { return false; }
  // Only for work that has not been enqueued yet.
  virtual bool IsOrderedOnMetalQueue(void*) { return false; }
  static bool IsMetalQueueLost(void* queue);
  static void MarkMetalQueueLost(void* queue);
#endif

  enum class NativeExportResult { kExported, kSignaled, kUnsupported, kFailed };
  // Duplicates a native fence without consuming this object or waiting.
  virtual NativeExportResult DupNativeFenceFD(int* out_fd) {
    if (out_fd) {
      *out_fd = -1;
    }
    return out_fd ? NativeExportResult::kUnsupported
                  : NativeExportResult::kFailed;
  }

  using NativeHandleRelease = void (*)(void*);
#if OS_MACOSX || OS_IOS
  virtual
#endif
      NativeExportResult
      CopyMetalSharedEvent(void** handle, uint64_t* value,
                           NativeHandleRelease* release) {
    if (handle) *handle = nullptr;
    if (value) *value = 0;
    if (release) *release = nullptr;
    return handle && value && release ? NativeExportResult::kUnsupported
                                      : NativeExportResult::kFailed;
  }

  BASE_DISALLOW_COPY_AND_ASSIGN(FenceSync);

 private:
  bool reverse_ = false;
};

// A legacy dependency whose completion could not be established.
class FailedFenceSync final : public FenceSync {
 public:
  bool ClientWait() override { return false; }
  PollResult Poll() override { return PollResult::kFailed; }
  Type GetType() const override { return Type::kClientWaitOnly; }
};

}  // namespace clay

#endif  // CLAY_GFX_SHARED_IMAGE_FENCE_SYNC_H_

// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/shared_image/mtl_fence_sync.h"

#import <objc/runtime.h>

#include "clay/fml/logging.h"

static_assert(__has_feature(objc_arc), "ARC must be enabled.");

namespace clay {
namespace {
char kQueueFailureKey;
FenceSync::PollResult PollMetalBuffer(id<MTLCommandBuffer> buffer) {
  if (!buffer || buffer.status < MTLCommandBufferStatusCommitted ||
      buffer.status == MTLCommandBufferStatusError) {
    return FenceSync::PollResult::kFailed;
  }
  return buffer.status == MTLCommandBufferStatusCompleted ? FenceSync::PollResult::kSignaled
                                                          : FenceSync::PollResult::kPending;
}

void ReleaseMetalSharedEventHandle(void* handle) {
  id object = (__bridge_transfer id)handle;
  (void)object;
}

bool WaitMetalBuffer(id<MTLCommandBuffer> buffer) {
  if (!buffer || buffer.status == MTLCommandBufferStatusError ||
      buffer.status < MTLCommandBufferStatusCommitted) {
    return false;  // An unsubmitted buffer cannot complete on its own.
  }
  if (buffer.status != MTLCommandBufferStatusCompleted) {
    [buffer waitUntilCompleted];
  }
  return buffer.status == MTLCommandBufferStatusCompleted;
}
}  // namespace

// The queue is owned by the embedder. A fault follows the actual queue
// across accessor recreation, never its address or the entire Metal device.
bool FenceSync::IsMetalQueueLost(void* queue) {
  return queue && objc_getAssociatedObject((__bridge id)queue, &kQueueFailureKey) != nil;
}

void FenceSync::MarkMetalQueueLost(void* queue) {
  if (!queue || IsMetalQueueLost(queue)) return;
  objc_setAssociatedObject((__bridge id)queue, &kQueueFailureKey, @YES, OBJC_ASSOCIATION_RETAIN);
  FML_LOG(ERROR) << "Metal reverse fence failed; recreate the producer command queue";
}

std::unique_ptr<FenceSync> FenceSync::ImportMetalEvent(void* buffer, void* event, uint64_t value) {
  if (@available(macos 10.14, ios 12.0, tvos 12.0, *)) {
    id<MTLCommandBuffer> commands = (__bridge id<MTLCommandBuffer>)buffer;
    id<MTLSharedEvent> shared = (__bridge id<MTLSharedEvent>)event;
    if (![shared conformsToProtocol:@protocol(MTLSharedEvent)] ||
        (commands && (![commands conformsToProtocol:@protocol(MTLCommandBuffer)] ||
                      (shared.device && shared.device != commands.device) ||
                      PollMetalBuffer(commands) == PollResult::kFailed))) {
      return nullptr;
    }
    return std::make_unique<MTLSharedEventFenceSync>(commands, shared, value);
  }
  return nullptr;
}

MTLCompleteFenceSync::MTLCompleteFenceSync(id<MTLCommandBuffer> buffer) : buffer_(buffer) {}

bool MTLCompleteFenceSync::ClientWait() { return WaitMetalBuffer(buffer_.get()); }

FenceSync::PollResult MTLCompleteFenceSync::Poll() { return PollMetalBuffer(buffer_.get()); }

FenceSync::Type MTLCompleteFenceSync::GetType() const { return Type::kClientWaitOnly; }

MTLCompleteFenceSync::~MTLCompleteFenceSync() = default;

MTLSharedEventFenceSync::MTLSharedEventFenceSync(id<MTLCommandBuffer> buffer,
                                                 id<MTLSharedEvent> event, uint64_t value)
    : buffer_(buffer), event_(event), value_(value) {}

MTLSharedEventFenceSync::~MTLSharedEventFenceSync() = default;

bool MTLSharedEventFenceSync::ClientWait() {
  if (!IsReverse()) return WaitMetalBuffer(buffer_.get());
  if (buffer_) return WaitMetalBuffer(buffer_.get()) && Poll() == PollResult::kSignaled;
  if (Poll() == PollResult::kSignaled) return true;
  // Only an explicit CPU wait needs a listener. The producer never takes this path.
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  MTLSharedEventListener* listener = [[MTLSharedEventListener alloc] init];
  [event_.get() notifyListener:listener
                       atValue:value_
                         block:^(id<MTLSharedEvent>, uint64_t) {
                           dispatch_semaphore_signal(done);
                         }];
  dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
  return Poll() == PollResult::kSignaled;
}

FenceSync::PollResult MTLSharedEventFenceSync::Poll() {
  if (!IsReverse()) return PollMetalBuffer(buffer_.get());
  auto status = buffer_ ? PollMetalBuffer(buffer_.get()) : PollResult::kPending;
  if (status == PollResult::kFailed) return status;
  if (event_.get().signaledValue >= value_) return PollResult::kSignaled;
  // The supplied signal buffer completed without reaching the promised value.
  return status == PollResult::kSignaled ? PollResult::kFailed : PollResult::kPending;
}

// Signal buffers have already been committed, so adding a completion
// handler to them is illegal. Observe only outstanding cross-queue waits.
// No CPU thread waits on the GPU and no callback captures a representation.
static void ObserveSignal(id<MTLCommandBuffer> signal, id<MTLSharedEvent> event, uint64_t value,
                          id<MTLCommandQueue> queue, unsigned delay)
    API_AVAILABLE(macos(10.14), ios(12.0), tvos(12.0)) {
  __weak id<MTLCommandQueue> weakQueue = queue;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                 dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                   id<MTLCommandQueue> producer = weakQueue;
                   if (!producer || FenceSync::IsMetalQueueLost((__bridge void*)producer)) return;
                   const auto status = signal.status;
                   if (status == MTLCommandBufferStatusError ||
                       (status == MTLCommandBufferStatusCompleted && event.signaledValue < value)) {
                     FenceSync::MarkMetalQueueLost((__bridge void*)producer);
                   } else if (event.signaledValue < value) {
                     ObserveSignal(signal, event, value, producer, delay < 128 ? delay * 2 : delay);
                   }
                 });
}

void MTLSharedEventFenceSync::ObserveMetalSignal(void* queue) {
  if (queue && buffer_ && IsReverse()) {
    ObserveSignal(buffer_.get(), event_.get(), value_, (__bridge id<MTLCommandQueue>)queue, 8);
  }
}

bool MTLSharedEventFenceSync::CanDiscardAfterFailure() const {
  if (!buffer_) return false;
  auto status = buffer_.get().status;
  return status == MTLCommandBufferStatusCompleted || status == MTLCommandBufferStatusError;
}

bool MTLSharedEventFenceSync::IsOrderedOnMetalQueue(void* queue) {
  if (!IsReverse() || !queue) return false;
  const auto state = Poll();
  if (state == PollResult::kSignaled) return true;
  return state == PollResult::kPending && buffer_ &&
         buffer_.get().commandQueue == (__bridge id<MTLCommandQueue>)queue;
}

bool MTLSharedEventFenceSync::EncodeMetalWait(void* command_buffer) {
  id<MTLCommandBuffer> commands = (__bridge id<MTLCommandBuffer>)command_buffer;
  if (!commands || !commands.retainedReferences ||
      commands.status >= MTLCommandBufferStatusCommitted) {
    return false;
  }
  if (IsReverse() && IsMetalQueueLost((__bridge void*)commands.commandQueue)) return false;
  const auto result = Poll();
  if (result == PollResult::kSignaled) {
    return true;
  }
  // Shared events can report a nil device when usable across devices.
  if (result == PollResult::kFailed || !event_ ||
      (event_.get().device && commands.device != event_.get().device)) {
    return false;
  }
  // An already enqueued buffer may precede the signal on this queue.
  // Without a signal buffer we cannot rule out that ordering either.
  if (!buffer_ || buffer_.get().commandQueue == commands.commandQueue) {
    if (commands.status != MTLCommandBufferStatusNotEnqueued) return false;
    if (IsReverse() && buffer_) return true;  // Signal already submitted on this queue.
  }
  if (IsReverse()) {
    [commands addCompletedHandler:^(id<MTLCommandBuffer> completed) {
      if (completed.status == MTLCommandBufferStatusError) {
        FenceSync::MarkMetalQueueLost((__bridge void*)completed.commandQueue);
      }
    }];
    ObserveMetalSignal((__bridge void*)commands.commandQueue);
  }
  [commands encodeWaitForEvent:event_.get() value:value_];
  return true;
}

FenceSync::NativeExportResult MTLSharedEventFenceSync::CopyMetalSharedEvent(
    void** handle, uint64_t* value, NativeHandleRelease* release) {
  if (handle) *handle = nullptr;
  if (value) *value = 0;
  if (release) *release = nullptr;
  if (!handle || !value || !release) return NativeExportResult::kFailed;
  const auto result = Poll();
  if (result == PollResult::kFailed) {
    return NativeExportResult::kFailed;
  }
  if (!event_) {
    return result == PollResult::kSignaled ? NativeExportResult::kSignaled
                                           : NativeExportResult::kUnsupported;
  }
  MTLSharedEventHandle* exported = [event_.get() newSharedEventHandle];
  if (!exported) return NativeExportResult::kFailed;
  *handle = (__bridge_retained void*)exported;
  *value = value_;
  *release = ReleaseMetalSharedEventHandle;
  return NativeExportResult::kExported;
}

FenceSync::Type MTLSharedEventFenceSync::GetType() const { return Type::kMetalEvent; }

}  // namespace clay

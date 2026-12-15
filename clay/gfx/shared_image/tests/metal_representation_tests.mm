// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>

#include "clay/gfx/shared_image/fence_sync.h"
#include "clay/gfx/shared_image/mtl_image_representation.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#include "clay/gfx/shared_image/shared_image_sink.h"
#include "clay/gfx/shared_image/shared_image_sink_accessor.h"
#include "clay/gfx/shared_image/tests/managed_slot_tests.h"

class TestBacking final : public clay::testing::SlotBacking {
 public:
  TestBacking() : clay::testing::SlotBacking({1, 1}, nullptr, PixelFormat::kNative8888) {}
};

class FailedFence final : public clay::FenceSync {
 public:
  bool ClientWait() override { return false; }
  Type GetType() const override { return Type::kClientWaitOnly; }
};
#define FENCE_CHECK(x)                                     \
  do {                                                     \
    if (!(x)) {                                            \
      std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); \
      std::abort();                                        \
    }                                                      \
  } while (0)
void TestRepresentationFailure() {
  auto backing = fml::MakeRefCounted<TestBacking>();
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  backing->SetFenceSync(std::move(failure));
  for (int i = 0; i < 2; ++i) {
    auto representation = fml::MakeRefCounted<clay::MTLImageRepresentation>(nil, nil, backing);
    representation->ConsumeFence(backing->GetFenceSync());
    ClaySharedImageReadResult read{};
    ClaySharedImageWriteResult write{};
    FENCE_CHECK(!representation->BeginRead(&read) && !representation->EndRead());
    FENCE_CHECK(!representation->BeginWrite(&write) && !representation->EndWrite());
    auto returned = representation->ProduceFence();
    FENCE_CHECK(returned.get() == identity && !returned->ClientWait());
    backing->SetFenceSync(std::move(returned));
  }
  FENCE_CHECK(backing->GetFenceSync().get() == identity);
  std::puts("PASS actual Metal representation: failed read/write/end/release preserves original "
            "proof across recreation");
}

auto MakeSink(clay::SharedImageSink::BufferMode mode) {
  auto sink = fml::MakeRefCounted<clay::SharedImageSinkManaged>(
      mode, [](skity::Vec2, auto) { return fml::MakeRefCounted<TestBacking>(); });
  sink->SetFrameAvailableCallback([] {});
  return sink;
}

fml::RefPtr<clay::SharedImageRepresentation> MakeRepresentation(
    fml::RefPtr<clay::SharedImageBacking> backing) {
  return fml::MakeRefCounted<clay::MTLImageRepresentation>(nil, nil, backing);
}

void CheckReturnedFailure(clay::SharedImageBacking* backing, clay::FenceSync* identity) {
  auto fence = backing->GetFenceSync();
  FENCE_CHECK(fence.get() == identity);
  FENCE_CHECK(!fence->ClientWait());
  backing->SetFenceSync(std::move(fence));
}

void TestFailedReadRelease(bool destroy_accessor) {
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  auto [back, age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  FENCE_CHECK(sink->SwapBack(std::move(failure)));
  {
    clay::SharedImageSinkAccessor reader(sink, MakeRepresentation);
    auto front = reader.UpdateFront();
    FENCE_CHECK(front && front->GetBacking() == back.get());
    ClaySharedImageReadResult read{};
    FENCE_CHECK(!front->BeginRead(&read));
    if (!destroy_accessor) {
      reader.ReleaseFront();
      CheckReturnedFailure(back.get(), identity);
      // A second release must not overwrite the returned failure fence.
      reader.ReleaseFront();
      auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
      FENCE_CHECK(returned == back);
      FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
    }
  }
  auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
  FENCE_CHECK(returned == back);
  FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
  CheckReturnedFailure(returned.get(), identity);

  // Recreating the accessor must not turn the returned slot into usable data.
  clay::SharedImageSinkAccessor writer(sink, MakeRepresentation);
  auto [repr, writer_age] = writer.AcquireBack({1, 1});
  FENCE_CHECK(repr);
  ClaySharedImageWriteResult write{};
  FENCE_CHECK(!repr->BeginWrite(&write));
  FENCE_CHECK(!writer.SwapBack());
  CheckReturnedFailure(back.get(), identity);
}

void TestFailedReadAdvance() {
  auto sink = MakeSink(clay::SharedImageSink::kDoubleBuffer);
  auto [first, first_age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  FENCE_CHECK(sink->SwapBack(std::move(failure)));
  auto [second, second_age] = sink->AcquireBack({1, 1});
  FENCE_CHECK(second && second != first);
  FENCE_CHECK(sink->SwapBack(nullptr));
  clay::SharedImageSinkAccessor reader(sink, MakeRepresentation);
  auto front = reader.UpdateFront();
  FENCE_CHECK(front && front->GetBacking() == first.get());
  ClaySharedImageReadResult read{};
  FENCE_CHECK(!front->BeginRead(&read));
  front = reader.UpdateFront();
  FENCE_CHECK(front && front->GetBacking() == second.get());
  auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
  FENCE_CHECK(returned == first);
  FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
  CheckReturnedFailure(returned.get(), identity);
}

void TestFailedWriteRelease(bool destroy_accessor) {
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  auto [back, age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  back->SetFenceSync(std::move(failure));
  {
    clay::SharedImageSinkAccessor writer(sink, MakeRepresentation);
    auto [repr, writer_age] = writer.AcquireBack({1, 1});
    FENCE_CHECK(repr && repr->GetBacking() == back.get());
    ClaySharedImageWriteResult write{};
    FENCE_CHECK(!repr->BeginWrite(&write));
    if (!destroy_accessor) {
      FENCE_CHECK(!writer.SwapBack());
      CheckReturnedFailure(back.get(), identity);
      // The accessor must have relinquished the back representation.
      FENCE_CHECK(!writer.SwapBack());
      auto [unavailable, unavailable_age, status] = sink->TryAcquireBack({1, 1});
      FENCE_CHECK(!unavailable);
      FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kFullAttach);
    }
  }
  // No pending front would make single-buffer UpdateFront time out here.
  clay::SharedImageSinkAccessor reader(sink, MakeRepresentation);
  auto front = reader.UpdateFront();
  FENCE_CHECK(front && front->GetBacking() == back.get());
  ClaySharedImageReadResult read{};
  FENCE_CHECK(!front->BeginRead(&read));
  reader.ReleaseFront();
  auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
  FENCE_CHECK(returned == back);
  FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
  CheckReturnedFailure(returned.get(), identity);
}

auto MetalFactory(id<MTLDevice> device, id<MTLCommandQueue> queue) {
  return [device, queue](auto backing) {
    return fml::MakeRefCounted<clay::MTLImageRepresentation>(device, queue, backing);
  };
}

void TestQueueReplacement() {
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  id<MTLCommandQueue> queue = [device newCommandQueue];
  clay::SharedImageSinkAccessor writer(sink, MetalFactory(device, queue));
  auto [before, age] = writer.AcquireBack({1, 1});
  FENCE_CHECK(before);
  clay::FenceSync::MarkMetalQueueLost((__bridge void*)queue);
  FENCE_CHECK(!writer.SwapBack() && !sink->UpdateFront(nullptr));
  auto [failed, unused, status] = writer.TryAcquireBack({1, 1});
  FENCE_CHECK(!failed && status == clay::SharedImageSink::AcquireBackStatus::kFenceFailed);
  clay::SharedImageSinkAccessor next(sink, MetalFactory(device, [device newCommandQueue]));
  auto [after, new_age] = next.AcquireBack({1, 1});
  FENCE_CHECK(after && after->GetBacking() != before->GetBacking() && new_age == 0);
  FENCE_CHECK(next.SwapBack() && sink->UpdateFront(nullptr));
  std::puts("PASS lost Metal queue cannot publish, fresh queue resumes on fresh storage");
}

void TestSuccessfulHandoff() {
  id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  id<MTLCommandQueue> queue = [device newCommandQueue];
  FENCE_CHECK(device && queue);
  auto factory = MetalFactory(device, queue);
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  clay::SharedImageSinkAccessor writer(sink, factory);
  clay::SharedImageSinkAccessor reader(sink, factory);
  for (int i = 0; i < 2; ++i) {
    auto [back, age] = writer.AcquireBack({1, 1});
    FENCE_CHECK(back);
    // No pixel access is needed to check a successful fence/slot handoff.
    FENCE_CHECK(writer.SwapBack());
    FENCE_CHECK(!writer.SwapBack());
    auto front = reader.UpdateFront();
    FENCE_CHECK(front && front->GetBacking() == back->GetBacking());
    reader.ReleaseFront();
    auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
    FENCE_CHECK(returned.get() == back->GetBacking());
    FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
    auto fence = returned->GetFenceSync();
    FENCE_CHECK(fence && fence->ClientWait());
    returned->SetFenceSync(std::move(fence));
  }
}

auto PublishFirstFrame(const fml::RefPtr<clay::SharedImageSinkManaged>& sink) {
  auto [backing, age] = sink->AcquireBack({1, 1});
  FENCE_CHECK(backing);
  clay::testing::SlotProbe{sink.get()}.Publish();
  return backing;
}

void TestReverseHandoff(bool advance) {
  auto sink = MakeSink(advance ? clay::SharedImageSink::kDoubleBuffer
                               : clay::SharedImageSink::kSingleBuffer);
  clay::testing::SlotProbe probe{sink.get(), {1, 1}};
  auto first = PublishFirstFrame(sink);
  if (advance) {
    auto [second, second_age] = sink->AcquireBack({1, 1});
    FENCE_CHECK(second && second != first && sink->SwapBack(nullptr));
  }

  id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  id<MTLCommandQueue> reader = [device newCommandQueue], writer = [device newCommandQueue];
  id<MTLSharedEvent> gate = [device newSharedEvent], event = [device newSharedEvent];
  id<MTLCommandBuffer> reads = [reader commandBuffer];
  [reads encodeWaitForEvent:gate value:1];
  [reads encodeSignalEvent:event value:9];
  [reads commit];
  ClayFenceSyncImportInfo input{sizeof(input), kClayFenceSyncImportMetalSharedEvent};
  input.metal_shared_event = (__bridge void*)event;
  input.metal_command_buffer = advance ? (__bridge void*)reads : nullptr;
  input.metal_event_value = 9;
  ClayFenceSyncRef fence = nullptr;
  FENCE_CHECK(ClayFenceSyncImport(&input, &fence) == kClayFenceSyncSuccess);
  if (advance) {
    FENCE_CHECK(ClaySharedImageSinkUpdateFront(probe.ref(), fence, nullptr));
  } else {
    ClaySharedImageSinkReleaseFront(probe.ref(), fence);
  }
  FENCE_CHECK(!ClaySharedImageSinkTryAcquireBack(probe.ref(), &probe.size, nullptr, nullptr));
  if (advance) {
    id<MTLCommandBuffer> writes = [writer commandBuffer];
    ClayFenceSyncWaitContext context{sizeof(context), kClayFenceSyncWaitMetalCommandBuffer,
                                     (__bridge void*)writes};
    FENCE_CHECK(probe.Acquire(nullptr, &context) == kClaySharedImageAcquireOrdered);
    FENCE_CHECK(probe.image == reinterpret_cast<ClaySharedImageRef>(first.get()));
    [writes commit];
    FENCE_CHECK(event.signaledValue == 0 && writes.status != MTLCommandBufferStatusCompleted);
    gate.signaledValue = 1;
    [writes waitUntilCompleted];
    FENCE_CHECK(writes.status == MTLCommandBufferStatusCompleted && event.signaledValue == 9);
  } else {
    clay::SharedImageSinkAccessor accessor(sink, MetalFactory(device, writer));
    auto [repr, back_age] = accessor.AcquireBack({1, 1});
    FENCE_CHECK(repr && repr->GetBacking() == first.get());
    FENCE_CHECK(repr->EndWrite() && event.signaledValue == 0);
    auto done = repr->ProduceFence();
    FENCE_CHECK(done && done->Poll() == clay::FenceSync::PollResult::kPending);
    gate.signaledValue = 1;
    FENCE_CHECK(done->ClientWait() && event.signaledValue == 9);
  }
  std::puts("PASS reverse Metal handoff through managed sink");
}

void TestDetachedSwapBack(bool recreate_accessor) {
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  sink->SetFrameAvailableCallback(nullptr);
  auto [backing, age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  // Rejection still transfers the fence to the current slot.
  FENCE_CHECK(!sink->SwapBack(std::move(failure)));
  CheckReturnedFailure(backing.get(), identity);
  FENCE_CHECK(!sink->SwapBack(nullptr));
  CheckReturnedFailure(backing.get(), identity);
  int notifications = 0;
  auto writer = std::make_unique<clay::SharedImageSinkAccessor>(sink, MakeRepresentation);
  // Blocking acquisition rejects a detached sink; the retained current slot
  // remains available through the nonblocking acquisition API.
  auto [repr, writer_age, writer_status] = writer->TryAcquireBack({1, 1});
  FENCE_CHECK(writer_status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
  FENCE_CHECK(repr && repr->GetBacking() == backing.get());
  ClaySharedImageWriteResult write{};
  FENCE_CHECK(!repr->BeginWrite(&write));
  FENCE_CHECK(!writer->SwapBack());
  CheckReturnedFailure(backing.get(), identity);
  if (recreate_accessor) {
    writer.reset();
    CheckReturnedFailure(backing.get(), identity);
    writer = std::make_unique<clay::SharedImageSinkAccessor>(sink, MakeRepresentation);
    auto [recreated, recreated_age, recreated_status] = writer->TryAcquireBack({1, 1});
    FENCE_CHECK(recreated_status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
    FENCE_CHECK(recreated && recreated->GetBacking() == backing.get());
    FENCE_CHECK(!recreated->BeginWrite(&write));
  }
  sink->SetFrameAvailableCallback([&] { ++notifications; });
  // EndWrite fails, but the reattached sink must accept the retained slot.
  FENCE_CHECK(!writer->SwapBack());
  FENCE_CHECK(notifications == 1);
  FENCE_CHECK(!writer->SwapBack());
  FENCE_CHECK(notifications == 1);
  clay::SharedImageSinkAccessor reader(sink, MakeRepresentation);
  auto front = reader.UpdateFront();
  FENCE_CHECK(front && front->GetBacking() == backing.get());
  ClaySharedImageReadResult read{};
  FENCE_CHECK(!front->BeginRead(&read));
  reader.ReleaseFront();
  CheckReturnedFailure(backing.get(), identity);
  std::puts(
      "PASS detached swap: rejection, null retry, accessor retention/recreation and reattach");
}

void TestExternalWaitRetry() {
  int attempts = 0;
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  auto ref = reinterpret_cast<ClaySharedImageSinkRef>(sink.get());
  auto backing = PublishFirstFrame(sink);
  auto fence = ClayCreateExternalFenceSyncWithStatus(
      [](void* data, uint64_t timeout) {
        FENCE_CHECK(timeout == 0);
        return ++*static_cast<int*>(data) == 2 ? kClayFenceSyncSignaled : kClayFenceSyncPending;
      },
      nullptr, &attempts);
  ClaySharedImageSinkReleaseFront(ref, fence);
  const ClaySize size{1, 1};
  ClaySharedImageRef output = nullptr;
  FENCE_CHECK(!ClaySharedImageSinkTryAcquireBack(ref, &size, &output, nullptr));
  FENCE_CHECK(!output && attempts == 1);
  FENCE_CHECK(ClaySharedImageSinkTryAcquireBack(ref, &size, &output, nullptr));
  FENCE_CHECK(output == reinterpret_cast<ClaySharedImageRef>(backing.get()) && attempts == 2);
  std::puts("PASS pending external wait preserves the slot for retry");
}

void TestRetireFailedSlot(bool use_accessor) {
  int calls = 0;
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  clay::testing::SlotProbe probe{sink.get(), {1, 1}};
  auto backing = PublishFirstFrame(sink);
  auto fence = ClayCreateExternalFenceSyncWithStatus(
      [](void* data, uint64_t timeout) {
        FENCE_CHECK(!timeout);
        ++*static_cast<int*>(data);
        return kClayFenceSyncFailed;
      },
      nullptr, &calls);
  ClaySharedImageSinkReleaseFront(probe.ref(), fence);
  sink->ClearBackFences();
  uint32_t output_age = 42;
  if (use_accessor) {
    clay::SharedImageSinkAccessor writer(sink, MakeRepresentation);
    auto [repr, writer_age, status] = writer.TryAcquireBack({1, 1});
    FENCE_CHECK(!repr && status == clay::SharedImageSink::AcquireBackStatus::kFenceFailed);
    FENCE_CHECK(!writer.SwapBack());
  } else {
    FENCE_CHECK(probe.Acquire(&output_age) == kClaySharedImageAcquireFailed);
  }
  FENCE_CHECK(!probe.image && output_age == 42 && calls == 1);
  FENCE_CHECK(!sink->SwapBack(nullptr));
  FENCE_CHECK(probe.Acquire(&output_age) == kClaySharedImageAcquireReady);
  FENCE_CHECK(probe.image && probe.image != reinterpret_cast<ClaySharedImageRef>(backing.get()));
  FENCE_CHECK(output_age == 0 && calls == 1);
  std::puts("PASS permanent failure retires storage and resets buffer age");
}

void TestRetirementLimits() {
  bool can_allocate = true;
  auto sink = fml::MakeRefCounted<clay::SharedImageSinkManaged>(
      clay::SharedImageSink::kSingleBuffer,
      [&](skity::Vec2, auto) -> fml::RefPtr<clay::SharedImageBacking> {
        if (!can_allocate) return nullptr;
        return fml::MakeRefCounted<TestBacking>();
      });
  clay::testing::SlotProbe probe{sink.get(), {1, 1}};
  FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireDetached);
  sink->SetFrameAvailableCallback([] {});
  FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireReady);
  for (int i = 0; i < 5; ++i) {
    auto previous = probe.image;
    probe.FailRead();
    FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireFailed);
    can_allocate = false;
    FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireFailed && previous == probe.image);
    can_allocate = true;
    if (i < 4) {
      FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireReady && previous != probe.image);
    } else {
      FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireFailed && previous == probe.image);
    }
  }
  std::puts("PASS detached sink, failed allocation retry and bounded retirement");
}

void TestSkipPendingSlot() {
  auto sink = MakeSink(clay::SharedImageSink::kDoubleBuffer);
  clay::testing::SlotProbe probe{sink.get(), {1, 1}};
  auto [a, age_a] = sink->AcquireBack({1, 1});
  FENCE_CHECK(a && sink->SwapBack(nullptr));
  auto [b, age_b] = sink->AcquireBack({1, 1});
  FENCE_CHECK(b && sink->SwapBack(nullptr));
  FENCE_CHECK(ClaySharedImageSinkUpdateFront(probe.ref(), nullptr, nullptr));
  auto pending = ClayCreateExternalFenceSyncWithStatus(
      [](void*, uint64_t) { return kClayFenceSyncPending; }, nullptr, nullptr);
  FENCE_CHECK(ClaySharedImageSinkUpdateFront(probe.ref(), pending, nullptr));
  ClaySharedImageSinkReleaseFront(probe.ref(), nullptr);
  FENCE_CHECK(probe.Acquire() == kClaySharedImageAcquireReady);
  FENCE_CHECK(probe.image == reinterpret_cast<ClaySharedImageRef>(b.get()) && a->HasReverseFence());
  std::puts("PASS double buffering skips pending storage");
}

void TestRawAcquisitionFailure() {
  auto sink = MakeSink(clay::SharedImageSink::kSingleBuffer);
  auto [backing, age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  backing->SetFenceSync(std::move(failure));
  const ClaySize size{1, 1};
  auto sink_ref = reinterpret_cast<ClaySharedImageSinkRef>(sink.get());
  ClaySharedImageRef output = nullptr;
  uint32_t output_age = 123;
  for (int i = 0; i < 2; ++i) {
    FENCE_CHECK(!ClaySharedImageSinkTryAcquireBack(sink_ref, &size, &output, &output_age));
    FENCE_CHECK(output == nullptr && output_age == 123);
    CheckReturnedFailure(backing.get(), identity);
  }
  // Retries keep the same slot. An explicitly replaced dependency can recover.
  backing->SetFenceSync(nullptr);
  FENCE_CHECK(ClaySharedImageSinkTryAcquireBack(sink_ref, &size, &output, &output_age));
  FENCE_CHECK(output == reinterpret_cast<ClaySharedImageRef>(backing.get()));
  FENCE_CHECK(output_age == 0);
  std::puts("PASS raw C acquisition: failed wait preserves dependency and outputs across retries");
}

void TestFrontRepresentationFailure(clay::SharedImageSink::UpdateFrontMode mode) {
  auto sink = fml::MakeRefCounted<clay::SharedImageSinkManaged>(
      clay::SharedImageSink::kSingleBuffer,
      [](skity::Vec2, auto) { return fml::MakeRefCounted<TestBacking>(); }, mode);
  sink->SetFrameAvailableCallback([] {});
  auto [backing, age] = sink->AcquireBack({1, 1});
  auto failure = std::make_unique<FailedFence>();
  auto* identity = failure.get();
  FENCE_CHECK(sink->SwapBack(std::move(failure)));
  bool fail_creation = true;
  clay::SharedImageSinkAccessor reader(sink, [&](auto back) {
    return fail_creation ? fml::RefPtr<clay::SharedImageRepresentation>()
                         : MakeRepresentation(back);
  });
  FENCE_CHECK(!reader.UpdateFront());
  CheckReturnedFailure(backing.get(), identity);
  // The failed reader must not strand the only slot. Return it to the reader
  // with the exact dependency after the producer reacquires it.
  auto [returned, returned_age, status] = sink->TryAcquireBack({1, 1});
  FENCE_CHECK(returned == backing);
  FENCE_CHECK(status == clay::SharedImageSink::AcquireBackStatus::kSuccess);
  FENCE_CHECK(sink->SwapBack(returned->GetFenceSync()));
  fail_creation = false;
  auto front = reader.UpdateFront();
  FENCE_CHECK(front && front->GetBacking() == backing.get());
  ClaySharedImageReadResult read{};
  FENCE_CHECK(!front->BeginRead(&read));
  reader.ReleaseFront();
  CheckReturnedFailure(backing.get(), identity);
  std::puts(
      "PASS front accessor: representation allocation failure returns slot and preserves fence");
}

int main() {
  alarm(30);
  clay::testing::TestUnmanagedAcquisition();
  clay::testing::TestManagedSlots();
  @autoreleasepool {
    TestExternalWaitRetry();
    TestRetireFailedSlot(false);
    TestRetireFailedSlot(true);
    TestSkipPendingSlot();
    TestRetirementLimits();
    TestRawAcquisitionFailure();
    TestFrontRepresentationFailure(clay::SharedImageSink::UpdateFrontMode::kLatest);
    TestFrontRepresentationFailure(clay::SharedImageSink::UpdateFrontMode::kSequence);
    TestRepresentationFailure();
    TestFailedReadRelease(false);
    TestFailedReadRelease(true);
    TestFailedReadAdvance();
    TestFailedWriteRelease(false);
    TestFailedWriteRelease(true);
    TestQueueReplacement();
    TestSuccessfulHandoff();
    TestReverseHandoff(false);
    TestReverseHandoff(true);
    TestDetachedSwapBack(false);
    TestDetachedSwapBack(true);
    std::puts("PASS actual Metal accessor: failed read/write returns slots, "
              "sequence advances, destruction cleans up, failure proof survives");
  }
}

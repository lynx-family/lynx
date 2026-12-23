// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_GFX_SHARED_IMAGE_TESTS_MANAGED_SLOT_TESTS_H_
#define CLAY_GFX_SHARED_IMAGE_TESTS_MANAGED_SLOT_TESTS_H_

#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>

#include "clay/gfx/shared_image/fence_sync.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#include "clay/gfx/shared_image/shared_image_representation.h"
#include "clay/gfx/shared_image/shared_image_sink.h"
#include "clay/gfx/shared_image/shared_image_sink_accessor.h"

namespace clay::testing {
template <class Base>
class MockBacking : public Base {
 public:
  using BackingType = SharedImageBacking::BackingType;
  using PixelFormat = SharedImageBacking::PixelFormat;
  MockBacking(skity::Vec2 size, GraphicsMemoryHandle handle,
              PixelFormat format = PixelFormat::kRGBA8888)
      : Base(format, size), handle_(handle) {}
  BackingType GetType() const override { return BackingType::kMocking; }
  GraphicsMemoryHandle GetGFXHandle() const override { return handle_; }
  fml::RefPtr<SharedImageRepresentation> CreateRepresentation(
      const ClaySharedImageRepresentationConfig*) override {
    return nullptr;
  }
#ifdef ENABLE_SKITY
  fml::RefPtr<SkityImageRepresentation> CreateSkityRepresentation(
      GrContext*) override {
#else
  fml::RefPtr<SkiaImageRepresentation> CreateSkiaRepresentation(
      GrContext*) override {
#endif
    return nullptr;
  }

 private:
  GraphicsMemoryHandle handle_;
};

using SlotBacking = MockBacking<SharedImageBacking>;

#define CHECK_SLOT(expr)                                           \
  do {                                                             \
    if (!(expr)) {                                                 \
      std::fprintf(stderr, "FAIL slot %d: %s\n", __LINE__, #expr); \
      std::abort();                                                \
    }                                                              \
  } while (0)

class UnmanagedBacking final : public MockBacking<SharedImageBackingUnmanaged> {
 public:
  UnmanagedBacking() : MockBacking({1, 1}, nullptr) {}
  uint32_t calls = 0;
  uint32_t sizes = 0;
  void SetFrameAvailableCallback(const fml::closure&) override {}
  bool UpdateFront() override { return true; }
  void ReleaseFront() override {}
  uint32_t AcquireBack() override { return ++calls; }
  bool SwapBack() override { return true; }
  uint32_t Capacity() const override { return 3; }
  bool SetSize(skity::Vec2 size) override {
    last_size = size;
    ++sizes;
    return true;
  }
  skity::Vec2 last_size{};
};

// Preserve outputs across retries to catch writes on failure.
struct SlotProbe {
  SharedImageSink* sink;
  ClaySize size{4, 4};
  ClaySharedImageRef image = nullptr;

  ClaySharedImageSinkRef ref() const {
    return reinterpret_cast<ClaySharedImageSinkRef>(sink);
  }
  ClaySharedImageAcquireResult Acquire(
      uint32_t* age = nullptr, const ClayFenceSyncWaitContext* wait = nullptr) {
    return ClaySharedImageSinkTryAcquireBackWithWait(ref(), &size, wait, &image,
                                                     age);
  }
  void Publish() {
    CHECK_SLOT(sink->SwapBack(nullptr));
    CHECK_SLOT(ClaySharedImageSinkUpdateFront(ref(), nullptr, nullptr));
  }
  void FailRead() {
    Publish();
    auto failed = ClayCreateExternalFenceSyncWithStatus(
        [](void*, uint64_t) { return kClayFenceSyncFailed; }, nullptr, nullptr);
    ClaySharedImageSinkReleaseFront(ref(), failed);
  }
};

inline void TestUnmanagedAcquisition() {
  using Status = SharedImageSink::AcquireBackStatus;
  auto backing = fml::MakeRefCounted<UnmanagedBacking>();
  fml::RefPtr<SharedImageSink> sink =
      fml::MakeRefCounted<SharedImageSinkUnmanaged>(backing);
  auto check = [&](const auto& image, uint32_t age, uint32_t expected) {
    CHECK_SLOT(image.get() == backing.get());
    CHECK_SLOT(age == expected);
    CHECK_SLOT(backing->calls == expected && backing->sizes == expected);
    CHECK_SLOT(backing->last_size.x == expected && backing->last_size.y == 4);
  };
  Status status = Status::kUnkown;
  auto [blocking, first] = sink->AcquireBack({1, 4}, {}, &status);
  CHECK_SLOT(status == Status::kSuccess);
  check(blocking, first, 1);

  auto [attempt, second, result] = sink->TryAcquireBack({2, 4});
  CHECK_SLOT(result == Status::kUnkown);
  check(attempt, second, 2);

  auto [forced, third] = sink->AcquireBackForced({3, 4}, {}, &status);
  CHECK_SLOT(status == Status::kUnkown);
  check(forced, third, 3);
  std::puts("PASS unmanaged acquisition preserves status, size and buffer age");
}

inline void TestManagedSlots() {
  using Sink = SharedImageSink;
  using Status = Sink::AcquireBackStatus;
  {
    int a, b;
    int calls = 0;
    auto sink = fml::MakeRefCounted<SharedImageSinkManaged>(
        Sink::kTripleBuffer, [&](skity::Vec2 size, auto handle) {
          ++calls;
          return fml::MakeRefCounted<SlotBacking>(size, *handle);
        });
    sink->SetFrameAvailableCallback([] {});
    auto acquire = [&](int* handle, Status expected) {
      auto [image, age, status] = sink->TryAcquireBack({4, 4}, handle);
      CHECK_SLOT(status == expected);
      CHECK_SLOT(!!image == (expected == Status::kSuccess));
      return image;
    };
    auto first = acquire(&a, Status::kSuccess);
    CHECK_SLOT(sink->SwapBack(nullptr));
    acquire(&a, Status::kFenceFailed);
    CHECK_SLOT(calls == 1);
    auto second = acquire(&b, Status::kSuccess);
    CHECK_SLOT(sink->SwapBack(nullptr));
    CHECK_SLOT(sink->UpdateFront(nullptr) == first);
    CHECK_SLOT(sink->UpdateFront(nullptr) == second);
    sink->ReleaseFront(nullptr);
    // A is the replacement target. B belongs to another back slot.
    acquire(&b, Status::kFenceFailed);
    CHECK_SLOT(calls == 2);
    acquire(&a, Status::kSuccess);
    CHECK_SLOT(calls == 3);
    std::puts("PASS duplicate external handles rejected before factory call");
  }
  struct Gate {
    ClayFenceSyncResult result = kClayFenceSyncPending;
    int destroyed = 0;
    ClayFenceSyncRef Fence(bool track = false) {
      ClayVoidCallback cleanup = [](void* p) {
        ++static_cast<Gate*>(p)->destroyed;
      };
      return ClayCreateExternalFenceSyncWithStatus(
          [](void* p, uint64_t) { return static_cast<Gate*>(p)->result; },
          track ? cleanup : nullptr, this);
    }
  };
  auto make_sink = [](Sink::BufferMode mode, auto& handles, auto& count) {
    auto sink = fml::MakeRefCounted<SharedImageSinkManaged>(
        mode, [&handles, &count](skity::Vec2 size, auto) {
          CHECK_SLOT(static_cast<size_t>(count) < std::size(handles));
          return fml::MakeRefCounted<SlotBacking>(size, &handles[count++]);
        });
    sink->SetFrameAvailableCallback([] {});
    return sink;
  };
  {
    class CachedRepresentation final : public SharedImageRepresentation {
     public:
      using SharedImageRepresentation::SharedImageRepresentation;
      ImageRepresentationType GetType() const override {
        return ImageRepresentationType::kGL;
      }
      bool BeginRead(ClaySharedImageReadResult*) override { return true; }
      bool EndRead() override { return true; }
      bool BeginWrite(ClaySharedImageWriteResult*) override { return true; }
      bool EndWrite() override { return true; }
      void ConsumeFence(std::unique_ptr<FenceSync> fence) override {
        CHECK_SLOT(!fence);
      }
      std::unique_ptr<FenceSync> ProduceFence() override { return nullptr; }
    };
    class ConfigBacking final : public SlotBacking {
     public:
      explicit ConfigBacking(skity::Vec2 size) : SlotBacking(size, nullptr) {}
      fml::RefPtr<SharedImageRepresentation> CreateRepresentation(
          const ClaySharedImageRepresentationConfig* config) override {
        CHECK_SLOT(config && config->struct_size == sizeof(*config));
        CHECK_SLOT(config->type == kClaySharedImageRepresentationTypeGL);
        return fml::MakeRefCounted<CachedRepresentation>(fml::Ref(this));
      }
    };
    {
      auto sink = fml::MakeRefCounted<SharedImageSinkManaged>(
          Sink::kDoubleBuffer, [](skity::Vec2 size, auto) {
            return fml::MakeRefCounted<ConfigBacking>(size);
          });
      sink->SetFrameAvailableCallback([] {});
      ClaySharedImageRepresentationConfig config{};
      config.struct_size = sizeof(config);
      config.type = kClaySharedImageRepresentationTypeGL;
      SharedImageSinkAccessor writer(sink, config);
      config.struct_size = 0;  // The accessor must own a snapshot.
      auto write = [&](skity::Vec2 size) {
        auto repr = std::get<0>(writer.AcquireBack(size));
        CHECK_SLOT(repr && writer.SwapBack());
        return repr;
      };
      auto first = write({4, 4});
      auto second = write({4, 4});
      CHECK_SLOT(first != second);
      CHECK_SLOT(sink->UpdateFront(nullptr));
      CHECK_SLOT(sink->UpdateFront(nullptr));
      // Resizing the oldest slot must leave the other cache entry intact.
      auto third = write({8, 4});
      CHECK_SLOT(third != first && third != second);
      sink->ReleaseFront(nullptr);
      CHECK_SLOT(write({4, 4}) == second);
      std::puts(
          "PASS accessor copies config and evicts the oldest representation");
    }
    int handles[2]{};
    int allocated = 0, created = 0;
    Gate gate;
    auto sink = make_sink(Sink::kSingleBuffer, handles, allocated);
    SharedImageSinkAccessor writer(sink, [&](auto backing) {
      ++created;
      return fml::MakeRefCounted<CachedRepresentation>(backing);
    });
    auto release = [&] {
      CHECK_SLOT(writer.SwapBack());
      CHECK_SLOT(sink->UpdateFront(nullptr));
      ClaySharedImageSinkReleaseFront(
          reinterpret_cast<ClaySharedImageSinkRef>(sink.get()),
          gate.Fence(true));
    };
    const skity::Vec2 size{8, 8};
    Status status;
    auto first = std::get<0>(writer.AcquireBack(size, &status));
    CHECK_SLOT(first && created == 1);
    release();
    for (int i = 0; i < 100; ++i) {
      CHECK_SLOT(!std::get<0>(writer.AcquireBackForced(size, &status)));
      CHECK_SLOT(status == Status::kFencePending);
      CHECK_SLOT(!writer.SwapBack() && created == 1 && gate.destroyed == 0);
    }
    CHECK_SLOT(!std::get<0>(writer.AcquireBack({16, 8}, &status)));
    CHECK_SLOT(status == Status::kFencePending && allocated == 1);
    auto [raw, raw_age] = sink->AcquireBack(size);
    CHECK_SLOT(raw && !sink->CheckBackForCpuAccess(raw.get()));
    CHECK_SLOT(!sink->SwapBack(nullptr) && gate.destroyed == 0);
    gate.result = kClayFenceSyncSignaled;
    CHECK_SLOT(std::get<0>(writer.AcquireBack(size, &status)) == first);
    CHECK_SLOT(created == 1 && gate.destroyed == 1);
    gate.result = kClayFenceSyncFailed;
    release();
    CHECK_SLOT(!std::get<0>(writer.AcquireBack(size, &status)));
    CHECK_SLOT(status == Status::kFenceFailed && !writer.SwapBack());
    auto [replacement, age] = writer.AcquireBack(size, &status);
    CHECK_SLOT(replacement && replacement != first && age == 0 && created == 2);
    release();
    auto failed_raw = std::get<0>(sink->AcquireBack(size));
    CHECK_SLOT(failed_raw && !sink->CheckBackForCpuAccess(failed_raw.get()));
    CHECK_SLOT(!sink->SwapBack(nullptr));
  }
  std::puts("PASS pending release preserves cached representation on retry");
  for (auto mode : {Sink::kSingleBuffer, Sink::kDoubleBuffer}) {
    int handles[4]{};
    unsigned allocations = 0;
    Gate gates[2];
    auto sink = make_sink(mode, handles, allocations);
    SlotProbe probe{sink.get()};
    uint32_t age = 99;
    CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireReady);
    const auto first = probe.image;
    probe.Publish();
    ClaySharedImageSinkReleaseFront(probe.ref(), gates[0].Fence());
    if (mode == Sink::kDoubleBuffer) {
      CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireReady);
      CHECK_SLOT(probe.image != first && age == 0 && allocations == 2);
      probe.Publish();
      ClaySharedImageSinkReleaseFront(probe.ref(), gates[1].Fence());
      CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquirePending);
      CHECK_SLOT(allocations == 2);
    }
    probe.size.width = 8;
    auto previous = probe.image;
    age = 99;
    CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquirePending);
    CHECK_SLOT(probe.image == previous && age == 99);
    if (mode == Sink::kDoubleBuffer) {
      Status status;
      CHECK_SLOT(!std::get<0>(sink->AcquireBackForced({8, 4}, {}, &status)));
      CHECK_SLOT(status == Status::kFencePending);
      CHECK_SLOT(!std::get<0>(sink->AcquireBack({8, 4})));
    }
    CHECK_SLOT(allocations == (mode == Sink::kDoubleBuffer ? 2u : 1u));
    gates[allocations - 1].result = kClayFenceSyncSignaled;
    CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireReady);
    CHECK_SLOT(age == 0 && probe.image != first);
    if (mode == Sink::kDoubleBuffer) {
      CHECK_SLOT(
          reinterpret_cast<SharedImageBacking*>(first)->HasReverseFence());
    }
    std::puts(
        mode == Sink::kSingleBuffer
            ? "PASS pending resize preserves status and retries"
            : "PASS pending slot allows growth and resize of another slot");
  }

  int handles[3]{};
  int allocations = 0;
  auto sink = fml::MakeRefCounted<SharedImageSinkManaged>(
      Sink::kSingleBuffer, [&](skity::Vec2 size, auto) {
        // Fail A and B, then wrap retired A again before offering fresh C.
        const int ids[] = {0, 1, 0, 2};
        CHECK_SLOT(allocations < 4);
        return fml::MakeRefCounted<SlotBacking>(size,
                                                &handles[ids[allocations++]]);
      });
  sink->SetFrameAvailableCallback([] {});
  SlotProbe retired{sink.get()};
  for (int i = 0; i < 2; ++i) {
    CHECK_SLOT(retired.Acquire() == kClaySharedImageAcquireReady);
    retired.FailRead();
    CHECK_SLOT(retired.Acquire() == kClaySharedImageAcquireFailed);
  }
  CHECK_SLOT(retired.Acquire() == kClaySharedImageAcquireFailed);
  CHECK_SLOT(retired.Acquire() == kClaySharedImageAcquireReady &&
             allocations == 4);
  retired.Publish();
  sink->ReleaseFront(nullptr);
  auto [duplicate, age, status] = sink->TryAcquireBack({4, 4}, &handles[0]);
  CHECK_SLOT(!duplicate && status == Status::kFenceFailed && allocations == 4);
  std::puts("PASS retired handle rejected across successive replacements");
  // A late, independent proof of termination can free a quarantine entry
  // even when the original dependency has irrevocably failed.
  class DrainingFence final : public FenceSync {
   public:
    explicit DrainingFence(bool* drained) : drained_(drained) { MarkReverse(); }
    Type GetType() const override { return Type::kClientWaitOnly; }
    PollResult Poll() override { return PollResult::kFailed; }
    bool ClientWait() override { std::abort(); }
    bool CanDiscardAfterFailure() const override { return *drained_; }

   private:
    bool* drained_;
  };
  {
    bool drained[5]{};
    int ids[6]{};
    int count = 0;
    auto single = make_sink(Sink::kSingleBuffer, ids, count);
    SlotProbe probe{single.get()};
    uint32_t age = 99;
    for (int i = 0; i < 5; ++i) {
      CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireReady);
      CHECK_SLOT(single->SwapBack(nullptr));
      CHECK_SLOT(single->UpdateFront(nullptr));
      single->ReleaseFront(std::make_unique<DrainingFence>(&drained[i]));
      CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireFailed);
    }
    CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireFailed &&
               count == 5);
    drained[0] = true;
    auto before = probe.image;
    CHECK_SLOT(probe.Acquire(&age) == kClaySharedImageAcquireReady);
    CHECK_SLOT(count == 6 && age == 0 && probe.image != before);
  }
  std::puts(
      "PASS terminal proof frees a full quarantine without reusing failed "
      "storage");

  // Exhaust both the count limit and the byte limit. The failed slot
  // remains pinned, but a different slot can still make forward progress.
  for (uint32_t width : {4u, 4096u}) {
    int ids[8]{};
    int count = 0;
    auto bounded = make_sink(Sink::kDoubleBuffer, ids, count);
    SlotProbe probe{bounded.get(), {width, width}};
    const int limit = width == 4 ? 4 : 1;
    for (int i = 0; i <= limit; ++i) {
      CHECK_SLOT(probe.Acquire() == kClaySharedImageAcquireReady);
      probe.FailRead();
      CHECK_SLOT(probe.Acquire() == kClaySharedImageAcquireFailed);
    }
    CHECK_SLOT(probe.Acquire() == kClaySharedImageAcquireReady);
    auto healthy = probe.image;
    for (int i = 0; i < 8; ++i) {
      probe.Publish();
      ClaySharedImageSinkReleaseFront(probe.ref(), nullptr);
      CHECK_SLOT(probe.Acquire() == kClaySharedImageAcquireReady);
      CHECK_SLOT(probe.image == healthy && count == limit + 2);
    }
  }
  std::puts(
      "PASS full quarantine preserves healthy peer and bounds allocation");
#undef CHECK_SLOT
}
}  // namespace clay::testing
#endif  // CLAY_GFX_SHARED_IMAGE_TESTS_MANAGED_SLOT_TESTS_H_

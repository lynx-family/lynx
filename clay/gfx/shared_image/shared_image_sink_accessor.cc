// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/shared_image/shared_image_sink_accessor.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

#include "clay/gfx/shared_image/fence_sync.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#include "clay/gfx/shared_image/shared_image_representation.h"
#include "clay/gfx/shared_image/shared_image_sink.h"

namespace clay {

SharedImageSinkAccessor::SharedImageSinkAccessor(
    fml::RefPtr<SharedImageSink> sink,
    const RepresentationFactory& repr_factory)
    : sink_(std::move(sink)), repr_factory_(repr_factory) {}

// Standard backings need only a copy of the configuration. Avoid allocating
// and cloning a type-erased factory for each platform call site.
SharedImageSinkAccessor::SharedImageSinkAccessor(
    fml::RefPtr<SharedImageSink> sink,
    const ClaySharedImageRepresentationConfig& config)
    : sink_(std::move(sink)),
      config_(std::make_unique<ClaySharedImageRepresentationConfig>(config)) {}

SharedImageSinkAccessor::~SharedImageSinkAccessor() {
  repr_texture_manager_ = nullptr;
  image_repr_cache_.clear();
  if (front_repr_) {
    ReleaseFront();
  }
  if (back_repr_) {
    SwapBack();
  }
}

fml::RefPtr<SharedImageRepresentation> SharedImageSinkAccessor::UpdateFront() {
  switch (sink_->update_front_mode()) {
    case SharedImageSink::UpdateFrontMode::kSequence:
      return UpdateFrontSequence();
    case SharedImageSink::UpdateFrontMode::kLatest:
      return UpdateFrontToLatest();
    default:
      return UpdateFrontSequence();
  }
}

std::unique_ptr<FenceSync> SharedImageSinkAccessor::FinishRead() {
  std::unique_ptr<FenceSync> front_fence;
  if (front_repr_) {
    if (!front_repr_->EndRead()) {
      LogSharedImageError("Failed to end read");
    }
    // Return the slot even after failed access, preserving its failure fence.
    front_fence = front_repr_->ProduceFence();
    front_repr_ = nullptr;
  }
  return front_fence;
}

fml::RefPtr<SharedImageRepresentation> SharedImageSinkAccessor::BindFront(
    SharedImageBacking* backing) {
  front_repr_ = GetRepresentation(backing);
  if (!front_repr_) {
    // No read was started. Return the slot with its original dependency so
    // allocation failure cannot strand a single-buffer producer or lose sync.
    sink_->ReleaseFront(backing->GetFenceSync());
    return nullptr;
  }
  front_repr_->ConsumeFence(backing->GetFenceSync());
  return front_repr_;
}

fml::RefPtr<SharedImageRepresentation>
SharedImageSinkAccessor::UpdateFrontSequence() {
  auto backing = sink_->UpdateFront(FinishRead());
  return backing ? BindFront(backing.get()) : nullptr;
}

fml::RefPtr<SharedImageRepresentation>
SharedImageSinkAccessor::UpdateFrontToLatest() {
  if (front_repr_ &&
      front_repr_->GetBacking()->RequiresReadCompletionBeforeUpdate()) {
    // The backing identity is unchanged when SurfaceTexture latches a new
    // image. Close the previous read and consume dependencies on every update.
    return UpdateFrontSequence();
  }
  std::unique_ptr<FenceSync> front_fence;
  if (front_repr_) {
    front_fence = front_repr_->ProduceFence();
  }
  fml::RefPtr<SharedImageBacking> backing =
      sink_->UpdateFrontToLatest(std::move(front_fence));
  if (!backing) {
    return nullptr;
  }
  if (front_repr_ && backing.get() == front_repr_->GetBacking()) {
    return front_repr_;
  }
  if (front_repr_ && !front_repr_->EndRead()) {
    LogSharedImageError("Failed to end read");
  }
  return BindFront(backing.get());
}

void SharedImageSinkAccessor::ReleaseFront() {
  sink_->ReleaseFront(FinishRead());
}

std::tuple<fml::RefPtr<SharedImageRepresentation>, uint32_t>
SharedImageSinkAccessor::AcquireBack(
    const skity::Vec2& size, SharedImageSink::AcquireBackStatus* out_status) {
  auto [repr, age, status] = AcquireForWrite(size, AcquireMode::kBlocking);
  if (out_status) *out_status = status;
  return {repr, age};
}

std::tuple<fml::RefPtr<SharedImageRepresentation>, uint32_t>
SharedImageSinkAccessor::AcquireBackForced(
    const skity::Vec2& size, SharedImageSink::AcquireBackStatus* status) {
  auto [repr, age, result] = AcquireForWrite(size, AcquireMode::kForced);
  if (status) *status = result;
  return {repr, age};
}

std::tuple<fml::RefPtr<SharedImageRepresentation>, uint32_t,
           SharedImageSink::AcquireBackStatus>
SharedImageSinkAccessor::TryAcquireBack(const skity::Vec2& size) {
  return AcquireForWrite(size, AcquireMode::kTry);
}

std::tuple<fml::RefPtr<SharedImageRepresentation>, uint32_t,
           SharedImageSink::AcquireBackStatus>
SharedImageSinkAccessor::AcquireForWrite(const skity::Vec2& size,
                                         AcquireMode mode) {
  using Status = SharedImageSink::AcquireBackStatus;
  using Poll = FenceSync::PollResult;
  using Clock = std::chrono::steady_clock;
  const auto deadline = mode == AcquireMode::kBlocking
                            ? Clock::now() + std::chrono::milliseconds(500)
                            : Clock::time_point{};
  const auto attempts = std::max(1u, sink_->Capacity());
  for (uint32_t i = 0; i < attempts; ++i) {
    auto [backing, age, status] = sink_->AcquireInternal(size, {}, mode);
    if (!backing) return {nullptr, 0, status};
    // A consumer can keep sampling the old front across multiple frames.
    // Poll its lease before creating or evicting any GPU representation.
    auto fence = backing->GetFenceSync();
    const bool reverse = fence && fence->IsReverse() && sink_->IsManaged();
    const bool external =
        reverse && fence->GetType() == FenceSync::Type::kClientWaitOnly;
    const bool native = reverse && !external;
    auto state = Poll::kSignaled;
    if (external) {
      using std::chrono::nanoseconds;
      auto remaining = Clock::duration::zero();
      if (mode == AcquireMode::kBlocking) {
        remaining = std::max(remaining, deadline - Clock::now());
      }
      state = fence->CheckAccess(
          std::chrono::duration_cast<nanoseconds>(remaining).count());
      if (state == Poll::kSignaled && sink_->IsAttached()) fence.reset();
    }
    fml::RefPtr<SharedImageRepresentation> repr;
    if (!external || !fence) {
      repr = GetRepresentation(backing.get());
      if (!repr || repr->IsContextLost()) {
        if (fence) backing->SetFenceSync(std::move(fence));
        sink_->DeferBack(backing.get(), false);
        return {nullptr, 0, repr ? Status::kFenceFailed : Status::kUnkown};
      }
      if (native) state = fence->CheckAccess(0);
      if (!native || (sink_->IsAttached() && state != Poll::kFailed)) {
        repr->ConsumeFence(std::move(fence));
      }
    }
    if (fence) backing->SetFenceSync(std::move(fence));
    if (!repr || (native && backing->HasReverseFence())) {
      // A native wait that failed to submit restores its dependency. Evict
      // only that representation. A pending lease never touches the cache.
      if (repr) {
        auto prev = image_repr_cache_.before_begin();
        for (const auto& entry : image_repr_cache_) {
          if (entry == repr) {
            image_repr_cache_.erase_after(prev);
            break;
          }
          ++prev;
        }
        back_repr_ = nullptr;
      }
      const bool failed = state == Poll::kFailed;
      const bool another = sink_->DeferBack(backing.get(), failed, i + 1);
      if (!sink_->IsAttached()) return {nullptr, 0, Status::kDetached};
      if (failed || (repr && repr->IsContextLost())) {
        return {nullptr, 0, Status::kFenceFailed};
      }
      if (!another) break;
      continue;
    }
    if (repr->IsContextLost()) {
      sink_->DeferBack(backing.get(), true);
      return {nullptr, 0, Status::kFenceFailed};
    }
    back_repr_ = std::move(repr);
    return {back_repr_, age, Status::kSuccess};
  }
  return {nullptr, 0, Status::kFencePending};
}

bool SharedImageSinkAccessor::SwapBack() {
  if (!back_repr_) {
    return false;
  }
  const bool write_succeeded = back_repr_->EndWrite();
  auto fence = back_repr_->ProduceFence();
  if (back_repr_->IsContextLost() && sink_->IsManaged()) {
    if (fence) back_repr_->GetBacking()->SetFenceSync(std::move(fence));
    sink_->DeferBack(back_repr_->GetBacking(), true);
    back_repr_ = nullptr;
    return false;
  }
  if (!write_succeeded) {
    LogSharedImageError("Failed to end write");
  }
  // Return the slot even after failed access, passing on the failed dependency.
  const bool swapped = sink_->SwapBack(std::move(fence));
  if (swapped) {
    back_repr_ = nullptr;
  }
  // On rejection, keep the representation for retry. A detached managed sink
  // retains the current slot and stores the produced fence on its backing.
  return swapped && write_succeeded;
}

fml::RefPtr<SharedImageRepresentation>
SharedImageSinkAccessor::GetRepresentation(SharedImageBacking* backing) {
  // New entries go at the head. Track the predecessor of the oldest
  // entry during lookup so eviction needs no second traversal.
  auto prev = image_repr_cache_.before_begin();
  auto oldest_prev = prev;
  size_t count = 0;
  for (auto it = image_repr_cache_.begin(); it != image_repr_cache_.end();
       ++it) {
    if ((*it)->GetBacking() == backing) return *it;
    oldest_prev = prev;
    prev = it;
    ++count;
  }
  const auto capacity = sink_->Capacity();
  if (capacity && count >= capacity) image_repr_cache_.erase_after(oldest_prev);
  fml::RefPtr<SharedImageRepresentation> repr =
      config_ ? backing->CreateRepresentation(config_.get())
              : repr_factory_(fml::Ref(backing));
  if (!repr) {
    return nullptr;
  }

  if (!repr_texture_manager_) {
    repr_texture_manager_ = repr->GetTextureManager();
  }
  repr->SetTextureManager(repr_texture_manager_);

  if (sink_->Capacity() > 0) {
    image_repr_cache_.push_front(repr);
  }
  return repr;
}
}  // namespace clay

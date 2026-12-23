// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/gfx/shared_image/shared_image_sink.h"

#include <string>
#include <utility>

#include "clay/fml/logging.h"
#include "clay/gfx/shared_image/fence_sync.h"
#include "clay/gfx/shared_image/shared_image_backing.h"
#include "clay/gfx/shared_image/shared_image_representation.h"

namespace clay {

bool SharedImageSink::CheckBackForCpuAccess(SharedImageBacking* backing) {
  auto fence = backing->GetFenceSync();
  if (!fence) return true;
  using Poll = FenceSync::PollResult;
  const auto result =
      fence->IsReverse()
          ? fence->CheckAccess(0)
          : (fence->ClientWait() ? Poll::kSignaled : Poll::kFailed);
  if (result == Poll::kSignaled) return true;
  backing->SetFenceSync(std::move(fence));
  DeferBack(backing, result == Poll::kFailed);
  return false;
}

SharedImageSink::SharedImageSink(UpdateFrontMode update_front_mode,
                                 bool managed)
    : update_front_mode_(update_front_mode), managed_(managed) {}

SharedImageSinkManaged::SharedImageSinkManaged(
    BufferMode buffer_mode, const SharedImageFactory& shared_image_factory,
    UpdateFrontMode update_front_mode)
    : SharedImageSink(update_front_mode, true),
      capacity_(buffer_mode),
      shared_image_factory_(std::move(shared_image_factory)) {}

SharedImageSinkManaged::~SharedImageSinkManaged() = default;

bool SharedImageSinkManaged::UpdateSharedImageFactory(
    const SharedImageFactory& factory) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!factory) return false;
  for (const auto& slot : back_backings_) {
    if (slot.is_current) return false;
  }
  shared_image_factory_ = factory;
  ++generation_;
  return true;
}

bool SharedImageSinkManaged::IsAttached() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !!frame_available_callback_;
}

bool SharedImageSinkManaged::DeferBack(SharedImageBacking* backing, bool failed,
                                       uint32_t pending_count) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (back_backings_.empty()) return false;
  auto& slot = back_backings_.front();
  if (!slot.is_current || slot.shared_image.get() != backing) return false;
  slot.is_current = false;
  slot.failed |= failed;
  if (!failed && pending_count >= back_backings_.size() &&
      frame_available_callback_ && !slot.external &&
      back_backings_.size() + front_backings_.size() < capacity_) {
    SharedImageSlot fresh;
    if (ReplaceBacking(fresh, backing->GetSize(), {}, lock) !=
        AcquireBackStatus::kSuccess) {
      return false;
    }
    back_backings_.push_front(std::move(fresh));
    return true;
  }
  if (back_backings_.size() < 2) return false;
  back_backings_.splice(back_backings_.end(), back_backings_,
                        back_backings_.begin());
  return true;
}

SharedImageSink::AcquireBackStatus SharedImageSinkManaged::ReplaceBacking(
    SharedImageSlot& slot, skity::Vec2 size,
    std::optional<GraphicsMemoryHandle> gfx_handle,
    std::unique_lock<std::mutex>& lock) {
  using Poll = FenceSync::PollResult;
  if (slot.shared_image && !slot.failed &&
      (slot.generation != generation_ ||
       slot.shared_image->HasReverseFence())) {
    auto fence = slot.shared_image->GetFenceSync();
    if (fence) {
      // Reserve the slot while waiting outside the queue lock. A single-buffer
      // reader and configuration updates must not steal it during retirement.
      bool was_current = slot.is_current;
      slot.is_current = true;
      lock.unlock();
      const auto state =
          fence->IsReverse()
              ? fence->CheckAccess(0)
              : (fence->ClientWait() ? Poll::kSignaled : Poll::kPending);
      if (state == Poll::kSignaled) fence.reset();
      lock.lock();
      slot.is_current = was_current;
      if (fence) {
        slot.shared_image->SetFenceSync(std::move(fence));
        if (state != Poll::kFailed) return AcquireBackStatus::kFencePending;
        slot.failed = true;
      }
    }
  }

  size_t bytes = 0;
  const bool quarantine =
      slot.failed && !slot.shared_image->CanDiscardAfterFailure();
  if (slot.failed && (slot.external || gfx_handle.value_or(nullptr))) {
    return AcquireBackStatus::kFenceFailed;
  }
  if (quarantine) {
    // A wrapper around the same external allocation is not a replacement.
    // Bound both the number and the estimated RGBA bytes held in quarantine.
    constexpr size_t kMaxBytes = 64 * 1024 * 1024;
    const auto old_size = slot.shared_image->GetSize();
    const double estimate = 4.0 * old_size.x * old_size.y;
    if (retired_count_ == retired_.size() ||
        !(estimate >= 0 && estimate <= kMaxBytes - retired_bytes_)) {
      return AcquireBackStatus::kFenceFailed;
    }
    bytes = static_cast<size_t>(estimate);
  }
  auto conflicts = [&](GraphicsMemoryHandle handle,
                       const SharedImageBacking* candidate) {
    auto aliases = [&](const auto& other) {
      return other.get() == candidate ||
             (handle && other->GetGFXHandle() == handle);
    };
    for (const auto& retired : retired_) {
      if (!retired) break;
      if (aliases(retired)) return true;
    }
    for (const auto& other : back_backings_) {
      if ((&other != &slot || slot.failed) && aliases(other.shared_image)) {
        return true;
      }
    }
    for (const auto& other : front_backings_) {
      if (aliases(other.shared_image)) return true;
    }
    return false;
  };
  // A factory may adopt the caller's reference. Reject duplicate external
  // handles before ownership transfers so the caller can release on failure.
  if (auto handle = gfx_handle.value_or(nullptr);
      handle && conflicts(handle, nullptr)) {
    return AcquireBackStatus::kFenceFailed;
  }
  auto replacement = shared_image_factory_(size, gfx_handle);
  if (!replacement) return AcquireBackStatus::kUnkown;
  // The factory may return an existing backing or wrap a different allocation.
  if (conflicts(replacement->GetGFXHandle(), replacement.get())) {
    return AcquireBackStatus::kFenceFailed;
  }
  if (quarantine) {
    retired_bytes_ += bytes;
    FML_LOG(WARNING) << "Retiring failed shared image, retained bytes: "
                     << retired_bytes_;
    retired_[retired_count_++] = std::move(slot.shared_image);
  }
  slot = SharedImageSlot{.shared_image = std::move(replacement),
                         .generation = generation_,
                         .external = gfx_handle.value_or(nullptr) != nullptr};
  return AcquireBackStatus::kSuccess;
}

void SharedImageSinkManaged::UpdateBufferMode(BufferMode mode) {
  capacity_ = mode;
}

void SharedImageSinkManaged::SetFrameAvailableCallback(
    const fml::closure& callback) {
  std::lock_guard<std::mutex> l(mutex_);

  frame_available_callback_ = callback;

  backings_cond_.notify_one();
}

void SharedImageSinkManaged::ClearBackFences() {
  // Release callbacks must run after the lock is dropped. The number of
  // backings is known under the lock, including on-demand buffers.
  using Fence = std::unique_ptr<FenceSync>;
  std::unique_ptr<Fence[]> discarded;
  std::lock_guard<std::mutex> l(mutex_);
  if (back_backings_.empty()) return;
  discarded = std::make_unique<Fence[]>(back_backings_.size());
  size_t n = 0;
  for (auto& slot : back_backings_) {
    if (!slot.failed && !slot.shared_image->HasReverseFence()) {
      discarded[n++] = slot.shared_image->GetFenceSync();
    }
  }
}

fml::RefPtr<SharedImageBacking> SharedImageSinkManaged::UpdateFront(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  std::unique_lock<std::mutex> l(mutex_);

  InternalReleaseCurrentFront(std::move(produced_fence_sync));

  if (front_backings_.empty()) {
    if (capacity_ == BufferMode::kSingleBuffer && !back_backings_.empty()) {
      // Single Buffer Synchronous Mode
      if (back_backings_.front().is_current) {
        // Wait for back releasing
        if (!front_cond_.wait_for(l, timeout_,
                                  [&] { return !front_backings_.empty(); })) {
          LogSharedImageError("timeout to wait front available");
          return nullptr;
        }
      } else {
        // Never expose an unresolved release dependency as a fresh front.
        if (back_backings_.front().failed ||
            back_backings_.front().shared_image->HasReverseFence()) {
          return nullptr;
        }
        // Steal the backing directly
        front_backings_.swap(back_backings_);
      }
    } else {
      LogSharedImageError("no pending front available");
      return nullptr;
    }
  }

  auto& curr_front = front_backings_.front();

  curr_front.is_current = true;

  return curr_front.shared_image;
}

fml::RefPtr<SharedImageBacking> SharedImageSinkManaged::UpdateFrontToLatest(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  std::unique_lock<std::mutex> l(mutex_);
  if (front_backings_.empty()) {
    return nullptr;
  }
  while (front_backings_.size() > 1) {
    front_backings_.front().is_current = true;
    // The fence sync is in fact only moved once for the head of front backings
    InternalReleaseCurrentFront(std::move(produced_fence_sync));
  }
  auto& curr_front = front_backings_.front();

  curr_front.is_current = true;

  return curr_front.shared_image;
}

void SharedImageSinkManaged::ReleaseFront(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  std::lock_guard<std::mutex> l(mutex_);

  InternalReleaseCurrentFront(std::move(produced_fence_sync));
}

std::tuple<fml::RefPtr<SharedImageBacking>, uint32_t>
SharedImageSink::AcquireBack(skity::Vec2 size,
                             std::optional<GraphicsMemoryHandle> gfx_handle,
                             AcquireBackStatus* out_status) {
  auto [image, age, status] =
      AcquireInternal(size, gfx_handle, AcquireMode::kBlocking);
  if (out_status) *out_status = status;
  return {std::move(image), age};
}

std::tuple<fml::RefPtr<SharedImageBacking>, uint32_t>
SharedImageSink::AcquireBackForced(
    skity::Vec2 size, std::optional<GraphicsMemoryHandle> gfx_handle,
    AcquireBackStatus* status) {
  auto [image, age, result] =
      AcquireInternal(size, gfx_handle, AcquireMode::kForced);
  if (status) *status = result;
  return {std::move(image), age};
}

SharedImageSink::AcquireResult SharedImageSinkManaged::AcquireInternal(
    skity::Vec2 size, std::optional<GraphicsMemoryHandle> gfx_handle,
    AcquireMode mode) {
  using Status = AcquireBackStatus;
  // Destroy drained objects after unlocking, including any release hooks.
  decltype(retired_) drained;
  std::unique_lock<std::mutex> lock(mutex_);
  // Only pay for native status queries on the failure path. A terminal
  // callback error alone is never a proof that the GPU stopped reading.
  if (retired_count_ && !back_backings_.empty() &&
      back_backings_.front().failed) {
    // Scan backwards so a moved tail entry has already been checked.
    for (size_t i = retired_count_; i > 0; --i) {
      auto& backing = retired_[i - 1];
      if (!backing->CanDiscardAfterFailure()) continue;
      const auto size = backing->GetSize();
      retired_bytes_ -= static_cast<size_t>(4.0 * size.x * size.y);
      drained[i - 1] = std::move(backing);
      --retired_count_;
      if (i - 1 != retired_count_)
        backing = std::move(retired_[retired_count_]);
    }
  }
  // Blocking multi-buffer producers historically allocate on demand.
  const bool unbounded =
      mode == AcquireMode::kBlocking && capacity_ == kMultiBuffer;
  const bool fresh = capacity_ == kNoBuffer;
  if (!fresh && !unbounded && back_backings_.empty() &&
      front_backings_.size() >= capacity_) {
    if (mode == AcquireMode::kTry) {
      return {nullptr, 0,
              frame_available_callback_ ? Status::kFullAttach
                                        : Status::kFullDetach};
    }
    if (mode == AcquireMode::kForced) {
      if (!frame_available_callback_) return {nullptr, 0, Status::kDetached};
      if (front_backings_.back().is_current)
        return {nullptr, 0, Status::kFullAttach};
      back_backings_.splice(back_backings_.begin(), front_backings_,
                            --front_backings_.end());
    } else if (!backings_cond_.wait_for(lock, timeout_, [&] {
                 return !back_backings_.empty() || !frame_available_callback_;
               })) {
      return {nullptr, 0, Status::kFullAttach};
    }
  }
  if (!fresh && mode != AcquireMode::kTry && !frame_available_callback_ &&
      (!back_backings_.empty() || front_backings_.size() >= capacity_)) {
    return {nullptr, 0, Status::kDetached};
  }

  // Scan each available slot once. A pending resize must preserve the
  // dependency and must not prevent a different buffer from being used.
  size_t remaining = fresh ? 0 : back_backings_.size();
  bool blocked_by_failure = false;
  while (remaining > 0) {
    --remaining;
    auto& slot = back_backings_.front();
    if (slot.failed || slot.generation != generation_ ||
        slot.shared_image->GetSize() != size || gfx_handle.value_or(nullptr)) {
      auto status = ReplaceBacking(slot, size, gfx_handle, lock);
      // Reverse dependencies are polled rather than blocked on, so a pending
      // reverse fence may be skipped once to use another slot. Legacy fences
      // keep their blocking ClientWait contract: an unresolved dependency fails
      // this acquisition and must not be rotated or replaced with a new buffer.
      const bool reverse_pending = status == Status::kFencePending &&
                                   slot.shared_image->HasReverseFence();
      // A full quarantine must not starve another usable slot. Keep the
      // failed allocation pinned and rotate it at most once per acquisition.
      if ((reverse_pending ||
           (status == Status::kFenceFailed && slot.failed && !slot.external)) &&
          !gfx_handle.value_or(nullptr)) {
        blocked_by_failure |= status == Status::kFenceFailed;
        back_backings_.splice(back_backings_.end(), back_backings_,
                              back_backings_.begin());
        continue;
      }
      if (status != Status::kSuccess) return {nullptr, 0, status};
    }
    slot.is_current = true;
    uint32_t age = slot.swap_id ? swap_counter_ - *slot.swap_id : 0;
    return {slot.shared_image, age, Status::kSuccess};
  }

  // Even an on-demand producer must not grow without bound while old
  // allocations are pinned by pending resize dependencies.
  if (!fresh && !back_backings_.empty() &&
      back_backings_.size() + front_backings_.size() >= capacity_) {
    return {nullptr, 0,
            blocked_by_failure ? Status::kFenceFailed : Status::kFencePending};
  }
  SharedImageSlot slot;
  auto status = ReplaceBacking(slot, size, gfx_handle, lock);
  if (status != Status::kSuccess) return {nullptr, 0, status};
  slot.is_current = true;
  if (fresh && !back_backings_.empty()) back_backings_.pop_front();
  back_backings_.push_front(std::move(slot));
  return {back_backings_.front().shared_image, 0, Status::kSuccess};
}

bool SharedImageSinkManaged::SwapBack(std::unique_ptr<FenceSync> fence_sync) {
  std::lock_guard<std::mutex> l(mutex_);
  if (back_backings_.empty() || !back_backings_.front().is_current) {
    LogSharedImageError("no current backing to swap");
    return false;
  }

  auto& curr_backing = back_backings_.front();

  // Take ownership before checking attachment: rejection keeps the current
  // slot, so its dependency must survive accessor or representation recreation.
  // A retry without a new fence must not clear the retained dependency.
  if (fence_sync) {
    curr_backing.shared_image->SetFenceSync(std::move(fence_sync));
  }
  if (!frame_available_callback_) {
    return false;
  }

  curr_backing.swap_id = swap_counter_++;
  curr_backing.is_current = false;

#if 0
  {
    std::string path =
        "Sink" + std::to_string(reinterpret_cast<intptr_t>(this)) + "_swap_" +
        std::to_string(*curr_backing.swap_id) + ".png";
    curr_backing.shared_image->DumpToPng(path);
  }
#endif

  front_backings_.splice(front_backings_.end(), back_backings_,
                         back_backings_.begin());
  if (capacity_ == 1) {
    // Single Buffer Synchronous Mode, we need to notify the front
    front_cond_.notify_one();
  }

  if (frame_available_callback_) {
    frame_available_callback_();
  }

  return true;
}

void SharedImageSinkManaged::InternalReleaseCurrentFront(
    std::unique_ptr<FenceSync>&& fence_sync) {
  if (front_backings_.empty() || !front_backings_.front().is_current) {
    return;
  }

  if (capacity_ == BufferMode::kNoBuffer) {
    // When capacity equals to ZERO, back would always push back new backings
    // so there is no need to reuse backing here.
    front_backings_.pop_front();
  } else {
    auto& curr_front = front_backings_.front();
    curr_front.is_current = false;
    curr_front.shared_image->SetFenceSync(std::move(fence_sync));
    back_backings_.splice(back_backings_.end(), front_backings_,
                          front_backings_.begin());
  }
  backings_cond_.notify_one();
}

SharedImageSinkUnmanaged::SharedImageSinkUnmanaged(
    fml::RefPtr<SharedImageBackingUnmanaged> buffer_unmanaged,
    UpdateFrontMode update_front_mode)
    : SharedImageSink(update_front_mode, false),
      buffer_unmanaged_(std::move(buffer_unmanaged)) {}

SharedImageSinkUnmanaged::~SharedImageSinkUnmanaged() = default;

void SharedImageSinkUnmanaged::SetFrameAvailableCallback(
    const fml::closure& callback) {
  buffer_unmanaged_->SetFrameAvailableCallback(callback);
}

fml::RefPtr<SharedImageBacking> SharedImageSinkUnmanaged::UpdateFront(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  AcceptFence(std::move(produced_fence_sync));
  if (!buffer_unmanaged_->UpdateFront()) {
    if (!buffer_unmanaged_->RequiresReadCompletionBeforeUpdate()) {
      LogSharedImageError("Failed to UpdateFront");
    }
    return nullptr;
  }
  return buffer_unmanaged_;
}

fml::RefPtr<SharedImageBacking> SharedImageSinkUnmanaged::UpdateFrontToLatest(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  return UpdateFront(std::move(produced_fence_sync));
}

void SharedImageSinkUnmanaged::ReleaseFront(
    std::unique_ptr<FenceSync> produced_fence_sync) {
  AcceptFence(std::move(produced_fence_sync));
  buffer_unmanaged_->ReleaseFront();
}

SharedImageSink::AcquireResult SharedImageSinkUnmanaged::AcquireInternal(
    skity::Vec2 size, std::optional<GraphicsMemoryHandle> gfx_handle,
    AcquireMode mode) {
  if (gfx_handle.value_or(nullptr)) {
    LogSharedImageError("Unmanaged sink cannot retain gfx_handle");
  }
  if (size.x > 0 && size.y > 0 && !buffer_unmanaged_->SetSize(size)) {
    LogSharedImageError("Unmanaged sink requires an internal buffer size");
  }
  // Only blocking acquisition reports success for unmanaged buffers.
  return {buffer_unmanaged_, buffer_unmanaged_->AcquireBack(),
          mode == AcquireMode::kBlocking ? AcquireBackStatus::kSuccess
                                         : AcquireBackStatus::kUnkown};
}

void SharedImageSinkUnmanaged::AcceptFence(
    std::unique_ptr<FenceSync> fence_sync) {
  if (fence_sync && !buffer_unmanaged_->AcceptFence(std::move(fence_sync))) {
    FML_LOG(WARNING) << "Unmanaged shared image sink does not support fence";
  }
}

bool SharedImageSinkUnmanaged::SwapBack(std::unique_ptr<FenceSync> fence_sync) {
  AcceptFence(std::move(fence_sync));
  return buffer_unmanaged_->SwapBack();
}

uint32_t SharedImageSinkUnmanaged::Capacity() const {
  return buffer_unmanaged_->Capacity();
}

}  // namespace clay

// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_RESOURCE_IMAGE_CACHE_H_
#define CLAY_UI_RESOURCE_IMAGE_CACHE_H_

#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "base/include/fml/task_runner.h"
#include "clay/common/sys_info.h"
#if defined(OS_ANDROID) || defined(OS_IOS)
#include "clay/common/trail_settings.h"
#endif
#include "clay/gfx/geometry/size.h"
#include "clay/gfx/graphics_isolate.h"
#include "clay/gfx/image/image.h"

namespace clay {

constexpr size_t kMBytes = 1024 * 1024;  // 1MB
#if OS_ANDROID
constexpr size_t kImageCacheMaxBytes = 32 * kMBytes;  // 32MB
#elif OS_WIN || OS_MAC
constexpr size_t kImageCacheMaxBytes = 128 * kMBytes;  // 128MB
#else
constexpr size_t kImageCacheMaxBytes = 16 * kMBytes;  // 16MB
#endif
constexpr size_t kImageCacheMaxBytesLowMem = 16 * kMBytes;  // 16MB
constexpr float kDesiredOccupancyRatio = 0.8f;

constexpr size_t kMaxItemBytes = 4 * kMBytes;
constexpr size_t kMaxCleanItemsPerCell = 10;

#if OS_WIN || OS_MAC
constexpr int64_t kMaxTimeToLive = 360;  // 360 seconds
constexpr int64_t kPruneInterval = 60;   // 60 second.
#else
constexpr int64_t kMaxTimeToLive = 60;  // 60 seconds
constexpr int64_t kPruneInterval = 1;   // 1 second.
#endif

template <class T>
class ImageCache : public std::enable_shared_from_this<ImageCache<T>> {
 public:
  explicit ImageCache(
      fml::RefPtr<fml::TaskRunner> ui_task_runner,
      fml::RefPtr<fml::TaskRunner> cleanup_task_runner = nullptr)
      : ui_task_runner_(std::move(ui_task_runner)),
        cleanup_task_runner_(std::move(cleanup_task_runner)),
        current_cache_bytes_(0),
        max_cached_bytes_(SysInfo::IsLowEndDevice() ? kImageCacheMaxBytesLowMem
                                                    : kImageCacheMaxBytes) {
    desired_cache_bytes_ = max_cached_bytes_ * kDesiredOccupancyRatio;
  }
  ~ImageCache() { ClearCacheInternal(); }

  // Track the asset, never a view's playback state. Skia keeps a strong
  // reference until the last UI instance is released on the next UI turn.
  void Track(const std::shared_ptr<T>& image, const std::string& key) {
    // Reuse the asset URL for normal requests. Only inline content needs
    // a separate digest, including SVG with an empty URL.
    if (key != image->GetUrl()) image->SetCacheIdentifier(key);
#ifdef ENABLE_SKITY
    if (active_.size() >= next_prune_size_) {
      for (auto it = active_.begin(); it != active_.end();) {
        if (it->second.expired()) {
          it = active_.erase(it);
        } else {
          ++it;
        }
      }
      next_prune_size_ = active_.size() * 2 + 64;
    }
    // SVG has no allocation to budget until the first rasterization.
    if (!image->IsSVG()) Retain(image);
#else
    image->SetIsActive(true);
#endif
    active_.emplace(key, image);
  }

  void Retain(const std::shared_ptr<T>& image) {
    const auto& key = image->GetCacheIdentifier();
    StoreImage(std::hash<std::string>{}(key), key, image);
  }

  ImageHandle Acquire(const std::string& key,
                      std::optional<Size> size = Size{}) {
    auto image = FindAsset(key, size);
    return image ? image->NewInstance() : nullptr;
  }

  std::shared_ptr<T> FindAsset(const std::string& key,
                               std::optional<Size> size) {
    FML_DCHECK(ui_task_runner_->RunsTasksOnCurrentThread());
    if (key.empty()) return nullptr;
#ifdef ENABLE_SKITY
    // Concurrent host requests may complete with different decode bounds.
    std::shared_ptr<T> best;
    auto range = active_.equal_range(key);
    for (auto it = range.first; it != range.second;) {
      auto image = it->second.lock();
      if (!image) {
        it = active_.erase(it);
        continue;
      }
      ++it;
      if ((!size || image->MatchesDecodeSize(*size)) &&
          (!best || image->GetGraphicsImageAllocSize() <
                        best->GetGraphicsImageAllocSize())) {
        best = std::move(image);
      }
    }
    if (best && !cache_map_.empty())
      Touch(std::hash<std::string>{}(key), key, best.get());
    return best;
#else
    auto first = active_.lower_bound(key);
    if (first == active_.end() || first->first != key) {
      auto cached = TakeImage(std::hash<std::string>{}(key), key);
      if (cached) Track(cached, key);
      return cached;
    }
    if (first->second->IsSingleFrameImage()) return first->second;
    // Reuse an idle player before allocating another cursor for this source.
    for (auto it = first; it != active_.end() && it->first == key; ++it) {
      if (!it->second->GetUIAccessorCount()) return it->second;
    }
    auto clone = T::CloneImage(first->second);
    Track(clone, key);
    return clone;
#endif
  }

#ifndef ENABLE_SKITY
  void Release(const T* image) {
    FML_DCHECK(ui_task_runner_->RunsTasksOnCurrentThread());
    const auto& key = image->GetCacheIdentifier();
    auto range = active_.equal_range(key);
    for (auto it = range.first; it != range.second; ++it) {
      if (it->second.get() != image) continue;
      // Duplicate release tasks must never retire a different player.
      it->second->SetIsActive(false);
      if (it == range.first && std::next(it) == range.second)
        Retain(it->second);
      active_.erase(it);
      return;
    }
  }

  bool UpdateCachedImageData(const std::string& key, const GrDataPtr& data) {
    auto range = active_.equal_range(key);
    for (auto it = range.first; it != range.second; ++it)
      it->second->SetRawData(data);
    return range.first != range.second;
  }
#endif

  void StoreImage(size_t cache_key_hash, const std::string& identifier,
                  std::shared_ptr<T> image, bool is_prune_old_images = true) {
#if defined(ENABLE_PLATFORM_DECODE) || OS_WIN || OS_MAC
    FML_DCHECK(ui_task_runner_->RunsTasksOnCurrentThread());

    if (!IsImageCacheEnabled()) {
      ClearCacheInternal();
      return;
    }

    size_t bytes = image->GetGraphicsImageAllocSize();
    if (bytes > kMaxItemBytes || bytes == 0) {
      FML_LOG(INFO) << "image bytes is " + std::to_string(bytes);
      return;
    }

    // Keep one budgeted entry per hash, including out-of-order completions.
    auto [slot, inserted] =
        cache_map_.try_emplace(cache_key_hash, cache_list_.end());
    if (!inserted) {
      current_cache_bytes_ -= slot->second->bytes_;
      cache_list_.erase(slot->second);
    }
    cache_list_.emplace_back(cache_key_hash, identifier, fml::TimePoint::Now(),
                             bytes, std::move(image));
    slot->second = std::prev(cache_list_.end());
    current_cache_bytes_ += bytes;

    // Clean to max bytes if cache bytes is too large.
    if (current_cache_bytes_ > max_cached_bytes_) {
      CleanTo(desired_cache_bytes_);
    }

    if (!has_flying_prune_task_ && is_prune_old_images) {
      PruneOldImages();
    }
#endif
  }

  std::shared_ptr<T> TakeImage(size_t cache_key_hash,
                               const std::string& identifier) {
#if defined(ENABLE_PLATFORM_DECODE) || OS_WIN || OS_MAC
    auto found = Lookup(cache_key_hash, identifier);
    if (found == cache_map_.end()) return nullptr;
    auto image = std::move(found->second->image_);
    current_cache_bytes_ -= found->second->bytes_;
    cache_list_.erase(found->second);
    cache_map_.erase(found);
    return image;
#else
    return nullptr;
#endif
  }

  std::shared_ptr<T> FindImage(size_t hash, const std::string& identifier) {
    auto found = Lookup(hash, identifier);
    return found == cache_map_.end() ? nullptr : found->second->image_;
  }

  void Touch(size_t hash, const std::string& identifier, const T* image) {
    auto it = Lookup(hash, identifier);
    if (it != cache_map_.end() && it->second->image_.get() == image) {
      it->second->time_stamp_ = fml::TimePoint::Now();
      cache_list_.splice(cache_list_.end(), cache_list_, it->second);
    }
  }

  void ClearCache() {
#if defined(ENABLE_PLATFORM_DECODE) || OS_WIN || OS_MAC
    FML_DCHECK(ui_task_runner_->RunsTasksOnCurrentThread());
#ifdef ENABLE_SKITY
    // Backgrounding drops the LRU, but visible views still share their assets.
    // Hide idle entries before the cleanup task releases its strong references.
    for (const auto& item : cache_list_) {
      if (item.image_.use_count() != 1) continue;
      auto range = active_.equal_range(item.identifier_);
      for (auto it = range.first; it != range.second; ++it) {
        if (it->second.lock() == item.image_) {
          active_.erase(it);
          break;
        }
      }
    }
#endif
    ClearCacheInternal();
#endif
  }

 private:
  auto Lookup(size_t hash, const std::string& key) {
    FML_DCHECK(ui_task_runner_->RunsTasksOnCurrentThread());
    if (!IsImageCacheEnabled()) {
      ClearCacheInternal();
      return cache_map_.end();
    }
    auto it = cache_map_.find(hash);
    if (it != cache_map_.end() && !key.empty() &&
        it->second->identifier_ != key)
      return cache_map_.end();
    return it;
  }

  bool IsImageCacheEnabled() const {
#if defined(OS_ANDROID) || defined(OS_IOS)
    return !setting::CLAY_DISABLE_IMAGE_MEM_CACHE.value();
#else
    return true;
#endif
  }

  // Capacity and age share the same LRU order. Splice existing nodes so
  // eviction needs no temporary vector or extra image references.
  void CleanTo(size_t bytes, fml::TimePoint cutoff = fml::TimePoint::Max()) {
    decltype(cache_list_) removed;
    while (current_cache_bytes_ > bytes &&
           removed.size() < kMaxCleanItemsPerCell) {
      const auto& item = cache_list_.front();
      if (item.time_stamp_ >= cutoff) break;
      current_cache_bytes_ -= item.bytes_;
      cache_map_.erase(item.cache_key_hash_);
      removed.splice(removed.end(), cache_list_, cache_list_.begin());
    }
    if (!removed.empty()) {
      PostCleanupTask(
          [items = std::move(removed)]() mutable { items.clear(); });
    }
  }

  void ClearCacheInternal() {
    if (current_cache_bytes_ > 0) {
      current_cache_bytes_ = 0;
      PostCleanupTask([cache_list = std::move(cache_list_),
                       cache_map = std::move(cache_map_)]() mutable {
        cache_map.clear();
        cache_list.clear();
      });
    }
  }
  void PruneOldImages() {
    if (!IsImageCacheEnabled()) {
      ClearCacheInternal();
      return;
    }

    const auto now = fml::TimePoint::Now();
    const auto ttl = fml::TimeDelta::FromSeconds(kMaxTimeToLive);
    CleanTo(0, now - ttl);
    if (cache_list_.empty()) return;

    const auto expiry = cache_list_.front().time_stamp_ + ttl;
    has_flying_prune_task_ = true;
    ui_task_runner_->PostDelayedTask(
        [weak = this->weak_from_this()] {
          if (auto self = weak.lock()) {
            self->has_flying_prune_task_ = false;
            self->PruneOldImages();
          }
        },
        now > expiry ? fml::TimeDelta::FromSeconds(kPruneInterval)
                     : expiry - now);
  }

  void PostCleanupTask(lynx::base::closure task) {
    if (cleanup_task_runner_) {
      cleanup_task_runner_->PostTask(std::move(task));
      return;
    }
    // Preserve the existing worker-pool behavior when no platform-specific
    // cleanup runner is provided.
    GraphicsIsolate::Instance().GetConcurrentWorkerTaskRunner()->PostTask(
        std::move(task));
  }

  struct ImageItem {
    ImageItem(size_t cache_key_hash, const std::string& identifier,
              const fml::TimePoint& time_stamp, size_t bytes,
              std::shared_ptr<T> image)
        : cache_key_hash_(cache_key_hash),
          identifier_(identifier),
          time_stamp_(time_stamp),
          bytes_(bytes),
          image_(std::move(image)) {}
    size_t cache_key_hash_;
    // Verify the full URL or inline content digest on a hash hit.
    std::string identifier_;
    fml::TimePoint time_stamp_;
    size_t bytes_;
    std::shared_ptr<T> image_;
  };

#ifdef ENABLE_SKITY
  std::unordered_multimap<std::string, std::weak_ptr<T>> active_;
  size_t next_prune_size_ = 64;
#else
  std::multimap<std::string, std::shared_ptr<T>> active_;
#endif
  std::list<ImageItem> cache_list_;
  std::unordered_map<size_t, decltype(cache_list_.begin())> cache_map_;

  fml::RefPtr<fml::TaskRunner> ui_task_runner_;
  fml::RefPtr<fml::TaskRunner> cleanup_task_runner_;

  size_t current_cache_bytes_;
  size_t max_cached_bytes_;
  size_t desired_cache_bytes_;
  bool has_flying_prune_task_ = false;
};

}  // namespace clay

#endif  // CLAY_UI_RESOURCE_IMAGE_CACHE_H_

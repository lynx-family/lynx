// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/resource/image_manager.h"

#include <string>
#include <unordered_map>
#include <utility>

#include "base/include/no_destructor.h"
#include "clay/gfx/graphics_isolate.h"
#include "clay/gfx/image/image_data_cache.h"
#include "clay/gfx/image/image_producer.h"
#include "clay/ui/resource/image_fetcher.h"

namespace clay {

namespace {
using ImageManagerMap =
    std::unordered_map<size_t, std::shared_ptr<ImageManager>>;

// [key]: raster task queue id, [value]: ImageManager. This is mutable runtime
// state, so keep its construction out of the file-level initializer list.
ImageManagerMap& GetImageManagerMap() {
  static lynx::base::NoDestructor<ImageManagerMap> image_manager_map;
  return *image_manager_map;
}

static uint64_t clean_up_data_task_id = 0;
constexpr int64_t kDeferredCleanupImageDataInterval = 30;  // 30 seconds

uint64_t GenerateTaskID() {
  static uint64_t task_id = 0;
  ++task_id;
  if (task_id == 0) {
    ++task_id;
  }
  return task_id;
}

}  // namespace

ImageManager::ImageManager(clay::TaskRunners task_runners,
                           fml::RefPtr<GPUUnrefQueue> unref_queue)
    : ImageCache<Image>(task_runners.GetUITaskRunner()),
      task_runners_(task_runners),
      unref_queue_(std::move(unref_queue)) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
}

ImageManager::~ImageManager() {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
}

void ImageManager::ReleaseFetcher() {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  FML_DCHECK(fetchers_ > 0);
  if (--fetchers_) return;

  size_t id = task_runners_.GetRasterTaskRunner()->GetTaskQueueId();
  GetImageManagerMap().erase(id);

  // Perform the deferred cleanup of ImageDataCache when the last ImageManager
  // is destructed. This is to ensure that the resources managed by DataCache
  // are not prematurely cleaned up if there is a possibility of creating new
  // ImageManager instances shortly after.
  if (GetImageManagerMap().empty()) {
    clean_up_data_task_id = GenerateTaskID();
    task_runners_.GetUITaskRunner()->PostDelayedTask(
        [id = clean_up_data_task_id]() {
          if (id == clean_up_data_task_id && GetImageManagerMap().empty()) {
            ImageDataCache::GetInstance().ClearCache();
          }
        },
        fml::TimeDelta::FromSeconds(kDeferredCleanupImageDataInterval));
  }
}

std::shared_ptr<Image> ImageManager::CreateAndCacheImage(
    const std::string& url, const std::string& cache_identifier, GrDataPtr data,
    const ImageFetchOptions& options) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());

  std::shared_ptr<Image> image = Image::CreateImage(
      url, data, nullptr,
      std::static_pointer_cast<ImageManager>(shared_from_this()),
      task_runners_.GetUITaskRunner(), task_runners_.GetRasterTaskRunner(),
      options.is_svg, options.use_texture_backend, options.is_promise,
      options.enable_low_quality_image, options.is_deferred,
      options.decode_with_priority,
      options.need_redirect ? std::string{}
                            : ImageDataCache::NoRedirectKey(url));
  Track(image, cache_identifier);
  return image;
}

ImageHandle ImageManager::FindCachedResource(
    const std::string& url, const std::string& cache_identifier,
    const ImageFetchOptions& options) {
  // A promise placeholder is visible to its owner before the download ends.
  // Later callers still need a subscription to the pending result.
  if (auto resource = Acquire(cache_identifier);
      resource && resource->GetImage()->HasRawData()) {
    return resource;
  }
  auto& cache = ImageDataCache::GetInstance();
  auto data = options.need_redirect
                  ? cache.GetImageData(url)
                  : cache.GetImageData(ImageDataCache::NoRedirectKey(url));
  if (!data) return nullptr;
  return CreateAndCacheImage(url, cache_identifier, std::move(data), options)
      ->NewInstance();
}

std::shared_ptr<ImageManager> ImageManager::AcquireForFetcher(
    clay::TaskRunners task_runners, fml::RefPtr<GPUUnrefQueue> unref_queue) {
  FML_DCHECK(task_runners.GetUITaskRunner()->RunsTasksOnCurrentThread());

  const auto queue_id = task_runners.GetRasterTaskRunner()->GetTaskQueueId();
  auto& manager = GetImageManagerMap()[queue_id];
  if (!manager) {
    manager = std::make_shared<ImageManager>(task_runners, unref_queue);
  }
  ++manager->fetchers_;
  return manager;
}

}  // namespace clay

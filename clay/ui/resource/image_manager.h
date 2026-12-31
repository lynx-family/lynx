// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_RESOURCE_IMAGE_MANAGER_H_
#define CLAY_UI_RESOURCE_IMAGE_MANAGER_H_

#include <memory>
#include <string>

#include "base/include/fml/memory/ref_ptr.h"
#include "clay/common/task_runners.h"
#include "clay/gfx/gpu_object.h"
#include "clay/gfx/image/image.h"
#include "clay/ui/resource/image_cache.h"

namespace clay {

struct ImageFetchOptions;

// One Skia resource factory per raster queue. The cache owns the active
// index and retention budget. Images refer back to this notifier weakly.
class ImageManager final : public ImageCache<Image>, public Image::Notifier {
 public:
  ImageManager(clay::TaskRunners task_runners,
               fml::RefPtr<GPUUnrefQueue> unref_queue);
  ~ImageManager() override;

  void ReleaseFetcher();

  std::shared_ptr<Image> CreateAndCacheImage(
      const std::string& url, const std::string& cache_identifier,
      GrDataPtr data, const ImageFetchOptions& options);
  ImageHandle FindCachedResource(const std::string& url,
                                 const std::string& cache_identifier,
                                 const ImageFetchOptions& options);

  // Image::Notifier
  void ImageHasNoAccessor(const Image* image) override { Release(image); }
  fml::RefPtr<GPUUnrefQueue> GetUnrefQueue() override { return unref_queue_; }

  static std::shared_ptr<ImageManager> AcquireForFetcher(
      clay::TaskRunners task_runners, fml::RefPtr<GPUUnrefQueue> unref_queue);

 private:
  clay::TaskRunners task_runners_;
  fml::RefPtr<GPUUnrefQueue> unref_queue_;

  // Only fetchers keep the raster queue registered. Images may outlive them.
  size_t fetchers_ = 0;
};

}  // namespace clay

#endif  // CLAY_UI_RESOURCE_IMAGE_MANAGER_H_

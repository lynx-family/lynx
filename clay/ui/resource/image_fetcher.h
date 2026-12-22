// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CLAY_UI_RESOURCE_IMAGE_FETCHER_H_
#define CLAY_UI_RESOURCE_IMAGE_FETCHER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "clay/common/task_runners.h"
#include "clay/gfx/geometry/size.h"
#include "clay/gfx/gpu_object.h"
#include "clay/net/loader/resource_loader.h"
#ifdef ENABLE_SKITY
#include "clay/gfx/image/base_image.h"
#include "clay/ui/resource/image_cache.h"
#else
#include "clay/gfx/image/image_resource.h"
#include "clay/ui/resource/image_manager.h"
#endif

namespace clay {

class ResourceLoaderIntercept;
class ServiceManager;
class AnimationHandler;

#ifndef ENABLE_SKITY
using ImageFetchID = uint64_t;
inline constexpr ImageFetchID kDefaultImageFetchID = 0;

struct ImageFetchOptions {
  bool is_svg = false;
  bool need_redirect = true;
  bool use_texture_backend = false;
  bool is_deferred = false;
  bool decode_with_priority = false;
  bool enable_low_quality_image = false;
  bool is_promise = false;
};
#endif

class ImageFetcher : public fml::RefCountedThreadSafe<ImageFetcher> {
 public:
  static fml::RefPtr<ImageFetcher> Create(
      std::shared_ptr<ResourceLoaderIntercept> intercept,
      clay::TaskRunners task_runners, fml::RefPtr<GPUUnrefQueue> unref_queue,
      std::shared_ptr<ServiceManager> service_manager);
  ImageFetcher(std::shared_ptr<ResourceLoaderIntercept> intercept,
               clay::TaskRunners task_runners,
               fml::RefPtr<GPUUnrefQueue> unref_queue,
               std::shared_ptr<ServiceManager> service_manager);
  void ClearCache();

#ifdef ENABLE_SKITY
  using ImageCallback =
      std::function<void(std::unique_ptr<BaseImageInstance>, bool)>;

  virtual ~ImageFetcher();
  // nullopt defers decoding; zero, SVG and animations use intrinsic size.
  // Returns zero if the request completes synchronously.
  uint64_t FetchImage(const std::string& original_url, bool is_svg,
                      const ImageCallback& callback, bool need_redirect = true,
                      std::optional<Size> decode_size = Size{});
  uint64_t FetchSVGImageWithContent(const std::string& content,
                                    const ImageCallback& callback);

  // Resumes only requests whose decode size has not been resolved.
  void ResumeDeferredDecode(uint64_t fetch_id, Size decode_size);

  std::shared_ptr<skity::Image> LoadImage(const std::string& url);
  fml::RefPtr<fml::TaskRunner> GetUITaskRunner() const {
    return task_runners_.GetUITaskRunner();
  }

  void TryCancelAsyncFetch(const std::string& original_url, uint64_t fetch_id);

  void OnImageHasNoAccessor(BaseImage* image);

  void SetAnimationHandler(fml::WeakPtr<AnimationHandler> handler) {
    animation_handler_ = std::move(handler);
  }

  void SetUseSoftwareRendering(bool use_software_rendering) {
    use_software_rendering_ = use_software_rendering;
  }

 protected:
  fml::WeakPtr<ImageFetcher> GetWeakPtr() const {
    return weak_factory_.GetWeakPtr();
  }
  using ImageSourceCallback =
      std::function<void(std::shared_ptr<PlatformImage>, Size)>;
  virtual void FetchSource(const std::string& trimmed_url,
                           const std::string& request_key,
                           const ImageSourceCallback& callback,
                           bool need_redirect) = 0;
  void DecodeWhenReady(const std::string& request_key,
                       std::function<void(Size)> decode);

  void OnFetchFinish(const std::string& request_key,
                     std::shared_ptr<BaseImage> image, bool hit_cache = false);

  // nullopt accepts any cached size until layout determines the bounds.
  std::shared_ptr<BaseImage> FindImageFromCache(
      size_t cache_key_hash, const std::string& identifier,
      std::optional<Size> decode_size = Size{});
  void CancelRequestLoad(const std::string& request_key);
  void MoveToInactiveCacheIfNeeded(size_t cache_key_hash,
                                   const std::string& identifier,
                                   const BaseImage* image);

  fml::WeakPtrFactory<ImageFetcher> weak_factory_;
  std::shared_ptr<ResourceLoaderIntercept> resource_loader_intercept_;
  std::shared_ptr<ServiceManager> service_manager_;
  clay::TaskRunners task_runners_;
  fml::RefPtr<GPUUnrefQueue> unref_queue_;
  fml::WeakPtr<AnimationHandler> animation_handler_;
  std::unordered_map<std::string, std::shared_ptr<BaseImage>> active_image_map_;
  std::shared_ptr<ImageCache<BaseImage>> inactive_image_cache_;
  std::unordered_map<std::string, std::shared_ptr<ResourceLoader>>
      url_loader_map_;
  std::unordered_map<uint64_t, std::string> fetch_request_map_;
  struct ImageRequest {
    ImageRequest(const std::string& identifier, std::optional<Size> size)
        : base_identifier(identifier), decode_size(size) {}
    void ResolveDecodeSize(Size decode_size);
    std::string base_identifier;
    std::optional<Size> decode_size;
    std::function<void(Size)> decode;
    // Expiring this token invalidates queued callbacks, including reused keys.
    std::shared_ptr<bool> lifetime = std::make_shared<bool>();
    std::function<void()> cancel = {};
    std::vector<std::pair<uint64_t, ImageCallback>> callbacks;
  };
  std::unordered_map<std::string, ImageRequest> image_request_map_;
  bool use_software_rendering_ = false;
#else
  ~ImageFetcher();
  fml::WeakPtr<ImageFetcher> GetWeakPtr() const {
    return weak_factory_.GetWeakPtr();
  }
  void TryCancelAsyncFetch(const std::string& original_url,
                           ImageFetchID fetch_id);

  using ImageCallback = std::function<void(ImageHandle, bool hit_cache)>;
  // A synchronous result has no outstanding subscription to cancel.
  ImageFetchID FetchImage(const std::string& url, ImageCallback callback,
                          const ImageFetchOptions& options = {});
#ifdef ENABLE_SVG
  // Inline SVG content is available synchronously on both backends.
  ImageHandle FetchSVG(const std::string& content,
                       ImageFetchOptions options = {});
#endif

  // Return a cached resource immediately or fill a placeholder after download.
  ImageHandle FetchPromiseImage(const std::string& url, ImageCallback callback,
                                bool use_texture_backend,
                                bool need_redirect = false);
  ImageHandle FetchBytes(const std::string& url, const uint8_t* source, int len,
                         const ImageFetchOptions& options);
  // Preserve existing callers while the views migrate to ImageFetchOptions.
  ImageFetchID FetchImageAsync(const std::string& url, ImageCallback callback,
                               bool texture, bool deferred = false,
                               bool priority = false, bool redirect = true,
                               bool low_quality = false, bool promise = false,
                               bool svg = false) {
    return FetchImage(
        url, std::move(callback),
        {svg, redirect, texture, deferred, priority, low_quality, promise});
  }
  void GetImageResource(const std::string& url, ImageCallback callback,
                        const uint8_t* data, int length, bool texture,
                        bool deferred, bool priority, bool low_quality) {
    callback(FetchBytes(url, data, length,
                        {false, true, texture, deferred, priority, low_quality,
                         false}),
             false);
  }
#ifdef ENABLE_SVG
  ImageHandle GetImageResourceFromSVGContent(const std::string& content,
                                             bool texture, bool deferred,
                                             bool priority) {
    return FetchSVG(content,
                    {true, true, texture, deferred, priority, false, false});
  }
#endif
  static bool SameImage(const std::string& lhs, const std::string& rhs);

 private:
  std::shared_ptr<ImageManager> image_cache_;

  std::shared_ptr<ResourceLoaderIntercept> resource_loader_intercept_;
  std::shared_ptr<ServiceManager> service_manager_;
  clay::TaskRunners task_runners_;
  struct Subscription {
    ImageFetchID id;
    ImageCallback callback;
    ImageFetchOptions options;
    std::string cache_key;
  };
  struct ImageRequest {
    // Stable even when the first consumer cancels and others keep loading.
    ImageFetchID generation = 0;
    std::shared_ptr<ResourceLoader> loader;
    std::vector<Subscription> callbacks;
  };
  using Requests = std::unordered_map<std::string, ImageRequest>;
  // Redirect policy belongs to the transport, independently of decoding.
  Requests requests_by_redirect_[2];
  // A callback can synchronously complete another request. Keep each batch
  // reachable for cancellation until its remaining subscribers are notified.
  struct DispatchingRequest {
    Requests::node_type completed;
    DispatchingRequest* previous;
  };
  DispatchingRequest* dispatching_ = nullptr;
  fml::WeakPtrFactory<ImageFetcher> weak_factory_{this};

  ImageFetchID StartRequest(const std::string& url, const std::string& key,
                            ImageCallback&& callback,
                            const ImageFetchOptions& options);
  void CancelRequestLoad(Requests& requests, Requests::iterator request);
#endif  // ENABLE_SKITY
};

}  // namespace clay

#endif  // CLAY_UI_RESOURCE_IMAGE_FETCHER_H_

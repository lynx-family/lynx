// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/resource/image_fetcher.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#ifndef ENABLE_SKITY
#include "base/include/closure.h"
#endif
#include "base/include/md5.h"
#include "clay/common/service/service_manager.h"
#include "clay/net/loader/resource_loader.h"
#include "clay/net/loader/resource_loader_factory.h"
#include "clay/net/loader/resource_loader_intercept.h"
#include "clay/net/url/url_helper.h"
#ifdef ENABLE_SKITY
#include "clay/gfx/image/animated_image.h"
#include "clay/gfx/image/base_image.h"
#include "clay/gfx/image/static_image.h"
#include "clay/gfx/image/svg_image.h"
#ifdef ENABLE_SKITY_CODEC
#include "skity/codec/codec.hpp"
#endif
#include "skity/graphic/image.hpp"
#endif

namespace clay {

namespace {

uint64_t NextUniqueID() {
  static std::atomic<uint64_t> next_id(1);
  uint64_t id;
  do {
    id = next_id.fetch_add(1, std::memory_order_relaxed);
  } while (id == 0);  // 0 is reserved for an invalid id.
  return id;
}

std::shared_ptr<ResourceLoader> GetOrCreateResourceLoader(
    std::shared_ptr<ResourceLoaderIntercept> intercept, const std::string& url,
    fml::RefPtr<fml::TaskRunner> task_runner,
    std::shared_ptr<ServiceManager> service_manager) {
#if OS_ANDROID && (defined(ENABLE_SKITY) || !ENABLE_HEADLESS)
  // Assuming that the `task_runner` will never be changed.
  if (url.compare(0, 5, "data:") == 0) {
    static auto data_loader =
        ResourceLoaderFactory::Create("data:", task_runner);
    return data_loader;
  }

  static auto url_loader =
      ResourceLoaderFactory::Create("https://", std::move(task_runner));
  return url_loader;
#else
  return ResourceLoaderFactory::Create(url, task_runner, intercept,
                                       service_manager);
#endif
}

std::string CacheIdentifier(const std::string& url) {
  return url.compare(0, 5, "data:") == 0 ? lynx::base::md5(url) : url;
}

#ifdef ENABLE_SKITY
fml::RefPtr<fml::TaskRunner> GetImageCacheCleanupTaskRunner(
    const TaskRunners& task_runners) {
#if defined(OS_IOS)
  // The iOS IO runner may be backed by LynxNormalTask. Keep the concurrent
  // worker fallback for embedders whose IO and UI work run on the same thread.
  auto io_task_runner = task_runners.GetIOTaskRunner();
  if (io_task_runner && !io_task_runner->RunsTasksOnCurrentThread()) {
    return io_task_runner;
  }
#endif
  return nullptr;
}
#endif

}  // namespace

#ifndef ENABLE_SKITY

namespace {
std::string ImageCacheKey(std::string key, const ImageFetchOptions& options) {
  // Separate image variants while keeping the URL itself for default requests.
  const char flags = options.is_svg | (options.use_texture_backend << 1) |
                     (options.is_deferred << 2) |
                     (options.decode_with_priority << 3) |
                     (options.enable_low_quality_image << 4) |
                     (options.is_promise << 5) | (!options.need_redirect << 6);
  if (flags || (!key.empty() && key.front() == '\0')) {
    key.insert(key.begin(), {'\0', flags});
  }
  return key;
}
}  // namespace

fml::RefPtr<ImageFetcher> ImageFetcher::Create(
    std::shared_ptr<ResourceLoaderIntercept> intercept, TaskRunners runners,
    fml::RefPtr<GPUUnrefQueue> queue,
    std::shared_ptr<ServiceManager> services) {
  return fml::MakeRefCounted<ImageFetcher>(std::move(intercept),
                                           std::move(runners), std::move(queue),
                                           std::move(services));
}

ImageFetcher::ImageFetcher(std::shared_ptr<ResourceLoaderIntercept> intercept,
                           clay::TaskRunners task_runners,
                           fml::RefPtr<GPUUnrefQueue> unref_queue,
                           std::shared_ptr<ServiceManager> service_manager)
    : resource_loader_intercept_(std::move(intercept)),
      service_manager_(std::move(service_manager)),
      task_runners_(std::move(task_runners)) {
  image_cache_ = ImageManager::AcquireForFetcher(task_runners_, unref_queue);
}

ImageFetcher::~ImageFetcher() { image_cache_->ReleaseFetcher(); }

void ImageFetcher::ClearCache() { image_cache_->ClearCache(); }

void ImageFetcher::TryCancelAsyncFetch(const std::string& original_url,
                                       ImageFetchID id) {
  if (!id) return;
  const auto trimmed_url = url::TrimUrl(original_url);
  for (auto* batch = dispatching_; batch; batch = batch->previous) {
    if (batch->completed.key() != trimmed_url) continue;
    for (auto& entry : batch->completed.mapped().callbacks) {
      if (entry.id == id) {
        entry.id = kDefaultImageFetchID;
        return;
      }
    }
  }
  for (auto& requests : requests_by_redirect_) {
    auto request = requests.find(trimmed_url);
    if (request == requests.end()) continue;
    auto& callbacks = request->second.callbacks;
    auto it = std::find_if(callbacks.begin(), callbacks.end(),
                           [id](const auto& entry) { return entry.id == id; });
    if (it == callbacks.end()) continue;
    callbacks.erase(it);
    if (callbacks.empty()) CancelRequestLoad(requests, request);
    return;
  }
}

void ImageFetcher::CancelRequestLoad(Requests& requests,
                                     Requests::iterator request) {
  auto loader = std::move(request->second.loader);
  // A loader can complete synchronously during cancellation.
  requests.erase(request);
  if (loader) loader->CancelAll();
}

#ifdef ENABLE_SVG
ImageHandle ImageFetcher::FetchSVG(const std::string& content,
                                   ImageFetchOptions options) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  if (content.empty()) return nullptr;
  options.is_svg = true;
  const auto key = ImageCacheKey(lynx::base::md5(content), options);
  if (auto cached = image_cache_->Acquire(key)) return cached;
  auto image = image_cache_->CreateAndCacheImage(
      "", key, GrData::MakeWithCopy(content.data(), content.size()), options);
  return image->NewInstance();
}
#endif

ImageFetchID ImageFetcher::FetchImage(const std::string& original_url,
                                      ImageCallback callback,
                                      const ImageFetchOptions& options) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  auto trimmed_url = url::TrimUrl(original_url);
  if (trimmed_url.empty()) {
    callback(nullptr, false);
    return kDefaultImageFetchID;
  }
  const auto base_identifier =
      ImageCacheKey(CacheIdentifier(trimmed_url), options);
  auto cached =
      image_cache_->FindCachedResource(trimmed_url, base_identifier, options);
  if (cached) {
    callback(std::move(cached), true);
    return kDefaultImageFetchID;
  }
  return StartRequest(trimmed_url, base_identifier, std::move(callback),
                      options);
}

ImageFetchID ImageFetcher::StartRequest(const std::string& trimmed_url,
                                        const std::string& cache_identifier,
                                        ImageCallback&& callback,
                                        const ImageFetchOptions& options) {
  const auto id = NextUniqueID();
  auto& requests = requests_by_redirect_[options.need_redirect];
  auto [it, inserted] = requests.try_emplace(trimmed_url);
  auto& request = it->second;
  request.callbacks.push_back(
      {id, std::move(callback), options, cache_identifier});
  if (!inserted) return id;

  request.generation = id;

  auto loader = GetOrCreateResourceLoader(
      resource_loader_intercept_, trimmed_url, task_runners_.GetUITaskRunner(),
      service_manager_);
  if (!loader) {
    auto failed = std::move(request.callbacks.front().callback);
    requests.erase(it);
    failed(nullptr, false);
    return 0;
  }
  request.loader = loader;
  auto self = GetWeakPtr();
  auto loaded = [self, trimmed_url, id, redirect = options.need_redirect](
                    const uint8_t* bytes, size_t size) {
    if (!self) return;
    auto& requests = self->requests_by_redirect_[redirect];
    auto found = requests.find(trimmed_url);
    if (found == requests.end() || found->second.generation != id) return;
    // Detach before notifying clients. A callback may retry the same URL
    // or release the last reference to this fetcher.
    auto manager = self->image_cache_;
    DispatchingRequest batch{requests.extract(found), self->dispatching_};
    fml::ScopedCleanupClosure restore_dispatch([&] {
      if (self) self->dispatching_ = batch.previous;
    });
    self->dispatching_ = &batch;
    auto data = bytes && size ? GrData::MakeWithCopy(bytes, size) : nullptr;
    for (auto& entry : batch.completed.mapped().callbacks) {
      if (!entry.id) continue;
      ImageHandle image;
      if (data) {
        if (!manager->UpdateCachedImageData(entry.cache_key, data)) {
          manager->CreateAndCacheImage(trimmed_url, entry.cache_key, data,
                                       entry.options);
        }
        image = manager->Acquire(entry.cache_key);
      }
      if (entry.id) entry.callback(std::move(image), false);
    }
  };
  loader->Load(trimmed_url, std::move(loaded), ResourceType::kImage,
               options.need_redirect);
  // Inline completion can release this fetcher or start another load for the
  // same URL.
  if (!self) return 0;
  auto pending = requests.find(trimmed_url);
  return pending != requests.end() && pending->second.generation == id ? id : 0;
}

ImageHandle ImageFetcher::FetchPromiseImage(const std::string& original_url,
                                            ImageCallback callback,
                                            bool use_texture_backend,
                                            bool need_redirect) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());

  std::string trimmed_url = url::TrimUrl(original_url);
  if (trimmed_url.empty()) {
    callback(nullptr, false);
    return nullptr;
  }

  ImageFetchOptions options;
  options.use_texture_backend = use_texture_backend;
  options.is_promise = use_texture_backend;
  options.need_redirect = need_redirect;
  const auto cache_identifier =
      ImageCacheKey(CacheIdentifier(trimmed_url), options);
  if (auto cached = image_cache_->FindCachedResource(trimmed_url,
                                                     cache_identifier, options))
    return cached;

  // Load may complete inline and release this fetcher. Reuse the completed
  // image, and keep synchronous failures observable as a null callback result.
  auto manager = image_cache_;
  StartRequest(trimmed_url, cache_identifier, std::move(callback), options);
  if (auto ready = manager->Acquire(cache_identifier)) return ready;
  return manager
      ->CreateAndCacheImage(trimmed_url, cache_identifier, nullptr, options)
      ->NewInstance();
}

ImageHandle ImageFetcher::FetchBytes(const std::string& original_url,
                                     const uint8_t* source, int len,
                                     const ImageFetchOptions& options) {
  FML_DCHECK(task_runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  auto trimmed_url = url::TrimUrl(original_url);
  const auto key = ImageCacheKey(CacheIdentifier(trimmed_url), options);
  if (auto cached = image_cache_->Acquire(key)) return cached;
  if (!source || len <= 0) return nullptr;
  return image_cache_
      ->CreateAndCacheImage(trimmed_url, key, GrData::MakeWithCopy(source, len),
                            options)
      ->NewInstance();
}

bool ImageFetcher::SameImage(const std::string& lhs, const std::string& rhs) {
  return url::TrimUrl(lhs) == url::TrimUrl(rhs);
}

#else  // ENABLE_SKITY

ImageFetcher::ImageFetcher(std::shared_ptr<ResourceLoaderIntercept> intercept,
                           clay::TaskRunners task_runners,
                           fml::RefPtr<GPUUnrefQueue> unref_queue,
                           std::shared_ptr<ServiceManager> service_manager)
    : weak_factory_(this),
      resource_loader_intercept_(std::move(intercept)),
      service_manager_(std::move(service_manager)),
      task_runners_(std::move(task_runners)),
      unref_queue_(unref_queue),
      inactive_image_cache_(std::make_shared<ImageCache<BaseImage> >(
          task_runners_.GetUITaskRunner(),
          GetImageCacheCleanupTaskRunner(task_runners_))) {}

ImageFetcher::~ImageFetcher() = default;

uint64_t ImageFetcher::FetchImage(const std::string& original_url, bool is_svg,
                                  const ImageCallback& callback,
                                  bool need_redirect,
                                  std::optional<Size> decode_size) {
  auto fetch_id = NextUniqueID();

  std::string trimmed_url = url::TrimUrl(original_url);
  if (trimmed_url.empty()) {
    callback(nullptr, false);
    return 0;
  }

  const auto base_identifier = CacheIdentifier(trimmed_url);
  auto image = FindImageFromCache(std::hash<std::string>{}(base_identifier),
                                  base_identifier, decode_size);
  if (image) {
    callback(image->NewInstance(), true);
    return 0;
  }
  // Mobile image loaders need the target size when starting a decode. Pending
  // requests for the same URL but different explicit decode sizes must not
  // share one ImageRequest: a URL-only key would merge them and use the first
  // request's size for all callbacks, potentially returning an undersized image
  // or decoding an unnecessarily large one. Include nonzero decode dimensions
  // in the key to keep these decode operations and their callbacks independent.
  // The cache identifier remains URL-based; FindImageFromCache separately
  // checks whether a cached image can satisfy the requested size.
  std::string request_key = trimmed_url;
  if (decode_size && !decode_size->IsZero()) {
    request_key.push_back('\x1f');
    request_key += std::to_string(decode_size->width());
    request_key.push_back('x');
    request_key += std::to_string(decode_size->height());
  }
  fetch_request_map_.emplace(fetch_id, request_key);
  auto [it, inserted] =
      image_request_map_.try_emplace(request_key, base_identifier, decode_size);
  it->second.callbacks.emplace_back(fetch_id, callback);
  if (inserted) {
    std::weak_ptr<bool> lifetime = it->second.lifetime;
    if (is_svg) {
      auto loader = GetOrCreateResourceLoader(
          resource_loader_intercept_, trimmed_url,
          task_runners_.GetUITaskRunner(), service_manager_);
      if (!loader) {
        OnFetchFinish(request_key, nullptr);
        return 0;
      }
      url_loader_map_.insert({request_key, loader});
      loader->Load(
          trimmed_url,
          [self = GetWeakPtr(), trimmed_url, request_key, base_identifier,
           lifetime](const uint8_t* data, size_t size) {
            if (!self || lifetime.expired()) {
              return;
            }
            if (data == nullptr || size == 0) {
              self->OnFetchFinish(request_key, nullptr);
              return;
            }

            auto image = SVGImage::Make(
                self->weak_factory_.GetWeakPtr(), trimmed_url,
                std::string(reinterpret_cast<const char*>(data), size));
            image->SetCacheIdentifier(base_identifier);
            self->active_image_map_.insert({base_identifier, image});
            self->OnFetchFinish(request_key, image);
          },
          ResourceType::kImage, need_redirect);
    } else {
      FetchSource(
          trimmed_url, request_key,
          [self = GetWeakPtr(), trimmed_url, request_key, base_identifier,
           lifetime](std::shared_ptr<PlatformImage> platform_image,
                     Size applied_decode_size) {
            if (!self || lifetime.expired()) {
              return;
            }
            if (!platform_image) {
              self->OnFetchFinish(request_key, nullptr);
              return;
            }

            std::shared_ptr<BaseImage> image;
            if (platform_image->IsAnimated()) {
              applied_decode_size = {};
              image = AnimatedImage::Make(self->weak_factory_.GetWeakPtr(),
                                          trimmed_url, platform_image,
                                          self->animation_handler_);
            } else {
              image = StaticImage::Make(self->weak_factory_.GetWeakPtr(),
                                        trimmed_url, platform_image);
            }
            image->SetCacheIdentifier(base_identifier);
            image->SetDecodeSize(applied_decode_size);
            self->active_image_map_.insert_or_assign(base_identifier, image);
            self->OnFetchFinish(request_key, image);
          },
          need_redirect);
    }
  }
  return fetch_request_map_.count(fetch_id) ? fetch_id : 0;
}

void ImageFetcher::ResumeDeferredDecode(uint64_t fetch_id, Size decode_size) {
  auto it = fetch_request_map_.find(fetch_id);
  if (it == fetch_request_map_.end()) {
    return;
  }
  const std::string request_key = it->second;
  auto request_it = image_request_map_.find(request_key);
  if (request_it == image_request_map_.end() ||
      request_it->second.decode_size) {
    return;
  }
  const auto& base_identifier = request_it->second.base_identifier;
  auto image = FindImageFromCache(std::hash<std::string>{}(base_identifier),
                                  base_identifier, decode_size);
  if (image) {
    OnFetchFinish(request_key, image, true);
    return;
  }
  request_it->second.ResolveDecodeSize(decode_size);
}

void ImageFetcher::DecodeWhenReady(const std::string& request_key,
                                   std::function<void(Size)> decode) {
  auto it = image_request_map_.find(request_key);
  if (it == image_request_map_.end()) {
    return;
  }
  it->second.decode = std::move(decode);
  if (it->second.decode_size) {
    it->second.ResolveDecodeSize(*it->second.decode_size);
  }
}

void ImageFetcher::ImageRequest::ResolveDecodeSize(Size decode_size) {
  this->decode_size = decode_size;
  // A synchronous completion can erase this request during the call.
  if (auto pending = std::move(decode)) {
    pending(decode_size);
  }
}

uint64_t ImageFetcher::FetchSVGImageWithContent(const std::string& content,
                                                const ImageCallback& callback) {
  auto fetch_id = NextUniqueID();

  auto content_md5 = lynx::base::md5(content);
  size_t cache_key_hash = std::hash<std::string>{}(content_md5);
  auto image = FindImageFromCache(cache_key_hash, content_md5);
  if (image) {
    callback(image->NewInstance(), true);
    return fetch_id;
  }
  auto svg_image = SVGImage::Make(weak_factory_.GetWeakPtr(), "", content);
  svg_image->SetUseSoftwareRendering(use_software_rendering_);
  svg_image->SetCacheKeyHash(cache_key_hash);
  svg_image->SetContentMD5(content_md5);
  active_image_map_.insert({content_md5, svg_image});
  callback(svg_image->NewInstance(), false);
  return fetch_id;
}

std::shared_ptr<skity::Image> ImageFetcher::LoadImage(const std::string& url) {
#ifndef ENABLE_SKITY_CODEC
  return nullptr;
#else
  std::string trimmed_url = url::TrimUrl(url);
  auto loader = GetOrCreateResourceLoader(
      resource_loader_intercept_, trimmed_url, task_runners_.GetUITaskRunner(),
      service_manager_);
  if (!loader) {
    return nullptr;
  }
  auto raw_resource = loader->LoadSync(trimmed_url, ResourceType::kImage, true);
  if (!raw_resource.data) {
    return nullptr;
  }
  auto data = skity::Data::MakeWithProc(raw_resource.data.get(),
                                        raw_resource.length, nullptr, nullptr);
  auto codec = skity::Codec::MakeFromData(data);
  if (!codec) {
    return nullptr;
  }
  codec->SetData(data);
  auto pixel = codec->Decode();
  if (!pixel) {
    return nullptr;
  }

  return skity::Image::MakeImage(pixel);
#endif  // ENABLE_SKITY_CODEC
}

void ImageFetcher::OnFetchFinish(const std::string& request_key,
                                 std::shared_ptr<BaseImage> image,
                                 bool hit_cache) {
  auto request = image_request_map_.find(request_key);
  if (request == image_request_map_.end()) {
    return;
  }
  auto callbacks = std::move(request->second.callbacks);
  if (hit_cache) {
    CancelRequestLoad(request_key);
  } else {
    url_loader_map_.erase(request_key);
    image_request_map_.erase(request);
  }

  if (image && !hit_cache) {
    image->SetUseSoftwareRendering(use_software_rendering_);
  }

  for (const auto& entry : callbacks) {
    fetch_request_map_.erase(entry.first);
  }
  for (const auto& entry : callbacks) {
    entry.second(image ? image->NewInstance() : nullptr, hit_cache);
  }
}

void ImageFetcher::TryCancelAsyncFetch(const std::string& /*original_url*/,
                                       uint64_t fetch_id) {
  if (fetch_id == 0) {
    return;
  }

  auto request_it = fetch_request_map_.find(fetch_id);
  if (request_it == fetch_request_map_.end()) {
    return;
  }
  const std::string request_key = std::move(request_it->second);
  fetch_request_map_.erase(request_it);
  auto request = image_request_map_.find(request_key);
  if (request == image_request_map_.end()) {
    return;
  }
  auto& callbacks = request->second.callbacks;
  auto it =
      std::find_if(callbacks.begin(), callbacks.end(),
                   [fetch_id](const auto& e) { return e.first == fetch_id; });
  if (it != callbacks.end()) {
    callbacks.erase(it);
  }

  // Cancel the loading only when the number of ImageCallbacks reaches
  // zero, because multiple ImageCallbacks may exist for the same request.
  if (callbacks.empty()) {
    CancelRequestLoad(request_key);
  }
}

void ImageFetcher::CancelRequestLoad(const std::string& request_key) {
  auto request = image_request_map_.find(request_key);
  if (request != image_request_map_.end()) {
    auto cancel = std::move(request->second.cancel);
    image_request_map_.erase(request);
    if (cancel) {
      cancel();
    }
  }
  auto loader_it = url_loader_map_.find(request_key);
  if (loader_it != url_loader_map_.end()) {
    if (loader_it->second) {
      loader_it->second->CancelAll();
    }
    url_loader_map_.erase(loader_it);
  }
}

std::shared_ptr<BaseImage> ImageFetcher::FindImageFromCache(
    size_t cache_key_hash, const std::string& identifier,
    std::optional<Size> decode_size) {
  auto matches_decode_size = [&decode_size](const BaseImage& image) {
    const Size cached_size = image.GetDecodeSize();
    return !decode_size || cached_size.IsZero() ||
           (!decode_size->IsZero() &&
            cached_size.width() >= decode_size->width() &&
            cached_size.height() >= decode_size->height());
  };
  auto it = active_image_map_.find(identifier);
  if (it != active_image_map_.end()) {
    std::shared_ptr<BaseImage> image = it->second;
    if (!matches_decode_size(*image)) {
      active_image_map_.erase(it);
      return nullptr;
    }
    return image;
  }

  auto image = inactive_image_cache_->TakeImage(cache_key_hash, identifier);
  if (image && matches_decode_size(*image)) {
    active_image_map_.insert({identifier, image});
    return image;
  }
  return nullptr;
}

void ImageFetcher::OnImageHasNoAccessor(BaseImage* image) {
  if (!image->GetCacheIdentifier().empty()) {
    size_t cache_key_hash =
        std::hash<std::string>{}(image->GetCacheIdentifier());
    MoveToInactiveCacheIfNeeded(cache_key_hash, image->GetCacheIdentifier(),
                                image);
    return;
  }

  if (image->IsSVG()) {
    SVGImage* svg_image = static_cast<SVGImage*>(image);
    if (svg_image->GetContentMD5().empty()) {
      return;
    }
    MoveToInactiveCacheIfNeeded(svg_image->GetCacheKeyHash(),
                                svg_image->GetContentMD5(), svg_image);
  }
}

void ImageFetcher::MoveToInactiveCacheIfNeeded(size_t cache_key_hash,
                                               const std::string& identifier,
                                               const BaseImage* image) {
  // Remove the image from the active_image_map_.
  auto range = active_image_map_.equal_range(identifier);
  size_t count = std::distance(range.first, range.second);
  if (count == 1 && range.first->second.get() == image) {
    // If there is only one image, then move it to inactive image cache.
    inactive_image_cache_->StoreImage(cache_key_hash, identifier,
                                      range.first->second);
    active_image_map_.erase(range.first);
  } else {
    for (auto image_iter = range.first; image_iter != range.second;
         ++image_iter) {
      if (image_iter->second.get() == image) {
        active_image_map_.erase(image_iter);
        break;
      }
    }
  }
}

void ImageFetcher::ClearCache() { inactive_image_cache_->ClearCache(); }

#endif  // ENABLE_SKITY

}  // namespace clay

// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_H_
#define PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_H_

#include <memory>
#include <string>
#include <utility>

#include "core/public/lynx_resource_loader.h"
#include "platform/embedder/fetcher/lynx_resource_fetcher_holder.h"
#include "platform/embedder/resource/js_source_loader_desktop.h"

namespace lynx {
namespace embedder {

class LynxResourceLoaderEmbedder : public pub::LynxResourceLoader {
 public:
  LynxResourceLoaderEmbedder() = default;
  ~LynxResourceLoaderEmbedder() = default;

  void SetResourceFetcherHolder(
      std::shared_ptr<LynxResourceFetcherHolder> resource_fetcher_holder);

  std::string ShouldRedirectUrl(
      const pub::LynxResourceRequest& request) override;
  void ShouldRedirectUrlAsync(
      const pub::LynxResourceRequest& request,
      base::MoveOnlyClosure<void, pub::LynxPathResponse&> path_callback)
      override;

 protected:
  void LoadResourceInternal(
      const pub::LynxResourceRequest& request,
      base::MoveOnlyClosure<void, pub::LynxResourceResponse&> callback)
      override;
  void LoadResourcePathInternal(
      const pub::LynxResourceRequest& request,
      base::MoveOnlyClosure<void, pub::LynxPathResponse&> callback) override;

 private:
  runtime::js::JSSourceLoaderDesktop js_source_loader_;
  std::shared_ptr<LynxResourceFetcherHolder> resource_fetcher_holder_;
};

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_H_

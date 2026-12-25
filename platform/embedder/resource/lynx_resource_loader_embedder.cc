// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/resource/lynx_resource_loader_embedder.h"

#include <vector>

#include "base/include/byte_utils.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "platform/embedder/public/capi/lynx_memory_capi.h"

namespace {
static lynx_resource_type_e ConvertResourceType(
    lynx::pub::LynxResourceType resource_type) {
  switch (resource_type) {
    case lynx::pub::LynxResourceType::kImage:
      return kLynxResourceTypeImage;
    case lynx::pub::LynxResourceType::kFont:
      return kLynxResourceTypeFont;
    case lynx::pub::LynxResourceType::kLottie:
      return kLynxResourceTypeLottie;
    case lynx::pub::LynxResourceType::kVideo:
      return kLynxResourceTypeVideo;
    case lynx::pub::LynxResourceType::kSvg:
      return kLynxResourceTypeSVG;
    case lynx::pub::LynxResourceType::kTemplate:
    case lynx::pub::LynxResourceType::kFrame:
      return kLynxResourceTypeTemplate;
    case lynx::pub::LynxResourceType::kLynxCoreJs:
      return kLynxResourceTypeLynxCoreJS;
    case lynx::pub::LynxResourceType::kLazyBundle:
      return kLynxResourceTypeLazyBundle;
    case lynx::pub::LynxResourceType::kI18nText:
      return kLynxResourceTypeI18NText;
    case lynx::pub::LynxResourceType::kTheme:
      return kLynxResourceTypeTheme;
    case lynx::pub::LynxResourceType::kExternalJs:
      return kLynxResourceTypeExternalJSSource;
    case lynx::pub::LynxResourceType::kExternalByteCode:
      return kLynxResourceTypeExternalByteCode;
    case lynx::pub::LynxResourceType::kAssets:
      return kLynxResourceTypeAssets;
    default:
      return kLynxResourceTypeGeneric;
  }
}
}  // namespace

namespace lynx {
namespace embedder {

void LynxResourceLoaderEmbedder::SetResourceFetcherHolder(
    std::shared_ptr<LynxResourceFetcherHolder> holder) {
  resource_fetcher_holder_ = std::move(holder);
}

std::string LynxResourceLoaderEmbedder::ShouldRedirectUrl(
    const pub::LynxResourceRequest& request) {
  if (!resource_fetcher_holder_) {
    return request.url;
  }
  char* redirected = lynx_generic_resource_fetcher_intercept(
      resource_fetcher_holder_->GenericFetcher(), request.url.c_str(), false);
  if (!redirected) {
    return request.url;
  }
  std::string url = *redirected ? redirected : request.url;
  lynx_free(redirected);
  return url;
}

void LynxResourceLoaderEmbedder::ShouldRedirectUrlAsync(
    const pub::LynxResourceRequest& request,
    base::MoveOnlyClosure<void, pub::LynxPathResponse&> path_callback) {
  base::UIThread::GetRunner()->PostTask(
      [weak_loader = weak_from_this(), request,
       callback = std::move(path_callback)]() mutable {
        auto loader = weak_loader.lock();
        pub::LynxPathResponse response{
            .path = loader ? loader->ShouldRedirectUrl(request) : request.url,
            .err_code = loader ? 0 : -1};
        callback(response);
      });
}

void LynxResourceLoaderEmbedder::LoadResourceInternal(
    const pub::LynxResourceRequest& request,
    base::MoveOnlyClosure<void, pub::LynxResourceResponse&> callback) {
  if (request.type == pub::LynxResourceType::kAssets) {
    // For lynx_core.js
    auto assets = js_source_loader_.LoadJSSource(request.url);
    if (!assets.empty()) {
      pub::LynxResourceResponse response{
          .data = base::CopyByteArray(assets.data(), assets.size())};
      callback(response);
      return;
    }
  }
  // adapt to `lynx_generic_resource_fetcher`, see
  // platform/embedder/public/capi/lynx_generic_resource_fetcher_capi.h
  if (!resource_fetcher_holder_ ||
      !resource_fetcher_holder_->GenericFetcher()) {
    pub::LynxResourceResponse response{.err_code = -1,
                                       .err_msg = "unimplemented"};
    callback(response);
    return;
  }
  lynx_resource_request_t* fetcher_request =
      lynx_resource_request_create_internal(request.url,
                                            ConvertResourceType(request.type));
  lynx_resource_response_t* fetcher_response =
      lynx_resource_response_create_internal(
          [callback = std::move(callback)](
              lynx_resource_response_t* fetcher_response) mutable {
            pub::LynxResourceResponse response;
            response.err_code = fetcher_response->code;
            response.err_msg = fetcher_response->error_message;
            response.bundle = fetcher_response->template_bundle.get();
            if (fetcher_response->data.length > 0) {
              base::AssignByteArray(response.data,
                                    fetcher_response->data.content,
                                    fetcher_response->data.length);
            }
            callback(response);
          });
  lynx_generic_resource_fetcher_fetch_resource(
      resource_fetcher_holder_->GenericFetcher(), fetcher_request,
      fetcher_response);
}

void LynxResourceLoaderEmbedder::LoadResourcePathInternal(
    const pub::LynxResourceRequest& request,
    base::MoveOnlyClosure<void, pub::LynxPathResponse&> callback) {
  auto complete =
      [runner = base::UIThread::GetRunner(),
       callback = std::move(callback)](pub::LynxPathResponse response) mutable {
        fml::TaskRunner::RunNowOrPostTask(
            runner,
            [callback = std::move(callback),
             response = std::move(response)]() mutable { callback(response); });
      };
  if (!resource_fetcher_holder_ ||
      !resource_fetcher_holder_->GenericFetcher()) {
    complete(
        {.err_code = -1, .err_msg = "Resource path fetcher is unavailable"});
    return;
  }

  auto* fetcher_request = lynx_resource_request_create_internal(
      request.url, ConvertResourceType(request.type));
  auto* fetcher_response = lynx_resource_response_create_internal(
      [complete =
           std::move(complete)](lynx_resource_response_t* result) mutable {
        pub::LynxPathResponse response{.err_code = result->code,
                                       .err_msg = result->error_message};
        if (response.Success() && result->data.length > 0) {
          response.path.assign(
              reinterpret_cast<const char*>(result->data.content),
              result->data.length);
        } else if (response.Success()) {
          response.err_code = -1;
          response.err_msg = "Resource path is empty";
        }
        complete(std::move(response));
      });
  lynx_generic_resource_fetcher_fetch_resource_path(
      resource_fetcher_holder_->GenericFetcher(), fetcher_request,
      fetcher_response);
}

}  // namespace embedder
}  // namespace lynx

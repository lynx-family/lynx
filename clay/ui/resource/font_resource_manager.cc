// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/resource/font_resource_manager.h"

#include <utility>

#include "base/include/fml/task_runner.h"
#include "base/include/string/string_utils.h"
#include "clay/fml/base64.h"
#include "clay/fml/logging.h"
#include "clay/fml/mapping.h"
#include "clay/fml/paths.h"
#include "clay/net/loader/resource_loader_factory.h"
#include "clay/net/loader/resource_loader_intercept.h"
#include "clay/net/url/url_helper.h"

namespace clay {

FontResourceManager::FontResourceManager() = default;

FontResourceManager::~FontResourceManager() = default;

RawResource FontResourceManager::GetResource(const std::string& family_name) {
  auto iter = font_resource_map_.find(family_name);
  if (iter == font_resource_map_.end()) {
    return {0, nullptr};
  }

  return iter->second;
}

void FontResourceManager::DownloadFont(
    fml::RefPtr<fml::TaskRunner> load_task_runner,
    fml::RefPtr<fml::TaskRunner> io_task_runner,
    std::shared_ptr<ResourceLoaderIntercept> intercept,
    std::shared_ptr<ServiceManager> service_manager, std::string url,
    const int url_index, const std::string& font_family) {
  auto dispatch_result = [load_task_runner, io_task_runner, intercept,
                          service_manager, url_index, font_name = font_family,
                          weak = weak_from_this()](bool success,
                                                   RawResource data) {
    fml::TaskRunner::RunNowOrPostTask(
        load_task_runner, [load_task_runner, io_task_runner, intercept,
                           service_manager, url_index, font_name, weak, success,
                           data = std::move(data)]() mutable {
          auto self = weak.lock();
          if (!self) {
            return;
          }
          self->OnDownloadEnd(success, url_index, font_name, std::move(data),
                              load_task_runner, io_task_runner, intercept,
                              service_manager);
        });
  };

  if (url::ParseUriScheme(url) == url::UriSchemeType::kData) {
    fml::TaskRunner::RunNowOrPostTask(
        io_task_runner,
        [url, weak = weak_from_this(),
         dispatch_result = std::move(dispatch_result)]() mutable {
          auto self = weak.lock();
          if (!self) {
            return;
          }
          auto data = self->DecodeBase64Str(url);
          const bool success = data.length > 0;
          dispatch_result(success, std::move(data));
        });
    return;
  }

  auto resource_loader = ResourceLoaderFactory::Create(
      url, io_task_runner, intercept, service_manager);
  if (!resource_loader) {
    FML_LOG(ERROR) << "create ResourceLoader fail";
    dispatch_result(false, {0, nullptr});
    return;
  }
  font_loader_map_.insert_or_assign(font_family, resource_loader);
  resource_loader->Load(
      url,
      [dispatch_result = std::move(dispatch_result)](const uint8_t* font_stream,
                                                     size_t len) mutable {
        // The loader owns font_stream only for the duration of this callback,
        // so copy it here before switching runners.
        const bool success = font_stream != nullptr && len > 0;
        RawResource data;
        if (success) {
          data = RawResource::MakeWithCopy(font_stream, len);
        } else {
          data = {0, nullptr};
        }
        dispatch_result(success, std::move(data));
      },
      ResourceType::kFont, true);
}

void FontResourceManager::OnDownloadEnd(
    bool success, const int url_index, const std::string& font_family,
    RawResource data, fml::RefPtr<fml::TaskRunner> load_task_runner,
    fml::RefPtr<fml::TaskRunner> io_task_runner,
    std::shared_ptr<ResourceLoaderIntercept> intercept,
    std::shared_ptr<ServiceManager> service_manager) {
  auto iter = font_url_map_.find(font_family);
  if (iter == font_url_map_.end()) {
    FML_DLOG(ERROR) << "Unable to get font for family: " << font_family;
    loading_font_families_.erase(font_family);
    return;
  }

  std::vector<std::string>& url_vec = iter->second;

  if (!success) {
    const size_t next_index = url_index + 1;
    if (next_index < url_vec.size()) {
      DownloadFont(load_task_runner, io_task_runner, intercept, service_manager,
                   url_vec[next_index], next_index, font_family);
      return;
    }
  }
  CompleteFontLoad(success, font_family,
                   success ? url_vec[url_index] : std::string(),
                   std::move(data));
}

void FontResourceManager::CompleteFontLoad(bool success,
                                           const std::string& font_family,
                                           std::string loaded_url,
                                           RawResource data) {
  if (success) {
    font_resource_map_.emplace(font_family, std::move(data));
  } else {
    FML_DLOG(ERROR) << "Unable to get font for family: " << font_family;
    font_url_map_.erase(font_family);
  }
  FontCallback callback;
  auto callback_iter = font_call_back_map_.find(font_family);
  if (callback_iter != font_call_back_map_.end()) {
    callback = std::move(callback_iter->second);
  }
  font_call_back_map_.erase(font_family);
  font_loader_map_.erase(font_family);
  loading_font_families_.erase(font_family);
  // Clear request state before invoking a callback that may start a new load.
  if (callback) {
    callback(success, font_family, loaded_url);
  }
}

bool FontResourceManager::HasFontResourceLoading(
    const std::string& font_family) {
  return loading_font_families_.find(font_family) !=
         loading_font_families_.end();
}

void FontResourceManager::LoadFontAsync(
    fml::RefPtr<fml::TaskRunner> load_task_runner,
    fml::RefPtr<fml::TaskRunner> io_task_runner,
    std::shared_ptr<ResourceLoaderIntercept> intercept,
    std::shared_ptr<ServiceManager> service_manager,
    const std::string& font_family, std::vector<std::string> url_vec,
    const FontCallback& callback) {
  if (url_vec.empty() ||
      font_url_map_.find(font_family) != font_url_map_.end()) {
    return;
  }
  if (!io_task_runner) {
    io_task_runner = load_task_runner;
  }
  font_url_map_[font_family] = std::move(url_vec);
  font_call_back_map_.emplace(font_family, callback);
  loading_font_families_.emplace(font_family);
  DownloadFont(load_task_runner, io_task_runner, intercept, service_manager,
               font_url_map_[font_family].front(), 0, font_family);
}

RawResource FontResourceManager::DecodeBase64Str(
    const std::string& base64_str) {
  if (!CheckFontScheme(base64_str.c_str())) {
    return {0, nullptr};
  }

  const std::string identify = "base64,";
  const int index = base64_str.find(identify);

  if (index == -1) {
    return {0, nullptr};
  }

  const int len = index + identify.length();
  const int data_len = base64_str.length() - len;
  const char* data = base64_str.c_str() + len;
  size_t encode_data_length;

  if (fml::Base64::Decode(data, data_len, nullptr, &encode_data_length) !=
      fml::Base64::kNoError) {
    return {0, nullptr};
  }

  auto encode_data = std::shared_ptr<uint8_t>(new uint8_t[encode_data_length],
                                              std::default_delete<uint8_t[]>());

  if (fml::Base64::Decode(data, data_len, encode_data.get(),
                          &encode_data_length) != fml::Base64::kNoError) {
    return {0, nullptr};
  }

  return {encode_data_length, encode_data};
}

void FontResourceManager::LoadFontSync(
    fml::RefPtr<fml::TaskRunner> load_task_runner,
    std::shared_ptr<ResourceLoaderIntercept> intercept,
    std::shared_ptr<ServiceManager> service_manager,
    const std::string& font_family, std::vector<std::string> url_vec,
    const FontCallback& callback) {
  if (url_vec.empty() ||
      font_url_map_.find(font_family) != font_url_map_.end()) {
    return;
  }
  font_url_map_.emplace(font_family, std::move(url_vec));
  font_call_back_map_.emplace(font_family, callback);
  // Register the request before calling the host, which may reenter loading.
  for (const auto& source : font_url_map_.at(font_family)) {
    auto resolved = source;
    auto scheme = url::ParseUriScheme(resolved);
    if (scheme != url::UriSchemeType::kData && intercept) {
      resolved = intercept->ShouldInterceptUrl(source, false);
      scheme = url::ParseUriScheme(resolved);
    }

    RawResource data;
    if (scheme == url::UriSchemeType::kData) {
      data = DecodeBase64Str(resolved);
    } else if (scheme == url::UriSchemeType::kLocalFile) {
      auto mapping = fml::FileMapping::CreateReadOnly(
          fml::paths::AbsolutePath(fml::paths::FromURI(resolved)));
      if (mapping && mapping->IsValid()) {
        data = RawResource::MakeWithCopy(mapping->GetMapping(),
                                         mapping->GetSize());
      }
    } else if (scheme == url::UriSchemeType::kNet) {
      auto loader = ResourceLoaderFactory::Create(resolved, load_task_runner,
                                                  intercept, service_manager);
      if (loader) {
        data = loader->LoadSync(resolved, ResourceType::kFont, false);
      }
    }
    if (data.data && data.length > 0) {
      CompleteFontLoad(true, font_family, source, std::move(data));
      return;
    }
  }
  CompleteFontLoad(false, font_family, {}, {});
}

bool FontResourceManager::HasFontResource(const std::string& font_family) {
  if (font_resource_map_.find(font_family) != font_resource_map_.end()) {
    return true;
  }
  return false;
}

bool FontResourceManager::CheckFontScheme(const std::string_view base64_str) {
  // https://www.rfc-editor.org/rfc/rfc8081#ref-W3C.CR-css-fonts-3-20131003

  const char* scheme1 = "data:application/";
  const char* scheme2 = "data:font/";

  return lynx::base::BeginsWith(base64_str, scheme1) ||
         lynx::base::BeginsWith(base64_str, scheme2);
}

}  // namespace clay

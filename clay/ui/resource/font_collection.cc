// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/resource/font_collection.h"

#include <string>

#include "clay/net/loader/resource_loader_intercept.h"
#include "clay/third_party/txt/src/txt/platform.h"

namespace clay {

std::shared_ptr<FontCollection> FontCollection::Instance() {
  static const std::shared_ptr<FontCollection> instance(new FontCollection());
  return instance;
}

FontCollection::FontCollection()
    : collection_(std::make_shared<txt::FontCollection>()) {
  font_resource_manager_ = std::make_shared<FontResourceManager>();
#ifndef ENABLE_SKITY
  asset_font_manager_ =
      sk_make_sp<AssetFontManagerClay>(font_resource_manager_);
#else
  asset_font_manager_ =
      std::make_shared<AssetFontManagerClay>(font_resource_manager_);
#endif  // ENABLE_SKITY
  collection_->SetAssetFontManager(asset_font_manager_);
}

FontCollection::~FontCollection() {
  collection_.reset();
  asset_font_manager_.reset();
  font_resource_manager_.reset();
#ifndef ENABLE_SKITY
  SkGraphics::PurgeFontCache();
#endif  // ENABLE_SKITY
}

std::shared_ptr<txt::FontCollection> FontCollection::GetFontCollection() const {
  return collection_;
}

void FontCollection::SetupDefaultFontManager(
    uint32_t font_initialization_data) {
  collection_->SetupDefaultFontManager(font_initialization_data);
}

void FontCollection::RegisterAssetFont(const std::string& family_name,
                                       const std::string& asset_path) {
  if (!asset_font_manager_) {
    FML_LOG(ERROR) << "asset_font_manager should not be null";
    FML_DCHECK(false);
    return;
  }
  AssetManagerFontProvider& font_provider =
      asset_font_manager_->font_provider();

  font_provider.RegisterAsset(family_name, asset_path);
}

void FontCollection::PreLoadFontOnMem(
    fml::RefPtr<fml::TaskRunner> load_task_runner,
    fml::RefPtr<fml::TaskRunner> io_task_runner,
    std::shared_ptr<ResourceLoaderIntercept> intercept,
    std::shared_ptr<ServiceManager> service_manager,
    const std::string& font_family, std::vector<std::string> urls,
    bool sync_font_loading) {
  if (!font_resource_manager_) {
    FML_LOG(ERROR) << "font_resource_manager should not be null";
    FML_DCHECK(false);
    return;
  }

  FontCallback callback = [weak = weak_from_this()](
                              bool success, const std::string& font_family,
                              const std::string& url) {
    // first : register font
    // One font family may specify multiple fonts, supporting matching the most
    // appropriate font to show, now we only use one font
    auto self = weak.lock();
    if (!self) {
      return;
    }
    if (!success) {
      self->font_download_callback_.erase(font_family);
      return;
    }
    const std::string str = "not use";
    self->RegisterAssetFont(font_family, str);

    self->OnLoadFontEnd(font_family);
  };
  if (sync_font_loading) {
    font_resource_manager_->LoadFontSync(load_task_runner, intercept,
                                         service_manager, font_family,
                                         std::move(urls), callback);
  } else {
    font_resource_manager_->LoadFontAsync(
        load_task_runner, io_task_runner, intercept, service_manager,
        font_family, std::move(urls), callback);
  }
}

FontDownloadCallbackId FontCollection::RegisterCallback(
    const std::string& font_family, const FontDownloadCallback& callback) {
  const auto callback_id = ++next_font_download_callback_id_;
  font_download_callback_.emplace(
      font_family, PendingFontDownloadCallback{callback_id, callback});
  return callback_id;
}

void FontCollection::UnregisterCallback(FontDownloadCallbackId callback_id) {
  if (callback_id == 0) {
    return;
  }
  for (auto it = font_download_callback_.begin();
       it != font_download_callback_.end(); ++it) {
    if (it->second.id == callback_id) {
      font_download_callback_.erase(it);
      return;
    }
  }
}

bool FontCollection::HasFontResource(const std::string& font_family) {
  if (!font_resource_manager_) {
    FML_LOG(ERROR) << "font_resource_manager should not be null";
    FML_DCHECK(false);
    return false;
  }

  return font_resource_manager_->HasFontResource(font_family);
}

bool FontCollection::HasFontResourceLoading(const std::string& font_family) {
  if (!font_resource_manager_) {
    FML_LOG(ERROR) << "font_resource_manager should not be null";
    FML_DCHECK(false);
    return false;
  }

  return font_resource_manager_->HasFontResourceLoading(font_family);
}

void FontCollection::ClearFontFamilyCache() {
  collection_->ClearFontFamilyCache();
}

void FontCollection::OnLoadFontEnd(const std::string& font_family) {
  auto range = font_download_callback_.equal_range(font_family);
  std::vector<FontDownloadCallback> callbacks;
  for (auto it = range.first; it != range.second; ++it) {
    callbacks.emplace_back(std::move(it->second.callback));
  }
  font_download_callback_.erase(range.first, range.second);
  collection_->ClearFontFamilyCache();

  for (const auto& callback : callbacks) {
    callback();
  }
}

bool FontCollection::IfSystemFontFamily(std::string& font_family) {
#if defined(OS_WIN) && defined(ENABLE_SKITY)
  auto default_font_manager = collection_->GetInstalledDefaultFontManager();
  if (!default_font_manager) {
    return false;
  }
#else
  auto default_font_manager = txt::GetDefaultFontManager(0);
#endif
  auto font_style_set =
      FONT_MANAGER_MATCH_FAMILY(default_font_manager, font_family.c_str());
  return FONT_STYLE_SET_COUNT(font_style_set) != 0;
}

}  // namespace clay

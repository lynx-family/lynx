// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_RESOURCE_IMAGE_RESOURCE_FETCHER_H_
#define CLAY_UI_RESOURCE_IMAGE_RESOURCE_FETCHER_H_

#include "clay/ui/resource/image_fetcher.h"

namespace clay {
#ifndef ENABLE_SKITY
using ImageResourceFetcher = ImageFetcher;
#else
using ImageFetchID = uint64_t;
inline constexpr ImageFetchID kDefaultImageFetchID = 0;
#endif
}  // namespace clay

#endif  // CLAY_UI_RESOURCE_IMAGE_RESOURCE_FETCHER_H_

// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_EMBEDDER_CORE_GLOBAL_DEVTOOL_PLATFORM_EMBEDDER_HSR_H_
#define DEVTOOL_EMBEDDER_CORE_GLOBAL_DEVTOOL_PLATFORM_EMBEDDER_HSR_H_

#include <cstddef>
#include <string>

#include "base/include/closure.h"

namespace lynx {
namespace devtool {

using EmbedderHSRSourceCallback =
    base::MoveOnlyClosure<void, std::string, std::string>;

// Loads an external HSR script URL asynchronously on a background worker.
// Supports local file:// URLs and http(s):// endpoints while enforcing
// "max_bytes" before buffering the entire response.
void FetchEmbedderHSRScriptSource(const std::string& url, size_t max_bytes,
                                  EmbedderHSRSourceCallback completion);

// Synchronous helper exposed for deterministic unit testing.
bool LoadEmbedderHSRScriptSourceSync(const std::string& url, size_t max_bytes,
                                     std::string& source, std::string& error);

}  // namespace devtool
}  // namespace lynx

#endif  // DEVTOOL_EMBEDDER_CORE_GLOBAL_DEVTOOL_PLATFORM_EMBEDDER_HSR_H_

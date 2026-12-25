// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_HOST_SCRIPT_H_
#define PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_HOST_SCRIPT_H_

#include <memory>

#include "base/include/closure.h"
#include "base/include/log/log_context.h"
#include "core/public/lynx_resource_loader.h"

namespace lynx {
namespace embedder {

class LynxResourceLoaderEmbedder;

using EmbedderResourceFallbackFn = base::MoveOnlyClosure<
    void, const pub::LynxResourceRequest&,
    base::MoveOnlyClosure<void, pub::LynxResourceResponse&>>;

bool TryInterceptEmbedderHostScriptResource(
    std::weak_ptr<pub::LynxResourceLoader> weak_loader,
    base::LynxEntityId view_id, const pub::LynxResourceRequest& request,
    EmbedderResourceFallbackFn fallback,
    base::MoveOnlyClosure<void, pub::LynxResourceResponse&>& callback);

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_RESOURCE_LYNX_RESOURCE_LOADER_EMBEDDER_HOST_SCRIPT_H_

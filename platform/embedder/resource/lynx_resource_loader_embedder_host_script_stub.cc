// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/resource/lynx_resource_loader_embedder_host_script.h"

namespace lynx {
namespace embedder {

bool TryInterceptEmbedderHostScriptResource(
    std::weak_ptr<pub::LynxResourceLoader>, base::LynxEntityId,
    const pub::LynxResourceRequest&, EmbedderResourceFallbackFn,
    base::MoveOnlyClosure<void, pub::LynxResourceResponse&>&) {
  return false;
}

}  // namespace embedder
}  // namespace lynx
